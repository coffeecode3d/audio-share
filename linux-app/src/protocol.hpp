// Audio Share protocol helpers (wire-compatible with the Android client).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace ash {

// Commands are sent as little-endian uint32 values on the TCP control channel.
enum class Cmd : uint32_t {
    none = 0,
    get_format = 1,
    start_play = 2,
    heartbeat = 3,
};

struct AudioFormat {
    enum class Encoding : int32_t {
        invalid = 0,
        pcm_float = 1,  // ENCODING_PCM_FLOAT, 32-bit float LE
        pcm_8bit = 2,   // ENCODING_PCM_8BIT, unsigned 8-bit
        pcm_16bit = 3,  // ENCODING_PCM_16BIT, signed 16-bit LE
        pcm_24bit = 4,  // ENCODING_PCM_24BIT, signed 24-bit packed LE
        pcm_32bit = 5,  // ENCODING_PCM_32BIT, signed 32-bit LE
    };

    Encoding encoding = Encoding::invalid;
    int32_t channels = 0;
    int32_t sample_rate = 0;

    int bytes_per_sample() const;
    int block_align() const;
    std::string to_string() const;
};

// Parses the protobuf-serialized AudioFormat message sent by the server.
// Only the three scalar fields used by this app are decoded.
std::optional<AudioFormat> parse_audio_format(const uint8_t* data, size_t size);

}  // namespace ash
