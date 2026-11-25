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
    12, 80, 81, 17, 0xff, 73, 0xff, 0xff, 74, 76, 77, 78};
constexpr Byte buttonFeedbackNotes[] = {0xff, 0xff, 0xff, 0xff, 0xff, 82, 0xff, 0xff,
    0xff, 80, 81, 17, 0xff, 73, 0xff, 0xff, 74, 76, 77, 78};
constexpr unsigned steadyPercent[] = {10, 25, 50, 65, 75, 90, 100};
constexpr unsigned effectDivisor[] = {2, 4, 8, 16, 24};
constexpr unsigned dim = 4;
constexpr unsigned bright = 64;
enum ArpField : unsigned {
    arpEnableField, arpModeField, arpDivisionField, arpOctavesField, arpSwingField, arpMutateField,
    arpMutationField, arpRandomField, arpClockField, arpGateField, arpFreezeField, arpFreezeChannelField,
    arpLatchField, arpFieldCount
};
enum GlobalField : unsigned {
    globalMidiField, globalPadField, globalOctaveField, globalTransposeField, globalTempoField,
    globalTapsField, globalAftertouchField, globalToggleField, globalFullVelocityField,
    globalTransportField, globalCurveField, globalKnobModeField, globalSustainField, globalDinField,
    globalFieldCount
};
constexpr unsigned divisionTicks[] = {96, 64, 48, 32, 24, 16, 12, 8};
constexpr unsigned pulsesPerQuarter = 96;
constexpr unsigned pulsePeriodNumerator = 60u * 50000 * 256 / pulsesPerQuarter;
constexpr const char* divisionNames[] = {"1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T"};
constexpr const char* onOff[] = {"Off", "On"};
constexpr const char* syncModes[] = {"Int", "Ext"};
constexpr const char* dinModes[] = {"USB", "INT"};
constexpr const char* sustainModes[] = {"Norm", "Inv"};
constexpr const char* transportModes[] = {"nOff", "wOff"};
constexpr const char* curves[] = {"Light", "Norm", "Heavy"};
constexpr const char* pressureModes[] = {"Off", "Chan", "Poly"};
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
constexpr Byte stepOn = 1, stepAccent = 2, stepSustain = 4, stepRatchet = 8;

Byte seven(int value) { return static_cast<Byte>(std::clamp(value, 0, 127)); }
Byte channel(Byte value) { return value & 15; }

unsigned ledPercent(Byte mode, std::uint32_t now)
{
    constexpr unsigned periods[] = {40, 80, 160, 320, 480};
    if (mode < 7) return steadyPercent[mode];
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

bool Pattern::valid() const
{
    return saved <= 1 && mode <= 6 && division < 8 && octaves < 4 && swing <= 25 &&
        view <= 2 && rest <= 1 && (length == 8 || length == 16) && accent >= 10 && accent <= 100 &&
        std::all_of(steps.begin(), steps.end(), [](Byte step) { return step < 16; });
}

void Controller::begin(const Presets& presets, unsigned index)
{
    presets_ = presets;
    for (unsigned i = 0; i < curves_.size(); ++i)
        std::copy_n(mpk4_key_curve_defaults[i], curves_[i].size(), curves_[i].begin());
    hostPadColours_.fill({});
    hostPadModes_.fill(6);
    hostButtons_.fill({});
    preferNks_ = false;
    loopShortcut_ = false;
    load(index < programCount ? index : 0);
    hostAutoSelectPending_ = true;
}

void Controller::restorePatterns(const PatternBank& patterns)
{
    for (unsigned i = 0; i < patterns.records.size(); ++i) {
        if (patterns.records[i].valid()) patternBank_.records[i] = patterns.records[i];
    }
    loadPattern(patterns.selected < patterns.records.size() ? patterns.selected : 0);
    patternsDirty_ = false;
}

void Controller::loadPattern(unsigned index)
{
    patternBank_.selected = patternCandidate_ = index;
    pattern_ = patternBank_.records[index];
    arpDiv_ = pattern_.division;
    arpMode_ = pattern_.mode;
    arpOct_ = pattern_.octaves;
    arpSwing_ = 50 + pattern_.swing;
    patternQueued_ = true;
    arpSequenceDirty_ = true;
}

void Controller::selectPattern(unsigned index)
{
    if (patternBank_.selected != index) patternsDirty_ = true;
    loadPattern(index);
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
    for (unsigned profile = 0; profile < hostLines_.size(); ++profile) clearHostDisplay(profile);
    hostButtons_.fill({});
    hostPadModes_.fill(6);
    screenClaim_ = screenOwner_ = padMuteRoute_ = 0;
    hostStates_.fill(HostState::unknown);
    if (!online) hostAutoSelectPending_ = true;
    parameterExpires_ = now_;
    localParameterExpires_ = now_;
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
    if (globals_.din) send(dinPort, status, first, second);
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
    return (usbRoutes & ~muted) | (globals_.din ? 1u << dinPort : 0u);
}

void Controller::load(unsigned index, bool claimScreen)
{
    if (index >= presets_.size()) return;
    hostAutoSelectPending_ = false;
    if (index != selected_) {
        const int profile = hostProfile();
        if (profile >= 0 && selected_ != 0) {
            hostParameters_[profile].fill({});
            for (auto& line : hostLines_[profile]) line.textFromPreviousSelection = true;
        }
        padMuteRoute_ = 0;
    }
    selected_ = index;
    if (index == 1 || index == 15) {
        const bool nks = index == 15;
        if (nks != preferNks_) {
            // A different plugin can send its title before its middle and footer rows.
            // Keep text received while it was in the background, but don't replay older labels.
            for (auto& line : hostLines_[hostProfile()]) {
                if (line.textFromPreviousSelection) line.text.fill(0);
            }
        }
        preferNks_ = nks;
    }
    activateProgram(presets_[index]);
    const Byte profile = hostProfile() + 1;
    if (claimScreen) screenClaim_ = profile;
    // Stock retains the last handshake, but a normal NKS load disables its screen.
    screenOwner_ = claimScreen || (index < 2 && screenClaim_ == profile) ? profile : 0;
    notifyProgramChange(!claimScreen);
}

void Controller::activateProgram(const Program& program)
{
    silence();
    current_ = program;
    if (screen_ == Screen::home) presetTitleAt_ = now_;
    padMode_ = std::min<Byte>(current_.bytes[0x16], 2);
    parameterExpires_ = now_;
    keyCurve_ = std::min<Byte>(current_.bytes[0x1c], 2);
    bank_ = 0;
    resetClock();
    tapSeen_ = false;
    tapCount_ = tapIndex_ = 0;
    hostPadColours_.fill({});
    hostPadModes_.fill(6);
    // Transport lamps retain their feedback and effect phase across program loads.
    for (const auto button : {Button::tap, Button::minus, Button::plus, Button::shift})
        hostButtons_[static_cast<unsigned>(button)] = {};
    for (unsigned i = 0; i < knobValues_.size(); ++i) knobValues_[i] = seven(current_.knob(i).low);
    const unsigned savedTempo = (current_.bytes[0x12] << 7) | current_.bytes[0x13];
    // Older replica saves can contain an octave in the high field.
    const auto bpm = savedTempo <= 300 ? savedTempo : current_.bytes[0x13];
    if (bpm >= 30) setTempo(bpm);
    show(Screen::home);
}

void Controller::save(unsigned index)
{
    const auto& target = index == selected_ ? current_ : presets_[index];
    if (target.bytes[0x18]) {
        show(Screen::saveProtected);
        return;
    }
    // Stock serializes the live tempo just before writing the working preset.
    current_.bytes[0x12] = static_cast<Byte>(tempo_ >> 7);
    current_.bytes[0x13] = static_cast<Byte>(tempo_ & 127);
    presets_[index] = current_;
    dirtyPresets_ |= static_cast<std::uint16_t>(1u << index);
    show(Screen::savePending);
}

int Controller::pendingSave() const
{
    for (unsigned i = 0; i < programCount; ++i) if (dirtyPresets_ & (1u << i)) return static_cast<int>(i);
    return -1;
}

void Controller::saveStarted(unsigned index)
{
    dirtyPresets_ &= static_cast<std::uint16_t>(~(1u << index));
    if (screen_ == Screen::savePending && index == candidate_) show(Screen::saveDone);
}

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

    notes.velocity = current_.bytes[0x19] == 1 ? current_.bytes[0x1a] : velocity;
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

void Controller::keyGate(const Notes& notes, bool on, Byte ch)
{
    auto& voices = sounding_[ch];
    for (unsigned i = 0; i < notes.count; ++i) {
        const auto pitch = notes.pitch[i];
        if (on) {
            if (voices[pitch]++ == 0) keyMessage(0x90 | ch, pitch, notes.velocity);
        } else if (voices[pitch] && --voices[pitch] == 0) {
            keyMessage(0x80 | ch, pitch, 0);
        }
    }
}

void Controller::keyDown(unsigned index, Byte velocity)
{
    if (keys_[index].order) return;
    if (performanceKey(index)) return;
    const bool alreadyHeld = std::any_of(keys_.begin(), keys_.end(), [](const auto& n) { return n.order; });
    if (arp_ && latch_ && !alreadyHeld && !freeze_) arpKeys_.fill({});
    auto notes = mappedNotes(index, velocity);
    notes.order = ++keyOrder_;
    keys_[index] = notes;
    if (arp_ && !freeze_) {
        arpKeys_[index] = notes;
        arpSequenceDirty_ = true;
        if (!alreadyHeld && !extClock_) {
            arpPulse_ = 0;
            arpStep_ = arpGrid_ = 0;
            arpEven_ = true;
            arpGatePending_ = arpTimingDirty_ = false;
        }
    } else {
        keys_[index].directChannel = freeze_ ? freezeChannel_ : channel(current_.bytes[0x10]);
        keyGate(notes, true, keys_[index].directChannel);
    }
}

void Controller::keyUp(unsigned index)
{
    if (!keys_[index].order) return;
    const auto direct = keys_[index].directChannel;
    if (direct < 16) keyGate(keys_[index], false, direct);
    if (!latch_) {
        arpKeys_[index] = {};
        arpSequenceDirty_ = true;
    }
    keys_[index] = {};
}

bool Controller::performanceKey(unsigned index)
{
    if (arpHeld_) {
        arpHoldUsed_ = true;
        if (index < 8) {
            arpDiv_ = index;
            if (screen_ == Screen::arp) field_ = arpDivisionField;
            arpTimingDirty_ = arp_;
        } else if (index < 15) {
            arpMode_ = index - 8;
            if (screen_ == Screen::arp) field_ = arpModeField;
        } else if (index < 19) {
            arpOct_ = index - 15;
            if (screen_ == Screen::arp) field_ = arpOctavesField;
        } else if (index == 19) {
            const auto temporary = temporaryMenu_;
            show(Screen::arp);
            temporaryMenu_ = temporary;
            field_ = arpSwingField;
            editing_ = true;
        } else if (index == 20) {
            patternEnabled_ ^= 1;
            resetArpStep();
        } else if (index == 21) {
            show(Screen::pattern);
        } else if (index == 22) {
            arpMutate_ ^= 1;
            if (screen_ == Screen::arp) field_ = arpMutateField;
        } else if (index == 23) {
            setFreeze(!freeze_);
            if (screen_ == Screen::arp) field_ = arpFreezeField;
        } else if (index == 24) {
            setClockSource(extClock_ ^ 1);
            if (screen_ == Screen::arp) { field_ = arpClockField; editing_ = false; }
        }
        arpFlashStarted_ = now_;
        arpFlashing_ = true;
        return true;
    }
    if (!repeatHeld_) return false;
    repeatHoldUsed_ = true;
    if (index < 8) {
        repeatDiv_ = index;
        if (screen_ == Screen::repeat) field_ = 1;
        resetRepeatStep();
    } else if (index == 24) {
        setClockSource(extClock_ ^ 1);
        if (temporaryMenu_ && screen_ == Screen::repeat) screen_ = Screen::arp;
        if (screen_ == Screen::arp) { field_ = arpClockField; editing_ = false; }
    }
    if (index < 8 || index == 24) {
        repeatFlashStarted_ = now_;
        repeatFlashing_ = true;
    }
    return true;
}

void Controller::releaseArp(bool all)
{
    if (all) {
        arpRatchet_.fill(0);
        arpSustained_.fill(false);
    }
    const auto ch = channel(current_.bytes[0x10]);
    auto& voices = sounding_[ch];
    for (unsigned pitch = 0; pitch < arpSounding_.size(); ++pitch) {
        if (!arpSounding_[pitch] || (!all &&
            (arpSustained_[pitch] || static_cast<std::int32_t>(clockCount_ - arpEnds_[pitch]) < 0))) continue;
        arpSounding_[pitch] = false;
        if (voices[pitch] && --voices[pitch] == 0) keyMessage(0x80 | ch, pitch);
    }
}

void Controller::soundArpNote(Byte pitch, Byte velocity, unsigned length)
{
    const auto end = clockCount_ + std::max(1u, length);
    if (arpSounding_[pitch]) {
        if (arpSustained_[pitch]) return;
        const auto ch = channel(current_.bytes[0x10]);
        if (--sounding_[ch][pitch] == 0) keyMessage(0x80 | ch, pitch);
    }
    arpSounding_[pitch] = true;
    arpEnds_[pitch] = end;
    const auto ch = channel(current_.bytes[0x10]);
    if (sounding_[ch][pitch]++ == 0) keyMessage(0x90 | ch, pitch, velocity);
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
    if (screen_ == Screen::program || screen_ == Screen::pad || screen_ == Screen::knob) {
        target_ = bank_ * 8 + index;
        if (screen_ != Screen::pad) show(Screen::pad);
        return;
    }
    if (shift_) { shiftPad(index); return; }
    if (screen_ == Screen::pattern) {
        const auto slot = bank_ * 8 + index;
        if (field_ >= 5) {
            selectPattern(slot);
            return;
        }
        auto& step = pattern_.steps[slot];
        if (pattern_.view == 0) {
            const unsigned state = !(step & stepOn) ? stepOn : (step & stepAccent) ? 0 : stepOn | stepAccent;
            step = (step & ~(stepOn | stepAccent)) | state;
        } else step ^= pattern_.view == 1 ? stepSustain : stepRatchet;
        return;
    }
    pad.held = true;
    if (pad.playing && pad.toggled) {
        padGate(pad, false);
        if (pad.mode == 2) showPadParameter(pad, 0);
        return;
    }
    pad.index = bank_ * 8 + index;
    pad.config = current_.pad(pad.index);
    pad.channel = channel(current_.bytes[0x11]);
    pad.velocity = full_ ? 127 : velocity;
    pad.mode = current_.bytes[0x111] == 1 ? 0 : padMode_;
    pad.routes = padRoutes();
    pad.toggled = current_.bytes[0x17] != 0 && pad.mode != 1;
    if (!repeat_ || pad.mode != 0) {
        padGate(pad, true);
        showPadParameter(pad, pad.velocity);
    }
}

void Controller::showLocalParameter(const LocalParameter& parameter)
{
    if (screen_ != Screen::home || screenOwner_) return;
    localParameter_ = parameter;
    localParameterExpires_ = now_ + 3000;
}

void Controller::showPadParameter(const PadState& pad, Byte value)
{
    using Kind = LocalParameter::Kind;
    constexpr Kind modes[] = {Kind::padNote, Kind::padProgram, Kind::padCc};
    const auto number = pad.mode == 0 ? pad.config.note : pad.mode == 1 ? pad.config.program : pad.config.cc;
    showLocalParameter({modes[pad.mode], pad.index, static_cast<Byte>(number), value});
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
    if (pad.playing && pad.mode == 0 && pad.pressure && current_.bytes[0x15] == 2)
        showPadParameter(pad, 0);
    if (!pad.toggled || repeat_) padGate(pad, false);
}

void Controller::padPressure(unsigned index, Byte pressure)
{
    auto& pad = pads_[index];
    if (!pad.playing || pad.mode != 0 || repeat_ || !current_.bytes[0x15]) return;
    if (pressure != pad.pressure) showPadParameter(pad, pressure);
    pad.pressure = pressure;
    if (current_.bytes[0x15] == 1) sendRoutes(pad.routes, 0xd0 | pad.channel, pressure, 0);
    else if (current_.bytes[0x15] == 2) sendRoutes(pad.routes, 0xa0 | pad.channel, pad.config.note, pressure);
}

void Controller::silence()
{
    releaseArp();
    const auto ch = channel(current_.bytes[0x10]);
    for (unsigned routeChannel = 0; routeChannel < sounding_.size(); ++routeChannel) {
        for (unsigned note = 0; note < sounding_[routeChannel].size(); ++note) {
            if (sounding_[routeChannel][note]) keyMessage(0x80 | routeChannel, note);
        }
    }
    if (sustain_) performance(0xb0 | ch, 64, 0);
    sustain_ = false;
    sounding_.fill({});
    keys_.fill({});
    arpKeys_.fill({});
    arpSequenceDirty_ = true;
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
        reply(activeHostCable(), 0x2a, &padMode_, 1);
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
    if (arpHeld_ || screen_ == Screen::arp || screen_ == Screen::global) {
        adjustArpKnob(index, delta);
        return;
    }
    if (screen_ == Screen::program || screen_ == Screen::pad || screen_ == Screen::knob) {
        target_ = index;
        if (screen_ != Screen::knob) show(Screen::knob);
        return;
    }
    const auto config = current_.knob(index);
    if (config.mode > 1) return;
    auto& value = knobValues_[index];
    const auto next = static_cast<Byte>(std::clamp(value + delta, config.low, std::max(config.low, config.high)));
    const int relative = delta < 0 ? 128 + std::max(-63, delta) : std::min(63, delta);
    const auto data = static_cast<Byte>(config.mode == 1 ? relative : next);
    if (config.mode == 1 || next != value) {
        value = next;
        const auto route = current_.bytes[0x10f];
        if (globals_.din) send(dinPort, 0xb0, config.cc, data);
        if (route == 0 || route == 2 || route == 3) send(mainPort, 0xb0, config.cc, data);
        if (route >= 1 && route <= 3) send(route, 0xb0, config.cc, data);
    }
    const int profile = hostProfile();
    if (screen_ == Screen::home && selected_ == 0 && screenOwner_ == profile + 1 &&
        hostParameters_[profile][index].name[0]) {
        lastKnob_ = index;
        parameterExpires_ = now_ + 3000;
    }
    using Kind = LocalParameter::Kind;
    const auto kind = config.mode == 1 ? Kind::knobRelative : Kind::knobAbsolute;
    const auto* name = reinterpret_cast<const char*>(current_.bytes.data() + Program::knobOffset(index) + 4);
    showLocalParameter({kind, static_cast<Byte>(index), static_cast<Byte>(config.cc), data, name});
}

void Controller::setKnobMode(Byte mode)
{
    for (unsigned i = 0; i < knobValues_.size(); ++i)
        current_.bytes[Program::knobOffset(i) + 3] = mode;
}

void Controller::adjustArpKnob(unsigned index, int delta)
{
    // Stock accumulates 2-degree steps and restarts the count on reversal.
    if (shift_) delta = delta > 0 ? delta / 4 : -((-delta + 3) / 4);
    if (!delta) return;
    if (arpKnobTravel_ && (arpKnobTravel_ < 0) != (delta < 0)) {
        arpKnobTravel_ = delta < 0 ? -1 : 0;
        return;
    }
    arpKnobTravel_ += delta;
    constexpr int thresholds[] = {11, 6, 11, 11, 11, 11, 4, 4};
    const auto threshold = thresholds[index];
    if (arpKnobTravel_ < threshold && arpKnobTravel_ > -threshold) return;
    arpKnobTravel_ = 0;
    const int step = delta > 0 ? 1 : -1;
    const bool tempo = index == 7;
    const auto screen = tempo ? Screen::global : Screen::arp;
    constexpr unsigned fields[] = {arpDivisionField, arpSwingField, arpModeField, arpOctavesField,
        arpLatchField, arpClockField, arpGateField, globalTempoField};

    const auto target = setting(screen, fields[index]);
    const int value = target.value ? *target.value : static_cast<int>(tempo_);
    // K8 selects Global / Tempo even if it has hit the tempo limit.
    if (!tempo && std::clamp(value + step, target.minimum, target.maximum) == value) return;
    screen_ = screen;
    field_ = fields[index];
    editing_ = true;
    if (arpHeld_) arpHoldUsed_ = true;
    adjustSetting(target, step);
}

void Controller::changeOctave(int delta)
{
    const auto next = static_cast<Byte>(std::clamp(octave_ + delta, 0, 8));
    if (next == octave_) return;
    octave_ = next;
    octaveFlashStarted_ = now_;
    octaveFlashing_ = octave_ != 4;
}

void Controller::setClockSource(Byte source)
{
    if (extClock_ == source) return;
    extClock_ = source;
    resetClock();
}

void Controller::initPedal(bool high)
{
    pedalKnown_ = true;
    pedalHigh_ = high;
    sustain_ = pedalHigh_ == (globals_.pedal != 0);
}

void Controller::updateSustain()
{
    const bool pressed = pedalHigh_ == (globals_.pedal != 0);
    if (!pedalKnown_ || sustain_ == pressed) return;
    sustain_ = pressed;
    performance(0xb0 | channel(current_.bytes[0x10]), 64, sustain_ ? 127 : 0);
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
        if (!shift_ && control >= 76 && control <= 78 && globals_.din)
            send(dinPort, 0xb0, control, value);
        send(dawPort, 0xb0, control, value);
    } else {
        const auto route = current_.bytes[0x10d];
        send(route < 3 ? route + 1 : mainPort, 0xb0, control, value);
    }
}

void Controller::button(unsigned index, bool down)
{
    if (index >= heldButtons_.size()) return;
    using B = Button;
    const auto key = static_cast<B>(index);
    if (key == B::encoder) {
        // Stock latches the press's destination even if a menu closes before release.
        if (down) {
            encoderCcHeld_ = screen_ == Screen::home;
            if (!encoderCcHeld_) enter();
        }
        if (encoderCcHeld_) buttonCc(13, down);
        if (!down) encoderCcHeld_ = false;
        return;
    }
    const bool loop = key == B::loop;
    if (loop && down) loopShortcut_ = shift_;
    if (index < sizeof buttonControls && buttonControls[index] < 128 && (!loop || !loopShortcut_))
        buttonCc(buttonControls[index], down);
    if (loop && !down) loopShortcut_ = false;
    heldButtons_[index] = down;
    if (key == B::shift) {
        shift_ = down;
        hostButtons_[index] = {};
        return;
    }
    if (key == B::arp || key == B::noteRepeat) {
        const bool arp = key == B::arp;
        const auto menu = arp ? Screen::arp : Screen::repeat;
        auto& held = arp ? arpHeld_ : repeatHeld_;
        auto& used = arp ? arpHoldUsed_ : repeatHoldUsed_;
        auto& started = arp ? arpPress_ : repeatPress_;
        if (down && shift_) {
            show(menu);
        } else if (down) {
            held = true;
            used = false;
            started = now_;
            if (screen_ == Screen::home) {
                show(menu);
                temporaryMenu_ = true;
            }
        } else if (held) {
            held = false;
            if (!used && now_ - started < 500) {
                if (arp) setArp(!arp_);
                else setRepeat(!repeat_);
            }
            if (temporaryMenu_ && (screen_ == menu || screen_ == Screen::arp ||
                (arp && screen_ == Screen::global))) show(Screen::home);
        }
        return;
    }
    if (!down) return;
    switch (key) {
    case B::octaveDown:
    case B::octaveUp:
        if (shift_) {
            if (key == B::octaveUp) show(Screen::save);
            else show(current_.bytes[0x18] ? Screen::editProtected : Screen::program);
        } else {
            changeOctave(heldButtons_[0] && heldButtons_[1] ? 4 - octave_ : key == B::octaveDown ? -1 : 1);
            reply(pluginPort, 0x3b, &octave_, 1);
        }
        break;
    case B::latch:
        if (shift_) full_ ^= 1;
        else if ((latch_ ^= 1) == 0) {
            setFreeze(false);
            arpKeys_ = keys_;
            arpSequenceDirty_ = true;
        }
        break;
    case B::tap:
        if (shift_) {
            metronome_ ^= 1;
            hostButtons_[index] = {};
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
        if (arpHeld_) arpHoldUsed_ = true;
        if (repeatHeld_) repeatHoldUsed_ = true;
        if (shift_) show(Screen::load);
        else if (screen_ != Screen::home) show(Screen::home);
        else load(selected_ == 1 || selected_ == 15 ? 0 : pluginProgram());
        break;
    case B::loop:
        if (loopShortcut_) show(Screen::global);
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
    case InputKind::buttonDown: button(index, true); break;
    case InputKind::buttonUp: button(index, false); break;
    case InputKind::knob: if (index < knobValues_.size()) knob(index, event.delta); break;
    case InputKind::encoder:
        if (screen_ == Screen::home) {
            const auto port = current_.bytes[0x10d];
            const int delta = std::clamp<int>(event.delta, -63, 63);
            if (delta) send(port < 3 ? port + 1 : mainPort, 0xb0, 14, delta > 0 ? delta : 128 + delta);
        } else adjust(event.delta);
        break;
    case InputKind::wheel: {
        if (index >= wheelValues_.size()) break;
        const bool pitch = index == static_cast<Byte>(Wheel::pitch);
        const auto value = static_cast<std::uint16_t>(
            pitch ? std::clamp(event.delta + 8192, 0, 16383) : std::clamp<int>(event.delta, 0, 127));
        if (pitch) performance(0xe0 | ch, value & 127, value >> 7);
        else performance(0xb0 | ch, 1, value);
        if (wheelValues_[index] != value) {
            wheelValues_[index] = value;
            using Kind = LocalParameter::Kind;
            showLocalParameter({pitch ? Kind::pitch : Kind::modulation, index, 0, value});
        }
        break;
    }
    case InputKind::pedal: {
        if (!pedalKnown_) { initPedal(event.value); break; }
        pedalHigh_ = event.value;
        updateSustain();
        break;
    }
    default: break;
    }
}

void Controller::show(Screen screen)
{
    screen_ = screen;
    temporaryMenu_ = false;
    arpKnobTravel_ = 0;
    field_ = 0;
    editing_ = false;
    localParameterExpires_ = now_;
    parameterExpires_ = now_;
    if (screen == Screen::home || screen == Screen::load || screen == Screen::save)
        presetTitleAt_ = now_;
    if (screen == Screen::saveDone || screen == Screen::saveProtected || screen == Screen::editProtected)
        screenExpires_ = now_ + 2000;
    if (screen == Screen::load || screen == Screen::save)
        candidate_ = selected_;
    if (screen == Screen::pattern) patternSave_ = 0;
}

unsigned Controller::settingCount() const
{
    switch (screen_) {
    case Screen::global: return globalFieldCount;
    case Screen::arp: return arpFieldCount;
    case Screen::repeat: return 2;
    case Screen::chord: return 6;
    case Screen::scale: return 4;
    case Screen::pad: return 6;
    case Screen::knob: return 4;
    case Screen::pattern: return 7;
    default: return 0;
    }
}

Controller::Setting Controller::setting(Screen screen, unsigned field) const
{
    const auto& p = current_.bytes;
    switch (screen) {
    case Screen::global: {
        const Setting options[] = {
            {"MidiCh", &p[0x10], 0, 15, 1, nullptr}, {"PadCh", &p[0x11], 0, 15, 1, nullptr},
            {"Oct", &octave_, 0, 8, -4, nullptr}, {"KTrns", &transpose_, -12, 12, 0, nullptr},
            {"Tempo", nullptr, 30, 240, 0, nullptr}, {"Taps", &p[0x14], 2, 4, 0, nullptr},
            {"Aft", &p[0x15], 0, 2, 0, pressureModes}, {"Toggle", &p[0x17], 0, 1, 0, onOff},
            {"FullVel", &p[0x19], 0, 1, 0, onOff}, {"Trnspt", &p[0x1b], 0, 1, 0, transportModes},
            {"KbdCrv", &keyCurve_, 0, 2, 0, curves},
            {"KnobM", &p[Program::knobOffset(0) + 3], 0, 1, 0, knobModes},
            {"Sust", &globals_.pedal, 0, 1, 0, sustainModes}, {"DINsrc", &globals_.din, 0, 1, 0, dinModes},
        };
        static_assert(std::size(options) == globalFieldCount);
        return options[field];
    }
    case Screen::arp: {
        const Setting options[] = {
            {"Enable", &arp_, 0, 1, 0, onOff}, {"MODE", &arpMode_, 0, 6, 0, arpModes},
            {"DIV", &arpDiv_, 0, 7, 0, divisionNames}, {"OCT", &arpOct_, 0, 3, 1, nullptr},
            {"SWING", &arpSwing_, 50, 75, 0, nullptr, "%"}, {"Mutate", &arpMutate_, 0, 1, 0, onOff},
            {"Mut%", &mutatePercent_, 0, 99, 0, nullptr, "%"}, {"Rnd%", &randomPercent_, 1, 99, 0, nullptr, "%"},
            {"Clock", &extClock_, 0, 1, 0, syncModes}, {"GATE", &arpGate_, 10, 99, 0, nullptr, "%"},
            {"Freeze", &freeze_, 0, 1, 0, onOff}, {"FrzCh#", &freezeChannel_, 0, 15, 1, nullptr},
            {"LATCH", &latch_, 0, 1, 0, onOff},
        };
        return options[field];
    }
    case Screen::repeat: {
        const Setting options[] = {
            {"Enable", &repeat_, 0, 1, 0, onOff}, {"DIV", &repeatDiv_, 0, 7, 0, divisionNames},
        };
        return options[field];
    }
    case Screen::chord: {
        const Setting options[] = {
            {"Mode", &chord_, 0, 1, 0, onOff}, {"Type", &chordMode_, 0, 5, 0, chordModes},
            {"Key", &scaleRoot_, 0, 11, 0, roots}, {"Scale", &scaleMode_, 0, 18, 0, scaleNames},
            {"Inv", &inversion_, 0, 3, 0, inversions}, {"Non-S", &nonScale_, 0, 1, 0, nonScaleModes},
        };
        return options[field];
    }
    case Screen::scale: {
        const Setting options[] = {
            {"Mode", &scale_, 0, 1, 0, onOff}, {"Key", &scaleRoot_, 0, 11, 0, roots},
            {"Scale", &scaleMode_, 0, 18, 0, scaleNames}, {"Non-S", &nonScale_, 0, 1, 0, nonScaleModes},
        };
        return options[field];
    }
    case Screen::pad: {
        if (field == 0) return {"MidiCh", &p[0x11], 0, 15, 1, nullptr};
        constexpr const char* names[] = {"Note#", "PC#", "CC#", "Off C", "On C"};
        constexpr unsigned offsets[] = {0, 2, 1, Program::padOffColourOffset, Program::padOnColourOffset};
        return {names[field - 1], &p[Program::padOffset(target_) + offsets[field - 1]], 0, 127, 0, nullptr};
    }
    case Screen::knob: {
        constexpr const char* names[] = {"CC#", "LoVal", "HiVal", "Mode"};
        return {names[field], &p[Program::knobOffset(target_) + field], 0, field == 3 ? 1 : 127, 0,
                field == 3 ? knobModes : nullptr};
    }
    case Screen::pattern: {
        const Setting options[] = {
            {"Patt", &patternEnabled_, 0, 1, 0, onOff}, {"View", &pattern_.view, 0, 2, 0, patternViews},
            {"Style", &pattern_.rest, 0, 1, 0, patternStyles}, {"Length", &pattern_.length, 8, 16, 0, nullptr},
            {"Ac Amt", &pattern_.accent, 10, 100, 0, nullptr},
            {"Patt#", &patternCandidate_, 0, 15, 1, nullptr}, {"Save?", &patternSave_, 0, 1, 0, nullptr},
        };
        return options[field];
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
    if (arpHeld_ && screen_ == Screen::arp) arpHoldUsed_ = true;
    if (repeatHeld_ && screen_ == Screen::repeat) repeatHoldUsed_ = true;
    if (screen_ == Screen::load || screen_ == Screen::save) {
        const int limit = screen_ == Screen::save || candidate_ == 15 ? 15 : 14;
        const auto previous = candidate_;
        candidate_ = static_cast<unsigned>(std::clamp(static_cast<int>(candidate_) + delta, 0, limit));
        if (candidate_ != previous) presetTitleAt_ = now_;
        return;
    }
    const auto count = settingCount();
    if (!count) return;
    if (!editing_) {
        field_ = static_cast<unsigned>(std::clamp(static_cast<int>(field_) + delta, 0, static_cast<int>(count) - 1));
        return;
    }
    adjustSetting(setting(screen_, field_), delta);
}

void Controller::adjustSetting(const Setting& s, int delta)
{
    // The stock Global encoder only guards PadCh in DAW and Plugin.
    if (screen_ == Screen::global && s.value == &current_.bytes[0x11] && selected_ < 2) return;
    const int value = s.value == &pattern_.length ? (delta > 0 ? 16 : 8) :
        std::clamp(settingValue(s.value, s.minimum, tempo_) + delta, s.minimum, s.maximum);
    if (!s.value) { setTempo(value); return; }
    if (s.value == &arp_) { setArp(value); return; }
    if (s.value == &repeat_) { setRepeat(value); return; }
    if (s.value == &freeze_) { setFreeze(value); return; }
    if (s.value == &octave_) { changeOctave(value - octave_); return; }
    if (s.value == &extClock_) { setClockSource(value); return; }
    if (s.value == &current_.bytes[Program::knobOffset(0) + 3] && screen_ == Screen::global) {
        if (value != *s.value) setKnobMode(value);
        return;
    }
    const bool changed = value != *s.value;
    if (s.value == &current_.bytes[0x14] && changed) {
        tapSeen_ = false;
        tapCount_ = tapIndex_ = 0;
    }
    if (s.value == &current_.bytes[0x10] || s.value == &current_.bytes[0x11] ||
        (s.value == &globals_.din && value != globals_.din)) silence();
    *const_cast<Byte*>(s.value) = static_cast<Byte>(value & 127);
    if (changed && screen_ == Screen::knob && usbOnline_) {
        // Stock Knob Edit uses this legacy index for both the ID and payload lookup.
        const Byte index = static_cast<Byte>(0x27 + 4 * target_ + field_);
        const Byte payload[] = {0, index, *parameter(index)};
        reply(activeHostCable(), 0x6a, payload, sizeof payload);
    }
    if (s.value == &keyCurve_) current_.bytes[0x1c] = keyCurve_;
    if (s.value == &globals_.pedal) updateSustain();
    if (s.value == &latch_ && !value) { setFreeze(false); arpKeys_ = keys_; arpSequenceDirty_ = true; }
    if (changed && (s.value == &arpDiv_ || s.value == &arpSwing_)) arpTimingDirty_ = arp_;
    if (changed && s.value == &patternEnabled_) resetArpStep();
    if (changed && (s.value == &repeatDiv_ || s.value == &arpSwing_)) resetRepeatStep();
}

void Controller::enter()
{
    if (arpHeld_ && screen_ == Screen::arp) arpHoldUsed_ = true;
    if (repeatHeld_ && screen_ == Screen::repeat) repeatHoldUsed_ = true;
    if (screen_ == Screen::save) save(candidate_);
    else if (screen_ == Screen::load) load(candidate_);
    else if (screen_ == Screen::pattern && field_ == 5 && editing_) {
        if (patternCandidate_ != patternBank_.selected) selectPattern(patternCandidate_);
        editing_ = false;
    } else if (screen_ == Screen::pattern && field_ == 6 && editing_) {
        if (patternSave_) {
            pattern_.saved = 1;
            pattern_.division = arpDiv_;
            pattern_.mode = arpMode_;
            pattern_.octaves = arpOct_;
            pattern_.swing = arpSwing_ - 50;
            patternBank_.records[patternBank_.selected] = pattern_;
            patternsDirty_ = true;
        }
        patternSave_ = 0;
        editing_ = false;
    }
    else if (settingCount()) {
        if (screen_ == Screen::global && editing_) {
            if (field_ == globalSustainField) savedGlobals_.pedal = globals_.pedal;
            if (field_ == globalDinField) savedGlobals_.din = globals_.din;
        }
        editing_ = !editing_;
    }
}

unsigned Controller::activeHostCable() const
{
    return selected_ < 2 ? selected_ + 1 : selected_ == 15 ? 3u : mainPort;
}

int Controller::hostProfile() const
{
    if (selected_ == 0) return 1;
    if (selected_ == 1) return 0;
    if (selected_ == 15) return 2;
    return -1;
}

unsigned Controller::pluginProgram() const
{
    const bool sic = hostStates_[0] == HostState::available;
    const bool nks = hostStates_[2] == HostState::available;
    return nks && (preferNks_ || !sic) ? 15 : 1;
}

void Controller::clearHostDisplay(unsigned profile)
{
    hostLines_[profile].fill({});
    hostParameters_[profile].fill({});
    hostLabelRow_[profile] = 0;
    hostNameVisible_[profile] = false;
}

void Controller::hideHostDisplay(unsigned profile)
{
    for (auto& line : hostLines_[profile]) line.visible = false;
    hostParameters_[profile].fill({});
    if (profile == static_cast<unsigned>(hostProfile())) parameterExpires_ = now_;
}

View Controller::view() const
{
    constexpr const char* titles[] = {"", "Load Program", "Save To", "Program Edit", "Pad Edit", "Knob Edit",
        "Global", "Arp Setup", "Note Repeat", "Chord Setup", "Scale Setup", "Pattern Edit",
        "Save Program", "Save Program", "Save Program", "Program Edit"};
    const auto options = settingCount();
    const auto s = options ? setting(screen_, field_) : Setting{};
    const auto previous = options && field_ ? setting(screen_, field_ - 1) : Setting{};
    const auto next = field_ + 1 < options ? setting(screen_, field_ + 1) : Setting{};
    const auto value = options ? settingValue(s.value, s.minimum, tempo_) : 0;
    const auto choiceText = [this](const Setting& item, int raw) -> const char* {
        if (item.value == &patternSave_) return patternSave_ ? "Yes" : "No";
        return item.choices ? item.choices[std::clamp(raw, item.minimum, item.maximum)] : nullptr;
    };
    const auto adjacent = next.label ? next : previous;
    const auto adjacentValue = adjacent.label ? settingValue(adjacent.value, adjacent.minimum, tempo_) : 0;
    const MenuNeighbour neighbour{adjacent.label, choiceText(adjacent, adjacentValue), adjacent.unit,
                                  adjacentValue + adjacent.bias, !next.label};
    const bool selecting = screen_ == Screen::save || screen_ == Screen::load;
    const char* name = selecting ? presets_[candidate_].name() : current_.name();
    const char* hostText = nullptr;
    const std::array<HostLine, 5>* hostLines = nullptr;
    const HostParameter* hostParameter = nullptr;
    const int profile = hostProfile();
    if (screen_ == Screen::home && profile >= 0) {
        if (screenOwner_ == profile + 1) {
            const auto& lines = hostLines_[profile];
            if (std::any_of(lines.begin(), lines.end(), [](const auto& line) { return line.visible; })) {
                hostLines = &lines;
                const auto& label = lines[hostLabelRow_[profile]];
                if (label.visible) hostText = label.text.data();
            }
            const auto& parameter = hostParameters_[profile][lastKnob_];
            if (selected_ == 0 && parameter.name[0] && static_cast<std::int32_t>(parameterExpires_ - now_) > 0)
                hostParameter = &parameter;
            // The local DAW home uses the loaded program name until host content is drawn.
            if ((selected_ != 0 || hostLines) &&
                hostNameVisible_[profile] && hostNames_[profile][0]) name = hostNames_[profile].data();
        }
    }
    const LocalParameter* localParameter = nullptr;
    if (screen_ == Screen::home && !screenOwner_ && static_cast<std::int32_t>(localParameterExpires_ - now_) > 0)
        localParameter = &localParameter_;
    const char* message = nullptr;
    switch (screen_) {
    case Screen::load: message = "Press to load"; break;
    case Screen::save: message = "Press to save"; break;
    case Screen::program: message = "Select a pad or knob"; break;
    case Screen::savePending: message = "Saving..."; break;
    case Screen::saveDone: message = "Preset saved"; break;
    case Screen::saveProtected:
    case Screen::editProtected: message = "Preset is protected"; break;
    default: break;
    }
    return {name, titles[static_cast<unsigned>(screen_)],
            s.label, choiceText(s, value), hostText, previous.label, next.label, value + s.bias, octave_ - 4,
            bank_, static_cast<int>(tempo_),
            static_cast<int>((selecting ? candidate_ : selected_) + 1),
            editing_, extClock_ != 0, sustain_, now_, hostLines, hostParameter,
            localParameter, message, s.unit, screen_, static_cast<int>(target_), neighbour,
            field_, options, presetTitleAt_};
}

std::uint32_t Controller::padRgb(unsigned index) const
{
    if (shift_) {
        const bool selected = (index == 1 && padMode_ == 1) || (index == 2 && padMode_ == 2) ||
            (index == 3 && padMode_ == 0) || (index == 4 && chord_) || (index == 6 && scale_) ||
            (index == 5 && screen_ == Screen::chord) || (index == 7 && screen_ == Screen::scale);
        return selected ? palette[64] : 0;
    }
    const auto slot = index + 8 * bank_;
    if (screen_ == Screen::pattern) {
        if (field_ >= 5) return patternBank_.records[slot].saved ? 0xff4c87 :
            slot == patternCandidate_ ? 0x00ff00 : 0;
        const auto step = pattern_.steps[slot];
        if (!(step & stepOn)) return 0;
        if (pattern_.view == 1 && (step & stepSustain)) return 0x4488ff;
        if (pattern_.view == 2 && (step & stepRatchet)) return 0x00ff00;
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

unsigned Controller::buttonLight(Button button, bool secondColour) const
{
    const auto pwm = [](unsigned level) { return level * Leds::maxBrightness / bright; };
    if (button == Button::bank) return secondColour == (bank_ != 0) ? pwm(bright) : 0;
    if (button == Button::daw) {
        // The BSP's first leg is chain bit 0x27. DAW and User use bit 0x26.
        if (secondColour != (selected_ != 1 && selected_ != 15)) return 0;
        return pwm(selected_ <= 1 ? bright : dim);
    }
    if (secondColour) return 0;
    const auto& feedback = hostButtons_[static_cast<unsigned>(button)];
    if (feedback.mode != 0xff) return pwm(feedback.level);
    switch (button) {
    case Button::octaveDown:
    case Button::octaveUp: {
        const int offset = button == Button::octaveDown ? 4 - octave_ : octave_ - 4;
        if (offset <= 0) return pwm(dim);
        const unsigned phase = (now_ - octaveFlashStarted_) / 250;
        return !octaveFlashing_ || phase >= static_cast<unsigned>(2 * offset) || phase % 2 ? pwm(bright) : 0;
    }
    case Button::arp: {
        const auto phase = (now_ - arpFlashStarted_) / 100;
        if (arpFlashing_ && phase < 6) return phase % 2 ? pwm(bright) : 0;
        return pwm(arp_ ? bright : dim);
    }
    case Button::latch: return pwm((shift_ ? full_ : latch_) ? bright : dim);
    case Button::noteRepeat: {
        const auto phase = (now_ - repeatFlashStarted_) / 100;
        if (repeatFlashing_ && phase < 6) return phase % 2 ? pwm(bright) : 0;
        return pwm(repeat_ ? bright : dim);
    }
    case Button::tap:
        return pwm((tapFlashing_ && now_ - tapFlashStarted_ < 100) || metronome_ ? bright : dim);
    case Button::shift: return pwm(shift_ ? bright : dim);
    case Button::encoder: return 0;
    default: return pwm(dim);
    }
}

void Controller::advanceButtonLights()
{
    if (octaveFlashing_ && now_ - octaveFlashStarted_ >= 2000) octaveFlashing_ = false;
    if (tapFlashing_ && now_ - tapFlashStarted_ >= 100) tapFlashing_ = false;
    if (arpFlashing_ && now_ - arpFlashStarted_ >= 600) arpFlashing_ = false;
    if (repeatFlashing_ && now_ - repeatFlashStarted_ >= 600) repeatFlashing_ = false;
    const unsigned wholeNote = 12000000u / tempo_;  // 20-us ticks
    for (auto& feedback : hostButtons_) {
        const unsigned mode = feedback.mode;
        if (mode >= 11 && mode <= 15) {
            if (clockTime_ - feedback.cycle <= feedback.interval) continue;
            feedback.cycle = clockTime_;
            feedback.level = feedback.level ? 0 : bright;
            if (!feedback.level) feedback.interval = (wholeNote / 2) / effectDivisor[15 - mode];
        } else if (mode >= 7 && mode <= 10 && clockTime_ - feedback.step >= 50) {
            feedback.step = clockTime_;
            if (feedback.rising) {
                if (++feedback.level == bright) feedback.rising = false;
            } else if (feedback.level > 16) {
                --feedback.level;
            } else if (clockTime_ - feedback.cycle > feedback.interval) {
                feedback.cycle = clockTime_;
                feedback.interval = wholeNote / effectDivisor[10 - mode];
                feedback.rising = true;
            }
        }
    }
}

void Controller::hostFeedback(unsigned cable, const UsbMidiPacket& packet)
{
    if (cable != activeHostCable()) return;
    const auto note = packet[2];
    const Byte velocity = (packet[0] & 15) == 9 ? packet[3] & 127 : 0;
    const Byte mode = velocity ? packet[1] & 15 : 16;
    for (unsigned button = 0; button < sizeof buttonFeedbackNotes; ++button) {
        if (note != buttonFeedbackNotes[button]) continue;
        auto& feedback = hostButtons_[button];
        const unsigned wholeNote = 12000000u / tempo_;
        const auto previousStep = feedback.step;
        feedback = {};
        feedback.mode = mode;
        feedback.cycle = clockTime_;
        feedback.step = previousStep;
        if (mode < 7) feedback.level = bright * steadyPercent[mode] / 100;
        else if (mode <= 10) {
            feedback.level = 16;
            feedback.rising = true;
            feedback.interval = wholeNote / effectDivisor[10 - mode];
        } else if (mode <= 15) feedback.interval = (wholeNote / 2) / effectDivisor[15 - mode];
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
    arpTimingDirty_ = arpGatePending_ = false;
    mutateCarry_ = randomCarry_ = 0;
    arpSequenceDirty_ = true;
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
    tapFlashing_ = false;
    nextClock_ = clockTime_ * 256u;
    externalRunning_ = false;
    skipFirstClock_ = false;
    externalPulses_ = 0;
}

void Controller::externalClock(Byte status, unsigned position)
{
    if (!extClock_) return;
    const auto edge = [this] {
        externalEdge_ = clockTime_;
        externalRunning_ = true;
        clockPulse();
        externalPulses_ = 3;
        nextClock_ = clockTime_ * 256 + externalPeriod_;
    };
    constexpr unsigned initialPeriod = pulsePeriodNumerator / 120;
    switch (status) {
    case 0xf2:
        for (auto& feedback : hostButtons_) feedback.cycle = clockTime_;
        seekRates(position * 24);
        externalPeriod_ = initialPeriod;
        edge();
        break;
    case 0xfa:
        for (auto& feedback : hostButtons_) feedback.cycle = clockTime_;
        resetClock();
        externalPeriod_ = initialPeriod;
        skipFirstClock_ = true;
        edge();
        break;
    case 0xfc:
        stopGeneratedNotes();
        externalRunning_ = false;
        externalPulses_ = 0;
        break;
    case 0xf8: {
        if (skipFirstClock_) {
            skipFirstClock_ = false;
            break;
        }
        if (!externalRunning_) {
            seekRates(0);
            externalPeriod_ = initialPeriod;
        } else {
            while (externalPulses_) {
                clockPulse();
                --externalPulses_;
            }
            const auto interval = clockTime_ - externalEdge_;
            if (interval >= 4) externalPeriod_ = std::min<std::uint32_t>(interval / 4, 50000u) * 256;
        }
        edge();
        break;
    }
    default: break;
    }
}

void Controller::setArp(bool enabled)
{
    if (enabled == (arp_ != 0)) return;
    arpFlashing_ = false;
    resetArpStep();
    const auto channel = current_.bytes[0x10] & 15;
    for (auto& key : keys_) {
        if (!key.order) continue;
        if (key.directChannel < 16) keyGate(key, false, key.directChannel);
        key.directChannel = enabled ? 0xff : channel;
        if (!enabled) keyGate(key, true, channel);
    }
    arpKeys_ = keys_;
    arp_ = enabled;
    if (!enabled) setFreeze(false);
}

void Controller::setFreeze(bool enabled)
{
    if (enabled) {
        setArp(true);
        latch_ = 1;
    }
    freeze_ = enabled;
}

void Controller::setRepeat(bool enabled)
{
    repeat_ = enabled;
    repeatFlashing_ = false;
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
    arpTimingDirty_ = arpGatePending_ = false;
    arpSequenceDirty_ = true;
}

void Controller::resetRepeatStep()
{
    if (repeat_) for (auto& pad : pads_) if (pad.mode == 0) padGate(pad, false);
    repeatPulse_ = 0;
    repeatEven_ = true;
}

void Controller::buildArpSequence()
{
    struct Candidate { ArpNote note; std::uint32_t order; };
    std::array<Candidate, Controls::keyCount * 5> notes{};
    unsigned count = 0;
    for (const auto& key : arpKeys_) {
        for (unsigned i = 0; i < key.count; ++i)
            notes[count++] = {{key.pitch[i], key.velocity}, key.order};
    }
    const auto mode = arpPlayingMode_;
    std::sort(notes.begin(), notes.begin() + count, [mode](const auto& lhs, const auto& rhs) {
        if (mode == 4 && lhs.order != rhs.order) return lhs.order < rhs.order;
        return mode == 1 ? lhs.note.pitch > rhs.note.pitch : lhs.note.pitch < rhs.note.pitch;
    });

    const unsigned baseCount = count * (arpPlayingOctaves_ + 1);
    arpCount_ = baseCount;
    if (mode == 2 && baseCount > 1) arpCount_ = 2 * baseCount - 2;
    if (mode == 3) arpCount_ = 2 * baseCount;
    arpSequenceDirty_ = false;
    const auto source = [&](unsigned index) {
        if (index >= baseCount) index = arpCount_ - index - (mode == 3);
        const int octave = index / count;
        const auto note = notes[index % count].note;
        return ArpNote{seven(note.pitch + (mode == 1 ? -12 : 12) * octave), note.velocity};
    };
    for (unsigned i = 0; i < arpCount_; ++i) {
        auto note = source(i);
        if (arpMutate_) {
            mutateCarry_ += mutatePercent_;
            if (mutateCarry_ >= 100) {
                mutateCarry_ -= 100;
                note.pitch = seven(note.pitch + 12);
            }
        }
        if (mode == 5) {
            randomCarry_ += randomPercent_;
            if (randomCarry_ >= 100) {
                randomCarry_ -= 100;
                rng_ = rng_ * 1103515245u + 12345u;
                note = source((rng_ >> 16) % baseCount);
            }
        }
        arpSequence_[i] = note;
    }
}

void Controller::performArp(Byte flags, unsigned length, bool ratchet)
{
    const bool newCycle = !arpCount_ || arpStep_ % arpCount_ == 0;
    if (newCycle && !patternQueued_) {
        if (arpCount_) arpStep_ = 0;
        arpPlayingMode_ = arpMode_;
        arpPlayingOctaves_ = arpOct_;
    }
    if (arpSequenceDirty_ || newCycle) buildArpSequence();
    if (!arpCount_ || !(flags & stepOn)) return;
    const unsigned index = arpStep_ % arpCount_;
    const unsigned first = arpPlayingMode_ == 6 ? 0 : index;
    const unsigned end = arpPlayingMode_ == 6 ? arpCount_ : index + 1;
    for (unsigned i = first; i < end; ++i) {
        const auto note = arpSequence_[i];
        const auto velocity = seven(note.velocity + ((flags & stepAccent) ? playingPattern_.accent : 0));
        soundArpNote(note.pitch, velocity, length);
        arpSustained_[note.pitch] = flags & stepSustain;
        if (ratchet) arpRatchet_[note.pitch] = velocity;
    }
}

Byte Controller::arpStepFlags() const
{
    if (!patternEnabled_) return stepOn;
    return playingPattern_.steps[arpGrid_ % playingPattern_.length];
}

void Controller::syncArpTiming()
{
    arpTimingDirty_ = false;
    const auto pair = 2 * divisionTicks[arpDiv_];
    const auto first = swingFirst(arpDiv_, arpSwing_);
    const auto phase = clockCount_ % pair;
    arpEven_ = phase >= first;
    arpInterval_ = arpEven_ ? pair - first : first;
    arpPulse_ = arpEven_ ? phase - first : phase;
    const auto gate = std::max(1u, arpInterval_ * arpGate_ / 100);
    arpGatePending_ = arpPulse_ < gate;
    arpGateEnd_ = clockCount_ + (arpGatePending_ ? gate - arpPulse_ : 0);
    // Realign to the running clock. A gate already in progress gets a new end,
    // but the grid phase itself cannot generate a new Note On on the edit tick.
    for (unsigned pitch = 0; pitch < arpSounding_.size(); ++pitch) {
        if (arpSounding_[pitch] && !arpSustained_[pitch]) arpEnds_[pitch] = arpGateEnd_;
    }
    ratchetAt_ = 0;
    arpRatchet_.fill(0);
}

void Controller::clockPulse()
{
    if (!extClock_ && (arp_ || repeat_) && clockCount_ % pulsesPerQuarter == 0) {
        hostButtons_[static_cast<unsigned>(Button::tap)] = {};
        tapFlashStarted_ = now_;
        tapFlashing_ = true;
    }
    const auto ticksPerStep = [](unsigned div, unsigned swing, bool second) {
        const auto first = swingFirst(div, swing);
        return second ? 2 * divisionTicks[div] - first : first;
    };

    if (arp_) {
        const bool realign = arpTimingDirty_;
        if (realign) syncArpTiming();
        releaseArp(false);
        // The note and Pattern cursors advance at the gate's closing edge.
        // A timing edit can move or cancel that edge without starting the phrase over.
        if (arpGatePending_ && static_cast<std::int32_t>(clockCount_ - arpGateEnd_) >= 0) {
            if (arpCount_ && ((arpStepFlags() & stepOn) || !playingPattern_.rest))
                arpStep_ = (arpStep_ + 1) % arpCount_;
            if (patternEnabled_) ++arpGrid_;
            arpGatePending_ = false;
        }
        if (!realign && arpPulse_ == 0) {
            if (!patternEnabled_ || arpGrid_ % playingPattern_.length == 0) {
                playingPattern_ = pattern_;
                if (patternQueued_) {
                    arpGrid_ = 0;
                    arpSequenceDirty_ = true;
                    arpPlayingMode_ = arpMode_;
                    arpPlayingOctaves_ = arpOct_;
                }
                patternQueued_ = false;
            }
            if (!patternQueued_) {
                playingPattern_.division = arpDiv_;
                playingPattern_.swing = arpSwing_ - 50;
            }
            arpInterval_ = ticksPerStep(playingPattern_.division, 50 + playingPattern_.swing, !arpEven_);
            arpEven_ = !arpEven_;
            arpRatchet_.fill(0);
            const Byte flags = arpStepFlags();
            const unsigned gate = std::max(1u, arpInterval_ * arpGate_ / 100);
            ratchetAt_ = (flags & (stepRatchet | stepSustain)) == stepRatchet ? arpInterval_ / 2 : 0;
            const auto firstGate = ratchetAt_ ? std::max(1u, gate / 2) : gate;
            ratchetLength_ = firstGate;
            arpGateEnd_ = clockCount_ + ratchetAt_ + firstGate;
            arpGatePending_ = true;
            if (!(flags & stepSustain)) {
                for (unsigned pitch = 0; pitch < arpSustained_.size(); ++pitch) {
                    if (arpSustained_[pitch]) arpEnds_[pitch] = clockCount_ + firstGate;
                }
                arpSustained_.fill(false);
            }
            performArp(flags, firstGate, ratchetAt_ != 0);
        } else if (!realign && arpPulse_ == ratchetAt_) {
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
        const PadState* first = nullptr;
        for (auto& pad : pads_) {
            if (!pad.held || pad.mode != 0) continue;
            if (repeatPulse_ == 0) {
                padGate(pad, false);
                pad.routes = padRoutes();
                padGate(pad, true);
                if (!first) first = &pad;
            }
            else if (repeatPulse_ >= std::max(1u, repeatInterval_ / 2)) padGate(pad, false);
        }
        if (first) showPadParameter(*first, first->velocity);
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
    if (static_cast<std::int32_t>(now_ - screenExpires_) >= 0) {
        if (screen_ == Screen::saveProtected) {
            screen_ = Screen::save;
            presetTitleAt_ = now_;
        }
        else if (screen_ == Screen::saveDone || screen_ == Screen::editProtected) show(Screen::home);
    }
    const auto profile = hostProfile();
    if (usbOnline_ && screenOwner_ && screenOwner_ == profile + 1) {
        const auto cable = selected_ == 15 ? 3u : selected_ + 1;
        if (ticks - screenPing_ > 100000) {
            reply(cable, 0x19, nullptr, 0);
            screenPing_ = ticks;
        }
        if (ticks - screenActivity_ > 350000) {
            screenStatus(cable, 0);
            screenClaim_ = screenOwner_ = 0;
            hideHostDisplay(profile);
        }
    }
    advanceButtonLights();
    const auto tick = ticks * 256;
    if (extClock_) {
        if (externalRunning_ && ticks - externalEdge_ > 50000) {
            stopGeneratedNotes();
            externalRunning_ = false;
            externalPulses_ = 0;
        }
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
