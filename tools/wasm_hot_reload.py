#!/usr/bin/env python3
"""Hot-reload a WASM sketch into a running Apollo510DL over J-Link."""

import argparse
import pathlib
import time
import zlib

import ap510l_flash as flash
import pylink
from devtools import find_jlink_library
from elftools.elf.elffile import ELFFile

MAILBOX_DATA_OFFSET = 16
MAILBOX_MAX_BYTES = 128 * 1024
STATE_READY = 1
STATE_SUCCESS = 3
STATE_ERROR = 0x80000000


def symbol_address(elf_path, name):
    with elf_path.open("rb") as stream:
        elf = ELFFile(stream)
        symbols = elf.get_section_by_name(".symtab")
        matches = symbols.get_symbol_by_name(name) if symbols else None
        if not matches:
            raise RuntimeError(f"{name} is missing from {elf_path}")
        return int(matches[0]["st_value"])


def write_bytes(jlink, address, payload, chunk_size=4096):
    for offset in range(0, len(payload), chunk_size):
        chunk = payload[offset : offset + chunk_size]
        jlink.memory_write8(address + offset, list(chunk))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("wasm", type=pathlib.Path)
    parser.add_argument(
        "--elf",
        type=pathlib.Path,
        default=pathlib.Path("build/gcc-debug/ap510dl_template"),
    )
    parser.add_argument("--serial", type=int)
    parser.add_argument("--jlink-lib", type=pathlib.Path)
    parser.add_argument("--timeout", type=float, default=5.0)
    args = parser.parse_args()

    payload = args.wasm.read_bytes()
    if not payload.startswith(b"\0asm\x01\0\0\0"):
        raise ValueError(f"{args.wasm} is not a WebAssembly MVP module")
    if len(payload) > MAILBOX_MAX_BYTES:
        raise ValueError(f"WASM module exceeds {MAILBOX_MAX_BYTES} bytes")

    mailbox = symbol_address(args.elf, "g_wasm_debug_mailbox")
    checksum = zlib.crc32(payload)
    library = args.jlink_lib or find_jlink_library()
    jlink = pylink.JLink(lib=pylink.library.Library(str(library)))
    try:
        flash.connect(jlink, args.serial)
        flash.validate_target(jlink)
        jlink.halt()
        jlink.memory_write32(mailbox, [0, len(payload), checksum, 0])
        write_bytes(jlink, mailbox + MAILBOX_DATA_OFFSET, payload)
        jlink.memory_write32(mailbox, [STATE_READY])
        # pylink's restart() can confuse this EVB's core (generic Cortex-M55
        # mode cannot drive the reset pin reliably). Use the same SYSRESETREQ
        # the flash tool uses, which restarts both cores together.
        jlink.memory_write32(0xE000ED0C, [0x05FA0004])

        deadline = time.monotonic() + args.timeout
        state = STATE_READY
        # After SYSRESETREQ the core is briefly inaccessible (the reset window);
        # transient read failures are expected and must not abort the poll.
        last_error = None
        while time.monotonic() < deadline:
            try:
                state = jlink.memory_read32(mailbox, 1)[0]
                last_error = None
            except Exception as error:
                last_error = error
                time.sleep(0.05)
                continue
            if state in (STATE_SUCCESS, STATE_ERROR):
                break
            time.sleep(0.02)

        if last_error is not None and state not in (STATE_SUCCESS, STATE_ERROR):
            raise RuntimeError(f"reading mailbox failed: {last_error}")

        result = jlink.memory_read32(mailbox + 12, 1)[0]
        if state == STATE_SUCCESS:
            print(f"Hot reload complete: {args.wasm} ({len(payload)} bytes, CRC32 {checksum:08x})")
            return
        if state == STATE_ERROR:
            raise RuntimeError(f"firmware rejected WASM module, status={result}")
        raise TimeoutError(f"hot reload did not complete; mailbox state=0x{state:08x}")
    finally:
        if jlink.opened():
            jlink.close()


if __name__ == "__main__":
    main()
