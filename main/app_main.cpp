#include "audio_pipeline.hpp"
#include "cardputer_adv_board.hpp"
#include "sdkconfig.h"
#include "walkie_radio.hpp"

#include <cinttypes>
#include <cstdio>
#include <esp_log.h>
#include <esp_timer.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {

constexpr const char* kTag = "walkie_main";
constexpr std::uint32_t kRenderIntervalUs = 80 * 1000;

#if CONFIG_WALKIE_LOOPBACK_TEST
void draw_record_meter(
    CardputerAdvBoard& board,
    int x,
    int y,
    int width,
    int height,
    std::uint16_t level,
    bool active) {
    const auto border = CardputerAdvBoard::rgb565(70, 92, 116);
    const auto bg = CardputerAdvBoard::rgb565(12, 18, 26);
    const auto low = CardputerAdvBoard::rgb565(76, 202, 126);
    const auto mid = CardputerAdvBoard::rgb565(244, 188, 68);
    const auto high = CardputerAdvBoard::rgb565(255, 112, 72);

    board.draw_frame(x, y, width, height, 1, border);
    board.fill_rect(x + 1, y + 1, width - 2, height - 2, bg);

    if (!active || width <= 2 || height <= 2) {
        return;
    }

    const int inner_width = width - 2;
    const int fill_width = static_cast<int>((static_cast<std::uint32_t>(level) * inner_width) / 32767U);
    if (fill_width <= 0) {
        return;
    }

    const int low_width = (inner_width * 60) / 100;
    const int mid_width = (inner_width * 85) / 100;
    if (fill_width > 0) {
        board.fill_rect(x + 1, y + 1, fill_width < low_width ? fill_width : low_width, height - 2, low);
    }
    if (fill_width > low_width) {
        const int amber_width = fill_width < mid_width ? (fill_width - low_width) : (mid_width - low_width);
        if (amber_width > 0) {
            board.fill_rect(x + 1 + low_width, y + 1, amber_width, height - 2, mid);
        }
    }
    if (fill_width > mid_width) {
        board.fill_rect(x + 1 + mid_width, y + 1, fill_width - mid_width, height - 2, high);
    }
}
#endif

void draw_status(
    CardputerAdvBoard& board,
    const WalkieRadio& radio,
    const WalkieAudioPipeline& audio) {
    const auto bg = CardputerAdvBoard::rgb565(10, 16, 24);
    const auto panel = CardputerAdvBoard::rgb565(18, 28, 42);
    const auto border = CardputerAdvBoard::rgb565(52, 78, 108);
    const auto text = CardputerAdvBoard::rgb565(232, 241, 252);
    const auto dim = CardputerAdvBoard::rgb565(132, 155, 181);
    const auto tx = CardputerAdvBoard::rgb565(255, 120, 86);
    const auto rx = CardputerAdvBoard::rgb565(92, 216, 138);

    const auto& audio_stats = audio.stats();
#if !CONFIG_WALKIE_LOOPBACK_TEST
    const auto& mac = radio.local_mac();
    const auto& radio_stats = radio.stats();
#else
    const std::uint16_t level = audio.record_level();
    const std::uint32_t level_percent = (static_cast<std::uint32_t>(level) * 100U + 163U) / 32767U;
#endif

    char line[64];

    board.clear(bg);
    board.fill_rect(6, 6, 228, 122, panel);
    board.draw_frame(6, 6, 228, 122, 2, border);

    board.draw_text(14, 14, "ESP WALKIE", 2, text);
#if CONFIG_WALKIE_LOOPBACK_TEST
    board.draw_text(14, 32, audio.transmitting() ? "MODE REC MIC" : "MODE PLAY SPK", 2, audio.transmitting() ? tx : rx);
#else
    board.draw_text(14, 32, audio.transmitting() ? "MODE TX MIC" : "MODE RX SPK", 2, audio.transmitting() ? tx : rx);
#endif

    std::snprintf(line, sizeof(line), "CTRL %s", board.left_ctrl_down() ? "DOWN" : "UP");
    board.draw_text(14, 50, line, 1, text);

#if CONFIG_WALKIE_LOOPBACK_TEST
    board.draw_text(14, 58, "ADPCM LOOPBACK 3S", 1, text);
    board.draw_text(14, 66, "LOCAL MIC TEST", 1, dim);
#else
    std::snprintf(line, sizeof(line), "CHAN %u LR250", radio.config().channel);
    board.draw_text(14, 58, line, 1, text);

    std::snprintf(
        line,
        sizeof(line),
        "MAC %02X:%02X:%02X:%02X:%02X:%02X",
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    board.draw_text(14, 66, line, 1, dim);
#endif

    std::snprintf(
        line,
        sizeof(line),
#if CONFIG_WALKIE_LOOPBACK_TEST
        "REC %" PRIu32 " BAD %" PRIu32,
#else
        "TX %" PRIu32 " BAD %" PRIu32,
#endif
        audio_stats.tx_frames,
        audio_stats.tx_failures);
    board.draw_text(14, 78, line, 1, text);

#if CONFIG_WALKIE_LOOPBACK_TEST
    std::snprintf(line, sizeof(line), "MIC %2" PRIu32 "%% PLAY %" PRIu32, level_percent, audio_stats.rx_played);
    board.draw_text(14, 86, line, 1, text);
    draw_record_meter(board, 14, 96, 212, 10, level, audio.transmitting());
#else
    std::snprintf(
        line,
        sizeof(line),
        "RX %" PRIu32 " PLAY %" PRIu32 " LOST %" PRIu32,
        audio_stats.rx_frames,
        audio_stats.rx_played,
        audio_stats.lost_frames);
    board.draw_text(14, 86, line, 1, text);
#endif

#if CONFIG_WALKIE_LOOPBACK_TEST
    std::snprintf(
        line,
        sizeof(line),
        "DROP %" PRIu32 " BAD %" PRIu32,
        audio_stats.rx_audio_drops,
        audio_stats.rx_decode_errors);
#else
    std::snprintf(
        line,
        sizeof(line),
        "DROP %" PRIu32 " BAD %" PRIu32 " RSSI %d",
        radio_stats.rx_dropped + audio_stats.rx_audio_drops,
        radio_stats.rx_invalid + audio_stats.rx_decode_errors,
        audio.last_rssi());
#endif
    board.draw_text(14, 110, line, 1, dim);

#if CONFIG_WALKIE_LOOPBACK_TEST
    board.draw_text(14, 120, "HOLD CTRL TO RECORD", 1, text);
    board.draw_text(14, 128, "RELEASE TO PLAY", 1, dim);
#else
    board.draw_text(14, 108, "HOLD CTRL TO TALK", 1, text);
    board.draw_text(14, 116, "RELEASE TO RX", 1, dim);
#endif
    board.flush();
}

}  // namespace

extern "C" void app_main() {
    static CardputerAdvBoard board;
    if (!board.begin()) {
        ESP_LOGE(kTag, "board init failed");
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    if (!board.keyboard_ready()) {
        ESP_LOGW(kTag, "keyboard init failed, Ctrl-to-talk will not work");
    }

    static WalkieRadio radio;
#if !CONFIG_WALKIE_LOOPBACK_TEST
    if (!radio.begin()) {
        board.show_error("RADIO FAIL", "RAW WIFI INIT");
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
#endif

    static WalkieAudioPipeline audio;
    if (!audio.begin(
#if CONFIG_WALKIE_LOOPBACK_TEST
            nullptr,
#else
            &radio,
#endif
            board.i2c_bus())) {
        board.show_error("AUDIO FAIL", "ES8311 OR I2S");
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    std::uint64_t last_render_us = 0;
    for (;;) {
        board.update();

        audio.set_push_to_talk(board.left_ctrl_down());
        audio.tick();

        const std::uint64_t now_us = esp_timer_get_time();
        if (now_us - last_render_us >= kRenderIntervalUs) {
            draw_status(board, radio, audio);
            last_render_us = now_us;
        }

        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
