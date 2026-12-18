#include "protocol.hpp"

#include <sstream>

namespace ash {
namespace {

class ProtoReader {
public:
    ProtoReader(const uint8_t* data, size_t size) : _p(data), _n(size) {}

    bool eof() const { return _i >= _n; }
    size_t position() const { return _i; }
    void skip(size_t count) { _i = count > _n - _i ? _n : _i + count; }

    bool read_varint(uint64_t& value)
    {
        uint64_t result = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (_i >= _n) {
                return false;
            }
            uint8_t byte = _p[_i++];
            result |= uint64_t(byte & 0x7f) << shift;
            if ((byte & 0x80) == 0) {
                value = result;
                return true;
            }
        }
        return false;
    }

private:
    const uint8_t* _p;
    size_t _n;
    size_t _i = 0;
};

}  // namespace

int AudioFormat::bytes_per_sample() const
{
    switch (encoding) {
    case Encoding::pcm_8bit:
        return 1;
    case Encoding::pcm_16bit:
        return 2;
    case Encoding::pcm_24bit:
        return 3;
    case Encoding::pcm_32bit:
    case Encoding::pcm_float:
        return 4;
    case Encoding::invalid:
        break;
    }
    return 0;
}

int AudioFormat::block_align() const
{
    return bytes_per_sample() * channels;
}

std::string AudioFormat::to_string() const
{
    const char* name = "invalid";
    switch (encoding) {
    case Encoding::pcm_8bit:
        name = "pcm_u8";
        break;
    case Encoding::pcm_16bit:
        name = "pcm_s16le";
        break;
    case Encoding::pcm_24bit:
        name = "pcm_s24le";
        break;
    case Encoding::pcm_32bit:
        name = "pcm_s32le";
        break;
    case Encoding::pcm_float:
        name = "pcm_f32le";
        break;
    case Encoding::invalid:
        break;
    }

    std::ostringstream os;
    os << name << " " << sample_rate << " Hz, " << channels << " ch";
    return os.str();
}

std::optional<AudioFormat> parse_audio_format(const uint8_t* data, size_t size)
{
    ProtoReader reader(data, size);
    AudioFormat format;

    while (!reader.eof()) {
        uint64_t tag = 0;
        if (!reader.read_varint(tag)) {
            return std::nullopt;
        }

        const uint32_t field = uint32_t(tag >> 3);
        const uint32_t wire_type = uint32_t(tag & 0x7);

        if (wire_type == 0) {
            uint64_t value = 0;
            if (!reader.read_varint(value)) {
                return std::nullopt;
            }
            switch (field) {
            case 1:
                format.encoding = static_cast<AudioFormat::Encoding>(int32_t(value));
                break;
            case 2:
                format.channels = int32_t(value);
                break;
            case 3:
                format.sample_rate = int32_t(value);
                break;
            default:
                break;
            }
        } else if (wire_type == 2) {
            uint64_t length = 0;
            if (!reader.read_varint(length)) {
                return std::nullopt;
            }
            reader.skip(size_t(length));
        } else if (wire_type == 5) {
            reader.skip(4);
        } else if (wire_type == 1) {
            reader.skip(8);
        } else {
            return std::nullopt;
        }
    }

    if (format.channels <= 0 || format.sample_rate <= 0 || format.bytes_per_sample() == 0) {
        return std::nullopt;
    }
    return format;
}

}  // namespace ash
