#include "cardputer_adv_audio_backend.hpp"

#include "walkie_protocol.hpp"

#include <cstring>
#include <limits>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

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
// Q8 gains. Level seven keeps the original 2x speaker gain.
constexpr std::int32_t kSpeakerGain[] = {0, 32, 56, 88, 144, 224, 340, 512, 640, 816, 1024};

struct CodecReg {
    std::uint8_t reg;
    std::uint8_t value;
};

constexpr CodecReg kCodecStartup[] = {
    {0x00, 0x00},  // Release reset.
    {0x00, 0x80},  // Start the codec state machine.
    {0x31, 0x60},  // Mute the DAC during power-up.

    // Shared clock and serial audio format.
    {0x01, 0xBF},  // Use BCLK for both ADC and DAC clocks.
    {0x02, 0x18},  // Multiply BCLK by 8 for a 2.048 MHz internal clock.
    {0x09, 0x0C},  // 16-bit I2S input to the DAC.
    {0x0A, 0x0C},  // 16-bit I2S output from the ADC.

    // Cycling the analog bias between modes causes a pop even with silent PCM.
    {0x0D, 0x01},  // Enable analog bias and charge VMID.

    // Microphone input.
    {0x0E, 0x02},  // Enable the preamp and ADC modulator.
    {0x14, 0x10},  // Select the differential mic input at 0 dB gain.
    {0x17, 0xBF},  // ADC volume at 0 dB.
    {0x1C, 0x6A},  // Bypass ADC EQ and enable the dynamic high-pass filter.

    // Speaker output.
    {0x12, 0x00},  // Power up the DAC.
    {0x13, 0x10},  // Enable the headphone driver.
    {0x32, 0xBF},  // DAC volume at 0 dB.
    {0x37, 0x08},  // Bypass DAC EQ.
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

bool CardputerAdvAudioBackend::enter_tx_mode(std::uint32_t, std::size_t) {
    // Only capture samples while push-to-talk is held.
    return check_ok(i2s_channel_enable(mic_chan_), "start mic capture");
}

bool CardputerAdvAudioBackend::enter_rx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    // The pipeline enters receive mode at startup and after each transmission.
    if (speaker_chan_ == nullptr) {
        return init_audio_bus(sample_rate_hz, frame_samples) && init_codec();
    }
    return check_ok(i2s_channel_disable(mic_chan_), "stop mic capture");
}

bool CardputerAdvAudioBackend::init_audio_bus(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    // Keep the speaker clock running and send zeros while playback is idle.
    i2s_chan_config_t channels = I2S_CHANNEL_DEFAULT_CONFIG(kI2sPort, I2S_ROLE_MASTER);
    channels.dma_desc_num = kDmaDescCount;
    channels.dma_frame_num = frame_samples;
    channels.auto_clear = true;
    if (!check_ok(i2s_new_channel(&channels, &speaker_chan_, &mic_chan_), "create audio channels")) {
        return false;
    }

    i2s_std_config_t cfg{};
    cfg.clk_cfg = make_clk_cfg(sample_rate_hz);
    cfg.slot_cfg = make_slot_cfg(I2S_STD_SLOT_BOTH);
    cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    cfg.gpio_cfg.bclk = kI2sBckPin;
    cfg.gpio_cfg.ws = kI2sWsPin;
    cfg.gpio_cfg.dout = kI2sDataOutPin;
    cfg.gpio_cfg.din = kI2sDataInPin;
    if (!check_ok(i2s_channel_init_std_mode(speaker_chan_, &cfg), "init speaker channel")) {
        return false;
    }
    cfg.slot_cfg = make_slot_cfg(I2S_STD_SLOT_RIGHT);
    if (!check_ok(i2s_channel_init_std_mode(mic_chan_, &cfg), "init mic channel")) {
        return false;
    }
    return check_ok(i2s_channel_enable(speaker_chan_), "start audio clocks");
}

bool CardputerAdvAudioBackend::init_codec() {
    // Hold the digital blocks in reset before applying the startup sequence.
    if (!write_codec_reg(0x00, 0x1F)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));

    for (const auto& reg : kCodecStartup) {
        if (!write_codec_reg(reg.reg, reg.value)) {
            return false;
        }
    }

    // Let the analog bias settle before unmuting the DAC.
    vTaskDelay(pdMS_TO_TICKS(256));
    return write_codec_reg(0x31, 0x00);
}

bool CardputerAdvAudioBackend::write_codec_reg(std::uint8_t reg, std::uint8_t value) {
    const std::uint8_t bytes[] = {reg, value};
    return check_ok(i2c_master_transmit(codec_dev_, bytes, sizeof(bytes), -1), "write ES8311 register");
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
    if (samples == nullptr || sample_count == 0) {
        return;
    }

    for (std::size_t i = 0; i < sample_count; ++i) {
        samples[i] = walkie::adpcm::clamp_predictor(static_cast<std::int32_t>(samples[i]) * kSpeakerGain[volume] / 256);
    }
}
