// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mpk4/bsp.hpp"
#include "program.hpp"

#include <cstddef>

namespace mpk4::stock {

using Byte = std::uint8_t;

enum class Screen { home, load, save, program, pad, knob, global, arp, repeat, chord, scale, pattern };

struct View {
    const char* name;
    const char* title;
    const char* parameter;
    const char* displayValue;
    const char* hostText;
    int value;
    int octave, bank, tempo, slot;
    bool editing, external, sustain;
};

class Controller {
public:
    using Presets = std::array<Program, programCount>;

    void begin(const Presets& presets, unsigned index);
    void input(const InputEvent& event, std::uint32_t now);
    void receive(const UsbMidiPacket& packet);
    void advance(std::uint32_t now);
    void setUsb(bool online);
    bool bootloaderRequested() const { return bootloaderRequested_; }
    int takeScreenRequest();
    Byte deviceId() const { return deviceId_; }
    void initPedal(bool high) { pedalPolarity_ = pedalHigh_ = high; pedalKnown_ = true; }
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
    unsigned buttonLight(Button button) const;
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
        Byte velocity = 0;
        std::uint32_t order = 0;
    };

    struct PadState {
        Pad config{};
        Byte channel = 0, velocity = 0, mode = 0, pressure = 0;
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
    };

    void load(unsigned index);
    void activateProgram(const Program& program);
    void save(unsigned index);
    void show(Screen screen);
    void adjust(int delta);
    void enter();
    Setting setting() const;
    unsigned settingCount() const;
    bool editable() const;

    void send(unsigned cable, Byte status, int first = 0, int second = 0);
    void performance(Byte status, int first, int second = 0);
    void padMessage(Byte status, int first, int second);
    void reply(unsigned cable, Byte command, const Byte* data, unsigned n);
    Byte* parameter(unsigned index);
    void sysexBytes(unsigned cable, const Byte* data, unsigned n);
    void sysexCommand(unsigned cable, const Byte* data, unsigned n);
    void button(unsigned index, bool down);
    void shiftPad(unsigned index);
    void padDown(unsigned index, Byte velocity);
    void padUp(unsigned index);
    void padPressure(unsigned index, Byte pressure);
    void padGate(PadState& pad, bool on);
    void keyDown(unsigned index, Byte velocity);
    void keyUp(unsigned index);
    void keyGate(const Notes& notes, bool on);
    void keyMessage(Byte status, int pitch, int velocity = 0);
    void releaseArp();
    Notes mappedNotes(unsigned index, Byte velocity) const;
    void knob(unsigned index, int delta);
    void changeOctave(int delta);
    void setTempo(int bpm);
    void tapTempo();
    void clockPulse();
    void performArp();
    void setArp(bool enabled);
    void setRepeat(bool enabled);
    void silence();
    void resetRates();
    int hostProfile() const;

    Presets presets_{};
    Program current_{};
    std::array<Notes, Controls::keyCount> keys_{}, arpKeys_{};
    std::array<Byte, 128> sounding_{};
    std::array<PadState, 8> pads_{};
    std::array<Byte, 8> knobValues_{};
    struct PadOverride { std::uint32_t off = 0, on = 0; bool active = false; };
    std::array<PadOverride, 16> hostPadColours_{};
    std::array<char, 17> serial_{};
    std::array<std::array<std::uint16_t, 5>, 3> curves_{};
    std::array<Byte, 9> flags_ = {4, 12, 0, 0, 0, 1, 0, 0, 0};
    std::array<bool, 128> arpChordSounding_{};
    std::array<std::array<char, 17>, 3> hostNames_{};
    std::array<std::array<std::array<char, 33>, 5>, 3> hostLabels_{};
    std::array<Byte, 3> hostLabelRow_{};
    std::array<bool, 3> hostConnected_{};
    std::uint32_t labelExpires_ = 0;
    Byte deviceId_ = 0;
    int screenRequest_ = -1;
    bool bootloaderRequested_ = false;
    std::array<Byte, 24> heldButtons_{};
    std::array<Sysex, UsbMidi::deviceToHostCables> incoming_{};
    Queue<256> usb_;
    Queue<128> din_;
    Notes arpOutput_{};
    std::uint32_t now_ = 0, nextClock_ = 0, lastTap_ = 0, keyOrder_ = 0;
    std::uint32_t rng_ = 0x13571dbu;
    std::uint16_t dirtyPresets_ = 0;
    unsigned selected_ = 0, candidate_ = 0, field_ = 0, target_ = 0;
    unsigned arpStep_ = 0, arpPulse_ = 0, repeatPulse_ = 0, clockCount_ = 0;
    unsigned arpInterval_ = 6, repeatInterval_ = 6;
    bool arpEven_ = true, repeatEven_ = true;
    bool usbOnline_ = false, externalRunning_ = true, tapSeen_ = false;
    bool editing_ = false, shift_ = false, sustain_ = false, pedalPolarity_ = true;
    bool pedalKnown_ = false, pedalHigh_ = false, arpHeld_ = false;
    std::uint32_t arpPress_ = 0;
    bool arpHoldUsed_ = false;
    Byte pedalSetting_ = 0;
    Screen screen_ = Screen::home;
    Byte bank_ = 0, octave_ = 4, padMode_ = 0, keyCurve_ = 1, dinSrc_ = 0;
    Byte arp_ = 0, latch_ = 0, repeat_ = 0, full_ = 0, metronome_ = 0, extClock_ = 0;
    Byte arpDiv_ = 4, arpMode_ = 0, arpOct_ = 0, arpGate_ = 50, arpSwing_ = 50;
    Byte repeatDiv_ = 4, repeatGate_ = 50, repeatSwing_ = 50;
    Byte chord_ = 0, chordMode_ = 0, chordRoot_ = 0, chordScale_ = 1, inversion_ = 0;
    Byte scale_ = 0, scaleMode_ = 0, scaleRoot_ = 0, nonScale_ = 0;
    unsigned tempo_ = 120;
    std::array<Byte, 16> pattern_{};
};

} // namespace mpk4::stock
