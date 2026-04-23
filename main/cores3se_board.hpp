#pragma once

#include "walkie_board.hpp"

#include <cstddef>
#include <cstdint>

#include <esp_lcd_types.h>

class CoreS3SeBoard final : public WalkieBoard {
public:
    static constexpr int kDisplayWidth = 320;
    static constexpr int kDisplayHeight = 240;

    const char* name() const override;
    bool begin() override;
    void update() override;
    bool input_ready() const override;
    const char* input_name() const override;
    bool ptt_down() const override;
    const char* ptt_label() const override;
    int display_width() const override;
    int display_height() const override;
    i2c_master_bus_handle_t i2c_bus() const override;
    void clear(std::uint16_t color) override;
    void fill_rect(int x, int y, int width, int height, std::uint16_t color) override;
    void draw_frame(int x, int y, int width, int height, int thickness, std::uint16_t color) override;
    void draw_text(int x, int y, const char* text, int scale, std::uint16_t color) override;
    bool flush() override;
    void show_error(const char* line1, const char* line2 = nullptr) override;

private:
    bool init_i2c_bus();
    bool init_io_expander();
    bool init_pmu();
    bool init_lcd();
    bool init_touch();
    void poll_touch();
    void clear_touch_interrupt();
    void draw_boot_pattern();

    bool aw9523_write_reg(std::uint8_t reg, std::uint8_t value);
    bool aw9523_read_reg(std::uint8_t reg, std::uint8_t& value);
    bool aw9523_update_bits(std::uint8_t reg, std::uint8_t set_mask, std::uint8_t clear_mask);

    bool axp_write_reg(std::uint8_t reg, std::uint8_t value);
    bool axp_read_reg(std::uint8_t reg, std::uint8_t& value);
    bool axp_write_pairs(const std::uint8_t* pairs, std::size_t size);
    bool set_backlight(std::uint8_t brightness);

    bool touch_write_reg(std::uint8_t reg, std::uint8_t value);
    bool touch_read(std::uint8_t reg, void* data, std::size_t size);

    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    i2c_master_dev_handle_t aw9523_dev_ = nullptr;
    i2c_master_dev_handle_t axp2101_dev_ = nullptr;
    i2c_master_dev_handle_t touch_dev_ = nullptr;
    esp_lcd_panel_io_handle_t lcd_io_ = nullptr;
    bool touch_ready_ = false;
    bool ptt_down_ = false;
};
