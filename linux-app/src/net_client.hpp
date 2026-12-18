#pragma once

#include <cstdint>
#include <string>

#include "protocol.hpp"

namespace ash {

enum class ReadResult {
    ok,
    timeout,
    closed,
    error,
};

// TCP control channel + UDP audio socket, matching the Android NetClient.
class NetClient {
public:
    NetClient() = default;
    ~NetClient();

    NetClient(const NetClient&) = delete;
    NetClient& operator=(const NetClient&) = delete;

    bool connect_to(const std::string& host, uint16_t port, int timeout_ms, std::string& error);
    bool request_format(AudioFormat& format, int timeout_ms, std::string& error);
    bool start_play(int32_t& id, int timeout_ms, std::string& error);
    ReadResult read_cmd(Cmd& cmd, int timeout_ms, std::string& error);
    bool send_heartbeat(std::string& error);
    bool bind_udp(std::string& error);
    bool send_udp_id(int32_t id, std::string& error);

    int udp_fd() const { return _udp_fd; }
    int tcp_fd() const { return _tcp_fd; }

    void close();

private:
    bool read_exact(void* buffer, size_t count, int timeout_ms, std::string& error);
    bool write_all(const void* buffer, size_t count, std::string& error);

    int _tcp_fd = -1;
    int _udp_fd = -1;
    uint32_t _server_addr = 0;  // network byte order IPv4 address
    uint16_t _server_port = 0;  // host byte order
};

}  // namespace ash
