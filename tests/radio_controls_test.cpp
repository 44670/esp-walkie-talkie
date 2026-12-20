#include "radio_controls.hpp"
#include "walkie_protocol.hpp"

#include <cassert>
#include <cstring>
#include <string_view>

using namespace handset;

void test_battery() {
    BatteryGauge gauge;
    assert(gauge.percent == -1 && gauge.readings == 0);
    for (int mv : {4090, 4086, 4094, 4086}) {
        gauge.update(mv);
        assert(gauge.millivolts == mv && gauge.percent == 87);
    }
    assert(gauge.readings == 4);
    for (int i = 0; i < 4; ++i) gauge.update(3750);
    assert(gauge.percent == 50 && gauge.readings == 8);
    gauge.update(-1);
    assert(gauge.percent == -1 && gauge.readings == 8);
    gauge.update(4250);
    assert(gauge.percent == 100 && gauge.readings == 9);
    gauge.update(4500);
    assert(gauge.percent == -1);
    gauge.update(3200);
    assert(gauge.percent == 0);
}

void test_channels() {
    using namespace walkie::protocol;
    constexpr Bssid legacy{0x02, 0x57, 0x54, 0x54, 0x4B, 0x31};
    assert(channel_bssid(kDefaultBssid, 6) == legacy);
    for (int tx = 1; tx <= 11; ++tx) {
        for (int rx = 1; rx <= 11; ++rx) {
            assert((channel_bssid(kDefaultBssid, tx) == channel_bssid(kDefaultBssid, rx)) == (tx == rx));
        }
    }
}

void test_settings() {
    Settings defaults;
    assert(!defaults.valid());
    defaults.name = {'A'};
    assert(defaults.valid() && defaults.channel == 6 && defaults.volume == 7 && !defaults.beep);
    for (unsigned i = 0; i < 256; ++i) {
        auto s = defaults;
        s.volume = i;
        assert(s.valid() == (i <= 10));
        s = defaults;
        s.channel = i;
        assert(s.valid() == (i >= 1 && i <= 11));
        s = defaults;
        s.beep = i;
        assert(s.valid() == (i <= 1));
    }
    defaults.name.fill('A');
    assert(!defaults.valid());
    defaults.name = {'A', '!'};
    assert(!defaults.valid());
}

void test_names() {
    Speaker speaker;
    unsigned index = 0;
    assert(next_name_pair({}, index) == 0);
    const Address a{1,2,3,4,5,6}, b{1,2,3,4,5,7};
    // Five different radios, repeated bursts and every possible name length.
    for (int i = 1; i <= 5; ++i) {
        Address sender{};
        sender[5] = i;
        for (unsigned len = 1; len <= 8; ++len) {
            Name name{};
            memcpy(name.data(), "A23BC4Z0", len);
            for (int cycle = 0; cycle < 2; ++cycle) {
                for (unsigned part = 0; part < (len + 1) / 2; ++part) {
                    assert(index == part);
                    walkie::protocol::VoicePacket pkt;
                    walkie::adpcm::Block blocks[5]{};
                    blocks[0].data[0] = 0x42;
                    assert(walkie::protocol::fill_voice_packet(pkt, 5 * part, blocks, i));
                    const auto original = walkie::protocol::serialize_voice_packet(pkt);
                    pkt.flags = next_name_pair(name, index);
                    const auto wire = walkie::protocol::serialize_voice_packet(pkt);
                    assert(wire.size() == 433);
                    for (unsigned j = 0; j < wire.size(); ++j) {
                        if (j != 6 && j != 7) assert(wire[j] == original[j]);
                    }
                    walkie::protocol::VoicePacket decoded;
                    assert(walkie::protocol::parse_voice_packet(wire.data(), wire.size(), decoded));
                    speaker.receive(sender, decoded.flags);
                }
                assert(speaker.name == name && index == 0);
            }
        }
    }
    Name name{'R','I','V','E','R'};
    auto first = next_name_pair(name, index);
    auto second = next_name_pair(name, index);
    auto third = next_name_pair(name, index);
    speaker.receive(a, first);
    speaker.receive(a, third);
    assert(!speaker.name[0]);
    speaker.receive(a, first);
    speaker.receive(b, second);
    speaker.receive(b, third);
    assert(!speaker.name[0]);
    for (auto part : {first, second, third}) speaker.receive(b, part);
    assert(speaker.name == name);
    speaker.receive(b, 0);
    assert(!speaker.name[0]);
    for (unsigned flags = 0; flags <= 65535; ++flags) {
        speaker.receive(a, flags);
        assert(!speaker.name.back());
        for (auto c : speaker.name) assert(!c || name_char(c));
    }
}

void test_rename() {
    Speaker speaker;
    const Address sender{1, 2, 3, 4, 5, 6};
    const Name alex{'A', 'L', 'E', 'X'}, juno{'J', 'U', 'N', 'O'};
    unsigned index = 0;
    speaker.receive(sender, next_name_pair(alex, index));
    speaker.receive(sender, next_name_pair(alex, index));
    speaker.receive(sender, next_name_pair(alex, index));
    assert(speaker.name == alex);

    // A short transmission can end before the new name arrives in full.
    index = 0;
    speaker.receive(sender, next_name_pair(juno, index));
    assert(!speaker.name[0]);
    speaker.receive(sender, next_name_pair(juno, index));
    assert(speaker.name == juno);

    const Name ju{'J', 'U'};
    speaker.receive(sender, next_name_pair(ju, index));
    assert(speaker.name == ju);
    speaker.receive(sender, next_name_pair(juno, index));
    assert(!speaker.name[0]);
}

void test_controls() {
    Controls ui;
    Settings prefs;
    prefs.name = {'A'};
    auto press = [&](char key) { return ui.press(key, prefs); };

    for (int channel = 7; channel <= 11; ++channel) {
        assert(press(']') && prefs.channel == channel);
    }
    assert(press(']') && prefs.channel == 1);
    assert(press('[') && prefs.channel == 11);
    assert(!press('M') && ui.page == Page::Menu);
    assert(!press(';') && ui.selected == Controls::Diagnostics);
    assert(!press('.') && ui.selected == Controls::Nickname);
    assert(!press('\n') && ui.page == Page::Name);
    assert(!press('\n') && ui.page == Page::Name);
    assert(!press('X'));
    assert(!press('`') && ui.page == Page::Menu && prefs.name == Name{'A'});

    assert(!press('\n'));
    for (char c : std::string_view("M!D1234567")) assert(!press(c));
    assert(!press('\b') && !press('Z'));
    assert(press('\n') && ui.page == Page::Menu);
    assert(std::strcmp(prefs.name.data(), "MD12345Z") == 0);
    assert(!press('\t') && ui.selected == Controls::Channel);
    assert(press('/') && prefs.channel == 1);
    assert(!press('.') && ui.selected == Controls::Volume);
    assert(press(']') && prefs.volume == 8 && prefs.channel == 1);
    assert(press('=') && press('=') && !press('=') && prefs.volume == 10);
    for (int i = 0; i < 10; ++i) assert(press('-'));
    assert(!press('-') && prefs.volume == 0);
    assert(!press('.') && ui.selected == Controls::EndBeep);
    assert(press('\n') && prefs.beep);
    assert(press('[') && !prefs.beep);
    assert(!press('.') && !press('\n') && ui.page == Page::Diagnostics);
    assert(!press('`') && ui.page == Page::Home);
    assert(!press('D') && ui.page == Page::Diagnostics);
    assert(!press('D') && ui.page == Page::Home);
    assert(prefs.valid());
}

void test_talk_button() {
    TalkButton button;
    assert(!button.update(true, true, true));
    assert(!button.update(true, false, true));
    assert(!button.update(false, false, true));
    assert(button.update(true, false, true));
    assert(!button.update(false, false, true));
    assert(!button.update(true, false, false));
    assert(!button.update(true, false, true));
    assert(!button.update(false, false, true));
    assert(button.update(true, false, true));
}

int main() {
    test_battery();
    test_channels();
    test_settings();
    test_names();
    test_rename();
    test_controls();
    test_talk_button();
}
