// SPDX-License-Identifier: GPL-3.0-or-later
#include "program.hpp"

#include <algorithm>
#include <cstring>

namespace mpk4::stock {

Pad Program::pad(unsigned index) const
{
    const auto* p = bytes.data() + padOffset(index);
    return {p[0], p[1], p[2], p[padOffColourOffset], p[padOnColourOffset]};
}

Knob Program::knob(unsigned index) const
{
    const auto* p = bytes.data() + knobOffset(index);
    return {p[0], std::min(p[1], p[2]), std::max(p[1], p[2]), p[3] != 0};
}

bool Program::valid() const
{
    return std::all_of(bytes.begin(), bytes.end(), [](auto v) { return v < 128; });
}

Program factoryProgram(unsigned index)
{
    if (index >= programCount) return {};
    Program result;
    auto& p = result.bytes;
    if (index == 0) {
        std::memcpy(p.data(), "DAW", 3);
    } else if (index == 1) {
        std::memcpy(p.data(), "PLUGIN", 6);
    } else if (index == 15) {
        std::memcpy(p.data(), "NKS", 3);
    } else {
        std::memcpy(p.data(), "USER", 4);
        const auto number = index - 1;
        if (number >= 10) p[4] = '1';
        p[number >= 10 ? 5 : 4] = '0' + number % 10;
    }

    constexpr std::uint8_t defaults[] = {0, 9, 0, 120, 3, 2, 0, 0, 0, 0, 127, 0, 1};
    std::copy(std::begin(defaults), std::end(defaults), p.begin() + 0x10);
    p[0x18] = index < 2;
    constexpr std::uint8_t off[] = {33, 41, 5, 96};
    constexpr std::uint8_t on[] = {5, 12, 90, 45};
    const unsigned colourSet = index < 2 ? index : index == 15 ? 3 : 2;
    for (unsigned pad = 0; pad < 16; ++pad) {
        const auto at = Program::padOffset(pad);
        p[at] = 36 + pad;
        p[at + 1] = 32 + pad;
        p[at + 2] = pad;
        p[at + Program::padOnColourOffset] = on[colourSet];
        p[at + Program::padOffColourOffset] = off[colourSet];
    }
    for (unsigned knob = 0; knob < 8; ++knob) {
        const auto at = Program::knobOffset(knob);
        p[at] = 24 + knob;
        p[at + 2] = 127;
        p[at + 3] = index == 0;
        std::memcpy(p.data() + at + 4, "KNOB", 4);
        p[at + 8] = '1' + knob;
    }
    constexpr std::uint8_t routes[][6] = {
        {0, 0, 1, 0, 1, 0}, {1, 1, 2, 1, 1, 1}, {3, 3, 0, 0, 0, 0}, {2, 2, 3, 2, 1, 2},
    };
    std::copy(std::begin(routes[colourSet]), std::end(routes[colourSet]), p.begin() + 0x10d);
    return result;
}

} // namespace mpk4::stock
