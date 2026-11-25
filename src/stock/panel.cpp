// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mpk4::stock {
namespace {

const panelFont::Glyph& glyph(unsigned char character)
{
    return panelFont::ascii[character >= ' ' && character <= '~' ? character - ' ' : 0];
}

int glyphAdvance(unsigned char character, const panelFont::Glyph& bitmap, bool compactSpaces)
{
    const bool blank = character <= ' ' || character > '~';
    return compactSpaces && blank ? (bitmap.advance + 1) / 2 : bitmap.advance;
}

int textWidth(const char* line, int count, int scale, bool compactSpaces)
{
    int width = 0;
    for (int i = 0; i < count; ++i)
        width += glyphAdvance(line[i], glyph(line[i]), compactSpaces);
    return width * scale;
}

void text(Display::Canvas& canvas, int x, int y, int scale, Rgb565 colour, const char* line, int limit = 30,
          bool compactSpaces = false)
{
    for (int i = 0; i < limit && line[i] && x < Display::width; ++i) {
        const auto& bitmap = glyph(line[i]);
        if (x + (bitmap.x + bitmap.width) * scale > 0) {
            for (int row = 0; row < bitmap.height; ++row) {
                const auto pixels = panelFont::bitmaps[bitmap.offset + row];
                for (int column = 0; column < bitmap.width; ++column) {
                    if (pixels & (0x80 >> column))
                        canvas.fillRect(x + (bitmap.x + column) * scale, y + (bitmap.y + row) * scale,
                                        scale, scale, colour);
                }
            }
        }
        x += glyphAdvance(line[i], bitmap, compactSpaces) * scale;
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
    const int width = textWidth(line, count, scale, true);
    text(canvas, (Display::width - width) / 2, y + (rowHeight - panelFont::height * scale) / 2, scale,
         colour, line, count, true);
}

void leftAlignedRow(Display::Canvas& canvas, int y, Rgb565 colour, const char* line, int count)
{
    const int scale = textWidth(line, count, 2, true) <= Display::width - 12 ? 2 : 1;
    text(canvas, 7, y + (rowHeight - panelFont::height * scale) / 2, scale, colour, line, count, true);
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
    const int width = textWidth(view.name, count, scale, true);
    const int overflow = std::max(0, width - (nameRight - nameLeft));
    unsigned offset = 0;
    if (overflow) {
        constexpr unsigned pause = 1500, step = 100;
        const auto elapsed = (view.now - view.presetTitleAt) % (2 * pause + overflow * step);
        if (elapsed >= pause) offset = std::min<unsigned>((elapsed - pause) / step + 1, overflow);
    }

    const int top = y + (rowHeight - panelFont::height * scale) / 2;
    canvas.fillRect(0, y, Display::width, rowHeight, titleBand);
    text(canvas, nameLeft - static_cast<int>(offset), top, scale, foreground, view.name, count, true);
    // Cover the marquee margins before drawing the fixed slot badge.
    canvas.fillRect(0, y, nameLeft, rowHeight, titleBand);
    canvas.fillRect(nameRight, y, Display::width - nameRight, rowHeight, titleBand);
    char slot[12];
    std::snprintf(slot, sizeof slot, "%02d", view.slot);
    canvas.fillRect(6, y + 4, 31, 16, slotBadge);
    const int slotWidth = textWidth(slot, 2, scale, false);
    text(canvas, 6 + (31 - slotWidth) / 2, top, scale, foreground, slot);
}

void drawHome(Display::Canvas& canvas, const View& view)
{
    drawPresetBand(canvas, 0, view);
    char tempo[20];
    if (view.external) std::snprintf(tempo, sizeof tempo, "BPM  EXT");
    else std::snprintf(tempo, sizeof tempo, "BPM  %d", view.tempo);
    const int count = std::strlen(tempo);
    constexpr int scale = 2;
    const int width = textWidth(tempo, count, scale, true);
    text(canvas, Display::width - 6 - width, rowHeight + (rowHeight - panelFont::height * scale) / 2, scale, label, tempo, count, true);
}

void drawLocalParameter(Display::Canvas& canvas, const View& view)
{
    using Kind = LocalParameter::Kind;
    const auto& parameter = *view.localParameter;
    const bool knob = parameter.kind == Kind::knobAbsolute || parameter.kind == Kind::knobRelative;
    const bool pitch = parameter.kind == Kind::pitch;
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
    } else if (pitch || parameter.kind == Kind::modulation) {
        name = pitch ? "PITCH" : "Modulation";
        count = std::strlen(name);
    } else count = std::snprintf(control, sizeof control, "PAD-%u", 1u + parameter.index);
    drawPresetBand(canvas, 0, view);
    leftAlignedRow(canvas, rowHeight, label, name, count);
    constexpr int valueY = 2 * rowHeight + (rowHeight - panelFont::height * 2) / 2;
    if (parameter.kind == Kind::knobRelative) {
        text(canvas, 7, valueY, 2, foreground, parameter.value >= 64 ? "DEC" : "INC");
    } else if (parameter.kind == Kind::padProgram) {
        text(canvas, 7, valueY, 2, foreground, "---");
    } else {
        std::snprintf(value, sizeof value, "%0*u", pitch ? 5 : 3, unsigned(parameter.value));
        text(canvas, 7, valueY, 2, foreground, value);
        constexpr int barX = 81, barY = 2 * rowHeight + 8, barWidth = Display::width - 7 - barX;
        canvas.fillRect(barX, barY, barWidth, 8, titleBand);
        if (pitch) {
            constexpr int center = barX + barWidth / 2;
            const int bend = static_cast<int>(parameter.value) - 8192;
            const int length = bend * (barWidth / 2) / (bend < 0 ? 8192 : 8191);
            canvas.fillRect(center + std::min(0, length), barY, std::abs(length), 8, accent);
            canvas.fillRect(center, barY, 1, 8, label);
        } else canvas.fillRect(barX, barY, barWidth * parameter.value / 127, 8, accent);
    }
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
        const int nameWidth = textWidth(name, nameCount, nameScale, true);
        text(canvas, split - 5 - nameWidth, y + (rowHeight - panelFont::height * nameScale) / 2,
             nameScale, labelFocus ? foreground : menuInk, name, nameCount, true);
        const int valueCount = std::strlen(choice);
        const int valueScale = textWidth(choice, valueCount, 2, true) <= railX - valueX - 1 ? 2 : 1;
        text(canvas, valueX, y + (rowHeight - panelFont::height * valueScale) / 2,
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
        canvas.clear(view.hostLines ? 0 : background);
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
        if (view.hostParameter) {
            // DAW's parameter layer replaces rows 1 and 2 of the large host display.
            constexpr int rowHeight = 24, scale = 2;
            canvas.fillRect(0, rowHeight, Display::width, 2 * rowHeight, 0);
            const char* lines[] = {view.hostParameter->name.data(), view.hostParameter->value.data()};
            for (int i = 0; i < 2; ++i) {
                const auto count = static_cast<int>(std::strlen(lines[i]));
                const int width = textWidth(lines[i], count, scale, true);
                const int y = (i + 1) * rowHeight + (rowHeight - panelFont::height * scale) / 2;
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
