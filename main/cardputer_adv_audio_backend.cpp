#include "cardputer_adv_audio_backend.hpp"

#include "walkie_protocol.hpp"

#include <cstring>
#include <limits>

#include <esp_log.h>

namespace {

constexpr const char* kTag = "cardputer_audio";

constexpr gpio_num_t kI2sBckPin = GPIO_NUM_41;
constexpr gpio_num_t kI2sWsPin = GPIO_NUM_43;
constexpr gpio_num_t kI2sDataOutPin = GPIO_NUM_42;
constexpr gpio_num_t kI2sDataInPin = GPIO_NUM_46;
constexpr std::uint8_t kEs8311Addr = 0x18;
constexpr auto kI2sPort = I2S_NUM_1;
constexpr std::uint32_t kCodecI2cHz = 400000;
constexpr std::size_t kDmaDescCount = 6;
constexpr std::int32_t kMicMagnification = 128;
constexpr std::int32_t kMicOverSampling = 1;
constexpr std::int32_t kMicNoiseFilter = 2;
constexpr std::int32_t kSpeakerGain = 2;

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

}  // namespace

const char* CardputerAdvAudioBackend::name() const {
    return "cardputer-adv-es8311";
}

bool CardputerAdvAudioBackend::begin(i2c_master_bus_handle_t i2c_bus) {
    if (i2c_bus == nullptr) {
        ESP_LOGE(kTag, "codec init failed: null I2C bus");
        return false;
    }
    if (codec_dev_ != nullptr) {
        return true;
    }

    i2c_device_config_t dev_cfg{};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = kEs8311Addr;
    dev_cfg.scl_speed_hz = kCodecI2cHz;
    if (!check_ok(i2c_master_bus_add_device(i2c_bus, &dev_cfg, &codec_dev_), "add ES8311")) {
        codec_dev_ = nullptr;
        return false;
    }

    return true;
}

bool CardputerAdvAudioBackend::enter_tx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    shutdown_speaker_i2s();
    if (!enable_codec_mic(true)) {
        return false;
    }
    if (!init_mic_i2s(sample_rate_hz, frame_samples)) {
        enable_codec_mic(false);
        return false;
    }
    return true;
}

bool CardputerAdvAudioBackend::enter_rx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    shutdown_mic_i2s();
    if (!enable_codec_mic(false)) {
        return false;
    }
    if (!enable_codec_speaker(true)) {
        return false;
    }
    if (!init_speaker_i2s(sample_rate_hz, frame_samples)) {
        return false;
    }
    return true;
}

bool CardputerAdvAudioBackend::read_exact(void* data, std::size_t size_bytes, std::uint32_t timeout_ms) {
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

bool CardputerAdvAudioBackend::write_exact(const void* data, std::size_t size_bytes, std::uint32_t timeout_ms) {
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

void CardputerAdvAudioBackend::apply_mic_frontend(
    std::int16_t* samples,
    std::size_t sample_count,
    MicFrontendState& state) const {
    if (samples == nullptr || sample_count == 0) {
        return;
    }

    constexpr std::int32_t kMicGain = kMicMagnification / (kMicOverSampling << 1);
    for (std::size_t i = 0; i < sample_count; i += 2) {
        std::int32_t sv0 = samples[i];
        std::int32_t sv1 = (i + 1 < sample_count) ? samples[i + 1] : sv0;

        const std::int32_t value_tmp = (sv0 + sv1) << 3;
        state.dc_offset -= (value_tmp + state.dc_offset + 16) >> 5;
        const std::int32_t offset = (state.dc_offset + 8) >> 4;

        sv0 += offset;
        sv1 += offset;
        if (kMicNoiseFilter != 0) {
            sv0 = (sv0 * (256 - kMicNoiseFilter) + state.prev_values[0] * kMicNoiseFilter + 128) >> 8;
            sv1 = (sv1 * (256 - kMicNoiseFilter) + state.prev_values[1] * kMicNoiseFilter + 128) >> 8;
            state.prev_values[0] = sv0;
            state.prev_values[1] = sv1;
        }

        sv0 *= kMicGain;
        sv1 *= kMicGain;

        samples[i] = walkie::adpcm::clamp_predictor(sv0);
        if (i + 1 < sample_count) {
            samples[i + 1] = walkie::adpcm::clamp_predictor(sv1);
        }
    }
}

void CardputerAdvAudioBackend::apply_speaker_output(std::int16_t* samples, std::size_t sample_count) const {
    if (samples == nullptr || sample_count == 0 || kSpeakerGain == 1) {
        return;
    }

    for (std::size_t i = 0; i < sample_count; ++i) {
        samples[i] = walkie::adpcm::clamp_predictor(static_cast<std::int32_t>(samples[i]) * kSpeakerGain);
    }
}

bool CardputerAdvAudioBackend::enable_codec_mic(bool enabled) {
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

bool CardputerAdvAudioBackend::enable_codec_speaker(bool enabled) {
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

bool CardputerAdvAudioBackend::init_mic_i2s(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    shutdown_mic_i2s();

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(kI2sPort, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = kDmaDescCount;
    chan_cfg.dma_frame_num = frame_samples;
    if (!check_ok(i2s_new_channel(&chan_cfg, nullptr, &mic_chan_), "create mic channel")) {
        mic_chan_ = nullptr;
        return false;
    }

    i2s_std_config_t std_cfg{};
    std_cfg.clk_cfg = make_clk_cfg(sample_rate_hz);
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

bool CardputerAdvAudioBackend::init_speaker_i2s(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    shutdown_speaker_i2s();

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(kI2sPort, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = kDmaDescCount;
    chan_cfg.dma_frame_num = frame_samples;
    chan_cfg.auto_clear = true;
    if (!check_ok(i2s_new_channel(&chan_cfg, &speaker_chan_, nullptr), "create speaker channel")) {
        speaker_chan_ = nullptr;
        return false;
    }

    i2s_std_config_t std_cfg{};
    std_cfg.clk_cfg = make_clk_cfg(sample_rate_hz);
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

void CardputerAdvAudioBackend::shutdown_mic_i2s() {
    if (mic_chan_ == nullptr) {
        return;
    }
    i2s_channel_disable(mic_chan_);
    i2s_del_channel(mic_chan_);
    mic_chan_ = nullptr;
}

void CardputerAdvAudioBackend::shutdown_speaker_i2s() {
    if (speaker_chan_ == nullptr) {
        return;
    }
    i2s_channel_disable(speaker_chan_);
    i2s_del_channel(speaker_chan_);
    speaker_chan_ = nullptr;
}
