#pragma once

#include "walkie_board.hpp"

#include <array>
#include <string_view>
#include <cstdint>

#include <esp_lcd_types.h>

class CardputerAdvBoard final : public WalkieBoard {
public:
    static constexpr int kDisplayWidth = 240;
    static constexpr int kDisplayHeight = 135;

    const char* name() const override;
    bool begin() override;
    void update() override;

    bool keyboard_ready() const {
        return keyboard_ready_;
    }

    bool input_ready() const override {
        return keyboard_ready_;
    }

    const char* input_name() const override {
        return "keyboard";
    }

    std::string_view keys() const { return {keys_.data(), key_count_}; }

    bool left_ctrl_down() const;
    bool ptt_down() const override {
        return left_ctrl_down();
    }

    const char* ptt_label() const override {
        return "CTRL";
    }

    int display_width() const override {
        return kDisplayWidth;
    }

    int display_height() const override {
        return kDisplayHeight;
    }

    i2c_master_bus_handle_t i2c_bus() const override {
        return i2c_bus_;
    }

    static constexpr std::uint16_t rgb565(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        return walkie_rgb565(r, g, b);
    }

    void clear(std::uint16_t color) override;
    void fill_rect(int x, int y, int width, int height, std::uint16_t color) override;
    void draw_frame(int x, int y, int width, int height, int thickness, std::uint16_t color) override;
    void draw_text(int x, int y, const char* text, int scale, std::uint16_t color) override;
    bool flush() override;
    void show_error(const char* line1, const char* line2 = nullptr) override;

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
    std::array<char, 16> keys_{};
    std::size_t key_count_ = 0;
    bool keyboard_ready_ = false;
    std::array<std::array<bool, 14>, 4> pressed_cells_{};
};
