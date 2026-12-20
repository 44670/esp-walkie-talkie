#include "audio_pipeline.hpp"

#include <cinttypes>
#include <limits>

#include <esp_log.h>

#include <freertos/task.h>

namespace {

constexpr const char* kTag = "audio_pipeline";
constexpr std::uint8_t kMicStartupDiscardFrames = 4;

struct PcmFrameStats {
    std::uint16_t peak = 0;
    std::uint32_t clipped_samples = 0;
    std::uint64_t abs_sum = 0;
};

PcmFrameStats analyze_pcm_frame(const std::int16_t* samples, std::size_t sample_count) {
    PcmFrameStats stats{};
    if (samples == nullptr || sample_count == 0) {
        return stats;
    }

    for (std::size_t i = 0; i < sample_count; ++i) {
        const int sample = samples[i];
        const std::uint16_t magnitude =
            (sample >= 0) ? static_cast<std::uint16_t>(sample)
                          : static_cast<std::uint16_t>(
                                (sample == std::numeric_limits<std::int16_t>::min()) ? 32767 : -sample);
        if (magnitude > stats.peak) {
            stats.peak = magnitude;
        }
        if (magnitude >= 32767U) {
            ++stats.clipped_samples;
        }
        stats.abs_sum += magnitude;
    }

    return stats;
}

std::uint32_t peak_percent(std::uint16_t peak) {
    return (static_cast<std::uint32_t>(peak) * 100U + 163U) / 32767U;
}

std::uint32_t level_percent(std::uint64_t abs_sum, std::uint32_t samples) {
    if (samples == 0) {
        return 0;
    }
    const std::uint64_t avg_abs = abs_sum / samples;
    return static_cast<std::uint32_t>((avg_abs * 100U + 163U) / 32767U);
}

}  // namespace

bool WalkieAudioPipeline::begin(WalkieRadio* radio, i2c_master_bus_handle_t i2c_bus) {
    radio_ = radio;
    backend_ = &walkie_audio_backend();
    stats_ = {};
    next_tx_sequence_ = 0;
    have_last_rx_sequence_ = false;
    last_rx_sequence_ = 0;
    last_rssi_ = 0;
    record_level_ = 0;
    mic_frontend_state_ = {};
    mic_warmup_frames_ = 0;
    tx_packet_block_count_ = 0;
    playback_write_index_ = 0;
    transmitting_ = false;
    tx_session_stats_ = {};
#if CONFIG_WALKIE_LOOPBACK_TEST
    reset_loopback_capture();
    loopback_play_index_ = 0;
    loopback_play_remaining_ = 0;
#endif
    if (backend_ == nullptr) {
        ESP_LOGE(kTag, "audio backend not available");
        return false;
    }
    if (!backend_->begin(i2c_bus)) {
        return false;
    }
    ESP_LOGI(kTag, "using audio backend: %s", backend_->name());

    return enter_rx_mode();
}

void WalkieAudioPipeline::set_push_to_talk(bool enabled) {
    if (enabled == transmitting_) {
        return;
    }

    if (enabled) {
#if CONFIG_WALKIE_LOOPBACK_TEST
        reset_loopback_capture();
        loopback_play_index_ = 0;
        loopback_play_remaining_ = 0;
#endif
        tx_packet_block_count_ = 0;
        mic_frontend_state_ = {};
        mic_warmup_frames_ = kMicStartupDiscardFrames;
        name_pair_ = 0;
        reset_tx_session_stats();
        enter_tx_mode();
    } else {
#if !CONFIG_WALKIE_LOOPBACK_TEST
        if (beep_ && tx_session_stats_.frames > 0) {
            append_end_beep();
        }
        flush_tx_packet();
#endif
        if (!enter_rx_mode()) {
            return;
        }
        log_tx_session_stats();
#if CONFIG_WALKIE_LOOPBACK_TEST
        loopback_play_index_ = (loopback_frame_count_ == kLoopbackMaxFrames) ? loopback_write_index_ : 0;
        loopback_play_remaining_ = loopback_frame_count_;
#endif
        record_level_ = 0;
    }
}

void WalkieAudioPipeline::tick() {
    if (transmitting_) {
        service_tx();
    } else {
        service_rx();
    }
}

bool WalkieAudioPipeline::enter_tx_mode() {
    if (transmitting_) {
        return true;
    }
    if (backend_ == nullptr) {
        return false;
    }

    if (radio_ != nullptr) {
        radio_->set_receive_enabled(false);
    }
    if (!backend_->enter_tx_mode(kSampleRateHz, s_tx_pcm_.size())) {
        return false;
    }
    transmitting_ = true;
    return true;
}

bool WalkieAudioPipeline::enter_rx_mode() {
    if (backend_ == nullptr) {
        return false;
    }
    record_level_ = 0;
    if (!backend_->enter_rx_mode(kSampleRateHz, s_tx_pcm_.size())) {
        return false;
    }

    if (radio_ != nullptr) {
        radio_->set_receive_enabled(true);
    }
    transmitting_ = false;
    return true;
}

void WalkieAudioPipeline::service_tx() {
    if (backend_ == nullptr) {
        return;
    }

    if (!read_exact(s_tx_pcm_.data(), s_tx_pcm_.size() * sizeof(s_tx_pcm_[0]), 30)) {
        ++tx_session_stats_.read_timeouts;
        return;
    }

    const auto raw_stats = analyze_pcm_frame(s_tx_pcm_.data(), s_tx_pcm_.size());
    backend_->apply_mic_frontend(s_tx_pcm_.data(), s_tx_pcm_.size(), mic_frontend_state_);
    const auto processed_stats = analyze_pcm_frame(s_tx_pcm_.data(), s_tx_pcm_.size());
    record_level_ = processed_stats.peak;

    if (mic_warmup_frames_ != 0) {
        --mic_warmup_frames_;
        record_level_ = 0;
        return;
    }

    tx_session_stats_.samples += s_tx_pcm_.size();
    tx_session_stats_.raw_abs_sum += raw_stats.abs_sum;
    tx_session_stats_.processed_abs_sum += processed_stats.abs_sum;
    tx_session_stats_.raw_clipped_samples += raw_stats.clipped_samples;
    tx_session_stats_.processed_clipped_samples += processed_stats.clipped_samples;
    if (raw_stats.peak > tx_session_stats_.raw_peak) {
        tx_session_stats_.raw_peak = raw_stats.peak;
    }
    if (processed_stats.peak > tx_session_stats_.processed_peak) {
        tx_session_stats_.processed_peak = processed_stats.peak;
    }

    if (!walkie::adpcm::encode_block(s_tx_pcm_.data(), s_tx_pcm_.size(), s_tx_block_)) {
        ++stats_.tx_failures;
        ++tx_session_stats_.encode_failures;
        return;
    }

#if CONFIG_WALKIE_LOOPBACK_TEST
    store_loopback_block(s_tx_block_);
#else
    if (radio_ == nullptr) {
        ++stats_.tx_failures;
        return;
    }

    append_block();
#endif

    ++stats_.tx_frames;
    ++tx_session_stats_.frames;
}

void WalkieAudioPipeline::service_rx() {
    if (backend_ == nullptr) {
        return;
    }

#if CONFIG_WALKIE_LOOPBACK_TEST
    if (play_next_loopback_block()) {
        return;
    }
#endif
    if (radio_ == nullptr) {
        return;
    }

    // Return to keyboard polling between packets even during continuous playback.
    if (radio_->receive(s_rx_packet_, 2)) {
        const auto& packet = s_rx_packet_.packet;
        const std::uint32_t block_count = packet.block_count;

        stats_.rx_frames += block_count;
        last_rssi_ = s_rx_packet_.rssi;

        if (speaker_.address != s_rx_packet_.sender) have_last_rx_sequence_ = false;
        if (have_last_rx_sequence_) {
            const std::uint32_t expected = last_rx_sequence_ + 1;
            if (packet.sequence != expected) speaker_.expected = 0;
            if (packet.sequence > expected) {
                stats_.lost_frames += (packet.sequence - expected);
            }
        }
        speaker_.receive(s_rx_packet_.sender, packet.flags);
        have_last_rx_sequence_ = true;
        last_rx_sequence_ = packet.sequence + block_count - 1;

        for (std::size_t block_index = 0; block_index < block_count; ++block_index) {
            if (!walkie::protocol::extract_block(packet, block_index, s_rx_block_)) {
                ++stats_.rx_decode_errors;
                continue;
            }

            auto& playback = s_playback_buffers_[playback_write_index_];
            if (!walkie::adpcm::decode_block(s_rx_block_, playback.data(), playback.size())) {
                ++stats_.rx_decode_errors;
                continue;
            }
            backend_->apply_speaker_output(playback.data(), playback.size());

            if (!write_exact(playback.data(), playback.size() * sizeof(playback[0]), 30)) {
                ++stats_.rx_audio_drops;
                continue;
            }

            ++stats_.rx_played;
            playback_write_index_ = (playback_write_index_ + 1) % s_playback_buffers_.size();
        }
    }
}

#if CONFIG_WALKIE_LOOPBACK_TEST
void WalkieAudioPipeline::reset_loopback_capture() {
    loopback_write_index_ = 0;
    loopback_frame_count_ = 0;
}

void WalkieAudioPipeline::store_loopback_block(const walkie::adpcm::Block& block) {
    s_loopback_blocks_[loopback_write_index_] = block;
    loopback_write_index_ = (loopback_write_index_ + 1) % kLoopbackMaxFrames;
    if (loopback_frame_count_ < kLoopbackMaxFrames) {
        ++loopback_frame_count_;
    }
}

bool WalkieAudioPipeline::play_next_loopback_block() {
    if (loopback_play_remaining_ == 0) {
        return false;
    }

    auto& playback = s_playback_buffers_[playback_write_index_];
    if (!walkie::adpcm::decode_block(s_loopback_blocks_[loopback_play_index_], playback.data(), playback.size())) {
        ++stats_.rx_decode_errors;
        loopback_play_index_ = (loopback_play_index_ + 1) % kLoopbackMaxFrames;
        --loopback_play_remaining_;
        return true;
    }
    backend_->apply_speaker_output(playback.data(), playback.size());

    if (!write_exact(playback.data(), playback.size() * sizeof(playback[0]), 30)) {
        ++stats_.rx_audio_drops;
        return true;
    }

    ++stats_.rx_played;
    playback_write_index_ = (playback_write_index_ + 1) % s_playback_buffers_.size();
    loopback_play_index_ = (loopback_play_index_ + 1) % kLoopbackMaxFrames;
    --loopback_play_remaining_;
    return true;
}
#endif

bool WalkieAudioPipeline::read_exact(void* data, std::size_t size_bytes, std::uint32_t timeout_ms) {
    if (backend_ == nullptr || data == nullptr || size_bytes == 0) {
        return false;
    }
    return backend_->read_exact(data, size_bytes, timeout_ms);
}

bool WalkieAudioPipeline::write_exact(const void* data, std::size_t size_bytes, std::uint32_t timeout_ms) {
    if (backend_ == nullptr || data == nullptr || size_bytes == 0) {
        return false;
    }
    return backend_->write_exact(data, size_bytes, timeout_ms);
}

void WalkieAudioPipeline::append_end_beep() {
    // One cycle of a 1 kHz tone at 8 kHz.
    constexpr std::array<std::int16_t, 8> cycle{0, 1800, 2550, 1800, 0, -1800, -2550, -1800};
    for (std::size_t i = 0; i < s_tx_pcm_.size(); ++i) {
        s_tx_pcm_[i] = cycle[i % cycle.size()];
    }

    // Repeat the same 20 ms block three times for a 60 ms beep.
    if (!walkie::adpcm::encode_block(s_tx_pcm_.data(), s_tx_pcm_.size(), s_tx_block_)) {
        return;
    }
    for (int i = 0; i < 3; ++i) {
        append_block();
    }
}

void WalkieAudioPipeline::append_block() {
    s_tx_packet_blocks_[tx_packet_block_count_++] = s_tx_block_;
    if (tx_packet_block_count_ == walkie::protocol::kBlocksPerPacket) flush_tx_packet();
}

void WalkieAudioPipeline::flush_tx_packet() {
    if (tx_packet_block_count_ == 0) {
        return;
    }

    const std::size_t block_count = tx_packet_block_count_;
    const bool packet_ready = walkie::protocol::fill_voice_packet(
        s_tx_voice_packet_,
        next_tx_sequence_,
        s_tx_packet_blocks_.data(),
        block_count);
    s_tx_voice_packet_.flags = handset::next_name_pair(name_, name_pair_);
    const bool sent = packet_ready && radio_ != nullptr && radio_->send_voice(s_tx_voice_packet_);
    if (!sent) {
        stats_.tx_failures += block_count;
        tx_session_stats_.send_failures += block_count;
    }

    next_tx_sequence_ += static_cast<std::uint32_t>(block_count);
    tx_packet_block_count_ = 0;
}

void WalkieAudioPipeline::reset_tx_session_stats() {
    tx_session_stats_ = {};
}

void WalkieAudioPipeline::log_tx_session_stats() const {
    const auto& s = tx_session_stats_;
    const std::uint32_t duration_ms = (s.samples * 1000U) / kSampleRateHz;
    const std::uint64_t raw_avg_abs = (s.samples == 0) ? 0 : (s.raw_abs_sum / s.samples);
    const std::uint64_t processed_avg_abs = (s.samples == 0) ? 0 : (s.processed_abs_sum / s.samples);

    ESP_LOGI(
        kTag,
        "ptt mic frames=%" PRIu32 " samples=%" PRIu32 " dur=%" PRIu32
        "ms raw_peak=%u(%u%%) raw_avg=%" PRIu64 "(%u%%) raw_clip=%" PRIu32
        " proc_peak=%u(%u%%) proc_avg=%" PRIu64 "(%u%%) proc_clip=%" PRIu32
        " timeouts=%" PRIu32 " enc_fail=%" PRIu32 " send_fail=%" PRIu32 " dc=%" PRId32,
        s.frames,
        s.samples,
        duration_ms,
        s.raw_peak,
        peak_percent(s.raw_peak),
        raw_avg_abs,
        level_percent(s.raw_abs_sum, s.samples),
        s.raw_clipped_samples,
        s.processed_peak,
        peak_percent(s.processed_peak),
        processed_avg_abs,
        level_percent(s.processed_abs_sum, s.samples),
        s.processed_clipped_samples,
        s.read_timeouts,
        s.encode_failures,
        s.send_failures,
        mic_frontend_state_.dc_offset);
}
