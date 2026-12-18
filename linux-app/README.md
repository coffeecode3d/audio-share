# audio-share-client (native Linux / ARM)

A native Linux port of the Audio Share **client** (the Android app in
`android-app/`), written in C++17. It speaks the exact same protocol as the
Android client, so it works against the unmodified `server-core` server
(Windows or Linux).

It ships as two front ends over the same playback core:

- `audio-share-gui` - a GTK4/libadwaita app with the Android app's three tabs
  (Home / Audio / Settings), a launcher entry and icon.
- `audio-share-client` - a small CLI player for headless machines.

<p align="center">
  <img src="docs/home.png" width="24%">
  <img src="docs/playing.png" width="24%">
  <img src="docs/audio.png" width="24%">
  <img src="docs/settings.png" width="24%">
</p>

It was built with ARM in mind: the only runtime dependency is ALSA
(`libasound.so.2`), which is loaded with `dlopen()` at runtime. That means the
binary can be cross-compiled for aarch64/armv7 without an ARM ALSA sysroot, and
the same source also builds natively on x86_64 for testing.

## Features

- Connects to an Audio Share server (default port `65530`)
- Requests the audio format and plays the raw PCM stream
- Supports all server encodings: `f32`, `u8`, `s16`, `s24`, `s32`
- Prefers PipeWire/PulseAudio for output, so system volume and
  headphone/speaker routing are honoured; falls back to plain ALSA
- UDP audio transport with the same session-id handshake as the Android app
- Heartbeat handling and timeout detection
- Automatic reconnect (disable with `--no-retry`)
- Software volume / mute, adjustable while playing
- Optional raw PCM dump (`--output`) for piping into other tools
- GTK4/libadwaita GUI with the Android app's Home/Audio/Settings tabs, plus a
  small CLI player for headless machines

## Build

Requirements: CMake >= 3.16, a C++17 compiler. ALSA headers are **not**
needed.

Native build (e.g. on a Raspberry Pi, Pine64, ARM laptop):

```sh
cmake -S . -B build
cmake --build build -j
sudo cmake --install build   # optional
```

Cross-compile for 64-bit ARM from an x86_64 machine:

```sh
# Debian/Ubuntu: sudo apt install g++-aarch64-linux-gnu
# Arch:          sudo pacman -S aarch64-linux-gnu-gcc
cmake -S . -B build-aarch64 -DCMAKE_TOOLCHAIN_FILE=toolchain-aarch64.cmake
cmake --build build-aarch64 -j
```

The result is `build-aarch64/audio-share-client`, an ELF aarch64 executable.
Copy it to the target device; it only needs glibc and `libasound.so.2`.

For 32-bit ARM use a toolchain file with `CMAKE_SYSTEM_PROCESSOR armv7l` and
`arm-linux-gnueabihf-gcc/g++`.

## Usage

```sh
# Play from a server on the local network
audio-share-client --host 192.168.1.50

# Different port, specific ALSA device, start at -6 dB
audio-share-client -H 192.168.1.50 -p 65530 -d hw:0,0 --gain -6

# Dump the raw stream instead of playing it
audio-share-client -H 192.168.1.50 -o capture.raw
audio-share-client -H 192.168.1.50 -o - | ffplay -f f32le -ar 48000 -ac 2 -
```

Options:

```
-H, --host <addr>       Server address (default 127.0.0.1)
-p, --port <port>       Server port (default 65530)
-d, --device <name>     ALSA playback device (default "default")
    --latency <ms>      ALSA buffer latency, 20-2000 (default 200)
    --gain <dB>         Initial software volume in dB (default 0)
-o, --output <file>     Write raw PCM to a file instead of playing ("-" = stdout)
    --no-retry          Exit on the first connection error
    --retry-delay <s>   Seconds between reconnects (default 2)
    --timeout <ms>      Connect/handshake timeout (default 3000)
-h, --help              Show help
```

While playing: `q` quit, `+`/`-` volume, `m` mute, `?` help.

## GUI app

`gui/` is a GTK4 + libadwaita front end mirroring the Android app's tabs:
Home (host/port, play button, status card), Audio (volume, buffer latency,
mute) and Settings (ALSA device, reconnect, auto start, about). It needs GTK4
and libadwaita headers at build time, and the libraries at runtime.

```sh
make -C gui -j
sudo make -C gui install
sudo update-desktop-database /usr/share/applications
sudo gtk-update-icon-cache -f /usr/share/icons/hicolor
```

That installs `audio-share-gui`, `audio-share.desktop` and the icon, so it
appears in the app launcher as **Audio Share**. Preferences live in
`~/.config/audio-share-client/config.ini`.

Prebuilt Arch Linux ARM packages are made from `packaging/` (CLI) and
`packaging-gui/` (GUI):

```sh
cd packaging-gui && CARCH=aarch64 makepkg -A --nodeps
sudo pacman -U audio-share-gui-*.pkg.tar.zst
```

On a headless ARM box you can run the CLI as a user service:

```ini
# ~/.config/systemd/user/audio-share-client.service
[Unit]
Description=Audio Share client
After=network-online.target

[Service]
ExecStart=%h/bin/audio-share-client --host 192.168.1.50
Restart=always

[Install]
WantedBy=default.target
```

```sh
systemctl --user enable --now audio-share-client
```

## How it maps to the Android app

| Android app | This client |
| --- | --- |
| `NetClient` (TCP/UDP, heartbeat) | `src/net_client.cpp` |
| `NetworkIO.kt` (wire helpers) | `src/net_client.cpp`, `src/protocol.cpp` |
| Protobuf `AudioFormat` | hand-written parser in `src/protocol.cpp` (no protobuf dependency) |
| `AudioTrack` playback | ALSA via `src/player.cpp` |
| Media3 `PlaybackService`, notification, QS tile | not ported (no Android framework on desktop) |
| Compose UI | GTK4/libadwaita GUI (`gui/`) + command line |
| LoudnessEnhancer | software gain (`--gain`, `+`/`-`, `m`, volume slider) |

The wire protocol is unchanged, so server and client can be mixed freely.

## Testing

`tests/mock_server.py` implements the server side of the protocol and streams
a 440 Hz tone, so you can test without a real server or audio hardware:

```sh
./tests/mock_server.py --port 65530 --seconds 3 &
./build/audio-share-client -H 127.0.0.1 -p 65530 -d null
```

`-d null` uses ALSA's null device. On an ARM machine with no sound card yet,
`--output tone.raw` is a good way to verify the whole network path.

The aarch64 binary has been verified end-to-end under `qemu-aarch64-static`
(TCP handshake, UDP audio, heartbeat, reconnect, file output).
