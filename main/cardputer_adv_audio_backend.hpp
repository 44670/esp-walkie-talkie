#pragma once

#include "audio_backend.hpp"

#include <driver/i2s_std.h>

class CardputerAdvAudioBackend final : public WalkieAudioBackend {
public:
    const char* name() const override;
    bool begin(i2c_master_bus_handle_t i2c_bus) override;
    bool enter_tx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) override;
    bool enter_rx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) override;
    bool read_exact(void* data, std::size_t size_bytes, std::uint32_t timeout_ms) override;
    bool write_exact(const void* data, std::size_t size_bytes, std::uint32_t timeout_ms) override;
    void apply_mic_frontend(
        std::int16_t* samples,
        std::size_t sample_count,
        MicFrontendState& state) const override;
    void apply_speaker_output(std::int16_t* samples, std::size_t sample_count) const override;

private:
    bool enable_codec_mic(bool enabled);
    bool enable_codec_speaker(bool enabled);
    bool init_mic_i2s(std::uint32_t sample_rate_hz, std::size_t frame_samples);
    bool init_speaker_i2s(std::uint32_t sample_rate_hz, std::size_t frame_samples);
    void shutdown_mic_i2s();
    void shutdown_speaker_i2s();

    i2c_master_dev_handle_t codec_dev_ = nullptr;
    i2s_chan_handle_t mic_chan_ = nullptr;
    i2s_chan_handle_t speaker_chan_ = nullptr;
};
