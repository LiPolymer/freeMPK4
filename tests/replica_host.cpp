// SPDX-License-Identifier: GPL-3.0-or-later
#include "controller.hpp"
#include "pad_velocity.h"
#include "screen_dump.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

using namespace mpk4;
using namespace mpk4::stock;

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
    const auto pad = readUsb(c);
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

} // namespace

int main(int argc, char** argv)
{
    assert(argc >= 2);
    const std::string_view command = argv[1];
    if (command == "smoke") smoke();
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
        const std::string_view hex = argv[4];
        std::vector<Byte> bytes(hex.size() / 2);
        for (unsigned i = 0; i < bytes.size(); ++i) {
            const char digits[] = {hex[2 * i], hex[2 * i + 1], 0};
            bytes[i] = static_cast<Byte>(std::strtoul(digits, nullptr, 16));
        }
        auto cable = std::atoi(argv[3]);
        sendSysex(controller, cable, bytes);
        for (const auto& packet : readUsb(controller)) {
            assert((packet[0] >> 4) == cable);
            for (unsigned i = 0; i < Controller::midiLength(packet[0]); ++i) std::printf("%02x", packet[i + 1]);
        }
        std::puts("");
    }
}
