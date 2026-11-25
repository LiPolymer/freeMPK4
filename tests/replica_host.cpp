// SPDX-License-Identifier: GPL-3.0-or-later
#include "controller.hpp"
#include "pad_velocity.h"
#include "panel.hpp"
#include "screen_dump.hpp"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace mpk4;
using namespace mpk4::stock;

namespace {
std::array<std::uint16_t, Display::width * Display::height> frame{};
std::array<std::array<Byte, 2>, 24> buttonPwm{};
std::array<std::array<Byte, 3>, Controls::padCount> padPwm{};
}

std::uint16_t* Display::acquire() { return frame.data(); }
void Display::present() {}
bool Leds::button(Button button, Byte level, bool second)
{
    buttonPwm[static_cast<unsigned>(button)][second] = level;
    return true;
}
bool Leds::pad(unsigned pad, Byte red, Byte green, Byte blue)
{
    padPwm[pad] = {red, green, blue};
    return true;
}

namespace {

void printBytes(const Byte* data, unsigned size)
{
    for (unsigned i = 0; i < size; ++i) std::printf("%02x", data[i]);
    std::puts("");
}

Controller::Presets defaults()
{
    Controller::Presets p;
    for (unsigned i = 0; i < p.size(); ++i) p[i] = factoryProgram(i);
    return p;
}

void sendSysex(Controller& c, unsigned cable, const std::vector<Byte>& bytes)
{
    for (unsigned at = 0; at < bytes.size(); at += 3) {
        const unsigned left = bytes.size() - at;
        UsbMidiPacket packet{static_cast<Byte>((cable << 4) | (left > 3 ? 4 : left + 4))};
        for (unsigned i = 0; i < left && i < 3; ++i) packet[i + 1] = bytes[at + i];
        c.receive(packet);
    }
}

void hostCommand(Controller& c, unsigned cable, Byte command, const std::vector<Byte>& data = {})
{
    std::vector<Byte> bytes{0xf0, 0x47, 0, 0x5d, command,
        static_cast<Byte>(data.size() >> 7), static_cast<Byte>(data.size() & 127)};
    bytes.insert(bytes.end(), data.begin(), data.end());
    bytes.push_back(0xf7);
    sendSysex(c, cable, bytes);
}

std::vector<Byte> parseHex(std::string_view hex)
{
    std::vector<Byte> bytes(hex.size() / 2);
    for (unsigned i = 0; i < bytes.size(); ++i) {
        const char digits[] = {hex[2 * i], hex[2 * i + 1], 0};
        bytes[i] = static_cast<Byte>(std::strtoul(digits, nullptr, 16));
    }
    return bytes;
}

std::vector<UsbMidiPacket> readUsb(Controller& c)
{
    std::vector<UsbMidiPacket> packets;
    while (const auto* packet = c.usbOutput()) {
        packets.push_back(*packet);
        c.popUsb();
    }
    return packets;
}

void button(Controller& c, Button b, bool down, unsigned now)
{
    c.input({down ? InputKind::buttonDown : InputKind::buttonUp, static_cast<Byte>(b), 0, 0, 0}, now);
}

void press(Controller& c, Button b, unsigned now = 0)
{
    button(c, b, true, now);
    button(c, b, false, now);
}

void turn(Controller& c, InputKind kind, unsigned index, int delta, unsigned now = 0)
{
    c.input({kind, static_cast<Byte>(index), 0, static_cast<std::int16_t>(delta), 0}, now);
}

void keyTap(Controller& c, Byte index, unsigned now = 0)
{
    c.input({InputKind::keyOn, index, 90, 0, 0}, now);
    c.input({InputKind::keyOff, index, 0, 0, 0}, now);
}

void clear(Controller& c)
{
    readUsb(c);
    while (c.dinOutput()) c.popDin();
}

void smoke()
{
    Controller c;
    c.begin(defaults(), 0);
    c.setUsb(true);
    c.initPedal(true);
    c.input({InputKind::keyOn, 0, 91, 0, 0}, 1);
    c.input({InputKind::keyOff, 0, 0, 0, 0}, 2);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x09, 0x90, 48, 91}, {0x08, 0x80, 48, 0}}));
    assert((c.dinOutput() && *c.dinOutput() == UsbMidiPacket{0x49, 0x90, 48, 91}));
    clear(c);

    c.input({InputKind::padOn, 0, 100, 0, 0}, 20);
    c.input({InputKind::padOn, 0, 100, 0, 0}, 20);
    button(c, Button::bank, true, 21);
    c.input({InputKind::padOff, 0, 0, 0, 0}, 45);
    auto pad = readUsb(c);
    const auto bankPacket = std::find(pad.begin(), pad.end(), UsbMidiPacket{0x24, 0xf0, 0x47, 0});
    assert(bankPacket != pad.end() && *(bankPacket + 2) == (UsbMidiPacket{0x27, 1, 1, 0xf7}));
    pad.erase(bankPacket, bankPacket + 3);
    assert(pad.front() == (UsbMidiPacket{0x09, 0x99, 36, 100}));
    assert(pad[1] == (UsbMidiPacket{0x19, 0x99, 36, 100}));
    assert(pad.back() == (UsbMidiPacket{0x18, 0x89, 36, 0}));
    assert(pad.size() == 5);
    clear(c);

    c.receive({0x49, 0x93, 60, 70});
    assert((c.dinOutput() && *c.dinOutput() == UsbMidiPacket{0x49, 0x93, 60, 70}));
    clear(c);
    button(c, Button::shift, true, 60);
    button(c, Button::daw, true, 61);
    assert(std::string_view(c.view().title) == "Load Program");
    turn(c, InputKind::encoder, 0, 2, 61);
    button(c, Button::encoder, true, 62);
    assert(c.selected() == 2 && std::string_view(c.view().name) == "USER1");
    button(c, Button::shift, false, 63);
    clear(c);

    c.input({InputKind::pedal, 0, 0, 0, 0}, 64);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, 64, 127}}));
    c.input({InputKind::pedal, 0, 1, 0, 0}, 70);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, 64, 0}}));
    clear(c);

    button(c, Button::arp, true, 71);
    button(c, Button::arp, false, 72);
    c.advance(72);
    c.input({InputKind::keyOn, 0, 79, 0, 0}, 73);
    c.advance(75);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x09, 0x90, 48, 79}}));
    c.input({InputKind::keyOff, 0, 0, 0, 0}, 76);
    for (unsigned i = 77; i < 210; ++i) c.advance(i);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x08, 0x80, 48, 0}}));
    clear(c);

    c.begin(defaults(), 1);
    std::vector<Byte> presetName{0xf0, 0x47, 0, 0x5d, 0x19, 0, 17, 1};
    presetName.resize(24);
    std::memcpy(presetName.data() + 8, "HOST PRESET", 11);
    presetName.push_back(0xf7);
    sendSysex(c, 2, presetName);
    assert(std::string_view(c.view().name) == "HOST PRESET");
    sendSysex(c, 2, {0xf0, 0x47, 0, 0x5d, 0x10, 0, 5, 1, 2, 'L', 'F', 'O', 0xf7});
    assert(std::string_view(c.view().hostText) == "LFO");
    const auto before = c.padRgb(0);
    sendSysex(c, 2, {0xf0, 0x47, 0, 0x5d, 0x70, 0, 13, 0, 1, 127, 0, 0, 0, 0, 0, 0, 1, 127, 0, 0, 0xf7});
    assert(c.padRgb(0) == 0xff0000 && c.padRgb(0) != before);
    std::puts("controller input, routing, arpeggiator, preset display and RGB integration OK");
}

void hostSmoke()
{
    Controller c;
    c.begin(defaults(), 0);
    c.setUsb(true);
    hostCommand(c, 1, 0x1c, {2});
    hostCommand(c, 1, 0x2a, {1});
    hostCommand(c, 1, 0x2b);
    hostCommand(c, 1, 0x2d);
    hostCommand(c, 1, 0x3a);
    hostCommand(c, 1, 0x2e, {1});
    hostCommand(c, 1, 0x14, {2, 1, 1, 31, 32, 5, 1, 2, 3});
    hostCommand(c, 1, 0x10, {2, 1, 'B', 'I', 'T', 'W', 'I', 'G', 0});
    hostCommand(c, 1, 0x10, {0, 2, 'D', 'E', 'V', 'I', 'C', 'E'});
    hostCommand(c, 1, 0x11, {2, 5});
    assert(c.view().hostLines);
    const auto& lines = *c.view().hostLines;
    assert(std::string_view(lines[1].text.data()) == "BITWIG");
    assert(lines[1].foreground == 0xfc05 && lines[1].background == 0x0843);
    assert(std::string_view(lines[2].text.data()) == "DEVICE" && lines[2].background);
    std::vector<Byte> parameters(128);
    std::memcpy(parameters.data(), "Drive", 5);
    std::memcpy(parameters.data() + 64, "18%", 3);
    hostCommand(c, 1, 0x1d, parameters);
    turn(c, InputKind::knob, 0, 1);
    assert(c.view().hostParameter && std::string_view(c.view().hostParameter->value.data()) == "18%");
    c.advance(1600);
    assert(c.view().hostParameter && c.view().hostLines);
    hostCommand(c, 1, 0x15, {2, 0});
    assert(!c.view().hostParameter && lines[2].text[0] == 0);
    clear(c);
    turn(c, InputKind::knob, 0, 1);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x1b, 0xb0, 24, 1}}));
    clear(c);

    c.input({InputKind::padOn, 0, 100, 0, 0}, 1601);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x19, 0x99, 36, 100}}));
    assert(c.dinOutput() && *c.dinOutput() == (UsbMidiPacket{0x49, 0x99, 36, 100}));
    hostCommand(c, 1, 0x2e, {0});
    c.input({InputKind::padOff, 0, 0, 0, 0}, 1602);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x18, 0x89, 36, 0}}));
    c.receive({0x19, 0x96, 76, 127});
    assert(c.buttonLight(Button::play) == Leds::maxBrightness);
    c.receive({0x29, 0x96, 76, 0});
    assert(c.buttonLight(Button::play) == Leds::maxBrightness);
    c.receive({0x18, 0x86, 76, 0});
    assert(c.buttonLight(Button::play) == 0);
    hostCommand(c, 1, 0x1c, {0});
    assert(!c.view().hostLines);

    hostCommand(c, 3, 0x2d, {3});
    hostCommand(c, 3, 0x1c, {3});
    assert(c.selected() == 15);
    clear(c);
    turn(c, InputKind::knob, 0, 1);
    const auto knob = readUsb(c);
    assert(knob.size() == 2 && knob[0][0] == 0x0b && knob[1][0] == 0x3b &&
        knob[0][2] == 24 && knob[1][2] == 24);
    button(c, Button::shift, true, 1610);
    press(c, Button::minus, 1610);
    turn(c, InputKind::encoder, 0, -1);
    press(c, Button::encoder, 1610);
    c.input({InputKind::padOn, 0, 100, 0, 0}, 1610);
    button(c, Button::shift, false, 1611);
    c.input({InputKind::padOff, 0, 0, 0, 0}, 1612);
    const auto packets = readUsb(c);
    std::vector<UsbMidiPacket> software;
    for (const auto& packet : packets) if (packet[0] >> 4 == 3) software.push_back(packet);
    assert((software == std::vector<UsbMidiPacket>{
        {0x3b, 0xb0, 17, 127}, {0x3b, 0xb0, 80, 127}, {0x3b, 0xb0, 80, 0},
        {0x3b, 0xb0, 14, 127}, {0x3b, 0xb0, 13, 127}, {0x3b, 0xb0, 13, 0},
        {0x3b, 0xb0, 32, 127}, {0x3b, 0xb0, 17, 0}, {0x3b, 0xb0, 32, 0}}));
    press(c, Button::play, 1613);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x1b, 0xb0, 76, 127}}));
    press(c, Button::daw, 1614);
    assert(c.selected() == 1);
    press(c, Button::daw, 1615);
    assert(c.selected() == 0);
    std::puts("DAW startup, display, Pad routing, transport feedback and NKS controls OK");
}

void hostKnobHandoff()
{
    for (const unsigned cable : {2u, 3u}) {
        for (const unsigned entry : {0u, 1u, 2u}) {
            Controller c;
            c.begin(defaults(), 0);
            c.setUsb(true);
            const auto cableCin = static_cast<Byte>((cable << 4) | 0x0b);
            const auto turnAndCheck = [&](unsigned knob, int step, Byte value, Byte route) {
                turn(c, InputKind::knob, knob, step, 10);
                const Byte cc = 24 + knob;
                const auto usb = readUsb(c);
                if (route == 0x1b) {
                    assert((usb == std::vector<UsbMidiPacket>{{route, 0xb0, cc, value}}));
                } else {
                    assert((usb == std::vector<UsbMidiPacket>{{0x0b, 0xb0, cc, value}, {route, 0xb0, cc, value}}));
                }
                assert(c.dinOutput() && *c.dinOutput() == (UsbMidiPacket{0x4b, 0xb0, cc, value}));
                c.popDin();
            };

            hostCommand(c, 1, 0x2c, {1});
            turnAndCheck(0, 1, 1, 0x1b);
            turnAndCheck(0, -1, 127, 0x1b);
            hostCommand(c, 1, 0x12, {0, 95});

            const Byte screenProfile = cable == 2 ? 1 : 3;
            if (entry == 1) hostCommand(c, cable, 0x19, {screenProfile});
            if (entry == 2) hostCommand(c, cable, 0x1c, {screenProfile});
            assert(c.selected() == 0);
            if (entry == 1 && cable == 2) press(c, Button::daw, 10);
            else hostCommand(c, cable, 0x2d, {screenProfile});
            hostCommand(c, cable, 0x1c, {screenProfile});
            assert(c.selected() == (cable == 2 ? 1 : 15));
            clear(c);
            turnAndCheck(0, 1, 1, cableCin);
            turnAndCheck(0, 1, 2, cableCin);

            // Configuration writes can arrive on a different cable from the knob output.
            hostCommand(c, 1, 0x12, {0, 64});
            hostCommand(c, cable, 0x1c, {screenProfile});
            clear(c);
            turnAndCheck(0, 1, 65, cableCin);
            turnAndCheck(0, -1, 64, cableCin);
            hostCommand(c, 0, 0x6a, {0, 103, 1});
            turnAndCheck(0, -1, 127, cableCin);
            hostCommand(c, 1, 0x2c, {0});
            hostCommand(c, 1, 0x12, {0, 64});
            turnAndCheck(0, -1, 63, cableCin);
            for (Byte knob = 1; knob < 8; ++knob) {
                hostCommand(c, cable, 0x12, {knob, 64});
                turnAndCheck(knob, -1, 63, cableCin);
            }

            hostCommand(c, cable, 0x10, {0, 0, 'O', 'K'});
            hostCommand(c, 1, 0x19, {2});
            hostCommand(c, 1, 0x1c, {0});
            assert(c.view().hostText && std::string_view(c.view().hostText) == "OK");
            assert(c.selected() == (cable == 2 ? 1 : 15));
            press(c, Button::daw, 20);
            if (cable == 3) {
                assert(c.selected() == 1);
                press(c, Button::daw, 21);
            }
            hostCommand(c, 1, 0x1c, {2});
            assert(c.selected() == 0 && !c.view().hostText);
            clear(c);
            turnAndCheck(0, 1, 1, 0x1b);
            turnAndCheck(0, -1, 127, 0x1b);
        }
    }

    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    hostCommand(c, 0, 0x1c, {3});
    assert(c.selected() == 2);
    hostCommand(c, 3, 0x2d, {3});
    assert(c.selected() == 15);
    clear(c);
    hostCommand(c, 3, 0x1c, {0});
    assert(c.selected() == 15 && !c.view().hostLines);
    press(c, Button::daw, 20);
    assert(c.selected() == 1);
    hostCommand(c, 3, 0x1c, {3});
    assert(c.selected() == 1);
    hostCommand(c, 3, 0x2d, {3});
    assert(c.selected() == 15);
    hostCommand(c, 3, 0x19, {1});
    hostCommand(c, 2, 0x1c, {1});
    assert(c.selected() == 15);

    auto presets = defaults();
    presets[2].bytes[Program::knobOffset(1) + 3] = 1;
    c.begin(presets, 2);
    clear(c);
    hostCommand(c, 3, 0x12, {0, 64});
    turn(c, InputKind::knob, 0, -1);
    turn(c, InputKind::knob, 1, -1);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, 24, 63}, {0x0b, 0xb0, 25, 127}}));
    std::puts("Host claims, explicit selection, panel toggles, release, all eight CCs and cross-port writes OK");
}

void concurrentHosts()
{
    Controller c;
    c.begin(defaults(), 0);
    c.setUsb(true);
    hostCommand(c, 1, 0x19, {2});
    hostCommand(c, 2, 0x19, {1});
    hostCommand(c, 3, 0x19, {3});
    press(c, Button::daw, 10);
    assert(c.selected() == 1); // The stock panel key selects SIC from DAW.

    hostCommand(c, 2, 0x1c, {1});
    hostCommand(c, 2, 0x10, {0, 0, 'S'});
    hostCommand(c, 1, 0x1c, {2});
    hostCommand(c, 3, 0x1c, {3});
    hostCommand(c, 1, 0x1c, {0});
    assert(c.selected() == 1 && c.view().hostText && c.view().hostText[0] == 'S');

    // DAW still sends a relative-mode write and NKS still reports a knob value.
    hostCommand(c, 2, 0x12, {0, 63});
    hostCommand(c, 1, 0x2c, {1});
    hostCommand(c, 3, 0x12, {0, 110});
    clear(c);
    turn(c, InputKind::knob, 0, -1, 11);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, 24, 127}, {0x2b, 0xb0, 24, 127}}));

    // A targeted editor write can still change one knob, and NKS remains selectable.
    hostCommand(c, 0, 0x6a, {0, 103, 1});
    turn(c, InputKind::knob, 0, -1, 12);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, 24, 127}, {0x2b, 0xb0, 24, 127}}));
    hostCommand(c, 0, 0x62, {16});
    hostCommand(c, 3, 0x1c, {3});
    press(c, Button::daw, 20);
    assert(c.selected() == 1);
    press(c, Button::daw, 21);
    assert(c.selected() == 0);
    clear(c);
    turn(c, InputKind::knob, 0, -1, 21);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x1b, 0xb0, 24, 127}}));
    hostCommand(c, 3, 0x2d, {3});
    assert(c.selected() == 15);
    hostCommand(c, 3, 0x1c, {3});
    hostCommand(c, 3, 0x10, {0, 0, 'N'});
    hostCommand(c, 3, 0x12, {0, 63});
    hostCommand(c, 1, 0x1c, {2});
    hostCommand(c, 1, 0x2c, {0});
    hostCommand(c, 2, 0x12, {0, 110});
    assert(c.selected() == 15 && c.view().hostText && c.view().hostText[0] == 'N');
    clear(c);
    turn(c, InputKind::knob, 0, -1, 23);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, 24, 109}, {0x3b, 0xb0, 24, 109}}));
    hostCommand(c, 3, 0x1c, {0});
    assert(c.selected() == 15 && !c.view().hostLines);
    press(c, Button::daw, 24);
    assert(c.selected() == 1);

    c.setUsb(false);
    press(c, Button::daw, 30);
    c.setUsb(true);
    hostCommand(c, 3, 0x1c, {3});
    assert(c.selected() == 0); // A panel choice made before enumeration takes priority.
    c.setUsb(false);
    c.setUsb(true);
    hostCommand(c, 3, 0x1c, {3});
    hostCommand(c, 1, 0x1c, {2});
    assert(c.selected() == 0); // A new USB session retains its slot until explicit selection.
    std::puts("Concurrent host claims, fixed panel selection, shared knob writes, release and USB reset OK");
}

void nksKnobNegotiation()
{
    Controller c;
    c.begin(defaults(), 1);
    c.setUsb(true);
    hostCommand(c, 2, 0x1c, {1});
    hostCommand(c, 1, 0x19, {2});

    const auto checkMode = [&](Byte mode) {
        clear(c);
        hostCommand(c, 3, 0x2c);
        const auto response = readUsb(c);
        assert(response.size() == 3 && response.back() == (UsbMidiPacket{0x37, 1, mode, 0xf7}));
    };
    const auto checkKnob = [&](Byte knob, int step, std::vector<UsbMidiPacket> expected) {
        turn(c, InputKind::knob, knob, step, 10);
        assert(readUsb(c) == expected);
    };

    hostCommand(c, 3, 0x2c, {1});
    checkMode(1); // Before selection the write applies to the live SIC preset.
    checkKnob(0, -1, {{0x0b, 0xb0, 24, 127}, {0x2b, 0xb0, 24, 127}});
    hostCommand(c, 3, 0x2d, {3});
    assert(c.selected() == 15);
    checkMode(0); // Selecting NKS reloads its saved modes.
    hostCommand(c, 3, 0x1c, {3});
    checkMode(0); // A display claim leaves the mode byte alone.
    hostCommand(c, 3, 0x12, {0, 63});
    checkKnob(0, -1, {{0x0b, 0xb0, 24, 62}, {0x3b, 0xb0, 24, 62}});

    for (unsigned writer = 0; writer < 4; ++writer) {
        hostCommand(c, writer, 0x2c, {1});
        checkMode(1);
        for (Byte knob = 0; knob < 8; ++knob) {
            const Byte cc = 24 + knob;
            checkKnob(knob, -1, {{0x0b, 0xb0, cc, 127}, {0x3b, 0xb0, cc, 127}});
            checkKnob(knob, 1, {{0x0b, 0xb0, cc, 1}, {0x3b, 0xb0, cc, 1}});
        }
        hostCommand(c, writer, 0x2c, {0});
        checkMode(0);
        hostCommand(c, writer, 0x12, {0, 63});
        checkKnob(0, 1, {{0x0b, 0xb0, 24, 64}, {0x3b, 0xb0, 24, 64}});
    }

    // Screen and USB lifetimes do not reset live modes.
    hostCommand(c, 3, 0x2c, {1});
    hostCommand(c, 3, 0x1c, {0});
    hostCommand(c, 3, 0x19, {3});
    checkMode(1);
    c.setUsb(false);
    c.setUsb(true);
    checkMode(1);
    hostCommand(c, 3, 0x2d, {3});
    checkMode(0);

    // K8's selector is 131 (MSB=1, LSB=3). Other modes are independent.
    hostCommand(c, 2, 0x6a, {1, 3, 1});
    checkMode(0);
    checkKnob(7, -1, {{0x0b, 0xb0, 31, 127}, {0x3b, 0xb0, 31, 127}});
    hostCommand(c, 1, 0x6a, {1, 3, 2});
    checkKnob(7, 1, {});

    auto update = factoryProgram(0);
    update.bytes[0x10f] = 1;
    std::vector<Byte> snapshot{0};
    snapshot.insert(snapshot.end(), update.bytes.begin(), update.bytes.end());
    hostCommand(c, 1, 0x64, snapshot);
    assert(c.selected() == 15); // Only the live preset fields were overwritten.
    checkMode(1);
    checkKnob(7, 1, {{0x1b, 0xb0, 31, 1}});
    hostCommand(c, 0, 0x62, {16});
    checkMode(0);
    checkKnob(7, 1, {{0x0b, 0xb0, 31, 1}, {0x3b, 0xb0, 31, 1}});
    std::puts("NKS shared live modes, screen and USB lifetime, reload, eight CCs and working-preset routing OK");
}

void dawScreenHandoff()
{
    Controller c;
    c.begin(defaults(), 0);
    c.setUsb(true);
    hostCommand(c, 1, 0x1c, {2});
    hostCommand(c, 1, 0x10, {0, 1, 'D', 'A', 'W'});
    hostCommand(c, 1, 0x10, {0, 2, 'L', 'I', 'V', 'E'});
    drawPanel(c.view());
    const auto live = frame;
    hostCommand(c, 2, 0x2d, {1});
    hostCommand(c, 2, 0x19, {1});
    hostCommand(c, 2, 0x10, {0, 1, 'S', 'I', 'C'});
    hostCommand(c, 3, 0x2d, {3});
    hostCommand(c, 3, 0x19, {3});
    hostCommand(c, 3, 0x10, {0, 1, 'N', 'K', 'S'});
    assert(c.view().hostText && std::string_view(c.view().hostText) == "NKS");

    press(c, Button::daw, 20);
    assert(c.selected() == 1);
    press(c, Button::daw, 20);
    assert(c.selected() == 0 && !c.view().hostLines);
    hostCommand(c, 1, 0x19, {2});
    drawPanel(c.view());
    assert(c.view().hostLines && frame == live);

    // DAW can resume its existing claim if no other profile claims the screen.
    hostCommand(c, 3, 0x2d, {3});
    press(c, Button::daw, 21);
    assert(c.selected() == 1);
    press(c, Button::daw, 21);
    drawPanel(c.view());
    assert(c.view().hostLines && frame == live);

    hostCommand(c, 3, 0x2d, {3});
    hostCommand(c, 1, 0x10, {0, 2, 'N', 'E', 'W'});
    press(c, Button::daw, 22);
    assert(c.selected() == 1);
    press(c, Button::daw, 22);
    assert(c.view().hostText && std::string_view(c.view().hostText) == "NEW");

    hostCommand(c, 3, 0x2d, {3});
    hostCommand(c, 1, 0x1c, {0});
    press(c, Button::daw, 23);
    assert(c.selected() == 1);
    press(c, Button::daw, 23);
    hostCommand(c, 1, 0x1c, {2});
    assert(!c.view().hostLines);
    hostCommand(c, 1, 0x19, {2});
    assert(c.view().hostText && std::string_view(c.view().hostText) == "NEW");
    c.setUsb(false);
    c.setUsb(true);
    hostCommand(c, 1, 0x19, {2});
    assert(!c.view().hostLines);
    std::puts("DAW recovers its buffered rows after SIC and NKS without a new text packet");
}

void dawReturnTitle()
{
    for (const unsigned cable : {2u, 3u}) {
        for (const bool hostSelect : {false, true}) {
            Controller c;
            c.begin(defaults(), 0);
            c.setUsb(true);
            drawPanel(c.view());
            const auto dawFrame = frame;

            const Byte profile = cable == 2 ? 1 : 3;
            hostCommand(c, 1, 0x1c, {2});
            hostCommand(c, cable, 0x2d, {profile});
            hostCommand(c, cable, 0x1c, {profile});
            hostCommand(c, cable, 0x10, {0, 0, 'P', 'L', 'U', 'G', 'I', 'N'});
            drawPanel(c.view());
            assert(c.view().hostLines && frame != dawFrame);

            // A title can arrive while DAW is in the background, before any DAW rows.
            std::vector<Byte> title{2, 'g'};
            title.resize(17, 0);
            hostCommand(c, 1, 0x19, title);
            if (hostSelect) {
                hostCommand(c, 1, 0x2d, {0});
                hostCommand(c, 1, 0x1c, title);
            } else {
                press(c, Button::daw, 10);
                if (c.selected() == 1) press(c, Button::daw, 11);
            }
            hostCommand(c, 1, 0x19, {2});
            assert(c.selected() == 0 && !c.view().hostLines && !c.view().hostParameter);
            drawPanel(c.view());
            assert(std::string_view(c.view().name) == "DAW" && frame == dawFrame);

            // A DAW parameter popup can arrive before the host has sent a header row.
            std::vector<Byte> parameters(128, 0);
            parameters[0] = 'K';
            parameters[64] = '1';
            hostCommand(c, 1, 0x1d, parameters);
            turn(c, InputKind::knob, 0, 1, 20);
            assert(c.view().hostParameter && std::string_view(c.view().name) == "DAW");
            c.advance(3020);
            drawPanel(c.view());
            assert(!c.view().hostParameter && frame == dawFrame);

            hostCommand(c, 1, 0x10, {0, 0, 'D', 'A', 'W', ' ', 'O', 'N'});
            drawPanel(c.view());
            assert(c.view().hostText && std::string_view(c.view().hostText) == "DAW ON" && frame != dawFrame);
            hostCommand(c, 1, 0x1c, {0});
            drawPanel(c.view());
            assert(!c.view().hostLines && frame == dawFrame);
        }
    }

    Controller c;
    auto renamed = defaults();
    std::memcpy(renamed[0].bytes.data(), "Studio DAW", 11);
    c.begin(renamed, 0);
    c.setUsb(true);
    assert(std::string_view(c.view().name) == "Studio DAW");
    hostCommand(c, 2, 0x6d, {'X'});
    assert(std::string_view(c.view().name) == "X");
    std::puts("DAW return from SIC/NKS keeps the loaded slot title until host content arrives");
}

void pluginScreenHandoff()
{
    for (const Byte cable : {2, 3}) {
        const Byte profile = cable == 2 ? 1 : 3;
        const Byte otherProfile = 4 - profile;
        for (const bool viaDaw : {false, true}) {
            Controller c;
            c.begin(defaults(), cable == 2 ? 1 : 15);
            c.setUsb(true);
            hostCommand(c, cable, 0x1c, {profile});
            hostCommand(c, cable, 0x10, {0, 1, 'O', 'L', 'D'});
            hostCommand(c, cable, 0x10, {0, 2, 'O', 'L', 'D'});

            hostCommand(c, 5 - cable, 0x2d, {otherProfile});
            hostCommand(c, 5 - cable, 0x19, {otherProfile});
            hostCommand(c, 5 - cable, 0x10, {0, 1, 'O', 'T', 'H', 'E', 'R'});
            drawPanel(c.view());
            const auto middle = frame.begin() + 16 * Display::width;
            const auto bottom = frame.begin() + 32 * Display::width;
            const auto middleBlank = [&] { return std::all_of(middle, bottom, [](auto pixel) { return pixel == 0; }); };
            assert(!middleBlank());

            hostCommand(c, cable, 0x10, {0, 2, 'F', 'R', 'E', 'S', 'H'});
            if (viaDaw) hostCommand(c, 1, 0x2d, {0});
            hostCommand(c, cable, 0x2d, {profile});
            hostCommand(c, cable, viaDaw ? 0x1c : 0x19, {profile});
            hostCommand(c, cable, 0x10, {0, 0, 'T', 'O', 'P'});
            assert(c.view().hostLines && std::string_view((*c.view().hostLines)[2].text.data()) == "FRESH");
            drawPanel(c.view());
            assert(middleBlank());
            // A style update alone cannot resurrect the prior text.
            hostCommand(c, cable, 0x14, {0, 1, 1, 31, 63, 31, 0, 0, 0});
            drawPanel(c.view());
            assert(middleBlank());
            hostCommand(c, cable, 0x10, {0, 1, 'N', 'E', 'W'});
            drawPanel(c.view());
            assert(!middleBlank());
        }
    }
    std::puts("SIC/NKS handoffs retire prior displayed text and preserve newly buffered or received rows");
}

void dawKnobOverlay()
{
    Controller c;
    c.begin(defaults(), 0);
    c.setUsb(true);
    std::vector<Byte> title{2, 'H', 'O', 'S', 'T', ' ', 'I', 'D'};
    title.resize(17, 0);
    hostCommand(c, 1, 0x1c, title);
    const std::string_view track = "1-808 Core Kit";
    std::vector<Byte> header{3, 0};
    header.insert(header.end(), track.begin(), track.end());
    hostCommand(c, 1, 0x14, {3, 0, 1, 31, 63, 31, 0, 50, 18});
    hostCommand(c, 1, 0x10, header);
    hostCommand(c, 1, 0x10, {3, 1, 'M', 'A', 'C', 'R', 'O'});
    hostCommand(c, 1, 0x14, {0, 4, 0, 31, 63, 31, 1, 4, 31});
    drawPanel(c.view());
    const auto home = frame;

    std::vector<Byte> parameters(128, 0);
    std::memcpy(parameters.data(), "Low Gain", 8);
    std::memcpy(parameters.data() + 64, "-1.0 dB", 7);
    hostCommand(c, 1, 0x1d, parameters);
    turn(c, InputKind::knob, 0, 1, 100);
    drawPanel(c.view());

    constexpr auto width = Display::width;
    assert(std::equal(frame.begin(), frame.begin() + width * 24, home.begin()));
    assert(std::equal(frame.begin() + width * 72, frame.end(), home.begin() + width * 72));
    for (const int top : {24, 48}) {
        int left = width, right = -1;
        for (int y = top; y < top + 24; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto pixel = frame[y * width + x];
                assert(pixel == 0 || pixel == 0xffff);
                if (pixel) {
                    left = std::min(left, x);
                    right = std::max(right, x);
                }
            }
        }
        assert(left > 0 && right > left && std::abs(left + right - (width - 1)) <= 6);
    }
    const auto firstValue = frame;
    parameters[65] = '2';
    hostCommand(c, 1, 0x1d, parameters);
    drawPanel(c.view());
    assert(std::equal(frame.begin(), frame.begin() + width * 48, firstValue.begin()));
    assert(frame != firstValue);
    c.advance(3099);
    assert(c.view().hostParameter);
    drawPanel(c.view());
    assert(std::equal(frame.begin(), frame.begin() + width * 24, home.begin()));
    c.advance(3100);
    drawPanel(c.view());
    assert(!c.view().hostParameter && frame == home);
    std::puts("DAW knob overlay keeps the host header and centers live parameter text in two rows");
}

void claimedControlOverlays()
{
    for (unsigned cable : {1u, 2u, 3u}) {
        Controller c;
        c.begin(defaults(), cable == 1 ? 0 : cable == 2 ? 1 : 15);
        c.setUsb(true);
        hostCommand(c, cable, 0x1c, {static_cast<Byte>(cable == 1 ? 2 : cable == 2 ? 1 : 3)});
        hostCommand(c, cable, 0x10, {2, 0, 'H', 'O', 'S', 'T'});
        drawPanel(c.view());
        const auto host = frame;
        c.input({InputKind::wheel, 0, 0, 4096, 0}, 20);
        c.input({InputKind::wheel, 1, 0, 70, 0}, 21);
        c.input({InputKind::padOn, 0, 94, 0, 0}, 22);
        assert(!c.view().localParameter);
        drawPanel(c.view());
        assert(frame == host);

        std::vector<Byte> parameters(128, 0);
        std::memcpy(parameters.data() + 64, "42%", 3);
        hostCommand(c, cable, 0x1d, parameters);
        turn(c, InputKind::knob, 0, 1, 30);
        assert(!c.view().hostParameter);
        // Parameter text arriving late is cached until a qualifying turn.
        std::memcpy(parameters.data(), "Cutoff", 6);
        hostCommand(c, cable, 0x1d, parameters);
        assert(!c.view().hostParameter);
        turn(c, InputKind::knob, 0, 1, 40);
        if (cable == 1) {
            const auto* overlay = c.view().hostParameter;
            assert(overlay && std::string_view(overlay->name.data()) == "Cutoff");
            turn(c, InputKind::knob, 1, 1, 60);
            assert(c.view().hostParameter == overlay);
        } else {
            assert(!c.view().hostParameter && !c.view().localParameter);
            drawPanel(c.view());
            assert(frame == host);
        }
        c.advance(3040);
        drawPanel(c.view());
        assert(!c.view().hostParameter && frame == host);
    }
    Controller handoff;
    handoff.begin(defaults(), 1);
    handoff.setUsb(true);
    handoff.input({InputKind::wheel, 0, 0, 1024, 0}, 20);
    assert(handoff.view().localParameter);
    hostCommand(handoff, 2, 0x1c, {1});
    hostCommand(handoff, 2, 0x1c, {0});
    assert(!handoff.view().localParameter);
    std::puts("Claimed host display suppresses local controls and only a named DAW knob opens its own overlay");
}

void panelSmoke()
{
    for (unsigned cable : {1u, 3u}) {
        Controller c;
        c.begin(defaults(), cable == 1 ? 0 : 15);
        c.setUsb(true);
        hostCommand(c, cable, 0x1c, {static_cast<Byte>(cable == 1 ? 2 : 3)});

        const auto hostRow = [&](Byte character) {
            hostCommand(c, cable, 0x10, {0, 0, character});
            drawPanel(c.view());
            return frame;
        };
        const auto question = hostRow('?');
        const auto space = hostRow(' ');
        assert(question != space);
        for (unsigned ch = 33; ch < 127; ++ch) {
            const auto rendered = hostRow(ch);
            assert(rendered != space);
            if (ch != '?') assert(rendered != question);
        }
        assert(hostRow(0x7f) == space && hostRow(0x01) == space);
        assert(hostRow('a') != hostRow('A'));
        std::vector<Byte> longRow{0, 0};
        for (Byte byte = 'A'; byte <= 'Z'; ++byte) longRow.push_back(byte);
        for (Byte byte = 'a'; byte <= 'f'; ++byte) longRow.push_back(byte);
        hostCommand(c, cable, 0x10, longRow);
        drawPanel(c.view());
        const auto start = frame;
        c.advance(1499);
        drawPanel(c.view());
        assert(frame == start);
        c.advance(1500);
        drawPanel(c.view());
        assert(frame != start);
        c.advance(1501);
        hostCommand(c, cable, 0x10, longRow);
        drawPanel(c.view());
        assert(frame == start);

        constexpr unsigned time = 1600;
        if (cable == 1) {
            std::vector<Byte> parameters(128, ' ');
            std::memcpy(parameters.data(), "Freq (A)", 8);
            parameters[64] = '>';
            parameters[65] = 0x7f;
            parameters[66] = '?';
            hostCommand(c, cable, 0x1d, parameters);
            turn(c, InputKind::knob, 0, 1, time);
            assert(c.view().hostParameter);
            drawPanel(c.view());
            const auto parameter = frame;
            parameters[65] = ' ';
            hostCommand(c, cable, 0x1d, parameters);
            drawPanel(c.view());
            assert(frame == parameter);
            parameters[65] = '?';
            hostCommand(c, cable, 0x1d, parameters);
            drawPanel(c.view());
            assert(frame != parameter);

        }

        // The local clock menu remains usable while the host owns the home display.
        button(c, Button::shift, true, time);
        press(c, Button::arp, time);
        button(c, Button::shift, false, time);
        assert(std::string_view(c.view().title) == "Arp Setup" && !c.view().hostLines);
        turn(c, InputKind::encoder, 0, 8, time);
        const auto clock = c.view();
        assert(std::string_view(clock.parameter) == "Clock" && std::string_view(clock.displayValue) == "Int");
        assert(std::string_view(clock.previousParameter) == "Rnd%" && std::string_view(clock.nextParameter) == "GATE");
        press(c, Button::encoder, time);
        turn(c, InputKind::encoder, 0, 1, time);
        press(c, Button::encoder, time);
        press(c, Button::daw, time);
        assert(c.view().external && !c.view().title[0] && c.view().hostLines);
        assert(c.selected() == (cable == 1 ? 0u : 15u));

        button(c, Button::arp, true, time);
        keyTap(c, 24, time);
        assert(std::string_view(c.view().parameter) == "Clock" && !c.view().external);
        turn(c, InputKind::knob, 5, 11, time);
        assert(c.view().external && std::string_view(c.view().displayValue) == "Ext");
        c.advance(time + 600);
        button(c, Button::arp, false, time + 600);
        assert(!c.view().title[0] && c.view().hostLines && c.buttonLight(Button::arp) == 2);
        button(c, Button::noteRepeat, true, time + 610);
        assert(std::string_view(c.view().title) == "Note Repeat");
        keyTap(c, 24, time + 610);
        assert(!c.view().external && std::string_view(c.view().parameter) == "Clock");
        button(c, Button::noteRepeat, false, time + 1210);
        assert(!c.view().title[0] && c.buttonLight(Button::noteRepeat) == 2);
    }
    std::puts("DAW/NKS framebuffer characters, Clock menu and temporary configuration OK");
}

void hostRowClear()
{
    for (const unsigned cable : {2u, 3u}) {
        const Byte profile = cable == 2 ? 1 : 3;
        Controller c;
        c.begin(defaults(), cable == 2 ? 1 : 15);
        c.setUsb(true);
        std::vector<Byte> claim{profile, 'O', 'L', 'D', ' ', 'P', 'R', 'E', 'S', 'E', 'T'};
        claim.resize(17, ' ');
        hostCommand(c, cable, 0x1c, claim);
        const auto render = [&] { drawPanel(c.view()); return frame; };

        std::vector<Byte> longRow{0, 2};
        longRow.resize(34, 'M');
        hostCommand(c, cable, 0x10, longRow);
        const auto full = render();
        hostCommand(c, cable, 0x10, {0, 2, 'X'});
        const auto shortText = render();
        assert(full != shortText);
        hostCommand(c, cable, 0x10, {0, 2});
        const auto blank = render();
        assert(blank != shortText && std::all_of(blank.begin(), blank.end(), [&](auto pixel) {
            return pixel == blank.front();
        }));

        hostCommand(c, cable, 0x10, {0, 2, 'X', 'Y'});
        hostCommand(c, cable, 0x15, {2, 0});
        assert(render() == blank);
        hostCommand(c, cable, 0x10, {0, 2, 'X'});
        assert(render() == shortText);
        hostCommand(c, cable, 0x10, {0, 2, 0x00, 'Y'});
        assert(render() == blank);
        hostCommand(c, cable, 0x10, {0, 2, ' ', 0x7f});
        assert(render() == blank);
        hostCommand(c, cable, 0x1c, claim);
        assert(render() == blank);

        // A 24-pixel clear on row 1 covers a 16-pixel text row at y=32.
        hostCommand(c, cable, 0x10, {0, 0, 'K', 'E', 'E', 'P'});
        const auto preserved = render();
        hostCommand(c, cable, 0x10, {0, 2, 'O', 'L', 'D'});
        assert(render() != preserved);
        hostCommand(c, cable, 0x15, {1, 1});
        assert(render() == preserved);
        hostCommand(c, cable, 0x10, {0, 2, 'N', 'E', 'W'});
        assert(render() != preserved);

        std::vector<Byte> parameters(128, ' ');
        std::memcpy(parameters.data(), "Old knob", 8);
        std::memcpy(parameters.data() + 64, "50%", 3);
        hostCommand(c, cable, 0x1d, parameters);
        turn(c, InputKind::knob, 0, 1, 10);
        assert(!c.view().hostParameter && !c.view().localParameter);
        hostCommand(c, cable, 0x15, {2, 0});
        assert(!c.view().hostParameter);

        hostCommand(c, cable, 0x1d, std::vector<Byte>(128, ' '));
        turn(c, InputKind::knob, 0, 1, 11);
        assert(!c.view().hostParameter);
        hostCommand(c, cable, 0x1d, parameters);

        hostCommand(c, cable, 0x10, {0, 4, 'O', 'L', 'D'});
        hostCommand(c, 1, 0x2d, {0});
        hostCommand(c, cable, 0x10, {0, 0, 'N', 'E', 'W'}); // prefill before claiming
        hostCommand(c, cable, 0x2d, {profile});
        hostCommand(c, cable, 0x1c, {profile});
        assert(c.view().hostLines);
        assert(std::string_view((*c.view().hostLines)[0].text.data()) == "NEW");
        assert(std::string_view((*c.view().hostLines)[4].text.data()) == "OLD");
        assert(std::string_view(c.view().name).substr(0, 10) == "OLD PRESET");
        turn(c, InputKind::knob, 0, 1, 21);
        assert(!c.view().hostParameter);
        hostCommand(c, cable, 0x1c, {0});
        hostCommand(c, cable, 0x1c, {profile});
        assert(!c.view().hostLines);

        for (const Byte layout : {0, 1}) {
            const int height = layout ? 24 : 16;
            for (Byte row = 0; row < 5; ++row) {
                Controller coloured;
                coloured.begin(defaults(), cable == 2 ? 1 : 15);
                coloured.setUsb(true);
                hostCommand(coloured, cable, 0x1c, {profile});
                hostCommand(coloured, cable, 0x10, {0, row, 'X'});
                hostCommand(coloured, cable, 0x14, {0, row, 1, 31, 63, 31, 0, 0, 31});
                hostCommand(coloured, cable, 0x15, {row, layout});
                drawPanel(coloured.view());
                for (unsigned pixel = 0; pixel < frame.size(); ++pixel) {
                    const int y = pixel / Display::width;
                    assert(frame[pixel] == (y >= row * height && y < (row + 1) * height ? 0x1f00 : 0));
                }
            }
        }
    }
    std::puts("SIC and NKS row replacement, erase, layering, popup and session reset OK");
}

void hostMixedRows()
{
    for (const unsigned cable : {2u, 3u}) {
        Controller c;
        c.begin(defaults(), cable == 2 ? 1 : 15);
        c.setUsb(true);
        hostCommand(c, cable, 0x1c, {static_cast<Byte>(cable == 2 ? 1 : 3)});
        hostCommand(c, cable, 0x14, {2, 0, 1, 0, 0, 0, 31, 63, 31});
        hostCommand(c, cable, 0x10, {2, 0, 'G', 'L', 'A', 'D', 'E'});
        hostCommand(c, cable, 0x10, {2, 1, 'H', 'i', 'g', 'h', ' ', 'S', 't', 'r', 'i', 'n', 'g', 's'});
        hostCommand(c, cable, 0x14, {0, 3, 1, 31, 63, 31, 0, 0, 0});
        hostCommand(c, cable, 0x15, {3, 0});
        drawPanel(c.view());
        const auto blankFooter = frame;

        const std::vector<Byte> page{0, 3, 'P', 'a', 'g', 'e', ' ', '1', '/', '3'};
        hostCommand(c, cable, 0x10, page);
        drawPanel(c.view());
        const auto pageFooter = frame;
        assert(pageFooter != blankFooter);

        const std::vector<Byte> previous{2, 2, 'P', 'r', 'e', 'v', 'i', 'o', 'u', 's', ' ', 'p', 'a', 'g', 'e'};
        for (const bool clearOnly : {false, true}) {
            hostCommand(c, cable, 0x10, previous);
            drawPanel(c.view());
            constexpr unsigned tail = 64 * Display::width;
            assert(!std::equal(frame.begin() + tail, frame.end(), blankFooter.begin() + tail));

            if (clearOnly) hostCommand(c, cable, 0x15, {3, 0});
            else hostCommand(c, cable, 0x10, page);
            drawPanel(c.view());
            assert(frame == (clearOnly ? blankFooter : pageFooter));

            // A later update that moves the overlapping row must not reveal the old label.
            hostCommand(c, cable, 0x15, {3, 1});
            drawPanel(c.view());
            assert(frame == blankFooter);
        }

        // The inverse transition also clears a clipped small row at the bottom edge.
        hostCommand(c, cable, 0x10, {0, 4, 'L', 'A', 'S', 'T'});
        drawPanel(c.view());
        assert(frame != blankFooter);
        hostCommand(c, cable, 0x15, {2, 1});
        drawPanel(c.view());
        assert(frame == blankFooter);
    }
    std::puts("SIC and NKS mixed 16/24 px rows no longer leave clipped text or resurrect it");
}

void buttonLights()
{
    Controller c;
    constexpr Button dimButtons[] = {Button::octaveDown, Button::octaveUp, Button::arp,
        Button::latch, Button::noteRepeat, Button::tap, Button::minus, Button::plus,
        Button::shift, Button::undo, Button::loop, Button::play, Button::record, Button::overdub};
    for (unsigned slot : {0u, 1u, 2u, 15u}) {
        c.begin(defaults(), slot);
        std::printf("%u %u ", c.buttonLight(Button::daw), c.buttonLight(Button::daw, true));
        std::printf("%u %u ", c.buttonLight(Button::bank), c.buttonLight(Button::bank, true));
        press(c, Button::bank);
        std::printf("%u %u\n", c.buttonLight(Button::bank), c.buttonLight(Button::bank, true));
    }
    c.begin(defaults(), 2);
    for (auto button : dimButtons) assert(c.buttonLight(button) == 2);
    button(c, Button::shift, true, 1);
    press(c, Button::latch, 1);
    assert(c.buttonLight(Button::shift) == 32 && c.buttonLight(Button::latch) == 32);
    button(c, Button::shift, false, 1);
    assert(c.buttonLight(Button::shift) == 2 && c.buttonLight(Button::latch) == 2);
    press(c, Button::latch, 1);
    assert(c.buttonLight(Button::latch) == 32);
    press(c, Button::octaveUp, 10);
    press(c, Button::octaveUp, 10);
    assert(c.buttonLight(Button::octaveUp) == 0 && c.buttonLight(Button::octaveDown) == 2);
    c.advance(310);
    assert(c.buttonLight(Button::octaveUp) == 32);
    c.advance(610);
    assert(c.buttonLight(Button::octaveUp) == 0);
    c.advance(1010);
    assert(c.buttonLight(Button::octaveUp) == 32);
    press(c, Button::play, 1011);
    assert(c.buttonLight(Button::play) == 2);
}

void buttonTrace(Byte mode)
{
    Controller c;
    c.begin(defaults(), 0);
    c.setUsb(true);
    c.advance(123);
    c.receive({0x19, static_cast<Byte>(0x90 | mode), 76, 127});
    for (unsigned t = 0; t <= 1300; ++t) {
        c.advance(123 + t);
        if (t % 5 == 0) std::printf("%u ", c.buttonLight(Button::play));
    }
    c.receive({0x19, static_cast<Byte>(0x90 | mode), 76, 0});
    std::printf("%u\n", c.buttonLight(Button::play));
}

void transportLights()
{
    constexpr Button buttons[] = {Button::undo, Button::loop, Button::play, Button::record, Button::overdub};
    constexpr Byte notes[] = {73, 74, 76, 77, 78};
    constexpr unsigned slots[] = {0, 1, 15, 2};
    const auto presets = defaults();
    for (unsigned profile = 0; profile < 4; ++profile) {
        Controller c;
        c.begin(presets, slots[profile]);
        c.setUsb(true);
        const Byte activeCable = (profile + 1) % 4;
        const auto sample = [&] {
            updateLights(c);
            for (const auto key : buttons) std::printf("%u ", unsigned(buttonPwm[static_cast<unsigned>(key)][0]));
            std::puts("");
        };
        const auto feedback = [&](Byte cable, unsigned index, Byte channel, Byte velocity, Byte status = 0x90) {
            c.receive({static_cast<Byte>(cable << 4 | status >> 4), static_cast<Byte>(status | channel),
                       notes[index], velocity});
        };

        sample();
        for (const bool shift : {false, true}) {
            button(c, Button::shift, shift, 10);
            for (const auto key : buttons) {
                button(c, key, true, 10);
                sample();
                button(c, key, false, 20);
                sample();
            }
        }
        button(c, Button::shift, false, 20);
        for (Byte cable = 0; cable < 4; ++cable) {
            for (unsigned i = 0; i < 5; ++i) feedback(cable, i, 6, 17);
            sample();
            for (unsigned i = 0; i < 5; ++i) feedback(cable, i, 0, i % 2 ? 17 : 0, i % 2 ? 0x80 : 0x90);
            sample();
        }

        c.advance(100);
        feedback(activeCable, 0, 6, 127);
        feedback(activeCable, 1, 11, 127);
        feedback(activeCable, 2, 9, 127);
        feedback(activeCable, 3, 0, 0);
        feedback(activeCable, 4, 4, 127);
        const auto next = slots[(profile + 1) % 4];
        const auto after = slots[(profile + 2) % 4];
        std::vector<Byte> snapshot{0};
        snapshot.insert(snapshot.end(), presets[after].bytes.begin(), presets[after].bytes.end());
        for (unsigned elapsed = 0; elapsed <= 750; ++elapsed) {
            c.advance(100 + elapsed);
            if (elapsed == 20) hostCommand(c, 0, 0x62, {static_cast<Byte>(next + 1)});
            if (elapsed == 70) feedback(activeCable, 0, 0, 0);
            if (elapsed == 140) hostCommand(c, 0, 0x64, snapshot);
            if (elapsed == 220) hostCommand(c, 0, 0x62, {static_cast<Byte>(after + 1)});
            if (elapsed == 500) feedback((profile + 3) % 4, 0, 0, 0);
            if (elapsed % 5 == 0) sample();
        }
    }
}

void transportControls()
{
    constexpr Button keys[] = {Button::undo, Button::loop, Button::play, Button::record, Button::overdub};
    auto presets = defaults();
    for (unsigned slot = 0; slot < presets.size(); ++slot) {
        for (Byte din : {0, 1}) for (Byte releaseCc : {0, 1}) {
            presets[slot].bytes[0x1b] = releaseCc;
            Controller c;
            c.begin(presets, slot);
            c.setUsb(true);
            c.restoreGlobals({0, din});
            unsigned now = 0;
            const auto edge = [&](Button key, bool down) { button(c, key, down, now += 700); };
            const auto sample = [&] {
                for (const auto& packet : readUsb(c))
                    for (const auto byte : packet) std::printf("%02x", unsigned(byte));
                std::printf("|");
                while (const auto* packet = c.dinOutput()) {
                    for (unsigned i = 1; i < packet->size(); ++i) std::printf("%02x", unsigned((*packet)[i]));
                    c.popDin();
                }
                std::puts("");
            };
            for (const bool shift : {false, true}) {
                if (shift) { edge(Button::shift, true); clear(c); }
                for (const auto key : keys) {
                    edge(key, true);
                    sample();
                    edge(key, false);
                    sample();
                }
                if (shift) { edge(Button::shift, false); clear(c); }
            }

            edge(Button::shift, true);
            clear(c);
            edge(Button::loop, true);
            sample();
            edge(Button::shift, false);
            clear(c);
            edge(Button::loop, false);
            sample();

            edge(Button::loop, true);
            sample();
            edge(Button::shift, true);
            clear(c);
            edge(Button::loop, false);
            sample();
        }
    }
}

void startupLights()
{
    const auto print = [] {
        constexpr Button order[] = {Button::octaveDown, Button::octaveUp, Button::arp,
            Button::latch, Button::noteRepeat, Button::tap, Button::bank, Button::minus,
            Button::plus, Button::shift, Button::daw, Button::undo, Button::loop,
            Button::play, Button::record, Button::overdub};
        for (const auto button : order) {
            const auto& channels = buttonPwm[static_cast<unsigned>(button)];
            std::printf("%u ", unsigned(channels[0]));
            if (button == Button::bank || button == Button::daw) std::printf("%u ", unsigned(channels[1]));
        }
        for (const auto& pad : padPwm)
            for (const auto level : pad) std::printf("%u ", unsigned(level));
        std::puts("");
    };
    const auto presets = defaults();
    initializeLights();
    print();
    for (unsigned slot = 0; slot < presets.size(); ++slot) {
        Controller c;
        c.begin(presets, slot);
        updateLights(c);
        print();
        c.input({InputKind::padOn, 0, 100, 0, 0}, 10);
        updateLights(c);
        print();
        c.input({InputKind::padOff, 0, 0, 0, 0}, 20);
        updateLights(c);
        print();
    }
}

void encoderRouting()
{
    for (const unsigned slot : {0u, 1u, 2u, 15u}) {
        Controller c;
        c.begin(defaults(), slot);
        c.setUsb(true);
        unsigned now = 0;
        const auto edge = [&](bool down) {
            button(c, Button::encoder, down, ++now);
            for (const auto& packet : readUsb(c)) {
                if ((packet[0] & 15) == 11 && packet[1] == 0xb0 && packet[2] == 13)
                    std::printf("%02x%02x%02x%02x", packet[0], packet[1], packet[2], packet[3]);
            }
            std::puts("|");
            assert(!c.dinOutput());
        };
        const auto menu = [&](Button shortcut, Screen page) {
            button(c, Button::shift, true, ++now);
            press(c, shortcut, ++now);
            button(c, Button::shift, false, ++now);
            assert(c.view().screen == page);
            clear(c);
        };

        edge(true);
        edge(false);

        edge(true);
        menu(Button::loop, Screen::global);
        edge(false); // A host press still releases after opening a menu.
        edge(true);
        assert(c.view().editing);
        edge(false);
        edge(true);
        assert(!c.view().editing);
        edge(false);

        menu(Button::arp, Screen::arp);
        edge(true);
        assert(c.view().editing);
        press(c, Button::daw, ++now);
        assert(c.view().screen == Screen::home);
        edge(false);

        menu(Button::daw, Screen::load);
        edge(true);
        assert(c.view().screen == Screen::home && c.selected() == slot);
        edge(false); // Confirming Load returns home before releasing the encoder.
        edge(true);
        edge(false);
    }
}

std::string menuValue(const View& view)
{
    if (view.displayValue) return view.displayValue;
    return std::to_string(view.value) + (view.unit ? view.unit : "");
}

void globalMenu(unsigned slot)
{
    Controller c;
    c.begin(defaults(), slot);
    c.setUsb(true);
    button(c, Button::shift, true, 0);
    press(c, Button::loop);
    button(c, Button::shift, false, 0);
    assert(std::string_view(c.view().title) == "Global");
    for (unsigned field = 0; field < 14; ++field) {
        const auto row = c.view();
        assert(!row.editing && (row.nextParameter != nullptr) == (field < 13));
        const auto initial = menuValue(row);
        button(c, Button::encoder, true, 10);
        const auto pressed = c.view().editing;
        button(c, Button::encoder, false, 20);
        assert(pressed && c.view().editing);
        const unsigned steps = field == 4 ? 220 : 25;
        for (unsigned i = 0; i < steps; ++i) turn(c, InputKind::encoder, 0, -1, 30);
        const auto minimum = menuValue(c.view());
        for (unsigned i = 0; i < steps; ++i) turn(c, InputKind::encoder, 0, 1, 35);
        const auto maximum = menuValue(c.view());
        press(c, Button::encoder, 40);
        assert(!c.view().editing);
        std::printf("%s|%s|%s|%s\n", row.parameter, initial.c_str(), minimum.c_str(), maximum.c_str());
        turn(c, InputKind::encoder, 0, 1, 50);
    }
    assert(std::string_view(c.view().parameter) == "DINsrc");
    press(c, Button::daw, 60);
    assert(c.view().title[0] == 0 && c.selected() == slot);
}

void localMenu(std::string_view menu)
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    button(c, Button::shift, true, 0);
    if (menu == "arp") press(c, Button::arp);
    else if (menu == "repeat") press(c, Button::noteRepeat);
    else if (menu == "scale" || menu == "chord")
        c.input({InputKind::padOn, static_cast<Byte>(menu == "scale" ? 7 : 5), 90, 0, 0}, 0);
    else press(c, Button::octaveDown);
    button(c, Button::shift, false, 0);
    if (menu == "pad") c.input({InputKind::padOn, 0, 90, 0, 0}, 0);
    if (menu == "knob") turn(c, InputKind::knob, 4, 1);

    for (;;) {
        const auto row = c.view();
        assert(row.parameter && !row.editing);
        const auto initial = menuValue(row);
        press(c, Button::encoder);
        assert(c.view().editing);
        turn(c, InputKind::encoder, 0, -127);
        const auto minimum = menuValue(c.view());
        turn(c, InputKind::encoder, 0, 127);
        const auto maximum = menuValue(c.view());
        press(c, Button::encoder);
        assert(!c.view().editing);
        std::printf("%s|%s|%s|%s\n", row.parameter, initial.c_str(), minimum.c_str(), maximum.c_str());
        if (!row.nextParameter) break;
        turn(c, InputKind::encoder, 0, 1);
    }
}

void presetMenus(unsigned slot)
{
    constexpr Button keys[] = {Button::daw, Button::octaveUp, Button::octaveDown};
    for (const auto key : keys) {
        Controller c;
        c.begin(defaults(), slot);
        c.setUsb(true);
        button(c, Button::shift, true, 0);
        press(c, key);
        button(c, Button::shift, false, 0);
        const auto view = c.view();
        if (key == Button::octaveDown) {
            std::puts(view.screen == Screen::editProtected ? "protected" : "edit");
        } else {
            press(c, Button::minus);
            assert(c.view().slot == view.slot);
            turn(c, InputKind::encoder, 0, 20);
            const auto upper = c.view().slot;
            turn(c, InputKind::encoder, 0, -20);
            const auto lower = c.view().slot;
            turn(c, InputKind::encoder, 0, 20);
            std::printf("%d %d %d %d\n", view.slot, upper, lower, c.view().slot);
        }
    }
}

void localLayout()
{
    auto presets = defaults();
    std::copy_n("Long Preset ABCD", 16, presets[2].bytes.begin());
    Controller c;
    c.begin(presets, 2);
    c.setUsb(true);
    const auto render = [&] { drawPanel(c.view()); return frame; };
    const auto at = [](int x, int y) { return y * Display::width + x; };

    const auto home = render();
    assert(home[at(0, 0)] != home[at(0, 24)] && home[at(6, 4)] != home[at(0, 0)]);
    assert(home[at(0, 24)] == home[at(0, 48)]);
    assert(std::any_of(home.begin() + at(0, 24), home.begin() + at(0, 48),
                       [&](auto pixel) { return pixel != home[at(0, 24)]; }));
    assert(std::all_of(home.begin() + at(0, 48), home.end(),
                       [&](auto pixel) { return pixel == home[at(0, 48)]; }));
    c.advance(1499);
    assert(render() == home);
    c.advance(1900);
    const auto scrolled = render();
    assert(scrolled != home);
    for (int y = 0; y < 24; ++y) {
        assert(std::equal(home.begin() + at(0, y), home.begin() + at(44, y), scrolled.begin() + at(0, y)));
        assert(std::equal(home.begin() + at(154, y), home.begin() + at(0, y + 1), scrolled.begin() + at(154, y)));
    }
    assert(std::equal(home.begin() + at(0, 24), home.end(), scrolled.begin() + at(0, 24)));
    const std::vector<Byte> name(presets[2].bytes.begin(), presets[2].bytes.begin() + 16);
    hostCommand(c, 0, 0x6d, name);
    assert(render() == home);

    const auto shortcut = [&](Button key, unsigned now) {
        button(c, Button::shift, true, now);
        press(c, key, now);
        button(c, Button::shift, false, now);
    };
    shortcut(Button::daw, 2000);
    assert(c.view().screen == Screen::load);
    const auto load = render();
    assert(load[at(0, 0)] == home[at(0, 0)] && load[at(0, 24)] == home[at(0, 24)]);
    c.advance(3900);
    assert(render() != load);
    turn(c, InputKind::encoder, 0, 1, 4000);
    turn(c, InputKind::encoder, 0, -1, 4010);
    assert(render() == load);
    press(c, Button::daw, 4015);
    shortcut(Button::octaveUp, 4020);
    assert(c.view().screen == Screen::save);
    const auto save = render();
    assert(save[at(0, 0)] == home[at(0, 24)] && save[at(0, 24)] == home[at(0, 0)]);
    assert(std::equal(home.begin(), home.begin() + at(0, 24), save.begin() + at(0, 24)));

    press(c, Button::daw, 4025);
    shortcut(Button::loop, 4030);
    assert(c.view().screen == Screen::global);
    const auto browse = render();
    assert(browse[at(10, 27)] != browse[at(140, 27)]);
    assert(browse[at(2, 27)] == browse[at(10, 27)]);
    press(c, Button::encoder, 4040);
    assert(c.view().editing);
    const auto edit = render();
    assert(edit[at(10, 27)] == browse[at(140, 27)] && edit[at(140, 27)] == browse[at(10, 27)]);
    assert(edit[at(93, 27)] == edit[at(140, 27)]);
    assert(std::equal(browse.begin() + at(0, 48), browse.end(), edit.begin() + at(0, 48)));
    turn(c, InputKind::encoder, 0, 1, 4050);
    const auto changed = render();
    assert(changed != edit && std::equal(edit.begin() + at(0, 48), edit.end(), changed.begin() + at(0, 48)));

    press(c, Button::encoder, 4060);
    turn(c, InputKind::encoder, 0, 20, 4070);
    assert(c.view().neighbour.above);
    const auto last = render();
    assert(last[at(10, 51)] == browse[at(10, 27)] && last[at(10, 27)] == browse[at(140, 27)]);
    assert(last[at(155, 70)] == browse[at(155, 26)] && last[at(155, 26)] != browse[at(155, 26)]);

    press(c, Button::daw, 4080);
    shortcut(Button::arp, 4090);
    turn(c, InputKind::encoder, 0, 8, 4100);
    press(c, Button::encoder, 4110);
    turn(c, InputKind::encoder, 0, 1, 4120);
    assert(c.view().external);
    press(c, Button::daw, 4130);
    const auto external = render();
    assert(std::equal(home.begin(), home.begin() + at(0, 24), external.begin()));
    assert(!std::equal(home.begin() + at(0, 24), home.begin() + at(0, 48), external.begin() + at(0, 24)));
    assert(std::equal(home.begin() + at(0, 48), home.end(), external.begin() + at(0, 48)));
    std::puts("Local framebuffer preset marquee, selector order, menu focus and BPM rows OK");
}

void localControlOverlays()
{
    using Kind = LocalParameter::Kind;
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    c.input({InputKind::wheel, 0, 0, 0, 0}, 1);
    c.input({InputKind::wheel, 1, 0, 0, 0}, 1);
    assert(!c.view().localParameter);
    const auto check = [](const Controller& panel, Kind kind, unsigned value) {
        const auto* overlay = panel.view().localParameter;
        assert(overlay && overlay->kind == kind && overlay->value == value);
    };
    const auto wheel = [&](Byte index, std::int16_t delta, unsigned now) {
        c.input({InputKind::wheel, index, 0, delta, 0}, now);
        drawPanel(c.view());
    };
    constexpr int bar = 56 * Display::width + 81;
    wheel(0, -8192, 100);
    check(c, Kind::pitch, 0);
    const auto low = frame;
    wheel(0, 8191, 110);
    check(c, Kind::pitch, 16383);
    const auto high = frame;
    wheel(0, 0, 120);
    check(c, Kind::pitch, 8192);
    assert(frame[bar] == high[bar] && frame[bar + 71] == low[bar + 71]);
    assert(low[bar] == high[bar + 71] && low[bar] != frame[bar]);
    wheel(0, 0, 130);
    c.advance(3120);
    assert(!c.view().localParameter);
    wheel(1, 64, 3200);
    check(c, Kind::modulation, 64);
    assert(frame[bar] != frame[bar + 71]);
    c.advance(6200);
    assert(!c.view().localParameter);

    hostCommand(c, 0, 0x12, {0, 127});
    clear(c);
    turn(c, InputKind::knob, 0, 1, 6300);
    check(c, Kind::knobAbsolute, 127);
    assert(!c.usbOutput() && !c.dinOutput());

    for (Byte pressureMode : {0, 1, 2}) {
        auto presets = defaults();
        presets[2].bytes[0x15] = pressureMode;
        Controller pad;
        pad.begin(presets, 2);
        pad.input({InputKind::padOn, 0, 90, 0, 0}, 100);
        check(pad, Kind::padNote, 90);
        pad.input({InputKind::padPressure, 0, 110, 0, 0}, 360);
        check(pad, Kind::padNote, pressureMode ? 110 : 90);
        pad.input({InputKind::padOff, 0, 0, 0, 0}, 400);
        check(pad, Kind::padNote, pressureMode == 2 ? 0 : pressureMode ? 110 : 90);
        pad.advance(pressureMode == 2 ? 3400 : pressureMode ? 3360 : 3100);
        assert(!pad.view().localParameter);
    }
    for (Byte padMode : {1, 2}) {
        auto presets = defaults();
        presets[2].bytes[0x16] = padMode;
        Controller pad;
        pad.begin(presets, 2);
        pad.input({InputKind::padOn, 0, 90, 0, 0}, 100);
        pad.input({InputKind::padOff, 0, 0, 0, 0}, 200);
        check(pad, padMode == 1 ? Kind::padProgram : Kind::padCc, 90);
        pad.advance(3100);
        assert(!pad.view().localParameter);
    }

    Controller repeat;
    repeat.begin(defaults(), 2);
    repeat.setUsb(true);
    repeat.advance(0);
    press(repeat, Button::noteRepeat, 1);
    repeat.input({InputKind::padOn, 0, 90, 0, 0}, 2);
    repeat.input({InputKind::padOn, 1, 94, 0, 0}, 3);
    assert(!repeat.view().localParameter);
    for (unsigned now = 3; now <= 600; ++now) repeat.advance(now);
    check(repeat, Kind::padNote, 90);
    assert(repeat.view().localParameter->index == 0);
    std::puts("Local wheel limits, Pad pressure and repeat, and saturated Knob overlays follow v1.43");
}

void localUi()
{
    localLayout();
    localControlOverlays();
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    drawPanel(c.view());
    const auto home = frame;
    turn(c, InputKind::knob, 0, 4, 100);
    const auto* knob = c.view().localParameter;
    assert(knob && knob->kind == LocalParameter::Kind::knobAbsolute && knob->value == 4 && knob->number == 24);
    drawPanel(c.view());
    assert(frame != home && std::equal(home.begin(), home.begin() + 24 * Display::width, frame.begin()));
    c.advance(3099);
    assert(c.view().localParameter);
    c.advance(3100);
    drawPanel(c.view());
    assert(frame == home);

    c.input({InputKind::padOn, 1, 90, 0, 0}, 3200);
    const auto* pad = c.view().localParameter;
    assert(pad && pad->kind == LocalParameter::Kind::padNote && pad->index == 1 && pad->number == 37 && pad->value == 90);
    drawPanel(c.view());
    const auto padHeld = frame;
    c.input({InputKind::padOff, 1, 0, 0, 0}, 3210);
    assert(c.view().localParameter && c.view().localParameter->value == 90);
    drawPanel(c.view());
    assert(frame == padHeld);

    button(c, Button::shift, true, 3300);
    press(c, Button::octaveDown, 3300);
    c.input({InputKind::padOn, 2, 90, 0, 0}, 3301);
    button(c, Button::shift, false, 3301);
    assert(c.view().screen == Screen::pad && c.view().editorTarget == 2);
    turn(c, InputKind::encoder, 0, 3, 3302);
    c.input({InputKind::padOn, 3, 90, 0, 0}, 3303);
    assert(c.view().editorTarget == 3 && std::string_view(c.view().parameter) == "CC#");
    turn(c, InputKind::knob, 5, 1, 3304);
    assert(c.view().screen == Screen::knob && c.view().editorTarget == 5);
    press(c, Button::encoder, 3305);
    turn(c, InputKind::encoder, 0, 2, 3306);
    turn(c, InputKind::knob, 4, 1, 3307);
    assert(c.view().editorTarget == 4 && c.view().editing);

    button(c, Button::shift, true, 3400);
    press(c, Button::octaveUp, 3400);
    button(c, Button::shift, false, 3400);
    turn(c, InputKind::encoder, 0, -2, 3401);
    press(c, Button::encoder, 3402);
    assert(c.view().screen == Screen::saveProtected && c.pendingSave() < 0);
    c.advance(5402);
    assert(c.view().screen == Screen::save && c.view().slot == 1);
    turn(c, InputKind::encoder, 0, 3, 5410);
    press(c, Button::encoder, 5411);
    assert(c.selected() == 2 && c.view().screen == Screen::savePending && c.pendingSave() == 3);
    assert(c.preset(3).knob(5).cc == 31 && std::string_view(c.preset(3).name()) == "USER1");
    c.saveStarted(3);
    assert(c.view().screen == Screen::saveDone);
    c.advance(7411);
    assert(c.view().screen == Screen::home && c.selected() == 2);
    std::puts("Local UI targets, overlays, save notice, protection and source slot regression OK");
}

void knobEditNotice(unsigned slot, unsigned knob, unsigned field, bool online, int delta)
{
    Controller c;
    auto programs = defaults();
    programs[slot].bytes[0x18] = 0;
    c.begin(programs, slot);
    c.setUsb(online);
    button(c, Button::shift, true, 10);
    press(c, Button::octaveDown, 11);
    turn(c, InputKind::knob, knob, 1, 12);
    button(c, Button::shift, false, 13);
    assert(c.view().screen == Screen::knob && c.view().editorTarget == static_cast<int>(knob));
    turn(c, InputKind::encoder, 0, field, 14);
    press(c, Button::encoder, 15);
    readUsb(c);
    turn(c, InputKind::encoder, 0, delta, 16);
    for (const auto& packet : readUsb(c)) {
        std::printf("%u ", packet[0] >> 4);
        for (unsigned i = 0; i < Controller::midiLength(packet[0]); ++i) std::printf("%02x", packet[i + 1]);
        std::puts("");
    }
}

void presetTempo(int bpm)
{
    Controller c;
    c.begin(defaults(), 2);
    press(c, Button::octaveUp);
    button(c, Button::shift, true, 10);
    press(c, Button::loop, 11);
    button(c, Button::shift, false, 12);
    turn(c, InputKind::encoder, 0, 4, 13);
    press(c, Button::encoder, 14);
    turn(c, InputKind::encoder, 0, bpm - 120, 15);

    button(c, Button::shift, true, 20);
    press(c, Button::octaveUp, 21);
    button(c, Button::shift, false, 22);
    turn(c, InputKind::encoder, 0, 1, 23);
    press(c, Button::encoder, 24);
    assert(c.pendingSave() == 3);
    const auto saved = c.preset(3);
    hostCommand(c, 0, 0x62, {4});
    std::printf("%u %u %d %d\n", saved.bytes[0x12], saved.bytes[0x13], c.view().tempo, c.view().octave);
}

void globalEffects()
{
    Controller c;
    auto presets = defaults();
    presets[2].bytes[0x1a] = 103;
    c.begin(presets, 2);
    c.setUsb(true);
    c.initPedal(true);
    const auto open = [&](unsigned field) {
        button(c, Button::shift, true, 0);
        press(c, Button::loop);
        button(c, Button::shift, false, 0);
        turn(c, InputKind::encoder, 0, field);
        press(c, Button::encoder);
        assert(c.view().editing);
    };
    const auto finish = [&] {
        press(c, Button::encoder);
        press(c, Button::daw);
        clear(c);
    };

    open(8);  // FullVel
    turn(c, InputKind::encoder, 0, 1);
    finish();
    c.input({InputKind::keyOn, 0, 60, 0, 0}, 10);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x09, 0x90, 48, 103}}));
    c.input({InputKind::padOn, 0, 60, 0, 0}, 10);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x09, 0x99, 36, 60}}));
    c.input({InputKind::keyOff, 0, 0, 0, 0}, 20);
    c.input({InputKind::padOff, 0, 0, 0, 0}, 20);
    clear(c);

    press(c, Button::play);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x1b, 0xb0, 76, 127}}));
    open(9);  // Trnspt
    turn(c, InputKind::encoder, 0, 1);
    finish();
    press(c, Button::play);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x1b, 0xb0, 76, 127}, {0x1b, 0xb0, 76, 0}}));

    open(11);  // KnobM
    turn(c, InputKind::encoder, 0, 1);
    finish();
    for (unsigned i = 0; i < 8; ++i) {
        turn(c, InputKind::knob, i, -1);
        assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, static_cast<Byte>(24 + i), 127}}));
    }
    open(11);
    turn(c, InputKind::encoder, 0, -1);
    finish();
    for (unsigned i = 0; i < 8; ++i) {
        turn(c, InputKind::knob, i, 2);
        turn(c, InputKind::knob, i, -1);
        const auto cc = static_cast<Byte>(24 + i);
        assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, cc, 2}, {0x0b, 0xb0, cc, 1}}));
    }

    open(12);  // Sust
    turn(c, InputKind::encoder, 0, 1);
    assert(c.confirmedGlobals().pedal == 0 && c.view().sustain);
    finish();
    assert(c.confirmedGlobals().pedal == 1);
    c.input({InputKind::pedal, 0, 0, 0, 0}, 100);
    c.input({InputKind::pedal, 0, 1, 0, 0}, 200);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, 64, 0}, {0x0b, 0xb0, 64, 127}}));

    open(13);  // DINsrc
    turn(c, InputKind::encoder, 0, -1);
    assert(c.confirmedGlobals().din == 1);
    finish();
    assert(c.confirmedGlobals().din == 0);
    keyTap(c, 0);
    assert(!readUsb(c).empty() && !c.dinOutput());
    c.receive({0x09, 0x90, 64, 100});
    assert((c.dinOutput() && *c.dinOutput() == UsbMidiPacket{0x49, 0x90, 64, 100}));

    Controller restored;
    restored.begin(defaults(), 2);
    restored.restoreGlobals(c.confirmedGlobals());
    restored.initPedal(false);
    restored.setUsb(true);
    restored.input({InputKind::pedal, 0, 1, 0, 0}, 200);
    assert((readUsb(restored) == std::vector<UsbMidiPacket>{{0x0b, 0xb0, 64, 127}}));
    assert(!restored.dinOutput());

    for (const unsigned count : {2u, 3u, 4u}) {
        c.begin(defaults(), 2);
        open(5);  // Taps
        turn(c, InputKind::encoder, 0, static_cast<int>(count) - 3);
        finish();
        for (unsigned tap = 0; tap < count; ++tap) {
            press(c, Button::tap, 1000 + 400 * tap);
            assert(c.view().tempo == (tap + 1 == count ? 150 : 120));
        }
    }
    std::puts("Global effects: taps, key and Pad velocities, transport, eight knobs, pedal and DIN OK");
}

void arpKnob(unsigned index, bool held, bool decreasing, bool reverse)
{
    Controller c;
    c.begin(defaults(), 0);
    c.setUsb(true);
    clear(c);
    if (decreasing) {
        button(c, Button::arp, true, 0);
        for (unsigned i = 0; i < 8; ++i) turn(c, InputKind::knob, i, 11);
        button(c, Button::arp, false, 0);
    }
    if (!held) button(c, Button::shift, true, 0);
    button(c, Button::arp, true, 0);
    if (!held) {
        button(c, Button::arp, false, 0);
        button(c, Button::shift, false, 0);
    }
    constexpr const char* labels[] = {"Enable", "MODE", "DIV", "OCT", "SWING", "Mutate",
        "Mut%", "Rnd%", "Clock", "GATE", "Freeze", "FrzCh#", "LATCH"};
    constexpr unsigned startingField = 5;
    turn(c, InputKind::encoder, 0, startingField);
    const auto arpLamp = c.buttonLight(Button::arp);
    assert(c.view().title == std::string_view("Arp Setup") && !c.view().editing);
    clear(c);
    if (reverse) turn(c, InputKind::knob, index, decreasing ? 1 : -1);
    for (unsigned i = 0; i < 13; ++i) {
        turn(c, InputKind::knob, index, decreasing ? -1 : 1);
        const auto view = c.view();
        const bool global = std::string_view(view.title) == "Global";
        int field = 4;
        if (!global) {
            const auto position = std::find(std::begin(labels), std::end(labels), std::string_view(view.parameter));
            assert(position != std::end(labels));
            field = position - std::begin(labels);
        }
        int value = view.value;
        if (field == 3 && !global) --value; // Octaves are zero based on the wire.
        if (field == 4 && !global) value -= 50;
        std::printf("%d %d %d %d\n", global ? 20 : 15, field, view.editing, value);
    }
    assert(readUsb(c).empty() && !c.dinOutput()); // Local edits do not send ordinary knob CC.
    if (held) {
        button(c, Button::arp, false, 80);
        assert(!c.view().title[0] && c.buttonLight(Button::arp) == arpLamp);
    } else {
        assert(c.view().title[0]);
        press(c, Button::daw, 80);
        assert(!c.view().title[0] && c.selected() == 0);
    }
    clear(c);
    turn(c, InputKind::knob, index, 1, 90);
    const auto packets = readUsb(c);
    assert(packets.size() == 1 && (packets[0][0] & 15) == 0x0b && packets[0][2] == 24 + index);
}

void hostHeartbeat()
{
    Controller c;
    c.begin(defaults(), 0);
    c.setUsb(true);
    hostCommand(c, 1, 0x1c, {2});
    hostCommand(c, 1, 0x10, {0, 1, 'D', 'A', 'W'});
    clear(c);

    for (const auto now : {2000u, 2001u, 4002u, 6003u, 7001u}) {
        c.advance(now);
        for (const auto& packet : readUsb(c)) {
            assert(packet[0] >> 4 == 1);
            for (unsigned i = 0; i < Controller::midiLength(packet[0]); ++i) std::printf("%02x", packet[i + 1]);
        }
        std::puts("|");
    }
    assert(!c.view().hostLines);
    hostCommand(c, 1, 0x1c, {2});
    assert(!c.view().hostLines);
    hostCommand(c, 1, 0x10, {0, 1, 'N', 'E', 'W'});
    assert(c.view().hostLines);
}

void timingSmoke()
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    button(c, Button::arp, true, 0);
    keyTap(c, 4);
    turn(c, InputKind::knob, 5, 11);
    for (int i = 0; i < 15; ++i) turn(c, InputKind::knob, 1, 6);
    for (int i = 0; i < 6; ++i) turn(c, InputKind::knob, 2, 11);
    button(c, Button::arp, false, 0);
    button(c, Button::noteRepeat, true, 0);
    keyTap(c, 4);
    button(c, Button::noteRepeat, false, 0);
    press(c, Button::arp);
    press(c, Button::latch);
    press(c, Button::noteRepeat);
    button(c, Button::shift, true, 0);
    for (auto pad : {4, 6}) {
        c.input({InputKind::padOn, static_cast<Byte>(pad), 100, 0, 0}, 0);
        c.input({InputKind::padOff, static_cast<Byte>(pad), 0, 0, 0}, 0);
    }
    button(c, Button::shift, false, 0);
    c.input({InputKind::keyOn, 1, 90, 0, 0}, 0);
    c.input({InputKind::keyOff, 1, 0, 0, 0}, 0);
    c.input({InputKind::padOn, 0, 100, 0, 0}, 0);
    clear(c);
    const std::vector<UsbMidiPacket> onset{
        {0x09, 0x90, 50, 90}, {0x09, 0x90, 53, 90}, {0x09, 0x90, 57, 90}, {0x09, 0x99, 36, 100}};
    const std::vector<UsbMidiPacket> ending{
        {0x08, 0x80, 50, 0}, {0x08, 0x80, 53, 0}, {0x08, 0x80, 57, 0}, {0x08, 0x89, 36, 0}};
    c.receive({0x1f, 0xfa});
    for (unsigned i = 0; i <= 31; ++i) {
        c.advance((i * 260) / 50, i * 260);
        if (i % 4 == 0) c.receive({0x1f, 0xf8});
        const auto packets = readUsb(c);
        if (i == 0 || i == 31) assert(packets == onset);
        else if (i == 15) assert(packets == ending);
        else assert(packets.empty());
    }
    c.receive({0x1f, 0xfc});
    assert(readUsb(c) == ending);
    c.receive({0x1f, 0xfb});
    assert(readUsb(c).empty());
    c.receive({0x1f, 0xf8});
    assert(readUsb(c) == onset);
    c.receive({0x1f, 0xfc});
    assert(readUsb(c) == ending);
    c.receive({0x13, 0xf2, 2, 0});
    assert(readUsb(c) == onset);
    c.input({InputKind::padOff, 0, 0, 0, 0}, 162);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x08, 0x89, 36, 0}}));
    c.receive({0x1f, 0xfc});
    auto keysOff = ending;
    keysOff.pop_back();
    assert(readUsb(c) == keysOff);
    std::puts("combined Arp, Latch, Chord, Scale, Note Repeat, swing, gate, Stop and song-position resume OK");
}

void patternSmoke()
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    button(c, Button::arp, true, 0);
    keyTap(c, 4);
    keyTap(c, 20);
    keyTap(c, 21);
    keyTap(c, 24);
    button(c, Button::arp, false, 0);
    assert(std::string_view(c.view().title) == "Pattern Edit");
    c.input({InputKind::padOn, 0, 90, 0, 0}, 0);
    c.input({InputKind::padOff, 0, 0, 0, 0}, 0);
    assert(c.padRgb(0) == 0xffc000);
    press(c, Button::daw);
    press(c, Button::arp);
    press(c, Button::latch);
    hostCommand(c, 0, 0x6b, {3, 9, 5, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1});
    c.input({InputKind::keyOn, 0, 90, 0, 0}, 0);
    c.input({InputKind::keyOn, 4, 91, 0, 0}, 0);
    c.input({InputKind::keyOff, 0, 0, 0, 0}, 0);
    c.input({InputKind::keyOff, 4, 0, 0, 0}, 0);
    clear(c);
    c.receive({0x1f, 0xfa});
    struct Event { unsigned tick; UsbMidiPacket packet; };
    const Event expected[] = {
        {0, {0x09, 0x90, 48, 100}}, {12, {0x08, 0x80, 48, 0}},
        {24, {0x09, 0x90, 52, 91}}, {30, {0x08, 0x80, 52, 0}},
        {36, {0x09, 0x90, 52, 91}}, {42, {0x08, 0x80, 52, 0}},
        {48, {0x09, 0x90, 48, 90}}, {72, {0x09, 0x90, 52, 91}},
        {84, {0x08, 0x80, 48, 0}}, {84, {0x08, 0x80, 52, 0}},
        {120, {0x09, 0x90, 52, 91}}, {132, {0x08, 0x80, 52, 0}},
    };
    unsigned at = 0;
    for (unsigned i = 0; i <= 132; ++i) {
        c.advance((i * 260) / 50, i * 260);
        if (i % 4 == 0) c.receive({0x1f, 0xf8});
        for (const auto& event : readUsb(c)) {
            assert(at < sizeof expected / sizeof expected[0] && i == expected[at].tick);
            assert(event == expected[at].packet);
            ++at;
        }
    }
    assert(at == sizeof expected / sizeof expected[0]);
    std::puts("pattern shortcuts, accent, ratchet, sustain overlap and skipped steps OK");
}

void patternBankSmoke()
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    PatternBank bank;
    bank.selected = 15;
    bank.records[15].saved = 1;
    bank.records[15].steps[0] = 9;
    bank.records[8].saved = 1;
    bank.records[8].steps[0] = 5;
    c.restorePatterns(bank);
    assert(c.patternBank().selected == 15 && !c.patternSavePending());

    button(c, Button::arp, true, 0);
    keyTap(c, 21);
    button(c, Button::arp, false, 0);
    turn(c, InputKind::encoder, 0, 5);
    press(c, Button::bank);
    assert(c.padRgb(7) == 0xff4c87);
    c.input({InputKind::padOn, 0, 90, 0, 0}, 0);
    c.input({InputKind::padOff, 0, 0, 0, 0}, 0);
    assert(c.patternBank().selected == 8 && c.patternSavePending());
    hostCommand(c, 0, 0x6b, {3});
    turn(c, InputKind::encoder, 0, 1);
    press(c, Button::encoder);
    turn(c, InputKind::encoder, 0, 1);
    press(c, Button::encoder);
    assert(c.patternBank().records[8].steps[0] == 3);
    assert(c.patternBank().records[15].steps[0] == 9);
    const auto saved = c.patternBank();
    c.patternSaveCompleted();
    assert(!c.patternSavePending());

    Controller rebooted;
    rebooted.begin(defaults(), 2);
    rebooted.setUsb(true);
    rebooted.restorePatterns(saved);
    assert(rebooted.patternBank().records[8].saved && rebooted.patternBank().selected == 8);
    hostCommand(rebooted, 0, 0x6b);
    const auto reply = readUsb(rebooted);
    assert(reply[2][2] == 3 && reply[2][3] == 1);
    std::puts("Pattern 16-slot restore, bank selection, save snapshot and load OK");
}

void freezeSmoke()
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    button(c, Button::arp, true, 0);
    keyTap(c, 4);
    keyTap(c, 24);
    button(c, Button::arp, false, 0);
    press(c, Button::arp);
    press(c, Button::latch);
    c.input({InputKind::keyOn, 0, 90, 0, 0}, 0);
    c.input({InputKind::keyOn, 4, 90, 0, 0}, 0);
    c.input({InputKind::keyOff, 0, 0, 0, 0}, 0);
    c.input({InputKind::keyOff, 4, 0, 0, 0}, 0);
    button(c, Button::arp, true, 0);
    keyTap(c, 23);
    button(c, Button::arp, false, 0);
    clear(c);
    c.input({InputKind::keyOn, 0, 91, 0, 0}, 0);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x09, 0x91, 48, 91}}));
    c.receive({0x1f, 0xfa});
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x09, 0x90, 48, 90}}));
    c.receive({0x1f, 0xf8});
    assert(readUsb(c).empty());
    c.input({InputKind::keyOff, 0, 0, 0, 0}, 0);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x08, 0x81, 48, 0}}));
    c.receive({0x1f, 0xfc});
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x08, 0x80, 48, 0}}));

    c.input({InputKind::keyOn, 7, 92, 0, 0}, 0);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x09, 0x91, 55, 92}}));
    button(c, Button::arp, true, 0);
    keyTap(c, 23);
    button(c, Button::arp, false, 0);
    c.input({InputKind::keyOff, 7, 0, 0, 0}, 0);
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x08, 0x81, 55, 0}}));
    c.receive({0x1f, 0xf8});
    assert((readUsb(c) == std::vector<UsbMidiPacket>{{0x09, 0x90, 48, 90}}));
    std::puts("Freeze capture, simultaneous equal pitches on two channels and release OK");
}

void patternSwitch()
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    PatternBank bank;
    bank.records[0].division = bank.records[1].division = 4;
    bank.records[0].length = bank.records[1].length = 8;
    bank.records[0].saved = bank.records[1].saved = 1;
    bank.records[1].steps.fill(3);
    c.restorePatterns(bank);
    button(c, Button::arp, true, 0);
    keyTap(c, 20);
    keyTap(c, 21);
    button(c, Button::arp, false, 0);
    turn(c, InputKind::encoder, 0, 5);
    press(c, Button::arp);
    press(c, Button::latch);
    keyTap(c, 0);
    clear(c);
    unsigned notes = 0;
    for (unsigned pulse = 0; pulse <= 240; ++pulse) {
        const unsigned tick = (pulse * 31250 + 119) / 120;
        c.advance(tick / 50, tick);
        if (pulse == 31) {
            c.input({InputKind::padOn, 1, 100, 0, 0}, tick / 50);
            c.input({InputKind::padOff, 1, 0, 0, 0}, tick / 50);
        }
        for (const auto& packet : readUsb(c)) {
            if (packet[0] != 0x09) continue;
            assert(pulse == 24 * notes && packet[2] == 48);
            assert(packet[3] == (pulse < 192 ? 90 : 100));
            ++notes;
        }
    }
    assert(notes == 11 && c.patternBank().selected == 1);
    std::puts("Pattern selected mid-loop takes effect at the next loop boundary");
}

void repeatGrid(Byte division, Byte swing)
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    button(c, Button::arp, true, 0);
    keyTap(c, 24);
    for (unsigned amount = 50; amount < swing; ++amount) turn(c, InputKind::knob, 1, 6);
    button(c, Button::arp, false, 0);
    button(c, Button::noteRepeat, true, 0);
    keyTap(c, division);
    button(c, Button::noteRepeat, false, 0);
    press(c, Button::noteRepeat);
    c.input({InputKind::padOn, 0, 100, 0, 0}, 0);
    clear(c);
    c.receive({0x1f, 0xfa});
    unsigned edges = 0;
    for (unsigned i = 0; i <= 192 && edges < 5; ++i) {
        c.advance((i * 260) / 50, i * 260);
        if (i % 4 == 0) c.receive({0x1f, 0xf8});
        for (const auto& packet : readUsb(c)) {
            assert((packet[0] == (edges % 2 ? 0x08 : 0x09)) && packet[2] == 36);
            std::printf("%u ", i);
            ++edges;
        }
    }
    std::puts("");
    assert(edges == 5);
}

struct ArpEdit {
    int division = 4, swing = 0, field = 0, pulse = -1, delta = 0, input = 0;
    bool external = false;
};

void arpGrid(Byte mode, Byte octaves, Byte mutate, const std::vector<Byte>& pattern, ArpEdit edit = {})
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    button(c, Button::arp, true, 0);
    keyTap(c, edit.division);
    keyTap(c, 8 + mode);
    keyTap(c, 15 + octaves);
    if (edit.external) keyTap(c, 24);
    if (!pattern.empty()) keyTap(c, 20);
    if (mutate) keyTap(c, 22);
    button(c, Button::arp, false, 0);
    if (mutate || edit.swing || edit.pulse >= 0) {
        button(c, Button::shift, true, 0);
        press(c, Button::arp);
        button(c, Button::shift, false, 0);
        if (mutate || edit.swing) {
            const int parameter = mutate ? 6 : 4;
            turn(c, InputKind::encoder, 0, parameter);
            press(c, Button::encoder);
            turn(c, InputKind::encoder, 0, mutate ? static_cast<int>(mutate) - 50 : edit.swing);
            press(c, Button::encoder);
            turn(c, InputKind::encoder, 0, -parameter);
        }
        if (edit.pulse < 0) press(c, Button::daw);
        else if (edit.input == 0) {
            turn(c, InputKind::encoder, 0, edit.field);
            press(c, Button::encoder);
        }
    }
    if (!pattern.empty()) hostCommand(c, 0, 0x6b, pattern);
    press(c, Button::latch);
    press(c, Button::arp);
    c.input({InputKind::keyOn, 4, 91, 0, 0}, 0);
    c.input({InputKind::keyOn, 0, 90, 0, 0}, 0);
    c.input({InputKind::keyOn, 7, 92, 0, 0}, 0);
    clear(c);
    const auto emit = [&](unsigned pulse) {
        for (const auto& packet : readUsb(c)) {
            if (packet[0] != 0x09 && packet[0] != 0x08) continue;
            std::printf("%u %u %u %u\n", pulse, packet[0] == 0x09, unsigned(packet[2]), unsigned(packet[3]));
        }
    };
    if (edit.external) c.receive({0x1f, 0xfa});
    for (unsigned pulse = 0; pulse <= 240; ++pulse) {
        const unsigned tick = edit.external ? pulse * 261 : (pulse * 31250 + 119) / 120;
        c.advance(tick / 50, tick);
        if (edit.external && pulse % 4 == 0) c.receive({0x1f, 0xf8});
        emit(pulse);
        if (static_cast<int>(pulse) == edit.pulse) {
            if (edit.input == 0) turn(c, InputKind::encoder, 0, edit.delta, tick / 50);
            else if (edit.input == 1) {
                constexpr Byte knobs[] = {0, 2, 0, 3, 1, 0, 0, 0, 0, 6};
                constexpr int thresholds[] = {11, 6, 11, 11, 11, 11, 4};
                const auto knob = knobs[edit.field];
                turn(c, InputKind::knob, knob, edit.delta * thresholds[knob], tick / 50);
            } else {
                button(c, Button::arp, true, tick / 50);
                keyTap(c, edit.division + edit.delta, tick / 50);
                button(c, Button::arp, false, tick / 50);
            }
            emit(pulse);
        }
    }
}

// Exercise the physical menu paths and capture the MIDI notes for each key.
void pitchSweep(int mode, int root, bool ignore, int chordMode, int inversion)
{
    Controller c;
    c.begin(defaults(), 2);
    c.setUsb(true);
    const auto openPadMenu = [&](Byte pad) {
        button(c, Button::shift, true, 0);
        c.input({InputKind::padOn, pad, 90, 0, 0}, 0);
        c.input({InputKind::padOff, pad, 0, 0, 0}, 0);
        button(c, Button::shift, false, 0);
    };
    const auto edit = [&](int field, int delta) {
        turn(c, InputKind::encoder, 0, field);
        press(c, Button::encoder);
        turn(c, InputKind::encoder, 0, delta);
        press(c, Button::encoder);
    };

    openPadMenu(7);
    edit(0, 1);
    edit(1, root);
    edit(1, mode - 1);
    edit(1, ignore);
    press(c, Button::daw);
    if (chordMode >= 0) {
        openPadMenu(5);
        edit(0, 1);
        edit(1, chordMode);
        edit(3, inversion);
        press(c, Button::daw);
    }
    if (inversion) button(c, Button::shift, true, 0);
    clear(c);
    for (unsigned key = 0; key < Controls::keyCount; ++key) {
        c.input({InputKind::keyOn, static_cast<Byte>(key), 90, 0, 0}, 0);
        for (const auto& packet : readUsb(c)) {
            if (packet[0] == 0x09) std::printf("%02x", packet[2]);
        }
        std::puts("|");
        c.input({InputKind::keyOff, static_cast<Byte>(key), 0, 0, 0}, 0);
        clear(c);
    }
}

} // namespace

int main(int argc, char** argv)
{
    assert(argc >= 2);
    const std::string_view command = argv[1];
    if (command == "smoke") smoke();
    if (command == "host-smoke") hostSmoke();
    if (command == "host-knob-handoff") hostKnobHandoff();
    if (command == "concurrent-hosts") concurrentHosts();
    if (command == "nks-knob-negotiation") nksKnobNegotiation();
    if (command == "daw-screen-handoff") dawScreenHandoff();
    if (command == "plugin-screen-handoff") pluginScreenHandoff();
    if (command == "daw-return-title") dawReturnTitle();
    if (command == "daw-knob-overlay") dawKnobOverlay();
    if (command == "claimed-control-overlays") claimedControlOverlays();
    if (command == "panel-smoke") panelSmoke();
    if (command == "host-row-clear") hostRowClear();
    if (command == "host-mixed-rows") hostMixedRows();
    if (command == "button-lights") buttonLights();
    if (command == "transport-lights") transportLights();
    if (command == "transport-controls") transportControls();
    if (command == "startup-lights") startupLights();
    if (command == "encoder-routing") encoderRouting();
    if (command == "global-menu" && argc == 3) globalMenu(std::atoi(argv[2]));
    if (command == "local-menu" && argc == 3) localMenu(argv[2]);
    if (command == "preset-menus" && argc == 3) presetMenus(std::atoi(argv[2]));
    if (command == "local-ui") localUi();
    if (command == "knob-edit-notice" && argc == 7)
        knobEditNotice(std::atoi(argv[2]), std::atoi(argv[3]), std::atoi(argv[4]),
                       std::atoi(argv[5]), std::atoi(argv[6]));
    if (command == "preset-tempo" && argc == 3) presetTempo(std::atoi(argv[2]));
    if (command == "global-effects") globalEffects();
    if (command == "arp-knob" && argc == 6)
        arpKnob(std::atoi(argv[2]), std::atoi(argv[3]), std::atoi(argv[4]), std::atoi(argv[5]));
    if (command == "button-trace" && argc == 3) buttonTrace(std::atoi(argv[2]));
    if (command == "host-heartbeat") hostHeartbeat();
    if (command == "timing-smoke") timingSmoke();
    if (command == "pattern-smoke") patternSmoke();
    if (command == "pattern-bank") patternBankSmoke();
    if (command == "pattern-switch") patternSwitch();
    if (command == "freeze-smoke") freezeSmoke();
    if (command == "repeat-grid") {
        assert(argc == 4);
        repeatGrid(std::atoi(argv[2]), std::atoi(argv[3]));
    }
    if (command == "arp-grid") {
        assert(argc == 6);
        arpGrid(std::atoi(argv[2]), std::atoi(argv[3]), std::atoi(argv[4]), parseHex(argv[5]));
    }
    if (command == "arp-live-edit") {
        assert(argc == 10);
        arpGrid(0, 0, 0, parseHex(argv[9]), {std::atoi(argv[2]), std::atoi(argv[3]), std::atoi(argv[4]),
                std::atoi(argv[5]), std::atoi(argv[6]), std::atoi(argv[7]), std::atoi(argv[8]) != 0});
    }
    if (command == "pitch") {
        assert(argc == 7);
        pitchSweep(std::atoi(argv[2]), std::atoi(argv[3]), std::atoi(argv[4]),
            std::atoi(argv[5]), std::atoi(argv[6]));
    }
    if (command == "presets") for (const auto& p : defaults()) printBytes(p.bytes.data(), p.bytes.size());
    if (command == "velocity") {
        std::array<Byte, 1024> values;
        for (unsigned i = 0; i < values.size(); ++i) values[i] = stock_pad_velocity(i);
        printBytes(values.data(), values.size());
    }
    if (command == "dump") {
        assert(argc == 3);
        ScreenDump dump;
        dump.start(std::atoi(argv[2]), 0);
        std::array<std::uint16_t, Display::width * Display::height> frame;
        for (unsigned i = 0; i < frame.size(); ++i) {
            const auto rgb = static_cast<std::uint16_t>(i * 19 + 1);
            frame[i] = static_cast<std::uint16_t>((rgb >> 8) | (rgb << 8));
        }
        while (dump.active()) {
            const auto packet = dump.packet(frame.data());
            for (unsigned i = 0; i < Controller::midiLength(packet[0]); ++i) std::printf("%02x", packet[i + 1]);
            dump.commitPacket();
        }
        std::puts("");
    }
    if (command == "sysex") {
        assert(argc == 5);
        Controller controller;
        controller.begin(defaults(), std::atoi(argv[2]));
        controller.setUsb(true);
        controller.setSerial({'E','8','0','0','0','0','0','0','0','0','0','0','0','0','1',0,0});
        auto cable = std::atoi(argv[3]);
        sendSysex(controller, cable, parseHex(argv[4]));
        for (const auto& packet : readUsb(controller)) {
            assert((packet[0] >> 4) == cable);
            for (unsigned i = 0; i < Controller::midiLength(packet[0]); ++i) std::printf("%02x", packet[i + 1]);
        }
        std::puts("");
    }
    if (command == "panel-mode" && argc == 3) {
        Controller c;
        c.begin(defaults(), std::atoi(argv[2]));
        press(c, Button::daw);
        std::printf("%u\n", c.selected());
    }
    if (command == "session") {
        assert(argc >= 5 && argc % 2 == 1);
        Controller c;
        c.begin(defaults(), std::atoi(argv[2]));
        c.setUsb(true);
        for (int arg = 3; arg < argc; arg += 2) {
            sendSysex(c, std::atoi(argv[arg]), parseHex(argv[arg + 1]));
            const auto packets = readUsb(c);
            for (unsigned cable = 0; cable < 4; ++cable) {
                for (const auto& packet : packets) {
                    if ((packet[0] >> 4) != cable) continue;
                    for (unsigned i = 0; i < Controller::midiLength(packet[0]); ++i)
                        std::printf("%02x", packet[i + 1]);
                }
                std::putchar('|');
            }
            std::puts("");
        }
    }
}
