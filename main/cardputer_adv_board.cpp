#include "cardputer_adv_board.hpp"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <utility>

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_lcd_io_spi.h>
#include <esp_lcd_panel_commands.h>
#include <esp_lcd_panel_io.h>
#include <esp_log.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {

constexpr const char* kTag = "cardputer_board";

constexpr gpio_num_t kPinButtonA = GPIO_NUM_0;
constexpr gpio_num_t kPinI2cScl = GPIO_NUM_9;
constexpr gpio_num_t kPinI2cSda = GPIO_NUM_8;
constexpr gpio_num_t kPinLcdMosi = GPIO_NUM_35;
constexpr gpio_num_t kPinLcdSclk = GPIO_NUM_36;
constexpr gpio_num_t kPinLcdDc = GPIO_NUM_34;
constexpr gpio_num_t kPinLcdCs = GPIO_NUM_37;
constexpr gpio_num_t kPinLcdRst = GPIO_NUM_33;
constexpr gpio_num_t kPinLcdBl = GPIO_NUM_38;

constexpr std::uint8_t kTca8418Addr = 0x34;
constexpr std::uint32_t kTca8418FreqHz = 400000;
constexpr spi_host_device_t kLcdHost = SPI3_HOST;
constexpr std::uint32_t kLcdPixelClockHz = 40000000;

constexpr int kLcdPanelWidth = 135;
constexpr int kLcdPanelHeight = 240;
constexpr int kLcdMemoryWidth = 240;
constexpr int kLcdMemoryHeight = 320;
constexpr int kLcdOffsetX = 52;
constexpr int kLcdOffsetY = 40;
constexpr int kLcdRotation = 1;

constexpr std::uint8_t kLcdCmdRamctrl = 0xB0;
constexpr std::uint8_t kLcdCmdGctrl = 0xB7;
constexpr std::uint8_t kLcdCmdVcoms = 0xBB;
constexpr std::uint8_t kLcdCmdLcmctrl = 0xC0;
constexpr std::uint8_t kLcdCmdVdvvrhen = 0xC2;
constexpr std::uint8_t kLcdCmdVrhs = 0xC3;
constexpr std::uint8_t kLcdCmdVdvset = 0xC4;
constexpr std::uint8_t kLcdCmdPwctrl1 = 0xD0;
constexpr std::uint8_t kLcdCmdPvgamctrl = 0xE0;
constexpr std::uint8_t kLcdCmdNvgamctrl = 0xE1;

constexpr std::uint8_t kTcaRegCfg = 0x01;
constexpr std::uint8_t kTcaRegIntStat = 0x02;
constexpr std::uint8_t kTcaRegKeyLckEc = 0x03;
constexpr std::uint8_t kTcaRegKeyEventA = 0x04;
constexpr std::uint8_t kTcaRegGpioIntEn1 = 0x1A;
constexpr std::uint8_t kTcaRegGpioIntEn2 = 0x1B;
constexpr std::uint8_t kTcaRegGpioIntEn3 = 0x1C;
constexpr std::uint8_t kTcaRegKpGpio1 = 0x1D;
constexpr std::uint8_t kTcaRegKpGpio2 = 0x1E;
constexpr std::uint8_t kTcaRegKpGpio3 = 0x1F;
constexpr std::uint8_t kTcaRegGpiEm1 = 0x20;
constexpr std::uint8_t kTcaRegGpiEm2 = 0x21;
constexpr std::uint8_t kTcaRegGpiEm3 = 0x22;
constexpr std::uint8_t kTcaRegGpioDir1 = 0x23;
constexpr std::uint8_t kTcaRegGpioDir2 = 0x24;
constexpr std::uint8_t kTcaRegGpioDir3 = 0x25;
constexpr std::uint8_t kTcaRegGpioIntLvl1 = 0x26;
constexpr std::uint8_t kTcaRegGpioIntLvl2 = 0x27;
constexpr std::uint8_t kTcaRegGpioIntLvl3 = 0x28;
constexpr std::uint8_t kTcaRegDebounceDis1 = 0x29;
constexpr std::uint8_t kTcaRegDebounceDis2 = 0x2A;
constexpr std::uint8_t kTcaRegDebounceDis3 = 0x2B;

constexpr std::uint8_t kTcaCfgGpiIen = 0x02;
constexpr std::uint8_t kTcaCfgKeIen = 0x01;
constexpr int kKeyRows = 4;
constexpr int kKeyCols = 14;

std::array<std::uint16_t, CardputerAdvBoard::kDisplayWidth * CardputerAdvBoard::kDisplayHeight> s_framebuffer{};

bool log_if_error(esp_err_t err, const char* what) {
    if (err == ESP_OK) {
        return true;
    }
    ESP_LOGE(kTag, "%s: %s", what, esp_err_to_name(err));
    return false;
}

std::uint8_t lcd_madctl_for_rotation(std::uint8_t rotation) {
    static constexpr std::uint8_t kMadctlTable[] = {
        0,
        LCD_CMD_MV_BIT | LCD_CMD_MX_BIT | LCD_CMD_MH_BIT,
        LCD_CMD_MX_BIT | LCD_CMD_MH_BIT | LCD_CMD_MY_BIT | LCD_CMD_ML_BIT,
        LCD_CMD_MV_BIT | LCD_CMD_MY_BIT | LCD_CMD_ML_BIT,
        LCD_CMD_MY_BIT | LCD_CMD_ML_BIT,
        LCD_CMD_MV_BIT,
        LCD_CMD_MX_BIT | LCD_CMD_MH_BIT,
        LCD_CMD_MV_BIT | LCD_CMD_MX_BIT | LCD_CMD_MY_BIT | LCD_CMD_MH_BIT | LCD_CMD_ML_BIT,
    };
    return static_cast<std::uint8_t>(kMadctlTable[rotation & 7] | LCD_CMD_BGR_BIT);
}

const std::uint8_t* glyph_for_char(char c) {
    static constexpr std::uint8_t glyph_space[5] = {0, 0, 0, 0, 0};
    static constexpr std::uint8_t glyph_minus[5] = {0, 0, 7, 0, 0};
    static constexpr std::uint8_t glyph_dot[5] = {0, 0, 0, 0, 2};
    static constexpr std::uint8_t glyph_colon[5] = {0, 2, 0, 2, 0};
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

const char* CardputerAdvBoard::name() const {
    return "Cardputer ADV";
}

bool CardputerAdvBoard::begin() {
    gpio_config_t button_cfg{};
    button_cfg.pin_bit_mask = 1ULL << kPinButtonA;
    button_cfg.mode = GPIO_MODE_INPUT;
    button_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    button_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    button_cfg.intr_type = GPIO_INTR_DISABLE;
    if (!log_if_error(gpio_config(&button_cfg), "config button")) {
        return false;
    }

    if (!init_lcd()) {
        return false;
    }
    if (!init_i2c_bus()) {
        return false;
    }

    keyboard_ready_ = init_keyboard();
    if (!keyboard_ready_) {
        ESP_LOGW(kTag, "keyboard init failed, Ctrl-to-talk disabled");
    }

    clear(rgb565(10, 16, 24));
    return flush();
}

void CardputerAdvBoard::update() {
    static constexpr char layout[4][15] = {
        "`1234567890-=\b", "\tQWERTYUIOP[]\\", "  ASDFGHJKL;'\n", "   ZXCVBNM,./ "
    };
    key_count_ = 0;
    if (!keyboard_ready_ || tca_dev_ == nullptr) {
        return;
    }

    std::uint8_t count = 0;
    if (!tca_available_events(count)) {
        return;
    }

    while (count-- > 0) {
        std::uint8_t raw = 0;
        if (!tca_read_reg(kTcaRegKeyEventA, raw)) {
            break;
        }
        KeyEvent event = decode_event(raw);
        if (!remap_event(event)) {
            continue;
        }
        if (event.pressed && !pressed_cells_[event.row][event.col] && key_count_ < keys_.size()) {
            const char key = layout[event.row][event.col];
            if (key != ' ') keys_[key_count_++] = key;
        }
        pressed_cells_[event.row][event.col] = event.pressed;
    }

    tca_write_reg(kTcaRegIntStat, 0x01);
}

bool CardputerAdvBoard::left_ctrl_down() const {
    return pressed_cells_[3][0];
}

void CardputerAdvBoard::clear(std::uint16_t color) {
    fill_rect(0, 0, kDisplayWidth, kDisplayHeight, color);
}

void CardputerAdvBoard::fill_rect(int x, int y, int width, int height, std::uint16_t color) {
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

void CardputerAdvBoard::draw_frame(int x, int y, int width, int height, int thickness, std::uint16_t color) {
    fill_rect(x, y, width, thickness, color);
    fill_rect(x, y + height - thickness, width, thickness, color);
    fill_rect(x, y, thickness, height, color);
    fill_rect(x + width - thickness, y, thickness, height, color);
}

void CardputerAdvBoard::draw_text(int x, int y, const char* text, int scale, std::uint16_t color) {
    if (text == nullptr || scale <= 0) {
        return;
    }

    const int glyph_w = 3 * scale;
    const int glyph_h = 5 * scale;
    int cursor_x = x;
    int cursor_y = y;

    while (*text != '\0') {
        const char ch = *text++;
        if (ch == '\n') {
            cursor_x = x;
            cursor_y += glyph_h + scale * 2;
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
        cursor_x += glyph_w + scale;
    }
}

bool CardputerAdvBoard::flush() {
    if (lcd_io_ == nullptr) {
        ESP_LOGE(kTag, "flush called before LCD init");
        return false;
    }

    const std::uint16_t x0 = lcd_colstart_;
    const std::uint16_t x1 = static_cast<std::uint16_t>(kDisplayWidth - 1 + lcd_colstart_);
    const std::uint16_t y0 = lcd_rowstart_;
    const std::uint16_t y1 = static_cast<std::uint16_t>(kDisplayHeight - 1 + lcd_rowstart_);
    const std::uint8_t col_data[] = {
        static_cast<std::uint8_t>(x0 >> 8),
        static_cast<std::uint8_t>(x0),
        static_cast<std::uint8_t>(x1 >> 8),
        static_cast<std::uint8_t>(x1),
    };
    const std::uint8_t row_data[] = {
        static_cast<std::uint8_t>(y0 >> 8),
        static_cast<std::uint8_t>(y0),
        static_cast<std::uint8_t>(y1 >> 8),
        static_cast<std::uint8_t>(y1),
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

void CardputerAdvBoard::show_error(const char* line1, const char* line2) {
    const auto bg = rgb565(16, 12, 18);
    const auto panel = rgb565(64, 20, 28);
    const auto border = rgb565(255, 116, 92);
    const auto text = rgb565(255, 240, 236);
    const auto dim = rgb565(224, 176, 168);

    clear(bg);
    fill_rect(10, 16, 220, 102, panel);
    draw_frame(10, 16, 220, 102, 2, border);
    draw_text(24, 28, line1, 2, text);
    if (line2 != nullptr) {
        draw_text(24, 64, line2, 1, dim);
    }
    flush();
}

bool CardputerAdvBoard::init_lcd() {
    static constexpr std::uint8_t kGammaPos[] = {
        0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0E, 0x12, 0x14, 0x17,
    };
    static constexpr std::uint8_t kGammaNeg[] = {
        0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x31, 0x54, 0x47, 0x0E, 0x1C, 0x17, 0x1B, 0x1E,
    };

    gpio_config_t lcd_gpio_cfg{};
    lcd_gpio_cfg.pin_bit_mask = (1ULL << kPinLcdBl) | (1ULL << kPinLcdRst);
    lcd_gpio_cfg.mode = GPIO_MODE_OUTPUT;
    lcd_gpio_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    lcd_gpio_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    lcd_gpio_cfg.intr_type = GPIO_INTR_DISABLE;
    if (!log_if_error(gpio_config(&lcd_gpio_cfg), "config LCD GPIO")) {
        return false;
    }
    if (!log_if_error(gpio_set_level(kPinLcdBl, 0), "disable backlight")) {
        return false;
    }

    spi_bus_config_t bus_cfg{};
    bus_cfg.sclk_io_num = kPinLcdSclk;
    bus_cfg.mosi_io_num = kPinLcdMosi;
    bus_cfg.miso_io_num = -1;
    bus_cfg.quadwp_io_num = -1;
    bus_cfg.quadhd_io_num = -1;
    bus_cfg.max_transfer_sz = kDisplayWidth * kDisplayHeight * static_cast<int>(sizeof(std::uint16_t));
    if (!log_if_error(spi_bus_initialize(kLcdHost, &bus_cfg, SPI_DMA_CH_AUTO), "init LCD SPI")) {
        return false;
    }

    esp_lcd_panel_io_spi_config_t io_cfg{};
    io_cfg.cs_gpio_num = kPinLcdCs;
    io_cfg.dc_gpio_num = kPinLcdDc;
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

    int ox = kLcdOffsetX;
    int oy = kLcdOffsetY;
    int pw = kLcdPanelWidth;
    int ph = kLcdPanelHeight;
    int mw = kLcdMemoryWidth;
    int mh = kLcdMemoryHeight;
    if ((kLcdRotation & 1) != 0) {
        std::swap(ox, oy);
        std::swap(pw, ph);
        std::swap(mw, mh);
    }
    lcd_colstart_ = static_cast<std::uint16_t>((kLcdRotation & 2) != 0 ? (mw - (pw + ox)) : ox);
    lcd_rowstart_ = static_cast<std::uint16_t>(((1U << kLcdRotation) & 0x96U) != 0 ? (mh - (ph + oy)) : oy);

    if (!log_if_error(gpio_set_level(kPinLcdRst, 0), "assert LCD reset")) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(8));
    if (!log_if_error(gpio_set_level(kPinLcdRst, 1), "release LCD reset")) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(64));

    const auto tx_param = [this](int cmd, const void* data, size_t size, const char* what) {
        return log_if_error(esp_lcd_panel_io_tx_param(lcd_io_, cmd, data, size), what);
    };

    const std::uint8_t ramctrl[] = {0x00, 0xC0};
    const std::uint8_t madctl = lcd_madctl_for_rotation(kLcdRotation);
    const std::uint8_t colmod = 0x55;

    static constexpr std::uint8_t kGctrl[] = {0x35};
    static constexpr std::uint8_t kVcoms[] = {0x28};
    static constexpr std::uint8_t kLcmctrl[] = {0x0C};
    static constexpr std::uint8_t kVdvvrhen[] = {0x01, 0xFF};
    static constexpr std::uint8_t kVrhs[] = {0x10};
    static constexpr std::uint8_t kVdvset[] = {0x20};
    static constexpr std::uint8_t kPwctrl1[] = {0xA4, 0xA1};

    if (!tx_param(kLcdCmdGctrl, kGctrl, sizeof(kGctrl), "LCD GCTRL")) return false;
    if (!tx_param(kLcdCmdVcoms, kVcoms, sizeof(kVcoms), "LCD VCOMS")) return false;
    if (!tx_param(kLcdCmdLcmctrl, kLcmctrl, sizeof(kLcmctrl), "LCD LCMCTRL")) return false;
    if (!tx_param(kLcdCmdVdvvrhen, kVdvvrhen, sizeof(kVdvvrhen), "LCD VDVVRHEN")) return false;
    if (!tx_param(kLcdCmdVrhs, kVrhs, sizeof(kVrhs), "LCD VRHS")) return false;
    if (!tx_param(kLcdCmdVdvset, kVdvset, sizeof(kVdvset), "LCD VDVSET")) return false;
    if (!tx_param(kLcdCmdPwctrl1, kPwctrl1, sizeof(kPwctrl1), "LCD PWCTRL1")) return false;
    if (!tx_param(kLcdCmdRamctrl, ramctrl, sizeof(ramctrl), "LCD RAMCTRL")) return false;
    if (!tx_param(kLcdCmdPvgamctrl, kGammaPos, sizeof(kGammaPos), "LCD PVGAMCTRL")) return false;
    if (!tx_param(kLcdCmdNvgamctrl, kGammaNeg, sizeof(kGammaNeg), "LCD NVGAMCTRL")) return false;
    if (!tx_param(LCD_CMD_SLPOUT, nullptr, 0, "LCD SLPOUT")) return false;
    vTaskDelay(pdMS_TO_TICKS(130));
    if (!tx_param(LCD_CMD_COLMOD, &colmod, 1, "LCD COLMOD")) return false;
    if (!tx_param(LCD_CMD_MADCTL, &madctl, 1, "LCD MADCTL")) return false;
    if (!tx_param(LCD_CMD_IDMOFF, nullptr, 0, "LCD IDMOFF")) return false;
    if (!tx_param(LCD_CMD_INVON, nullptr, 0, "LCD INVON")) return false;
    if (!tx_param(LCD_CMD_DISPON, nullptr, 0, "LCD DISPON")) return false;

    if (!log_if_error(gpio_set_level(kPinLcdBl, 1), "enable backlight")) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    draw_boot_pattern();
    return flush();
}

bool CardputerAdvBoard::init_i2c_bus() {
    i2c_master_bus_config_t bus_cfg{};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = kPinI2cSda;
    bus_cfg.scl_io_num = kPinI2cScl;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;
    return log_if_error(i2c_new_master_bus(&bus_cfg, &i2c_bus_), "create I2C bus");
}

bool CardputerAdvBoard::init_keyboard() {
    if (i2c_bus_ == nullptr) {
        return false;
    }

    i2c_device_config_t dev_cfg{};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = kTca8418Addr;
    dev_cfg.scl_speed_hz = kTca8418FreqHz;
    if (!log_if_error(i2c_master_bus_add_device(i2c_bus_, &dev_cfg, &tca_dev_), "add TCA8418")) {
        tca_dev_ = nullptr;
        return false;
    }

    const auto write_checked = [this](std::uint8_t reg, std::uint8_t value, const char* what) {
        if (tca_write_reg(reg, value)) {
            return true;
        }
        ESP_LOGE(kTag, "%s", what);
        return false;
    };

    if (!write_checked(kTcaRegGpioDir1, 0x00, "TCA dir1")) return false;
    if (!write_checked(kTcaRegGpioDir2, 0x00, "TCA dir2")) return false;
    if (!write_checked(kTcaRegGpioDir3, 0x00, "TCA dir3")) return false;
    if (!write_checked(kTcaRegGpiEm1, 0xFF, "TCA gpi em1")) return false;
    if (!write_checked(kTcaRegGpiEm2, 0xFF, "TCA gpi em2")) return false;
    if (!write_checked(kTcaRegGpiEm3, 0xFF, "TCA gpi em3")) return false;
    if (!write_checked(kTcaRegGpioIntLvl1, 0x00, "TCA int lvl1")) return false;
    if (!write_checked(kTcaRegGpioIntLvl2, 0x00, "TCA int lvl2")) return false;
    if (!write_checked(kTcaRegGpioIntLvl3, 0x00, "TCA int lvl3")) return false;
    if (!write_checked(kTcaRegGpioIntEn1, 0xFF, "TCA int en1")) return false;
    if (!write_checked(kTcaRegGpioIntEn2, 0xFF, "TCA int en2")) return false;
    if (!write_checked(kTcaRegGpioIntEn3, 0xFF, "TCA int en3")) return false;
    if (!write_checked(kTcaRegKpGpio1, 0x7F, "TCA kp gpio1")) return false;
    if (!write_checked(kTcaRegKpGpio2, 0xFF, "TCA kp gpio2")) return false;
    if (!write_checked(kTcaRegKpGpio3, 0x00, "TCA kp gpio3")) return false;
    if (!write_checked(kTcaRegDebounceDis1, 0x00, "TCA debounce1")) return false;
    if (!write_checked(kTcaRegDebounceDis2, 0x00, "TCA debounce2")) return false;
    if (!write_checked(kTcaRegDebounceDis3, 0x00, "TCA debounce3")) return false;

    std::uint8_t cfg = 0;
    if (!tca_read_reg(kTcaRegCfg, cfg)) {
        return false;
    }
    cfg = static_cast<std::uint8_t>(cfg | kTcaCfgGpiIen | kTcaCfgKeIen);
    if (!tca_write_reg(kTcaRegCfg, cfg)) {
        return false;
    }

    while (true) {
        std::uint8_t event = 0;
        if (!tca_read_reg(kTcaRegKeyEventA, event)) {
            return false;
        }
        if (event == 0) {
            break;
        }
    }
    return tca_write_reg(kTcaRegIntStat, 0x03);
}

bool CardputerAdvBoard::tca_write_reg(std::uint8_t reg, std::uint8_t value) {
    if (tca_dev_ == nullptr) {
        return false;
    }
    const std::uint8_t data[] = {reg, value};
    return log_if_error(i2c_master_transmit(tca_dev_, data, sizeof(data), -1), "TCA write");
}

bool CardputerAdvBoard::tca_read_reg(std::uint8_t reg, std::uint8_t& value) {
    if (tca_dev_ == nullptr) {
        return false;
    }
    return log_if_error(i2c_master_transmit_receive(tca_dev_, &reg, 1, &value, 1, -1), "TCA read");
}

bool CardputerAdvBoard::tca_available_events(std::uint8_t& count) {
    std::uint8_t value = 0;
    if (!tca_read_reg(kTcaRegKeyLckEc, value)) {
        return false;
    }
    count = static_cast<std::uint8_t>(value & 0x0F);
    return true;
}

CardputerAdvBoard::KeyEvent CardputerAdvBoard::decode_event(std::uint8_t raw) {
    KeyEvent event{};
    const std::uint16_t code = static_cast<std::uint16_t>(raw & 0x7F);
    if (raw == 0 || code == 0) {
        return event;
    }

    event.active = true;
    event.pressed = (raw & 0x80U) != 0U;
    const std::uint16_t zero_based = static_cast<std::uint16_t>(code - 1);
    event.row = static_cast<int>(zero_based / 10);
    event.col = static_cast<int>(zero_based % 10);
    return event;
}

bool CardputerAdvBoard::remap_event(KeyEvent& event) {
    if (!event.active) {
        return false;
    }

    const int mapped_col = event.row * 2 + ((event.col > 3) ? 1 : 0);
    const int mapped_row = (event.col + 4) % 4;
    if (mapped_row < 0 || mapped_row >= kKeyRows) {
        return false;
    }
    if (mapped_col < 0 || mapped_col >= kKeyCols) {
        return false;
    }

    event.row = mapped_row;
    event.col = mapped_col;
    return true;
}

void CardputerAdvBoard::draw_boot_pattern() {
    clear(rgb565(8, 12, 24));
    fill_rect(0, 0, kDisplayWidth, 18, rgb565(240, 96, 32));
    fill_rect(0, 18, kDisplayWidth, 18, rgb565(240, 196, 32));
    fill_rect(0, 36, kDisplayWidth, 18, rgb565(48, 180, 96));
    fill_rect(0, 54, kDisplayWidth, 18, rgb565(48, 132, 220));
    fill_rect(0, 72, kDisplayWidth, 18, rgb565(112, 80, 208));
    fill_rect(0, 90, kDisplayWidth, 18, rgb565(224, 64, 120));
    fill_rect(0, 108, kDisplayWidth, 27, rgb565(24, 28, 48));
    fill_rect(8, 114, 32, 12, rgb565(64, 64, 64));
}
