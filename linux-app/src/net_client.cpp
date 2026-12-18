#include "net_client.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace ash {
namespace {

int64_t monotonic_ms()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string system_error(const char* what)
{
    return std::string(what) + ": " + std::strerror(errno);
}

void put_u32_le(uint8_t* out, uint32_t value)
{
    out[0] = uint8_t(value);
    out[1] = uint8_t(value >> 8);
    out[2] = uint8_t(value >> 16);
    out[3] = uint8_t(value >> 24);
}

uint32_t get_u32_le(const uint8_t* in)
{
    return uint32_t(in[0]) | (uint32_t(in[1]) << 8) | (uint32_t(in[2]) << 16) | (uint32_t(in[3]) << 24);
}

}  // namespace

NetClient::~NetClient()
{
    close();
}

bool NetClient::connect_to(const std::string& host, uint16_t port, int timeout_ms, std::string& error)
{
    close();

    addrinfo hints {};
    hints.ai_family = AF_INET;  // the Android client and server use IPv4
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* result = nullptr;
    const std::string service = std::to_string(port);
    int rc = ::getaddrinfo(host.c_str(), service.c_str(), &hints, &result);
    if (rc != 0 || result == nullptr) {
        error = "cannot resolve " + host + ": " + gai_strerror(rc);
        return false;
    }

    int fd = ::socket(result->ai_family, result->ai_socktype, result->ai_protocol);
    if (fd < 0) {
        error = system_error("socket");
        ::freeaddrinfo(result);
        return false;
    }

    const int flags = ::fcntl(fd, F_GETFL, 0);
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    rc = ::connect(fd, result->ai_addr, result->ai_addrlen);
    if (rc < 0 && errno != EINPROGRESS) {
        error = system_error("connect");
        ::close(fd);
        ::freeaddrinfo(result);
        return false;
    }

    if (rc < 0) {
        pollfd pfd {};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int ready = ::poll(&pfd, 1, timeout_ms);
        if (ready == 0) {
            error = "connection timed out";
            ::close(fd);
            ::freeaddrinfo(result);
            return false;
        }
        if (ready < 0) {
            error = system_error("poll");
            ::close(fd);
            ::freeaddrinfo(result);
            return false;
        }
        int so_error = 0;
        socklen_t len = sizeof(so_error);
        ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len);
        if (so_error != 0) {
            error = std::string("connect: ") + std::strerror(so_error);
            ::close(fd);
            ::freeaddrinfo(result);
            return false;
        }
    }

    ::fcntl(fd, F_SETFL, flags);

    int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    auto* addr = reinterpret_cast<sockaddr_in*>(result->ai_addr);
    _server_addr = addr->sin_addr.s_addr;
    _server_port = port;
    _tcp_fd = fd;

    ::freeaddrinfo(result);
    return true;
}

bool NetClient::read_exact(void* buffer, size_t count, int timeout_ms, std::string& error)
{
    auto* out = static_cast<uint8_t*>(buffer);
    size_t done = 0;
    const int64_t deadline = monotonic_ms() + timeout_ms;

    while (done < count) {
        int64_t remaining = deadline - monotonic_ms();
        if (remaining <= 0) {
            error = "read timed out";
            return false;
        }

        pollfd pfd {};
        pfd.fd = _tcp_fd;
        pfd.events = POLLIN;
        int ready = ::poll(&pfd, 1, int(remaining));
        if (ready == 0) {
            error = "read timed out";
            return false;
        }
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = system_error("poll");
            return false;
        }

        ssize_t n = ::recv(_tcp_fd, out + done, count - done, 0);
        if (n == 0) {
            error = "connection closed by server";
            return false;
        }
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            error = system_error("recv");
            return false;
        }
        done += size_t(n);
    }
    return true;
}

bool NetClient::write_all(const void* buffer, size_t count, std::string& error)
{
    const auto* in = static_cast<const uint8_t*>(buffer);
    size_t done = 0;
    while (done < count) {
        ssize_t n = ::send(_tcp_fd, in + done, count - done, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = system_error("send");
            return false;
        }
        done += size_t(n);
    }
    return true;
}

bool NetClient::request_format(AudioFormat& format, int timeout_ms, std::string& error)
{
    uint8_t cmd[4];
    put_u32_le(cmd, uint32_t(Cmd::get_format));

    int64_t deadline = monotonic_ms() + timeout_ms;

    if (!write_all(cmd, sizeof(cmd), error)) {
        return false;
    }

    uint8_t reply[4];
    if (!read_exact(reply, sizeof(reply), timeout_ms, error)) {
        return false;
    }
    if (get_u32_le(reply) != uint32_t(Cmd::get_format)) {
        error = "unexpected reply to get_format";
        return false;
    }

    if (!read_exact(reply, sizeof(reply), int(deadline - monotonic_ms()), error)) {
        return false;
    }
    const uint32_t size = get_u32_le(reply);
    if (size == 0 || size > 1024 * 1024) {
        error = "invalid audio format size";
        return false;
    }

    std::vector<uint8_t> payload(size);
    if (!read_exact(payload.data(), payload.size(), int(deadline - monotonic_ms()), error)) {
        return false;
    }

    auto parsed = parse_audio_format(payload.data(), payload.size());
    if (!parsed) {
        error = "cannot parse audio format";
        return false;
    }
    format = *parsed;
    return true;
}

bool NetClient::start_play(int32_t& id, int timeout_ms, std::string& error)
{
    uint8_t cmd[4];
    put_u32_le(cmd, uint32_t(Cmd::start_play));
    if (!write_all(cmd, sizeof(cmd), error)) {
        return false;
    }

    uint8_t reply[4];
    if (!read_exact(reply, sizeof(reply), timeout_ms, error)) {
        return false;
    }
    if (get_u32_le(reply) != uint32_t(Cmd::start_play)) {
        error = "unexpected reply to start_play";
        return false;
    }

    if (!read_exact(reply, sizeof(reply), timeout_ms, error)) {
        return false;
    }
    id = int32_t(get_u32_le(reply));
    if (id <= 0) {
        error = "server returned an invalid session id";
        return false;
    }
    return true;
}

ReadResult NetClient::read_cmd(Cmd& cmd, int timeout_ms, std::string& error)
{
    uint8_t buffer[4];
    const int64_t deadline = monotonic_ms() + timeout_ms;

    while (true) {
        int64_t remaining = deadline - monotonic_ms();
        if (remaining <= 0) {
            return ReadResult::timeout;
        }

        pollfd pfd {};
        pfd.fd = _tcp_fd;
        pfd.events = POLLIN;
        int ready = ::poll(&pfd, 1, int(remaining));
        if (ready == 0) {
            return ReadResult::timeout;
        }
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = system_error("poll");
            return ReadResult::error;
        }
        break;
    }

    ssize_t n = ::recv(_tcp_fd, buffer, sizeof(buffer), MSG_WAITALL);
    if (n == 0) {
        error = "connection closed by server";
        return ReadResult::closed;
    }
    if (n < 0) {
        if (errno == EINTR) {
            return ReadResult::timeout;
        }
        error = system_error("recv");
        return ReadResult::error;
    }
    if (n != ssize_t(sizeof(buffer))) {
        error = "short read on control channel";
        return ReadResult::error;
    }

    const uint32_t value = get_u32_le(buffer);
    if (value > uint32_t(Cmd::heartbeat)) {
        error = "unknown command from server";
        return ReadResult::error;
    }
    cmd = Cmd(value);
    return ReadResult::ok;
}

bool NetClient::send_heartbeat(std::string& error)
{
    uint8_t cmd[4];
    put_u32_le(cmd, uint32_t(Cmd::heartbeat));
    return write_all(cmd, sizeof(cmd), error);
}

bool NetClient::bind_udp(std::string& error)
{
    sockaddr_in local {};
    socklen_t len = sizeof(local);
    if (::getsockname(_tcp_fd, reinterpret_cast<sockaddr*>(&local), &len) < 0) {
        error = system_error("getsockname");
        return false;
    }

    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        error = system_error("udp socket");
        return false;
    }

    local.sin_port = 0;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) < 0) {
        error = system_error("udp bind");
        ::close(fd);
        return false;
    }

    _udp_fd = fd;
    return true;
}

bool NetClient::send_udp_id(int32_t id, std::string& error)
{
    sockaddr_in server {};
    server.sin_family = AF_INET;
    server.sin_addr.s_addr = _server_addr;
    server.sin_port = htons(_server_port);

    uint8_t payload[4];
    put_u32_le(payload, uint32_t(id));

    ssize_t n = ::sendto(_udp_fd, payload, sizeof(payload), 0, reinterpret_cast<sockaddr*>(&server), sizeof(server));
    if (n != ssize_t(sizeof(payload))) {
        error = system_error("udp sendto");
        return false;
    }
    return true;
}

void NetClient::close()
{
    if (_udp_fd >= 0) {
        ::close(_udp_fd);
        _udp_fd = -1;
    }
    if (_tcp_fd >= 0) {
        ::shutdown(_tcp_fd, SHUT_RDWR);
        ::close(_tcp_fd);
        _tcp_fd = -1;
    }
}

}  // namespace ash
