#include "cardputer_ui.hpp"
#include "audio_pipeline.hpp"
#include "sdkconfig.h"
#include "walkie_board.hpp"
#include "walkie_radio.hpp"

#include <cinttypes>
#include <cstring>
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
    WalkieBoard& board,
    int x,
    int y,
    int width,
    int height,
    std::uint16_t level,
    bool active) {
    const auto border = walkie_rgb565(70, 92, 116);
    const auto bg = walkie_rgb565(12, 18, 26);
    const auto low = walkie_rgb565(76, 202, 126);
    const auto mid = walkie_rgb565(244, 188, 68);
    const auto high = walkie_rgb565(255, 112, 72);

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
    WalkieBoard& board,
    const WalkieRadio& radio,
    const WalkieAudioPipeline& audio) {
    const auto bg = walkie_rgb565(10, 16, 24);
    const auto panel = walkie_rgb565(18, 28, 42);
    const auto border = walkie_rgb565(52, 78, 108);
    const auto text = walkie_rgb565(232, 241, 252);
    const auto dim = walkie_rgb565(132, 155, 181);
    const auto tx = walkie_rgb565(255, 120, 86);
    const auto rx = walkie_rgb565(92, 216, 138);
    const bool touch_ptt = board.input_ready() && std::strcmp(board.input_name(), "touch") == 0;
    const int width = board.display_width();
    const int height = board.display_height();
    const int margin = (width >= 300 || height >= 200) ? 10 : 6;
    const int body_scale = (height >= 200) ? 2 : 1;
    const int headline_scale = 2;
    const int touch_bar_height = touch_ptt ? ((height >= 200) ? 44 : 28) : 0;
    const int panel_x = margin;
    const int panel_y = margin;
    const int panel_w = width - margin * 2;
    const int panel_h = height - margin * 2 - (touch_ptt ? (touch_bar_height + margin) : 0);
    const int line_x = panel_x + ((body_scale == 2) ? 12 : 8);
    const int line_gap = (body_scale == 2) ? 4 : 2;
    int line_y = panel_y + ((body_scale == 2) ? 10 : 8);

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
    board.fill_rect(panel_x, panel_y, panel_w, panel_h, panel);
    board.draw_frame(panel_x, panel_y, panel_w, panel_h, 2, border);

    board.draw_text(line_x, line_y, "ESP WALKIE", headline_scale, text);
    line_y += 5 * headline_scale + ((body_scale == 2) ? 6 : 4);
#if CONFIG_WALKIE_LOOPBACK_TEST
    board.draw_text(line_x, line_y, audio.transmitting() ? "MODE REC MIC" : "MODE PLAY SPK", headline_scale, audio.transmitting() ? tx : rx);
#else
    board.draw_text(line_x, line_y, audio.transmitting() ? "MODE TX MIC" : "MODE RX SPK", headline_scale, audio.transmitting() ? tx : rx);
#endif
    line_y += 5 * headline_scale + line_gap;

    std::snprintf(line, sizeof(line), "%s %s", board.ptt_label(), board.ptt_down() ? "DOWN" : "UP");
    board.draw_text(line_x, line_y, line, body_scale, text);
    line_y += 5 * body_scale + line_gap;

#if CONFIG_WALKIE_LOOPBACK_TEST
    board.draw_text(line_x, line_y, "ADPCM LOOPBACK 3S", body_scale, text);
    line_y += 5 * body_scale + line_gap;
    board.draw_text(line_x, line_y, "LOCAL MIC TEST", body_scale, dim);
#else
    std::snprintf(line, sizeof(line), "CHAN %u LR250", radio.config().channel);
    board.draw_text(line_x, line_y, line, body_scale, text);
    line_y += 5 * body_scale + line_gap;

    std::snprintf(
        line,
        sizeof(line),
        "MAC %02X:%02X:%02X:%02X:%02X:%02X",
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    board.draw_text(line_x, line_y, line, body_scale, dim);
#endif
    line_y += 5 * body_scale + line_gap;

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
    board.draw_text(line_x, line_y, line, body_scale, text);
    line_y += 5 * body_scale + line_gap;

#if CONFIG_WALKIE_LOOPBACK_TEST
    std::snprintf(line, sizeof(line), "MIC %2" PRIu32 "%% PLAY %" PRIu32, level_percent, audio_stats.rx_played);
    board.draw_text(line_x, line_y, line, body_scale, text);
    line_y += 5 * body_scale + line_gap;
    draw_record_meter(board, line_x, line_y, panel_w - (line_x - panel_x) - ((body_scale == 2) ? 12 : 8), (body_scale == 2) ? 14 : 10, level, audio.transmitting());
    line_y += (body_scale == 2) ? 18 : 12;
#else
    std::snprintf(
        line,
        sizeof(line),
        "RX %" PRIu32 " PLAY %" PRIu32 " LOST %" PRIu32,
        audio_stats.rx_frames,
        audio_stats.rx_played,
        audio_stats.lost_frames);
    board.draw_text(line_x, line_y, line, body_scale, text);
    line_y += 5 * body_scale + line_gap;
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
    board.draw_text(line_x, line_y, line, body_scale, dim);
    line_y += 5 * body_scale + ((body_scale == 2) ? 6 : 4);

#if CONFIG_WALKIE_LOOPBACK_TEST
    std::snprintf(line, sizeof(line), "HOLD %s TO RECORD", board.ptt_label());
    board.draw_text(line_x, line_y, line, body_scale, text);
    line_y += 5 * body_scale + line_gap;
    board.draw_text(line_x, line_y, "RELEASE TO PLAY", body_scale, dim);
#else
    std::snprintf(line, sizeof(line), "HOLD %s TO TALK", board.ptt_label());
    board.draw_text(line_x, line_y, line, body_scale, text);
    line_y += 5 * body_scale + line_gap;
    board.draw_text(line_x, line_y, "RELEASE TO RX", body_scale, dim);
#endif

    if (touch_ptt) {
        const int bar_x = margin;
        const int bar_y = height - margin - touch_bar_height;
        const int bar_w = width - margin * 2;
        const auto active_bg = walkie_rgb565(188, 52, 36);
        const auto idle_bg = walkie_rgb565(22, 40, 60);
        board.fill_rect(bar_x, bar_y, bar_w, touch_bar_height, board.ptt_down() ? active_bg : idle_bg);
        board.draw_frame(bar_x, bar_y, bar_w, touch_bar_height, 2, border);
#if CONFIG_WALKIE_LOOPBACK_TEST
        board.draw_text(bar_x + 12, bar_y + ((touch_bar_height >= 40) ? 12 : 8), board.ptt_down() ? "RELEASE TO PLAY" : "HOLD HERE TO RECORD", body_scale, text);
#else
        board.draw_text(bar_x + 12, bar_y + ((touch_bar_height >= 40) ? 12 : 8), board.ptt_down() ? "RELEASE TO RX" : "HOLD HERE TO TALK", body_scale, text);
#endif
    }
    board.flush();
}

}  // namespace

extern "C" void app_main() {
    WalkieBoard& board = walkie_board();
    if (!board.begin()) {
        ESP_LOGE(kTag, "board init failed: %s", board.name());
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    if (!board.input_ready()) {
        ESP_LOGW(kTag, "%s init failed, PTT will not work", board.input_name());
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
        board.show_error("AUDIO FAIL", "BOARD AUDIO");
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

#if CONFIG_WALKIE_BOARD_CARDPUTER_ADV && !CONFIG_WALKIE_LOOPBACK_TEST
    run_cardputer(static_cast<CardputerAdvBoard&>(board), radio, audio);
    return;
#endif
    std::uint64_t last_render_us = 0;
    for (;;) {
        board.update();

        audio.set_push_to_talk(board.ptt_down());
        audio.tick();

        const std::uint64_t now_us = esp_timer_get_time();
        if (now_us - last_render_us >= kRenderIntervalUs) {
            draw_status(board, radio, audio);
            last_render_us = now_us;
        }

        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
