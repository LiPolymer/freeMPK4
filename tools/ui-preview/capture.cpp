#include "panel.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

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

void snapshot(const Controller& controller, const fs::path& directory, const char* name, Screen expected)
{
    const auto view = controller.view();
    if (view.screen != expected)
        throw std::runtime_error(std::string(name) + ": unexpected screen after replaying panel inputs");
    drawPanel(view);
    const auto path = directory / (std::string(name) + ".ppm");
    std::ofstream output(path, std::ios::binary);
    output << "P6\n" << Display::width << ' ' << Display::height << "\n255\n";
    for (auto word : frame) {
        // Display::Canvas stores RGB565 with bytes swapped for the panel's SPI stream.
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
    if (!output) throw std::runtime_error("could not write " + path.string());
}

void capture(const fs::path& output)
{
    Controller::Presets presets;
    for (unsigned i = 0; i < presets.size(); ++i) presets[i] = factoryProgram(i);
    Controller controller;
    controller.begin(presets, 2);  // USER1

    const auto button = [&](Button key, bool down, unsigned now) {
        controller.input({down ? InputKind::buttonDown : InputKind::buttonUp,
                          static_cast<Byte>(key), 0, 0, 0}, now);
    };
    const auto press = [&](Button key, unsigned now) {
        button(key, true, now);
        button(key, false, now);
    };
    const auto shortcut = [&](Button key, unsigned now) {
        button(Button::shift, true, now);
        press(key, now);
        button(Button::shift, false, now);
    };
    const auto turn = [&](InputKind kind, Byte index, std::int16_t delta, unsigned now) {
        controller.input({kind, index, 0, delta, 0}, now);
    };

    snapshot(controller, output, "home", Screen::home);
    shortcut(Button::daw, 1);
    snapshot(controller, output, "load", Screen::load);
    shortcut(Button::octaveUp, 2);
    snapshot(controller, output, "save", Screen::save);

    shortcut(Button::loop, 3);
    snapshot(controller, output, "global", Screen::global);
    press(Button::encoder, 4);
    if (!controller.view().editing)
        throw std::runtime_error("global-edit: could not enter editing mode");
    snapshot(controller, output, "global-edit", Screen::global);

    shortcut(Button::arp, 5);
    turn(InputKind::encoder, 0, 8, 6);  // Clock
    snapshot(controller, output, "arp", Screen::arp);
    press(Button::encoder, 7);
    turn(InputKind::encoder, 0, 1, 8);
    if (!controller.view().external)
        throw std::runtime_error("arp-edit: could not switch to external clock");
    snapshot(controller, output, "arp-edit", Screen::arp);
    press(Button::daw, 9);
    snapshot(controller, output, "external", Screen::home);

    shortcut(Button::octaveDown, 10);
    snapshot(controller, output, "program", Screen::program);
    controller.input({InputKind::padOn, 3, 90, 0, 0}, 11);
    snapshot(controller, output, "pad", Screen::pad);
    turn(InputKind::knob, 5, 1, 12);
    snapshot(controller, output, "knob", Screen::knob);
    press(Button::daw, 13);
    turn(InputKind::knob, 0, 65, 14);
    if (!controller.view().localParameter)
        throw std::runtime_error("knob-overlay: no local knob feedback");
    snapshot(controller, output, "knob-overlay", Screen::home);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::cerr << "Usage: capture OUTPUT_DIRECTORY\n";
        return 2;
    }
    try {
        capture(argv[1]);
    } catch (const std::exception& error) {
        std::cerr << "Frame capture failed: " << error.what() << '\n';
        return 1;
    }
}
