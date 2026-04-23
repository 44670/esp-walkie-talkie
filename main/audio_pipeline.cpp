#include "audio_pipeline.hpp"

#include <cinttypes>
#include <cstring>
#include <limits>

#include <driver/i2s_std.h>
#include <esp_log.h>

#include <freertos/task.h>

namespace {

constexpr const char* kTag = "audio_pipeline";

constexpr gpio_num_t kI2sBckPin = GPIO_NUM_41;
constexpr gpio_num_t kI2sWsPin = GPIO_NUM_43;
constexpr gpio_num_t kI2sDataOutPin = GPIO_NUM_42;
constexpr gpio_num_t kI2sDataInPin = GPIO_NUM_46;
constexpr std::uint8_t kEs8311Addr = 0x18;
constexpr int kI2sPort = I2S_NUM_1;
constexpr std::uint32_t kCodecI2cHz = 400000;
constexpr std::size_t kDmaDescCount = 6;
constexpr std::int32_t kCardputerAdvMicMagnification = 128;
constexpr std::int32_t kCardputerAdvMicOverSampling = 1;
constexpr std::int32_t kCardputerAdvMicNoiseFilter = 2;
constexpr std::int32_t kCardputerAdvSpeakerGain = 2;
constexpr std::uint8_t kMicStartupDiscardFrames = 4;

struct CodecReg {
    std::uint8_t reg;
    std::uint8_t value;
};

constexpr CodecReg kSpeakerEnableSeq[] = {
    {0x00, 0x80},
    {0x01, 0xB5},
    {0x02, 0x18},
    {0x0D, 0x01},
    {0x12, 0x00},
    {0x13, 0x10},
    {0x32, 0xBF},
    {0x37, 0x08},
};

constexpr CodecReg kMicEnableSeq[] = {
    {0x00, 0x80},
    {0x01, 0xBA},
    {0x02, 0x18},
    {0x0D, 0x01},
    {0x0E, 0x02},
    {0x14, 0x10},
    {0x17, 0xBF},
    {0x1C, 0x6A},
};

constexpr CodecReg kMicDisableSeq[] = {
    {0x0D, 0xFC},
    {0x0E, 0x6A},
    {0x00, 0x00},
};

bool check_ok(esp_err_t err, const char* what) {
    if (err == ESP_OK) {
        return true;
    }
    ESP_LOGE(kTag, "%s: %s", what, esp_err_to_name(err));
    return false;
}

i2s_std_clk_config_t make_clk_cfg(std::uint32_t sample_rate_hz) {
    i2s_std_clk_config_t cfg{};
    cfg.sample_rate_hz = sample_rate_hz;
    cfg.clk_src = I2S_CLK_SRC_DEFAULT;
#if SOC_I2S_HW_VERSION_2
    cfg.ext_clk_freq_hz = 0;
#endif
    cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    cfg.bclk_div = 8;
    return cfg;
}

i2s_std_slot_config_t make_slot_cfg(i2s_std_slot_mask_t slot_mask) {
    i2s_std_slot_config_t cfg{};
    cfg.data_bit_width = I2S_DATA_BIT_WIDTH_16BIT;
    cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_16BIT;
    cfg.slot_mode = I2S_SLOT_MODE_MONO;
    cfg.slot_mask = slot_mask;
    cfg.ws_width = 16;
    cfg.ws_pol = false;
    cfg.bit_shift = true;
#if SOC_I2S_HW_VERSION_1
    cfg.msb_right = false;
#else
    cfg.left_align = true;
    cfg.big_endian = false;
    cfg.bit_order_lsb = false;
#endif
    return cfg;
}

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

void apply_cardputer_adv_mic_frontend(
    std::int16_t* samples,
    std::size_t sample_count,
    std::int32_t& dc_offset,
    std::array<std::int32_t, 2>& prev_values) {
    if (samples == nullptr || sample_count == 0) {
        return;
    }

    constexpr std::int32_t kMicGain = kCardputerAdvMicMagnification / (kCardputerAdvMicOverSampling << 1);
    for (std::size_t i = 0; i < sample_count; i += 2) {
        std::int32_t sv0 = samples[i];
        std::int32_t sv1 = (i + 1 < sample_count) ? samples[i + 1] : sv0;

        const std::int32_t value_tmp = (sv0 + sv1) << 3;
        dc_offset -= (value_tmp + dc_offset + 16) >> 5;
        const std::int32_t offset = (dc_offset + 8) >> 4;

        sv0 += offset;
        sv1 += offset;
        if (kCardputerAdvMicNoiseFilter != 0) {
            sv0 = (sv0 * (256 - kCardputerAdvMicNoiseFilter) + prev_values[0] * kCardputerAdvMicNoiseFilter + 128) >> 8;
            sv1 = (sv1 * (256 - kCardputerAdvMicNoiseFilter) + prev_values[1] * kCardputerAdvMicNoiseFilter + 128) >> 8;
            prev_values[0] = sv0;
            prev_values[1] = sv1;
        }

        sv0 *= kMicGain;
        sv1 *= kMicGain;

        samples[i] = walkie::adpcm::clamp_predictor(sv0);
        if (i + 1 < sample_count) {
            samples[i + 1] = walkie::adpcm::clamp_predictor(sv1);
        }
    }
}

void apply_cardputer_adv_speaker_gain(std::int16_t* samples, std::size_t sample_count) {
    if (samples == nullptr || sample_count == 0 || kCardputerAdvSpeakerGain == 1) {
        return;
    }

    for (std::size_t i = 0; i < sample_count; ++i) {
        samples[i] = walkie::adpcm::clamp_predictor(static_cast<std::int32_t>(samples[i]) * kCardputerAdvSpeakerGain);
    }
}

}  // namespace

bool WalkieAudioPipeline::begin(WalkieRadio* radio, i2c_master_bus_handle_t i2c_bus) {
    if (i2c_bus == nullptr) {
        ESP_LOGE(kTag, "codec init failed: null I2C bus");
        return false;
    }

    radio_ = radio;
    stats_ = {};
    next_tx_sequence_ = 0;
    have_last_rx_sequence_ = false;
    last_rx_sequence_ = 0;
    last_rssi_ = 0;
    record_level_ = 0;
    mic_dc_offset_ = 0;
    mic_prev_values_ = {};
    mic_warmup_frames_ = 0;
    playback_write_index_ = 0;
    transmitting_ = false;
    tx_session_stats_ = {};
#if CONFIG_WALKIE_LOOPBACK_TEST
    reset_loopback_capture();
    loopback_play_index_ = 0;
    loopback_play_remaining_ = 0;
#endif

    i2c_device_config_t dev_cfg{};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = kEs8311Addr;
    dev_cfg.scl_speed_hz = kCodecI2cHz;
    if (!check_ok(i2c_master_bus_add_device(i2c_bus, &dev_cfg, &codec_dev_), "add ES8311")) {
        codec_dev_ = nullptr;
        return false;
    }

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
        mic_dc_offset_ = 0;
        mic_prev_values_ = {};
        mic_warmup_frames_ = kMicStartupDiscardFrames;
        reset_tx_session_stats();
        enter_tx_mode();
    } else {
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

    if (radio_ != nullptr) {
        radio_->set_receive_enabled(false);
    }
    shutdown_speaker_i2s();
    if (!enable_codec_mic(true)) {
        return false;
    }
    if (!init_mic_i2s()) {
        enable_codec_mic(false);
        return false;
    }
    transmitting_ = true;
    return true;
}

bool WalkieAudioPipeline::enter_rx_mode() {
    shutdown_mic_i2s();
    record_level_ = 0;
    if (!enable_codec_mic(false)) {
        return false;
    }
    if (!enable_codec_speaker(true)) {
        return false;
    }
    if (!init_speaker_i2s()) {
        return false;
    }

    if (radio_ != nullptr) {
        radio_->set_receive_enabled(true);
    }
    transmitting_ = false;
    return true;
}

void WalkieAudioPipeline::service_tx() {
    if (mic_chan_ == nullptr) {
        return;
    }

    if (!read_exact(s_tx_pcm_.data(), s_tx_pcm_.size() * sizeof(s_tx_pcm_[0]), 30)) {
        ++tx_session_stats_.read_timeouts;
        return;
    }

    const auto raw_stats = analyze_pcm_frame(s_tx_pcm_.data(), s_tx_pcm_.size());
    apply_cardputer_adv_mic_frontend(s_tx_pcm_.data(), s_tx_pcm_.size(), mic_dc_offset_, mic_prev_values_);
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

    walkie::protocol::VoicePacket packet{};
    walkie::protocol::fill_voice_packet(packet, next_tx_sequence_++, s_tx_block_);
    if (!radio_->send_voice(packet)) {
        ++stats_.tx_failures;
        ++tx_session_stats_.send_failures;
        return;
    }
#endif

    ++stats_.tx_frames;
    ++tx_session_stats_.frames;
}

void WalkieAudioPipeline::service_rx() {
    if (speaker_chan_ == nullptr) {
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

    WalkieRadio::RxPacket rx_packet{};
    while (radio_->receive(rx_packet, 2)) {
        ++stats_.rx_frames;
        last_rssi_ = rx_packet.rssi;

        if (have_last_rx_sequence_) {
            const std::uint32_t expected = last_rx_sequence_ + 1;
            if (rx_packet.packet.sequence > expected) {
                stats_.lost_frames += (rx_packet.packet.sequence - expected);
            }
        }
        have_last_rx_sequence_ = true;
        last_rx_sequence_ = rx_packet.packet.sequence;

        walkie::adpcm::Block block{};
        walkie::protocol::extract_block(rx_packet.packet, block);

        auto& playback = s_playback_buffers_[playback_write_index_];
        if (!walkie::adpcm::decode_block(block, playback.data(), playback.size())) {
            ++stats_.rx_decode_errors;
            continue;
        }
        apply_cardputer_adv_speaker_gain(playback.data(), playback.size());

        if (!write_exact(playback.data(), playback.size() * sizeof(playback[0]), 30)) {
            ++stats_.rx_audio_drops;
            continue;
        }

        ++stats_.rx_played;
        playback_write_index_ = (playback_write_index_ + 1) % s_playback_buffers_.size();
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
    apply_cardputer_adv_speaker_gain(playback.data(), playback.size());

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

bool WalkieAudioPipeline::enable_codec_mic(bool enabled) {
    if (codec_dev_ == nullptr) {
        return false;
    }

    const CodecReg* seq = enabled ? kMicEnableSeq : kMicDisableSeq;
    const std::size_t seq_len = enabled ? (sizeof(kMicEnableSeq) / sizeof(kMicEnableSeq[0]))
                                        : (sizeof(kMicDisableSeq) / sizeof(kMicDisableSeq[0]));
    for (std::size_t i = 0; i < seq_len; ++i) {
        const std::uint8_t bytes[] = {seq[i].reg, seq[i].value};
        if (!check_ok(i2c_master_transmit(codec_dev_, bytes, sizeof(bytes), -1), "write ES8311 mic reg")) {
            return false;
        }
    }
    return true;
}

bool WalkieAudioPipeline::enable_codec_speaker(bool enabled) {
    if (!enabled) {
        return true;
    }
    if (codec_dev_ == nullptr) {
        return false;
    }

    for (const auto& reg : kSpeakerEnableSeq) {
        const std::uint8_t bytes[] = {reg.reg, reg.value};
        if (!check_ok(i2c_master_transmit(codec_dev_, bytes, sizeof(bytes), -1), "write ES8311 speaker reg")) {
            return false;
        }
    }
    return true;
}

bool WalkieAudioPipeline::init_mic_i2s() {
    shutdown_mic_i2s();

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(kI2sPort, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = kDmaDescCount;
    chan_cfg.dma_frame_num = walkie::adpcm::kSamplesPerFrame;
    if (!check_ok(i2s_new_channel(&chan_cfg, nullptr, &mic_chan_), "create mic channel")) {
        mic_chan_ = nullptr;
        return false;
    }

    i2s_std_config_t std_cfg{};
    std_cfg.clk_cfg = make_clk_cfg(kSampleRateHz);
    std_cfg.slot_cfg = make_slot_cfg(I2S_STD_SLOT_RIGHT);
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = kI2sBckPin;
    std_cfg.gpio_cfg.ws = kI2sWsPin;
    std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.din = kI2sDataInPin;
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv = false;
    if (!check_ok(i2s_channel_init_std_mode(mic_chan_, &std_cfg), "init mic std mode")) {
        shutdown_mic_i2s();
        return false;
    }
    if (!check_ok(i2s_channel_enable(mic_chan_), "enable mic channel")) {
        shutdown_mic_i2s();
        return false;
    }
    return true;
}

bool WalkieAudioPipeline::init_speaker_i2s() {
    shutdown_speaker_i2s();

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(kI2sPort, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = kDmaDescCount;
    chan_cfg.dma_frame_num = walkie::adpcm::kSamplesPerFrame;
    chan_cfg.auto_clear = true;
    if (!check_ok(i2s_new_channel(&chan_cfg, &speaker_chan_, nullptr), "create speaker channel")) {
        speaker_chan_ = nullptr;
        return false;
    }

    i2s_std_config_t std_cfg{};
    std_cfg.clk_cfg = make_clk_cfg(kSampleRateHz);
    std_cfg.slot_cfg = make_slot_cfg(I2S_STD_SLOT_BOTH);
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = kI2sBckPin;
    std_cfg.gpio_cfg.ws = kI2sWsPin;
    std_cfg.gpio_cfg.dout = kI2sDataOutPin;
    std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv = false;
    if (!check_ok(i2s_channel_init_std_mode(speaker_chan_, &std_cfg), "init speaker std mode")) {
        shutdown_speaker_i2s();
        return false;
    }
    if (!check_ok(i2s_channel_enable(speaker_chan_), "enable speaker channel")) {
        shutdown_speaker_i2s();
        return false;
    }
    return true;
}

void WalkieAudioPipeline::shutdown_mic_i2s() {
    if (mic_chan_ == nullptr) {
        return;
    }
    i2s_channel_disable(mic_chan_);
    i2s_del_channel(mic_chan_);
    mic_chan_ = nullptr;
}

void WalkieAudioPipeline::shutdown_speaker_i2s() {
    if (speaker_chan_ == nullptr) {
        return;
    }
    i2s_channel_disable(speaker_chan_);
    i2s_del_channel(speaker_chan_);
    speaker_chan_ = nullptr;
}

bool WalkieAudioPipeline::read_exact(void* data, std::size_t size_bytes, std::uint32_t timeout_ms) {
    if (mic_chan_ == nullptr || data == nullptr || size_bytes == 0) {
        return false;
    }

    auto* dst = static_cast<std::uint8_t*>(data);
    std::size_t total = 0;
    while (total < size_bytes) {
        std::size_t bytes_read = 0;
        const esp_err_t err = i2s_channel_read(mic_chan_, dst + total, size_bytes - total, &bytes_read, timeout_ms);
        if (err != ESP_OK) {
            return false;
        }
        total += bytes_read;
    }
    return true;
}

bool WalkieAudioPipeline::write_exact(const void* data, std::size_t size_bytes, std::uint32_t timeout_ms) {
    if (speaker_chan_ == nullptr || data == nullptr || size_bytes == 0) {
        return false;
    }

    const auto* src = static_cast<const std::uint8_t*>(data);
    std::size_t total = 0;
    while (total < size_bytes) {
        std::size_t bytes_written = 0;
        const esp_err_t err =
            i2s_channel_write(speaker_chan_, src + total, size_bytes - total, &bytes_written, timeout_ms);
        if (err != ESP_OK) {
            return false;
        }
        total += bytes_written;
    }
    return true;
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
        mic_dc_offset_);
}
