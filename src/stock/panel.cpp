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
constexpr Rgb565 titleBand = rgb565(23, 68, 78);
constexpr Rgb565 slotBadge = rgb565(46, 103, 108);
constexpr Rgb565 menuPaper = rgb565(220, 235, 233);
constexpr Rgb565 menuInk = rgb565(26, 52, 58);
constexpr Rgb565 menuRule = rgb565(155, 186, 186);
constexpr Rgb565 menuFocus = rgb565(30, 93, 99);
constexpr int rowHeight = 24;
constexpr Button panelButtons[] = {Button::octaveDown, Button::octaveUp, Button::arp, Button::latch,
    Button::noteRepeat, Button::tap, Button::bank, Button::minus, Button::plus, Button::shift,
    Button::daw, Button::undo, Button::loop, Button::play, Button::record, Button::overdub};

void centeredRow(Display::Canvas& canvas, int y, Rgb565 colour, const char* line)
{
    const int count = std::strlen(line);
    const int scale = textWidth(line, count, 2, true) <= Display::width - 12 ? 2 : 1;
    const int width = textWidth(line, count, scale, true) - scale;
    text(canvas, (Display::width - width) / 2, y + (rowHeight - 7 * scale) / 2, scale,
         colour, line, count, true);
}

void leftAlignedRow(Display::Canvas& canvas, int y, Rgb565 colour, const char* line, int count)
{
    const int scale = textWidth(line, count, 2, true) <= Display::width - 12 ? 2 : 1;
    text(canvas, 7, y + (rowHeight - 7 * scale) / 2, scale, colour, line, count, true);
}

int nameLength(const char* name)
{
    const char* end = std::find(name, name + 16, '\0');
    while (end != name && end[-1] == ' ') --end;
    return end - name;
}

void drawPresetBand(Display::Canvas& canvas, int y, const View& view)
{
    constexpr int nameLeft = 44, nameRight = Display::width - 6, scale = 2;
    const int count = nameLength(view.name);
    const int width = textWidth(view.name, count, scale, true) - scale;
    const int overflow = std::max(0, width - (nameRight - nameLeft));
    unsigned offset = 0;
    if (overflow) {
        constexpr unsigned pause = 1500, step = 100;
        const auto elapsed = (view.now - view.presetTitleAt) % (2 * pause + overflow * step);
        if (elapsed >= pause) offset = std::min<unsigned>((elapsed - pause) / step + 1, overflow);
    }

    canvas.fillRect(0, y, Display::width, rowHeight, titleBand);
    text(canvas, nameLeft - static_cast<int>(offset), y + 5, scale, foreground, view.name, count, true);
    // Cover the marquee margins before drawing the fixed slot badge.
    canvas.fillRect(0, y, nameLeft, rowHeight, titleBand);
    canvas.fillRect(nameRight, y, Display::width - nameRight, rowHeight, titleBand);
    char slot[12];
    std::snprintf(slot, sizeof slot, "%02d", view.slot);
    canvas.fillRect(6, y + 4, 31, 16, slotBadge);
    text(canvas, 10, y + 5, scale, foreground, slot);
}

void drawHome(Display::Canvas& canvas, const View& view)
{
    drawPresetBand(canvas, 0, view);
    char tempo[20];
    if (view.external) std::snprintf(tempo, sizeof tempo, "BPM  EXT");
    else std::snprintf(tempo, sizeof tempo, "BPM  %d", view.tempo);
    const int count = std::strlen(tempo);
    constexpr int scale = 2;
    const int width = textWidth(tempo, count, scale, true) - scale;
    text(canvas, Display::width - 6 - width, rowHeight + 5, scale, label, tempo, count, true);
}

void drawLocalParameter(Display::Canvas& canvas, const View& view)
{
    using Kind = LocalParameter::Kind;
    const auto& parameter = *view.localParameter;
    const bool knob = parameter.kind == Kind::knobAbsolute || parameter.kind == Kind::knobRelative;
    char control[16], value[8];
    const char* name = control;
    int count = 0;
    if (knob) {
        if (parameter.knobName && parameter.knobName[0]) {
            name = parameter.knobName;
            count = nameLength(name);
        }
        if (!count) {
            name = control;
            count = std::snprintf(control, sizeof control, "Knob %u", 1u + parameter.index);
        }
    } else {
        count = std::snprintf(control, sizeof control, "Pad %c%u", 'A' + parameter.index / 8,
                              1u + parameter.index % 8);
    }
    drawPresetBand(canvas, 0, view);
    leftAlignedRow(canvas, rowHeight, label, name, count);
    constexpr int valueY = 2 * rowHeight + 5;
    if (parameter.kind == Kind::knobRelative) {
        text(canvas, 7, valueY, 2, foreground, parameter.value >= 64 ? "DEC" : "INC");
    } else if (parameter.kind == Kind::padProgram) {
        text(canvas, 7, valueY, 2, foreground, "---");
    } else {
        std::snprintf(value, sizeof value, "%03u", unsigned(parameter.value));
        text(canvas, 7, valueY, 2, foreground, value);
        constexpr int barX = 81, barWidth = Display::width - 7 - barX;
        canvas.fillRect(barX, valueY + 3, barWidth, 8, titleBand);
        canvas.fillRect(barX, valueY + 3, barWidth * parameter.value / 127, 8, accent);
    }
}

void drawPluginParameter(Display::Canvas& canvas, const View& view)
{
    const auto& parameter = *view.hostParameter;
    canvas.fillRect(0, 0, Display::width, rowHeight, titleBand);
    leftAlignedRow(canvas, 0, foreground, view.name, nameLength(view.name));
    leftAlignedRow(canvas, rowHeight, label, parameter.name.data(), std::strlen(parameter.name.data()));
    leftAlignedRow(canvas, 2 * rowHeight, foreground, parameter.value.data(), std::strlen(parameter.value.data()));
}

void drawMenuRows(Display::Canvas& canvas, const View& view)
{
    constexpr int split = 91, valueX = split + 4, railX = 155;
    canvas.fillRect(0, rowHeight, Display::width, Display::height - rowHeight, menuPaper);
    canvas.fillRect(split, rowHeight + 2, 1, 2 * rowHeight - 4, menuRule);
    canvas.fillRect(6, 2 * rowHeight, railX - 9, 1, menuRule);
    const auto row = [&](int y, const char* name, const char* choice, int value, const char* unit, bool active) {
        char buffer[16];
        if (!choice) {
            std::snprintf(buffer, sizeof buffer, "%d%s", value, unit ? unit : "");
            choice = buffer;
        }
        const bool labelFocus = active && !view.editing;
        const bool valueFocus = active && view.editing;
        if (labelFocus) {
            canvas.fillRect(2, y + 2, split - 3, rowHeight - 3, menuFocus);
            canvas.fillRect(2, y + 2, 2, rowHeight - 3, accent);
        } else if (valueFocus) {
            canvas.fillRect(split + 2, y + 2, railX - split - 4, rowHeight - 3, menuFocus);
            canvas.fillRect(split + 2, y + 2, 2, rowHeight - 3, accent);
        }
        const int nameCount = std::strlen(name);
        const int nameScale = textWidth(name, nameCount, 2, true) <= split - 7 ? 2 : 1;
        const int nameWidth = textWidth(name, nameCount, nameScale, true) - nameScale;
        text(canvas, split - 5 - nameWidth, y + (rowHeight - 7 * nameScale) / 2,
             nameScale, labelFocus ? foreground : menuInk, name, nameCount, true);
        const int valueCount = std::strlen(choice);
        const int valueScale = textWidth(choice, valueCount, 2, true) - 2 <= railX - valueX - 2 ? 2 : 1;
        text(canvas, valueX, y + (rowHeight - 7 * valueScale) / 2,
             valueScale, valueFocus ? foreground : menuInk, choice, valueCount, true);
    };
    const auto& neighbour = view.neighbour;
    const int top = rowHeight, bottom = 2 * rowHeight;
    const bool selectedBelow = neighbour.above && neighbour.label;
    row(selectedBelow ? bottom : top, view.parameter, view.displayValue, view.value, view.unit, true);
    if (neighbour.label)
        row(selectedBelow ? top : bottom, neighbour.label, neighbour.choice, neighbour.value, neighbour.unit, false);

    const int railHeight = 2 * rowHeight - 3;
    canvas.fillRect(railX, top + 2, 3, railHeight, menuRule);
    const auto markerTop = railHeight * view.menuField / view.menuFieldCount;
    const auto markerBottom = railHeight * (view.menuField + 1) / view.menuFieldCount;
    canvas.fillRect(railX, top + 2 + markerTop, 3, markerBottom - markerTop, menuFocus);
}

void drawLocalMenu(Display::Canvas& canvas, const View& view)
{
    if (view.screen == Screen::program) {
        centeredRow(canvas, 0, accent, "Move");
        centeredRow(canvas, rowHeight, foreground, "a pad or knob");
        centeredRow(canvas, 2 * rowHeight, foreground, "to edit");
        return;
    }
    if (view.screen == Screen::load || view.screen == Screen::save) {
        const bool loading = view.screen == Screen::load;
        drawPresetBand(canvas, loading ? 0 : rowHeight, view);
        centeredRow(canvas, loading ? rowHeight : 0, foreground, view.title);
        centeredRow(canvas, 2 * rowHeight, label, view.message);
        return;
    }

    char buffer[24];
    const char* title = view.title;
    if (view.screen == Screen::pad) {
        std::snprintf(buffer, sizeof buffer, "Pad Edit %c%u", 'A' + view.editorTarget / 8,
                      1u + view.editorTarget % 8);
        title = buffer;
    } else if (view.screen == Screen::knob) {
        std::snprintf(buffer, sizeof buffer, "Knob Edit K%u", 1u + view.editorTarget);
        title = buffer;
    }
    canvas.fillRect(0, 0, Display::width, rowHeight, titleBand);
    centeredRow(canvas, 0, foreground, title);
    if (view.menuFieldCount) drawMenuRows(canvas, view);
    else if (view.message) centeredRow(canvas, rowHeight, foreground, view.message);
}

} // namespace

void drawPanel(const View& view)
{
    Display::draw([&](Display::Canvas& canvas) {
        const bool daw = view.slot == 1;
        const bool dawOverlay = daw && view.hostParameter;
        canvas.clear(view.hostLines && (!view.hostParameter || dawOverlay) ? 0 : background);
        if (view.hostParameter && !dawOverlay) {
            drawPluginParameter(canvas, view);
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
            drawLocalParameter(canvas, view);
        } else if (view.title[0]) {
            drawLocalMenu(canvas, view);
        } else {
            drawHome(canvas, view);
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
