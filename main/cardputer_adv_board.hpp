#pragma once

#include <array>
#include <cstdint>

#include <driver/i2c_master.h>
#include <esp_lcd_types.h>

class CardputerAdvBoard {
public:
    static constexpr int kDisplayWidth = 240;
    static constexpr int kDisplayHeight = 135;

    bool begin();
    void update();

    bool keyboard_ready() const {
        return keyboard_ready_;
    }

    bool left_ctrl_down() const;
    i2c_master_bus_handle_t i2c_bus() const {
        return i2c_bus_;
    }

    static constexpr std::uint16_t rgb565(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        const std::uint16_t color =
            static_cast<std::uint16_t>(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
        return static_cast<std::uint16_t>((color << 8) | (color >> 8));
    }

    void clear(std::uint16_t color);
    void fill_rect(int x, int y, int width, int height, std::uint16_t color);
    void draw_frame(int x, int y, int width, int height, int thickness, std::uint16_t color);
    void draw_text(int x, int y, const char* text, int scale, std::uint16_t color);
    bool flush();
    void show_error(const char* line1, const char* line2 = nullptr);

private:
    struct KeyEvent {
        bool active = false;
        bool pressed = false;
        int row = 0;
        int col = 0;
    };

    bool init_lcd();
    bool init_i2c_bus();
    bool init_keyboard();
    bool tca_write_reg(std::uint8_t reg, std::uint8_t value);
    bool tca_read_reg(std::uint8_t reg, std::uint8_t& value);
    bool tca_available_events(std::uint8_t& count);
    static KeyEvent decode_event(std::uint8_t raw);
    static bool remap_event(KeyEvent& event);
    void draw_boot_pattern();

    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    i2c_master_dev_handle_t tca_dev_ = nullptr;
    esp_lcd_panel_io_handle_t lcd_io_ = nullptr;
    std::uint16_t lcd_colstart_ = 0;
    std::uint16_t lcd_rowstart_ = 0;
    bool keyboard_ready_ = false;
    std::array<std::array<bool, 14>, 4> pressed_cells_{};
};
