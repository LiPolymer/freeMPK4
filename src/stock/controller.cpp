// SPDX-License-Identifier: GPL-3.0-or-later
#include "controller.hpp"
#include "palette.hpp"
#include "mpk4/key_curves.h"

#include <algorithm>
#include <cstring>

namespace mpk4::stock {
namespace {

constexpr auto mainPort = 0u;
constexpr auto dawPort = 1u;
constexpr auto pluginPort = 2u;
constexpr auto dinPort = 4u;
constexpr Byte buttonControls[] = {0xff, 0xff, 0xff, 0xff, 0xff, 82, 0xff, 0xff,
    12, 80, 81, 17, 0xff, 73, 13, 0xff, 74, 76, 77, 78};
constexpr unsigned divisionTicks[] = {96, 64, 48, 32, 24, 16, 12, 8};
constexpr unsigned pulsesPerQuarter = 96;
constexpr unsigned pulsePeriodNumerator = 60u * 50000 * 256 / pulsesPerQuarter;
constexpr const char* divisionNames[] = {"1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T"};
constexpr const char* onOff[] = {"Off", "On"};
constexpr const char* syncModes[] = {"Int", "Ext"};
constexpr const char* dinModes[] = {"Int", "USB"};
constexpr const char* curves[] = {"Light", "Norm", "Heavy"};
constexpr const char* pressureModes[] = {"Off", "Chan", "Poly"};
constexpr const char* toggleModes[] = {"Mom", "Toggle"};
constexpr const char* knobModes[] = {"Abs", "Rel"};
constexpr const char* arpModes[] = {"UP", "DWN", "EXC", "INC", "ORD", "RND", "Chord"};
constexpr const char* roots[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
constexpr const char* scaleNames[] = {"Chrom", "Maj", "Melod", "Harm", "Maj P", "Min P", "Dor", "Phryg",
    "Lydia", "Mixo", "Aeol", "Locr", "Blues", "Flmnc", "Roma", "Hngar", "Persn", "Bebop", "Whole"};
constexpr std::uint16_t scales[] = {
    0xfff, 0xab5, 0xaad, 0x9ad, 0x295, 0x4a9, 0x6ad, 0x5ab, 0xad5, 0x6b5,
    0x5ad, 0x56b, 0x4e9, 0x9b3, 0x5cd, 0x9cd, 0x973, 0xbb5, 0x555,
};
constexpr const char* chordModes[] = {"1-3-5", "+7", "+7+9", "Maj7", "Min7", "Dom7"};
constexpr const char* inversions[] = {"None", "1st", "2nd", "3rd"};
constexpr const char* nonScaleModes[] = {"Trans", "Igno"};
constexpr const char* patternViews[] = {"Acc", "Sust", "Ratch"};
constexpr const char* patternStyles[] = {"Skip", "Rest"};
constexpr const char* patternLengths[] = {"8", "16"};
constexpr Byte stepOn = 1, stepAccent = 2, stepSustain = 4, stepRatchet = 8;

Byte seven(int value) { return static_cast<Byte>(std::clamp(value, 0, 127)); }
Byte channel(Byte value) { return value & 15; }

unsigned ledPercent(Byte mode, std::uint32_t now)
{
    constexpr unsigned steady[] = {10, 25, 50, 65, 75, 90, 100};
    constexpr unsigned periods[] = {40, 80, 160, 320, 480};
    if (mode < 7) return steady[mode];
    if (mode >= 16) return 0;
    const auto period = periods[(mode < 11 ? 10 : 15) - mode + (mode < 11)];
    const auto phase = now % (2 * period);
    if (mode < 11) return phase < period ? 100 : 0;
    return 100 * (phase < period ? phase : 2 * period - phase) / period;
}

bool isScaleTone(int note, int root, std::uint16_t scale)
{
    return (scale >> ((note - root + 144) % 12)) & 1;
}

int matchScale(int note, int root, std::uint16_t scale)
{
    unsigned offset = 0;
    while (offset < 3 && !isScaleTone(note + offset, root, scale)) ++offset;
    return seven(note + offset);
}

unsigned swingFirst(unsigned division, unsigned swing)
{
    return 2 * divisionTicks[division] * swing / 100;
}

} // namespace

void Controller::begin(const Presets& presets, unsigned index)
{
    presets_ = presets;
    for (unsigned i = 0; i < curves_.size(); ++i)
        std::copy_n(mpk4_key_curve_defaults[i], curves_[i].size(), curves_[i].begin());
    hostPadColours_.fill({});
    hostPadModes_.fill(6);
    hostButtonModes_.fill(0xff);
    pattern_.fill(1);
    load(index < programCount ? index : 0);
}

const UsbMidiPacket* Controller::usbOutput() const { return usb_.front(); }
void Controller::popUsb() { usb_.pop(); }
const UsbMidiPacket* Controller::dinOutput() const { return din_.front(); }
void Controller::popDin() { din_.pop(); }

void Controller::setUsb(bool online)
{
    if (usbOnline_ == online) return;
    usbOnline_ = online;
    usb_.clear();
    screenRequest_ = -1;
    for (auto& message : incoming_) message.size = 0;
    hostPadColours_.fill({});
    hostNames_.fill({});
    hostLines_.fill({});
    hostParameters_.fill({});
    hostButtonModes_.fill(0xff);
    hostPadModes_.fill(6);
    screenOwner_ = padMuteRoute_ = 0;
    nksAvailable_ = false;
    parameterExpires_ = now_;
    if (!online && extClock_) resetClock();
}

int Controller::takeScreenRequest()
{
    const auto request = screenRequest_;
    screenRequest_ = -1;
    return request;
}

unsigned Controller::midiLength(Byte cin)
{
    constexpr Byte lengths[] = {0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
    return lengths[cin & 15];
}

void Controller::send(unsigned cable, Byte status, int first, int second)
{
    const Byte cin = status >= 0xf8 ? 0x0f : status >> 4;
    const UsbMidiPacket packet{static_cast<Byte>((cable << 4) | cin), status, seven(first), seven(second)};
    if (cable == dinPort) din_.push(packet);
    else if (usbOnline_) usb_.push(packet);
}

void Controller::performance(Byte status, int first, int second)
{
    send(mainPort, status, first, second);
    if (dinSrc_ == 0) send(dinPort, status, first, second);
}

void Controller::sendRoutes(Byte routes, Byte status, int first, int second)
{
    for (unsigned cable = mainPort; cable <= dinPort; ++cable) {
        if (routes & (1u << cable)) send(cable, status, first, second);
    }
}

Byte Controller::padRoutes() const
{
    const auto route = current_.bytes[0x10e];
    const unsigned usbRoutes = (1u << mainPort) | (route < 3 ? 2u << route : 0u);
    const unsigned muted = padMuteRoute_ ? 1u << (padMuteRoute_ - 1) : 0u;
    return (usbRoutes & ~muted) | (dinSrc_ == 0 ? 1u << dinPort : 0u);
}

void Controller::load(unsigned index)
{
    if (index >= presets_.size()) return;
    selected_ = index;
    activateProgram(presets_[index]);
    notifyProgramChange();
}

void Controller::activateProgram(const Program& program)
{
    silence();
    current_ = program;
    octave_ = static_cast<Byte>(std::clamp((current_.bytes[0x12] < 64 ? current_.bytes[0x12] : current_.bytes[0x12] - 128) + 4, 0, 8));
    padMode_ = std::min<Byte>(current_.bytes[0x16], 2);
    parameterExpires_ = now_;
    keyCurve_ = std::min<Byte>(current_.bytes[0x1c], 2);
    bank_ = 0;
    resetClock();
    tapSeen_ = false;
    tapCount_ = tapIndex_ = 0;
    hostPadColours_.fill({});
    hostPadModes_.fill(6);
    hostButtonModes_.fill(0xff);
    for (unsigned i = 0; i < knobValues_.size(); ++i) knobValues_[i] = seven(current_.knob(i).low);
    if (current_.bytes[0x13] >= 30) setTempo(current_.bytes[0x13]);
    show(Screen::home);
}

bool Controller::editable() const { return selected_ >= 2 && selected_ < 15; }

void Controller::save(unsigned index)
{
    if (index < 2 || index >= 15) return;
    auto& saved = presets_[index];
    const auto old = saved;
    saved = current_;
    std::copy_n(old.bytes.begin(), 16, saved.bytes.begin());
    dirtyPresets_ |= static_cast<std::uint16_t>(1u << index);
    load(index);
}

int Controller::pendingSave() const
{
    for (unsigned i = 0; i < programCount; ++i) if (dirtyPresets_ & (1u << i)) return static_cast<int>(i);
    return -1;
}

void Controller::saveStarted(unsigned index) { dirtyPresets_ &= static_cast<std::uint16_t>(~(1u << index)); }

Controller::Notes Controller::mappedNotes(unsigned index, Byte velocity) const
{
    Notes notes{};
    const int transpose = transpose_ < 64 ? transpose_ : transpose_ - 128;
    int root = seven(static_cast<int>(octave_) * 12 + static_cast<int>(index) + transpose);
    const auto mask = scales[scaleMode_];
    if (scale_ || chord_) {
        if (nonScale_ && !isScaleTone(root, scaleRoot_, mask)) return notes;
        if (!nonScale_) root = matchScale(root, scaleRoot_, mask);
    }

    notes.velocity = velocity;
    notes.pitch[notes.count++] = static_cast<Byte>(root);
    if (!chord_) return notes;

    constexpr Byte majorPentatonic[][3] = {{0,4,7}, {2,4,9}, {4,7,12}, {7,9,14}, {9,12,16}};
    constexpr Byte minorPentatonic[][3] = {{0,3,7}, {3,7,10}, {5,7,12}, {7,10,15}, {10,12,17}};
    constexpr Byte blues[][3] = {{0,3,7}, {3,7,10}, {5,7,12}, {6,10,15}, {7,10,15}, {10,12,17}};
    if (scaleMode_ == 4 || scaleMode_ == 5 || scaleMode_ == 12) {
        const auto table = scaleMode_ == 4 ? majorPentatonic : scaleMode_ == 5 ? minorPentatonic : blues;
        const auto pitchClass = (root + 12 - scaleRoot_) % 12;
        for (unsigned i = 0; i < (scaleMode_ == 12 ? 6u : 5u); ++i) {
            if (table[i][0] != pitchClass) continue;
            notes.pitch[notes.count++] = seven(root + table[i][1] - pitchClass);
            notes.pitch[notes.count++] = seven(root + table[i][2] - pitchClass);
            return notes;
        }
        return {};
    }
    constexpr unsigned count[] = {3, 4, 5, 4, 4, 4};
    constexpr int interval[3][3] = {{4, 7, 11}, {3, 7, 10}, {4, 7, 10}};
    int pitch = root;
    for (unsigned i = 1; i < count[chordMode_]; ++i) {
        if (chordMode_ >= 3) {
            pitch = root + interval[chordMode_ - 3][i - 1];
        } else {
            pitch = matchScale(matchScale(pitch + 1, scaleRoot_, mask) + 1, scaleRoot_, mask);
        }
        notes.pitch[notes.count++] = seven(pitch);
    }
    for (unsigned i = 0; shift_ && i < inversion_ && i < notes.count; ++i)
        notes.pitch[i] = seven(notes.pitch[i] + 12);
    return notes;
}

void Controller::keyMessage(Byte status, int pitch, int velocity)
{
    performance(status, pitch, velocity);
    const auto route = current_.bytes[0x110];
    if (route == 1 || route == 2) send(route + 1, status, pitch, velocity);
}

void Controller::keyGate(const Notes& notes, bool on)
{
    const Byte ch = channel(current_.bytes[0x10]);
    for (unsigned i = 0; i < notes.count; ++i) {
        const auto pitch = notes.pitch[i];
        if (on) {
            if (sounding_[pitch]++ == 0) keyMessage(0x90 | ch, pitch, notes.velocity);
        } else if (sounding_[pitch] && --sounding_[pitch] == 0) {
            keyMessage(0x80 | ch, pitch, 0);
        }
    }
}

void Controller::keyDown(unsigned index, Byte velocity)
{
    if (keys_[index].order) return;
    if (performanceKey(index)) return;
    const bool alreadyHeld = std::any_of(keys_.begin(), keys_.end(), [](const auto& n) { return n.order; });
    if (arp_ && latch_ && !alreadyHeld) arpKeys_.fill({});
    auto notes = mappedNotes(index, velocity);
    notes.order = ++keyOrder_;
    keys_[index] = notes;
    if (arp_) {
        arpKeys_[index] = notes;
        if (!alreadyHeld && !extClock_) {
            arpPulse_ = 0;
            arpStep_ = arpGrid_ = 0;
            arpEven_ = true;
        }
    } else {
        keyGate(notes, true);
    }
}

void Controller::keyUp(unsigned index)
{
    if (!keys_[index].order) return;
    if (!arp_) keyGate(keys_[index], false);
    if (!latch_) arpKeys_[index] = {};
    keys_[index] = {};
}

bool Controller::performanceKey(unsigned index)
{
    if (arpHeld_) {
        arpHoldUsed_ = true;
        if (index < 8) {
            arpDiv_ = index;
            resetArpStep();
        } else if (index < 15) {
            arpMode_ = index - 8;
        } else if (index < 19) {
            arpOct_ = index - 15;
        } else if (index == 19) {
            show(Screen::arp);
            field_ = 7;
            editing_ = true;
        } else if (index == 20) {
            patternEnabled_ ^= 1;
            resetArpStep();
        } else if (index == 21) {
            show(Screen::pattern);
        } else if (index == 22) {
            arpMutate_ ^= 1;
        } else if (index == 24) {
            extClock_ ^= 1;
            resetClock();
        }
        return true;
    }
    if (!repeatHeld_) return false;
    repeatHoldUsed_ = true;
    if (index < 8) {
        repeatDiv_ = index;
        resetRepeatStep();
    }
    return true;
}

void Controller::releaseArp(bool all)
{
    if (all) arpRatchet_.fill(0);
    const auto ch = channel(current_.bytes[0x10]);
    for (unsigned pitch = 0; pitch < arpSounding_.size(); ++pitch) {
        if (!arpSounding_[pitch] || (!all && static_cast<std::int32_t>(clockCount_ - arpEnds_[pitch]) < 0)) continue;
        arpSounding_[pitch] = false;
        if (sounding_[pitch] && --sounding_[pitch] == 0) keyMessage(0x80 | ch, pitch);
    }
}

void Controller::soundArpNote(Byte pitch, Byte velocity, unsigned length)
{
    const auto end = clockCount_ + std::max(1u, length);
    if (!arpSounding_[pitch]) {
        arpSounding_[pitch] = true;
        arpEnds_[pitch] = end;
        if (sounding_[pitch]++ == 0) keyMessage(0x90 | channel(current_.bytes[0x10]), pitch, velocity);
    } else if (static_cast<std::int32_t>(end - arpEnds_[pitch]) > 0) {
        arpEnds_[pitch] = end;
    }
}

void Controller::padGate(PadState& pad, bool on)
{
    if (on == pad.playing) return;
    pad.playing = on;
    if (!on && pad.pressure) {
        pad.pressure = 0;
        if (current_.bytes[0x15] == 1) sendRoutes(pad.routes, 0xd0 | pad.channel, 0, 0);
        else if (current_.bytes[0x15] == 2) sendRoutes(pad.routes, 0xa0 | pad.channel, pad.config.note, 0);
    }
    if (pad.mode == 1) {
        if (on) sendRoutes(pad.routes, 0xc0 | pad.channel, pad.config.program, 0);
    } else if (pad.mode == 2) {
        sendRoutes(pad.routes, 0xb0 | pad.channel, pad.config.cc, on ? pad.velocity : 0);
    } else {
        sendRoutes(pad.routes, (on ? 0x90 : 0x80) | pad.channel, pad.config.note, on ? pad.velocity : 0);
    }
}

void Controller::padDown(unsigned index, Byte velocity)
{
    auto& pad = pads_[index];
    if (pad.held || pad.shiftRoutes) return;
    if (shift_) { shiftPad(index); return; }
    if (screen_ == Screen::pattern) {
        auto& step = pattern_[bank_ * 8 + index];
        if (patternView_ == 0) {
            const unsigned state = !(step & stepOn) ? stepOn : (step & stepAccent) ? 0 : stepOn | stepAccent;
            step = (step & ~(stepOn | stepAccent)) | state;
        } else step ^= patternView_ == 1 ? stepSustain : stepRatchet;
        return;
    }
    if (screen_ == Screen::program || screen_ == Screen::pad) {
        target_ = bank_ * 8 + index;
        show(Screen::pad);
        return;
    }
    pad.held = true;
    if (pad.playing && pad.toggled) { padGate(pad, false); return; }
    pad.config = current_.pad(bank_ * 8 + index);
    pad.channel = channel(current_.bytes[0x11]);
    pad.velocity = full_ ? 127 : velocity;
    pad.mode = current_.bytes[0x111] == 1 ? 0 : padMode_;
    pad.routes = padRoutes();
    pad.toggled = current_.bytes[0x17] != 0 && pad.mode != 1;
    if (!repeat_ || pad.mode != 0) padGate(pad, true);
}

void Controller::padUp(unsigned index)
{
    auto& pad = pads_[index];
    if (pad.shiftRoutes) {
        sendRoutes(pad.shiftRoutes, 0xb0, 32 + index, 0);
        pad.shiftRoutes = 0;
        return;
    }
    pad.held = false;
    if (!pad.toggled || repeat_) padGate(pad, false);
}

void Controller::padPressure(unsigned index, Byte pressure)
{
    auto& pad = pads_[index];
    if (!pad.playing || pad.mode != 0 || repeat_ || !current_.bytes[0x15]) return;
    pad.pressure = pressure;
    if (current_.bytes[0x15] == 1) sendRoutes(pad.routes, 0xd0 | pad.channel, pressure, 0);
    else if (current_.bytes[0x15] == 2) sendRoutes(pad.routes, 0xa0 | pad.channel, pad.config.note, pressure);
}

void Controller::silence()
{
    releaseArp();
    const auto ch = channel(current_.bytes[0x10]);
    for (unsigned n = 0; n < sounding_.size(); ++n) if (sounding_[n]) keyMessage(0x80 | ch, n);
    if (sustain_) performance(0xb0 | ch, 64, 0);
    sustain_ = false;
    sounding_.fill(0);
    keys_.fill({});
    arpKeys_.fill({});
    for (unsigned i = 0; i < pads_.size(); ++i) {
        auto& pad = pads_[i];
        padGate(pad, false);
        if (pad.shiftRoutes) sendRoutes(pad.shiftRoutes, 0xb0, 32 + i, 0);
        pad = {};
    }
}

void Controller::shiftPad(unsigned index)
{
    if (index <= 3) {
        pads_[index].shiftRoutes = padRoutes();
        sendRoutes(pads_[index].shiftRoutes, 0xb0, 32 + index, 127);
    }
    if (index >= 1 && index <= 3) {
        padMode_ = current_.bytes[0x16] = index == 3 ? 0 : index;
        const auto cable = selected_ < 2 ? selected_ + 1 : selected_ == 15 ? 3u : 0u;
        reply(cable, 0x2a, &padMode_, 1);
    } else if (index == 4 || index == 6) {
        auto& enabled = index == 4 ? chord_ : scale_;
        enabled ^= 1;
    } else if (index == 5 || index == 7) {
        const auto menu = index == 5 ? Screen::chord : Screen::scale;
        show(screen_ == menu ? Screen::home : menu);
    }
}

void Controller::knob(unsigned index, int delta)
{
    if (!delta) return;
    if (arpHeld_) {
        arpHoldUsed_ = true;
        if (index == 7) setTempo(tempo_ + delta);
        else {
            Byte* values[] = {&arpDiv_, &arpSwing_, &arpMode_, &arpOct_, &latch_, &extClock_, &arpGate_};
            const int min[] = {0, 50, 0, 0, 0, 0, 1};
            const int max[] = {7, 75, 6, 3, 1, 1, 99};
            const auto value = static_cast<Byte>(std::clamp(*values[index] + delta, min[index], max[index]));
            if (*values[index] == value) return;
            *values[index] = value;
            if (index == 4 && !latch_) arpKeys_ = keys_;
            if (index == 5) resetClock();
            if (index <= 1) resetArpStep();
            if (index == 1) resetRepeatStep();
        }
        return;
    }
    if (screen_ == Screen::program || screen_ == Screen::knob) {
        target_ = index;
        show(Screen::knob);
        return;
    }
    const auto config = current_.knob(index);
    auto& value = knobValues_[index];
    const auto next = static_cast<Byte>(std::clamp(value + delta, config.low, std::max(config.low, config.high)));
    if (!config.relative && next == value) return;
    value = next;
    const int relative = delta < 0 ? 128 + std::max(-63, delta) : std::min(63, delta);
    const auto data = config.relative ? relative : value;
    const auto route = current_.bytes[0x10f];
    if (dinSrc_ == 0) send(dinPort, 0xb0, config.cc, data);
    if (route == 0 || route == 2 || route == 3) send(mainPort, 0xb0, config.cc, data);
    if (route >= 1 && route <= 3) send(route, 0xb0, config.cc, data);
    lastKnob_ = index;
    parameterExpires_ = now_ + 1500;
}

void Controller::changeOctave(int delta)
{
    octave_ = static_cast<Byte>(std::clamp(octave_ + delta, 0, 8));
    current_.bytes[0x12] = (octave_ - 4) & 0x7f;
}

void Controller::buttonCc(Byte control, bool down)
{
    const auto value = down ? 127 : 0;
    if (control == 17) {
        send(dawPort, 0xb0, control, value);
        const auto route = current_.bytes[0x112];
        if (route == 1 || route == 2) send(route + 1, 0xb0, control, value);
        return;
    }
    const bool transport = control >= 73 && control <= 78;
    if (transport || control == 82) {
        if (transport && !down && current_.bytes[0x1b] != 1) return;
        if (!shift_ && control >= 76 && control <= 78 && dinSrc_ == 0)
            send(dinPort, 0xb0, control, value);
        send(dawPort, 0xb0, control, value);
    } else {
        const auto route = current_.bytes[0x10d];
        send(route < 3 ? route + 1 : mainPort, 0xb0, control, value);
    }
}

void Controller::button(unsigned index, bool down)
{
    using B = Button;
    const auto key = static_cast<B>(index);
    if (index < sizeof buttonControls && buttonControls[index] < 128 && (key != B::loop || !shift_))
        buttonCc(buttonControls[index], down);
    heldButtons_[index] = down;
    if (key == B::shift) { shift_ = down; return; }
    if (key == B::arp) {
        if (down && shift_) show(Screen::arp);
        else if (down) { arpHeld_ = true; arpHoldUsed_ = false; arpPress_ = now_; }
        else if (arpHeld_) {
            arpHeld_ = false;
            if (!arpHoldUsed_) setArp(!arp_);
        }
        return;
    }
    if (key == B::noteRepeat) {
        if (down && shift_) show(Screen::repeat);
        else if (down) { repeatHeld_ = true; repeatHoldUsed_ = false; repeatPress_ = now_; }
        else if (repeatHeld_) {
            repeatHeld_ = false;
            if (!repeatHoldUsed_) setRepeat(!repeat_);
        }
        return;
    }
    if (!down) return;
    switch (key) {
    case B::octaveDown:
    case B::octaveUp:
        if (shift_) {
            if (editable()) show(key == B::octaveDown ? Screen::program : Screen::save);
        } else {
            changeOctave(heldButtons_[0] && heldButtons_[1] ? 4 - octave_ : key == B::octaveDown ? -1 : 1);
            reply(pluginPort, 0x3b, &octave_, 1);
        }
        break;
    case B::latch:
        if (shift_) full_ ^= 1;
        else if ((latch_ ^= 1) == 0) arpKeys_ = keys_;
        break;
    case B::tap:
        if (shift_) {
            metronome_ ^= 1;
            if (!metronome_ && metronomeSounding_) {
                performance(0x89, 37);
                metronomeSounding_ = false;
            }
        }
        else if (!extClock_) tapTempo();
        break;
    case B::bank:
        if (!shift_) {
            bank_ ^= 1;
            reply(pluginPort, 0x3a, &bank_, 1);
        }
        break;
    case B::daw:
        if (shift_) show(Screen::load);
        else if (screen_ != Screen::home) show(Screen::home);
        else load(selected_ == 0 ? (nksAvailable_ ? 15 : 1) : 0);
        break;
    case B::encoder: enter(); break;
    case B::minus: adjust(-1); break;
    case B::plus: adjust(1); break;
    case B::loop:
        if (shift_) show(Screen::global);
        break;
    default: break;
    }
}

void Controller::input(const InputEvent& event, std::uint32_t now)
{
    now_ = now;
    const auto index = event.index;
    const auto ch = channel(current_.bytes[0x10]);
    switch (event.kind) {
    case InputKind::keyOn: if (index < keys_.size()) keyDown(index, event.value); break;
    case InputKind::keyOff: if (index < keys_.size()) keyUp(index); break;
    case InputKind::padOn: if (index < pads_.size()) padDown(index, event.value); break;
    case InputKind::padPressure: if (index < pads_.size()) padPressure(index, event.value); break;
    case InputKind::padOff: if (index < pads_.size()) padUp(index); break;
    case InputKind::buttonDown: if (index < heldButtons_.size()) button(index, true); break;
    case InputKind::buttonUp: if (index < heldButtons_.size()) button(index, false); break;
    case InputKind::knob: if (index < knobValues_.size()) knob(index, event.delta); break;
    case InputKind::encoder:
        if (screen_ == Screen::home) {
            const auto port = current_.bytes[0x10d];
            const int delta = std::clamp<int>(event.delta, -63, 63);
            if (delta) send(port < 3 ? port + 1 : mainPort, 0xb0, 14, delta > 0 ? delta : 128 + delta);
        } else adjust(event.delta);
        break;
    case InputKind::wheel:
        if (index == 0) {
            const unsigned bend = std::clamp(event.delta + 8192, 0, 16383);
            performance(0xe0 | ch, bend & 127, bend >> 7);
        } else performance(0xb0 | ch, 1, event.delta);
        break;
    case InputKind::pedal: {
        pedalHigh_ = event.value;
        if (!pedalKnown_) { pedalKnown_ = true; pedalPolarity_ = pedalHigh_; break; }
        sustain_ = pedalHigh_ != pedalPolarity_;
        performance(0xb0 | ch, 64, sustain_ ? 127 : 0);
        break;
    }
    default: break;
    }
}

void Controller::show(Screen screen)
{
    screen_ = screen;
    field_ = 0;
    editing_ = false;
    if (screen == Screen::load || screen == Screen::save)
        candidate_ = editable() ? selected_ : 2;
}

unsigned Controller::settingCount() const
{
    switch (screen_) {
    case Screen::global: return 10;
    case Screen::arp: return 13;
    case Screen::repeat: return 3;
    case Screen::chord: return 5;
    case Screen::scale: return 4;
    case Screen::pad: return 5;
    case Screen::knob: return 4;
    case Screen::pattern: return 5;
    default: return 0;
    }
}

Controller::Setting Controller::setting() const
{
    const auto& p = current_.bytes;
    switch (screen_) {
    case Screen::global: {
        const Setting options[] = {
            {"MidiCh", &p[0x10], 0, 15, 1, nullptr}, {"PadCh", &p[0x11], 0, 15, 1, nullptr},
            {"Oct", &octave_, 0, 8, -4, nullptr}, {"KTrns", &transpose_, -12, 12, 0, nullptr},
            {"Tempo", nullptr, 30, 300, 0, nullptr}, {"Sust", &pedalSetting_, 0, 1, 0, onOff},
            {"Toggle", &p[0x17], 0, 1, 0, toggleModes}, {"KbdCrv", &keyCurve_, 0, 2, 0, curves},
            {"DINsrc", &dinSrc_, 0, 1, 0, dinModes}, {"Aft", &p[0x15], 0, 2, 0, pressureModes},
        };
        return options[field_];
    }
    case Screen::arp: {
        const Setting options[] = {
            {"Enable", &arp_, 0, 1, 0, onOff}, {"Div", &arpDiv_, 0, 7, 0, divisionNames},
            {"Mode", &arpMode_, 0, 6, 0, arpModes}, {"Oct", &arpOct_, 0, 3, 1, nullptr},
            {"Latch", &latch_, 0, 1, 0, onOff}, {"Clock", &extClock_, 0, 1, 0, syncModes},
            {"Gate", &arpGate_, 1, 99, 0, nullptr}, {"Swing", &arpSwing_, 50, 75, 0, nullptr},
            {"Tempo", nullptr, 30, 300, 0, nullptr}, {"Pattern", nullptr, 0, 0, 0, nullptr},
            {"Mutate", &arpMutate_, 0, 1, 0, onOff}, {"Mut%", &mutatePercent_, 0, 99, 0, nullptr},
            {"Rnd%", &randomPercent_, 1, 99, 0, nullptr},
        };
        return options[field_];
    }
    case Screen::repeat: {
        const Setting options[] = {
            {"Enable", &repeat_, 0, 1, 0, onOff}, {"Div", &repeatDiv_, 0, 7, 0, divisionNames},
            {"Gate", &repeatGate_, 1, 99, 0, nullptr},
        };
        return options[field_];
    }
    case Screen::chord: {
        const Setting options[] = {
            {"Mode", &chord_, 0, 1, 0, onOff}, {"Type", &chordMode_, 0, 5, 0, chordModes},
            {"Key", &scaleRoot_, 0, 11, 0, roots}, {"Scale", &scaleMode_, 0, 18, 0, scaleNames},
            {"Invert", &inversion_, 0, 3, 0, inversions},
        };
        return options[field_];
    }
    case Screen::scale: {
        const Setting options[] = {
            {"Mode", &scale_, 0, 1, 0, onOff}, {"Key", &scaleRoot_, 0, 11, 0, roots},
            {"Scale", &scaleMode_, 0, 18, 0, scaleNames}, {"Non-S", &nonScale_, 0, 1, 0, nonScaleModes},
        };
        return options[field_];
    }
    case Screen::pad: {
        constexpr const char* names[] = {"Note#", "CC#", "PC#", "Off C", "On C"};
        return {names[field_], &p[Program::padOffset(target_) + field_], 0, 127, 0, nullptr};
    }
    case Screen::knob: {
        constexpr const char* names[] = {"CC#", "LoVal", "HiVal", "Mode"};
        return {names[field_], &p[Program::knobOffset(target_) + field_], 0, field_ == 3 ? 1 : 127, 0,
                field_ == 3 ? knobModes : nullptr};
    }
    case Screen::pattern: {
        const Setting options[] = {
            {"Patt", &patternEnabled_, 0, 1, 0, onOff}, {"View", &patternView_, 0, 2, 0, patternViews},
            {"Style", &patternRest_, 0, 1, 0, patternStyles}, {"Length", &patternLong_, 0, 1, 0, patternLengths},
            {"Ac Amt", &patternAccent_, 10, 100, 0, nullptr},
        };
        return options[field_];
    }
    default: return {};
    }
}

int settingValue(const Byte* value, int minimum, unsigned tempo)
{
    if (!value) return static_cast<int>(tempo);
    if (minimum < 0 && *value >= 64) return static_cast<int>(*value) - 128;
    return *value;
}

void Controller::adjust(int delta)
{
    if (screen_ == Screen::load || screen_ == Screen::save) {
        candidate_ = static_cast<unsigned>(std::clamp(static_cast<int>(candidate_) + delta, 2, 14));
        return;
    }
    const auto count = settingCount();
    if (!count) return;
    if (!editing_) {
        field_ = static_cast<unsigned>(std::clamp(static_cast<int>(field_) + delta, 0, static_cast<int>(count) - 1));
        return;
    }
    const auto s = setting();
    const int value = std::clamp(settingValue(s.value, s.minimum, tempo_) + delta, s.minimum, s.maximum);
    if (!s.value) { setTempo(value); return; }
    if (s.value == &arp_) { setArp(value); return; }
    if (s.value == &repeat_) { setRepeat(value); return; }
    if (s.value == &octave_) { changeOctave(value - octave_); return; }
    if (s.value == &current_.bytes[0x10] || s.value == &dinSrc_) silence();
    *const_cast<Byte*>(s.value) = static_cast<Byte>(value & 127);
    if (s.value == &keyCurve_) current_.bytes[0x1c] = keyCurve_;
    if (s.value == &pedalSetting_) pedalPolarity_ = value == 0;
    if (s.value == &latch_ && !value) arpKeys_ = keys_;
    if (s.value == &extClock_) resetClock();
    if (s.value == &arpDiv_ || s.value == &arpSwing_ || s.value == &patternEnabled_) resetArpStep();
    if (s.value == &repeatDiv_ || s.value == &arpSwing_) resetRepeatStep();
}

void Controller::enter()
{
    if (screen_ == Screen::save) save(candidate_);
    else if (screen_ == Screen::load) load(candidate_);
    else if (screen_ == Screen::arp && field_ == 9) show(Screen::pattern);
    else if (settingCount() && (screen_ != Screen::global || editable())) editing_ = !editing_;
}

int Controller::hostProfile() const
{
    if (selected_ == 0) return 1;
    if (selected_ == 1) return 0;
    if (selected_ == 15) return 2;
    return -1;
}

View Controller::view() const
{
    constexpr const char* titles[] = {"", "Load Program", "Save To", "Program Edit", "Pad Edit", "Knob Edit",
        "Global", "Arp Setup", "Note Repeat", "Chord Setup", "Scale Setup", "Pattern Edit"};
    const auto options = settingCount();
    const auto s = options ? setting() : Setting{};
    const auto value = options ? settingValue(s.value, s.minimum, tempo_) : 0;
    const char* choice = s.choices ? s.choices[std::clamp(value, s.minimum, s.maximum)] : nullptr;
    const bool selecting = screen_ == Screen::save || screen_ == Screen::load;
    const char* name = selecting ? presets_[candidate_].name() : current_.name();
    const char* hostText = nullptr;
    const std::array<HostLine, 5>* hostLines = nullptr;
    const HostParameter* hostParameter = nullptr;
    const int profile = hostProfile();
    if (screen_ == Screen::home && profile >= 0) {
        if (screenOwner_ == profile + 1) {
            if (hostNames_[profile][0]) name = hostNames_[profile].data();
            const auto& lines = hostLines_[profile];
            if (std::any_of(lines.begin(), lines.end(), [](const auto& line) { return line.text[0]; })) {
                hostLines = &lines;
                hostText = lines[hostLabelRow_[profile]].text.data();
            }
            const auto& parameter = hostParameters_[profile][lastKnob_];
            if (static_cast<std::int32_t>(parameterExpires_ - now_) > 0 &&
                (parameter.name[0] || parameter.value[0])) hostParameter = &parameter;
        }
    }
    if (screen_ == Screen::arp && field_ == 9) choice = "Edit";
    return {name, titles[static_cast<unsigned>(screen_)],
            s.label, choice, hostText, value + s.bias, octave_ - 4, bank_, static_cast<int>(tempo_),
            static_cast<int>((selecting ? candidate_ : selected_) + 1),
            editing_, extClock_ != 0, sustain_, hostLines, hostParameter};
}

std::uint32_t Controller::padRgb(unsigned index) const
{
    if (shift_) {
        const bool selected = (index == 1 && padMode_ == 1) || (index == 2 && padMode_ == 2) ||
            (index == 3 && padMode_ == 0) || (index == 4 && chord_) || (index == 6 && scale_);
        return selected ? 0x00ff00 : 0;
    }
    const auto slot = index + 8 * bank_;
    if (screen_ == Screen::pattern) {
        const auto step = pattern_[slot];
        if (!(step & stepOn)) return 0;
        if (patternView_ == 1 && (step & stepSustain)) return 0x4488ff;
        if (patternView_ == 2 && (step & stepRatchet)) return 0x00ff00;
        return step & stepAccent ? 0xffc000 : 0xff2020;
    }
    const bool on = pads_[index].playing || pads_[index].held;
    const auto& override = hostPadColours_[slot];
    if (override.active) {
        const auto c = on ? override.on : override.off;
        const auto level = ledPercent(hostPadModes_[slot], now_);
        return (((c >> 16) & 255) * level / 100) << 16 |
               (((c >> 8) & 255) * level / 100) << 8 |
               (c & 255) * level / 100;
    }
    const auto p = current_.pad(slot);
    return palette[on ? p.onColour : p.offColour];
}

unsigned Controller::buttonLight(Button button) const
{
    const auto mode = hostButtonModes_[static_cast<unsigned>(button)];
    if (mode != 0xff) return Leds::maxBrightness * ledPercent(mode, now_) / 100;
    switch (button) {
    case Button::octaveDown: return octave_ < 4 ? 24 : 0;
    case Button::octaveUp: return octave_ > 4 ? 24 : 0;
    case Button::arp: return arp_ ? 24 : 0;
    case Button::latch: return (shift_ ? full_ : latch_) ? 24 : 0;
    case Button::noteRepeat: return repeat_ ? 24 : 0;
    case Button::tap: return clockCount_ % pulsesPerQuarter < 8 ? 24 : 0;
    case Button::bank: return 20;
    case Button::daw: return 24;
    default: return heldButtons_[static_cast<unsigned>(button)] ? 24 : 0;
    }
}

void Controller::hostFeedback(unsigned cable, const UsbMidiPacket& packet)
{
    const unsigned activeCable = selected_ < 2 ? selected_ + 1 : selected_ == 15 ? 3u : 0u;
    if (cable != activeCable) return;
    const auto note = packet[2];
    const Byte velocity = (packet[0] & 15) == 9 ? packet[3] & 127 : 0;
    const Byte mode = velocity ? packet[1] & 15 : 16;
    for (unsigned button = 0; button < sizeof buttonControls; ++button) {
        if (note != buttonControls[button] || note == 12 || note == 13) continue;
        hostButtonModes_[button] = mode;
        return;
    }
    for (unsigned bank = 0; bank < 2; ++bank) {
        for (unsigned index = bank * 8; index < bank * 8 + 8; ++index) {
            if (note != current_.pad(index).note) continue;
            const auto colour = palette[velocity];
            hostPadColours_[index] = {colour, colour, true};
            hostPadModes_[index] = mode;
            break;
        }
    }
}

void Controller::setTempo(int bpm)
{
    tempo_ = static_cast<unsigned>(std::clamp(bpm, 30, 300));
    current_.bytes[0x13] = seven(static_cast<int>(tempo_));
}

void Controller::tapTempo()
{
    const unsigned samples = std::clamp<int>(current_.bytes[0x14] - 1, 1, tapIntervals_.size());
    if (tapSeen_) {
        const unsigned interval = now_ - lastTap_;
        if (interval < 2000) {
            tapIntervals_[tapIndex_++ % samples] = std::max(250u, interval);
            if (tapCount_ < samples) ++tapCount_;
            if (tapCount_ >= samples) {
                unsigned total = 0;
                for (unsigned i = 0; i < samples; ++i) total += tapIntervals_[i];
                setTempo(60000 / (total / samples));
            }
        } else tapCount_ = tapIndex_ = 0;
    }
    lastTap_ = now_;
    tapSeen_ = true;
}

void Controller::stopGeneratedNotes()
{
    releaseArp();
    if (repeat_) for (auto& pad : pads_) if (pad.mode == 0) padGate(pad, false);
    if (metronomeSounding_) {
        performance(0x89, 37);
        metronomeSounding_ = false;
    }
}

void Controller::seekRates(unsigned position)
{
    stopGeneratedNotes();
    const auto seek = [position](Byte div, Byte swing, unsigned& pulse, unsigned& interval, bool& even) {
        const unsigned pair = 2 * divisionTicks[div];
        const unsigned first = swingFirst(div, swing);
        pulse = position % pair;
        const bool second = pulse >= first;
        if (second) pulse -= first;
        interval = second ? pair - first : first;
        even = pulse == 0 ? !second : second;
        return (position / pair) * 2 + second + (pulse != 0);
    };
    arpStep_ = arpGrid_ = seek(arpDiv_, arpSwing_, arpPulse_, arpInterval_, arpEven_);
    seek(repeatDiv_, arpSwing_, repeatPulse_, repeatInterval_, repeatEven_);
    clockCount_ = position;
}

void Controller::resetClock()
{
    seekRates(0);
    nextClock_ = clockTime_ * 256u;
    edgeSeen_ = false;
    externalRunning_ = true;
    externalPulses_ = 0;
    externalPeriod_ = 0;
}

void Controller::externalClock(Byte status, unsigned position)
{
    if (!extClock_) return;
    switch (status) {
    case 0xf2:
        seekRates(position * 24);
        edgeSeen_ = false;
        externalPulses_ = 0;
        break;
    case 0xfa: resetClock(); break;
    case 0xfb: externalRunning_ = true; break;
    case 0xfc:
        stopGeneratedNotes();
        externalRunning_ = false;
        edgeSeen_ = false;
        externalPulses_ = 0;
        break;
    case 0xf8: {
        if (!externalRunning_) break;
        if (edgeSeen_) {
            while (externalPulses_) { clockPulse(); --externalPulses_; }
            const auto interval = clockTime_ - externalEdge_;
            if (interval >= 4 && interval <= 50000) externalPeriod_ = (interval / 4) * 256;
        }
        if (!externalPeriod_) externalPeriod_ = pulsePeriodNumerator / tempo_;
        externalEdge_ = clockTime_;
        edgeSeen_ = true;
        clockPulse();
        externalPulses_ = 3;
        nextClock_ = clockTime_ * 256 + externalPeriod_;
        break;
    }
    default: break;
    }
}

void Controller::setArp(bool enabled)
{
    if (enabled == (arp_ != 0)) return;
    for (const auto& n : keys_) keyGate(n, !enabled);
    arpKeys_ = keys_;
    arp_ = enabled;
    resetArpStep();
}

void Controller::setRepeat(bool enabled)
{
    repeat_ = enabled;
    repeatPulse_ = 0;
    repeatEven_ = true;
    for (auto& pad : pads_) {
        if (pad.mode == 0) padGate(pad, !enabled && pad.held);
    }
}

void Controller::resetArpStep()
{
    releaseArp();
    arpPulse_ = arpStep_ = arpGrid_ = 0;
    arpEven_ = true;
}

void Controller::resetRepeatStep()
{
    if (repeat_) for (auto& pad : pads_) if (pad.mode == 0) padGate(pad, false);
    repeatPulse_ = 0;
    repeatEven_ = true;
}

void Controller::performArp(Byte flags, unsigned length, bool ratchet)
{
    if (!(flags & stepOn)) {
        if (!patternRest_) ++arpStep_;
        return;
    }
    struct Candidate { int pitch; Byte velocity; std::uint32_t order; };
    std::array<Candidate, Controls::keyCount * 5> notes{};
    unsigned count = 0;
    for (const auto& notesOnKey : arpKeys_) {
        for (unsigned i = 0; i < notesOnKey.count; ++i) {
            const auto pitch = notesOnKey.pitch[i];
            if (std::any_of(notes.begin(), notes.begin() + count, [pitch](const auto& n) { return n.pitch == pitch; }))
                continue;
            notes[count++] = {pitch, notesOnKey.velocity, notesOnKey.order};
        }
    }
    if (!count) return;
    std::sort(notes.begin(), notes.begin() + count, [this](const auto& lhs, const auto& rhs) {
        return arpMode_ == 4 && lhs.order != rhs.order ? lhs.order < rhs.order : lhs.pitch < rhs.pitch;
    });

    const unsigned total = count * (arpOct_ + 1);
    unsigned step = arpStep_++ % total;
    if (arpMode_ == 1) {
        step = total - 1 - step;
    } else if (arpMode_ == 2 && total > 1) {
        const unsigned period = 2 * (total - 1);
        step = (arpStep_ - 1) % period;
        if (step >= total) step = period - step;
    } else if (arpMode_ == 3) {
        step = (arpStep_ - 1) % (total * 2);
        if (step >= total) step = total * 2 - 1 - step;
    }
    const auto random = [this](unsigned limit) {
        rng_ = rng_ * 1664525u + 1013904223u;
        return (rng_ >> 16) % limit;
    };
    if (arpMode_ == 5 && random(100) < randomPercent_) step = random(total);
    const unsigned octave = 12 * (step / count + (arpMutate_ && random(100) < mutatePercent_));
    const auto play = [&](const Candidate& note) {
        if (note.pitch + octave > 127) return;
        const auto pitch = static_cast<Byte>(note.pitch + octave);
        const auto velocity = seven(note.velocity + ((flags & stepAccent) ? patternAccent_ : 0));
        soundArpNote(pitch, velocity, length);
        if (ratchet) arpRatchet_[pitch] = velocity;
    };
    if (arpMode_ == 6) {
        for (unsigned i = 0; i < count; ++i) play(notes[i]);
    } else play(notes[step % count]);
}

void Controller::clockPulse()
{
    const auto ticksPerStep = [](unsigned div, unsigned swing, bool second) {
        const auto first = swingFirst(div, swing);
        return second ? 2 * divisionTicks[div] - first : first;
    };

    if (arp_) {
        releaseArp(false);
        if (arpPulse_ == 0) {
            arpInterval_ = ticksPerStep(arpDiv_, arpSwing_, !arpEven_);
            arpEven_ = !arpEven_;
            arpRatchet_.fill(0);
            const Byte flags = patternEnabled_ ? pattern_[arpGrid_++ % (patternLong_ ? 16 : 8)] : stepOn;
            const unsigned gate = (flags & stepSustain) ? arpInterval_ * 110 / 100 : arpInterval_ * arpGate_ / 100;
            ratchetAt_ = (flags & stepRatchet) ? arpInterval_ / 2 : 0;
            const auto firstGate = ratchetAt_ ? std::min(ratchetAt_, gate / 2) : gate;
            ratchetLength_ = (flags & stepSustain) ? gate - ratchetAt_ : firstGate;
            performArp(flags, firstGate, ratchetAt_ != 0);
        } else if (arpPulse_ == ratchetAt_) {
            for (unsigned pitch = 0; pitch < arpRatchet_.size(); ++pitch) {
                if (arpRatchet_[pitch]) soundArpNote(pitch, arpRatchet_[pitch], ratchetLength_);
            }
        }
        arpPulse_ = (arpPulse_ + 1) % arpInterval_;
    }
    if (repeat_) {
        if (repeatPulse_ == 0) {
            repeatInterval_ = ticksPerStep(repeatDiv_, arpSwing_, !repeatEven_);
            repeatEven_ = !repeatEven_;
        }
        for (auto& pad : pads_) {
            if (!pad.held || pad.mode != 0) continue;
            if (repeatPulse_ == 0) {
                padGate(pad, false);
                pad.routes = padRoutes();
                padGate(pad, true);
            }
            else if (repeatPulse_ >= std::max(1u, repeatInterval_ * repeatGate_ / 100)) padGate(pad, false);
        }
        repeatPulse_ = (repeatPulse_ + 1) % repeatInterval_;
    }
    if (metronome_ && !extClock_) {
        const auto beat = clockCount_ % pulsesPerQuarter;
        if (beat == 0) {
            performance(0x99, 37, clockCount_ % (4 * pulsesPerQuarter) == 0 ? 120 : 80);
            metronomeSounding_ = true;
        } else if (beat == 8 && metronomeSounding_) {
            performance(0x89, 37);
            metronomeSounding_ = false;
        }
    }
    ++clockCount_;
}

void Controller::advance(std::uint32_t now, std::uint32_t ticks)
{
    now_ = now;
    clockTime_ = ticks;
    if (arpHeld_ && !arpHoldUsed_ && now - arpPress_ >= 500) {
        show(Screen::arp);
        arpHoldUsed_ = true;
    }
    if (repeatHeld_ && !repeatHoldUsed_ && now - repeatPress_ >= 500) {
        show(Screen::repeat);
        repeatHoldUsed_ = true;
    }
    const auto tick = ticks * 256;
    if (extClock_) {
        while (externalPulses_ && static_cast<std::int32_t>(tick - nextClock_) >= 0) {
            clockPulse();
            --externalPulses_;
            nextClock_ += externalPeriod_;
        }
        return;
    }
    const auto period = pulsePeriodNumerator / tempo_;
    if (static_cast<std::int32_t>(tick - nextClock_) >= 0) {
        const auto late = (tick - nextClock_) / period;
        if (late >= 24) {
            seekRates(clockCount_ + late);
            nextClock_ += late * period;
        }
    }
    while (static_cast<std::int32_t>(tick - nextClock_) >= 0) {
        nextClock_ += period;
        clockPulse();
    }
}

} // namespace mpk4::stock
