#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "protocol.hpp"

namespace ash {

// Plays the raw PCM stream received from the server.
//
// ALSA is loaded at runtime with dlopen(), so the binary only needs libasound
// to be installed on the target machine, not at build time. This is what makes
// cross-compiling for ARM (or any other architecture) painless.
class Player {
public:
    Player();
    ~Player();

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // output_file: when non-empty, raw PCM is written there ("-" = stdout)
    // instead of being played through ALSA.
    bool open(const AudioFormat& format, const std::string& device, int latency_ms,
              const std::string& output_file, std::string& error);
    bool write(const uint8_t* data, size_t size, std::string& error);
    void close();

    void set_gain_db(float db) { _gain_db.store(db); }
    float gain_db() const { return _gain_db.load(); }
    void set_muted(bool muted) { _muted.store(muted); }
    bool muted() const { return _muted.load(); }

    const AudioFormat& format() const { return _format; }
    bool is_file_sink() const;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
    AudioFormat _format;
    std::atomic<float> _gain_db { 0.0f };
    std::atomic<bool> _muted { false };
};

}  // namespace ash
