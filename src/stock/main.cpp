// SPDX-License-Identifier: GPL-3.0-or-later
#include "controller.hpp"
#include "panel.hpp"
#include "screen_dump.hpp"

extern "C" {
#include "board.h"
#include "inputs.h"
#include "storage.h"
}

#include <algorithm>

namespace {

using namespace mpk4;
using namespace mpk4::stock;

constexpr unsigned selectedSlot = programCount;
constexpr unsigned patternsSlot = selectedSlot + 1;
static_assert(patternsSlot < STORAGE_SLOT_GLOBAL && sizeof(PatternBank) <= STORAGE_PART_BYTES);
static_assert(sizeof(GlobalSettings) == 2);
Controller controller;
ScreenDump screenDump;
Controller::Presets presets;
Program pendingProgram;
PatternBank pendingPatterns;
GlobalSettings flashGlobals, pendingGlobals;
Byte pendingSelection;
unsigned flashSelection;
int saving = -1;

void readPresets()
{
    constexpr std::uintptr_t records = 0x0803d000;
    constexpr std::uintptr_t mirrors = 0x0803b000;
    for (unsigned i = 0; i < programCount; ++i) {
        auto& program = presets[i];
        if (storage_read(i, program.bytes.data(), program.bytes.size()) == programSize && program.valid()) continue;
        bool found = false;
        for (const auto base : {records, mirrors}) {
            const auto* sector = reinterpret_cast<const Byte*>(base + i * 0x200);
            if (sector[0x1ff] != 0x5a) continue;
            std::copy_n(sector, programSize, program.bytes.begin());
            if (program.valid()) { found = true; break; }
        }
        if (!found) program = factoryProgram(i);
    }
}

unsigned readSelection()
{
    Byte saved;
    if (storage_read(selectedSlot, &saved, 1) == 1 && saved < programCount) return saved;
    const auto* journal = reinterpret_cast<const Byte*>(0x0803a800);
    unsigned selected = 0;
    for (unsigned i = 0; i < 0x800 && journal[i] < programCount; ++i) selected = journal[i];
    return selected;
}

void readPatterns()
{
    PatternBank bank;
    if (storage_read(patternsSlot, &bank, sizeof bank) != sizeof bank) {
        bank = {};
        constexpr auto primary = 0x0803a000u;
        constexpr auto mirror = 0x08039800u;
        for (const auto area : {primary, mirror}) {
            const auto* flash = reinterpret_cast<const Byte*>(area);
            if (flash[0x7ff] != 0x5a) continue;
            for (unsigned slot = 0; slot < bank.records.size(); ++slot)
                __builtin_memcpy(&bank.records[slot], flash + 0x80 * slot, sizeof(Pattern));
            break;
        }
        const auto* journal = reinterpret_cast<const Byte*>(0x08039000);
        for (unsigned i = 0; i < 0x800 && journal[i] < bank.records.size(); ++i) bank.selected = journal[i];
    }
    controller.restorePatterns(bank);
}

GlobalSettings readGlobals()
{
    GlobalSettings settings;
    if (storage_read(STORAGE_SLOT_GLOBAL, &settings, sizeof settings) == sizeof settings && settings.valid())
        return settings;
    const auto* stock = reinterpret_cast<const Byte*>(0x0803f857);
    return {static_cast<Byte>(stock[0] < 2 ? stock[0] : 0), static_cast<Byte>(stock[1] < 2 ? stock[1] : 1)};
}

void serviceStorage()
{
    storage_poll(inputs_idle_ms() >= 25);
    if (storage_busy()) return;
    if (saving >= 0) {
        if (storage_last() == STORAGE_OK) {
            if (saving == patternsSlot) {
                const auto& bank = controller.patternBank();
                if (__builtin_memcmp(&bank, &pendingPatterns, sizeof bank) == 0) controller.patternSaveCompleted();
            } else if (saving == STORAGE_SLOT_GLOBAL) flashGlobals = pendingGlobals;
            else if (saving == selectedSlot) flashSelection = pendingSelection;
            else if (pendingProgram.bytes == controller.preset(saving).bytes) controller.saveStarted(saving);
        }
        saving = -1;
        if (storage_last() != STORAGE_OK) return;
    }
    const auto index = controller.pendingSave();
    if (index >= 0) {
        pendingProgram = controller.preset(index);
        if (storage_write(index, pendingProgram.bytes.data(), programSize) == STORAGE_OK) saving = index;
    } else if (controller.selected() != flashSelection) {
        pendingSelection = static_cast<Byte>(controller.selected());
        if (storage_write(selectedSlot, &pendingSelection, 1) == STORAGE_OK) saving = selectedSlot;
    } else if (controller.confirmedGlobals() != flashGlobals) {
        pendingGlobals = controller.confirmedGlobals();
        if (storage_write(STORAGE_SLOT_GLOBAL, &pendingGlobals, sizeof pendingGlobals) == STORAGE_OK)
            saving = STORAGE_SLOT_GLOBAL;
    } else if (controller.patternSavePending()) {
        pendingPatterns = controller.patternBank();
        if (storage_write(patternsSlot, &pendingPatterns, sizeof pendingPatterns) == STORAGE_OK) saving = patternsSlot;
    }
}

} // namespace

int main()
{
    initializeLights();
    Board::begin();
    Board::enableWatchdog();
    storage_init();
    readPresets();
    flashSelection = readSelection();
    controller.begin(presets, flashSelection);
    readPatterns();
    flashGlobals = readGlobals();
    controller.restoreGlobals(flashGlobals);
    for (unsigned i = 0; i < 3; ++i) controller.setCurve(i, Controls::keyCurve(i));
    controller.initPedal(Controls::pedalPinHigh());
    controller.setSerial(Board::serial());

    updateLights(controller);
    std::uint32_t lastLights = Board::millis(), lastFrame = 0;
    unsigned keyCurve = controller.keyboardCurve();
    for (;;) {
        Board::poll();
        const auto online = UsbMidi::ready();
        controller.setUsb(online);
        if (!online) screenDump.cancel();
        const auto now = Board::millis();
        controller.advance(now, Board::ticks());
        InputEvent event{};
        while (Controls::read(event)) controller.input(event, now);
        if (keyCurve != controller.keyboardCurve()) {
            keyCurve = controller.keyboardCurve();
            Controls::setKeyCurve(keyCurve);
        }
        UsbMidiPacket packet{};
        for (unsigned i = 0; i < 16 && controller.canReadUsb() && UsbMidi::read(packet); ++i) controller.receive(packet);
        if (controller.bootloaderRequested()) Board::rebootToBootloader();

        if (!screenDump.active()) {
            const auto request = controller.takeScreenRequest();
            if (request >= 0) screenDump.start(request, controller.deviceId());
        }
        if (!screenDump.active() || screenDump.atBoundary()) {
            while (const auto* usb = controller.usbOutput()) {
                if (!UsbMidi::write(*usb)) break;
                controller.popUsb();
            }
        }
        if (screenDump.active() && (!screenDump.atBoundary() || !controller.usbOutput())) {
            for (unsigned i = 0; i < 32; ++i) {
                if (!UsbMidi::write(screenDump.packet(lcd_framebuffer()))) break;
                screenDump.commitPacket();
                if (screenDump.atBoundary()) break;
            }
        }
        while (const auto* midi = controller.dinOutput()) {
            const auto n = Controller::midiLength((*midi)[0]);
            if (!DinMidi::write(midi->data() + 1, n)) break;
            controller.popDin();
        }
        if (now - lastLights >= 5) {
            updateLights(controller);
            lastLights = now;
        }
        if (now - lastFrame >= 30 && !screenDump.active() && !Display::busy()) {
            drawPanel(controller.view());
            lastFrame = now;
        }
        serviceStorage();
    }
}
