#include "cardputer_ui.hpp"
#include "radio_font.hpp"

#include <cstring>
#include <cstdio>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_timer.h>
#include <freertos/task.h>
#include <nvs.h>

namespace {
using namespace handset;
using Color = std::uint16_t;

constexpr Color bg = walkie_rgb565(8, 22, 31);
constexpr Color panel = walkie_rgb565(23, 46, 60);
constexpr Color ink = walkie_rgb565(238, 247, 245);
constexpr Color grey = walkie_rgb565(155, 179, 191);
constexpr Color gold = walkie_rgb565(255, 208, 90);
constexpr Color green = walkie_rgb565(87, 224, 176);
constexpr Color blue = walkie_rgb565(101, 200, 255);
constexpr Color red = walkie_rgb565(255, 121, 100);

class Battery {
    adc_oneshot_unit_handle_t adc = nullptr;
    adc_cali_handle_t calibration = nullptr;

public:
    void begin() {
        adc_oneshot_unit_init_cfg_t unit{};
        unit.unit_id = ADC_UNIT_1;
        if (adc_oneshot_new_unit(&unit, &adc) != ESP_OK) return;
        adc_oneshot_chan_cfg_t pin{};
        pin.atten = ADC_ATTEN_DB_12;
        pin.bitwidth = ADC_BITWIDTH_DEFAULT;
        if (adc_oneshot_config_channel(adc, ADC_CHANNEL_9, &pin) != ESP_OK) return;
        adc_cali_curve_fitting_config_t curve{};
        curve.unit_id = unit.unit_id;
        curve.chan = ADC_CHANNEL_9;
        curve.atten = pin.atten;
        curve.bitwidth = pin.bitwidth;
        if (adc_cali_create_scheme_curve_fitting(&curve, &calibration) != ESP_OK) calibration = nullptr;
    }

    int read_millivolts() const {
        if (!calibration) return -1;
        int sum = 0;
        for (int i = 0; i < 8; ++i) {
            int raw;
            if (adc_oneshot_read(adc, ADC_CHANNEL_9, &raw) != ESP_OK) return -1;
            sum += raw;
        }
        int mv;
        if (adc_cali_raw_to_voltage(calibration, sum / 8, &mv) != ESP_OK) return -1;
        return mv * 2;  // GPIO 10 sees half the battery voltage.
    }
};

struct RadioUI {
    CardputerAdvBoard& board;
    WalkieRadio& radio;
    WalkieAudioPipeline& audio;
    Settings prefs{};
    nvs_handle_t storage = 0;
    Controls controls{};
    TalkButton ctrl{};
    BatteryGauge gauge{};
    bool save_error = false;
    bool channel_error = false;
    int64_t save_at = 0;
    int64_t tx_start = 0;
    int64_t busy_until = 0;

    void begin() {
        Settings saved;
        size_t size = sizeof(saved);
        if (nvs_open("handset", NVS_READWRITE, &storage) != ESP_OK) save_error = true;
        if (storage && nvs_get_blob(storage, "prefs1", &saved, &size) == ESP_OK &&
            size == sizeof(saved) && saved.valid()) {
            prefs = saved;
        } else {
            const auto& mac = radio.local_mac();
            snprintf(prefs.name.data(), prefs.name.size(), "ADV%02X%02X", mac[4], mac[5]);
        }
        channel_error = !radio.change_channel(prefs.channel);
        prefs.channel = radio.config().channel;
        audio.configure(prefs);
    }

    void save() {
        save_error = !storage || nvs_set_blob(storage, "prefs1", &prefs, sizeof(prefs)) != ESP_OK ||
                     nvs_commit(storage) != ESP_OK;
        save_at = 0;
    }

    void press(char key, int64_t now) {
        Settings next = prefs;
        if (!controls.press(key, next)) return;
        if (next.channel != prefs.channel) {
            channel_error = !radio.change_channel(next.channel);
            if (channel_error) return;
            busy_until = 0;
            audio.clear_speaker();
        }
        // Coalesce repeated adjustments into a single flash write.
        save_at = next.name != prefs.name ? now : now + 750000;
        prefs = next;
        audio.configure(prefs);
    }

    void text(int x, int y, const char* s, int scale = 1, Color color = ink, int height = 0) {
        if (!height) height = scale;
        for (; *s; ++s, x += 6 * scale) {
            int ch = *s;
            if (height == 7 && ch == '0') ch = 'O';
            if (ch < 32 || ch > ']') continue;
            auto& glyph = glyphs[ch - 32];
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 5; ++col)
                    if (glyph[row] & (16 >> col))
                        board.fill_rect(x + col * scale, y + row * height, scale, height, color);
        }
    }

    void footer(const char* label, Color color = ink) {
        text(8, 121, label, 1, color);
    }

    void menu() {
        const char* labels[] = {"NICKNAME", "CHANNEL", "VOLUME", "END BEEP", "DIAGNOSTICS"};
        char channel[5], volume[5];
        snprintf(channel, sizeof(channel), "%02u", prefs.channel);
        snprintf(volume, sizeof(volume), "%u", prefs.volume);
        const char* values[] = {prefs.name.data(), channel, volume, prefs.beep ? "ON" : "OFF", "ENTER"};
        for (int i = 0; i < Controls::Count; ++i) {
            int y = 24 + i * 18;
            bool focus = controls.selected == i;
            if (focus) board.fill_rect(4, y, 232, 16, gold);
            text(9, y + 4, labels[i], 1, focus ? bg : ink);
            text(219 - 6 * strlen(values[i]), y + 4, values[i], 1, focus ? bg : grey);
            if (focus) text(225, y + 4, ">", 1, bg);
        }
        const bool open = controls.selected == Controls::Nickname || controls.selected == Controls::Diagnostics;
        footer(open ? "; . MOVE    ENTER OPEN    ESC EXIT" : "; . MOVE    [ ] CHANGE    ESC EXIT");
    }

    void diagnostics() {
        const auto& r = radio.stats();
        const auto& a = audio.stats();
        char line[64];
        if (busy_until) snprintf(line, sizeof(line), "CH %02u   WIFI LR   LAST %d DBM", prefs.channel, audio.last_rssi());
        else snprintf(line, sizeof(line), "CH %02u   WIFI LR   NO SIGNAL YET", prefs.channel);
        text(8, 28, line, 1, blue);
        snprintf(line, sizeof(line), "TX %u   RX %u   PACKETS", unsigned(r.tx_sent), unsigned(r.rx_received));
        text(8, 46, line);
        snprintf(line, sizeof(line), "LOST %u FRAMES   QUEUE DROP %u", unsigned(a.lost_frames), unsigned(r.rx_dropped));
        text(8, 64, line);
        snprintf(line, sizeof(line), "AUDIO DROP %u   DECODE FAIL %u", unsigned(a.rx_audio_drops), unsigned(a.rx_decode_errors));
        text(8, 82, line);
        snprintf(line, sizeof(line), "TX FAIL %u   INVALID RX %u", unsigned(r.tx_fail), unsigned(r.rx_invalid));
        text(8, 100, line);
        if (gauge.millivolts < 0) {
            footer("BATTERY UNAVAILABLE         ESC HOME", gold);
        } else {
            snprintf(line, sizeof(line), "BAT %d MV  READS %u", gauge.millivolts, unsigned(gauge.readings));
            footer(line, gold);
            text(184, 121, "ESC HOME", 1, grey);
        }
    }

    void home(int64_t now) {
        const bool tx = audio.transmitting();
        const bool rx = busy_until > now;
        const bool wait = ctrl.blocked;
        const auto accent = wait ? gold : tx ? red : rx ? blue : green;
        const auto& speaker = audio.speaker();
        char fallback[10];
        snprintf(fallback, sizeof(fallback), "ADV%02X%02X", speaker.address[4], speaker.address[5]);
        const char* name = speaker.name[0] ? speaker.name.data() : fallback;
        char line[32];
        board.fill_rect(7, 28, 82, 78, gold);
        text(28, 35, "CHANNEL", 1, bg);
        snprintf(line, sizeof(line), "%02u", prefs.channel);
        text(15, 51, line, 6, bg, 7);
        board.fill_rect(100, 30, 6, 6, accent);
        text(112, 30, "ALL RADIOS", 1, grey);
        const char* title = wait ? "WAIT" : tx ? "SENDING" : rx ? name : "READY";
        text(100, 45, title, strlen(title) > 7 ? 2 : 3, accent);
        if (wait) strcpy(line, "RELEASE CTRL");
        else if (tx) {
            unsigned sec = (now - tx_start) / 1000000;
            snprintf(line, sizeof(line), "YOU  %02u:%02u", (sec / 60) % 100, sec % 60);
        } else if (rx) strcpy(line, prefs.volume ? "SPEAKING" : "MUTED");
        else if (busy_until) snprintf(line, sizeof(line), "LAST %s", name);
        else strcpy(line, "LISTENING");
        text(100, 75, line, strlen(line) > 11 ? 1 : 2);
        if (wait) {
            text(100, 98, "TRY AGAIN WHEN CLEAR", 1, grey);
            footer("RELEASE CTRL BEFORE TALKING", gold);
        } else if (rx || tx) {
            int bars = tx ? (audio.record_level() + 1499) / 1500 : (audio.last_rssi() + 100) / 4;
            text(100, 98, tx ? "MIC" : "SIG", 1, grey);
            for (int i = 0; i < 15; ++i)
                board.fill_rect(124 + i * 7, 97, 5, 8, i < bars ? accent : panel);
            footer(tx ? "RELEASE CTRL TO LISTEN" : "CHANNEL BUSY       - = VOLUME", accent);
        } else {
            text(100, 98, "HOLD CTRL TO TALK", 1, grey);
            footer("[ ] CH      - = VOL       M MENU");
        }
    }

    void draw(int64_t now) {
        board.clear(bg);
        board.fill_rect(0, 0, 240, 21, panel);
        board.fill_rect(0, 114, 240, 21, panel);
        char line[12];
        text(7, 7, prefs.name.data());
        text(65, 7, "OPEN", 1, grey);
        snprintf(line, sizeof(line), "VOL %u", prefs.volume);
        text(112, 7, prefs.volume ? line : "MUTED", 1, prefs.volume ? ink : red);
        if (prefs.beep) text(155, 7, "BEEP", 1, gold);
        const int charge = gauge.percent;
        snprintf(line, sizeof(line), "%d%%", charge);
        text(185, 7, charge < 0 ? "--%" : line);
        board.draw_frame(211, 5, 20, 11, 1, grey);
        board.fill_rect(231, 8, 2, 5, grey);
        if (charge > 0) board.fill_rect(213, 7, (charge * 16 + 99) / 100, 7, charge < 20 ? red : green);

        switch (controls.page) {
            case Page::Home: home(now); break;
            case Page::Menu: menu(); break;
            case Page::Name:
                text(9, 31, "NEW NICKNAME", 1, gold);
                text(9, 53, controls.draft[0] ? controls.draft.data() : "...", 4);
                text(9, 96, "1-8 LETTERS OR DIGITS     DEL ERASE", 1, grey);
                footer("ENTER SAVE                ESC CANCEL");
                break;
            case Page::Diagnostics: diagnostics(); break;
        }
        if (channel_error || save_error || !board.input_ready()) {
            board.fill_rect(0, 114, 240, 21, panel);
            footer(!board.input_ready() ? "KEYBOARD ERROR" : channel_error ? "CHANNEL CHANGE FAILED" :
                   "SETTINGS NOT SAVED", red);
        }
        board.flush();
    }
};
}  // namespace

void run_cardputer(CardputerAdvBoard& board, WalkieRadio& radio, WalkieAudioPipeline& audio) {
    RadioUI ui{board, radio, audio};
    ui.begin();
    Battery battery;
    battery.begin();
    constexpr int64_t kBatteryIntervalUs = 10'000'000;
    int64_t next_battery = 0;
    int64_t next_draw = 0;
    for (;;) {
        board.update();
        auto now = esp_timer_get_time();
        if (!audio.transmitting() && !board.ptt_down()) {
            for (char key : board.keys()) ui.press(key, now);
        }
        bool busy = ui.busy_until > now || radio.pending();
        bool send = ui.ctrl.update(board.ptt_down(), busy, ui.controls.page == Page::Home);
        if (send && !audio.transmitting()) ui.tx_start = now;
        audio.set_push_to_talk(send);
        auto frames = audio.stats().rx_frames;
        audio.tick();
        now = esp_timer_get_time();
        if (audio.stats().rx_frames != frames) ui.busy_until = now + 280000;
        if (!audio.transmitting() && now >= ui.busy_until && ui.save_at && now >= ui.save_at) ui.save();
        if (now >= next_battery) {
            ui.gauge.update(battery.read_millivolts());
            next_battery = now + kBatteryIntervalUs;
        }
        if (now >= next_draw || !board.keys().empty()) {
            ui.draw(now);
            next_draw = now + 80000;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
