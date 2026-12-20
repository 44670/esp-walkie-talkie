#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <driver/i2c_master.h>

class WalkieAudioBackend {
public:
    struct MicFrontendState {
        std::int32_t dc_offset = 0;
        std::array<std::int32_t, 2> prev_values{};
    };

    std::uint8_t volume = 7;

    virtual ~WalkieAudioBackend() = default;

    virtual const char* name() const = 0;
    virtual bool begin(i2c_master_bus_handle_t i2c_bus) = 0;
    virtual bool enter_tx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) = 0;
    virtual bool enter_rx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) = 0;
    virtual bool read_exact(void* data, std::size_t size_bytes, std::uint32_t timeout_ms) = 0;
    virtual bool write_exact(const void* data, std::size_t size_bytes, std::uint32_t timeout_ms) = 0;
    virtual void apply_mic_frontend(
        std::int16_t* samples,
        std::size_t sample_count,
        MicFrontendState& state) const = 0;
    virtual void apply_speaker_output(std::int16_t* samples, std::size_t sample_count) const = 0;
};

WalkieAudioBackend& walkie_audio_backend();
