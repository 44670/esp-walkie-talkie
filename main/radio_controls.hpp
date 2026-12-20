#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace handset {

using Name = std::array<char, 9>;
using Address = std::array<std::uint8_t, 6>;

struct BatteryGauge {
    int millivolts = -1;
    int percent = -1;
    std::uint32_t readings = 0;

    void update(int mv) {
        if (mv < 2700 || mv > 4450) {
            millivolts = percent = -1;
            return;
        }
        // Smooth small ADC fluctuations in the estimate. Diagnostics show the latest sample.
        if (millivolts < 0) recent.fill(mv);
        millivolts = mv;
        recent[readings % recent.size()] = mv;
        ++readings;
        int total = 0;
        for (int sample : recent) total += sample;
        int average = total / static_cast<int>(recent.size());
        percent = std::clamp((average - 3300) / 9, 0, 100);
    }

private:
    std::array<int, 4> recent{};
};

inline bool name_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

struct Settings {
    Name name{};
    std::uint8_t channel = 6;
    std::uint8_t volume = 7;
    std::uint8_t beep = 0;

    bool valid() const {
        if (!name[0] || name.back() || !channel || channel > 11 || volume > 10 || beep > 1) return false;
        for (char c : name) {
            if (!c) break;
            if (!name_char(c)) return false;
        }
        return true;
    }
};

// Send two characters per packet and restart the nickname with each transmission.
// Bits 15/14 are present/final, 13..12 are the pair index, 11..0 two 6-bit codes.
inline std::uint16_t next_name_pair(const Name& name, unsigned& index) {
    if (!name[0]) return 0;
    const unsigned pos = 2 * index;
    const bool last = !name[pos + 1] || !name[pos + 2];
    auto code = [](char c) { return c ? c - 32 : 0; };
    const auto flags = 0x8000 | (last ? 0x4000 : 0) | (index << 12) |
                       (code(name[pos]) << 6) | code(name[pos + 1]);
    index = last ? 0 : index + 1;
    return flags;
}

struct Speaker {
    Address address{};
    Name name{};
    Name partial{};
    unsigned expected = 0;

    void receive(const Address& sender, std::uint16_t flags) {
        if (address != sender || !(flags & 0x8000)) {
            *this = {};
            address = sender;
            if (!(flags & 0x8000)) return;
        }
        unsigned pair = (flags >> 12) & 3;
        if (pair == 0) {
            expected = 0;
            partial = {};
        }
        const bool last = flags & 0x4000;
        char a = 32 + ((flags >> 6) & 63);
        char b = (flags & 63) ? 32 + (flags & 63) : 0;
        if (!name_char(a) || (b ? !name_char(b) : !last) || (!last && pair == 3)) {
            expected = 0;
            return;
        }
        // Keep a repeated name visible, but drop it as soon as a rename is evident.
        const unsigned pos = pair * 2;
        if (name[pos] != a || name[pos + 1] != b || last != (name[pos + 2] == 0)) {
            name = {};
        }
        if (pair != expected) {
            expected = 0;
            return;
        }
        partial[pos] = a;
        partial[pos + 1] = b;
        if (last) name = partial;
        expected = last ? 0 : pair + 1;
    }
};

enum class Page { Home, Menu, Name, Diagnostics };

struct Controls {
    enum Item { Nickname, Channel, Volume, EndBeep, Diagnostics, Count };

    Page page = Page::Home;
    int selected = Nickname;
    Name draft{};

    // Return true only when a setting changes.
    bool press(char key, Settings& settings) {
        const bool back = key == '`' || key == '\b';
        if (page == Page::Name) {
            auto len = std::strlen(draft.data());
            if (key == '`') page = Page::Menu;
            else if (key == '\b' && len) draft[len - 1] = 0;
            else if (name_char(key) && len < draft.size() - 1) draft[len] = key;
            else if (key == '\n' && len) {
                page = Page::Menu;
                if (settings.name == draft) return false;
                settings.name = draft;
                return true;
            }
            return false;
        }
        if (page == Page::Diagnostics) {
            if (back || key == 'D' || key == 'M' || key == '\n') page = Page::Home;
            return false;
        }
        if (key == 'M' || back) {
            page = page == Page::Home && !back ? Page::Menu : Page::Home;
            return false;
        }
        if (key == 'D') {
            page = Page::Diagnostics;
            return false;
        }
        const bool menu = page == Page::Menu;
        if (menu && (key == ';' || key == '.' || key == '\t')) {
            selected = (selected + (key == ';' ? Count - 1 : 1)) % Count;
            return false;
        }
        if (menu && key == '\n') {
            if (selected == Nickname) {
                draft = {};
                page = Page::Name;
            } else if (selected == Diagnostics) page = Page::Diagnostics;
            else if (selected == EndBeep) {
                settings.beep = !settings.beep;
                return true;
            } else page = Page::Home;
            return false;
        }
        const int dir = (key == ']' || key == '/') - (key == '[' || key == ',');
        if (key == '-' || key == '=' || (dir && menu && selected == Volume)) {
            int delta = dir ? dir : (key == '=' ? 1 : -1);
            int volume = std::clamp(settings.volume + delta, 0, 10);
            if (volume == settings.volume) return false;
            settings.volume = volume;
        } else if (dir && (!menu || selected == Channel)) {
            settings.channel = (settings.channel + 10 + dir) % 11 + 1;
        } else if (dir && menu && selected == EndBeep) {
            settings.beep = !settings.beep;
        } else return false;
        return true;
    }
};

struct TalkButton {
    bool blocked = false;
    bool update(bool held, bool busy, bool home) {
        if (!held) blocked = false;
        else if (busy || !home) blocked = true;
        return held && !blocked;
    }
};

}  // namespace handset
