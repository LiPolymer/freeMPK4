// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>

namespace mpk4::stock {

constexpr unsigned programCount = 16;
constexpr unsigned programSize = 275;

struct Pad {
    int note, cc, program, offColour, onColour;
};

struct Knob {
    int cc, low, high;
    std::uint8_t mode;
};

struct Program {
    std::array<std::uint8_t, programSize> bytes{};

    const char* name() const { return reinterpret_cast<const char*>(bytes.data()); }
    static constexpr unsigned padOffset(unsigned index) { return 0x1d + 5 * index; }
    static constexpr unsigned padOnColourOffset = 3;
    static constexpr unsigned padOffColourOffset = 4;
    static constexpr unsigned knobOffset(unsigned index) { return 0x6d + 20 * index; }

    Pad pad(unsigned index) const;
    Knob knob(unsigned index) const;
    bool valid() const;
};

Program factoryProgram(unsigned index);

} // namespace mpk4::stock
