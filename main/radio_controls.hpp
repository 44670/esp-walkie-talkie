#pragma once

#include <array>
#include <cstdint>

namespace handset {

using Name = std::array<char, 9>;
using Address = std::array<std::uint8_t, 6>;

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

}  // namespace handset
