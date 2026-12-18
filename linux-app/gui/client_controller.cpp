#include "client_controller.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <vector>

#include "net_client.hpp"

namespace {

int64_t now_ms()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

ClientController::ClientController() = default;

ClientController::~ClientController()
{
    stop();
}

std::string ClientController::status()
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _status;
}

void ClientController::set_status(std::string text)
{
    std::lock_guard<std::mutex> lock(_mutex);
    _status = std::move(text);
}

void ClientController::start(const std::string& host, int port, const std::string& device, int latency_ms)
{
    stop();
    _stop.store(false);
    _thread = std::thread(&ClientController::worker, this, host, port, device, latency_ms);
}

void ClientController::stop()
{
    _stop.store(true);
    if (_thread.joinable()) {
        _thread.join();
    }
    _active.store(false);
}

bool ClientController::wait_for(int seconds)
{
    for (int i = 0; i < seconds * 10; ++i) {
        if (_stop.load()) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return true;
}

void ClientController::worker(std::string host, int port, std::string device, int latency_ms)
{
    _active.store(true);

    while (!_stop.load()) {
        ash::NetClient net;
        std::string error;
        bool had_error = false;

        set_status("Connecting to " + host + ":" + std::to_string(port) + " ...");

        do {
            if (!net.connect_to(host, uint16_t(port), 3000, error)) {
                had_error = true;
                break;
            }

            ash::AudioFormat format;
            if (!net.request_format(format, 3000, error)) {
                had_error = true;
                break;
            }

            if (!_player.open(format, device, latency_ms, "", error)) {
                had_error = true;
                break;
            }

            set_status("Playing: " + format.to_string());

            int32_t id = 0;
            if (!net.start_play(id, 3000, error)) {
                had_error = true;
                break;
            }

            if (!net.bind_udp(error) || !net.send_udp_id(id, error)) {
                had_error = true;
                break;
            }

            int64_t last_heartbeat = now_ms();
            std::vector<uint8_t> buffer(65536);

            while (!_stop.load()) {
                pollfd fds[2] = {
                    { net.tcp_fd(), POLLIN, 0 },
                    { net.udp_fd(), POLLIN, 0 },
                };

                int ready = ::poll(fds, 2, 200);
                if (ready < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    error = std::strerror(errno);
                    had_error = true;
                    break;
                }

                if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
                    ash::Cmd cmd = ash::Cmd::none;
                    const ash::ReadResult result = net.read_cmd(cmd, 50, error);
                    if (result == ash::ReadResult::ok) {
                        if (cmd == ash::Cmd::heartbeat) {
                            last_heartbeat = now_ms();
                            if (!net.send_heartbeat(error)) {
                                had_error = true;
                                break;
                            }
                        }
                    } else if (result == ash::ReadResult::closed || result == ash::ReadResult::error) {
                        had_error = true;
                        break;
                    }
                }

                if (fds[1].revents & POLLIN) {
                    ssize_t n = ::recv(net.udp_fd(), buffer.data(), buffer.size(), 0);
                    if (n > 0) {
                        if (!_player.write(buffer.data(), size_t(n), error)) {
                            had_error = true;
                            break;
                        }
                    } else if (n < 0 && errno != EINTR && errno != EAGAIN) {
                        error = std::strerror(errno);
                        had_error = true;
                        break;
                    }
                }

                if (now_ms() - last_heartbeat > 5000) {
                    error = "heartbeat timeout";
                    had_error = true;
                    break;
                }
            }
        } while (false);

        _player.close();
        net.close();

        if (_stop.load()) {
            break;
        }

        if (!_auto_reconnect.load()) {
            set_status("Disconnected: " + (had_error && !error.empty() ? error : "connection lost"));
            break;
        }

        const int delay = _retry_delay.load();
        set_status("Disconnected: " + (had_error && !error.empty() ? error : "connection lost")
                   + "\nRetrying in " + std::to_string(delay) + " s ...");
        if (!wait_for(delay)) {
            break;
        }
    }

    _player.close();
    _active.store(false);
    set_status("Stopped");
}
