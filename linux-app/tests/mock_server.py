#!/usr/bin/env python3
"""Minimal Audio Share server, used to test the native Linux client.

It speaks the same TCP/UDP protocol as server-core but generates a sine tone
instead of capturing audio, so no PipeWire/ALSA setup is needed.

Example:
    ./tests/mock_server.py --port 65530 --encoding f32 --seconds 3
"""

import argparse
import math
import signal
import socket
import struct
import sys
import threading
import time

CMD_GET_FORMAT = 1
CMD_START_PLAY = 2
CMD_HEARTBEAT = 3

ENCODINGS = {
    "f32": (1, 4),
    "u8": (2, 1),
    "s16": (3, 2),
    "s24": (4, 3),
    "s32": (5, 4),
}


def varint(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def proto_field(number: int, value: int) -> bytes:
    return varint(number << 3) + varint(value)


def recv_exact(sock: socket.socket, count: int) -> bytes:
    data = b""
    while len(data) < count:
        chunk = sock.recv(count - len(data))
        if not chunk:
            raise ConnectionError("peer closed")
        data += chunk
    return data


def read_cmd(sock: socket.socket) -> int:
    return struct.unpack("<I", recv_exact(sock, 4))[0]


def send_cmd(sock: socket.socket, cmd: int, extra: bytes = b"") -> None:
    sock.sendall(struct.pack("<I", cmd) + extra)


def make_tone(encoding: str, frames: int, channels: int, rate: int, start: int) -> bytes:
    _, width = ENCODINGS[encoding]
    out = bytearray()
    frequency = 440.0
    for i in range(frames):
        t = (start + i) / rate
        sample = math.sin(2.0 * math.pi * frequency * t) * 0.25
        for _ in range(channels):
            if encoding == "f32":
                out += struct.pack("<f", sample)
            elif encoding == "s16":
                out += struct.pack("<h", int(sample * 32767))
            elif encoding == "s32":
                out += struct.pack("<i", int(sample * 2147483647))
            elif encoding == "s24":
                value = int(sample * 8388607) & 0xFFFFFF
                out += bytes((value & 0xFF, (value >> 8) & 0xFF, (value >> 16) & 0xFF))
            elif encoding == "u8":
                out += bytes((max(0, min(255, 128 + int(sample * 127))),))
    assert len(out) == frames * channels * width
    return bytes(out)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=65530)
    parser.add_argument("--encoding", choices=sorted(ENCODINGS), default="f32")
    parser.add_argument("--channels", type=int, default=2)
    parser.add_argument("--rate", type=int, default=48000)
    parser.add_argument("--seconds", type=float, default=3.0)
    parser.add_argument("--once", action="store_true", help="handle a single client and exit")
    args = parser.parse_args()

    encoding_id, width = ENCODINGS[args.encoding]
    block_align = width * args.channels
    payload = (
        proto_field(1, encoding_id)
        + proto_field(2, args.channels)
        + proto_field(3, args.rate)
    )

    stop = threading.Event()
    signal.signal(signal.SIGINT, lambda *_: stop.set())
    signal.signal(signal.SIGTERM, lambda *_: stop.set())

    tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    tcp.bind((args.host, args.port))
    tcp.listen(1)
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    udp.bind((args.host, args.port))

    print(f"mock server listening on {args.host}:{args.port} ({args.encoding}, "
          f"{args.channels} ch, {args.rate} Hz)", flush=True)

    try:
        while not stop.is_set():
            tcp.settimeout(0.5)
            try:
                conn, addr = tcp.accept()
            except socket.timeout:
                continue
            conn.settimeout(None)
            print(f"client connected: {addr}", flush=True)
            try:
                cmd = read_cmd(conn)
                if cmd != CMD_GET_FORMAT:
                    print(f"unexpected cmd {cmd}", file=sys.stderr)
                    conn.close()
                    continue
                send_cmd(conn, CMD_GET_FORMAT, struct.pack("<I", len(payload)) + payload)

                cmd = read_cmd(conn)
                if cmd != CMD_START_PLAY:
                    print(f"unexpected cmd {cmd}", file=sys.stderr)
                    conn.close()
                    continue
                session_id = 7
                send_cmd(conn, CMD_START_PLAY, struct.pack("<i", session_id))

                udp.settimeout(5)
                data, client = udp.recvfrom(2048)
                got_id = struct.unpack("<i", data[:4])[0]
                print(f"udp client {client}, id {got_id}", flush=True)

                hb_stop = threading.Event()

                def heartbeat() -> None:
                    while not hb_stop.wait(1.0):
                        try:
                            send_cmd(conn, CMD_HEARTBEAT)
                            conn.settimeout(1.5)
                            reply = read_cmd(conn)
                            if reply != CMD_HEARTBEAT:
                                print(f"unexpected heartbeat reply {reply}", file=sys.stderr)
                        except socket.timeout:
                            continue
                        except OSError:
                            return

                hb = threading.Thread(target=heartbeat, daemon=True)
                hb.start()

                start = 0
                frames_per_chunk = max(1, args.rate // 100)  # 10 ms
                deadline = time.monotonic() + args.seconds
                while time.monotonic() < deadline and not stop.is_set():
                    tone = make_tone(args.encoding, frames_per_chunk, args.channels,
                                     args.rate, start)
                    start += frames_per_chunk
                    udp.sendto(tone, client)
                    time.sleep(frames_per_chunk / args.rate)

                hb_stop.set()
                conn.close()
                print("client session finished", flush=True)
            except (ConnectionError, OSError) as exc:
                print(f"client error: {exc}", flush=True)
                conn.close()
            finally:
                udp.settimeout(None)
            if args.once:
                break
    finally:
        tcp.close()
        udp.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
