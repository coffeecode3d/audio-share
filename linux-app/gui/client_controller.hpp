#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "player.hpp"

// Owns the network/playback session on a worker thread and exposes a
// thread-safe status string for the GTK main loop to poll.
class ClientController {
public:
    ClientController();
    ~ClientController();

    ClientController(const ClientController&) = delete;
    ClientController& operator=(const ClientController&) = delete;

    void start(const std::string& host, int port, const std::string& device, int latency_ms);
    void stop();

    bool active() const { return _active.load(); }
    std::string status();

    void set_gain_db(float db) { _player.set_gain_db(db); }
    float gain_db() const { return _player.gain_db(); }
    void set_muted(bool muted) { _player.set_muted(muted); }
    bool muted() const { return _player.muted(); }

    void set_auto_reconnect(bool enabled) { _auto_reconnect.store(enabled); }
    void set_retry_delay(int seconds) { _retry_delay.store(seconds); }

private:
    void worker(std::string host, int port, std::string device, int latency_ms);
    void set_status(std::string text);
    // Sleeps for the given number of seconds, returning false if stop was requested.
    bool wait_for(int seconds);

    std::thread _thread;
    std::atomic<bool> _stop { false };
    std::atomic<bool> _active { false };
    std::atomic<bool> _auto_reconnect { true };
    std::atomic<int> _retry_delay { 2 };

    std::mutex _mutex;
    std::string _status = "Stopped";

    // Gain/mute are atomics; the rest of the player is only used by the worker.
    ash::Player _player;
};
