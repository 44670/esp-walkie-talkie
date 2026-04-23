#include "cores3se_board.hpp"
#include "cores3se_hw.hpp"

#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_lcd_io_spi.h>
#include <esp_lcd_panel_commands.h>
#include <esp_lcd_panel_io.h>
#include <esp_log.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {

constexpr const char* kTag = "cores3se_board";
constexpr std::uint32_t kI2cTimeoutMs = 1000;
constexpr spi_host_device_t kLcdHost = SPI3_HOST;
constexpr std::uint32_t kLcdPixelClockHz = 40000000;
constexpr std::uint8_t kBacklightBrightness = 60;
constexpr std::uint8_t kAxp2101RegEnable0 = 0x90;
constexpr std::uint8_t kAxp2101RegAldo1 = 0x92;
constexpr std::uint8_t kAxp2101RegAldo2 = 0x93;
constexpr std::uint8_t kAxp2101RegAldo3 = 0x94;
constexpr std::uint8_t kAxp2101RegAldo4 = 0x95;
constexpr std::uint8_t kAxp2101RegDldo1 = 0x99;
constexpr std::uint8_t kAxp2101RegPowerKey = 0x27;
constexpr std::uint8_t kAxp2101RegChargeLed = 0x69;
constexpr std::uint8_t kAxp2101RegCommonConfig = 0x10;
constexpr std::uint8_t kAxp2101RegAdcEnable = 0x30;

constexpr std::uint8_t kTouchRegDevMode = 0x00;
constexpr std::uint8_t kTouchRegPoints = 0x02;
constexpr std::uint8_t kTouchRegPoint1 = 0x03;
constexpr std::uint8_t kTouchRegCipher = 0xA3;
constexpr std::uint8_t kTouchRegIntMode = 0xA4;
constexpr int kTouchPttBandHeight = 64;

constexpr std::uint8_t kLcdMadctl = LCD_CMD_BGR_BIT;
constexpr std::uint8_t kLcdColmod = 0x55;

constexpr std::uint8_t kLcdCmdSetextc = 0xC8;
constexpr std::uint8_t kLcdCmdPwctr1 = 0xC0;
constexpr std::uint8_t kLcdCmdPwctr2 = 0xC1;
constexpr std::uint8_t kLcdCmdVmctr1 = 0xC5;
constexpr std::uint8_t kLcdCmdDfunctr = 0xB6;

constexpr std::uint8_t kLcdSetextc[] = {0xFF, 0x93, 0x42};
constexpr std::uint8_t kLcdPwctr1[] = {0x12, 0x12};
constexpr std::uint8_t kLcdPwctr2[] = {0x03};
constexpr std::uint8_t kLcdVmctr1[] = {0xF2};
constexpr std::uint8_t kLcdB0[] = {0xE0};
constexpr std::uint8_t kLcdF6[] = {0x01, 0x00, 0x00};
constexpr std::uint8_t kLcdGammaPos[] = {
    0x00, 0x0C, 0x11, 0x04, 0x11, 0x08, 0x37, 0x89, 0x4C, 0x06, 0x0C, 0x0A, 0x2E, 0x34, 0x0F,
};
constexpr std::uint8_t kLcdGammaNeg[] = {
    0x00, 0x0B, 0x11, 0x05, 0x13, 0x09, 0x33, 0x67, 0x48, 0x07, 0x0E, 0x0B, 0x2E, 0x33, 0x0F,
};
constexpr std::uint8_t kLcdDfunctr[] = {0x08, 0x82, 0x1D, 0x04};

std::array<std::uint16_t, CoreS3SeBoard::kDisplayWidth * CoreS3SeBoard::kDisplayHeight> s_framebuffer{};

bool log_if_error(esp_err_t err, const char* what) {
    if (err == ESP_OK) {
        return true;
    }
    ESP_LOGE(kTag, "%s: %s", what, esp_err_to_name(err));
    return false;
}

int text_width(const char* text, int scale) {
    if (text == nullptr || scale <= 0) {
        return 0;
    }

    int width = 0;
    int line_width = 0;
    while (*text != '\0') {
        if (*text++ == '\n') {
            if (line_width > width) {
                width = line_width;
            }
            line_width = 0;
            continue;
        }
        line_width += 4 * scale;
    }
    if (line_width > width) {
        width = line_width;
    }
    return width;
}

const std::uint8_t* glyph_for_char(char c) {
    static constexpr std::uint8_t glyph_space[5] = {0, 0, 0, 0, 0};
    static constexpr std::uint8_t glyph_minus[5] = {0, 0, 7, 0, 0};
    static constexpr std::uint8_t glyph_dot[5] = {0, 0, 0, 0, 2};
    static constexpr std::uint8_t glyph_colon[5] = {0, 2, 0, 2, 0};
    static constexpr std::uint8_t glyph_percent[5] = {5, 1, 2, 4, 5};
    static constexpr std::uint8_t glyph_0[5] = {7, 5, 5, 5, 7};
    static constexpr std::uint8_t glyph_1[5] = {2, 6, 2, 2, 7};
    static constexpr std::uint8_t glyph_2[5] = {7, 1, 7, 4, 7};
    static constexpr std::uint8_t glyph_3[5] = {7, 1, 7, 1, 7};
    static constexpr std::uint8_t glyph_4[5] = {5, 5, 7, 1, 1};
    static constexpr std::uint8_t glyph_5[5] = {7, 4, 7, 1, 7};
    static constexpr std::uint8_t glyph_6[5] = {7, 4, 7, 5, 7};
    static constexpr std::uint8_t glyph_7[5] = {7, 1, 1, 1, 1};
    static constexpr std::uint8_t glyph_8[5] = {7, 5, 7, 5, 7};
    static constexpr std::uint8_t glyph_9[5] = {7, 5, 7, 1, 7};
    static constexpr std::uint8_t glyph_A[5] = {2, 5, 7, 5, 5};
    static constexpr std::uint8_t glyph_B[5] = {6, 5, 6, 5, 6};
    static constexpr std::uint8_t glyph_C[5] = {3, 4, 4, 4, 3};
    static constexpr std::uint8_t glyph_D[5] = {6, 5, 5, 5, 6};
    static constexpr std::uint8_t glyph_E[5] = {7, 4, 6, 4, 7};
    static constexpr std::uint8_t glyph_F[5] = {7, 4, 6, 4, 4};
    static constexpr std::uint8_t glyph_G[5] = {3, 4, 5, 5, 3};
    static constexpr std::uint8_t glyph_H[5] = {5, 5, 7, 5, 5};
    static constexpr std::uint8_t glyph_I[5] = {7, 2, 2, 2, 7};
    static constexpr std::uint8_t glyph_J[5] = {1, 1, 1, 5, 2};
    static constexpr std::uint8_t glyph_K[5] = {5, 5, 6, 5, 5};
    static constexpr std::uint8_t glyph_L[5] = {4, 4, 4, 4, 7};
    static constexpr std::uint8_t glyph_M[5] = {5, 7, 7, 5, 5};
    static constexpr std::uint8_t glyph_N[5] = {5, 7, 7, 7, 5};
    static constexpr std::uint8_t glyph_O[5] = {2, 5, 5, 5, 2};
    static constexpr std::uint8_t glyph_P[5] = {6, 5, 6, 4, 4};
    static constexpr std::uint8_t glyph_Q[5] = {2, 5, 5, 7, 3};
    static constexpr std::uint8_t glyph_R[5] = {6, 5, 6, 5, 5};
    static constexpr std::uint8_t glyph_S[5] = {3, 4, 2, 1, 6};
    static constexpr std::uint8_t glyph_T[5] = {7, 2, 2, 2, 2};
    static constexpr std::uint8_t glyph_U[5] = {5, 5, 5, 5, 7};
    static constexpr std::uint8_t glyph_V[5] = {5, 5, 5, 5, 2};
    static constexpr std::uint8_t glyph_W[5] = {5, 5, 7, 7, 5};
    static constexpr std::uint8_t glyph_X[5] = {5, 5, 2, 5, 5};
    static constexpr std::uint8_t glyph_Y[5] = {5, 5, 2, 2, 2};
    static constexpr std::uint8_t glyph_Z[5] = {7, 1, 2, 4, 7};

    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(c)))) {
    case ' ': return glyph_space;
    case '-': return glyph_minus;
    case '.': return glyph_dot;
    case ':': return glyph_colon;
    case '%': return glyph_percent;
    case '0': return glyph_0;
    case '1': return glyph_1;
    case '2': return glyph_2;
    case '3': return glyph_3;
    case '4': return glyph_4;
    case '5': return glyph_5;
    case '6': return glyph_6;
    case '7': return glyph_7;
    case '8': return glyph_8;
    case '9': return glyph_9;
    case 'A': return glyph_A;
    case 'B': return glyph_B;
    case 'C': return glyph_C;
    case 'D': return glyph_D;
    case 'E': return glyph_E;
    case 'F': return glyph_F;
    case 'G': return glyph_G;
    case 'H': return glyph_H;
    case 'I': return glyph_I;
    case 'J': return glyph_J;
    case 'K': return glyph_K;
    case 'L': return glyph_L;
    case 'M': return glyph_M;
    case 'N': return glyph_N;
    case 'O': return glyph_O;
    case 'P': return glyph_P;
    case 'Q': return glyph_Q;
    case 'R': return glyph_R;
    case 'S': return glyph_S;
    case 'T': return glyph_T;
    case 'U': return glyph_U;
    case 'V': return glyph_V;
    case 'W': return glyph_W;
    case 'X': return glyph_X;
    case 'Y': return glyph_Y;
    case 'Z': return glyph_Z;
    default: return glyph_space;
    }
}

}  // namespace

const char* CoreS3SeBoard::name() const {
    return "M5Stack CoreS3 SE";
}

bool CoreS3SeBoard::begin() {
    if (!init_i2c_bus()) {
        return false;
    }
    if (!init_io_expander()) {
        return false;
    }
    if (!init_pmu()) {
        return false;
    }
    if (!init_lcd()) {
        return false;
    }

    touch_ready_ = init_touch();
    if (!touch_ready_) {
        ESP_LOGW(kTag, "touch init failed, touch-to-talk disabled");
    }

    clear(walkie_rgb565(10, 16, 24));
    return flush();
}

void CoreS3SeBoard::update() {
    poll_touch();
}

bool CoreS3SeBoard::input_ready() const {
    return touch_ready_;
}

const char* CoreS3SeBoard::input_name() const {
    return "touch";
}

bool CoreS3SeBoard::ptt_down() const {
    return ptt_down_;
}

const char* CoreS3SeBoard::ptt_label() const {
    return "TOUCH";
}

int CoreS3SeBoard::display_width() const {
    return kDisplayWidth;
}

int CoreS3SeBoard::display_height() const {
    return kDisplayHeight;
}

i2c_master_bus_handle_t CoreS3SeBoard::i2c_bus() const {
    return i2c_bus_;
}

void CoreS3SeBoard::clear(std::uint16_t color) {
    fill_rect(0, 0, kDisplayWidth, kDisplayHeight, color);
}

void CoreS3SeBoard::fill_rect(int x, int y, int width, int height, std::uint16_t color) {
    if (x < 0) {
        width += x;
        x = 0;
    }
    if (y < 0) {
        height += y;
        y = 0;
    }
    if (x + width > kDisplayWidth) {
        width = kDisplayWidth - x;
    }
    if (y + height > kDisplayHeight) {
        height = kDisplayHeight - y;
    }
    if (width <= 0 || height <= 0) {
        return;
    }

    for (int row = y; row < y + height; ++row) {
        auto* dst = &s_framebuffer[static_cast<std::size_t>(row * kDisplayWidth + x)];
        for (int col = 0; col < width; ++col) {
            dst[col] = color;
        }
    }
}

void CoreS3SeBoard::draw_frame(int x, int y, int width, int height, int thickness, std::uint16_t color) {
    fill_rect(x, y, width, thickness, color);
    fill_rect(x, y + height - thickness, width, thickness, color);
    fill_rect(x, y, thickness, height, color);
    fill_rect(x + width - thickness, y, thickness, height, color);
}

void CoreS3SeBoard::draw_text(int x, int y, const char* text, int scale, std::uint16_t color) {
    if (text == nullptr || scale <= 0) {
        return;
    }

    int cursor_x = x;
    int cursor_y = y;
    while (*text != '\0') {
        const char ch = *text++;
        if (ch == '\n') {
            cursor_x = x;
            cursor_y += 7 * scale;
            continue;
        }

        const auto* glyph = glyph_for_char(ch);
        for (int row = 0; row < 5; ++row) {
            for (int col = 0; col < 3; ++col) {
                if ((glyph[row] & (1U << (2 - col))) != 0U) {
                    fill_rect(cursor_x + col * scale, cursor_y + row * scale, scale, scale, color);
                }
            }
        }
        cursor_x += 4 * scale;
    }
}

bool CoreS3SeBoard::flush() {
    if (lcd_io_ == nullptr) {
        ESP_LOGE(kTag, "flush called before LCD init");
        return false;
    }

    const std::uint8_t col_data[] = {
        0x00,
        0x00,
        static_cast<std::uint8_t>((kDisplayWidth - 1) >> 8),
        static_cast<std::uint8_t>(kDisplayWidth - 1),
    };
    const std::uint8_t row_data[] = {
        0x00,
        0x00,
        static_cast<std::uint8_t>((kDisplayHeight - 1) >> 8),
        static_cast<std::uint8_t>(kDisplayHeight - 1),
    };

    if (!log_if_error(esp_lcd_panel_io_tx_param(lcd_io_, LCD_CMD_CASET, col_data, sizeof(col_data)), "set LCD column")) {
        return false;
    }
    if (!log_if_error(esp_lcd_panel_io_tx_param(lcd_io_, LCD_CMD_RASET, row_data, sizeof(row_data)), "set LCD row")) {
        return false;
    }
    if (!log_if_error(
            esp_lcd_panel_io_tx_color(lcd_io_, LCD_CMD_RAMWR, s_framebuffer.data(), s_framebuffer.size() * sizeof(s_framebuffer[0])),
            "flush LCD framebuffer")) {
        return false;
    }
    return log_if_error(esp_lcd_panel_io_tx_param(lcd_io_, -1, nullptr, 0), "wait LCD idle");
}

void CoreS3SeBoard::show_error(const char* line1, const char* line2) {
    const auto bg = walkie_rgb565(16, 12, 18);
    const auto panel = walkie_rgb565(64, 20, 28);
    const auto border = walkie_rgb565(255, 116, 92);
    const auto text = walkie_rgb565(255, 240, 236);
    const auto dim = walkie_rgb565(224, 176, 168);
    const int panel_x = 18;
    const int panel_y = 40;
    const int panel_w = kDisplayWidth - 36;
    const int panel_h = kDisplayHeight - 80;

    clear(bg);
    fill_rect(panel_x, panel_y, panel_w, panel_h, panel);
    draw_frame(panel_x, panel_y, panel_w, panel_h, 2, border);
    if (line1 != nullptr) {
        const int scale = 2;
        draw_text((kDisplayWidth - text_width(line1, scale)) / 2, panel_y + 30, line1, scale, text);
    }
    if (line2 != nullptr) {
        const int scale = 2;
        draw_text((kDisplayWidth - text_width(line2, scale)) / 2, panel_y + 74, line2, scale, dim);
    }
    flush();
}

bool CoreS3SeBoard::init_i2c_bus() {
    i2c_master_bus_config_t bus_cfg{};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = cores3se::hw::kPinI2cSda;
    bus_cfg.scl_io_num = cores3se::hw::kPinI2cScl;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;
    return log_if_error(i2c_new_master_bus(&bus_cfg, &i2c_bus_), "create I2C bus");
}

bool CoreS3SeBoard::init_io_expander() {
    if (i2c_bus_ == nullptr) {
        return false;
    }

    i2c_device_config_t dev_cfg{};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = cores3se::hw::kAw9523Addr;
    dev_cfg.scl_speed_hz = cores3se::hw::kI2cSpeedHz;
    if (!log_if_error(i2c_master_bus_add_device(i2c_bus_, &dev_cfg, &aw9523_dev_), "add AW9523")) {
        aw9523_dev_ = nullptr;
        return false;
    }

    std::uint8_t id = 0;
    if (!aw9523_read_reg(cores3se::hw::kAw9523RegId, id)) {
        return false;
    }
    if (id != cores3se::hw::kAw9523ExpectedId) {
        ESP_LOGE(kTag, "unexpected AW9523 id: 0x%02X", id);
        return false;
    }

    gpio_config_t spi_probe_cfg{};
    spi_probe_cfg.pin_bit_mask = (1ULL << cores3se::hw::kPinLcdDc) | (1ULL << cores3se::hw::kPinLcdSclk) |
                                 (1ULL << cores3se::hw::kPinLcdMosi);
    spi_probe_cfg.mode = GPIO_MODE_INPUT;
    spi_probe_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    spi_probe_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    spi_probe_cfg.intr_type = GPIO_INTR_DISABLE;
    if (!log_if_error(gpio_config(&spi_probe_cfg), "probe LCD SPI pullups")) {
        return false;
    }

    const bool enable_bus_5v = gpio_get_level(cores3se::hw::kPinLcdDc) == 0 &&
                               gpio_get_level(cores3se::hw::kPinLcdSclk) == 0 &&
                               gpio_get_level(cores3se::hw::kPinLcdMosi) == 0;

    // Match the shared upstream CoreS3/CoreS3SE bring-up: M5GFX seeds the AW9523
    // outputs and M5Unified/UserDemo forces BOOST_EN high.
    std::uint8_t output0_mask = static_cast<std::uint8_t>(0x01U | cores3se::hw::kAw9523SpeakerEnableMask);
    if (enable_bus_5v) {
        output0_mask = static_cast<std::uint8_t>(output0_mask | cores3se::hw::kAw9523BusEnableMask);
    }
    if (!aw9523_update_bits(cores3se::hw::kAw9523RegOutput0, output0_mask, 0)) {
        return false;
    }
    if (!aw9523_update_bits(
            cores3se::hw::kAw9523RegOutput1, static_cast<std::uint8_t>(0x03U | cores3se::hw::kAw9523BoostEnableMask), 0)) {
        return false;
    }
    if (!aw9523_write_reg(cores3se::hw::kAw9523RegConfig0, 0b00011000)) {
        return false;
    }
    if (!aw9523_write_reg(cores3se::hw::kAw9523RegConfig1, 0b00001100)) {
        return false;
    }
    if (!aw9523_write_reg(cores3se::hw::kAw9523RegGlobalControl, 0b00010000)) {
        return false;
    }
    if (!aw9523_write_reg(cores3se::hw::kAw9523RegLedMode0, 0xFF)) {
        return false;
    }
    if (!aw9523_write_reg(cores3se::hw::kAw9523RegLedMode1, 0xFF)) {
        return false;
    }

    ESP_LOGI(kTag, "AW9523 ready: bus_5v=%s boost=on", enable_bus_5v ? "enabled" : "off");
    clear_touch_interrupt();
    return true;
}

bool CoreS3SeBoard::init_pmu() {
    if (i2c_bus_ == nullptr) {
        return false;
    }

    i2c_device_config_t dev_cfg{};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = cores3se::hw::kAxp2101Addr;
    dev_cfg.scl_speed_hz = cores3se::hw::kI2cSpeedHz;
    if (!log_if_error(i2c_master_bus_add_device(i2c_bus_, &dev_cfg, &axp2101_dev_), "add AXP2101")) {
        axp2101_dev_ = nullptr;
        return false;
    }

    std::uint8_t status = 0;
    if (!axp_read_reg(0x03, status)) {
        return false;
    }

    static constexpr std::uint8_t kInitPairs[] = {
        kAxp2101RegEnable0, 0xBF,
        kAxp2101RegAldo1, 18 - 5,
        kAxp2101RegAldo2, 33 - 5,
        kAxp2101RegAldo3, 33 - 5,
        kAxp2101RegAldo4, 33 - 5,
        kAxp2101RegPowerKey, 0x00,
        kAxp2101RegChargeLed, 0x11,
        kAxp2101RegCommonConfig, 0x30,
        kAxp2101RegAdcEnable, 0x0F,
    };

    if (!axp_write_pairs(kInitPairs, sizeof(kInitPairs))) {
        return false;
    }
    return set_backlight(kBacklightBrightness);
}

bool CoreS3SeBoard::init_lcd() {
    if (!aw9523_update_bits(cores3se::hw::kAw9523RegOutput1, 0, cores3se::hw::kAw9523LcdResetMask)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(8));

    spi_bus_config_t bus_cfg{};
    bus_cfg.sclk_io_num = cores3se::hw::kPinLcdSclk;
    bus_cfg.mosi_io_num = cores3se::hw::kPinLcdMosi;
    bus_cfg.miso_io_num = -1;
    bus_cfg.quadwp_io_num = -1;
    bus_cfg.quadhd_io_num = -1;
    bus_cfg.max_transfer_sz = kDisplayWidth * kDisplayHeight * static_cast<int>(sizeof(std::uint16_t));
    if (!log_if_error(spi_bus_initialize(kLcdHost, &bus_cfg, SPI_DMA_CH_AUTO), "init LCD SPI")) {
        return false;
    }

    esp_lcd_panel_io_spi_config_t io_cfg{};
    io_cfg.cs_gpio_num = cores3se::hw::kPinLcdCs;
    io_cfg.dc_gpio_num = cores3se::hw::kPinLcdDc;
    io_cfg.spi_mode = 0;
    io_cfg.pclk_hz = kLcdPixelClockHz;
    io_cfg.trans_queue_depth = 1;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    io_cfg.flags.sio_mode = 1;
    if (!log_if_error(
            esp_lcd_new_panel_io_spi(static_cast<esp_lcd_spi_bus_handle_t>(kLcdHost), &io_cfg, &lcd_io_),
            "create LCD IO")) {
        return false;
    }

    if (!aw9523_update_bits(cores3se::hw::kAw9523RegOutput1, cores3se::hw::kAw9523LcdResetMask, 0)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(64));

    const auto tx_param = [this](int cmd, const void* data, std::size_t size, const char* what) {
        return log_if_error(esp_lcd_panel_io_tx_param(lcd_io_, cmd, data, size), what);
    };

    if (!tx_param(LCD_CMD_SWRESET, nullptr, 0, "LCD SWRESET")) return false;
    vTaskDelay(pdMS_TO_TICKS(20));
    if (!tx_param(kLcdCmdSetextc, kLcdSetextc, sizeof(kLcdSetextc), "LCD SETEXTC")) return false;
    if (!tx_param(kLcdCmdPwctr1, kLcdPwctr1, sizeof(kLcdPwctr1), "LCD PWCTR1")) return false;
    if (!tx_param(kLcdCmdPwctr2, kLcdPwctr2, sizeof(kLcdPwctr2), "LCD PWCTR2")) return false;
    if (!tx_param(kLcdCmdVmctr1, kLcdVmctr1, sizeof(kLcdVmctr1), "LCD VMCTR1")) return false;
    if (!tx_param(0xB0, kLcdB0, sizeof(kLcdB0), "LCD B0")) return false;
    if (!tx_param(0xF6, kLcdF6, sizeof(kLcdF6), "LCD F6")) return false;
    if (!tx_param(0xE0, kLcdGammaPos, sizeof(kLcdGammaPos), "LCD GMCTRP1")) return false;
    if (!tx_param(0xE1, kLcdGammaNeg, sizeof(kLcdGammaNeg), "LCD GMCTRN1")) return false;
    if (!tx_param(kLcdCmdDfunctr, kLcdDfunctr, sizeof(kLcdDfunctr), "LCD DFUNCTR")) return false;
    if (!tx_param(LCD_CMD_SLPOUT, nullptr, 0, "LCD SLPOUT")) return false;
    vTaskDelay(pdMS_TO_TICKS(120));
    if (!tx_param(LCD_CMD_COLMOD, &kLcdColmod, 1, "LCD COLMOD")) return false;
    if (!tx_param(LCD_CMD_MADCTL, &kLcdMadctl, 1, "LCD MADCTL")) return false;
    if (!tx_param(LCD_CMD_IDMOFF, nullptr, 0, "LCD IDMOFF")) return false;
    if (!tx_param(LCD_CMD_INVON, nullptr, 0, "LCD INVON")) return false;
    if (!tx_param(LCD_CMD_DISPON, nullptr, 0, "LCD DISPON")) return false;
    vTaskDelay(pdMS_TO_TICKS(20));

    draw_boot_pattern();
    return flush();
}

bool CoreS3SeBoard::init_touch() {
    gpio_config_t int_cfg{};
    int_cfg.pin_bit_mask = 1ULL << cores3se::hw::kPinTouchInt;
    int_cfg.mode = GPIO_MODE_INPUT;
    int_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    int_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    int_cfg.intr_type = GPIO_INTR_DISABLE;
    if (!log_if_error(gpio_config(&int_cfg), "config touch INT")) {
        return false;
    }

    i2c_device_config_t dev_cfg{};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = cores3se::hw::kTouchAddr;
    dev_cfg.scl_speed_hz = cores3se::hw::kI2cSpeedHz;
    if (!log_if_error(i2c_master_bus_add_device(i2c_bus_, &dev_cfg, &touch_dev_), "add FT6336")) {
        touch_dev_ = nullptr;
        return false;
    }

    if (!touch_write_reg(kTouchRegDevMode, 0x00)) {
        return false;
    }

    std::uint8_t info[6] = {};
    if (!touch_read(kTouchRegCipher, info, sizeof(info))) {
        return false;
    }
    if (!touch_write_reg(kTouchRegIntMode, 0x00)) {
        return false;
    }

    clear_touch_interrupt();
    ESP_LOGI(kTag, "FT6336 ready: cipher=0x%02X vendor=0x%02X", info[0], info[5]);
    return info[5] != 0;
}

void CoreS3SeBoard::poll_touch() {
    if (!touch_ready_ || touch_dev_ == nullptr) {
        ptt_down_ = false;
        return;
    }

    if (gpio_get_level(cores3se::hw::kPinTouchInt) != 0) {
        ptt_down_ = false;
        return;
    }

    std::uint8_t points = 0;
    if (!touch_read(kTouchRegPoints, &points, sizeof(points))) {
        ptt_down_ = false;
        clear_touch_interrupt();
        return;
    }

    points &= 0x0F;
    if (points == 0 || points > 5) {
        ptt_down_ = false;
        clear_touch_interrupt();
        return;
    }

    std::uint8_t raw[6] = {};
    if (!touch_read(kTouchRegPoint1, raw, sizeof(raw))) {
        ptt_down_ = false;
        clear_touch_interrupt();
        return;
    }

    const int x = static_cast<int>(((raw[0] & 0x0Fu) << 8) | raw[1]);
    const int y = static_cast<int>(((raw[2] & 0x0Fu) << 8) | raw[3]);
    ptt_down_ = (x >= 0 && x < kDisplayWidth && y >= (kDisplayHeight - kTouchPttBandHeight) && y < kDisplayHeight);
}

void CoreS3SeBoard::clear_touch_interrupt() {
    std::uint8_t ignored = 0;
    if (aw9523_dev_ != nullptr) {
        aw9523_read_reg(cores3se::hw::kAw9523RegInput0, ignored);
        aw9523_read_reg(cores3se::hw::kAw9523RegInput1, ignored);
    }
}

void CoreS3SeBoard::draw_boot_pattern() {
    fill_rect(0, 0, kDisplayWidth, kDisplayHeight / 3, walkie_rgb565(255, 104, 56));
    fill_rect(0, kDisplayHeight / 3, kDisplayWidth, kDisplayHeight / 3, walkie_rgb565(246, 199, 70));
    fill_rect(0, (kDisplayHeight * 2) / 3, kDisplayWidth, kDisplayHeight / 3, walkie_rgb565(58, 163, 243));
    draw_text(18, 18, "ESP WALKIE", 2, walkie_rgb565(255, 255, 255));
    draw_text(18, 38, "CORES3 SE", 2, walkie_rgb565(16, 24, 32));
}

bool CoreS3SeBoard::aw9523_write_reg(std::uint8_t reg, std::uint8_t value) {
    if (aw9523_dev_ == nullptr) {
        return false;
    }
    const std::uint8_t data[] = {reg, value};
    return log_if_error(i2c_master_transmit(aw9523_dev_, data, sizeof(data), kI2cTimeoutMs), "write AW9523 register");
}

bool CoreS3SeBoard::aw9523_read_reg(std::uint8_t reg, std::uint8_t& value) {
    if (aw9523_dev_ == nullptr) {
        return false;
    }
    return log_if_error(i2c_master_transmit_receive(aw9523_dev_, &reg, 1, &value, sizeof(value), kI2cTimeoutMs), "read AW9523 register");
}

bool CoreS3SeBoard::aw9523_update_bits(std::uint8_t reg, std::uint8_t set_mask, std::uint8_t clear_mask) {
    std::uint8_t value = 0;
    if (!aw9523_read_reg(reg, value)) {
        return false;
    }
    value = static_cast<std::uint8_t>((value | set_mask) & ~clear_mask);
    return aw9523_write_reg(reg, value);
}

bool CoreS3SeBoard::axp_write_reg(std::uint8_t reg, std::uint8_t value) {
    if (axp2101_dev_ == nullptr) {
        return false;
    }
    const std::uint8_t data[] = {reg, value};
    return log_if_error(i2c_master_transmit(axp2101_dev_, data, sizeof(data), kI2cTimeoutMs), "write AXP2101 register");
}

bool CoreS3SeBoard::axp_read_reg(std::uint8_t reg, std::uint8_t& value) {
    if (axp2101_dev_ == nullptr) {
        return false;
    }
    return log_if_error(i2c_master_transmit_receive(axp2101_dev_, &reg, 1, &value, sizeof(value), kI2cTimeoutMs), "read AXP2101 register");
}

bool CoreS3SeBoard::axp_write_pairs(const std::uint8_t* pairs, std::size_t size) {
    if (pairs == nullptr || (size & 1U) != 0U) {
        return false;
    }
    for (std::size_t i = 0; i < size; i += 2) {
        if (!axp_write_reg(pairs[i], pairs[i + 1])) {
            return false;
        }
    }
    return true;
}

bool CoreS3SeBoard::set_backlight(std::uint8_t brightness) {
    if (axp2101_dev_ == nullptr) {
        return false;
    }

    std::uint8_t enable0 = 0;
    if (!axp_read_reg(kAxp2101RegEnable0, enable0)) {
        return false;
    }

    std::uint8_t raw = 0;
    if (brightness != 0) {
        raw = static_cast<std::uint8_t>((static_cast<unsigned>(brightness) + 641U) >> 5);
        if (raw > 0x1F) {
            raw = 0x1F;
        }
        enable0 = static_cast<std::uint8_t>(enable0 | 0x80);
    } else {
        enable0 = static_cast<std::uint8_t>(enable0 & ~0x80U);
    }

    if (!axp_write_reg(kAxp2101RegEnable0, enable0)) {
        return false;
    }
    return axp_write_reg(kAxp2101RegDldo1, raw);
}

bool CoreS3SeBoard::touch_write_reg(std::uint8_t reg, std::uint8_t value) {
    if (touch_dev_ == nullptr) {
        return false;
    }
    const std::uint8_t data[] = {reg, value};
    return log_if_error(i2c_master_transmit(touch_dev_, data, sizeof(data), kI2cTimeoutMs), "write FT6336 register");
}

bool CoreS3SeBoard::touch_read(std::uint8_t reg, void* data, std::size_t size) {
    if (touch_dev_ == nullptr || data == nullptr || size == 0) {
        return false;
    }
    return log_if_error(
        i2c_master_transmit_receive(touch_dev_, &reg, 1, static_cast<std::uint8_t*>(data), size, kI2cTimeoutMs),
        "read FT6336");
}
