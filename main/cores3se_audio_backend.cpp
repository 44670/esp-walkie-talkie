#include "cores3se_audio_backend.hpp"

#include "cores3se_hw.hpp"
#include "walkie_protocol.hpp"

#include <esp_log.h>

namespace {

constexpr const char* kTag = "cores3se_audio";

constexpr auto kI2sPort = I2S_NUM_1;
constexpr std::uint32_t kI2cTimeoutMs = 1000;
constexpr std::size_t kDmaDescCount = 6;
constexpr std::int32_t kMicMagnification = 2;
constexpr std::int32_t kMicNoiseFilter = 2;
constexpr std::int32_t kSpeakerGain = 1;

struct Reg8 {
    std::uint8_t reg;
    std::uint8_t value;
};

constexpr Reg8 kEs7210EnableSeq[] = {
    {0x00, 0x41},
    {0x01, 0x1F},
    {0x06, 0x00},
    {0x07, 0x20},
    {0x08, 0x10},
    {0x09, 0x30},
    {0x0A, 0x30},
    {0x20, 0x0A},
    {0x21, 0x2A},
    {0x22, 0x0A},
    {0x23, 0x2A},
    {0x02, 0xC1},
    {0x04, 0x01},
    {0x05, 0x00},
    {0x11, 0x60},
    {0x40, 0x42},
    {0x41, 0x70},
    {0x42, 0x70},
    {0x43, 0x1B},
    {0x44, 0x1B},
    {0x45, 0x00},
    {0x46, 0x00},
    {0x47, 0x00},
    {0x48, 0x00},
    {0x49, 0x00},
    {0x4A, 0x00},
    {0x4B, 0x00},
    {0x4C, 0xFF},
    {0x01, 0x14},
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

bool write_reg8(i2c_master_dev_handle_t dev, std::uint8_t reg, std::uint8_t value, const char* what) {
    if (dev == nullptr) {
        return false;
    }
    const std::uint8_t bytes[] = {reg, value};
    return check_ok(i2c_master_transmit(dev, bytes, sizeof(bytes), kI2cTimeoutMs), what);
}

bool read_reg8(i2c_master_dev_handle_t dev, std::uint8_t reg, std::uint8_t& value, const char* what) {
    if (dev == nullptr) {
        return false;
    }
    return check_ok(i2c_master_transmit_receive(dev, &reg, 1, &value, sizeof(value), kI2cTimeoutMs), what);
}

bool write_reg16_be(i2c_master_dev_handle_t dev, std::uint8_t reg, std::uint16_t value, const char* what) {
    if (dev == nullptr) {
        return false;
    }
    const std::uint8_t bytes[] = {reg, static_cast<std::uint8_t>(value >> 8), static_cast<std::uint8_t>(value)};
    return check_ok(i2c_master_transmit(dev, bytes, sizeof(bytes), kI2cTimeoutMs), what);
}

bool update_aw9523_output0(i2c_master_dev_handle_t dev, std::uint8_t set_mask, std::uint8_t clear_mask) {
    std::uint8_t value = 0;
    if (!read_reg8(dev, cores3se::hw::kAw9523RegOutput0, value, "read AW9523 output0")) {
        return false;
    }
    value = static_cast<std::uint8_t>((value | set_mask) & ~clear_mask);
    return write_reg8(dev, cores3se::hw::kAw9523RegOutput0, value, "write AW9523 output0");
}

}  // namespace

const char* CoreS3SeAudioBackend::name() const {
    return "cores3se-es7210-aw88298";
}

bool CoreS3SeAudioBackend::begin(i2c_master_bus_handle_t i2c_bus) {
    i2c_bus_ = i2c_bus;
    if (i2c_bus_ == nullptr) {
        ESP_LOGE(kTag, "CoreS3 SE audio backend requires an initialized I2C bus");
        return false;
    }

    const auto add_device = [this](std::uint8_t address, i2c_master_dev_handle_t& handle, const char* what) {
        if (handle != nullptr) {
            return true;
        }
        i2c_device_config_t dev_cfg{};
        dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dev_cfg.device_address = address;
        dev_cfg.scl_speed_hz = cores3se::hw::kI2cSpeedHz;
        if (!check_ok(i2c_master_bus_add_device(i2c_bus_, &dev_cfg, &handle), what)) {
            handle = nullptr;
            return false;
        }
        return true;
    };

    if (!add_device(cores3se::hw::kEs7210Addr, es7210_dev_, "add ES7210")) {
        return false;
    }
    if (!add_device(cores3se::hw::kAw88298Addr, aw88298_dev_, "add AW88298")) {
        return false;
    }
    if (!add_device(cores3se::hw::kAw9523Addr, aw9523_dev_, "add AW9523 audio ctrl")) {
        return false;
    }

    if (!enable_mic(false)) {
        return false;
    }
    if (!enable_speaker(false, 0)) {
        return false;
    }
    return true;
}

bool CoreS3SeAudioBackend::enter_tx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    shutdown_speaker_i2s();
    if (!enable_speaker(false, sample_rate_hz)) {
        return false;
    }
    if (!enable_mic(true)) {
        return false;
    }
    if (!init_mic_i2s(sample_rate_hz, frame_samples)) {
        enable_mic(false);
        return false;
    }
    return true;
}

bool CoreS3SeAudioBackend::enter_rx_mode(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    shutdown_mic_i2s();
    if (!enable_mic(false)) {
        return false;
    }
    if (!enable_speaker(true, sample_rate_hz)) {
        return false;
    }
    if (!init_speaker_i2s(sample_rate_hz, frame_samples)) {
        enable_speaker(false, sample_rate_hz);
        return false;
    }
    return true;
}

bool CoreS3SeAudioBackend::read_exact(void* data, std::size_t size_bytes, std::uint32_t timeout_ms) {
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

bool CoreS3SeAudioBackend::write_exact(const void* data, std::size_t size_bytes, std::uint32_t timeout_ms) {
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

void CoreS3SeAudioBackend::apply_mic_frontend(
    std::int16_t* samples,
    std::size_t sample_count,
    MicFrontendState& state) const {
    if (samples == nullptr || sample_count == 0) {
        return;
    }

    for (std::size_t i = 0; i < sample_count; ++i) {
        std::int32_t sv = samples[i];

        state.dc_offset -= (sv + state.dc_offset + 16) >> 5;
        sv += (state.dc_offset + 8) >> 4;

        if (kMicNoiseFilter != 0) {
            sv = (sv * (256 - kMicNoiseFilter) + state.prev_values[0] * kMicNoiseFilter + 128) >> 8;
            state.prev_values[0] = sv;
        }

        sv *= kMicMagnification;
        samples[i] = walkie::adpcm::clamp_predictor(sv);
    }
}

void CoreS3SeAudioBackend::apply_speaker_output(std::int16_t* samples, std::size_t sample_count) const {
    if (samples == nullptr || sample_count == 0 || kSpeakerGain == 1) {
        return;
    }

    for (std::size_t i = 0; i < sample_count; ++i) {
        samples[i] = walkie::adpcm::clamp_predictor(static_cast<std::int32_t>(samples[i]) * kSpeakerGain);
    }
}

bool CoreS3SeAudioBackend::enable_mic(bool enabled) {
    if (es7210_dev_ == nullptr) {
        return false;
    }

    if (!write_reg8(es7210_dev_, 0x00, 0xFF, "reset ES7210")) {
        return false;
    }
    if (!enabled) {
        return true;
    }

    for (const auto& reg : kEs7210EnableSeq) {
        if (!write_reg8(es7210_dev_, reg.reg, reg.value, "write ES7210 register")) {
            return false;
        }
    }
    return true;
}

bool CoreS3SeAudioBackend::enable_speaker(bool enabled, std::uint32_t sample_rate_hz) {
    if (aw88298_dev_ == nullptr || aw9523_dev_ == nullptr) {
        return false;
    }

    if (!enabled) {
        if (!write_reg16_be(aw88298_dev_, 0x04, 0x4000, "disable AW88298")) {
            return false;
        }
        return update_aw9523_output0(aw9523_dev_, 0, cores3se::hw::kAw9523SpeakerEnableMask);
    }

    if (!update_aw9523_output0(aw9523_dev_, cores3se::hw::kAw9523SpeakerEnableMask, 0)) {
        return false;
    }

    static constexpr std::uint8_t kRateTable[] = {4, 5, 6, 8, 10, 11, 15, 20, 22, 44};
    std::size_t reg06_index = 0;
    const std::size_t rate = (sample_rate_hz + 1102U) / 2205U;
    while (reg06_index + 1 < (sizeof(kRateTable) / sizeof(kRateTable[0])) && rate > kRateTable[reg06_index]) {
        ++reg06_index;
    }
    const std::uint16_t reg06 = static_cast<std::uint16_t>(0x14C0 | reg06_index);

    if (!write_reg16_be(aw88298_dev_, 0x61, 0x0673, "write AW88298 reg 0x61")) return false;
    if (!write_reg16_be(aw88298_dev_, 0x04, 0x4040, "write AW88298 reg 0x04")) return false;
    if (!write_reg16_be(aw88298_dev_, 0x05, 0x0008, "write AW88298 reg 0x05")) return false;
    if (!write_reg16_be(aw88298_dev_, 0x06, reg06, "write AW88298 reg 0x06")) return false;
    if (!write_reg16_be(aw88298_dev_, 0x0C, 0x0064, "write AW88298 reg 0x0C")) return false;
    return true;
}

bool CoreS3SeAudioBackend::init_mic_i2s(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    shutdown_mic_i2s();

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(kI2sPort, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = kDmaDescCount;
    chan_cfg.dma_frame_num = frame_samples;
    if (!check_ok(i2s_new_channel(&chan_cfg, nullptr, &mic_chan_), "create CoreS3 SE mic channel")) {
        mic_chan_ = nullptr;
        return false;
    }

    i2s_std_config_t std_cfg{};
    std_cfg.clk_cfg = make_clk_cfg(sample_rate_hz);
    std_cfg.slot_cfg = make_slot_cfg(I2S_STD_SLOT_RIGHT);
    std_cfg.gpio_cfg.mclk = cores3se::hw::kPinI2sMck;
    std_cfg.gpio_cfg.bclk = cores3se::hw::kPinI2sBck;
    std_cfg.gpio_cfg.ws = cores3se::hw::kPinI2sWs;
    std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.din = cores3se::hw::kPinI2sDataIn;
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv = false;
    if (!check_ok(i2s_channel_init_std_mode(mic_chan_, &std_cfg), "init CoreS3 SE mic std mode")) {
        shutdown_mic_i2s();
        return false;
    }
    if (!check_ok(i2s_channel_enable(mic_chan_), "enable CoreS3 SE mic channel")) {
        shutdown_mic_i2s();
        return false;
    }
    return true;
}

bool CoreS3SeAudioBackend::init_speaker_i2s(std::uint32_t sample_rate_hz, std::size_t frame_samples) {
    shutdown_speaker_i2s();

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(kI2sPort, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = kDmaDescCount;
    chan_cfg.dma_frame_num = frame_samples;
    chan_cfg.auto_clear = true;
    if (!check_ok(i2s_new_channel(&chan_cfg, &speaker_chan_, nullptr), "create CoreS3 SE speaker channel")) {
        speaker_chan_ = nullptr;
        return false;
    }

    i2s_std_config_t std_cfg{};
    std_cfg.clk_cfg = make_clk_cfg(sample_rate_hz);
    std_cfg.slot_cfg = make_slot_cfg(I2S_STD_SLOT_BOTH);
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = cores3se::hw::kPinI2sBck;
    std_cfg.gpio_cfg.ws = cores3se::hw::kPinI2sWs;
    std_cfg.gpio_cfg.dout = cores3se::hw::kPinI2sDataOut;
    std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv = false;
    if (!check_ok(i2s_channel_init_std_mode(speaker_chan_, &std_cfg), "init CoreS3 SE speaker std mode")) {
        shutdown_speaker_i2s();
        return false;
    }
    if (!check_ok(i2s_channel_enable(speaker_chan_), "enable CoreS3 SE speaker channel")) {
        shutdown_speaker_i2s();
        return false;
    }
    return true;
}

void CoreS3SeAudioBackend::shutdown_mic_i2s() {
    if (mic_chan_ == nullptr) {
        return;
    }
    i2s_channel_disable(mic_chan_);
    i2s_del_channel(mic_chan_);
    mic_chan_ = nullptr;
}

void CoreS3SeAudioBackend::shutdown_speaker_i2s() {
    if (speaker_chan_ == nullptr) {
        return;
    }
    i2s_channel_disable(speaker_chan_);
    i2s_del_channel(speaker_chan_);
    speaker_chan_ = nullptr;
}
