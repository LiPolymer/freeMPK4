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
constexpr unsigned divisionTicks[] = {24, 16, 12, 8, 6, 4, 3, 2};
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
    0x5ad, 0x56b, 0x4e9, 0x9b3, 0x6cd, 0x9cd, 0x963, 0xdb5, 0x555,
};
constexpr const char* chordModes[] = {"1-3-5", "+7", "+7+9", "Maj7", "Min7", "Dom7"};
constexpr const char* inversions[] = {"None", "1st", "2nd", "3rd"};
constexpr const char* nonScaleModes[] = {"Trans", "Igno"};

Byte seven(int value) { return static_cast<Byte>(std::clamp(value, 0, 127)); }
Byte channel(Byte value) { return value & 15; }

bool isScaleTone(int note, int root, std::uint16_t scale)
{
    return (scale >> ((note - root + 144) % 12)) & 1;
}

int matchScale(int note, int root, std::uint16_t scale, bool ignore)
{
    if (isScaleTone(note, root, scale)) return note;
    if (ignore) return -1;
    for (int step = 1; step < 12; ++step) {
        if (note - step >= 0 && isScaleTone(note - step, root, scale)) return note - step;
        if (note + step <= 127 && isScaleTone(note + step, root, scale)) return note + step;
    }
    return -1;
}

} // namespace

void Controller::begin(const Presets& presets, unsigned index)
{
    presets_ = presets;
    for (unsigned i = 0; i < curves_.size(); ++i)
        std::copy_n(mpk4_key_curve_defaults[i], curves_[i].size(), curves_[i].begin());
    hostPadColours_.fill({});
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
    hostLabels_.fill({});
    hostConnected_.fill(false);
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

void Controller::padMessage(Byte status, int first, int second)
{
    performance(status, first, second);
    if (current_.bytes[0x10e] < 3) send(current_.bytes[0x10e] + 1, status, first, second);
}

void Controller::load(unsigned index)
{
    if (index >= presets_.size()) return;
    selected_ = index;
    activateProgram(presets_[index]);
}

void Controller::activateProgram(const Program& program)
{
    silence();
    current_ = program;
    octave_ = static_cast<Byte>(std::clamp((current_.bytes[0x12] < 64 ? current_.bytes[0x12] : current_.bytes[0x12] - 128) + 4, 0, 8));
    padMode_ = std::min<Byte>(current_.bytes[0x16], 2);
    labelExpires_ = now_;
    keyCurve_ = std::min<Byte>(current_.bytes[0x1c], 2);
    bank_ = 0;
    extClock_ = current_.bytes[0x14] == 4;
    hostPadColours_.fill({});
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
    const int transpose = current_.bytes[0x1b] < 64 ? current_.bytes[0x1b] : current_.bytes[0x1b] - 128;
    int root = static_cast<int>(octave_) * 12 + index + transpose;
    if (root < 0 || root > 127) return notes;
    if (scale_) root = matchScale(root, scaleRoot_, scales[scaleMode_], nonScale_ != 0);
    if (root < 0) return notes;
    if (chord_) root = matchScale(root, chordRoot_, scales[chordScale_], false);

    notes.velocity = velocity;
    notes.pitch[notes.count++] = static_cast<Byte>(root);
    if (!chord_) return notes;

    constexpr unsigned count[] = {3, 4, 5, 4, 4, 4};
    constexpr int interval[3][3] = {{4, 7, 11}, {3, 7, 10}, {4, 7, 10}};
    int pitch = root;
    for (unsigned i = 1; i < count[chordMode_]; ++i) {
        if (chordMode_ >= 3) {
            pitch = root + interval[chordMode_ - 3][i - 1];
        } else if (chordScale_ == 0) {
            constexpr int intervals[] = {0, 4, 7, 10, 14};
            pitch = root + intervals[i];
        } else {
            for (unsigned degree = 0; degree < 2;) {
                ++pitch;
                if (isScaleTone(pitch, chordRoot_, scales[chordScale_])) ++degree;
            }
        }
        if (pitch <= 127) notes.pitch[notes.count++] = static_cast<Byte>(pitch);
    }
    for (unsigned i = 0; i < inversion_ && i < notes.count; ++i)
        if (notes.pitch[i] <= 115) notes.pitch[i] += 12;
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
    const bool alreadyHeld = std::any_of(keys_.begin(), keys_.end(), [](const auto& n) { return n.order; });
    if (arp_ && latch_ && !alreadyHeld) arpKeys_.fill({});
    auto notes = mappedNotes(index, velocity);
    notes.order = ++keyOrder_;
    keys_[index] = notes;
    if (arp_) {
        arpKeys_[index] = notes;
        if (!alreadyHeld) {
            arpPulse_ = 0;
            arpStep_ = 0;
        }
    } else {
        keyGate(notes, true);
    }
}

void Controller::keyUp(unsigned index)
{
    if (!arp_) keyGate(keys_[index], false);
    if (!latch_) arpKeys_[index] = {};
    keys_[index] = {};
}

void Controller::releaseArp()
{
    keyGate(arpOutput_, false);
    arpOutput_ = {};
    if (std::none_of(arpChordSounding_.begin(), arpChordSounding_.end(), [](bool on) { return on; })) return;
    const auto ch = channel(current_.bytes[0x10]);
    for (unsigned pitch = 0; pitch < arpChordSounding_.size(); ++pitch) {
        if (arpChordSounding_[pitch] && sounding_[pitch] && --sounding_[pitch] == 0)
            keyMessage(0x80 | ch, pitch);
    }
    arpChordSounding_.fill(false);
}

void Controller::padGate(PadState& pad, bool on)
{
    if (on == pad.playing) return;
    pad.playing = on;
    if (!on && pad.pressure) {
        pad.pressure = 0;
        if (current_.bytes[0x15] == 1) padMessage(0xd0 | pad.channel, 0, 0);
        else if (current_.bytes[0x15] == 2) padMessage(0xa0 | pad.channel, pad.config.note, 0);
    }
    if (pad.mode == 1) {
        if (on) padMessage(0xc0 | pad.channel, pad.config.program, 0);
    } else if (pad.mode == 2) {
        padMessage(0xb0 | pad.channel, pad.config.cc, on ? pad.velocity : 0);
    } else {
        padMessage((on ? 0x90 : 0x80) | pad.channel, pad.config.note, on ? pad.velocity : 0);
    }
}

void Controller::padDown(unsigned index, Byte velocity)
{
    if (shift_) { shiftPad(index); return; }
    if (screen_ == Screen::program || screen_ == Screen::pad) {
        target_ = bank_ * 8 + index;
        show(Screen::pad);
        return;
    }
    auto& pad = pads_[index];
    if (pad.held) return;
    pad.held = true;
    if (pad.playing && pad.toggled) { padGate(pad, false); return; }
    pad.config = current_.pad(bank_ * 8 + index);
    pad.channel = channel(current_.bytes[0x11]);
    pad.velocity = full_ ? 127 : velocity;
    pad.mode = padMode_;
    pad.toggled = current_.bytes[0x17] != 0 && padMode_ != 1;
    if (repeat_ && padMode_ == 0) repeatPulse_ = 0;
    else padGate(pad, true);
}

void Controller::padUp(unsigned index)
{
    auto& pad = pads_[index];
    pad.held = false;
    if (!pad.toggled || repeat_) padGate(pad, false);
}

void Controller::padPressure(unsigned index, Byte pressure)
{
    auto& pad = pads_[index];
    if (!pad.playing || pad.mode != 0 || repeat_ || !current_.bytes[0x15]) return;
    pad.pressure = pressure;
    if (current_.bytes[0x15] == 1) padMessage(0xd0 | pad.channel, pressure, 0);
    else if (current_.bytes[0x15] == 2) padMessage(0xa0 | pad.channel, pad.config.note, pressure);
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
    for (auto& pad : pads_) { padGate(pad, false); pad = {}; }
}

void Controller::shiftPad(unsigned index)
{
    if (index >= 1 && index <= 3) {
        if (editable()) padMode_ = current_.bytes[0x16] = index == 3 ? 0 : index;
    } else if (index == 4 || index == 6) {
        auto& enabled = index == 4 ? chord_ : scale_;
        enabled ^= 1;
    } else if (index == 5 || index == 7) {
        const auto menu = index == 5 ? Screen::chord : Screen::scale;
        show(screen_ == menu ? Screen::home : menu);
    }
    if (index <= 3) send(selected_ == 1 ? pluginPort : dawPort, 0xb0, 32 + index, 127);
}

void Controller::knob(unsigned index, int delta)
{
    if (arpHeld_) {
        arpHoldUsed_ = true;
        if (index == 7) setTempo(tempo_ + delta);
        else {
            Byte* values[] = {&arpDiv_, &arpSwing_, &arpMode_, &arpOct_, &latch_, &extClock_, &arpGate_};
            const int min[] = {0, 50, 0, 0, 0, 0, 1};
            const int max[] = {7, 75, 6, 3, 1, 1, 99};
            *values[index] = static_cast<Byte>(std::clamp(*values[index] + delta, min[index], max[index]));
            resetRates();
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
    value = static_cast<Byte>(std::clamp(value + delta, config.low, config.high));
    const int relative = delta < 0 ? 128 + std::max(-63, delta) : std::min(63, delta);
    const Byte status = 0xb0 | channel(current_.bytes[0x10]);
    performance(status, config.cc, config.relative ? relative : value);
    const auto route = current_.bytes[0x10d];
    if (route < 3) send(route + 1, status, config.cc, config.relative ? relative : value);
}

void Controller::changeOctave(int delta)
{
    octave_ = static_cast<Byte>(std::clamp(octave_ + delta, 0, 8));
    current_.bytes[0x12] = (octave_ - 4) & 0x7f;
}

void Controller::button(unsigned index, bool down)
{
    using B = Button;
    const auto key = static_cast<B>(index);
    constexpr Byte cc[] = {0xff, 0xff, 0xff, 0xff, 0xff, 82, 0xff, 0xff, 12, 80, 81, 17,
                           0xff, 73, 13, 0xff, 74, 76, 77, 78};
    if (index < sizeof cc && cc[index] < 128) {
        const auto target = current_.bytes[0x112];
        const auto port = cc[index] == 17 ? dawPort : target < 3 ? target + 1 : mainPort;
        send(port, 0xb0, cc[index], down ? 127 : 0);
    }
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
    if (!down) return;
    switch (key) {
    case B::octaveDown:
    case B::octaveUp:
        if (shift_) {
            if (editable()) show(key == B::octaveDown ? Screen::program : Screen::save);
        } else if (heldButtons_[0] && heldButtons_[1]) changeOctave(4 - octave_);
        else changeOctave(key == B::octaveDown ? -1 : 1);
        break;
    case B::latch:
        if (shift_) full_ ^= 1;
        else if ((latch_ ^= 1) == 0) arpKeys_ = keys_;
        break;
    case B::noteRepeat:
        if (shift_) show(Screen::repeat);
        else setRepeat(!repeat_);
        break;
    case B::tap:
        if (shift_) metronome_ ^= 1;
        else if (!extClock_) tapTempo();
        break;
    case B::bank:
        bank_ ^= 1;
        break;
    case B::daw:
        if (shift_) show(Screen::load);
        else if (screen_ != Screen::home) show(Screen::home);
        else load(selected_ == 0 ? 1 : 0);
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
            const auto port = current_.bytes[0x112];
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
    case Screen::arp: return 10;
    case Screen::repeat: return 4;
    case Screen::chord: return 5;
    case Screen::scale: return 4;
    case Screen::pad: return 5;
    case Screen::knob: return 4;
    case Screen::pattern: return pattern_.size();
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
            {"Oct", &octave_, 0, 8, -4, nullptr}, {"KTrns", &p[0x1b], -12, 12, 0, nullptr},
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
        };
        return options[field_];
    }
    case Screen::repeat: {
        const Setting options[] = {
            {"Enable", &repeat_, 0, 1, 0, onOff}, {"Div", &repeatDiv_, 0, 7, 0, divisionNames},
            {"Gate", &repeatGate_, 1, 99, 0, nullptr}, {"Swing", &repeatSwing_, 50, 75, 0, nullptr},
        };
        return options[field_];
    }
    case Screen::chord: {
        const Setting options[] = {
            {"Mode", &chord_, 0, 1, 0, onOff}, {"Type", &chordMode_, 0, 5, 0, chordModes},
            {"Key", &chordRoot_, 0, 11, 0, roots}, {"Scale", &chordScale_, 0, 18, 0, scaleNames},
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
    case Screen::pattern: return {"Step", &pattern_[field_], 0, 1, 0, onOff};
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
    if (s.value == &arpDiv_ || s.value == &repeatDiv_ || s.value == &extClock_) resetRates();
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
    const int profile = hostProfile();
    if (screen_ == Screen::home && profile >= 0) {
        if (hostNames_[profile][0]) name = hostNames_[profile].data();
        if (static_cast<std::int32_t>(labelExpires_ - now_) > 0)
            hostText = hostLabels_[profile][hostLabelRow_[profile]].data();
    }
    const char* parameter = s.label;
    if (screen_ == Screen::arp && field_ == 9) choice = "Edit";
    if (screen_ == Screen::pattern) parameter = editing_ ? "Set step" : "Select step";
    return {name, titles[static_cast<unsigned>(screen_)],
            parameter, choice, hostText, value + s.bias, octave_ - 4, bank_, static_cast<int>(tempo_),
            static_cast<int>((screen_ == Screen::pattern ? field_ : selecting ? candidate_ : selected_) + 1), editing_, extClock_ != 0, sustain_};
}

std::uint32_t Controller::padRgb(unsigned index) const
{
    if (shift_) {
        const bool selected = (index == 1 && padMode_ == 1) || (index == 2 && padMode_ == 2) ||
            (index == 3 && padMode_ == 0) || (index == 4 && chord_) || (index == 6 && scale_);
        return selected ? 0x00ff00 : 0;
    }
    const auto slot = index + 8 * bank_;
    const bool on = pads_[index].playing || pads_[index].held;
    const auto& override = hostPadColours_[slot];
    if (override.active) return on ? override.on : override.off;
    const auto p = current_.pad(slot);
    return palette[on ? p.onColour : p.offColour];
}

unsigned Controller::buttonLight(Button button) const
{
    switch (button) {
    case Button::octaveDown: return octave_ < 4 ? 24 : 0;
    case Button::octaveUp: return octave_ > 4 ? 24 : 0;
    case Button::arp: return arp_ ? 24 : 0;
    case Button::latch: return (shift_ ? full_ : latch_) ? 24 : 0;
    case Button::noteRepeat: return repeat_ ? 24 : 0;
    case Button::tap: return clockCount_ % 24 < 2 ? 24 : 0;
    case Button::bank: return 20;
    case Button::daw: return 24;
    default: return heldButtons_[static_cast<unsigned>(button)] ? 24 : 0;
    }
}

void Controller::setTempo(int bpm)
{
    tempo_ = static_cast<unsigned>(std::clamp(bpm, 30, 300));
    current_.bytes[0x13] = seven(static_cast<int>(tempo_));
    nextClock_ = now_ * 256;
}

void Controller::tapTempo()
{
    if (tapSeen_) {
        const unsigned interval = now_ - lastTap_;
        if (interval >= 200 && interval <= 2000) setTempo((60000 + interval / 2) / interval);
    }
    lastTap_ = now_;
    tapSeen_ = true;
}

void Controller::resetRates()
{
    releaseArp();
    arpPulse_ = repeatPulse_ = arpStep_ = clockCount_ = 0;
    arpEven_ = repeatEven_ = true;
    nextClock_ = now_ * 256;
}

void Controller::setArp(bool enabled)
{
    if (enabled == (arp_ != 0)) return;
    for (const auto& n : keys_) keyGate(n, !enabled);
    arpKeys_ = keys_;
    arp_ = enabled;
    resetRates();
}

void Controller::setRepeat(bool enabled)
{
    repeat_ = enabled;
    repeatPulse_ = 0;
    for (auto& pad : pads_) {
        if (pad.held && pad.mode == 0) padGate(pad, !enabled);
    }
}

void Controller::performArp()
{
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
    } else if (arpMode_ == 5) {
        rng_ = rng_ * 1664525u + 1013904223u;
        step = (rng_ >> 16) % total;
    }
    const unsigned octave = 12 * (step / count);
    if (!pattern_[(arpStep_ - 1) % pattern_.size()]) return;
    if (arpMode_ == 6) {
        const auto ch = channel(current_.bytes[0x10]);
        for (unsigned i = 0; i < count && notes[i].pitch + octave <= 127; ++i) {
            const int pitch = notes[i].pitch + octave;
            arpChordSounding_[pitch] = true;
            if (sounding_[pitch]++ == 0) keyMessage(0x90 | ch, pitch, notes[i].velocity);
        }
        return;
    }
    const auto note = notes[step % count];
    if (note.pitch + octave > 127) return;
    arpOutput_.count = 1;
    arpOutput_.velocity = note.velocity;
    arpOutput_.pitch[0] = static_cast<Byte>(note.pitch + octave);
    keyGate(arpOutput_, true);
}

void Controller::clockPulse()
{
    ++clockCount_;
    const auto ticksPerStep = [](unsigned ticks, unsigned swing, bool second) {
        const auto longStep = std::min(2 * ticks - 1, 2 * ticks * swing / 100);
        return second ? 2 * ticks - longStep : longStep;
    };

    if (arp_) {
        if (arpPulse_ == 0) {
            arpInterval_ = ticksPerStep(divisionTicks[arpDiv_], arpSwing_, !arpEven_);
            arpEven_ = !arpEven_;
            releaseArp();
            performArp();
        } else if (arpPulse_ >= std::max(1u, arpInterval_ * arpGate_ / 100)) releaseArp();
        arpPulse_ = (arpPulse_ + 1) % arpInterval_;
    }
    if (repeat_) {
        if (repeatPulse_ == 0) {
            repeatInterval_ = ticksPerStep(divisionTicks[repeatDiv_], repeatSwing_, !repeatEven_);
            repeatEven_ = !repeatEven_;
        }
        for (auto& pad : pads_) {
            if (!pad.held || pad.mode != 0) continue;
            if (repeatPulse_ == 0) { padGate(pad, false); padGate(pad, true); }
            else if (repeatPulse_ >= std::max(1u, repeatInterval_ * repeatGate_ / 100)) padGate(pad, false);
        }
        repeatPulse_ = (repeatPulse_ + 1) % repeatInterval_;
    }
}

void Controller::advance(std::uint32_t now)
{
    now_ = now;
    if (arpHeld_ && !arpHoldUsed_ && now - arpPress_ >= 500) {
        show(Screen::arp);
        arpHoldUsed_ = true;
    }
    const auto tick = now * 256;
    if (!extClock_ && static_cast<std::int32_t>(tick - nextClock_) >= 0) {
        const auto period = 60000u * 256 / (24 * tempo_);
        if (tick - nextClock_ >= period * 4) nextClock_ = tick;
        nextClock_ += period;
        clockPulse();
        if (metronome_) {
            if (clockCount_ % 24 == 1) performance(0x99, 37, clockCount_ % 96 == 1 ? 120 : 80);
            else if (clockCount_ % 24 == 3) performance(0x89, 37);
        }
    }
}

} // namespace mpk4::stock
