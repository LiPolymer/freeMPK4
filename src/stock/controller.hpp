// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mpk4/bsp.hpp"
#include "panel_font.hpp"
#include "program.hpp"

#include <cstddef>

namespace mpk4::stock {

using Byte = std::uint8_t;

enum class Screen { home, load, save, program, pad, knob, global, arp, repeat, chord, scale, pattern,
    savePending, saveDone, saveProtected, editProtected };

struct Pattern {
    Byte saved = 0, mode = 0, division = 2, octaves = 0, swing = 0;
    Byte view = 0, rest = 0, length = 16, accent = 10;
    std::array<Byte, 16> steps{{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}};

    bool valid() const;
};
static_assert(sizeof(Pattern) == 25, "v1.43 pattern record");

struct PatternBank {
    std::array<Pattern, 16> records{};
    Byte selected = 0;
};
static_assert(sizeof(PatternBank) == 401, "pattern bank flash record");

struct HostLine {
    std::array<char, 33> text{};
    Rgb565 foreground = 0xffff, background = 0;
    Byte font = 0, alignment = 0, paintOrder = 0;
    bool visible = false;
    bool textFromPreviousSelection = false;
    std::uint32_t updatedAt = 0;

    int scale() const { return font >= 2 ? 2 : 1; }
    int height() const { return font >= 2 ? 24 : 16; }
    int textHeight() const { return panelFont::height * scale(); }
    int textTop(int row) const { return row * height() + (height() - textHeight()) / 2; }
};

struct HostParameter {
    std::array<char, 9> name{}, value{};
};

struct LocalParameter {
    enum class Kind : Byte { knobAbsolute, knobRelative, padNote, padProgram, padCc, pitch, modulation };
    Kind kind = Kind::knobAbsolute;
    Byte index = 0, number = 0;
    std::uint16_t value = 0;
    const char* knobName = nullptr;
};

struct MenuNeighbour {
    const char* label = nullptr;
    const char* choice = nullptr;
    const char* unit = nullptr;
    int value = 0;
    bool above = false;
};

struct View {
    const char* name;
    const char* title;
    const char* parameter;
    const char* displayValue;
    const char* hostText;
    const char* previousParameter;
    const char* nextParameter;
    int value;
    int octave, bank, tempo, slot;
    bool editing, external, sustain;
    std::uint32_t now;
    const std::array<HostLine, 5>* hostLines;
    const HostParameter* hostParameter;
    const LocalParameter* localParameter;
    const char* message;
    const char* unit;
    Screen screen;
    int editorTarget;
    MenuNeighbour neighbour;
    unsigned menuField, menuFieldCount;
    std::uint32_t presetTitleAt;
};

struct GlobalSettings {
    Byte pedal = 0;  // Norm
    Byte din = 1;    // INT
    bool valid() const { return pedal < 2 && din < 2; }
    bool operator!=(const GlobalSettings& other) const { return pedal != other.pedal || din != other.din; }
};

class Controller {
public:
    using Presets = std::array<Program, programCount>;

    void begin(const Presets& presets, unsigned index);
    void restorePatterns(const PatternBank& patterns);
    const PatternBank& patternBank() const { return patternBank_; }
    bool patternSavePending() const { return patternsDirty_; }
    void patternSaveCompleted() { patternsDirty_ = false; }
    void input(const InputEvent& event, std::uint32_t now);
    void receive(const UsbMidiPacket& packet);
    void advance(std::uint32_t now, std::uint32_t ticks);
    void advance(std::uint32_t now) { advance(now, now * 50u); }
    void setUsb(bool online);
    bool bootloaderRequested() const { return bootloaderRequested_; }
    int takeScreenRequest();
    Byte deviceId() const { return deviceId_; }
    void initPedal(bool high);
    void restoreGlobals(GlobalSettings settings) { globals_ = savedGlobals_ = settings; }
    GlobalSettings confirmedGlobals() const { return savedGlobals_; }
    void setCurve(unsigned index, const std::array<std::uint16_t, 5>& values)
    {
        if (index < curves_.size()) curves_[index] = values;
    }
    void setSerial(const std::array<char, 17>& serial) { serial_ = serial; }

    bool canReadUsb() const { return usb_.free() >= 128; }
    const UsbMidiPacket* usbOutput() const;
    void popUsb();
    const UsbMidiPacket* dinOutput() const;
    void popDin();
    static unsigned midiLength(Byte cin);

    View view() const;
    std::uint32_t padRgb(unsigned index) const;
    unsigned buttonLight(Button button, bool secondColour = false) const;
    unsigned selected() const { return selected_; }
    unsigned keyboardCurve() const { return keyCurve_; }
    int pendingSave() const;
    const Program& preset(unsigned index) const { return presets_[index]; }
    void saveStarted(unsigned index);

private:
    template<unsigned Size>
    struct Queue {
        std::array<UsbMidiPacket, Size> data{};
        unsigned head = 0, tail = 0, used = 0;
        unsigned free() const { return Size - used; }
        const UsbMidiPacket* front() const { return used ? &data[tail] : nullptr; }
        void pop() { tail = (tail + 1) % Size; --used; }
        void clear() { tail = head; used = 0; }
        void push(const UsbMidiPacket& p)
        {
            if (used == Size) return;
            data[head] = p;
            head = (head + 1) % Size;
            ++used;
        }
    };

    struct Notes {
        std::array<Byte, 5> pitch{};
        unsigned count = 0;
        Byte velocity = 0, directChannel = 0xff;
        std::uint32_t order = 0;
    };

    struct ArpNote {
        Byte pitch, velocity;
    };

    struct PadState {
        Pad config{};
        Byte channel = 0, velocity = 0, mode = 0, pressure = 0, routes = 0, shiftRoutes = 0;
        Byte index = 0;
        bool held = false, playing = false, toggled = false;
    };

    struct Sysex {
        std::array<Byte, programSize + 9> data{};
        unsigned size = 0;
    };

    struct Setting {
        const char* label;
        const Byte* value;
        int minimum, maximum, bias;
        const char* const* choices;
        const char* unit = nullptr;
    };

    struct ButtonFeedback {
        Byte mode = 0xff, level = 0;
        bool rising = false;
        std::uint32_t cycle = 0, step = 0, interval = 0;
    };

    void load(unsigned index, bool claimScreen = false);
    void activateProgram(const Program& program);
    void save(unsigned index);
    void show(Screen screen);
    void adjust(int delta);
    void adjustSetting(const Setting& setting, int delta);
    void enter();
    void selectPattern(unsigned index);
    void loadPattern(unsigned index);
    Setting setting(Screen screen, unsigned field) const;
    unsigned settingCount() const;

    void send(unsigned cable, Byte status, int first = 0, int second = 0);
    void performance(Byte status, int first, int second = 0);
    void sendRoutes(Byte routes, Byte status, int first, int second);
    Byte padRoutes() const;
    void reply(unsigned cable, Byte command, const Byte* data, unsigned n);
    Byte* parameter(unsigned index);
    void sysexBytes(unsigned cable, const Byte* data, unsigned n);
    void sysexCommand(unsigned cable, const Byte* data, unsigned n);
    void hostFeedback(unsigned cable, const UsbMidiPacket& packet);
    void screenStatus(unsigned cable, Byte profile);
    void screenCommand(unsigned cable, Byte command, const Byte* payload, unsigned size);
    void paintHostLine(unsigned profile, unsigned row);
    void clearHostDisplay(unsigned profile);
    void hideHostDisplay(unsigned profile);
    void refreshScreen();
    void notifyProgramChange(bool requestScreen);
    void button(unsigned index, bool down);
    void buttonCc(Byte control, bool down);
    void shiftPad(unsigned index);
    void padDown(unsigned index, Byte velocity);
    void padUp(unsigned index);
    void showLocalParameter(const LocalParameter& parameter);
    void showPadParameter(const PadState& pad, Byte value);
    void padPressure(unsigned index, Byte pressure);
    void padGate(PadState& pad, bool on);
    void keyDown(unsigned index, Byte velocity);
    void keyUp(unsigned index);
    void keyGate(const Notes& notes, bool on, Byte ch);
    void keyMessage(Byte status, int pitch, int velocity = 0);
    bool performanceKey(unsigned index);
    void releaseArp(bool all = true);
    void soundArpNote(Byte pitch, Byte velocity, unsigned length);
    Notes mappedNotes(unsigned index, Byte velocity) const;
    void knob(unsigned index, int delta);
    void setKnobMode(Byte mode);
    void adjustArpKnob(unsigned index, int delta);
    void changeOctave(int delta);
    void updateSustain();
    void setClockSource(Byte source);
    void advanceButtonLights();
    void setTempo(int bpm);
    void tapTempo();
    void clockPulse();
    void externalClock(Byte status, unsigned position = 0);
    void stopGeneratedNotes();
    void buildArpSequence();
    void performArp(Byte step, unsigned length, bool ratchet);
    Byte arpStepFlags() const;
    void syncArpTiming();
    void resetArpStep();
    void resetRepeatStep();
    void setArp(bool enabled);
    void setFreeze(bool enabled);
    void setRepeat(bool enabled);
    void silence();
    void seekRates(unsigned position);
    void resetClock();
    unsigned activeHostCable() const;
    int hostProfile() const;
    unsigned pluginProgram() const;

    Presets presets_{};
    Program current_{};
    std::array<Notes, Controls::keyCount> keys_{}, arpKeys_{};
    std::array<std::array<Byte, 128>, 16> sounding_{};
    std::array<PadState, 8> pads_{};
    std::array<Byte, 8> knobValues_{};
    struct PadOverride { std::uint32_t off = 0, on = 0; bool active = false; };
    std::array<PadOverride, 16> hostPadColours_{};
    std::array<char, 17> serial_{};
    std::array<std::array<std::uint16_t, 5>, 3> curves_{};
    std::array<Byte, 9> flags_ = {4, 12, 0, 0, 0, 1, 0, 0, 0};
    std::array<bool, 128> arpSounding_{};
    std::array<bool, 128> arpSustained_{};
    std::array<std::uint32_t, 128> arpEnds_{};
    std::array<Byte, 128> arpRatchet_{};
    std::array<std::array<char, 17>, 3> hostNames_{};
    std::array<bool, 3> hostNameVisible_{};
    std::array<Byte, 3> hostLabelRow_{};
    std::array<std::array<HostLine, 5>, 3> hostLines_{};
    std::array<std::array<HostParameter, 8>, 3> hostParameters_{};
    std::array<ButtonFeedback, 24> hostButtons_{};
    std::array<Byte, 16> hostPadModes_{};
    std::uint32_t parameterExpires_ = 0;
    std::uint32_t localParameterExpires_ = 0, screenExpires_ = 0;
    LocalParameter localParameter_{};
    std::array<std::uint16_t, 2> wheelValues_{{8192, 0}};
    std::uint32_t octaveFlashStarted_ = 0, tapFlashStarted_ = 0;
    std::uint32_t arpFlashStarted_ = 0, repeatFlashStarted_ = 0;
    std::uint32_t screenActivity_ = 0, screenPing_ = 0;
    Byte screenClaim_ = 0, screenOwner_ = 0, padMuteRoute_ = 0, lastKnob_ = 0;
    enum class HostState : Byte { unknown, available, released };
    std::array<HostState, 3> hostStates_{};
    bool hostAutoSelectPending_ = true, preferNks_ = false;
    Byte deviceId_ = 0;
    int screenRequest_ = -1;
    bool bootloaderRequested_ = false;
    std::array<Byte, 24> heldButtons_{};
    std::array<Sysex, UsbMidi::deviceToHostCables> incoming_{};
    Queue<256> usb_;
    Queue<128> din_;
    std::uint32_t now_ = 0, clockTime_ = 0, nextClock_ = 0, lastTap_ = 0, keyOrder_ = 0;
    std::uint32_t presetTitleAt_ = 0;
    std::uint32_t externalEdge_ = 0, externalPeriod_ = 0;
    std::uint32_t rng_ = 0;
    std::uint16_t dirtyPresets_ = 0;
    unsigned selected_ = 0, candidate_ = 0, field_ = 0, target_ = 0;
    int arpKnobTravel_ = 0;
    unsigned arpStep_ = 0, arpGrid_ = 0, arpPulse_ = 0, repeatPulse_ = 0, clockCount_ = 0;
    unsigned arpInterval_ = 48, repeatInterval_ = 48, externalPulses_ = 0;
    unsigned arpGateEnd_ = 0;
    std::array<ArpNote, Controls::keyCount * 5 * 8> arpSequence_{};
    unsigned arpCount_ = 0, mutateCarry_ = 0, randomCarry_ = 0;
    bool arpSequenceDirty_ = true, arpTimingDirty_ = false, arpGatePending_ = false;
    unsigned ratchetAt_ = 0, ratchetLength_ = 0;
    bool arpEven_ = true, repeatEven_ = true;
    bool usbOnline_ = false, externalRunning_ = false, skipFirstClock_ = false, tapSeen_ = false;
    bool metronomeSounding_ = false;
    bool editing_ = false, shift_ = false, loopShortcut_ = false, sustain_ = false;
    bool pedalKnown_ = false, pedalHigh_ = false, arpHeld_ = false, repeatHeld_ = false;
    std::uint32_t arpPress_ = 0, repeatPress_ = 0;
    bool arpHoldUsed_ = false, repeatHoldUsed_ = false;
    bool encoderCcHeld_ = false;
    bool temporaryMenu_ = false, octaveFlashing_ = false, tapFlashing_ = false;
    bool arpFlashing_ = false, repeatFlashing_ = false;
    GlobalSettings globals_, savedGlobals_;
    Screen screen_ = Screen::home;
    Byte bank_ = 0, octave_ = 4, padMode_ = 0, keyCurve_ = 1, transpose_ = 0;
    Byte arp_ = 0, latch_ = 0, repeat_ = 0, full_ = 0, metronome_ = 0, extClock_ = 0;
    Byte arpDiv_ = 2, arpMode_ = 0, arpOct_ = 0, arpGate_ = 50, arpSwing_ = 50;
    Byte arpPlayingMode_ = 0, arpPlayingOctaves_ = 0;
    Byte repeatDiv_ = 2;
    Byte chord_ = 0, chordMode_ = 0, inversion_ = 0;
    Byte scale_ = 0, scaleMode_ = 1, scaleRoot_ = 0, nonScale_ = 0;
    unsigned tempo_ = 120;
    std::array<unsigned, 7> tapIntervals_{};
    unsigned tapCount_ = 0, tapIndex_ = 0;
    PatternBank patternBank_{};
    Pattern pattern_{}, playingPattern_{};
    Byte patternEnabled_ = 0, patternCandidate_ = 0, patternSave_ = 0;
    bool patternsDirty_ = false, patternQueued_ = false;
    Byte freeze_ = 0, freezeChannel_ = 1;
    Byte arpMutate_ = 0, mutatePercent_ = 50, randomPercent_ = 50;
};

} // namespace mpk4::stock
