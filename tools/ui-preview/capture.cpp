#include "panel.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace mpk4;
using namespace mpk4::stock;
namespace fs = std::filesystem;

namespace {
std::array<std::uint16_t, Display::width * Display::height> frame{};
}

std::uint16_t* Display::acquire() { return frame.data(); }
void Display::present() {}
bool Leds::button(Button, Byte, bool) { return true; }
bool Leds::pad(unsigned, Byte, Byte, Byte) { return true; }

namespace {

const Controller::Presets presets = [] {
    Controller::Presets result{};
    for (unsigned i = 0; i < result.size(); ++i) result[i] = factoryProgram(i);
    return result;
}();

void require(bool condition, std::string_view message)
{
    if (!condition) throw std::runtime_error(std::string(message));
}

struct Panel {
    explicit Panel(unsigned slot = 2) { controller.begin(presets, slot); }

    void input(InputEvent event) { controller.input(event, ++now); }
    void button(Button key, bool down)
    {
        input({down ? InputKind::buttonDown : InputKind::buttonUp, static_cast<Byte>(key), 0, 0, 0});
    }
    void press(Button key) { button(key, true); button(key, false); }
    void shift(Button key) { button(Button::shift, true); press(key); button(Button::shift, false); }
    void turn(std::int16_t delta = 1) { input({InputKind::encoder, 0, 0, delta, 0}); }
    void knob(Byte index, std::int16_t delta) { input({InputKind::knob, index, 0, delta, 0}); }
    void wheel(Wheel axis, std::int16_t delta) { input({InputKind::wheel, static_cast<Byte>(axis), 0, delta, 0}); }
    void pad(Byte index, bool down = true)
    {
        input({down ? InputKind::padOn : InputKind::padOff, index, static_cast<Byte>(down ? 90 : 0), 0, 0});
    }
    void shiftPad(Byte index)
    {
        button(Button::shift, true);
        pad(index);
        pad(index, false);
        button(Button::shift, false);
    }
    void key(Byte index)
    {
        input({InputKind::keyOn, index, 90, 0, 0});
        input({InputKind::keyOff, index, 0, 0, 0});
    }
    void wait(unsigned duration)
    {
        now += duration;
        controller.advance(now);
    }

    void host(Byte cable, Byte command, const std::vector<Byte>& data)
    {
        const auto size = data.size();
        std::vector<Byte> message{0xf0, 0x47, 0, 0x5d, command,
                                  static_cast<Byte>(size >> 7), static_cast<Byte>(size & 127)};
        message.insert(message.end(), data.begin(), data.end());
        message.push_back(0xf7);
        for (std::size_t offset = 0; offset < message.size(); offset += 3) {
            const auto remaining = message.size() - offset;
            const Byte cin = remaining > 3 ? 4 : remaining + 4;
            UsbMidiPacket packet{static_cast<Byte>((cable << 4) | cin)};
            std::copy_n(message.begin() + offset, std::min<std::size_t>(3, remaining), packet.begin() + 1);
            controller.receive(packet);
        }
    }
    void hostText(Byte cable, Byte font, Byte row, std::string_view line)
    {
        std::vector<Byte> payload{font, row};
        payload.insert(payload.end(), line.begin(), line.end());
        host(cable, 0x10, payload);
    }
    void hostClaim(Byte cable, Byte profile, std::string_view name = {})
    {
        require(name.size() <= 16, "host title exceeds sixteen bytes");
        std::vector<Byte> payload{profile};
        if (!name.empty()) {
            payload.insert(payload.end(), name.begin(), name.end());
            payload.resize(17, 0);
        }
        host(cable, 0x1c, payload);
    }
    bool hostParameter(Byte cable, std::string_view name, std::string_view value)
    {
        require(name.size() <= 8 && value.size() <= 8, "host parameter fields exceed eight bytes");
        std::vector<Byte> payload(128, 0);
        std::copy(name.begin(), name.end(), payload.begin());
        std::copy(value.begin(), value.end(), payload.begin() + 64);
        host(cable, 0x1d, payload);
        knob(0, 1);
        return controller.view().hostParameter != nullptr;
    }

    void field(std::string_view parameter)
    {
        auto view = controller.view();
        while (view.parameter && view.nextParameter && parameter != view.parameter) {
            const std::string previous(view.parameter);
            turn();
            view = controller.view();
            require(view.parameter && previous != view.parameter, "encoder did not advance menu selection");
        }
        require(view.parameter && parameter == view.parameter, "menu field missing: " + std::string(parameter));
    }

    Controller controller;
    unsigned now = 0;
};

struct Group {
    std::string_view key;
    fs::path directory;

    void shot(const Panel& panel, std::string_view name, std::string_view caption, Screen screen) const
    {
        const auto view = panel.controller.view();
        require(view.screen == screen, std::string(name) + ": unexpected screen after panel input");
        drawPanel(view);
        const std::string filename(name);
        const auto path = directory / (filename + ".ppm");
        require(!fs::exists(path), "duplicate scene: " + filename);
        std::ofstream output(path, std::ios::binary);
        output << "P6\n" << Display::width << ' ' << Display::height << "\n255\n";
        for (auto word : frame) {
            // Display::Canvas stores swapped RGB565 words for the panel SPI stream.
            const auto rgb = static_cast<std::uint16_t>((word << 8) | (word >> 8));
            const auto r = rgb >> 11;
            const auto g = (rgb >> 5) & 63;
            const auto b = rgb & 31;
            const unsigned char channels[] = {
                static_cast<unsigned char>((r << 3) | (r >> 2)),
                static_cast<unsigned char>((g << 2) | (g >> 4)),
                static_cast<unsigned char>((b << 3) | (b >> 2)),
            };
            output.write(reinterpret_cast<const char*>(channels), sizeof channels);
        }
        output.close();
        require(static_cast<bool>(output), "could not write " + path.string());
        std::cout << key << '\t' << name << '\t' << caption << '\n';
    }

    void menu(Panel& panel, Screen screen, std::string_view stem, std::string_view title,
              std::initializer_list<std::string_view> editFields) const
    {
        unsigned index = 1;
        auto view = panel.controller.view();
        require(view.screen == screen && view.parameter, "menu did not open: " + std::string(title));
        for (;;) {
            const std::string field(view.parameter);
            const std::string id = std::string(stem) + "-" + (index < 10 ? "0" : "") + std::to_string(index);
            const std::string caption = std::string(title) + " / " + field;
            shot(panel, id, caption, screen);
            if (std::find(editFields.begin(), editFields.end(), field) != editFields.end()) {
                panel.press(Button::encoder);
                require(panel.controller.view().editing, "could not edit " + caption);
                shot(panel, id + "-edit", caption + " [edit]", screen);
                panel.press(Button::encoder);
                require(!panel.controller.view().editing, "could not exit edit " + caption);
            }
            if (!view.nextParameter) break;
            panel.turn();
            view = panel.controller.view();
            require(view.screen == screen && view.parameter && field != view.parameter,
                    "encoder did not advance " + caption);
            ++index;
        }
    }
};

void home(const Group& group)
{
    group.shot(Panel(0), "home-daw", "DAW preset / local", Screen::home);
    group.shot(Panel(1), "home-plugin", "Plugin preset / local", Screen::home);
    group.shot(Panel(15), "home-nks", "NKS preset / local", Screen::home);

    Panel panel;
    group.shot(panel, "home", "User preset / internal clock", Screen::home);
    panel.shift(Button::arp);
    panel.field("Clock");
    panel.press(Button::encoder);
    panel.turn();
    require(panel.controller.view().external, "could not select external clock");
    panel.press(Button::daw);
    group.shot(panel, "external", "User preset / external clock", Screen::home);

    panel.controller.setUsb(true);
    const std::string_view longName = "Long Preset ABCD";
    panel.host(0, 0x6d, {longName.begin(), longName.end()});
    group.shot(panel, "home-long", "Long preset name / initial", Screen::home);
    panel.wait(2500);
    group.shot(panel, "home-long-scrolled", "Long preset name / after 2.5 s", Screen::home);

    Panel wheel;
    wheel.wheel(Wheel::pitch, -8192);
    if (wheel.controller.view().localParameter) {
        group.shot(wheel, "pitch-min", "Pitch / minimum", Screen::home);
        wheel.wheel(Wheel::pitch, 8191);
        group.shot(wheel, "pitch-max", "Pitch / maximum", Screen::home);
        wheel.wheel(Wheel::pitch, 0);
        group.shot(wheel, "pitch-center", "Pitch / returned to centre", Screen::home);
        wheel.wheel(Wheel::modulation, 96);
        group.shot(wheel, "modulation", "Modulation / CC 1", Screen::home);
        wheel.wheel(Wheel::modulation, 0);
        group.shot(wheel, "modulation-zero", "Modulation / returned to zero", Screen::home);
    }

    Panel feedback;
    feedback.controller.setUsb(true);
    const auto overlay = [&](const char* name, const char* caption, LocalParameter::Kind kind) {
        const auto* parameter = feedback.controller.view().localParameter;
        require(parameter && parameter->kind == kind, std::string(name) + ": unexpected local overlay");
        group.shot(feedback, name, caption, Screen::home);
    };
    using Kind = LocalParameter::Kind;
    feedback.knob(0, 65);
    overlay("knob-overlay", "Knob / absolute", Kind::knobAbsolute);
    feedback.host(0, 0x2c, {1});
    feedback.knob(0, 1);
    overlay("knob-inc", "Knob / relative increment", Kind::knobRelative);
    feedback.knob(0, -1);
    overlay("knob-dec", "Knob / relative decrement", Kind::knobRelative);
    feedback.pad(0);
    overlay("pad-note-on", "Pad / Note On", Kind::padNote);
    feedback.pad(0, false);
    overlay("pad-note-off", "Pad / Note Off", Kind::padNote);
    feedback.shiftPad(2);
    feedback.pad(0);
    overlay("pad-cc", "Pad / Control Change", Kind::padCc);
    feedback.pad(0, false);
    feedback.shiftPad(1);
    feedback.pad(0);
    overlay("pad-pc", "Pad / Program Change", Kind::padProgram);
    feedback.pad(0, false);
    feedback.wait(3001);
    require(!feedback.controller.view().localParameter, "local overlay did not expire");
    group.shot(feedback, "home-after-overlay", "User preset / feedback expired", Screen::home);
}

void programs(const Group& group)
{
    Panel panel;
    panel.shift(Button::daw);
    group.shot(panel, "load", "Load / current slot", Screen::load);
    panel.turn(-2);
    group.shot(panel, "load-daw", "Load / DAW candidate", Screen::load);
    panel.turn(20);
    group.shot(panel, "load-last", "Load / highest candidate", Screen::load);
    panel.press(Button::daw);

    panel.shift(Button::octaveUp);
    group.shot(panel, "save", "Save To / current slot", Screen::save);
    panel.turn(-2);
    panel.press(Button::encoder);
    group.shot(panel, "save-protected", "Save / protected target", Screen::saveProtected);
    panel.wait(2000);
    group.shot(panel, "save-after-protection", "Save To / returned from notice", Screen::save);
    panel.turn(3);
    panel.press(Button::encoder);
    group.shot(panel, "save-pending", "Save / pending BSP completion", Screen::savePending);
    const auto pending = panel.controller.pendingSave();
    require(pending >= 0, "pending save slot missing");
    panel.controller.saveStarted(static_cast<unsigned>(pending));
    group.shot(panel, "save-done", "Save / confirmed", Screen::saveDone);

    Panel locked(0);
    locked.shift(Button::octaveDown);
    group.shot(locked, "edit-protected", "Program Edit / protected preset", Screen::editProtected);
    Panel editable;
    editable.shift(Button::octaveDown);
    group.shot(editable, "program", "Program Edit / entry", Screen::program);
}

void global(const Group& group)
{
    Panel panel;
    panel.shift(Button::loop);
    group.menu(panel, Screen::global, "global", "Global", {"MidiCh", "Tempo", "KnobM", "DINsrc"});
}

void arp(const Group& group)
{
    Panel panel;
    panel.shift(Button::arp);
    group.menu(panel, Screen::arp, "arp", "Arp Setup", {"MODE", "SWING", "Clock", "GATE"});
    panel.press(Button::daw);
    panel.shift(Button::arp);
    panel.field("Clock");
    panel.press(Button::encoder);
    panel.turn();
    require(panel.controller.view().external, "Clock edit did not select external clock");
    group.shot(panel, "arp-clock-external", "Arp Setup / Clock [Ext]", Screen::arp);
}

void performance(const Group& group)
{
    Panel repeat;
    repeat.shift(Button::noteRepeat);
    group.menu(repeat, Screen::repeat, "repeat", "Note Repeat", {"DIV"});
    Panel chord;
    chord.shiftPad(5);
    group.menu(chord, Screen::chord, "chord", "Chord Setup", {"Type", "Inv"});
    Panel scale;
    scale.shiftPad(7);
    group.menu(scale, Screen::scale, "scale", "Scale Setup", {"Key", "Scale"});
    scale.field("Non-S");
    scale.press(Button::encoder);
    scale.turn(-1);
    const auto selection = scale.controller.view();
    require(selection.editing && selection.displayValue && std::string_view(selection.displayValue) == "Trans",
            "Scale Setup did not enter Non-S edit with Trans selected");
    group.shot(scale, "scale-non-s-trans", "Scale Setup / Non-S [Trans]", Screen::scale);
}

void pattern(const Group& group)
{
    Panel panel;
    panel.button(Button::arp, true);
    panel.key(21);
    panel.button(Button::arp, false);
    group.menu(panel, Screen::pattern, "pattern", "Pattern Edit", {"View", "Length", "Patt#", "Save?"});
    panel.press(Button::encoder);
    panel.turn();
    group.shot(panel, "pattern-save-yes", "Pattern Edit / Save? [Yes]", Screen::pattern);
}

void editors(const Group& group)
{
    Panel pad;
    pad.shift(Button::octaveDown);
    pad.pad(3);
    group.menu(pad, Screen::pad, "pad", "Pad A4", {"Note#", "On C"});
    Panel bankB;
    bankB.press(Button::bank);
    bankB.shift(Button::octaveDown);
    bankB.pad(1);
    group.shot(bankB, "pad-bank-b", "Pad Edit / bank B target", Screen::pad);

    Panel knob;
    knob.shift(Button::octaveDown);
    knob.knob(5, 1);
    group.menu(knob, Screen::knob, "knob", "Knob K6", {"CC#", "Mode"});
    knob.press(Button::encoder);
    knob.knob(3, 1);
    require(knob.controller.view().editing && knob.controller.view().editorTarget == 3,
            "knob editor did not retain edit focus");
    group.shot(knob, "knob-retarget", "Knob Edit / retarget in edit mode", Screen::knob);
}

void hosts(const Group& group)
{
    Panel daw(0);
    daw.controller.setUsb(true);
    daw.hostClaim(1, 2);
    daw.host(1, 0x14, {3, 0, 1, 31, 63, 31, 0, 50, 18});
    daw.hostText(1, 3, 0, "1-808 Core Kit");
    daw.hostText(1, 3, 1, "Macros");
    daw.hostText(1, 3, 2, "Device 1/4");
    require(daw.controller.view().hostLines, "DAW display did not claim rows");
    group.shot(daw, "host-daw", "DAW / three rows", Screen::home);
    require(daw.hostParameter(1, "Low Gain", "-1.0 dB"), "DAW knob overlay did not appear");
    group.shot(daw, "host-daw-knob", "DAW / parameter overlay", Screen::home);
    daw.wait(3001);
    require(!daw.controller.view().hostParameter && daw.controller.view().hostLines, "DAW base did not return");
    group.shot(daw, "host-daw-restored", "DAW / overlay expired", Screen::home);
    daw.hostClaim(1, 0);
    require(!daw.controller.view().hostLines, "released DAW still owns display");
    group.shot(daw, "host-daw-released", "DAW / released to local home", Screen::home);

    Panel sic(1);
    sic.controller.setUsb(true);
    sic.hostClaim(2, 1, "Synth");
    sic.host(2, 0x14, {2, 0, 1, 5, 12, 15, 20, 56, 26});
    sic.hostText(2, 2, 0, "Synth Rack");
    sic.hostText(2, 2, 1, "Warm Keys");
    sic.host(2, 0x14, {0, 3, 1, 31, 63, 31, 0, 0, 0});
    sic.hostText(2, 0, 3, "Page 1/2");
    require(sic.controller.view().hostLines, "SIC display did not claim rows");
    group.shot(sic, "host-sic", "SIC / preset and page", Screen::home);
    const bool sicOverlay = sic.hostParameter(2, "Cutoff", "42%");
    group.shot(sic, "host-sic-knob", sicOverlay ? "SIC / parameter overlay" : "SIC / after knob turn", Screen::home);

    Panel nks(15);
    nks.controller.setUsb(true);
    nks.hostClaim(3, 3, "Strings");
    nks.host(3, 0x14, {2, 0, 1, 0, 0, 0, 31, 63, 31});
    nks.hostText(3, 2, 0, "String Rack");
    nks.hostText(3, 2, 1, "High Strings");
    nks.host(3, 0x14, {0, 3, 1, 31, 63, 31, 0, 0, 0});
    nks.host(3, 0x14, {0, 4, 1, 31, 63, 31, 0, 0, 0});
    nks.hostText(3, 0, 3, "Page 1/3");
    nks.hostText(3, 0, 4, "Aux: Room");
    require(nks.controller.view().hostLines, "NKS display did not claim rows");
    group.shot(nks, "host-nks", "NKS / mixed text sizes", Screen::home);
    nks.host(3, 0x15, {4, 0});
    group.shot(nks, "host-nks-footer-clear", "NKS / small footer cleared", Screen::home);
    const bool nksOverlay = nks.hostParameter(3, "Room Mix", "37%");
    group.shot(nks, "host-nks-knob", nksOverlay ? "NKS / parameter overlay" : "NKS / after knob turn", Screen::home);
    nks.wait(1501);
    require(!nks.controller.view().hostParameter && nks.controller.view().hostLines, "NKS base did not return");
    group.shot(nks, "host-nks-restored", nksOverlay ? "NKS / overlay expired" : "NKS / after 1.5 s", Screen::home);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::cerr << "Usage: capture OUTPUT_DIRECTORY [GROUP ...]\n";
        return 2;
    }
    const struct { const char* key; void (*run)(const Group&); } groups[] = {
        {"home", home}, {"programs", programs}, {"global", global}, {"arp", arp},
        {"performance", performance}, {"pattern", pattern}, {"editors", editors}, {"hosts", hosts},
    };
    try {
        for (const auto& group : groups) {
            const auto selected = std::find_if(argv + 2, argv + argc,
                [&](const char* key) { return std::string_view(key) == group.key; });
            if (argc == 2 || selected != argv + argc) group.run({group.key, argv[1]});
        }
    } catch (const std::exception& error) {
        std::cerr << "Frame capture failed: " << error.what() << '\n';
        return 1;
    }
}
