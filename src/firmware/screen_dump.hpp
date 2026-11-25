// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mpk4/bsp.hpp"

#include <algorithm>

namespace mpk4::stock {

class ScreenDump {
public:
    void start(int request, std::uint8_t device)
    {
        cable_ = static_cast<std::uint8_t>(request >> 8);
        command_ = static_cast<std::uint8_t>(request);
        device_ = device;
        row_ = offset_ = 0;
        active_ = true;
    }

    void cancel() { active_ = false; }
    bool active() const { return active_; }
    bool atBoundary() const { return offset_ == 0; }

    // The framebuffer is held stable until all three messages have been queued.
    UsbMidiPacket packet(const std::uint16_t* words) const
    {
        const auto left = totalSize() - offset_;
        auto packet = usb_midi::sysexFragment(cable_, left);
        for (unsigned i = 0; i < 3 && i < left; ++i)
            packet[i + 1] = byteAt(offset_ + i, words);
        return packet;
    }

    void commitPacket()
    {
        offset_ += 3;
        if (offset_ >= totalSize()) {
            offset_ = 0;
            row_ += rows();
            active_ = row_ < Display::height;
        }
    }

private:
    unsigned rows() const { return std::min(30u, Display::height - row_); }
    unsigned pixelSize() const { return Display::width * rows() * 3; }
    unsigned totalSize() const { return pixelSize() + 16; }

    std::uint8_t byteAt(unsigned offset, const std::uint16_t* words) const
    {
        const auto payloadLength = pixelSize() + 8;
        constexpr auto width = Display::width;
        const std::uint8_t header[] = {0xf0, 0x47, device_, 0x5d, command_,
            static_cast<std::uint8_t>(payloadLength >> 7), static_cast<std::uint8_t>(payloadLength & 127),
            0, 0, static_cast<std::uint8_t>(row_ >> 7), static_cast<std::uint8_t>(row_ & 127),
            width >> 7, width & 127, static_cast<std::uint8_t>(rows() >> 7), static_cast<std::uint8_t>(rows() & 127)};
        if (offset < sizeof header) return header[offset];
        if (offset + 1 == totalSize()) return 0xf7;
        const auto index = offset - sizeof header;
        const auto pixel = words[row_ * width + index / 3];
        const auto colour = static_cast<std::uint16_t>((pixel >> 8) | (pixel << 8));
        switch (index % 3) {
        case 0: return static_cast<std::uint8_t>(colour >> 11);
        case 1: return static_cast<std::uint8_t>((colour >> 5) & 63);
        default: return static_cast<std::uint8_t>(colour & 31);
        }
    }

    unsigned row_ = 0, offset_ = 0;
    std::uint8_t cable_ = 0, command_ = 0, device_ = 0;
    bool active_ = false;
};

} // namespace mpk4::stock
