// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mpk4::stock {
namespace {

// Five-column glyphs, low bit at the top.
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
constexpr Byte lowercase[][5] = {
    {0x20,0x54,0x54,0x54,0x78}, {0x7f,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x28},
    {0x38,0x44,0x44,0x48,0x7f}, {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7e,0x09,0x01,0x02},
    {0x0c,0x52,0x52,0x52,0x3e}, {0x7f,0x08,0x04,0x04,0x78}, {0,0x44,0x7d,0x40,0},
    {0x20,0x40,0x44,0x3d,0}, {0x7f,0x10,0x28,0x44,0}, {0,0x41,0x7f,0x40,0},
    {0x7c,0x04,0x38,0x04,0x78}, {0x7c,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38},
    {0x7e,0x14,0x12,0x12,0x0c}, {0x0c,0x12,0x12,0x14,0x7e}, {0x7c,0x08,0x04,0x04,0x08},
    {0x48,0x54,0x54,0x54,0x24}, {0x04,0x3f,0x44,0x40,0x20}, {0x3c,0x40,0x40,0x20,0x7c},
    {0x1c,0x20,0x40,0x20,0x1c}, {0x3c,0x40,0x30,0x40,0x3c}, {0x44,0x28,0x10,0x28,0x44},
    {0x0e,0x50,0x50,0x50,0x3e}, {0x44,0x64,0x54,0x4c,0x44},
};
constexpr Byte symbols[][5] = {
    {0,0,0,0,0},              // Space
    {0,0,0x5f,0,0},           // !
    {0,0x07,0,0x07,0},        // "
    {0x14,0x7f,0x14,0x7f,0x14}, // #
    {0x24,0x2a,0x7f,0x2a,0x12}, // $
    {0x63,0x13,8,0x64,0x63}, // %
    {0x36,0x49,0x55,0x22,0x50}, // &
    {0,0,0x06,0x01,0},        // '
    {0,0x1c,0x22,0x41,0},    // (
    {0,0x41,0x22,0x1c,0},    // )
    {0x14,0x08,0x3e,0x08,0x14}, // *
    {8,8,0x3e,8,8},          // +
    {0,0x40,0x30,0,0},       // ,
    {8,8,8,8,8},             // -
    {0,0x60,0x60,0,0},       // .
    {0x20,0x10,8,4,2},       // /
};
constexpr Byte signs[][5] = {
    {0,0,0x36,0,0},           // :
    {0,0x40,0x36,0,0},       // ;
    {0x08,0x14,0x22,0x41,0}, // <
    {0x14,0x14,0x14,0x14,0x14}, // =
    {0,0x41,0x22,0x14,0x08}, // >
    {0x02,0x01,0x59,0x09,0x06}, // ?
    {0x3e,0x41,0x5d,0x55,0x1e}, // @
};
constexpr Byte brackets[][5] = {
    {0,0x7f,0x41,0x41,0},    // [
    {2,4,8,0x10,0x20},       // Backslash
    {0,0x41,0x41,0x7f,0},    // ]
    {4,2,1,2,4},             // ^
    {0x40,0x40,0x40,0x40,0x40}, // _
    {0,1,2,0,0},             // Grave accent
};
constexpr Byte braces[][5] = {
    {0x08,0x36,0x41,0x41,0}, // {
    {0,0,0x7f,0,0},           // |
    {0,0x41,0x41,0x36,0x08}, // }
    {0x10,0x08,0x18,0x10,0x08}, // ~
};

const Byte* glyph(unsigned char c)
{
    if (c < ' ' || c > '~') return symbols[0];
    if (c <= '/') return symbols[c - ' '];
    if (c <= '9') return digits[c - '0'];
    if (c <= '@') return signs[c - ':'];
    if (c <= 'Z') return letters[c - 'A'];
    if (c <= '`') return brackets[c - '['];
    if (c <= 'z') return lowercase[c - 'a'];
    return braces[c - '{'];
}

bool blankGlyph(unsigned char character)
{
    return character <= ' ' || character > '~';
}

int textWidth(const char* label, int count, int scale, bool compactSpaces)
{
    const int spaces = compactSpaces ? std::count_if(label, label + count, blankGlyph) : 0;
    return (6 * count - 3 * spaces) * scale;
}

void text(Display::Canvas& canvas, int x, int y, int scale, Rgb565 colour, const char* label, int limit = 30,
          bool compactSpaces = false)
{
    for (int i = 0; i < limit && label[i] && x < Display::width; ++i) {
        if (x + 5 * scale > 0) {
            const auto* pixels = glyph(label[i]);
            for (int col = 0; col < 5; ++col)
                for (int row = 0; row < 7; ++row)
                    if ((pixels[col] >> row) & 1)
                        canvas.fillRect(x + col * scale, y + row * scale, scale, scale, colour);
        }
        x += (compactSpaces && blankGlyph(label[i]) ? 3 : 6) * scale;
    }
}

constexpr Rgb565 background = rgb565(7, 17, 25);
constexpr Rgb565 label = rgb565(133, 179, 196);
constexpr Rgb565 accent = rgb565(95, 231, 202);
constexpr Rgb565 foreground = rgb565(240, 250, 247);
constexpr Rgb565 surface = rgb565(17, 37, 48);
constexpr Button panelButtons[] = {Button::octaveDown, Button::octaveUp, Button::arp, Button::latch,
    Button::noteRepeat, Button::tap, Button::bank, Button::minus, Button::plus, Button::shift,
    Button::daw, Button::undo, Button::loop, Button::play, Button::record, Button::overdub};

void drawLocalParameter(Display::Canvas& canvas, const LocalParameter& parameter)
{
    using Kind = LocalParameter::Kind;
    char detail[24], value[8];
    const bool knob = parameter.kind == Kind::knobAbsolute || parameter.kind == Kind::knobRelative;
    if (knob) {
        std::snprintf(detail, sizeof detail, "K%u / CC %u", unsigned(parameter.index) + 1, unsigned(parameter.number));
        if (parameter.knobName[0]) text(canvas, 7, 26, 1, foreground, parameter.knobName, 16);
    } else {
        const char* type = parameter.kind == Kind::padNote ? "Note" : parameter.kind == Kind::padCc ? "CC" : "PC";
        std::snprintf(detail, sizeof detail, "Pad %c%u / %s %u", 'A' + parameter.index / 8,
                      1u + parameter.index % 8, type, unsigned(parameter.number));
        if (parameter.kind != Kind::padProgram)
            text(canvas, 7, 26, 1, label, parameter.kind == Kind::padNote ? "Velocity" : "Value");
    }
    text(canvas, 7, 7, 1, accent, detail);
    canvas.fillRect(7, 18, 146, 1, label);
    if (parameter.kind == Kind::knobRelative) {
        text(canvas, 7, 43, 2, foreground, parameter.value >= 64 ? "-" : "+");
    } else {
        const auto number = parameter.kind == Kind::padProgram ? parameter.number : parameter.value;
        std::snprintf(value, sizeof value, "%u", unsigned(number));
        text(canvas, 7, 43, 2, foreground, value);
        if (parameter.kind != Kind::padProgram) {
            canvas.fillRect(7, 68, 146, 3, label);
            if (number) canvas.fillRect(7, 68, 146 * number / 127, 3, accent);
        }
    }
}

void drawMenuRows(Display::Canvas& canvas, const View& view)
{
    char valueBuffer[12];
    const auto valueText = [&](const char* choice, int value, const char* unit) {
        if (choice) return choice;
        std::snprintf(valueBuffer, sizeof valueBuffer, "%d%s", value, unit ? unit : "");
        return static_cast<const char*>(valueBuffer);
    };
    if (view.editing) {
        canvas.fillRect(7, 29, 146, 40, surface);
        canvas.fillRect(7, 29, 2, 40, accent);
        text(canvas, 14, 34, 1, foreground, view.parameter);
        text(canvas, 14, 49, 2, accent, valueText(view.displayValue, view.value, view.unit));
        return;
    }

    const auto row = [&](int y, const char* name, const char* value, Rgb565 colour) {
        text(canvas, 14, y + 7, 1, colour, name);
        const auto width = static_cast<int>(std::strlen(value)) * 6;
        text(canvas, 146 - width, y + 7, 1, colour, value);
    };
    const auto& neighbour = view.neighbour;
    const int selectedY = neighbour.above && neighbour.label ? 49 : 26;
    canvas.fillRect(7, selectedY, 146, 21, surface);
    canvas.fillRect(7, selectedY, 2, 21, accent);
    row(selectedY, view.parameter, valueText(view.displayValue, view.value, view.unit), foreground);
    if (neighbour.label)
        row(neighbour.above ? 26 : 49, neighbour.label,
            valueText(neighbour.choice, neighbour.value, neighbour.unit), label);
}

} // namespace

void drawPanel(const View& view)
{
    Display::draw([&](Display::Canvas& canvas) {
        const bool daw = view.slot == 1;
        const bool dawOverlay = daw && view.hostParameter;
        canvas.clear(view.hostLines && (!view.hostParameter || dawOverlay) ? 0 : background);
        if (view.hostParameter && !dawOverlay) {
            text(canvas, 7, 12, 1, label, view.name, 16);
            text(canvas, 7, 31, 1, accent, view.hostParameter->name.data());
            text(canvas, 7, 49, 2, foreground, view.hostParameter->value.data());
            return;
        }
        if (view.hostLines) {
            std::array<Byte, 5> order{};
            unsigned countRows = 0;
            for (unsigned i = 0; i < view.hostLines->size(); ++i) {
                const auto rank = (*view.hostLines)[i].paintOrder;
                if (rank) {
                    order[rank - 1] = i;
                    ++countRows;
                }
            }
            for (unsigned paint = 0; paint < countRows; ++paint) {
                const int i = order[paint];
                const auto& row = (*view.hostLines)[i];
                if (!row.visible) continue;
                const int scale = row.scale();
                const auto count = static_cast<int>(std::strlen(row.text.data()));
                const int width = textWidth(row.text.data(), count, scale, daw);
                const auto elapsed = view.now - row.updatedAt;
                int x = 2;
                if (width > Display::width) {
                    // Pause at the start, then move one pixel per 100 ms.
                    const unsigned cycle = 1500u + 100u * (width - 120);
                    const unsigned phase = elapsed % cycle;
                    x = phase >= 1500 ? -static_cast<int>((phase - 1500) / 100 + 1) : 0;
                } else if (row.alignment == 1) x = (Display::width - width) / 2;
                else if (row.alignment == 2) x = Display::width - width - 2;
                canvas.fillRect(0, i * row.height(), Display::width, row.height(), row.background);
                text(canvas, x, row.textTop(i), scale, row.foreground, row.text.data(), count, daw);
            }
        } else if (view.localParameter) {
            drawLocalParameter(canvas, *view.localParameter);
        } else if (view.title[0]) {
            char buffer[28];
            const char* title = view.title;
            if (view.screen == Screen::pad) {
                std::snprintf(buffer, sizeof buffer, "Pad Edit / %c%d", 'A' + view.editorTarget / 8,
                              1 + view.editorTarget % 8);
                title = buffer;
            } else if (view.screen == Screen::knob) {
                std::snprintf(buffer, sizeof buffer, "Knob Edit / K%d", view.editorTarget + 1);
                title = buffer;
            }
            text(canvas, 7, 6, 1, accent, title);
            canvas.fillRect(7, 18, 146, 1, label);
            if (view.parameter) {
                drawMenuRows(canvas, view);
            } else if (view.screen == Screen::load || view.screen == Screen::save) {
                std::snprintf(buffer, sizeof buffer, "%02d", view.slot);
                text(canvas, 7, 27, 1, label, buffer);
                const auto length = std::find(view.name, view.name + 16, '\0') - view.name;
                text(canvas, 7, 41, length <= 12 ? 2 : 1, foreground, view.name, 16);
                text(canvas, 7, 64, 1, label, view.message);
            } else if (view.message) {
                text(canvas, 7, 36, 1, foreground, view.message);
            }
        } else {
            char buffer[28];
            std::snprintf(buffer, sizeof buffer, "%02d", view.slot);
            canvas.fillRect(7, 5, 25, 14, surface);
            text(canvas, 14, 8, 1, accent, buffer);
            const auto length = std::find(view.name, view.name + 16, '\0') - view.name;
            text(canvas, 7, 30, length <= 12 ? 2 : 1, foreground, view.name, 16);
            canvas.fillRect(7, 57, 146, 15, surface);
            if (view.external) std::snprintf(buffer, sizeof buffer, "BPM  EXT");
            else std::snprintf(buffer, sizeof buffer, "BPM  %d", view.tempo);
            const auto width = static_cast<int>(std::strlen(buffer)) * 6;
            text(canvas, 147 - width, 61, 1, label, buffer);
        }
        if (dawOverlay) {
            // DAW's parameter layer replaces rows 1 and 2 of the large host display.
            constexpr int rowHeight = 24, scale = 2;
            canvas.fillRect(0, rowHeight, Display::width, 2 * rowHeight, 0);
            const char* lines[] = {view.hostParameter->name.data(), view.hostParameter->value.data()};
            for (int i = 0; i < 2; ++i) {
                const auto count = static_cast<int>(std::strlen(lines[i]));
                const int width = textWidth(lines[i], count, scale, true);
                const int y = (i + 1) * rowHeight + (rowHeight - 7 * scale) / 2;
                text(canvas, (Display::width - width) / 2, y, scale, 0xffff, lines[i], count, true);
            }
        }
    });
}

void initializeLights()
{
    constexpr Byte idle = Leds::maxBrightness / 16;
    for (const auto button : panelButtons) Leds::button(button, idle);
}

void updateLights(const Controller& controller)
{
    for (const auto button : panelButtons) {
        Leds::button(button, static_cast<Byte>(controller.buttonLight(button)));
        if (button == Button::bank || button == Button::daw)
            Leds::button(button, static_cast<Byte>(controller.buttonLight(button, true)), true);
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
