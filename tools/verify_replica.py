#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the rebuilt application with the supplied v1.43 image without connecting a device."""

import argparse
from itertools import permutations, product
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_MCLASS, UC_MODE_THUMB
from unicorn.arm_const import (
    UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_SP, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
    UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R12,
)

import mkimage
import mpk4_layout as layout

ROOT = Path(__file__).resolve().parents[1]
RAM = 0x20000000
STOP = 0x08000200


def word(data, offset=0):
    return struct.unpack_from("<I", data, offset)[0]


def image_machine(image):
    machine = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    machine.mem_map(layout.BASE, layout.IMG_SIZE)
    machine.mem_write(layout.BASE, image)
    machine.mem_map(RAM, 0x18000)
    return machine


def call(machine, address, *args, budget=400000):
    machine.reg_write(UC_ARM_REG_SP, RAM + 0x17600)
    machine.reg_write(UC_ARM_REG_LR, STOP | 1)
    for register, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2), args):
        machine.reg_write(register, value)
    machine.emu_start(address | 1, STOP, count=budget)
    assert machine.reg_read(UC_ARM_REG_PC) == STOP, f"argument {args} at {address:#x} did not return"
    return machine.reg_read(UC_ARM_REG_R0)


def check_usb(stock, firmware, symbols, image):
    manufacturer, product, serial, interface, configuration = 1, 2, 3, 4, 5
    usb = (
        ("device", 0x0801E77E, "tud_descriptor_device_cb", (), 18),
        ("config", 0x0801E794, "tud_descriptor_configuration_cb", (0,), 176),
        ("HID report", None, "tud_hid_descriptor_report_cb", (0,), 52),
    )
    for name, stock_fn, function, args, size in usb:
        stock_pointer = word(stock.mem_read(call(stock, stock_fn), 8), 4) if stock_fn else RAM + 0x7F4
        real = stock.mem_read(stock_pointer, size)
        got = firmware.mem_read(call(firmware, symbols[function], *args), size)
        assert got == real, (name, got.hex(), real.hex())
    ids = {manufacturer: 0x0801E7A4, product: 0x0801E7BA, serial: 0x0801E7D0,
           interface: 0x0801E7DA, configuration: 0x0801E7F0}
    for index in range(11):
        if index:
            fn = ids.get(index, 0x0801E806)
            pointer = word(stock.mem_read(call(stock, fn, index), 8), 4)
            size = stock.mem_read(pointer, 1)[0]
            want = stock.mem_read(pointer, size)
        else:
            want = bytes.fromhex("04 03 09 04")
        got = firmware.mem_read(call(firmware, symbols["tud_descriptor_string_cb"], index, 0x0409), len(want))
        assert got == want, (index, got.hex(), want.hex())
    palette = firmware.mem_read(symbols["_ZN4mpk45stock7paletteE"], 512)
    for index in range(128):
        assert word(palette, index * 4) == word(image, 0x2CA6C + index * 8) & 0xFFFFFF
    print("Compiled USB device/config/HID/11 strings and 128 RGB entries match v1.43")


def check_compiled_undo(stock, firmware, symbols, image):
    # Exercise the actual ARM BSP's shift-register bytes with DMA completion modeled.
    undo = 13
    undo_pin = stock.mem_read(RAM + 11 * 32, 1)[0]
    assert undo_pin == 0x24 and firmware.mem_read(symbols["BTN_LEDS"] + undo * 2, 1)[0] == undo_pin
    peripheral_pages = (0x40000000, 0x40013000, 0x40020000, 0x40026000)
    for page in peripheral_pages:
        firmware.mem_map(page, 0x2000)
    pristine = bytes(firmware.mem_read(RAM, 0x18000))

    def run(function, *args):
        return call(firmware, symbols[function], *args)

    def undo_duty():
        firmware.mem_write(symbols["led_only"], b"\x01")
        firmware.mem_write(0x40026000, struct.pack("<I", 1 << 9))  # DMA1 channel 3 complete
        lit = 0
        for phase in range(32):
            firmware.mem_write(symbols["led_phase"], b"\x00")
            firmware.mem_write(symbols["led_frame"], bytes((phase,)))
            for _ in range(5):
                run("TMR3_GLOBAL_IRQHandler")
            encoded = firmware.mem_read(symbols["led_tx"] + undo_pin // 8, 1)[0]
            lit += not (encoded & (1 << (undo_pin % 8)))
        return lit

    controller = symbols["_ZN12_GLOBAL__N_110controllerE"]
    presets = symbols["_ZN12_GLOBAL__N_17presetsE"]
    packet = RAM + 0x17500
    midi = "_ZN4mpk45stock10Controller7receiveERKSt5arrayIhLj4EE"
    repaint = "_ZN4mpk45stock12updateLightsERKNS0_10ControllerE"
    try:
        run("_ZN4mpk45stock16initializeLightsEv")
        assert undo_duty() == 2
        for slot, cable in ((0, 1), (1, 2), (2, 0), (15, 3)):
            firmware.mem_write(RAM, pristine)
            for index in range(16):
                start = 0x3d000 + index * 512
                firmware.mem_write(presets + 275 * index, image[start:start + 275])
            run("_ZN4mpk45stock10Controller5beginERKSt5arrayINS0_7ProgramELj16EEj", controller, presets, slot)
            run("_ZN4mpk45stock10Controller6setUsbEb", controller, 1)
            run(repaint, controller)
            levels = [undo_duty()]
            for port, status, velocity in ((cable, 0x96, 127), (cable, 0x80, 64),
                                           ((cable + 1) % 4, 0x96, 127), (cable, 0x90, 127)):
                firmware.mem_write(packet, bytes((port << 4 | status >> 4, status, 73, velocity)))
                run(midi, controller, packet)
                run(repaint, controller)
                levels.append(undo_duty())
            assert levels == [2, 32, 0, 0, 3], (slot, levels)
    finally:
        firmware.mem_write(RAM, pristine)
        for page in peripheral_pages:
            firmware.mem_unmap(page, 0x2000)
    print("Compiled Undo pin 0x24 and PWM frames verified at boot and after feedback in four profiles")


def reference_session(stock, pristine, image, slot, messages, display=None, configured=False):
    stock.mem_write(RAM, pristine)
    start = 0x3D000 + slot * 0x200
    stock.mem_write(RAM + 0xF900, image[start:start + 275])
    stock.mem_write(RAM + 0xFD14, image[0x3A000:0x3A019])
    stock.mem_write(RAM + 0xD0A0, image[0x3F800:0x40000])
    stock.mem_write(RAM + 0x1054E, struct.pack("<H", 120))
    stock.mem_write(RAM + 0x105CC, bytes([slot]))
    stock.mem_write(RAM + 0x105E0, b"\x04")
    cable_for_slot = {0: 1, 1: 2, 15: 3}
    stock.mem_write(RAM + 0x89C, bytes([cable_for_slot.get(slot, 0)]))
    if display is not None:
        stock.mem_write(RAM + 0x6CA0, display)
    emitted = [bytearray() for _ in range(4)]

    def write_byte(machine, _address, _size, _user):
        cable = machine.reg_read(UC_ARM_REG_R0) & 255
        emitted[cable].append(machine.reg_read(UC_ARM_REG_R1) & 255)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def usb_ready(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_R0, 3)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def skip_flash(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hooks = [stock.hook_add(UC_HOOK_CODE, write_byte, begin=0x0800F2B0, end=0x0800F2B0)]
    if configured:
        hooks.append(stock.hook_add(UC_HOOK_CODE, usb_ready, begin=0x080112EC, end=0x080112EC))
        hooks.append(stock.hook_add(UC_HOOK_CODE, skip_flash, begin=0x0801B67E, end=0x0801B67E))
    try:
        replies = []
        for cable, packet in messages:
            for output in emitted:
                output.clear()
            for value in packet:
                call(stock, 0x0800C8A4, cable, value, budget=3_000_000 if display or configured else 400000)
            replies.append(tuple(map(bytes, emitted)))
        return replies
    finally:
        for hook in hooks:
            stock.hook_del(hook)


def reference_sysex(stock, pristine, image, slot, packet, cable, display=None):
    [replies] = reference_session(stock, pristine, image, slot, [(cable, packet)], display)
    assert all(not data for i, data in enumerate(replies) if i != cable)
    return replies[cable]


def vendor_message(command, *payload):
    return bytes((0xF0, 0x47, 0, 0x5D, command, len(payload) >> 7, len(payload) & 127, *payload, 0xF7))


def check_host_sessions(stock, pristine, image, native):
    def actual_session(slot, messages):
        args = [arg for cable, packet in messages for arg in (cable, packet.hex())]
        lines = native("session", slot, *args).splitlines()
        return [tuple(bytes.fromhex(part) for part in line.split("|")[:-1]) for line in lines]

    def session(slot, messages):
        messages = [(cable, vendor_message(*message)) for cable, *message in messages]
        want = reference_session(stock, pristine, image, slot, messages, configured=True)
        actual = actual_session(slot, messages)
        assert actual == want, (slot, messages, actual, want)
        return len(messages)

    count = session(0, [
        (1, 0x1C, 2), (1, 0x2A, 1), (1, 0x2B), (1, 0x2D), (1, 0x3A), (1, 0x2E, 1),
        (1, 0x2A), (1, 0x2C), (1, 0x2C, 0), (1, 0x2C), (1, 0x2E, 0), (1, 0x1C, 0),
    ])
    count += session(1, [
        (2, 0x19, 1, *b"Plugin Preset".ljust(16)), (2, 0x19), (2, 0x1C, 1),
        (2, 0x3A, 1), (2, 0x3A), (2, 0x3B, 6), (2, 0x3B), (2, 0x1C, 0),
    ])
    count += session(2, [
        (3, 0x2D, 3), (3, 0x2D), (3, 0x1C, 3, *b"NKS Preset".ljust(16)),
        (3, 0x19), (3, 0x2B, 0), (3, 0x2B), (3, 0x2D, 0), (1, 0x1C, 2),
        (2, 0x2D, 1), (2, 0x1C, 1), (2, 0x2D, 2), (2, 0x2D), (0, 0x13, 2),
    ])
    for slot, cable, mode in ((0, 1, 0), (1, 2, 1), (15, 3, 3)):
        count += session(slot, [
            (cable, 0x12, 0, 64), (cable, 0x60, 0, 0, 0, 0), (0, 0x2C),
            (cable, 0x2D, mode), (cable, 0x60, 0, 0, 0, 0),
        ])
        for port in range(4):
            count += session(slot, [
                (port, 0x2C, 1), (cable, 0x2C),
                (port, 0x2C, 0), (cable, 0x2C),
                (port, 0x12, 0, 73), (cable, 0x60, 0, 0, 0, 0),
            ])
    print(f"{count} stateful DAW, Plugin and NKS SysEx exchanges match v1.43 on all four cables")

    count = session(1, [
        (3, 0x2C, 1), (3, 0x2C), (3, 0x2D, 3), (3, 0x2C), (3, 0x1C, 3), (3, 0x2C),
        (0, 0x2C, 1), (3, 0x2C), (3, 0x1C, 0), (3, 0x2C), (3, 0x19, 3), (3, 0x2C),
        (3, 0x2D, 3), (3, 0x2C), (3, 0x2C, 1), (3, 0x62, 16), (3, 0x2C),
    ])
    count += session(15, [
        (1, 0x19, 2), (2, 0x19, 1), (3, 0x1C, 3), (3, 0x2C),
        (3, 0x2C, 1), (1, 0x2C, 0), (3, 0x2C), (3, 0x2C, 2), (3, 0x2C),
        (2, 0x6A, 1, 3, 1), (3, 0x6A, 1, 3), (3, 0x6A, 0, 103),
    ])
    nks_preset = bytearray(image[0x3EE00:0x3EE00 + 275])
    nks_preset[0x10F] = 1
    for knob in range(8):
        nks_preset[0x70 + 20 * knob] = knob % 2
    for port in range(4):
        count += session(15, [(port, 0x64, 0, *nks_preset), (3, 0x66, 0), (3, 0x2D)] + [
            (3, 0x6A, index >> 7, index & 127) for index in range(103, 132, 4)
        ])
    print(f"{count} NKS mode exchanges match v1.43 across direct writes, screen lifetime and preset reloads")

    hosts = ((1, 2), (2, 1), (3, 3))
    mode_query = (0, vendor_message(0x2D))
    for slot in (0, 1, 2, 15):
        for order in permutations(hosts):
            packets = []
            for cable, profile in order:
                name = f"HOST {profile}".encode().ljust(16)
                packets.extend(((cable, vendor_message(0x1C, profile, *name)), mode_query))
                packets.append((cable, vendor_message(0x1C, profile)))
            original = reference_session(stock, pristine, image, slot, packets, configured=True)
            assert actual_session(slot, packets) == original, (slot, order, original)

    for slot, (cable, profile) in zip((0, 1, 15), hosts):
        packets = [(cable, vendor_message(0x1C, profile))]
        packets.extend((port, vendor_message(0x1C, other)) for port, other in hosts if port != cable)
        packets.extend(((cable, vendor_message(0x1C, 0)), mode_query))
        original = reference_session(stock, pristine, image, slot, packets, configured=True)
        assert actual_session(slot, packets) == original, (slot, packets, original)
    print("All 24 stock startup orders keep their selected slots and match host replies")

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr)
             for addr in (0x0801B67E, 0x08011642, 0x0801BB16)]
    try:
        for slot in range(16):
            reference_session(stock, pristine, image, slot, [])
            call(stock, 0x0801F87A, 12)
            expected = stock.mem_read(RAM + 0x105CC, 1)[0]
            assert int(native("panel-mode", slot)) == expected, (slot, expected)
    finally:
        for hook in hooks:
            stock.hook_del(hook)
    print("All 16 stock PLUGIN/DAW panel transitions match v1.43")

    messages = [
        (1, vendor_message(0x1C, 2)),
        (1, vendor_message(0x10, 0, 1, *b"DAW LIVE")),
        (2, vendor_message(0x2D, 1)),
        (2, vendor_message(0x19, 1)),
        (3, vendor_message(0x2D, 3)),
        (3, vendor_message(0x19, 3)),
        (3, vendor_message(0x10, 0, 2, *b"NKS LIVE")),
        (0, vendor_message(0x2D, 0)),
        (1, vendor_message(0x19, 2)),
        (0, vendor_message(0x2D, 0)),
        (1, vendor_message(0x1C, 0)),
        (1, vendor_message(0x19, 2)),
    ]
    original = reference_session(stock, pristine, image, 0, messages, configured=True)
    assert actual_session(0, messages) == original
    draws = []

    def capture_row(machine, _address, _size, _user):
        row = machine.reg_read(UC_ARM_REG_R0)
        text = bytes(machine.mem_read(machine.reg_read(UC_ARM_REG_R3), 32)).split(b"\0")[0]
        draws.append((row, text))
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hook = stock.hook_add(UC_HOOK_CODE, capture_row, begin=0x08014D56, end=0x08014D56)
    try:
        call(stock, 0x08010174)
    finally:
        stock.hook_del(hook)
    assert (1, b"DAW LIVE") in draws, draws
    print("DAW reclaims buffered rows after SIC and NKS with the same mode and screen packets as v1.43")

def check_stock_knob_output(stock, pristine, image):
    emitted = []

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def capture_cc(machine, address, size, user):
        regs = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
        emitted.append(tuple(machine.reg_read(reg) & 127 for reg in regs))
        skip(machine, address, size, user)

    def turn_knob(machine, _address, _size, _user):
        index = machine.mem_read(machine.reg_read(UC_ARM_REG_R6), 1)[0]
        if index != 0:
            machine.reg_write(UC_ARM_REG_PC, 0x08021307)
            return
        machine.reg_write(UC_ARM_REG_R4, RAM + 0xFEE0)
        machine.reg_write(UC_ARM_REG_R12, RAM + 0x104C0)
        machine.reg_write(UC_ARM_REG_R5, (2 * direction) & 0xffffffff)
        machine.reg_write(UC_ARM_REG_PC, 0x080209AF)

    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr)
             for addr in (0x080215F0, 0x08021340, 0x08011994, 0x08011C7A)]
    for addr, callback in ((0x080207D8, turn_knob), (0x0800C2B6, capture_cc)):
        hooks.append(stock.hook_add(UC_HOOK_CODE, callback, begin=addr, end=addr))
    try:
        for port, mode in ((1, 0), (2, 1), (3, 3)):
            for relative in (False, True):
                for direction in (1, -1):
                    messages = [(port, vendor_message(0x2D, mode))]
                    if relative:
                        messages.append((0, vendor_message(0x2C, 1)))
                    elif port != 1:
                        messages.append((port, vendor_message(0x12, 0, 63)))
                    reference_session(stock, pristine, image, 1, messages, configured=True)
                    stock.mem_write(RAM + 0x104C0, struct.pack("<Q", 20000))
                    emitted.clear()
                    call(stock, 0x080207A4)
                    value = (direction & 127) if port == 1 or relative else 63 + direction
                    routes = (4, port) if port == 1 else (4, 0, port)
                    assert emitted == [(route, 0, 24, value) for route in routes], (port, relative, direction, emitted)
    finally:
        for hook in hooks:
            stock.hook_del(hook)
    print("Stock knob rotation confirms 12 independent Abs/Rel and USB/DIN routing traces")


def check_screen_heartbeat(stock, pristine, image, native):
    reference_session(stock, pristine, image, 0, [
        (1, vendor_message(0x1C, 2)), (1, vendor_message(0x10, 0, 1, *b"DAW")),
    ])
    emitted = bytearray()

    def tx(machine, _address, _size, _user):
        assert machine.reg_read(UC_ARM_REG_R0) == 1
        emitted.append(machine.reg_read(UC_ARM_REG_R1) & 255)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def skip_lcd(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hooks = [stock.hook_add(UC_HOOK_CODE, callback, begin=addr, end=addr)
             for callback, addr in ((tx, 0x0800F2B0), (skip_lcd, 0x08014D56))]
    try:
        want = []
        for now in (2000, 2001, 4002, 6003, 7001):
            stock.mem_write(RAM + 0x104C0, struct.pack("<Q", now * 50))
            call(stock, 0x08010174)
            want.append(bytes(emitted))
            emitted.clear()
    finally:
        for hook in hooks:
            stock.hook_del(hook)
    actual = [bytes.fromhex(line.removesuffix("|")) for line in native("host-heartbeat").splitlines()]
    assert actual == want, (actual, want)
    print("Screen heartbeat, ownership timeout and host reacquisition regression passed")


def check_stock_daw_overlay(stock, pristine, image):
    fields = b"Low Gain" + bytes(56) + b"-1.0 dB\0" + bytes(56)
    reference_session(stock, pristine, image, 0, [
        (1, vendor_message(0x1C, 2)),
        (1, vendor_message(0x14, 3, 0, 1, 31, 63, 31, 0, 50, 18)),
        (1, vendor_message(0x10, 3, 0, *b"1-808 Core Kit")),
        (1, vendor_message(0x1D, *fields)),
    ], configured=True)
    assert bytes(stock.mem_read(RAM + 0x10038, 16)) == b"Low Gain-1.0 dB\0"
    stock.mem_write(RAM + 0x105B2, b"\x01")
    rows = []

    def capture_row(machine, _address, _size, _user):
        registers = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
        index, font, alignment, pointer = (machine.reg_read(reg) for reg in registers)
        foreground, background = struct.unpack("<II", machine.mem_read(machine.reg_read(UC_ARM_REG_SP), 8))
        label = bytes(machine.mem_read(pointer, 33)).split(b"\0")[0]
        rows.append((index, font, alignment, foreground, background, label))
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hook = stock.hook_add(UC_HOOK_CODE, capture_row, begin=0x08014D56, end=0x08014D56)
    try:
        call(stock, 0x08010174)
        assert rows == [(0, 3, 1, 0xffff, 0x0652, b"1-808 Core Kit")], rows
        rows.clear()
        call(stock, 0x08011C7A, RAM + 0x10038)
        assert stock.mem_read(RAM + 0x105E3, 1)[0] == 4
        stock.mem_write(RAM + 0x105AC, b"\x00")
        call(stock, 0x08011786)
        assert rows == [(1, 3, 1, 0xffff, 0, b"Low Gain"), (2, 3, 1, 0xffff, 0, b"-1.0 dB")], rows
        assert struct.unpack("<Q", stock.mem_read(RAM + 0x340, 8))[0] == 150_000
    finally:
        stock.hook_del(hook)
    print("Stock DAW parameter overlay updates centered white rows 1 and 2 for 3 seconds")


def check_stock_local_overlay(stock, pristine, image):
    screen, owner, request = (RAM + offset for offset in (0x105E0, 0x105AA, 0x105E3))
    stack = RAM + 0x17600
    payload = RAM + 0x10328

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr)
             for addr in (0x0801D27C, 0x0801D400, 0x0801D0AE, 0x0801D06E, 0x080149B4)]
    try:
        for claimed in (0, 1):
            for knob in (False, True):
                stock.mem_write(RAM, pristine)
                preset = image[0x3D400:0x3D400 + 275]
                stock.mem_write(RAM + 0xF900, preset)
                stock.mem_write(RAM + 0x105B2, b"\x01")
                stock.mem_write(owner, bytes((claimed,)))
                stock.mem_write(screen, b"\x01")
                stock.mem_write(request, b"\x00")
                if knob:
                    stock.reg_write(UC_ARM_REG_R3, 0)
                    stock.mem_write(stack, struct.pack("<II", RAM + 0xF971, 0))
                    call(stock, 0x08011994, 0, 24, 4)
                else:
                    stock.reg_write(UC_ARM_REG_R3, 37)
                    stock.mem_write(stack, struct.pack("<II", 90, 1))
                    call(stock, 0x08011800, 1, 0, 1)
                assert stock.mem_read(request, 1)[0] == (0 if claimed else 2 if knob else 1)
                if claimed:
                    continue
                if knob:
                    assert bytes(stock.mem_read(payload, 4)) == bytes((0, 24, 4, 0))
                else:
                    assert bytes(stock.mem_read(payload, 5)) == bytes((1, 37, 90, 1, 0))
                call(stock, 0x08011786)
                assert struct.unpack("<Q", stock.mem_read(RAM + 0x340, 8))[0] == 150_000
    finally:
        for hook in hooks:
            stock.hook_del(hook)
        stock.mem_write(RAM, pristine)
    print("Stock local Pad and knob overlays wait three seconds and yield to an owned host display")


def check_stock_wheel_overlay(stock, pristine, image):
    rows = []

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def draw(machine, _address, _size, _user):
        y = machine.reg_read(UC_ARM_REG_R2)
        pointer = machine.reg_read(UC_ARM_REG_R3)
        rows.append((y, bytes(machine.mem_read(pointer, 20)).split(b"\0")[0]))
        skip(machine, _address, _size, _user)

    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=address, end=address)
             for address in (0x0801D400, 0x0801D0AE, 0x0801D06E, 0x080149B4, 0x08014AE8)]
    hooks.append(stock.hook_add(UC_HOOK_CODE, draw, begin=0x0801D27C, end=0x0801D27C))
    try:
        for pitch, value, digits in ((1, 0, b"00000"), (1, 8192, b"08192"), (1, 16383, b"16383"),
                                     (0, 0, b"000"), (0, 63, b"063"), (0, 127, b"127")):
            for owner in (0, 1):
                reference_session(stock, pristine, image, 2, [])
                stock.mem_write(RAM + 0x105B2, b"\x01")
                stock.mem_write(RAM + 0x105E0, b"\x01")
                stock.mem_write(RAM + 0x105AA, bytes((owner,)))
                stock.reg_write(UC_ARM_REG_R3, value)
                call(stock, 0x08011E2A, pitch, 0, 1 - pitch)
                assert stock.mem_read(RAM + 0x105E3, 1)[0] == (0 if owner else 7)
                if not owner:
                    rows.clear()
                    call(stock, 0x08011786)
                    assert rows[-2:] == [(24, b"PITCH" if pitch else b"Modulation"), (48, digits)], rows
                    assert struct.unpack("<Q", stock.mem_read(RAM + 0x340, 8))[0] == 150_000
    finally:
        for hook in hooks:
            stock.hook_del(hook)
        stock.mem_write(RAM, pristine)
    print("Stock Pitch and Modulation overlay formats, three-second timer and ownership gate checked")


def check_host_row_geometry(stock, pristine, image):
    fills = []

    def capture_fill(machine, _address, _size, _user):
        fills.append(tuple(machine.reg_read(reg) for reg in (UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)))
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hook = stock.hook_add(UC_HOOK_CODE, capture_fill, begin=0x0801D0AE, end=0x0801D0AE)
    try:
        for slot, cable, profile in ((1, 2, 1), (15, 3, 3)):
            for layout, height in enumerate((16, 24)):
                for row in range(5):
                    messages = ((0x1C, profile), (0x14, 0, row, 1, 31, 63, 31, 0, 0, 31), (0x15, row, layout))
                    reference_session(stock, pristine, image, slot,
                                      [(cable, vendor_message(*message)) for message in messages])
                    fills.clear()
                    call(stock, 0x08010174)
                    assert fills == [(row * height, height, 31)], (slot, layout, row, fills)
    finally:
        stock.hook_del(hook)
    print("20 SIC and NKS erase bands match v1.43 starting rows, heights and retained background")


def check_pitch(stock, pristine, native):
    stock.mem_write(RAM, pristine)
    cases = [(mode, 0, False, -1, 0) for mode in range(19)]
    cases += [(mode, 6, True, -1, 0) for mode in range(19)]
    cases += [(mode, root, False, chord, inversion)
              for mode, root in ((0, 0), (1, 6), (4, 6), (5, 0), (12, 6), (18, 0))
              for chord, inversion in ((0, 0), (2, 0), (3, 1), (4, 2), (5, 3))]
    count = 0
    for mode, root, ignore, chord, inversion in cases:
        before = bytes((1, int(ignore), root, mode, int(chord >= 0), max(chord, 0), inversion))
        stock.mem_write(RAM + 0x57C, before)
        stock.mem_write(RAM + 0x1057A, bytes([bool(inversion)]))
        got = native("pitch", mode, root, int(ignore), chord, inversion).splitlines()
        assert len(got) == 25
        for key, line in enumerate(got):
            actual = bytes.fromhex(line.removesuffix("|"))
            pitch = call(stock, 0x0801818C, 48 + key) & 255
            if pitch == 0xFF:
                expected = b""
            elif chord < 0:
                expected = bytes([pitch])
            else:
                stock.mem_write(RAM + 0x17620, bytes(8))
                call(stock, 0x080182C4, pitch, RAM + 0x17620, RAM + 0x17627)
                [length] = stock.mem_read(RAM + 0x17627, 1)
                expected = bytes(dict.fromkeys(stock.mem_read(RAM + 0x17620, length)))
            assert actual == expected, (mode, root, ignore, chord, inversion, key, actual, expected)
            count += 1
    print(f"{count} Scale and Chord key presses match v1.43 pitches")


def check_repeat_grid(stock, native):
    for division in range(8):
        for swing in (50, 58, 75):
            call(stock, 0x08018AC8, division, swing - 50)
            first, second = stock.mem_read(RAM + 0x10593, 2)
            actual = [int(value) for value in native("repeat-grid", division, swing).split()]
            expected = [0, first // 2, first, first + second // 2, first + second]
            assert actual == expected, (division, swing, actual, expected)
    print("24 Note Repeat grids match the v1.43 division and swing intervals at 50% gate")


def stock_arp_trace(stock, pristine, image, mode, octaves, mutate, steps,
                    division=4, swing=0, edit=None, external=False):
    stock.mem_write(RAM, pristine)
    stock.mem_write(RAM + 0xF900, image[0x3D400:0x3D400 + 275])
    for index, (pitch, order) in enumerate(((48, 2), (52, 1), (55, 3))):
        key = RAM + 0xE0A0 + index * 40
        stock.mem_write(key + 0x1F, bytes([order, order]))
        stock.mem_write(key + 0x10, bytes([0, pitch, 90 + index]))
    pattern = bytearray(image[0x3A000:0x3A019])
    pattern[1:5] = bytes((mode, division, octaves, swing))
    if steps:
        pattern[9:] = steps
    stock.mem_write(RAM + 0xFD14, bytes(pattern))
    stock.mem_write(RAM + 0xF2A4, bytes(pattern))
    stock.mem_write(RAM + 0x58B, bytes([1, bool(steps)]))  # Arp enable, Pattern enable
    stock.mem_write(RAM + 0x583, b"\x01")                 # Latch
    stock.mem_write(RAM + 0x584, bytes([bool(mutate), mutate, 50]))
    stock.mem_write(RAM + 0x10587, b"\x01")               # Reset the grid
    stock.mem_write(RAM + 0x1058C, b"\x01")               # Chord is latched
    if external:
        stock.mem_write(RAM + 0x587, b"\x01")
        stock.mem_write(RAM + 0x105B8, b"\x01")
    call(stock, 0x08016C30)
    call(stock, 0x08018A78, division, swing)
    events = []

    def event(machine, address, _size, _user):
        on = int(address == 0x08019628)
        pitch = machine.reg_read(UC_ARM_REG_R1) & 255
        velocity = machine.reg_read(UC_ARM_REG_R2) & 255
        events.append((pulse, on, pitch, velocity))

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def knob_input(machine, _address, _size, _user):
        index = machine.mem_read(machine.reg_read(UC_ARM_REG_R6), 1)[0]
        machine.reg_write(UC_ARM_REG_R5, (2 * delta) & 0xffffffff)
        machine.reg_write(UC_ARM_REG_PC, 0x080209AF if index == knob else 0x08021307)

    hooks = [stock.hook_add(UC_HOOK_CODE, event, begin=addr, end=addr)
             for addr in (0x08019628, 0x080196BC)]
    try:
        if edit:
            field, edit_at, delta, source = edit
            stock.mem_write(RAM + 0x105CC, b"\x02")
            stock.mem_write(RAM + 0x105E0, b"\x0f")  # Arp Setup
            stock.mem_write(RAM + 0x105E4, bytes((1, field)))
            hooks.extend(stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr)
                         for addr in (0x08012024, 0x080215F0, 0x08021340, 0x0801B5EE, 0x0801BB16))
            if source == 1:
                knob, steps_per_edit = {1: (2, 11), 2: (0, 11), 3: (3, 11), 4: (1, 6), 9: (6, 4)}[field]
                hooks.append(stock.hook_add(UC_HOOK_CODE, knob_input, begin=0x080207D8, end=0x080207D8))
        for pulse in range(241):
            stock.mem_write(RAM + 0x10534, struct.pack("<I", pulse))
            call(stock, 0x080174A4)
            if edit and pulse == edit_at:
                if source == 0:
                    call(stock, 0x08021C40, delta & 0xffffffff)
                elif source == 1:
                    for _ in range(steps_per_edit):
                        call(stock, 0x080207A4)
                else:
                    stock.mem_write(RAM + 0x10574, b"\x01")  # Hold Arp for the key shortcut.
                    call(stock, 0x080168F4, division + delta, 90)
                    stock.mem_write(RAM + 0x10574, b"\x00")
    finally:
        for hook in hooks:
            stock.hook_del(hook)
    return events


def check_arp_grid(stock, pristine, image, native):
    cases = [(mode, octaves, 0, b"") for mode in range(7) for octaves in (0, 1)]
    cases += [(0, 1, 23, b""), (5, 1, 50, b"")]
    cases += [(0, 0, 0, bytes(steps + [1] * 12))
              for steps in ([3, 9, 1, 5], [1, 13, 1, 5], [5, 5, 5, 1], [5, 9, 0, 1])]
    for mode, octaves, mutate, steps in cases:
        expected = stock_arp_trace(stock, pristine, image, mode, octaves, mutate, steps)
        actual = [tuple(map(int, line.split()))
                  for line in native("arp-grid", mode, octaves, mutate, steps.hex()).splitlines()]
        assert actual == expected, (mode, octaves, mutate, steps.hex(), actual, expected)
    print(f"{len(cases)} Arp event traces match v1.43 notes, velocities and 96 PPQN pulse positions")


def check_arp_live_edits(stock, pristine, image, native):
    cases = (
        # Field, delta, initial division and swing offset, edit pulses.
        (2, 1, 4, 0, (5, 7, 15, 29, 39)),     # DIV: faster, across the gate or grid edge
        (2, -1, 5, 0, (5, 16, 32, 47)),       # DIV: slower
        (4, 1, 4, 12, (5, 29, 47)),           # SWING: cross an integer pulse boundary
        (4, -1, 4, 13, (14, 29, 47)),
        (4, -1, 4, 0, (5, 29)),               # SWING at minimum
        (2, 1, 7, 0, (2, 5)),                 # DIV at maximum
        (9, -1, 2, 0, (5, 29, 50, 80)),       # GATE: changes the next gate's length
        (1, 1, 4, 0, (5, 29, 39)),            # MODE
        (3, 1, 4, 0, (5, 29, 39)),            # OCT
    )
    accented = bytes([1, 3, 1, 3, 1, 3, 1, 3] + [1] * 8)
    count = 0
    for field, delta, division, swing, pulses in cases:
        sources = (0, 1, 2) if field == 2 and division == 4 else (0, 1)
        for source in sources:
            for steps in (b"", accented):
                for external in (False, True):
                    for pulse in pulses:
                        edit = (field, pulse, delta, source)
                        expected = stock_arp_trace(stock, pristine, image, 0, 0, 0, steps,
                                                   division, swing, edit, external)
                        actual = [tuple(map(int, line.split())) for line in native(
                            "arp-live-edit", division, swing, *edit, int(external), steps.hex()).splitlines()]
                        case = division, swing, edit, external, bool(steps)
                        assert actual == expected, (case, actual, expected)
                        count += 1
    print(f"{count} live Arp edits match v1.43 note edges on internal and external clock")


def check_arp_articulation_edits(stock, pristine, image, native):
    # Reproduce the original audit matrix, then vary the special step,
    # direction, clock source and control used for the edit.
    cases = [
        (flags, 0, 4, swing, (field, pulse, 1, 0), external)
        for flags, (field, swing), pulse, external
        in product((1, 5, 9, 13), ((2, 0), (4, 12)), (1, 5, 7, 10), (False, True))
    ]
    edits = ((2, 4, 0, 1), (2, 5, 0, -1), (4, 4, 12, 1))
    for flags, index, (field, div, swing, delta), control, offset, external in product(
            (5, 9, 13), range(3), edits, (0, 1), (1, 5, 10), (False, True)):
        pulse = index * (24 if div == 4 else 16) + offset
        cases.append((flags, index, div, swing, (field, pulse, delta, control), external))

    for flags, index, div, swing, edit, external in cases:
        steps = bytearray([1] * 16)
        steps[index] = flags
        expected = stock_arp_trace(stock, pristine, image, 0, 0, 0, steps, div, swing, edit, external)
        actual = [tuple(map(int, line.split())) for line in native(
            "arp-live-edit", div, swing, *edit, int(external), steps.hex()).splitlines()]
        assert actual == expected, (flags, index, div, swing, edit, external, actual[:9], expected[:9])
    print(f"{len(cases)} live Ratchet/Sustain timing edit traces match v1.43")


def check_preset_tempo(stock, pristine, image, native):
    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    saved = bytearray(275)

    def save_byte(machine, address, size, user):
        saved[machine.reg_read(UC_ARM_REG_R2)] = machine.reg_read(UC_ARM_REG_R1) & 127
        skip(machine, address, size, user)

    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr)
             for addr in (0x0802024E, 0x08013508, 0x080215F0, 0x08021340, 0x0801BB16)]
    hooks.append(stock.hook_add(UC_HOOK_CODE, save_byte, begin=0x0801B45E, end=0x0801B45E))
    try:
        for bpm in (120, 127, 128, 180, 240):
            reference_session(stock, pristine, image, 2, [])
            stock.mem_write(RAM + 0x105E0, b"\x0b")  # Save To
            stock.mem_write(RAM + 0x105E6, b"\x03")  # next User slot
            stock.mem_write(RAM + 0x57A, b"\x05")    # octave +1
            stock.mem_write(RAM + 0x1054E, struct.pack("<H", bpm))
            call(stock, 0x0801F87A, 14)
            stock.mem_write(RAM + 0xF900, bytes(saved))
            stock.mem_write(RAM + 0x1054E, struct.pack("<H", 120))
            call(stock, 0x08015FC6)
            loaded = struct.unpack("<H", stock.mem_read(RAM + 0x1054E, 2))[0]
            octave = stock.mem_read(RAM + 0x57A, 1)[0] - 4
            actual = tuple(map(int, native("preset-tempo", bpm).split()))
            assert actual == (saved[0x12], saved[0x13], loaded, octave), (bpm, actual, loaded, octave)
    finally:
        for hook in hooks:
            stock.hook_del(hook)
    print("Five stock Save To tempos and octave retention match v1.43")


def check_knob_edit_notices(stock, pristine, image, native):
    sent = [bytearray() for _ in range(4)]
    configured = True

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def usb_state(machine, address, size, user):
        machine.reg_write(UC_ARM_REG_R0, 3 if configured else 0)
        skip(machine, address, size, user)

    def send_byte(machine, address, size, user):
        sent[machine.reg_read(UC_ARM_REG_R0)].append(machine.reg_read(UC_ARM_REG_R1) & 255)
        skip(machine, address, size, user)

    hooks = [stock.hook_add(UC_HOOK_CODE, handler, begin=addr, end=addr) for addr, handler in
             ((0x0800F2B0, send_byte), (0x080112EC, usb_state), (0x080215F0, skip), (0x08021340, skip))]
    try:
        cases = [(2, knob, field, True, delta) for knob in range(8) for field in range(4) for delta in (-1, 1)]
        cases += [(slot, 4, 0, online, 1) for slot in (0, 1, 15) for online in (False, True)]
        for slot, knob, field, configured, delta in cases:
            reference_session(stock, pristine, image, slot, [])
            stock.mem_write(RAM + 0x105E0, b"\x17")  # Knob Edit
            stock.mem_write(RAM + 0x105E4, bytes((1, field)))
            stock.mem_write(RAM + 0x105A8, bytes((knob,)))
            for packet in sent:
                packet.clear()
            call(stock, 0x08021AD0, delta & 0xffffffff)
            output = [bytearray() for _ in range(4)]
            for packet in native("knob-edit-notice", slot, knob, field, int(configured), delta).splitlines():
                cable, data = packet.split()
                output[int(cable)] += bytes.fromhex(data)
            assert output == sent, (slot, knob, field, configured, delta, output, sent)
    finally:
        for hook in hooks:
            stock.hook_del(hook)
    print(f"{len(cases)} stock Knob Edit notices match v1.43")


def check_controller(stock, image, exe):
    def native(*args):
        return subprocess.check_output([str(exe), *map(str, args)], text=True).strip()

    print(native("smoke"))
    print(native("host-smoke"))
    print(native("host-knob-handoff"))
    print(native("concurrent-hosts"))
    print(native("nks-knob-negotiation"))
    print(native("daw-screen-handoff"))
    print(native("plugin-screen-handoff"))
    print(native("daw-return-title"))
    print(native("daw-knob-overlay"))
    print(native("claimed-control-overlays"))
    print(native("global-effects"))
    print(native("panel-smoke"))
    print(native("host-row-clear"))
    print(native("host-mixed-rows"))
    print(native("local-ui"))
    print(native("timing-smoke"))
    print(native("pattern-smoke"))
    print(native("pattern-bank"))
    print(native("pattern-switch"))
    print(native("freeze-smoke"))
    presets = [bytes.fromhex(p) for p in native("presets").splitlines()]
    for slot, actual in enumerate(presets):
        start = 0x3D000 + slot * 0x200
        assert actual == image[start:start + 275], f"preset {slot + 1}"
    print("16 factory presets match all 4,400 payload bytes")

    native_curve = bytes.fromhex(native("velocity"))
    stock_curve = bytes(call(stock, 0x0801A800, i) for i in range(1024))
    assert stock_curve == native_curve
    print("Pad velocity matches all 1,024 possible 10-bit samples")

    pristine = bytes(stock.mem_read(RAM, 0x18000))
    check_button_lights(stock, pristine, native)
    check_startup_lights(stock, pristine, image, native)
    check_transport_lights(stock, pristine, image, native)
    check_transport_controls(stock, pristine, native)
    check_encoder_routing(stock, pristine, image, native)
    check_menu_controls(stock, pristine, image, native)
    check_preset_tempo(stock, pristine, image, native)
    check_knob_edit_notices(stock, pristine, image, native)
    messages = [vendor_message(0x66, n) for n in range(17)]
    messages += [vendor_message(c) for c in (0x13, 0x19, 0x3B, 0x5A, 0x68, 0x6B, 0x6C, 0x6D)]
    messages += [vendor_message(0x6E, i) for i in range(8)]
    messages += [vendor_message(0x6A, i >> 7, i & 127) for i in range(132)]
    messages += [vendor_message(0x60, 0, 0, 0, 0), bytes.fromhex("f0 7e 7f 06 01 f7")]
    for packet in messages:
        want = reference_sysex(stock, pristine, image, 0, packet, 0)
        actual = bytes.fromhex(native("sysex", 0, 0, packet.hex()))
        assert actual == want, (packet.hex(), actual.hex(), want.hex())
    for cable in (1, 2, 3):
        packet = vendor_message(0x6D)
        want = reference_sysex(stock, pristine, image, 1, packet, cable)
        assert bytes.fromhex(native("sysex", 1, cable, packet.hex())) == want
    frame = struct.pack("<12800H", *((i * 19 + 1) & 0xFFFF for i in range(12800)))
    for command in (0x71, 0x72):
        want = reference_sysex(stock, pristine, image, 0, vendor_message(command), 0, frame)
        got = bytes.fromhex(native("dump", command))
        assert len(want) == 38448 and got == want, f"screen dump command {command:#x}"
    print(f"{len(messages) + 5} wire-level SysEx comparisons match v1.43")
    check_host_sessions(stock, pristine, image, native)
    check_stock_knob_output(stock, pristine, image)
    check_screen_heartbeat(stock, pristine, image, native)
    check_stock_daw_overlay(stock, pristine, image)
    check_stock_local_overlay(stock, pristine, image)
    check_stock_wheel_overlay(stock, pristine, image)
    check_host_row_geometry(stock, pristine, image)
    check_pitch(stock, pristine, native)
    check_repeat_grid(stock, native)
    check_arp_grid(stock, pristine, image, native)
    check_arp_live_edits(stock, pristine, image, native)
    check_arp_articulation_edits(stock, pristine, image, native)


def check_button_lights(stock, pristine, native):
    def ready(cable=1):
        stock.mem_write(RAM, pristine)
        stock.mem_write(RAM + 0x1054E, struct.pack("<H", 120))
        stock.mem_write(RAM + 0x89C, bytes([cable]))

    # Capture both physical legs by chain bit at the PWM setter. Stub only
    # unrelated profile notifications and display/pad refreshes.
    levels = {}

    def record(machine, _address, _size, _user):
        pin, = machine.mem_read(machine.reg_read(UC_ARM_REG_R0), 1)
        levels[pin] = machine.reg_read(UC_ARM_REG_R1) // 2

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hook = stock.hook_add(UC_HOOK_CODE, record, begin=0x0801BD50, end=0x0801BD50)
    stubs = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr)
             for addr in (0x08010584, 0x08010614, 0x0801A978, 0x0801A558, 0x08011642)]
    try:
        expected = []
        for slot in (0, 1, 2, 15):
            ready()
            call(stock, 0x0801B2E2, slot, 0)
            call(stock, 0x0801A380, 0)
            first = [levels[pin] for pin in (0x27, 0x26, 0x1A, 0x19)]
            call(stock, 0x0801A380, 1)
            expected.append(first + [levels[pin] for pin in (0x1A, 0x19)])
        assert [list(map(int, line.split())) for line in native("button-lights").splitlines()] == expected
    finally:
        for handle in [hook, *stubs]:
            stock.hook_del(handle)

    play = RAM + 13 * 32
    time = RAM + 0x104C0
    index = RAM + 0x105B0
    packet = RAM + 0x12000
    for mode in range(16):
        ready()
        stock.mem_write(time, struct.pack("<Q", 123 * 50))
        stock.mem_write(packet, bytes([0x90 | mode, 76, 127]))
        call(stock, 0x0800F534, 1, packet)
        expected = []
        for elapsed in range(1301):
            stock.mem_write(time, struct.pack("<Q", (123 + elapsed) * 50))
            stock.mem_write(index, b"\x0d")
            call(stock, 0x0801BE9C)
            if elapsed % 5 == 0:
                expected.append(stock.mem_read(play + 1, 1)[0] // 2)
        stock.mem_write(packet + 2, b"\x00")
        call(stock, 0x0800F534, 1, packet)
        expected.append(stock.mem_read(play + 1, 1)[0] // 2)
        actual = list(map(int, native("button-trace", mode).split()))
        assert actual == expected, (mode, [(i * 5, a, b) for i, (a, b) in
                                           enumerate(zip(actual, expected)) if a != b][:8])
    print("Four profile colours, two bank colours and 16 transport light modes match v1.43")


def check_startup_lights(stock, pristine, image, native):
    # Normal boot order from 0x0802CE6C. Run the LED, preset and Pad
    # initialization paths with the peripheral-only calls modeled below.
    expected = []
    stop = 0x0802D092
    time = RAM + 0x104C0
    gpio = 0x40020000
    stock.mem_map(gpio, 0x2000)
    stock.mem_map(0x40026000, 0x1000)
    image_selection = image[0x3A800:0x3A802]

    def peripheral(machine, address, _size, _user):
        if address == 0x08020644:  # matrix contacts pulled high at power-on
            machine.reg_write(UC_ARM_REG_R0, int(machine.reg_read(UC_ARM_REG_R0) == 0x40020800))
        elif address in (0x0801D65E, 0x080230F2):
            machine.reg_write(UC_ARM_REG_R0, int(address == 0x0801D65E))
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def tick(machine, _address, _size, _user):
        now, = struct.unpack("<Q", machine.mem_read(time, 8))
        machine.mem_write(time, struct.pack("<Q", now + 1))

    def lights():
        pwm_frames = stock.mem_read(RAM + 0xF7C0, 320)
        def level(pin):
            lit = sum(not (pwm_frames[row * 5 + pin // 8] & (1 << (pin % 8))) for row in range(64))
            return lit // 2

        pads = [level(pin) for pad in range(8) for pin in stock.mem_read(RAM + 0x200 + pad * 40, 3)]
        buttons = []
        for i in range(16):
            pin, pwm = stock.mem_read(RAM + i * 32, 2)
            if i == 6:
                buttons.extend((level(0x1A), level(0x19)))
            elif i == 10:
                buttons.extend((level(0x27), level(0x26)))
            else:
                buttons.append(pwm // 2 if i in (9, 12) else level(pin))
        return buttons + pads

    def initial(machine, _address, _size, _user):
        if len(expected) == 0:
            expected.append(lights())

    stubs = (0x0801D574, 0x0801AEF8, 0x0801D7F8, 0x0801CBBC, 0x08020644,
             0x0801D65E, 0x0801D684, 0x080230F2, 0x0802D1B0, 0x0800C1FE,
             0x08010584, 0x08010614, 0x08011642, 0x0801F830, 0x080206D8, 0x0801DF7A)
    hooks = [stock.hook_add(UC_HOOK_CODE, peripheral, begin=address, end=address) for address in stubs]
    hooks += [stock.hook_add(UC_HOOK_CODE, tick, begin=address, end=address)
              for address in (0x0801BC44, 0x0802CFC8)]
    hooks.append(stock.hook_add(UC_HOOK_CODE, initial, begin=0x0802CEB2, end=0x0802CEB2))
    try:
        for slot in range(16):
            stock.mem_write(RAM, pristine)
            stock.mem_write(RAM + 0xD0A0, image[0x3F800:0x40000])
            stock.mem_write(RAM + 0x1054E, struct.pack("<H", 120))
            stock.mem_write(layout.BASE + 0x3A800, bytes([slot, 0xff]))
            stock.reg_write(UC_ARM_REG_SP, RAM + 0x17600)
            stock.reg_write(UC_ARM_REG_LR, STOP | 1)
            stock.emu_start(0x0802CE6D, stop, count=500000)
            assert stock.reg_read(UC_ARM_REG_PC) == stop
            expected.append(lights())
            for pressed in (1, 0):
                call(stock, 0x0801C34E, 0, pressed)
                expected.append(lights())
    finally:
        stock.mem_write(layout.BASE + 0x3A800, image_selection)
        stock.mem_write(RAM, pristine)
        for hook in hooks:
            stock.hook_del(hook)
        stock.mem_unmap(gpio, 0x2000)
        stock.mem_unmap(0x40026000, 0x1000)

    actual = [list(map(int, line.split())) for line in native("startup-lights").splitlines()]
    assert len(actual) == len(expected)
    for i, (got, want) in enumerate(zip(actual, expected)):
        assert got == want, (i, got, want)
    print("Pre-preset LEDs and 48 load/press/release frames match v1.43 on all 42 channels at 32 PWM levels")


def check_transport_lights(stock, pristine, image, native):
    # Physical transport keys, feedback notes, and indices in the stock LED table.
    keys = (13, 16, 17, 18, 19)
    notes = (73, 74, 76, 77, 78)
    led_indices = range(11, 16)
    slots = (0, 1, 15, 2)
    timer = RAM + 0x104C0
    packet = RAM + 0x12000
    expected = []

    def sample(tag):
        pwm = stock.mem_read(RAM + 0xF7C0, 320)
        loop_pwm = stock.mem_read(RAM + 0x100F8, 64)
        levels = []
        for index in led_indices:
            pin = stock.mem_read(RAM + index * 32, 1)[0]
            if index == 12:  # Loop uses a dedicated GPIO rather than the LED chain.
                level = sum(loop_pwm)
            else:
                level = sum(not (pwm[step * 5 + pin // 8] & (1 << (pin % 8))) for step in range(64))
            levels.append(level // 2)
        expected.append((tag, levels))

    def feedback(cable, index, channel, velocity, status=0x90):
        stock.mem_write(packet, bytes((status | channel, notes[index], velocity)))
        call(stock, 0x0800F534, cable, packet)

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def finish_led_wait(machine, address, size, user):
        machine.mem_write(timer, struct.pack("<Q", 51))
        skip(machine, address, size, user)

    stubs = (0x08010584, 0x08010614, 0x08011642, 0x0801DF7A, 0x0801B67E, 0x0800C2B6,
             0x0800F2B0, 0x0801BB16, 0x08020674, 0x0802066C)
    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr) for addr in stubs]
    hooks.append(stock.hook_add(UC_HOOK_CODE, finish_led_wait, begin=0x0801BC6E, end=0x0801BC6E))
    try:
        for profile, slot in enumerate(slots):
            stock.mem_write(RAM, pristine)
            stock.mem_write(RAM + 0x1054E, struct.pack("<H", 120))
            stock.mem_write(RAM + 0x105E0, b"\x04")
            call(stock, 0x0801BB60)
            call(stock, 0x0801B2E2, slot, 0)
            sample((slot, "idle"))
            for shift in (False, True):
                if shift:
                    call(stock, 0x0801F87A, 11)
                for key in keys:
                    call(stock, 0x0801F87A, key)
                    sample((slot, "press", shift, key))
                    call(stock, 0x0801FE7C, key)
                    sample((slot, "release", shift, key))
            call(stock, 0x0801FE7C, 11)
            for cable in range(4):
                for index in range(5):
                    feedback(cable, index, 6, 17)
                sample((slot, "feedback on", cable))
                for index in range(5):
                    status, velocity = (0x80, 17) if index % 2 else (0x90, 0)
                    feedback(cable, index, 0, velocity, status)
                sample((slot, "feedback off", cable))

            active_cable = (profile + 1) % 4
            stock.mem_write(timer, struct.pack("<Q", 100 * 50))
            for index, mode in enumerate((6, 11, 9, 0, 4)):
                feedback(active_cable, index, mode, 0 if index == 3 else 127)
            next_slot, after_slot = slots[(profile + 1) % 4], slots[(profile + 2) % 4]
            start = 0x3D000 + after_slot * 0x200
            live_write = vendor_message(0x64, 0, *image[start:start + 275])
            for elapsed in range(751):
                stock.mem_write(timer, struct.pack("<Q", (100 + elapsed) * 50))
                for index in led_indices:
                    stock.mem_write(RAM + 0x105B0, bytes((index,)))
                    call(stock, 0x0801BE9C)
                if elapsed == 20:
                    call(stock, 0x0801B2E2, next_slot, 0)
                if elapsed == 70:
                    feedback(active_cable, 0, 0, 0)
                if elapsed == 140:
                    for value in live_write:
                        call(stock, 0x0800C8A4, 0, value)
                if elapsed == 220:
                    call(stock, 0x0801B2E2, after_slot, 0)
                if elapsed == 500:
                    feedback((profile + 3) % 4, 0, 0, 0)
                if elapsed % 5 == 0:
                    sample((slot, "effects and preset changes", elapsed))
    finally:
        for hook in hooks:
            stock.hook_del(hook)
        stock.mem_write(RAM, pristine)

    actual = [list(map(int, line.split())) for line in native("transport-lights").splitlines()]
    assert len(actual) == len(expected)
    for got, (tag, want) in zip(actual, expected):
        assert got == want, (tag, got, want)
    print(f"{len(expected)} transport LED frames match across all profiles, key actions, feedback and preset changes")


def check_transport_controls(stock, pristine, native):
    undo, loop, play, record, overdub = (13, 16, 17, 18, 19)
    shift = 11
    expected = []
    usb = bytearray()

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def configured(machine, address, size, user):
        machine.reg_write(UC_ARM_REG_R0, 3)
        skip(machine, address, size, user)

    def send_usb(machine, address, size, user):
        usb.extend(machine.mem_read(machine.reg_read(UC_ARM_REG_R2), machine.reg_read(UC_ARM_REG_R3)))
        skip(machine, address, size, user)

    def flush():
        usb.clear()
        stock.mem_write(RAM + 0x105BF, b"\x00\x00")
        call(stock, 0x0800C46E)
        size = stock.mem_read(RAM + 0x105BF, 1)[0]
        din = stock.mem_read(RAM + 0x101F8, size) if size else b""
        return f"{usb.hex()}|{din.hex()}"

    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr) for addr in
             (0x08010584, 0x08010614, 0x08011642, 0x0801DF7A, 0x0801B67E, 0x0801BB16)]
    for addr, callback in ((0x080112EC, configured), (0x08010B22, send_usb)):
        hooks.append(stock.hook_add(UC_HOOK_CODE, callback, begin=addr, end=addr))
    try:
        for slot in range(16):
            for din in (0, 1):
                for release_cc in (0, 1):
                    stock.mem_write(RAM, pristine)
                    stock.mem_write(RAM + 0x1054E, struct.pack("<H", 120))
                    stock.mem_write(RAM + 0x105E0, b"\x04")
                    stock.mem_write(RAM + 0x105B2, b"\x01")
                    stock.mem_write(RAM + 0x89F, b"\x01")
                    stock.mem_write(RAM + 0x58E, bytes((din,)))
                    call(stock, 0x0801B2E2, slot, 0)
                    stock.mem_write(RAM + 0xF91B, bytes((release_cc,)))
                    flush()
                    ticks = 0

                    def edge(key, down, compare=True):
                        nonlocal ticks
                        ticks += 700 * 50
                        stock.mem_write(RAM + 0x104C0, struct.pack("<Q", ticks))
                        call(stock, 0x0801F87A if down else 0x0801FE7C, key)
                        output = flush()
                        if compare:
                            expected.append(((slot, din, release_cc, key, down, ticks), output))

                    for held in (False, True):
                        if held:
                            edge(shift, True, False)
                        for key in (undo, loop, play, record, overdub):
                            edge(key, True)
                            edge(key, False)
                        if held:
                            edge(shift, False, False)
                    edge(shift, True, False)
                    edge(loop, True)
                    edge(shift, False, False)
                    edge(loop, False)
                    edge(loop, True)
                    edge(shift, True, False)
                    edge(loop, False)
    finally:
        for hook in hooks:
            stock.hook_del(hook)
        stock.mem_write(RAM, pristine)

    actual = native("transport-controls").splitlines()
    assert len(actual) == len(expected)
    for got, (tag, want) in zip(actual, expected):
        assert got == want, (tag, got, want)
    print(f"{len(expected)} transport key edges match v1.43 across all 16 slots, on USB and MIDI DIN")


def check_encoder_routing(stock, pristine, image, native):
    sent = []
    expected = []

    def skip(machine, address, size, user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def send_cc(machine, address, size, user):
        cable, channel, cc, value = (machine.reg_read(reg) for reg in
                                    (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3))
        if cc == 13:
            sent.append(bytes((cable << 4 | 11, 0xb0 | channel, cc, value)))
        skip(machine, address, size, user)

    # Each tuple gives the page at the physical press and release. Changing pages
    # between edges models closing Arp, confirming Load, or opening Global while held.
    scenarios = ((4, 4), (4, 20), (20, 20), (20, 20), (15, 4), (10, 4), (4, 4))
    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr)
             for addr in (0x08012024, 0x0801B2E2)]
    hooks.append(stock.hook_add(UC_HOOK_CODE, send_cc, begin=0x0800C2B6, end=0x0800C2B6))
    try:
        for slot in (0, 1, 2, 15):
            stock.mem_write(RAM, pristine)
            start = 0x3D000 + slot * 512
            stock.mem_write(RAM + 0xF900, image[start:start + 275])
            stock.mem_write(RAM + 0xFD14, image[0x3A000:0x3A019])
            stock.mem_write(RAM + 0x105CC, bytes((slot,)))
            stock.mem_write(RAM + 0x1054E, struct.pack("<H", 120))
            stock.mem_write(RAM + 0x105B2, b"\x01")
            for press_page, release_page in scenarios:
                for page, function in ((press_page, 0x0801F87A), (release_page, 0x0801FE7C)):
                    stock.mem_write(RAM + 0x105E0, bytes((page,)))
                    sent.clear()
                    call(stock, function, 14)
                    expected.append(b"".join(sent).hex() + "|")
    finally:
        for hook in hooks:
            stock.hook_del(hook)
        stock.mem_write(RAM, pristine)

    actual = native("encoder-routing").splitlines()
    assert actual == expected, (actual, expected)
    print(f"{len(expected)} navigation encoder edges match v1.43, including release across page changes")


def check_menu_controls(stock, pristine, image, native):
    screen = RAM + 0x105E0
    edit = RAM + 0x105E4
    field = RAM + 0x105E5
    arp_held = RAM + 0x10574
    current = RAM + 0xF900
    bpm = RAM + 0x1054E
    values = {1: 0xFD15, 2: 0xFD16, 3: 0xFD17, 4: 0xFD18, 5: 0x584,
              8: 0x587, 9: 0x588, 12: 0x58B}
    captured_rows = {}

    def put(address, value):
        stock.mem_write(address, bytes([value]))

    def get(address):
        return stock.mem_read(address, 1)[0]

    def skip(machine, _address, _size, _user):
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    def menu_row(machine, address, size, user):
        block = machine.mem_read(machine.reg_read(UC_ARM_REG_R0), 0x1c)
        row = get(field) - block[6]
        assert row in (0, 1)

        def text(offset):
            raw = machine.mem_read(word(block, offset + 4 * row), 8)
            return raw.split(b"\0")[0].decode("ascii").strip()

        captured_rows[get(screen)] = block[7], text(8), text(16)
        skip(machine, address, size, user)

    def knob_event(machine, _address, _size, _user):
        current_knob = get(machine.reg_read(UC_ARM_REG_R6))
        # Supply the two-degree BSP step as a post-ADC angle. Let the actual
        # firmware accumulate movement and dispatch each parameter update.
        machine.reg_write(UC_ARM_REG_R5, (2 * delta) & 0xffffffff)
        machine.reg_write(UC_ARM_REG_PC, 0x080209AF if current_knob == knob else 0x08021307)

    def reset(slot):
        stock.mem_write(RAM, pristine)
        start = 0x3D000 + slot * 512
        stock.mem_write(current, image[start:start + 275])
        stock.mem_write(RAM + 0xFD14, image[0x3A000:0x3A019])
        put(RAM + 0x105CC, slot)
        put(RAM + 0x105B2, 1)
        put(RAM + 0x105AA, 0)
        put(screen, 4)
        put(RAM + 0x57A, 4)
        put(RAM + 0x57B, 12)
        put(RAM + 0x58E, 1)  # INT, the host fixture's starting DIN source
        stock.mem_write(bpm, struct.pack("<H", 120))

    def read_native(*args):
        return [tuple(map(int, line.split())) for line in native(*args).splitlines()]

    hooks = [stock.hook_add(UC_HOOK_CODE, skip, begin=addr, end=addr)
             for addr in (0x080215F0, 0x08021340, 0x0801B5EE, 0x0801BB16, 0x08019574)]
    hooks.append(stock.hook_add(UC_HOOK_CODE, menu_row, begin=0x08012024, end=0x08012024))
    hooks.append(stock.hook_add(UC_HOOK_CODE, knob_event, begin=0x080207D8, end=0x080207D8))
    try:
        for slot in (0, 1, 2, 15):
            reset(slot)
            put(RAM + 0x1057A, 1)
            call(stock, 0x0801F87A, 16)  # Shift + Loop
            put(RAM + 0x1057A, 0)
            assert get(screen) == 20
            expected = []
            for index in range(14):
                assert get(field) == index and not get(edit)
                count, label, initial = captured_rows[20]
                assert count == 14
                call(stock, 0x0801F87A, 14)  # Encoder press
                assert get(edit)
                steps = 220 if index == 4 else 25
                for _ in range(steps):
                    call(stock, 0x08022640, 0xFFFFFFFF)
                minimum = captured_rows[20][2]
                for _ in range(steps):
                    call(stock, 0x08022640, 1)
                maximum = captured_rows[20][2]
                call(stock, 0x0801F87A, 14)
                assert not get(edit)
                expected.append("|".join((label, initial, minimum, maximum)))
                call(stock, 0x08022640, 1)
            assert get(field) == 13
            actual = native("global-menu", slot).splitlines()
            assert actual == expected, (slot, actual, expected)

        menus = (
            ("arp", 15, 0x08012720, 0x08021C40, ()),
            ("repeat", 17, 0x08012EEC, 0x08022224, ()),
            ("chord", 18, 0x080124BC, 0x08022470, ()),
            ("scale", 19, 0x080122FC, 0x08022318, ()),
            ("pad", 22, 0x08013DC4, 0x08021800, (0,)),
            ("knob", 23, 0x080140BC, 0x08021AD0, (4,)),
        )
        for name, page, open_menu, encoder, args in menus:
            reset(2)
            call(stock, open_menu, *args)
            assert get(screen) == page
            expected = []
            for row in range(captured_rows[page][0]):
                assert get(field) == row and not get(edit)
                _, label, initial = captured_rows[page]
                call(stock, 0x0801F87A, 14)
                assert get(edit)
                for _ in range(128):
                    call(stock, encoder, 0xffffffff)
                minimum = captured_rows[page][2]
                for _ in range(128):
                    call(stock, encoder, 1)
                maximum = captured_rows[page][2]
                call(stock, 0x0801F87A, 14)
                expected.append("|".join((label, initial, minimum, maximum)))
                call(stock, encoder, 1)
            actual = native("local-menu", name).splitlines()
            assert actual == expected, (name, actual, expected)

        for slot in (0, 1, 2, 15):
            expected = []
            for key, encoder in ((12, 0x0802177E), (1, 0x080217B2), (0, None)):
                reset(slot)
                put(RAM + 0x1057A, 1)
                call(stock, 0x0801F87A, key)
                put(RAM + 0x1057A, 0)
                if encoder is None:
                    expected.append("protected" if get(screen) == 14 else "edit")
                    continue
                candidate = RAM + 0x105E6
                limits = [get(candidate) + 1]
                call(stock, 0x0801F87A, 9)  # Minus sends CC and leaves the menu selection alone.
                assert get(candidate) + 1 == limits[0]
                for direction in (1, 0xffffffff, 1):
                    for _ in range(20):
                        call(stock, encoder, direction)
                    limits.append(get(candidate) + 1)
                expected.append(" ".join(map(str, limits)))
            actual = native("preset-menus", slot).splitlines()
            assert actual == expected, (slot, actual, expected)

        for held in (0, 1):
            for decreasing in (0, 1):
                for reverse in (0, 1):
                    for knob in range(8):
                        reset(0)
                        put(screen, 15)
                        put(field, 5)
                        put(edit, 0)
                        put(arp_held, held)
                        put(RAM + 0x105A4, 0)
                        initial = (decreasing, 2 + decreasing, decreasing, decreasing, 0,
                                   decreasing, 50 + decreasing, decreasing)
                        for address, value in zip(values.values(), initial):
                            put(RAM + address, value)
                        put(bpm, 120 + decreasing)
                        direction = -1 if decreasing else 1
                        if reverse:
                            delta = -direction
                            call(stock, 0x080207A4)
                        delta = direction
                        expected = []
                        for _ in range(13):
                            call(stock, 0x080207A4)
                            page, cursor = get(screen), get(field)
                            value = get(bpm if page == 20 else RAM + values[cursor])
                            expected.append((page, cursor, get(edit), value))
                        actual = read_native("arp-knob", knob, held, decreasing, reverse)
                        assert actual == expected, (knob, held, decreasing, reverse, actual, expected)
    finally:
        for hook in hooks:
            stock.hook_del(hook)
        stock.mem_write(RAM, pristine)
    print("14 Global rows and bounds in 4 profiles plus 64 Arp knob traces match v1.43")
    print("35 rows across six local menus and 12 Load, Save and Program Edit entry traces match v1.43")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stock", type=Path)
    parser.add_argument("--build", type=Path, default=ROOT / ".pio/build/mpk4")
    args = parser.parse_args()
    image = args.stock.read_bytes()
    assert not layout.stock_errors(image)
    assert all(left == right for left, right in layout.derive_from_bootloader(image).values())
    raw, version, storage = layout.unpack_app((args.build / "mpk4_app_package.bin").read_bytes())
    assert not layout.validate(mkimage.build(image, raw, version, storage=storage))

    stock = image_machine(image)
    call(stock, 0x0802D308)
    with (args.build / "firmware.elf").open("rb") as file:
        elf = ELFFile(file)
        sym = {s.name: s["st_value"] for s in elf.get_section_by_name(".symtab").iter_symbols() if s["st_value"]}
        firmware = image_machine(image)
        for segment in elf.iter_segments():
            if segment["p_type"] == "PT_LOAD" and segment["p_filesz"]:
                firmware.mem_write(segment["p_vaddr"], segment.data())

    check_usb(stock, firmware, sym, image)
    check_compiled_undo(stock, firmware, sym, image)
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / ("replica.exe" if os.name == "nt" else "replica")
        bsp = Path("lib/mpk4-bsp")
        sources = ("src/firmware/controller.cpp", "src/firmware/program.cpp", "src/firmware/sysex.cpp",
                   "src/firmware/panel.cpp", str(bsp / "src/display.cpp"), "tests/replica_host.cpp")
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
                        f"-I{bsp / 'include'}", "-Isrc/firmware", f"-I{bsp / 'src/hal'}",
                        *sources, "-o", str(exe)],
                       cwd=ROOT, check=True)
        check_controller(stock, image, exe)


if __name__ == "__main__":
    main()
