#!/usr/bin/env python3
"""Program an Apollo510 Lite application through J-Link and the Ambiq FLM."""

import argparse
import glob
import math
import os
import pathlib
import struct
import time

import pylink
from elftools.elf.elffile import ELFFile

LOAD_BASE = 0x20000000
STATIC_BASE = LOAD_BASE + 0x1D0
RETURN_TRAP = LOAD_BASE + 0x300
STACK_TOP = LOAD_BASE + 0x4000
PROGRAM_BUFFER = 0x20080000
FLASH_BASE = 0x00410000
FLASH_END = 0x00600000
APP_MAX_SIZE = FLASH_END - FLASH_BASE
SECTOR_SIZE = 0x2000
PROGRAM_CHUNK = 0x400
MCUCTRL_BASE = 0x4000A800
MCUCTRL_CHIPPN = MCUCTRL_BASE
MCUCTRL_VENDORID = MCUCTRL_BASE + 0x10
MCUCTRL_SKU = MCUCTRL_BASE + 0x14
AMBIQ_VENDOR_ID = 0x414D4251
APOLLO330P_510L_PART = 0x11
APOLLO510L_DEVTYPE = 0
APOLLO510L_MRAM_2MB = 1
DTCM_BASE = 0x20000000
DTCM_END = 0x2003C000
SUPPORTED_DFP_VERSION = "1.5.4"
PWRCTRL_MEMPWREN = 0x4000C014
PWRCTRL_MEMPWRSTATUS = 0x4000C018
ROM_POWER_ENABLE = 0x20
ROM_POWER_READY = 0x80


def find_latest(pattern, description):
    candidates = sorted(glob.glob(pattern))
    if not candidates:
        raise RuntimeError(f"{description} not found; pass its command-line option")
    return pathlib.Path(candidates[-1])


def validate_payload(payload):
    if len(payload) < 8:
        raise ValueError("binary is too small to contain an Arm vector table")
    if len(payload) > APP_MAX_SIZE:
        raise ValueError(
            f"binary is {len(payload)} bytes; application partition is "
            f"limited to {APP_MAX_SIZE} bytes"
        )

    stack_pointer, reset_handler = struct.unpack_from("<II", payload)
    if not DTCM_BASE < stack_pointer <= DTCM_END or stack_pointer & 0x7:
        raise ValueError(f"invalid initial stack pointer 0x{stack_pointer:08x}")
    if not reset_handler & 1:
        raise ValueError(f"reset handler 0x{reset_handler:08x} is not Thumb code")
    reset_address = reset_handler & ~1
    if not FLASH_BASE <= reset_address < FLASH_BASE + len(payload):
        raise ValueError(
            f"reset handler 0x{reset_handler:08x} is outside the binary image"
        )


def erase_sector_addresses(payload_size):
    sector_count = math.ceil(payload_size / SECTOR_SIZE)
    return [FLASH_BASE + sector * SECTOR_SIZE for sector in range(sector_count)]


def validate_target(jlink, allow_unsupported=False):
    chippn = jlink.memory_read32(MCUCTRL_CHIPPN, 1)[0]
    vendor_id = jlink.memory_read32(MCUCTRL_VENDORID, 1)[0]
    sku = jlink.memory_read32(MCUCTRL_SKU, 1)[0]
    part = (chippn >> 24) & 0xFF
    device_type = (chippn >> 23) & 0x1
    mram_size = (sku >> 2) & 0x3

    supported = (
        vendor_id == AMBIQ_VENDOR_ID
        and part == APOLLO330P_510L_PART
        and device_type == APOLLO510L_DEVTYPE
        and mram_size == APOLLO510L_MRAM_2MB
    )
    if not supported:
        message = (
            "unsupported target: "
            f"CHIPPN=0x{chippn:08x}, VENDORID=0x{vendor_id:08x}, "
            f"SKU=0x{sku:08x}"
        )
        if not allow_unsupported:
            raise RuntimeError(message)
        print(f"WARNING: {message}; continuing by explicit request")
    else:
        print(
            "Target identity OK "
            f"(CHIPPN=0x{chippn:08x}, SKU=0x{sku:08x})"
        )


def load_flm(path):
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        image = bytearray()
        for section_name in ("PrgCode", "PrgData"):
            section = elf.get_section_by_name(section_name)
            if section is None:
                raise RuntimeError(f"missing {section_name} in {path}")
            offset = int(section["sh_addr"])
            data = section.data()
            needed = offset + len(data)
            if len(image) < needed:
                image.extend(b"\0" * (needed - len(image)))
            image[offset:needed] = data

        symbols = {}
        symtab = elf.get_section_by_name(".symtab")
        for name in ("Init", "EraseSector", "ProgramPage"):
            matches = symtab.get_symbol_by_name(name) if symtab else None
            if not matches:
                raise RuntimeError(f"missing {name} symbol in {path}")
            symbols[name] = int(matches[0]["st_value"]) & ~1
    return image, symbols


def connect(jlink, serial):
    jlink.open(serial)
    jlink.set_tif(pylink.enums.JLinkInterfaces.SWD)
    jlink.connect("Cortex-M55", speed=1000)


def invoke(jlink, address, arguments, timeout=3.0, stop_address=None):
    jlink.halt()
    # Establish a clean Armv8-M context independent of the running firmware.
    jlink.register_write(24, 1)          # PRIMASK
    jlink.register_write(27, 0)          # CONTROL: privileged, MSP
    jlink.register_write(70, 0)          # MSPLIM_S
    jlink.register_write(86, 0)          # current MSPLIM alias
    jlink.register_write(17, STACK_TOP)  # MSP
    for index, value in enumerate(arguments):
        jlink.register_write(index, value)
    jlink.register_write(9, STATIC_BASE)
    jlink.register_write(13, STACK_TOP)
    jlink.register_write(14, RETURN_TRAP | 1)
    jlink.register_write(15, address | 1)
    jlink.register_write(16, 0x01000000)

    breakpoint = None
    if stop_address is not None:
        breakpoint = jlink.hardware_breakpoint_set(stop_address, thumb=True)
    jlink.restart()

    deadline = time.monotonic() + timeout
    while not jlink.halted():
        if time.monotonic() >= deadline:
            jlink.halt()
            pc = jlink.register_read(15) & 0xFFFFFFFF
            raise TimeoutError(f"flash loader timed out at PC=0x{pc:08x}")
        time.sleep(0.005)

    pc = jlink.register_read(15) & 0xFFFFFFFF
    result = jlink.register_read(0) & 0xFFFFFFFF
    if breakpoint is not None:
        jlink.breakpoint_clear(breakpoint)
        if (pc & ~1) not in (stop_address, stop_address + 2):
            raise RuntimeError(f"flash loader halted unexpectedly at PC=0x{pc:08x}")
    elif (pc & ~1) not in (RETURN_TRAP, RETURN_TRAP + 2):
        raise RuntimeError(f"flash loader halted unexpectedly at PC=0x{pc:08x}")
    return result


def enable_bootrom(jlink):
    # Apollo_DFP 1.5.4's combined AP330P/AP510L FLM omits the power step that
    # the current Apollo510L HAL performs before calling nv_program_main2().
    mempwren = jlink.memory_read32(PWRCTRL_MEMPWREN, 1)[0]
    jlink.memory_write32(PWRCTRL_MEMPWREN, [mempwren | ROM_POWER_ENABLE])
    for _ in range(1000):
        status = jlink.memory_read32(PWRCTRL_MEMPWRSTATUS, 1)[0]
        if status & ROM_POWER_READY:
            print(f"BootROM power ready (MEMPWRSTATUS=0x{status:08x})")
            return
        time.sleep(0.001)
    raise RuntimeError("BootROM memory power domain did not become ready")


def verify_payload(jlink, payload):
    for offset in range(0, len(payload), PROGRAM_CHUNK):
        expected = payload[offset:offset + PROGRAM_CHUNK]
        actual = bytes(
            jlink.memory_read(FLASH_BASE + offset, len(expected), nbits=8)
        )
        if len(actual) != len(expected):
            raise RuntimeError(
                f"short verification read at 0x{FLASH_BASE + offset:08x}: "
                f"expected {len(expected)} bytes, received {len(actual)}"
            )
        if actual != expected:
            mismatch = next(
                index
                for index, (left, right) in enumerate(zip(actual, expected))
                if left != right
            )
            address = FLASH_BASE + offset + mismatch
            raise RuntimeError(f"verification failed at 0x{address:08x}")
    print(f"Verified {len(payload)} bytes")


def start_application(jlink):
    # Generic Cortex-M55 mode cannot reset this EVB reliably. Start from the
    # image vectors, which is equivalent to the CPU state after vector fetch.
    stack_pointer, reset_handler = jlink.memory_read32(FLASH_BASE, 2)
    jlink.memory_write32(0xE000ED08, [FLASH_BASE])
    jlink.memory_write32(0xE000ED28, [0xFFFFFFFF])
    jlink.memory_write32(0xE000ED2C, [0xFFFFFFFF])
    for register, value in (
        (24, 1), (27, 0), (70, 0), (86, 0),
        (17, stack_pointer), (13, stack_pointer),
        (14, 0xFFFFFFFF), (15, reset_handler), (16, 0x01000000),
    ):
        jlink.register_write(register, value)
    jlink.restart()
    print(f"Started reset handler 0x{reset_handler:08x} (MSP=0x{stack_pointer:08x})")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=pathlib.Path)
    parser.add_argument("--serial", type=int)
    parser.add_argument("--flm", type=pathlib.Path)
    parser.add_argument("--jlink-lib", type=pathlib.Path)
    parser.add_argument(
        "--allow-unsupported-target",
        action="store_true",
        help="override the Apollo510D Lite identity check",
    )
    args = parser.parse_args()

    if args.jlink_lib is None:
        patterns = (
            "/Applications/SEGGER/JLink_V962/libjlinkarm.*.dylib",
            "/opt/SEGGER/JLink_V962*/libjlinkarm.so*",
            "/usr/local/lib/libjlinkarm.so*",
        )
        env_library = os.environ.get("JLINK_LIB")
        if env_library:
            args.jlink_lib = pathlib.Path(env_library)
        else:
            for pattern in patterns:
                candidates = sorted(glob.glob(pattern))
                if candidates:
                    args.jlink_lib = pathlib.Path(candidates[-1])
                    break
            if args.jlink_lib is None:
                raise RuntimeError(
                    "SEGGER J-Link 9.62 library not found; pass --jlink-lib "
                    "or set JLINK_LIB"
                )

    payload = args.binary.read_bytes()
    validate_payload(payload)
    library = pylink.library.Library(str(args.jlink_lib))
    jlink = pylink.JLink(lib=library)

    if args.flm is None:
        args.flm = find_latest(
            str(
                pathlib.Path.home()
                / ".cache/arm/packs/AmbiqMicro/Apollo_DFP"
                / SUPPORTED_DFP_VERSION
                / "Flash/Apollo330P_510L.FLM"
            ),
            f"Apollo DFP {SUPPORTED_DFP_VERSION} Apollo510L flash loader",
        )
    elif SUPPORTED_DFP_VERSION not in args.flm.parts:
        print(
            f"WARNING: explicitly selected FLM is not from Apollo DFP "
            f"{SUPPORTED_DFP_VERSION}: {args.flm}"
        )
    image, symbols = load_flm(args.flm)

    try:
        connect(jlink, args.serial)
        jlink.halt()
        validate_target(jlink, args.allow_unsupported_target)
        jlink.memory_write(LOAD_BASE, list(image), nbits=8)
        jlink.memory_write(RETURN_TRAP, [0x00, 0xBE, 0xFE, 0xE7], nbits=8)
        result = invoke(jlink, LOAD_BASE + symbols["Init"], [FLASH_BASE, 0, 2])
        if result != 0:
            raise RuntimeError(f"Init returned {result}")
        enable_bootrom(jlink)

        for address in erase_sector_addresses(len(payload)):
            result = invoke(jlink, LOAD_BASE + symbols["EraseSector"], [address])
            if result != 0:
                raise RuntimeError(f"EraseSector(0x{address:08x}) returned {result}")
            print(f"Erased 0x{address:08x}")

        for offset in range(0, len(payload), PROGRAM_CHUNK):
            block = payload[offset:offset + PROGRAM_CHUNK]
            padded = block + b"\xff" * ((-len(block)) & 3)
            jlink.memory_write(PROGRAM_BUFFER, list(padded), nbits=8)
            address = FLASH_BASE + offset
            result = invoke(
                jlink,
                LOAD_BASE + symbols["ProgramPage"],
                [address, len(padded), PROGRAM_BUFFER],
                timeout=5.0,
                stop_address=LOAD_BASE + 0x1C0,
            )
            if result != 0:
                raise RuntimeError(f"ProgramPage(0x{address:08x}) returned {result}")
            print(f"Programmed {len(padded):4d} bytes at 0x{address:08x}")

        verify_payload(jlink, payload)
        start_application(jlink)
    finally:
        if jlink.opened():
            if jlink.halted():
                jlink.restart()
            jlink.close()


if __name__ == "__main__":
    main()
