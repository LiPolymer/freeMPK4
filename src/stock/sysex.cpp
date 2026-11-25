// SPDX-License-Identifier: GPL-3.0-or-later
#include "controller.hpp"
#include "palette.hpp"

#include <algorithm>

#ifndef FW_VERSION_BCD
#define FW_VERSION_BCD 0x0143
#endif

namespace mpk4::stock {
namespace {

constexpr Byte midiStart = 0xf0;
constexpr Byte midiEnd = 0xf7;
constexpr unsigned dinCable = 4;
constexpr unsigned dawProfile = 1;
constexpr unsigned nksCable = 3;
constexpr unsigned profileForCable[] = {0, dawProfile, 0, 2};
constexpr unsigned programForProfile[] = {1, 0, 15};

bool isEnd(unsigned cin) { return cin >= 5 && cin <= 7; }

std::uint32_t rgb(const Byte* p)
{
    const auto component = [](const Byte* q) { return ((q[0] & 1u) << 7) | q[1]; };
    return component(p) << 16 | component(p + 2) << 8 | component(p + 4);
}

Rgb565 packed565(const Byte* p)
{
    return ((p[0] & 31) << 11) | ((p[1] & 63) << 5) | (p[2] & 31);
}

template<std::size_t N>
void replaceHostText(std::array<char, N>& text, const Byte* data, unsigned size)
{
    const auto* end = data + std::min<std::size_t>(size, N - 1);
    end = std::find(data, end, 0);
    text.fill(0);
    if (std::any_of(data, end, [](Byte ch) { return ch > ' ' && ch <= '~'; }))
        std::copy(data, end, text.begin());
}

} // namespace

void Controller::receive(const UsbMidiPacket& packet)
{
    const unsigned cable = packet[0] >> 4;
    const unsigned cin = packet[0] & 15;
    const auto length = midiLength(cin);
    if (!length || cable >= UsbMidi::hostToDeviceCables) return;
    if (cable == dinCable || (cable == 0 && !globals_.din)) {
        auto out = packet;
        out[0] = static_cast<Byte>((dinCable << 4) | cin);
        din_.push(out);
    }
    if (cable == dinCable) return;

    if (cin == 0x0f) {
        externalClock(packet[1]);
        return;
    }
    if (cin == 3 && packet[1] == 0xf2) {
        externalClock(0xf2, ((packet[3] & 127) << 7) | (packet[2] & 127));
        return;
    }

    auto& message = incoming_[cable];
    if (cin == 4 || isEnd(cin)) {
        for (unsigned i = 1; i <= length; ++i) {
            const auto value = packet[i];
            if (value == midiStart) {
                message.size = 1;
                message.data[0] = value;
            } else if (value == midiEnd && message.size) {
                if (isEnd(cin) && i == length) sysexCommand(cable, message.data.data(), message.size);
                message.size = 0;
            } else if (message.size && value < 128 && message.size < message.data.size()) {
                message.data[message.size++] = value;
            } else {
                message.size = 0;
            }
        }
        return;
    }
    message.size = 0;

    if (cin == 8 || cin == 9) hostFeedback(cable, packet);
}

void Controller::sysexBytes(unsigned cable, const Byte* data, unsigned n)
{
    if (!usbOnline_ || usb_.free() < (n + 2) / 3) return;
    for (unsigned offset = 0; offset < n; offset += 3) {
        const unsigned left = n - offset;
        const unsigned cin = left > 3 ? 4 : left + 4;
        UsbMidiPacket packet{static_cast<Byte>((cable << 4) | cin), 0, 0, 0};
        std::copy_n(data + offset, std::min(left, 3u), packet.begin() + 1);
        usb_.push(packet);
    }
}

void Controller::reply(unsigned cable, Byte command, const Byte* data, unsigned n)
{
    std::array<Byte, programSize + 9> message{
        midiStart, 0x47, deviceId_, 0x5d, command, static_cast<Byte>(n >> 7), static_cast<Byte>(n & 127)
    };
    if (n) std::copy_n(data, n, message.begin() + 7);
    message[n + 7] = midiEnd;
    sysexBytes(cable, message.data(), n + 8);
}

void Controller::screenStatus(unsigned cable, Byte profile)
{
    std::array<Byte, 17> response{profile};
    if (profile) std::copy_n(hostNames_[profile - 1].begin(), 16, response.begin() + 1);
    reply(cable, 0x19, response.data(), profile ? response.size() : 1);
}

void Controller::refreshScreen()
{
    screenActivity_ = screenPing_ = clockTime_;
}

void Controller::paintHostLine(unsigned profile, unsigned row)
{
    auto& rows = hostLines_[profile];
    auto& line = rows[row];
    const auto previous = line.paintOrder;
    const int top = row * line.height();
    const int bottom = top + line.height();
    Byte end = 0;
    for (unsigned i = 0; i < rows.size(); ++i) {
        auto& entry = rows[i];
        end = std::max(end, entry.paintOrder);
        if (previous && entry.paintOrder > previous) --entry.paintOrder;
        if (profile == dawProfile || i == row || !entry.text[0]) continue;
        const int oldTextTop = entry.textTop(i);
        // Mixed 16/24 px rows can cut across a glyph. Retire the entire
        // old label so the exposed pixels cannot show up on this or a later frame.
        if (top < oldTextTop + entry.textHeight() && oldTextTop < bottom) entry.text.fill(0);
    }
    line.paintOrder = end + (previous == 0);
    line.visible = true;
    line.updatedAt = now_;
}

void Controller::screenCommand(unsigned cable, Byte command, const Byte* payload, unsigned size)
{
    const bool enable = command == 0x1c;
    if (!size) {
        if (!enable) {
            screenStatus(cable, hostProfile() + 1);
            if (!cable || cable == activeHostCable()) refreshScreen();
        }
        return;
    }
    if ((size != 1 && size != 17) || payload[0] > 3) return;

    const Byte profile = payload[0];
    if (profile) {
        if (size == 17) {
            std::copy_n(payload + 1, 16, hostNames_[profile - 1].begin());
            hostNameVisible_[profile - 1] = true;
        }
        if (enable || (cable && profile == profileForCable[cable] + 1))
            hostStates_[profile - 1] = HostState::available;
        if (cable == nksCable && profile == 3 && !nksHostConfirmed_) {
            nksHostConfirmed_ = true;
            applyNksKnobModes();
        }
        if (enable && hostAutoSelectPending_) {
            hostAutoSelectPending_ = false;
            if (selected_ != programForProfile[profile - 1]) load(programForProfile[profile - 1], true);
        }
        if (profile == hostProfile() + 1) {
            screenClaim_ = screenOwner_ = profile;
            // Stock's 0x19 updates the buffered rows' revisions. A bare 0x1C
            // enables the display without replaying rows hidden on release.
            if (!enable) {
                for (auto& line : hostLines_[profile - 1]) line.visible = line.paintOrder != 0;
            }
            refreshScreen();
        }
    } else if (enable) {
        const Byte released = cable ? profileForCable[cable] + 1 : hostProfile() + 1;
        if (released == 3) clearNksKnobModes();
        if (released) {
            auto& host = hostStates_[released - 1];
            if (host != HostState::unknown) host = HostState::released;
            hideHostDisplay(released - 1);
        }
        if (screenClaim_ == released) screenClaim_ = 0;
        if (screenOwner_ == released) screenOwner_ = 0;
    }
    if (enable) screenStatus(cable, profile ? screenOwner_ : 0);
}

bool Controller::acceptsKnobFeedback(unsigned cable) const
{
    const auto active = activeHostCable();
    // An identified background host cannot change the active performance profile.
    return !active || !cable || cable == active || hostStates_[profileForCable[cable]] == HostState::unknown;
}

void Controller::notifyProgramChange(bool requestScreen)
{
    if (!usbOnline_) return;
    const Byte mode = selected_ < 2 || selected_ == 15 ? selected_ : 2;
    const Byte profile = mode < 2 ? hostProfile() + 1 : 0;
    for (unsigned cable = 1; cable <= 3; ++cable) reply(cable, 0x2d, &mode, 1);
    for (unsigned cable = 1; cable <= 3; ++cable) screenStatus(cable, profile);
    if (profile && requestScreen) reply(activeHostCable(), 0x19, nullptr, 0);
    refreshScreen();
}

Byte* Controller::parameter(unsigned index)
{
    auto& p = current_.bytes;
    if (index < 2) return &p[0x10 + index];
    if (index == 2) return &octave_;
    if (index == 3) return &flags_[1];
    if (index < 13) return &p[0x10 + index];
    if (index < 20) return &flags_[index - 11];
    if (index < 100) return &p[Program::padOffset(0) + index - 20];
    if (index < 132) return &p[Program::knobOffset((index - 100) / 4) + (index - 100) % 4];
    return nullptr;
}

void Controller::sysexCommand(unsigned cable, const Byte* data, unsigned n)
{
    if (n == 5 && data[1] == 0x7e && data[3] == 6 && data[4] == 1) {
        constexpr unsigned ver = FW_VERSION_BCD;
        std::array<Byte, 35> identity{
            midiStart, 0x7e, data[2], 6, 2, 0x47, 0x5d, 0, 0x19,
            (ver >> 12) & 15, (ver >> 8) & 15, (ver >> 4) & 15, ver & 15, deviceId_
        };
        for (unsigned i = 0; i < 16; ++i) identity[18 + i] = static_cast<Byte>(serial_[i]) & 127;
        identity.back() = midiEnd;
        sysexBytes(cable, identity.data(), identity.size());
        return;
    }
    if (n < 7 || data[1] != 0x47 || data[3] != 0x5d) return;
    const unsigned size = (data[5] << 7) | data[6];
    if (n != size + 7) return;

    deviceId_ = data[2];
    const Byte command = data[4];
    const Byte* payload = data + 7;
    const auto profile = profileForCable[cable];
    const Byte activeProfile = hostProfile() + 1;
    const bool nks = selected_ == 15;
    const bool plugin = selected_ == 1 || nks;
    const bool nksKnobWriter = cable == nksCable || (nks && !cable);
    switch (command) {
    case 0x10:
        if (cable && size >= 2 && payload[0] <= 4 && payload[1] < 5) {
            auto& line = hostLines_[profile][payload[1]];
            line.font = payload[0];
            replaceHostText(line.text, payload + 2, size - 2);
            paintHostLine(profile, payload[1]);
            hostLabelRow_[profile] = payload[1];
            if (cable == activeHostCable()) {
                if (!line.text[0]) parameterExpires_ = now_;
                refreshScreen();
            }
        }
        break;
    case 0x11:
        if (cable && size == 2 && payload[0] < 5) {
            const auto colour = palette[payload[1]];
            constexpr std::uint32_t darkText[] = {0x33133108, 0x00000033, 0x05e02e00, 0x00866006};
            auto& line = hostLines_[profile][payload[0]];
            line.foreground = (darkText[payload[1] / 32] >> (payload[1] % 32)) & 1 ? 0 : 0xffff;
            line.background = rgb565(colour >> 16, colour >> 8, colour);
            line.alignment = 1;
            paintHostLine(profile, payload[0]);
            if (cable == activeHostCable()) refreshScreen();
        }
        break;
    case 0x12:
        if (size == 2 && payload[0] < knobValues_.size() && acceptsKnobFeedback(cable))
            knobValues_[payload[0]] = payload[1];
        break;
    case 0x13: {
        const auto index = size == 1 ? payload[0] : keyCurve_;
        if (size > 1 || index >= curves_.size()) break;
        const auto& curve = curves_[index];
        Byte response[10] = {index};
        for (unsigned i = 0; i < 4; ++i) {
            response[1 + 2 * i] = (curve[i] >> 7) & 127;
            response[2 + 2 * i] = curve[i] & 127;
        }
        response[9] = static_cast<Byte>(curve[4]);
        reply(cable, command, response, sizeof response);
        break;
    }
    case 0x14:
        if (cable && size == 9 && payload[0] <= 4 && payload[1] < 5 && payload[2] < 3) {
            auto& line = hostLines_[profile][payload[1]];
            line.font = payload[0];
            line.alignment = payload[2];
            line.foreground = packed565(payload + 3);
            line.background = packed565(payload + 6);
            paintHostLine(profile, payload[1]);
            if (cable == activeHostCable()) refreshScreen();
        }
        break;
    case 0x15:
        if (cable && size == 2 && payload[0] < 5 && payload[1] < 2) {
            auto& line = hostLines_[profile][payload[0]];
            line.text.fill(0);
            line.font = 2 * payload[1];
            paintHostLine(profile, payload[0]);
            if (cable == activeHostCable()) {
                parameterExpires_ = now_;
                refreshScreen();
            }
        }
        break;
    case 0x19:
    case 0x1c:
        screenCommand(cable, command, payload, size);
        break;
    case 0x1d:
        if (cable && size == 128) {
            for (unsigned i = 0; i < 8; ++i) {
                auto& parameter = hostParameters_[profile][i];
                replaceHostText(parameter.name, payload + 8 * i, 8);
                replaceHostText(parameter.value, payload + 64 + 8 * i, 8);
            }
        }
        break;
    case 0x2a:
        if (!size) reply(cable, command, &padMode_, 1);
        if (size == 1 && payload[0] < 3) padMode_ = current_.bytes[0x16] = payload[0];
        break;
    case 0x2b:
        if (!size) reply(cable, command, &current_.bytes[0x111], 1);
        if (size == 1 && payload[0] < 2) current_.bytes[0x111] = payload[0];
        break;
    case 0x2c:
        if (!size) reply(cable, command, &current_.bytes[Program::knobOffset(0) + 3], 1);
        if (size == 1 && payload[0] < 2) {
            if (nksKnobWriter) {
                nksKnobModes_.fill(payload[0]);
                applyNksKnobModes();
            } else if (!nks && (payload[0] == 0 || !plugin) && acceptsKnobFeedback(cable)) {
                setKnobMode(payload[0]);
            }
        }
        break;
    case 0x2d:
        if (!size) {
            const Byte mode = selected_ == 15 ? 3 : selected_ < 2 ? selected_ : 2;
            reply(cable, command, &mode, 1);
        } else if (size == 1 && payload[0] < 4) {
            if (payload[0] == 3) hostStates_[2] = HostState::available;
            load(payload[0] == 3 ? 15 : payload[0]);
        }
        break;
    case 0x2e:
        if (size == 1 && payload[0] <= 4) padMuteRoute_ = payload[0];
        break;
    case 0x3a:
        if (cable == 2 && size == 0) reply(cable, command, &bank_, 1);
        if (cable == 2 && size == 1 && payload[0] < 2) bank_ = payload[0];
        break;
    case 0x3b:
        if (size == 0) reply(cable, command, &octave_, 1);
        if (size == 1 && payload[0] <= 8) changeOctave(payload[0] - octave_);
        break;
    case 0x5a: {
        if (size) break;
        constexpr Byte response[] = {
            0, 0, 3, 14, 0, 0, 13, 1, 0, 0, 0, 1, 0, 0, 0, 0,
            0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0
        };
        reply(cable, command, response, sizeof response);
        break;
    }
    case 0x60:
        if (size >= 4) {
            std::array<Byte, 11> response{};
            std::copy(knobValues_.begin(), knobValues_.end(), response.begin());
            response[8] = bank_;
            response[9] = padMode_;
            response[10] = activeProfile == screenOwner_ ? screenOwner_ : 0;
            reply(cable, command, response.data(), response.size());
        }
        break;
    case 0x61:
        if (size == 4) {
            send(cable, 0xb0 | (payload[0] & 15), payload[1], 0);
            send(cable, 0xc0 | (payload[2] & 15), payload[3]);
        }
        break;
    case 0x62:
        if (size == 1 && payload[0] > 0 && payload[0] <= programCount) load(payload[0] - 1);
        break;
    case 0x64:
        if (size == programSize + 1 && payload[0] <= programCount) {
            if (payload[0] == 0) {
                if (nksKnobWriter) {
                    for (unsigned i = 0; i < nksKnobModes_.size(); ++i)
                        nksKnobModes_[i] = payload[1 + Program::knobOffset(i) + 3];
                    if (!nks) break;
                }
                if (cable && activeProfile && cable != activeHostCable()) break;
                Program updated;
                std::copy_n(payload + 1, programSize, updated.bytes.begin());
                if (cable && plugin) updated.bytes[0x10f] = current_.bytes[0x10f];
                if (cable && selected_ == 1) {
                    // SIC keeps its independently loaded knob encoding.
                    for (unsigned i = 0; i < knobValues_.size(); ++i) {
                        const auto mode = Program::knobOffset(i) + 3;
                        updated.bytes[mode] = current_.bytes[mode];
                    }
                }
                activateProgram(updated);
            } else {
                const auto index = payload[0] - 1;
                std::copy_n(payload + 1, programSize, presets_[index].bytes.begin());
                dirtyPresets_ |= static_cast<std::uint16_t>(1u << index);
            }
        }
        break;
    case 0x66:
        if (size == 1 && payload[0] <= programCount) {
            const auto& program = payload[0] ? presets_[payload[0] - 1] : current_;
            std::array<Byte, programSize + 1> response;
            response[0] = payload[0];
            std::copy(program.bytes.begin(), program.bytes.end(), response.begin() + 1);
            reply(cable, 0x67, response.data(), response.size());
        }
        break;
    case 0x68: {
        const Byte value = 1;
        if (!size) reply(cable, 0x69, &value, 1);
        break;
    }
    case 0x6a:
        if (size == 2) {
            if (const Byte* value = parameter((payload[0] << 7) | payload[1])) {
                const Byte response[] = {payload[0], payload[1], *value};
                reply(cable, command, response, sizeof response);
            }
        } else if (size % 3 == 0) {
            for (unsigned i = 0; i < size; i += 3) {
                const unsigned index = (payload[i] << 7) | payload[i + 1];
                if (auto* value = parameter(index)) {
                    const Byte setting = payload[i + 2];
                    if (index >= 103 && (index - 103) % 4 == 0) {
                        if (nksKnobWriter) {
                            if (cable && setting > 1) continue;
                            nksKnobModes_[(index - 103) / 4] = setting;
                            if (!nks) continue;
                        } else if (nks || !acceptsKnobFeedback(cable) || (plugin && cable && setting != 0)) {
                            continue;
                        }
                    }
                    if (index == 0 || index == 1) silence();
                    if (index == 2) {
                        changeOctave(std::min<int>(setting, 8) - octave_);
                    } else *value = setting;
                    if (index == 6) padMode_ = std::min<Byte>(*value, 2);
                    if (index == 12) keyCurve_ = std::min<Byte>(*value, 2);
                }
            }
        }
        break;
    case 0x6b:
        if (!size) reply(cable, command, pattern_.steps.data(), pattern_.steps.size());
        else if (size <= pattern_.steps.size()) std::copy_n(payload, size, pattern_.steps.begin());
        break;
    case 0x6c:
        if (!size) {
            const Byte response[] = {static_cast<Byte>(tempo_ >> 7), static_cast<Byte>(tempo_ & 127)};
            reply(cable, command, response, sizeof response);
        } else if (size == 2) setTempo((payload[0] << 7) | payload[1]);
        break;
    case 0x6d:
        if (!size) reply(cable, command, current_.bytes.data(), 16);
        else if (size <= 16) {
            std::fill_n(current_.bytes.begin(), 16, 0);
            std::copy_n(payload, size, current_.bytes.begin());
        }
        break;
    case 0x6e:
        if (size == 1 && payload[0] < 8) {
            std::array<Byte, 17> response{payload[0]};
            std::copy_n(current_.bytes.begin() + Program::knobOffset(payload[0]) + 4, 16, response.begin() + 1);
            reply(cable, command, response.data(), response.size());
        }
        break;
    case 0x70:
        if (cable == activeHostCable() && size % 13 == 0) {
            for (unsigned off = 0; off < size; off += 13) {
                const auto* group = payload + off;
                if (group[0] < hostPadColours_.size()) {
                    hostPadColours_[group[0]] = {rgb(group + 1), rgb(group + 7), true};
                    hostPadModes_[group[0]] = 6;
                }
            }
        }
        break;
    case 0x71:
    case 0x72:
        if (!size) screenRequest_ = static_cast<int>(cable << 8 | command);
        break;
    case 0x74:
        if (!size) bootloaderRequested_ = true;
        break;
    default: break;
    }
}

} // namespace mpk4::stock
