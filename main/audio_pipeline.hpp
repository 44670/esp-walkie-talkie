#pragma once

#include "audio_backend.hpp"
#include "radio_controls.hpp"
#include "sdkconfig.h"
#include "walkie_radio.hpp"

#include <array>
#include <cstdint>

#include <driver/i2c_master.h>

class WalkieAudioPipeline {
public:
    static constexpr std::uint16_t kSampleRateHz = 8000;

    struct Stats {
        std::uint32_t tx_frames = 0;
        std::uint32_t tx_failures = 0;
        std::uint32_t rx_frames = 0;
        std::uint32_t rx_played = 0;
        std::uint32_t rx_decode_errors = 0;
        std::uint32_t rx_audio_drops = 0;
        std::uint32_t lost_frames = 0;
    };

    bool begin(WalkieRadio* radio, i2c_master_bus_handle_t i2c_bus);
    void set_push_to_talk(bool enabled);
    void tick();
    void configure(const handset::Settings& settings) {
        backend_->volume = settings.volume;
        name_ = settings.name;
        beep_ = settings.beep;
    }
    const handset::Speaker& speaker() const { return speaker_; }
    void clear_speaker() {
        speaker_ = {};
        last_rssi_ = 0;
        have_last_rx_sequence_ = false;
    }

    bool transmitting() const {
        return transmitting_;
    }

    std::int8_t last_rssi() const {
        return last_rssi_;
    }

    std::uint16_t record_level() const {
        return record_level_;
    }

    std::uint32_t last_rx_sequence() const {
        return last_rx_sequence_;
    }

    const Stats& stats() const {
        return stats_;
    }

private:
    struct TxSessionStats {
        std::uint32_t frames = 0;
        std::uint32_t samples = 0;
        std::uint32_t read_timeouts = 0;
        std::uint32_t encode_failures = 0;
        std::uint32_t send_failures = 0;
        std::uint32_t raw_clipped_samples = 0;
        std::uint32_t processed_clipped_samples = 0;
        std::uint16_t raw_peak = 0;
        std::uint16_t processed_peak = 0;
        std::uint64_t raw_abs_sum = 0;
        std::uint64_t processed_abs_sum = 0;
    };

    static constexpr std::size_t kPlaybackBufferCount = 6;
    inline static std::array<std::int16_t, walkie::adpcm::kSamplesPerFrame> s_tx_pcm_{};
    inline static walkie::adpcm::Block s_tx_block_{};
    inline static walkie::adpcm::Block s_rx_block_{};
    inline static std::array<walkie::adpcm::Block, walkie::protocol::kBlocksPerPacket> s_tx_packet_blocks_{};
    inline static walkie::protocol::VoicePacket s_tx_voice_packet_{};
    inline static WalkieRadio::RxPacket s_rx_packet_{};
    inline static std::array<std::array<std::int16_t, walkie::adpcm::kSamplesPerFrame>, kPlaybackBufferCount>
        s_playback_buffers_{};
#if CONFIG_WALKIE_LOOPBACK_TEST
    static constexpr std::size_t kLoopbackSeconds = 3;
    static constexpr std::size_t kLoopbackMaxFrames =
        (kSampleRateHz * kLoopbackSeconds) / walkie::adpcm::kSamplesPerFrame;
    inline static std::array<walkie::adpcm::Block, kLoopbackMaxFrames> s_loopback_blocks_{};
#endif

    bool enter_tx_mode();
    bool enter_rx_mode();
    void service_tx();
    void service_rx();
    bool read_exact(void* data, std::size_t size_bytes, std::uint32_t timeout_ms);
    bool write_exact(const void* data, std::size_t size_bytes, std::uint32_t timeout_ms);
    void append_end_beep();
    void append_block();
    void flush_tx_packet();
    handset::Name name_{};
    handset::Speaker speaker_{};
    unsigned name_pair_ = 0;
    bool beep_ = false;
    void reset_tx_session_stats();
    void log_tx_session_stats() const;
#if CONFIG_WALKIE_LOOPBACK_TEST
    void reset_loopback_capture();
    void store_loopback_block(const walkie::adpcm::Block& block);
    bool play_next_loopback_block();
#endif

    WalkieRadio* radio_ = nullptr;
    WalkieAudioBackend* backend_ = nullptr;
    bool transmitting_ = false;
    std::uint32_t next_tx_sequence_ = 0;
    bool have_last_rx_sequence_ = false;
    std::uint32_t last_rx_sequence_ = 0;
    std::int8_t last_rssi_ = 0;
    std::uint16_t record_level_ = 0;
    WalkieAudioBackend::MicFrontendState mic_frontend_state_{};
    std::uint8_t mic_warmup_frames_ = 0;
    std::size_t tx_packet_block_count_ = 0;
    std::size_t playback_write_index_ = 0;
#if CONFIG_WALKIE_LOOPBACK_TEST
    std::size_t loopback_write_index_ = 0;
    std::size_t loopback_frame_count_ = 0;
    std::size_t loopback_play_index_ = 0;
    std::size_t loopback_play_remaining_ = 0;
#endif
    Stats stats_{};
    TxSessionStats tx_session_stats_{};
};
