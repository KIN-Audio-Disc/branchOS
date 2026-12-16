#!/usr/bin/env python3
"""Inspect or provision the Apollo510L CM4 Bluetooth controller image."""

import argparse
import hashlib
import pathlib
import struct
import time

import ap510l_flash as flash
import pylink
from devtools import arm_pack_root, find_jlink_library

INFO1_EXTIMG_ADDR = 0x42003400
INFO1_WORD_COUNT = 4
BLE_IMAGE_TYPE = 3
BLE_MIN_VERSION = 0x01010000
BLE_IMAGE_START = 0x00594000
BLE_IMAGE_END = 0x005FFFFF
OTA_STAGE_BASE = 0x00522000
OTA_STAGE_END = 0x00590000
BOND_STORE_BASE = OTA_STAGE_END
BOND_STORE_END = BLE_IMAGE_START
# BootROM OTA descriptor. Lives in a free page just below the staging region:
# the original 0x0043C000 collides with the application image (app code was
# read back there), and a raw MRAM write cannot program flash anyway.
OTA_DESCRIPTOR = 0x00520000
OTA_POINTER_REGISTER = 0x4000AA64
RESET_REGISTER = 0x40000004
RESET_POI_VALUE = 0x1B


def decode_radio_info(words):
    if len(words) != INFO1_WORD_COUNT:
        raise ValueError(f"expected {INFO1_WORD_COUNT} INFO1 words, got {len(words)}")
    return {
        "type": (words[0] >> 8) & 0xFF,
        "version": words[1],
        "start": words[2],
        "end": words[3],
        "raw": tuple(words),
    }


def validate_radio_info(words):
    info = decode_radio_info(words)
    errors = []
    if info["type"] != BLE_IMAGE_TYPE:
        errors.append(f"image type {info['type']} (expected {BLE_IMAGE_TYPE})")
    if info["version"] < BLE_MIN_VERSION:
        errors.append(f"version 0x{info['version']:08x} (minimum 0x{BLE_MIN_VERSION:08x})")
    if info["start"] != BLE_IMAGE_START or info["end"] != BLE_IMAGE_END:
        errors.append(
            f"range 0x{info['start']:08x}..0x{info['end']:08x} "
            f"(expected 0x{BLE_IMAGE_START:08x}..0x{BLE_IMAGE_END:08x})"
        )
    if errors:
        raise RuntimeError("incompatible Apollo510L BLE controller: " + "; ".join(errors))
    return info


def read_radio_info(jlink):
    words = jlink.memory_read32(INFO1_EXTIMG_ADDR, INFO1_WORD_COUNT)
    info = validate_radio_info(words)
    print(
        "BLE controller OK: "
        f"type={info['type']} version=0x{info['version']:08x} "
        f"range=0x{info['start']:08x}..0x{info['end']:08x}"
    )
    return info


def extract_controller(jlink, output, chunk_size=4096):
    info = read_radio_info(jlink)
    size = info["end"] - info["start"] + 1
    digest = hashlib.sha256()
    payload = bytearray()

    for offset in range(0, size, chunk_size):
        block = flash.read_exact(jlink, info["start"] + offset, min(chunk_size, size - offset))
        payload.extend(block)
        digest.update(block)

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(payload)
    print(f"Extracted raw CM4 image to {output}")
    print(f"Raw CM4 SHA-256 {digest.hexdigest()} ({size} bytes)")
    return {"info": info, "size": size, "sha256": digest.hexdigest()}


def validate_ota(payload):
    capacity = OTA_STAGE_END - OTA_STAGE_BASE
    if not payload:
        raise ValueError("BLE controller OTA image is empty")
    if len(payload) > capacity:
        raise ValueError(f"OTA image is {len(payload)} bytes; staging capacity is {capacity}")


def bond_backup_required(payload_length):
    final_address = OTA_STAGE_BASE + payload_length
    final_sector = (final_address + flash.SECTOR_SIZE - 1) // flash.SECTOR_SIZE * flash.SECTOR_SIZE
    return final_sector > BOND_STORE_BASE


def program_payload(jlink, payload, destination, loader_base, symbols):
    for offset in range(0, len(payload), flash.PROGRAM_CHUNK):
        block = payload[offset : offset + flash.PROGRAM_CHUNK]
        # Pad the final partial chunk to a full PROGRAM_CHUNK (a multiple of
        # 16). The DFP 1.6.0 FLM's ProgramPage silently under-writes final
        # chunks whose byte-count is not 16-aligned (the ~0x120..0x140 band
        # writes only 0x120 = 288 bytes, so the last 20 bytes of a 308-byte
        # OTA trailer never programmed). Filling the whole staging page keeps
        # every ProgramPage call 16-aligned and bytes beyond the payload erased.
        padded = block + b"\xff" * (flash.PROGRAM_CHUNK - len(block))
        flash.write_exact(jlink, flash.PROGRAM_BUFFER, padded)
        result = flash.invoke(
            jlink,
            loader_base + symbols["ProgramPage"],
            [destination + offset, len(padded), flash.PROGRAM_BUFFER],
            timeout=5.0,
            stop_address=loader_base + flash.PROGRAM_RESULT_OFFSET,
        )
        if result != 0:
            raise RuntimeError(f"ProgramPage(0x{destination + offset:08x}) returned {result}")


def program_staging(jlink, payload, image, symbols):
    jlink.halt()
    flash.write_exact(jlink, flash.LOAD_BASE, image)
    flash.write_exact(jlink, flash.RETURN_TRAP, b"\x00\xbe\xfe\xe7")
    result = flash.invoke(jlink, flash.LOAD_BASE + symbols["Init"], [OTA_STAGE_BASE, 0, 2])
    if result != 0:
        raise RuntimeError(f"flash-loader Init returned {result}")
    flash.enable_bootrom(jlink)

    bond_backup = None
    if bond_backup_required(len(payload)):
        bond_backup = flash.read_exact(jlink, BOND_STORE_BASE, BOND_STORE_END - BOND_STORE_BASE)

    first_sector = OTA_STAGE_BASE - (OTA_STAGE_BASE % flash.SECTOR_SIZE)
    final_address = OTA_STAGE_BASE + len(payload)
    final_sector = (final_address + flash.SECTOR_SIZE - 1) // flash.SECTOR_SIZE * flash.SECTOR_SIZE
    for address in range(first_sector, final_sector, flash.SECTOR_SIZE):
        result = flash.invoke(jlink, flash.LOAD_BASE + symbols["EraseSector"], [address])
        if result != 0:
            raise RuntimeError(f"EraseSector(0x{address:08x}) returned {result}")

    program_payload(jlink, payload, OTA_STAGE_BASE, flash.LOAD_BASE, symbols)

    if bond_backup is not None:
        program_payload(jlink, bond_backup, BOND_STORE_BASE, flash.LOAD_BASE, symbols)
        actual_bonds = flash.read_exact(jlink, BOND_STORE_BASE, len(bond_backup))
        if actual_bonds != bond_backup:
            raise RuntimeError("bond-store restoration verification failed")

    actual = flash.read_exact(jlink, OTA_STAGE_BASE, len(payload))
    if actual != payload:
        raise RuntimeError("BLE OTA staging verification failed")
    result = flash.invoke(jlink, flash.LOAD_BASE + symbols["UnInit"], [2])
    if result != 0:
        raise RuntimeError(f"flash-loader UnInit returned {result}")


def trigger_ota_install(jlink, image, symbols):
    # The OTA descriptor is a flash page in MRAM, so it must be written through
    # the flash algorithm (ProgramPage), not a raw memory write. OTA_DESCRIPTOR
    # (0x00520000) is a free, page-aligned, currently-erased app-region page.
    jlink.halt()
    flash.write_exact(jlink, flash.LOAD_BASE, image)
    flash.write_exact(jlink, flash.RETURN_TRAP, b"\x00\xbe\xfe\xe7")
    result = flash.invoke(jlink, flash.LOAD_BASE + symbols["Init"], [OTA_DESCRIPTOR, 0, 2])
    if result != 0:
        raise RuntimeError(f"flash-loader Init returned {result}")
    flash.enable_bootrom(jlink)

    result = flash.invoke(jlink, flash.LOAD_BASE + symbols["EraseSector"], [OTA_DESCRIPTOR])
    if result != 0:
        raise RuntimeError(f"EraseSector(0x{OTA_DESCRIPTOR:08x}) returned {result}")

    # Descriptor: one pending OTA pointer (staging | 0x3 = valid+pending) then
    # the end-of-list marker. ProgramPage drops writes shorter than 16 bytes, so
    # pad to a full aligned slot; the trailing 0xff words are erase no-ops.
    descriptor = struct.pack("<II", OTA_STAGE_BASE | 0x3, 0xFFFFFFFF)
    padded = descriptor + b"\xff" * (0x10 - len(descriptor))
    flash.write_exact(jlink, flash.PROGRAM_BUFFER, padded)
    result = flash.invoke(
        jlink,
        flash.LOAD_BASE + symbols["ProgramPage"],
        [OTA_DESCRIPTOR, len(padded), flash.PROGRAM_BUFFER],
        timeout=5.0,
        stop_address=flash.LOAD_BASE + flash.PROGRAM_RESULT_OFFSET,
    )
    if result != 0:
        raise RuntimeError(f"OTA descriptor ProgramPage returned {result}")

    actual = flash.read_exact(jlink, OTA_DESCRIPTOR, len(descriptor))
    if not actual.startswith(descriptor):
        raise RuntimeError("BLE OTA descriptor verification failed")

    result = flash.invoke(jlink, flash.LOAD_BASE + symbols["UnInit"], [2])
    if result != 0:
        raise RuntimeError(f"flash-loader UnInit returned {result}")
    jlink.memory_write32(OTA_POINTER_REGISTER, [OTA_DESCRIPTOR | 0x1])
    try:
        jlink.memory_write32(RESET_REGISTER, [RESET_POI_VALUE])
    except Exception as error:
        # Some J-Link builds refuse a direct write to the reset register after
        # the flash loader has run. A normal SWD reset still re-enters the
        # bootrom OTA path with the descriptor/pointer already staged.
        print(f"POI register write failed ({error}); using SWD reset")
        jlink.reset()
    time.sleep(3.0)
    jlink.connect("Cortex-M55", speed=flash.SWD_SPEED_KHZ)


def resolve_flm(path):
    if path is not None:
        return path
    return flash.find_latest(
        str(
            arm_pack_root()
            / "AmbiqMicro/Apollo_DFP"
            / flash.SUPPORTED_DFP_VERSION
            / "Flash/Apollo330P_510L.FLM"
        ),
        f"Apollo DFP {flash.SUPPORTED_DFP_VERSION} Apollo510L flash loader",
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--serial", type=int)
    parser.add_argument("--jlink-lib", type=pathlib.Path)
    subparsers = parser.add_subparsers(dest="command", required=True)
    subparsers.add_parser("check", help="read and validate the installed controller")
    extract = subparsers.add_parser(
        "extract", help="read the installed raw controller partition into a file"
    )
    extract.add_argument("output", type=pathlib.Path)
    install = subparsers.add_parser("install", help="install a vendor-supplied signed OTA image")
    install.add_argument("image", type=pathlib.Path)
    install.add_argument("--flm", type=pathlib.Path)
    install.add_argument("--allow-unverified-flm", action="store_true")
    install.add_argument(
        "--confirm-radio-update",
        action="store_true",
        help="required acknowledgement for the destructive controller update",
    )
    args = parser.parse_args()

    if args.command == "install" and not args.confirm_radio_update:
        parser.error("install requires --confirm-radio-update")

    jlink_library = args.jlink_lib or find_jlink_library()
    jlink = pylink.JLink(lib=pylink.library.Library(str(jlink_library)))
    try:
        flash.connect(jlink, args.serial)
        flash.validate_target(jlink)
        if args.command == "check":
            read_radio_info(jlink)
            return
        if args.command == "extract":
            extract_controller(jlink, args.output)
            return
        payload = args.image.read_bytes()
        validate_ota(payload)
        print(f"BLE OTA SHA-256 {hashlib.sha256(payload).hexdigest()} ({len(payload)} bytes)")
        flm = resolve_flm(args.flm)
        flash.validate_flm(flm, args.allow_unverified_flm)
        loader, symbols = flash.load_flm(flm)
        program_staging(jlink, payload, loader, symbols)
        trigger_ota_install(jlink, loader, symbols)
        read_radio_info(jlink)
    finally:
        if jlink.opened():
            jlink.close()


if __name__ == "__main__":
    main()
