#pragma once

#include <cstdint>

#include <driver/i2c_master.h>

class WalkieBoard {
public:
    virtual ~WalkieBoard() = default;

    virtual const char* name() const = 0;
    virtual bool begin() = 0;
    virtual void update() = 0;
    virtual bool input_ready() const = 0;
    virtual const char* input_name() const = 0;
    virtual bool ptt_down() const = 0;
    virtual const char* ptt_label() const = 0;
    virtual int display_width() const = 0;
    virtual int display_height() const = 0;
    virtual i2c_master_bus_handle_t i2c_bus() const = 0;
    virtual void clear(std::uint16_t color) = 0;
    virtual void fill_rect(int x, int y, int width, int height, std::uint16_t color) = 0;
    virtual void draw_frame(int x, int y, int width, int height, int thickness, std::uint16_t color) = 0;
    virtual void draw_text(int x, int y, const char* text, int scale, std::uint16_t color) = 0;
    virtual bool flush() = 0;
    virtual void show_error(const char* line1, const char* line2 = nullptr) = 0;
};

constexpr std::uint16_t walkie_rgb565(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    const std::uint16_t color =
        static_cast<std::uint16_t>(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
    return static_cast<std::uint16_t>((color << 8) | (color >> 8));
}

WalkieBoard& walkie_board();
