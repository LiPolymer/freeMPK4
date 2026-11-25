// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mpk4::stock {
namespace {

// Five column glyphs, low bit at the top. The panel uses uppercase at this size.
constexpr Byte letters[][5] = {
    {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x49,0x49,0x49,0x36}, {0x3e,0x41,0x41,0x41,0x22},
    {0x7f,0x41,0x41,0x22,0x1c}, {0x7f,0x49,0x49,0x49,0x41}, {0x7f,0x09,0x09,0x09,0x01},
    {0x3e,0x41,0x49,0x49,0x7a}, {0x7f,0x08,0x08,0x08,0x7f}, {0x41,0x41,0x7f,0x41,0x41},
    {0x20,0x40,0x41,0x3f,0x01}, {0x7f,0x08,0x14,0x22,0x41}, {0x7f,0x40,0x40,0x40,0x40},
    {0x7f,0x02,0x04,0x02,0x7f}, {0x7f,0x06,0x08,0x30,0x7f}, {0x3e,0x41,0x41,0x41,0x3e},
    {0x7f,0x09,0x09,0x09,0x06}, {0x3e,0x41,0x51,0x21,0x5e}, {0x7f,0x09,0x19,0x29,0x46},
    {0x26,0x49,0x49,0x49,0x32}, {0x01,0x01,0x7f,0x01,0x01}, {0x3f,0x40,0x40,0x40,0x3f},
    {0x1f,0x20,0x40,0x20,0x1f}, {0x3f,0x40,0x3c,0x40,0x3f}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
};
constexpr Byte digits[][5] = {
    {0x3e,0x51,0x49,0x45,0x3e}, {0,0x42,0x7f,0x40,0}, {0x62,0x51,0x49,0x49,0x46},
    {0x22,0x41,0x49,0x49,0x36}, {0x18,0x14,0x12,0x7f,0x10}, {0x27,0x45,0x45,0x45,0x39},
    {0x3e,0x49,0x49,0x49,0x32}, {0x01,0x71,0x09,0x05,0x03}, {0x36,0x49,0x49,0x49,0x36},
    {0x26,0x49,0x49,0x49,0x3e},
};
constexpr Byte other[][5] = {
    {0,0,0,0,0}, {0,0x36,0x36,0,0}, {8,8,8,8,8}, {8,8,0x3e,8,8},
    {0x14,0x7f,0x14,0x7f,0x14}, {0x20,0x10,8,4,2}, {0,0x60,0x60,0,0}, {0x02,0x01,0x59,0x09,0x06},
    {0x63,0x13,8,0x64,0x63},
};

const Byte* glyph(char c)
{
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    switch (c) {
    case ':': return other[1];
    case '-': return other[2];
    case '+': return other[3];
    case '#': return other[4];
    case '/': return other[5];
    case '.': return other[6];
    case ' ': return other[0];
    case '%': return other[8];
    default: return other[7];
    }
}

void text(Display::Canvas& canvas, int x, int y, int scale, Rgb565 colour, const char* label, int limit = 30)
{
    for (int i = 0; i < limit && label[i] && x + 5 * scale <= Display::width; ++i, x += 6 * scale) {
        const auto* pixels = glyph(label[i]);
        for (int col = 0; col < 5; ++col)
            for (int row = 0; row < 7; ++row)
                if ((pixels[col] >> row) & 1)
                    canvas.fillRect(x + col * scale, y + row * scale, scale, scale, colour);
    }
}

constexpr Rgb565 background = rgb565(7, 17, 25);
constexpr Rgb565 label = rgb565(133, 179, 196);
constexpr Rgb565 accent = rgb565(95, 231, 202);
constexpr Rgb565 foreground = rgb565(240, 250, 247);

} // namespace

void drawPanel(const View& view)
{
    Display::draw([&](Display::Canvas& canvas) {
        canvas.clear(background);
        if (view.hostParameter) {
            text(canvas, 7, 12, 1, label, view.name, 16);
            text(canvas, 7, 31, 1, accent, view.hostParameter->name.data());
            text(canvas, 7, 49, 2, foreground, view.hostParameter->value.data());
            return;
        }
        if (view.hostLines) {
            constexpr auto rowHeight = Display::height / 5;
            for (unsigned i = 0; i < view.hostLines->size(); ++i) {
                const auto& row = (*view.hostLines)[i];
                const int scale = row.font >= 2 ? 2 : 1;
                const int count = std::min<int>(std::strlen(row.text.data()), (Display::width - 4) / (6 * scale));
                const int width = count * 6 * scale;
                const int x = row.alignment == 1 ? (Display::width - width) / 2 :
                    row.alignment == 2 ? Display::width - width - 2 : 2;
                canvas.fillRect(0, i * rowHeight, Display::width, rowHeight, row.background);
                text(canvas, x, i * rowHeight + (rowHeight - 7 * scale) / 2, scale, row.foreground, row.text.data(), count);
            }
            return;
        }
        char buffer[28];
        if (view.title[0]) {
            text(canvas, 7, 6, 1, accent, view.title);
            canvas.fillRect(7, 18, 146, 1, label);
            if (view.parameter) {
                text(canvas, 7, 27, 1, label, view.parameter);
                if (view.displayValue) text(canvas, 7, 46, 2, view.editing ? accent : foreground, view.displayValue);
                else {
                    std::snprintf(buffer, sizeof buffer, "%d", view.value);
                    text(canvas, 7, 46, 2, view.editing ? accent : foreground, buffer);
                }
            } else if (view.title[0] == 'P') {
                text(canvas, 7, 35, 1, foreground, "Select a pad or knob");
            } else {
                std::snprintf(buffer, sizeof buffer, "%02d", view.slot);
                text(canvas, 7, 28, 1, label, buffer);
                text(canvas, 7, 46, 2, foreground, view.name, 16);
            }
        } else {
            std::snprintf(buffer, sizeof buffer, "%02d", view.slot);
            text(canvas, 7, 7, 1, accent, buffer);
            text(canvas, 7, 29, 2, foreground, view.name, 16);
            if (view.sustain) text(canvas, 118, 7, 1, accent, "SUST");
            canvas.fillRect(7, 56, 146, 1, label);
            if (view.external) std::snprintf(buffer, sizeof buffer, "EXT   %c   OCT %+d", 'A' + view.bank, view.octave);
            else std::snprintf(buffer, sizeof buffer, "%d BPM   %c   OCT %+d", view.tempo, 'A' + view.bank, view.octave);
            text(canvas, 7, 64, 1, label, buffer);
        }
    });
}

void updateLights(const Controller& controller)
{
    using B = Button;
    constexpr B buttons[] = {B::octaveDown, B::octaveUp, B::arp, B::latch, B::noteRepeat, B::tap,
        B::bank, B::minus, B::plus, B::shift, B::daw, B::undo, B::loop, B::play, B::record, B::overdub};
    const auto view = controller.view();
    for (const auto button : buttons) {
        const auto level = static_cast<Byte>(controller.buttonLight(button));
        if (button == B::bank || button == B::daw) {
            const bool second = button == B::bank ? view.bank != 0 : controller.selected() != 0;
            Leds::button(button, second ? 0 : level);
            Leds::button(button, second ? level : 0, true);
        } else Leds::button(button, level);
    }
    for (unsigned pad = 0; pad < Controls::padCount; ++pad) {
        const auto colour = controller.padRgb(pad);
        const unsigned r = (colour >> 16) & 255;
        const unsigned g = (colour >> 8) & 255;
        const unsigned b = colour & 255;
        const auto total = r + g + b;
        if (!total) { Leds::pad(pad, 0, 0, 0); continue; }
        const auto peak = r > g ? (r > b ? r : b) : (g > b ? g : b);
        const auto pwm = [total, peak](unsigned x) -> Byte {
            const auto value = (peak * x / total) * Leds::maxBrightness / 255;
            return static_cast<Byte>(x && !value ? 1 : value);
        };
        Leds::pad(pad, pwm(r), pwm(g), pwm(b));
    }
}

} // namespace mpk4::stock
