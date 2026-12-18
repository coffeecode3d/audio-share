// audio-share-client: a native Linux client for Audio Share.
//
// Speaks the same protocol as the Android app:
//   TCP  get_format -> [cmd][size][protobuf AudioFormat]
//        start_play -> [cmd][id]
//        heartbeat  <- server every 3 s, reply with the same command
//   UDP  [id] sent once, then raw PCM datagrams come back.
//
// The audio sink is ALSA (loaded with dlopen), so the same source builds for
// x86_64, aarch64, armv7 or anything else with a C++17 toolchain.

#include <atomic>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "net_client.hpp"
#include "player.hpp"

namespace {

std::atomic<bool> g_quit { false };

void on_signal(int)
{
    g_quit.store(true);
}

int64_t monotonic_ms()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void log_line(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

void log_line(const char* fmt, ...)
{
    std::fputs("[audio-share] ", stderr);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

class RawTerminal {
public:
    RawTerminal() = default;
    ~RawTerminal()
    {
        if (_active) {
            ::tcsetattr(STDIN_FILENO, TCSANOW, &_old);
        }
    }

    void enable()
    {
        if (!::isatty(STDIN_FILENO)) {
            return;
        }
        if (::tcgetattr(STDIN_FILENO, &_old) != 0) {
            return;
        }
        termios raw = _old;
        raw.c_lflag &= ~(ICANON | ECHO);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (::tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) {
            _active = true;
        }
    }

private:
    termios _old {};
    bool _active = false;
};

struct Options {
    std::string host = "127.0.0.1";
    int port = 65530;
    std::string device = "default";
    int latency_ms = 200;
    float gain_db = 0.0f;
    std::string output;
    bool retry = true;
    int retry_delay = 2;
    int connect_timeout_ms = 3000;
};

struct SharedState {
    std::atomic<bool> stop { false };
    std::atomic<int64_t> last_heartbeat { 0 };

    void fail(const std::string& message)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_error.empty()) {
            _error = message;
        }
        stop.store(true);
    }

    std::string error()
    {
        std::lock_guard<std::mutex> lock(_mutex);
        return _error;
    }

private:
    std::mutex _mutex;
    std::string _error;
};

void tcp_loop(ash::NetClient& net, SharedState& shared)
{
    while (!shared.stop.load()) {
        ash::Cmd cmd = ash::Cmd::none;
        std::string error;
        const ash::ReadResult result = net.read_cmd(cmd, 500, error);

        if (result == ash::ReadResult::ok) {
            if (cmd == ash::Cmd::heartbeat) {
                shared.last_heartbeat.store(monotonic_ms());
                if (!net.send_heartbeat(error)) {
                    shared.fail("cannot answer heartbeat: " + error);
                    return;
                }
            }
        } else if (result == ash::ReadResult::timeout) {
            if (monotonic_ms() - shared.last_heartbeat.load() > 5000) {
                shared.fail("heartbeat timeout");
                return;
            }
        } else {
            shared.fail(error.empty() ? "control connection lost" : error);
            return;
        }
    }
}

void udp_loop(ash::NetClient& net, ash::Player& player, SharedState& shared)
{
    std::vector<uint8_t> buffer(65536);

    while (!shared.stop.load()) {
        pollfd pfd {};
        pfd.fd = net.udp_fd();
        pfd.events = POLLIN;

        int ready = ::poll(&pfd, 1, 200);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            shared.fail(std::string("udp poll failed: ") + std::strerror(errno));
            return;
        }
        if (ready == 0) {
            continue;
        }

        ssize_t n = ::recv(net.udp_fd(), buffer.data(), buffer.size(), 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            shared.fail(std::string("udp receive failed: ") + std::strerror(errno));
            return;
        }
        if (n == 0) {
            continue;
        }

        std::string error;
        if (!player.write(buffer.data(), size_t(n), error)) {
            shared.fail("playback failed: " + error);
            return;
        }
    }
}

void print_keys()
{
    log_line("keys: q quit | + / - volume | m mute | ? help");
}

// Returns true when the caller should retry the connection.
bool run_session(const Options& options, RawTerminal& terminal)
{
    ash::NetClient net;
    std::string error;

    log_line("connecting to %s:%d", options.host.c_str(), options.port);
    if (!net.connect_to(options.host, uint16_t(options.port), options.connect_timeout_ms, error)) {
        log_line("connection failed: %s", error.c_str());
        return true;
    }

    ash::AudioFormat format;
    if (!net.request_format(format, options.connect_timeout_ms, error)) {
        log_line("cannot get audio format: %s", error.c_str());
        net.close();
        return true;
    }
    log_line("server format: %s", format.to_string().c_str());

    ash::Player player;
    if (!player.open(format, options.device, options.latency_ms, options.output, error)) {
        log_line("cannot open audio output: %s", error.c_str());
        net.close();
        return true;
    }
    player.set_gain_db(options.gain_db);

    int32_t id = 0;
    if (!net.start_play(id, options.connect_timeout_ms, error)) {
        log_line("cannot start playback: %s", error.c_str());
        player.close();
        net.close();
        return true;
    }

    if (!net.bind_udp(error) || !net.send_udp_id(id, error)) {
        log_line("cannot set up audio socket: %s", error.c_str());
        player.close();
        net.close();
        return true;
    }

    if (player.is_file_sink()) {
        log_line("session %d started, writing raw PCM to output", id);
    } else {
        log_line("session %d started, playing through ALSA device '%s'", id, options.device.c_str());
    }
    print_keys();

    SharedState shared;
    shared.last_heartbeat.store(monotonic_ms());

    std::thread control_thread(tcp_loop, std::ref(net), std::ref(shared));
    std::thread audio_thread(udp_loop, std::ref(net), std::ref(player), std::ref(shared));

    const bool interactive = ::isatty(STDIN_FILENO);
    bool was_muted = false;

    while (!shared.stop.load() && !g_quit.load()) {
        pollfd pfd {};
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;

        int ready = ::poll(interactive ? &pfd : nullptr, interactive ? 1 : 0, 100);
        if (ready <= 0) {
            continue;
        }

        char keys[32];
        ssize_t n = ::read(STDIN_FILENO, keys, sizeof(keys));
        if (n <= 0) {
            continue;
        }

        for (ssize_t i = 0; i < n; ++i) {
            switch (keys[i]) {
            case 'q':
            case 'Q':
                g_quit.store(true);
                break;
            case '+':
            case '=':
                player.set_gain_db(std::min(player.gain_db() + 3.0f, 30.0f));
                log_line("volume: %+.0f dB%s", player.gain_db(), player.muted() ? " (muted)" : "");
                break;
            case '-':
                player.set_gain_db(std::max(player.gain_db() - 3.0f, -30.0f));
                log_line("volume: %+.0f dB%s", player.gain_db(), player.muted() ? " (muted)" : "");
                break;
            case 'm':
            case 'M':
                was_muted = player.muted();
                player.set_muted(!was_muted);
                log_line("%s", was_muted ? "unmuted" : "muted");
                break;
            case '?':
                print_keys();
                break;
            default:
                break;
            }
        }
    }

    shared.stop.store(true);
    control_thread.join();
    audio_thread.join();

    player.close();
    net.close();

    const std::string reason = shared.error();
    if (!g_quit.load()) {
        log_line("disconnected%s%s", reason.empty() ? "" : ": ", reason.c_str());
    }
    (void)terminal;
    return true;
}

void print_help(const char* name)
{
    std::fprintf(stderr,
        "audio-share-client - native Linux client for Audio Share\n"
        "\n"
        "Usage: %s [options]\n"
        "\n"
        "Options:\n"
        "  -H, --host <addr>       Server address (default 127.0.0.1)\n"
        "  -p, --port <port>       Server port (default 65530)\n"
        "  -d, --device <name>     ALSA playback device (default \"default\")\n"
        "      --latency <ms>      ALSA buffer latency, 20-2000 (default 200)\n"
        "      --gain <dB>         Initial software volume in dB (default 0)\n"
        "  -o, --output <file>     Write raw PCM to a file instead of playing (\"-\" = stdout)\n"
        "      --no-retry          Exit on the first connection error\n"
        "      --retry-delay <s>   Seconds between reconnects (default 2)\n"
        "      --timeout <ms>      Connect/handshake timeout (default 3000)\n"
        "  -h, --help              Show this help\n"
        "\n"
        "Interactive keys: q quit, + / - volume, m mute, ? help\n",
        name);
}

}  // namespace

int main(int argc, char** argv)
{
    Options options;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];

        auto value_for = [&](const char* name) -> const char* {
            const std::string long_name = name;
            if (arg == long_name) {
                if (i + 1 >= argc) {
                    log_line("missing value for %s", name);
                    std::exit(2);
                }
                return argv[++i];
            }
            if (arg.rfind(long_name + "=", 0) == 0) {
                return argv[i] + long_name.size() + 1;
            }
            return nullptr;
        };

        if (arg == "-h" || arg == "--help") {
            print_help(argv[0]);
            return 0;
        } else if (const char* v = value_for("--host")) {
            options.host = v;
        } else if (const char* v = value_for("-H")) {
            options.host = v;
        } else if (const char* v = value_for("--port")) {
            options.port = std::atoi(v);
        } else if (const char* v = value_for("-p")) {
            options.port = std::atoi(v);
        } else if (const char* v = value_for("--device")) {
            options.device = v;
        } else if (const char* v = value_for("-d")) {
            options.device = v;
        } else if (const char* v = value_for("--latency")) {
            options.latency_ms = std::atoi(v);
        } else if (const char* v = value_for("--gain")) {
            options.gain_db = float(std::atof(v));
        } else if (const char* v = value_for("--output")) {
            options.output = v;
        } else if (const char* v = value_for("-o")) {
            options.output = v;
        } else if (arg == "--no-retry") {
            options.retry = false;
        } else if (const char* v = value_for("--retry-delay")) {
            options.retry_delay = std::atoi(v);
        } else if (const char* v = value_for("--timeout")) {
            options.connect_timeout_ms = std::atoi(v);
        } else {
            log_line("unknown option: %s (try --help)", arg.c_str());
            return 2;
        }
    }

    if (options.port <= 0 || options.port > 65535) {
        log_line("invalid port: %d", options.port);
        return 2;
    }

    struct sigaction action {};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
    std::signal(SIGPIPE, SIG_IGN);

    RawTerminal terminal;
    terminal.enable();

    while (!g_quit.load()) {
        run_session(options, terminal);
        if (!options.retry || g_quit.load()) {
            break;
        }

        log_line("reconnecting in %d s...", options.retry_delay);
        for (int waited = 0; waited < options.retry_delay * 1000 && !g_quit.load(); waited += 100) {
            ::poll(nullptr, 0, 100);
        }
    }

    return 0;
}
