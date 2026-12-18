#include "player.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <limits>
#include <vector>

namespace ash {
namespace {

// Minimal ALSA declarations. We deliberately avoid <alsa/asoundlib.h> so the
// binary can be cross-compiled for ARM without an ARM ALSA sysroot: the library
// is opened with dlopen() at runtime.
//
// The enum values below are stable parts of ALSA's ABI.
constexpr int kAlsaStreamPlayback = 0;
constexpr int kAlsaAccessRwInterleaved = 3;

constexpr int kAlsaFormatU8 = 1;
constexpr int kAlsaFormatS16Le = 2;
constexpr int kAlsaFormatS32Le = 10;
constexpr int kAlsaFormatFloatLe = 14;
constexpr int kAlsaFormatS24_3Le = 32;

struct AlsaApi {
    using Pcm = void;

    void* handle = nullptr;
    int (*pcm_open)(Pcm**, const char*, int, int) = nullptr;
    int (*pcm_set_params)(Pcm*, int, int, unsigned int, unsigned int, int, unsigned int) = nullptr;
    long (*pcm_writei)(Pcm*, const void*, unsigned long) = nullptr;
    int (*pcm_recover)(Pcm*, int, int) = nullptr;
    int (*pcm_close)(Pcm*) = nullptr;
    const char* (*strerror)(int) = nullptr;
    int (*lib_error_set_handler)(void (*)(const char*, int, const char*, int, const char*, ...)) = nullptr;

    bool load(std::string& error)
    {
        for (const char* name : { "libasound.so.2", "libasound.so" }) {
            handle = ::dlopen(name, RTLD_NOW | RTLD_LOCAL);
            if (handle) {
                break;
            }
        }
        if (!handle) {
            error = "cannot load libasound (is ALSA installed?): ";
            error += ::dlerror() ? ::dlerror() : "unknown error";
            return false;
        }

        pcm_open = reinterpret_cast<decltype(pcm_open)>(::dlsym(handle, "snd_pcm_open"));
        pcm_set_params = reinterpret_cast<decltype(pcm_set_params)>(::dlsym(handle, "snd_pcm_set_params"));
        pcm_writei = reinterpret_cast<decltype(pcm_writei)>(::dlsym(handle, "snd_pcm_writei"));
        pcm_recover = reinterpret_cast<decltype(pcm_recover)>(::dlsym(handle, "snd_pcm_recover"));
        pcm_close = reinterpret_cast<decltype(pcm_close)>(::dlsym(handle, "snd_pcm_close"));
        strerror = reinterpret_cast<decltype(strerror)>(::dlsym(handle, "snd_strerror"));
        lib_error_set_handler = reinterpret_cast<decltype(lib_error_set_handler)>(::dlsym(handle, "snd_lib_error_set_handler"));

        if (!pcm_open || !pcm_set_params || !pcm_writei || !pcm_recover || !pcm_close || !strerror) {
            error = "libasound is missing required symbols";
            return false;
        }
        return true;
    }

    std::string error_string(int code) const
    {
        return strerror ? std::string(strerror(code)) : ("ALSA error " + std::to_string(code));
    }

    void unload()
    {
        if (handle) {
            ::dlclose(handle);
            handle = nullptr;
        }
    }
};

int alsa_format_for(AudioFormat::Encoding encoding)
{
    switch (encoding) {
    case AudioFormat::Encoding::pcm_8bit:
        return kAlsaFormatU8;
    case AudioFormat::Encoding::pcm_16bit:
        return kAlsaFormatS16Le;
    case AudioFormat::Encoding::pcm_24bit:
        return kAlsaFormatS24_3Le;
    case AudioFormat::Encoding::pcm_32bit:
        return kAlsaFormatS32Le;
    case AudioFormat::Encoding::pcm_float:
        return kAlsaFormatFloatLe;
    case AudioFormat::Encoding::invalid:
        break;
    }
    return -1;
}

// Used only while probing fallback devices, so a missing plugin does not spam
// the terminal with ALSA error lines.
void silent_alsa_error(const char*, int, const char*, int, const char*, ...) {}

template <typename T>
T clamp_cast(double value)
{
    const double lo = double(std::numeric_limits<T>::min());
    const double hi = double(std::numeric_limits<T>::max());
    return T(std::clamp(value, lo, hi));
}

}  // namespace

struct Player::Impl {
    AlsaApi alsa;
    AlsaApi::Pcm* pcm = nullptr;
    std::FILE* file = nullptr;
    std::vector<uint8_t> scratch;
};

Player::Player() : _impl(std::make_unique<Impl>()) {}

Player::~Player()
{
    close();
}

bool Player::is_file_sink() const
{
    return _impl->file != nullptr;
}

bool Player::open(const AudioFormat& format, const std::string& device, int latency_ms,
                  const std::string& output_file, std::string& error)
{
    close();
    _format = format;

    if (!output_file.empty()) {
        _impl->file = output_file == "-" ? stdout : std::fopen(output_file.c_str(), "wb");
        if (!_impl->file) {
            error = "cannot open output file " + output_file + ": " + std::strerror(errno);
            return false;
        }
        return true;
    }

    if (!_impl->alsa.load(error)) {
        return false;
    }

    const int alsa_format = alsa_format_for(format.encoding);
    if (alsa_format < 0) {
        error = "unsupported audio encoding";
        return false;
    }

    // On most modern systems ALSA's implicit "default" points straight at the
    // hardware card, bypassing PipeWire/PulseAudio - which means system volume
    // and headphone/jack routing are ignored. When the caller asks for
    // "default", prefer the PipeWire/Pulse ALSA plugins and only fall back to
    // the raw default if neither is available.
    std::vector<std::string> candidates;
    if (device.empty() || device == "default") {
        candidates = { "pipewire", "pulse", "default" };
    } else {
        candidates = { device };
    }

    const bool probing = candidates.size() > 1;
    if (probing && _impl->alsa.lib_error_set_handler) {
        _impl->alsa.lib_error_set_handler(silent_alsa_error);
    }

    const unsigned int latency_us = unsigned(std::clamp(latency_ms, 20, 2000)) * 1000u;
    std::string last_error;
    bool opened = false;

    for (const std::string& dev : candidates) {
        int rc = _impl->alsa.pcm_open(&_impl->pcm, dev.c_str(), kAlsaStreamPlayback, 0);
        if (rc < 0) {
            last_error = "cannot open ALSA device '" + dev + "': " + _impl->alsa.error_string(rc);
            _impl->pcm = nullptr;
            continue;
        }

        rc = _impl->alsa.pcm_set_params(_impl->pcm, alsa_format, kAlsaAccessRwInterleaved,
                                       unsigned(format.channels), unsigned(format.sample_rate),
                                       1, latency_us);
        if (rc < 0) {
            last_error = "cannot configure ALSA device '" + dev + "': " + _impl->alsa.error_string(rc);
            _impl->alsa.pcm_close(_impl->pcm);
            _impl->pcm = nullptr;
            continue;
        }

        opened = true;
        break;
    }

    if (probing && _impl->alsa.lib_error_set_handler) {
        _impl->alsa.lib_error_set_handler(nullptr);
    }

    if (!opened) {
        error = last_error.empty() ? "cannot open an audio output" : last_error;
        return false;
    }

    return true;
}

bool Player::write(const uint8_t* data, size_t size, std::string& error)
{
    if (size == 0) {
        return true;
    }

    const int bytes_per_sample = _format.bytes_per_sample();
    const int block_align = _format.block_align();
    if (bytes_per_sample <= 0 || block_align <= 0) {
        error = "invalid audio format";
        return false;
    }

    const float gain = _muted.load() ? 0.0f : std::pow(10.0f, _gain_db.load() / 20.0f);
    const uint8_t* payload = data;
    size_t payload_size = size;

    if (gain != 1.0f) {
        _impl->scratch.assign(data, data + size);
        payload = _impl->scratch.data();
        payload_size = _impl->scratch.size();
        const size_t samples = payload_size / size_t(bytes_per_sample);

        for (size_t i = 0; i < samples; ++i) {
            uint8_t* p = _impl->scratch.data() + i * size_t(bytes_per_sample);
            switch (_format.encoding) {
            case AudioFormat::Encoding::pcm_8bit: {
                const int value = 128 + int((int(p[0]) - 128) * gain);
                p[0] = uint8_t(std::clamp(value, 0, 255));
                break;
            }
            case AudioFormat::Encoding::pcm_16bit: {
                int16_t value;
                std::memcpy(&value, p, sizeof(value));
                value = clamp_cast<int16_t>(double(value) * double(gain));
                std::memcpy(p, &value, sizeof(value));
                break;
            }
            case AudioFormat::Encoding::pcm_24bit: {
                int32_t value = int32_t(uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16));
                if (value & 0x800000) {
                    value |= int32_t(0xff000000);
                }
                value = int32_t(std::clamp(double(value) * double(gain), -8388608.0, 8388607.0));
                p[0] = uint8_t(value);
                p[1] = uint8_t(value >> 8);
                p[2] = uint8_t(value >> 16);
                break;
            }
            case AudioFormat::Encoding::pcm_32bit: {
                int32_t value;
                std::memcpy(&value, p, sizeof(value));
                value = clamp_cast<int32_t>(double(value) * double(gain));
                std::memcpy(p, &value, sizeof(value));
                break;
            }
            case AudioFormat::Encoding::pcm_float: {
                float value;
                std::memcpy(&value, p, sizeof(value));
                value = std::clamp(value * gain, -1.0f, 1.0f);
                std::memcpy(p, &value, sizeof(value));
                break;
            }
            case AudioFormat::Encoding::invalid:
                break;
            }
        }
    }

    if (_impl->file) {
        const size_t written = std::fwrite(payload, 1, payload_size, _impl->file);
        if (written != payload_size) {
            error = "short write to output file";
            return false;
        }
        std::fflush(_impl->file);
        return true;
    }

    if (!_impl->pcm) {
        error = "player is not open";
        return false;
    }

    const size_t frames = payload_size / size_t(block_align);
    size_t done = 0;
    while (done < frames) {
        long n = _impl->alsa.pcm_writei(_impl->pcm, payload + done * size_t(block_align),
                                       (unsigned long)(frames - done));
        if (n < 0) {
            const int rc = _impl->alsa.pcm_recover(_impl->pcm, int(n), 1);
            if (rc < 0) {
                error = "ALSA write failed: " + _impl->alsa.error_string(rc);
                return false;
            }
            continue;
        }
        done += size_t(n);
    }
    return true;
}

void Player::close()
{
    if (_impl->pcm) {
        _impl->alsa.pcm_close(_impl->pcm);
        _impl->pcm = nullptr;
    }
    if (_impl->file) {
        if (_impl->file != stdout) {
            std::fclose(_impl->file);
        } else {
            std::fflush(_impl->file);
        }
        _impl->file = nullptr;
    }
    _impl->alsa.unload();
}

}  // namespace ash
