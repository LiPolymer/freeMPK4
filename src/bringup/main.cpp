// SPDX-License-Identifier: MIT
#include "mpk4/bsp.hpp"

namespace {

using namespace mpk4;

constexpr std::uint8_t lowestNote = 48;
std::array<std::uint8_t, Controls::keyCount> keyVelocity{};
std::uint32_t usbNotes;
std::uint32_t dinNotes;

using MidiBytes = std::array<std::uint8_t, 3>;

template<class Send>
void syncKeys(std::uint32_t& sounding, Send&& send)
{
    // Release old notes first. A full queue is retried on the next pass.
    for (unsigned key = 0; key < Controls::keyCount; ++key) {
        const auto bit = std::uint32_t{1} << key;
        if ((sounding & bit) && !Controls::keyDown(key)) {
            if (!send(MidiBytes{0x80, static_cast<std::uint8_t>(lowestNote + key), 0})) return;
            sounding &= ~bit;
        }
    }
    for (unsigned key = 0; key < Controls::keyCount; ++key) {
        const auto bit = std::uint32_t{1} << key;
        if (!(sounding & bit) && Controls::keyDown(key)) {
            const auto velocity = keyVelocity[key] ? keyVelocity[key] : std::uint8_t{64};
            if (!send(MidiBytes{0x90, static_cast<std::uint8_t>(lowestNote + key), velocity})) return;
            sounding |= bit;
        }
    }
}

void render(const bool crystal, const bool usb)
{
    Display::draw([&](Display::Canvas& screen) {
        screen.clear(rgb565(12, 18, 29));
        screen.fillRect(0, 0, Display::width, 6,
                        usb ? rgb565(70, 210, 130) : rgb565(210, 135, 60));
        screen.fillRect(0, 8, Display::width, 2,
                        crystal ? rgb565(52, 90, 130) : rgb565(210, 45, 45));
        for (unsigned pad = 0; pad < Controls::padCount; ++pad) {
            screen.fillRect(2 + static_cast<int>(pad) * 20, 18, 16, 24,
                            Controls::padDown(pad) ? rgb565(160, 110, 255) : rgb565(45, 45, 70));
        }
        for (unsigned key = 0; key < Controls::keyCount; ++key) {
            screen.fillRect(5 + static_cast<int>(key) * 6, 50, 5, 24,
                            Controls::keyDown(key) ? rgb565(110, 180, 255) : rgb565(75, 85, 100));
        }
    });
}

} // namespace

int main()
{
    const bool crystal = mpk4::Board::begin();
    mpk4::Board::enableWatchdog();
    auto nextFrame = mpk4::Board::millis();

    for (;;) {
        mpk4::Board::poll();
        mpk4::UsbMidiPacket packet{};
        while (mpk4::UsbMidi::read(packet)) { } // Handles the updater's reset request.

        mpk4::InputEvent event{};
        while (mpk4::Controls::read(event)) {
            if (event.kind == mpk4::InputKind::keyOn) keyVelocity[event.index] = event.value;
        }
        for (unsigned pad = 0; pad < mpk4::Controls::padCount; ++pad) {
            const bool held = mpk4::Controls::padDown(pad);
            mpk4::Leds::pad(pad, held ? 18 : 0, 0, held ? 26 : 0);
        }
        mpk4::Leds::button(mpk4::Button::shift, mpk4::Controls::buttonDown(mpk4::Button::shift) ? 20 : 0);

        const bool usb = mpk4::UsbMidi::ready();
        if (usb) {
            syncKeys(usbNotes, [](const MidiBytes& bytes) {
                return mpk4::UsbMidi::write(
                    {static_cast<std::uint8_t>(bytes[0] >> 4), bytes[0], bytes[1], bytes[2]});
            });
        } else {
            usbNotes = 0;
        }
        syncKeys(dinNotes, [](const MidiBytes& bytes) {
            return mpk4::DinMidi::write(bytes.data(), bytes.size());
        });

        const auto now = mpk4::Board::millis();
        if (static_cast<std::int32_t>(now - nextFrame) >= 0 && !mpk4::Display::busy()) {
            render(crystal, usb);
            nextFrame = now + 33;
        }
    }
}
