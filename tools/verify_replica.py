#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the rebuilt application with the supplied v1.43 image without connecting a device."""

import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_MCLASS, UC_MODE_THUMB
from unicorn.arm_const import (
    UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_SP, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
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


def reference_sysex(stock, pristine, image, slot, packet, cable, display=None):
    stock.mem_write(RAM, pristine)
    start = 0x3D000 + slot * 0x200
    stock.mem_write(RAM + 0xF900, image[start:start + 275])
    stock.mem_write(RAM + 0xFD14, image[0x3A000:0x3A019])
    stock.mem_write(RAM + 0xD0A0, image[0x3F800:0x40000])
    stock.mem_write(RAM + 0x1054E, struct.pack("<H", 120))
    stock.mem_write(RAM + 0x105CC, bytes([slot]))
    stock.mem_write(RAM + 0x105E0, b"\x04")
    if display is not None:
        stock.mem_write(RAM + 0x6CA0, display)
    emitted = []

    def write_byte(machine, _address, _size, _user):
        assert machine.reg_read(UC_ARM_REG_R0) & 255 == cable
        emitted.append(machine.reg_read(UC_ARM_REG_R1) & 255)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    hook = stock.hook_add(UC_HOOK_CODE, write_byte, begin=0x0800F2B0, end=0x0800F2B0)
    try:
        for value in packet:
            call(stock, 0x0800C8A4, cable, value, budget=3_000_000 if display else 400000)
    finally:
        stock.hook_del(hook)
    return bytes(emitted)


def vendor_message(command, *payload):
    return bytes((0xF0, 0x47, 0, 0x5D, command, len(payload) >> 7, len(payload) & 127, *payload, 0xF7))


def check_controller(stock, image, exe):
    def native(*args):
        return subprocess.check_output([str(exe), *map(str, args)], text=True).strip()

    print(native("smoke"))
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
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / ("replica.exe" if os.name == "nt" else "replica")
        sources = ("src/stock/controller.cpp", "src/stock/program.cpp", "src/stock/sysex.cpp", "tests/replica_host.cpp")
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
                        "-Iinclude", "-Isrc/stock", "-Isrc/hal", *sources, "-o", str(exe)],
                       cwd=ROOT, check=True)
        check_controller(stock, image, exe)


if __name__ == "__main__":
    main()
