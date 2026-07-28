#!/usr/bin/env python3
"""Program an Apollo510 Lite application through J-Link and the Ambiq FLM."""

import argparse
import glob
import hashlib
import math
import pathlib
import struct
import time

import pylink
from devtools import arm_pack_root, file_sha256, find_jlink_library, tool_versions
from elftools.elf.elffile import ELFFile

LOAD_BASE = 0x20000000
STATIC_BASE = LOAD_BASE + 0x1D0
RETURN_TRAP = LOAD_BASE + 0x300
STACK_TOP = LOAD_BASE + 0x4000
PROGRAM_BUFFER = 0x20080000
FLASH_BASE = 0x00410000
FLASH_END = 0x00530000
APP_MAX_SIZE = FLASH_END - FLASH_BASE
SECTOR_SIZE = 0x2000
# Apollo330P_510L.FLM advertises an 8 KiB page and its ProgramPage entry
# accepts that size.  Using the full page avoids a complete halt/register/
# breakpoint round trip for every 1 KiB of payload.
PROGRAM_CHUNK = 0x2000
VERIFY_CHUNK = 0x1000
SWD_SPEED_KHZ = 12000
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
VERSIONS = tool_versions()
SUPPORTED_DFP_VERSION = VERSIONS["apollo_dfp"]
SUPPORTED_FLM_SHA256 = VERSIONS["apollo_dfp_flm_sha256"]
PROGRAM_RESULT_OFFSET = 0x1C0
PROGRAM_RESULT_OPCODE = b"\x00\x28"  # cmp r0, #0
PWRCTRL_MEMPWREN = 0x4000C014
PWRCTRL_MEMPWRSTATUS = 0x4000C018
ROM_POWER_ENABLE = 0x20
ROM_POWER_READY = 0x80
SCB_AIRCR = 0xE000ED0C
AIRCR_VECTKEY_SYSRESETREQ = 0x05FA0004
RESET_SETTLE_SECONDS = 0.5


def find_latest(pattern, description):
    candidates = sorted(glob.glob(pattern))
    if not candidates:
        raise RuntimeError(f"{description} not found; pass its command-line option")
    return pathlib.Path(candidates[-1])


def validate_flm(path, allow_unverified=False):
    digest = file_sha256(path)
    if digest != SUPPORTED_FLM_SHA256:
        message = (
            f"unverified flash algorithm {path}: SHA-256 {digest}; expected {SUPPORTED_FLM_SHA256}"
        )
        if not allow_unverified:
            raise RuntimeError(message)
        print(f"WARNING: {message}; continuing by explicit request")
    else:
        print(f"Flash algorithm SHA-256 OK ({digest})")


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
        raise ValueError(f"reset handler 0x{reset_handler:08x} is outside the binary image")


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
        print(f"Target identity OK (CHIPPN=0x{chippn:08x}, SKU=0x{sku:08x})")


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
            if offset < 0 or needed > RETURN_TRAP - LOAD_BASE:
                raise RuntimeError(
                    f"{section_name} range 0x{offset:x}..0x{needed:x} overlaps reserved loader RAM"
                )
            if len(image) < needed:
                image.extend(b"\0" * (needed - len(image)))
            image[offset:needed] = data

        symbols = {}
        symtab = elf.get_section_by_name(".symtab")
        for name in ("Init", "UnInit", "EraseSector", "ProgramPage"):
            matches = symtab.get_symbol_by_name(name) if symtab else None
            if not matches:
                raise RuntimeError(f"missing {name} symbol in {path}")
            symbols[name] = int(matches[0]["st_value"]) & ~1
            if not 0 <= symbols[name] < len(image):
                raise RuntimeError(f"{name} symbol is outside the loaded FLM image")

        if image[PROGRAM_RESULT_OFFSET : PROGRAM_RESULT_OFFSET + 2] != PROGRAM_RESULT_OPCODE:
            raise RuntimeError(
                "FLM ProgramPage result breakpoint does not match the validated layout"
            )
    return image, symbols


def select_probe(jlink, requested_serial):
    serials = sorted(int(info.SerialNumber) for info in jlink.connected_emulators())
    if requested_serial is not None:
        if requested_serial not in serials:
            available = ", ".join(str(serial) for serial in serials) or "none"
            raise RuntimeError(
                f"J-Link probe {requested_serial} is not connected; available: {available}"
            )
        return requested_serial
    if not serials:
        raise RuntimeError("no USB J-Link probe is connected")
    if len(serials) > 1:
        available = ", ".join(str(serial) for serial in serials)
        raise RuntimeError(
            f"multiple J-Link probes are connected ({available}); select one with --serial"
        )
    return serials[0]


def connect(jlink, serial):
    selected_serial = select_probe(jlink, serial)
    jlink.open(selected_serial)
    jlink.set_tif(pylink.enums.JLinkInterfaces.SWD)
    jlink.connect("Cortex-M55", speed=SWD_SPEED_KHZ)
    print(f"Connected to J-Link {selected_serial} over SWD at {SWD_SPEED_KHZ} kHz")


def invoke(jlink, address, arguments, timeout=3.0, stop_address=None, held_breakpoint=None):
    """Run one FLM entry point.

    ``held_breakpoint`` lets a caller that issues the same call thousands of
    times keep a single hardware breakpoint installed across the whole loop
    instead of paying a set/clear pair of USB round trips per page.  The
    register context this establishes is identical either way.
    """
    jlink.halt()
    # Establish a clean Armv8-M context independent of the running firmware.
    jlink.register_write(24, 1)  # PRIMASK
    jlink.register_write(27, 0)  # CONTROL: privileged, MSP
    jlink.register_write(70, 0)  # MSPLIM_S
    jlink.register_write(86, 0)  # current MSPLIM alias
    jlink.register_write(17, STACK_TOP)  # MSP
    for index, value in enumerate(arguments):
        jlink.register_write(index, value)
    jlink.register_write(9, STATIC_BASE)
    jlink.register_write(13, STACK_TOP)
    jlink.register_write(14, RETURN_TRAP | 1)
    jlink.register_write(15, address | 1)
    jlink.register_write(16, 0x01000000)

    breakpoint = None
    try:
        if held_breakpoint is not None:
            breakpoint = held_breakpoint
        elif stop_address is not None:
            breakpoint = jlink.hardware_breakpoint_set(stop_address, thumb=True)
        jlink.restart()

        deadline = time.monotonic() + timeout
        poll = 0.0
        while not jlink.halted():
            if time.monotonic() >= deadline:
                jlink.halt()
                pc = jlink.register_read(15) & 0xFFFFFFFF
                raise TimeoutError(f"flash loader timed out at PC=0x{pc:08x}")
            if poll:
                time.sleep(poll)
            poll = min(0.005, poll + 0.0005)

        pc = jlink.register_read(15) & 0xFFFFFFFF
        result = jlink.register_read(0) & 0xFFFFFFFF
        if breakpoint is not None and (pc & ~1) not in (stop_address, stop_address + 2):
            raise RuntimeError(f"flash loader halted unexpectedly at PC=0x{pc:08x}")
        if breakpoint is None and (pc & ~1) not in (RETURN_TRAP, RETURN_TRAP + 2):
            raise RuntimeError(f"flash loader halted unexpectedly at PC=0x{pc:08x}")
        return result
    finally:
        if breakpoint is not None and held_breakpoint is None:
            jlink.breakpoint_clear(breakpoint)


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


def read_exact(jlink, address, size):
    if address & 3 == 0 and size & 3 == 0:
        words = jlink.memory_read32(address, size // 4)
        data = struct.pack(f"<{len(words)}I", *words)
    else:
        data = bytes(jlink.memory_read(address, size, nbits=8))
    if len(data) != size:
        raise RuntimeError(
            f"short read at 0x{address:08x}: expected {size} bytes, received {len(data)}"
        )
    return data


def write_exact(jlink, address, data):
    if address & 3 == 0 and len(data) & 3 == 0:
        words = struct.unpack(f"<{len(data) // 4}I", data)
        jlink.memory_write32(address, list(words))
    else:
        jlink.memory_write(address, list(data), nbits=8)


def read_partition(jlink):
    """One pass over the application partition, reused by every planning step.

    The plan needs to know which payload sectors already match and which tail
    sectors still hold stale bytes.  Both used to walk the partition over SWD
    separately, and verify_partition() then walked it a third time, so a
    no-op reflash still moved several megabytes through the debug port.
    """
    return b"".join(
        read_exact(jlink, FLASH_BASE + offset, min(VERIFY_CHUNK, APP_MAX_SIZE - offset))
        for offset in range(0, APP_MAX_SIZE, VERIFY_CHUNK)
    )


def expected_sector(payload, offset):
    block = payload[offset : offset + SECTOR_SIZE]
    return block + b"\xff" * (SECTOR_SIZE - len(block))


def dirty_tail_sector_addresses(current, payload_size):
    first_tail = math.ceil(payload_size / SECTOR_SIZE) * SECTOR_SIZE
    erased = b"\xff" * SECTOR_SIZE
    return [
        FLASH_BASE + offset
        for offset in range(first_tail, APP_MAX_SIZE, SECTOR_SIZE)
        if current[offset : offset + SECTOR_SIZE] != erased
    ]


def matching_sector_addresses(current, payload):
    """Sectors whose current contents already equal what we are about to write.

    Programming an 8 KiB MRAM page is comparatively cheap, but every page still
    costs a halt/resume round trip, so skipping the sectors that did not change
    between builds turns an incremental reflash into seconds. verify_partition()
    still checks the whole partition afterwards, so a wrongly skipped sector is
    caught before the target is restarted.
    """
    return {
        FLASH_BASE + offset
        for offset in range(0, math.ceil(len(payload) / SECTOR_SIZE) * SECTOR_SIZE, SECTOR_SIZE)
        if current[offset : offset + SECTOR_SIZE] == expected_sector(payload, offset)
    }


def verify_partition(jlink, payload):
    for offset in range(0, APP_MAX_SIZE, VERIFY_CHUNK):
        address = FLASH_BASE + offset
        size = min(VERIFY_CHUNK, APP_MAX_SIZE - offset)
        actual = read_exact(jlink, address, size)
        payload_block = payload[offset : offset + size]
        expected = payload_block + b"\xff" * (size - len(payload_block))
        if actual != expected:
            mismatch = next(
                index
                for index, (left, right) in enumerate(zip(actual, expected, strict=True))
                if left != right
            )
            raise RuntimeError(f"partition verification failed at 0x{address + mismatch:08x}")
    print(f"Verified complete {APP_MAX_SIZE}-byte application partition")


def start_application(jlink):
    # Restart with SYSRESETREQ rather than by jumping to the reset vector.
    #
    # Generic Cortex-M55 mode cannot drive this EVB's reset pin reliably, which
    # is why this used to set MSP/PC by hand and restart. That starts the CM55
    # cleanly but leaves the radio subsystem untouched: NETAOL is a second core
    # holding an IPC mailbox and virtio rings in shared SRAM, and it keeps all
    # of it across a host-side jump. The rebuilt host rings then disagree with
    # the controller's, and the first HCI traffic takes an imprecise bus fault
    # inside virtqueue_add_buffer. The mailbox handshake is just as exposed:
    # am_hal_pwrctrl_rss_mbox_init_wait() polls an NVIC pending bit that a
    # previous session already left enabled, so it times out and the IPC
    # message line then re-asserts forever.
    #
    # SYSRESETREQ is honoured here and restarts both sides together, so the
    # application always sees the same state the hardware powers up in.
    jlink.halt()
    jlink.memory_write32(SCB_AIRCR, [AIRCR_VECTKEY_SYSRESETREQ])
    time.sleep(RESET_SETTLE_SECONDS)
    print("Issued SYSRESETREQ; application restarted from the flash vectors")


def flash_target(
    jlink, payload, image, symbols, allow_unsupported_target=False, full=False, erase=False
):
    jlink.halt()
    validate_target(jlink, allow_unsupported_target)

    current = read_partition(jlink)
    unchanged = set() if full else matching_sector_addresses(current, payload)
    dirty_tail = dirty_tail_sector_addresses(current, len(payload))
    # Every page below is written full and padded, and MRAM programming
    # overwrites in place rather than requiring a preceding erase -- which is
    # exactly how the stale-tail cleanup has always cleared sectors.  The
    # ~1.5 s per-sector EraseSector call is therefore redundant work, kept
    # behind --erase for the case where a sector needs a physical erase.
    erase_addresses = (
        [address for address in erase_sector_addresses(len(payload)) if address not in unchanged]
        + dirty_tail
        if erase
        else []
    )
    # A stale tail sector is cleared by programming an all-0xFF page, so a
    # shorter replacement image cannot leave old code or OTA descriptor data
    # behind.
    program_addresses = [
        FLASH_BASE + offset
        for offset in range(0, len(payload), PROGRAM_CHUNK)
        if FLASH_BASE + offset not in unchanged
    ] + dirty_tail
    print(
        f"Flash plan: {len(payload)} payload bytes, {len(erase_addresses)} sectors to erase, "
        f"{len(program_addresses)} pages to program, "
        f"{len(unchanged)} sectors already current (skipped), "
        f"{len(dirty_tail)} stale tail sectors to clean"
    )

    write_exact(jlink, LOAD_BASE, image)
    write_exact(jlink, RETURN_TRAP, b"\x00\xbe\xfe\xe7")
    result = invoke(jlink, LOAD_BASE + symbols["Init"], [FLASH_BASE, 0, 2])
    if result != 0:
        raise RuntimeError(f"Init returned {result}")
    enable_bootrom(jlink)

    destructive_started = False
    program_stop = LOAD_BASE + PROGRAM_RESULT_OFFSET
    program_breakpoint = None
    try:
        for address in erase_addresses:
            destructive_started = True
            result = invoke(jlink, LOAD_BASE + symbols["EraseSector"], [address])
            if result != 0:
                raise RuntimeError(f"EraseSector(0x{address:08x}) returned {result}")
            print(f"Erased 0x{address:08x}")

        if program_addresses:
            program_breakpoint = jlink.hardware_breakpoint_set(program_stop, thumb=True)
        for address in program_addresses:
            offset = address - FLASH_BASE
            # The Apollo510L FLM programs a complete 8 KiB MRAM page even when
            # its byte-count argument describes a shorter final block.  Fill
            # the entire staging page so bytes beyond the payload cannot come
            # from the previous chunk.
            padded = expected_sector(payload, offset) if offset < len(payload) else b"\xff" * SECTOR_SIZE
            destructive_started = True
            write_exact(jlink, PROGRAM_BUFFER, padded)
            result = invoke(
                jlink,
                LOAD_BASE + symbols["ProgramPage"],
                [address, len(padded), PROGRAM_BUFFER],
                timeout=5.0,
                stop_address=program_stop,
                held_breakpoint=program_breakpoint,
            )
            if result != 0:
                raise RuntimeError(f"ProgramPage(0x{address:08x}) returned {result}")
            print(f"Programmed page at 0x{address:08x}")
        if program_breakpoint is not None:
            jlink.breakpoint_clear(program_breakpoint)
            program_breakpoint = None

        verify_partition(jlink, payload)
        result = invoke(jlink, LOAD_BASE + symbols["UnInit"], [2])
        if result != 0:
            raise RuntimeError(f"UnInit returned {result}")
        start_application(jlink)
    except Exception:
        if program_breakpoint is not None:
            try:
                jlink.breakpoint_clear(program_breakpoint)
            except Exception:
                pass
        if destructive_started:
            try:
                jlink.halt()
            except Exception:
                pass
            print("FLASH FAILED after erase began; target left halted for recovery")
        raise


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=pathlib.Path)
    parser.add_argument("--serial", type=int)
    parser.add_argument("--flm", type=pathlib.Path)
    parser.add_argument("--jlink-lib", type=pathlib.Path)
    parser.add_argument(
        "--allow-unverified-flm",
        action="store_true",
        help="override the pinned Apollo DFP 1.5.4 FLM checksum",
    )
    parser.add_argument(
        "--full",
        action="store_true",
        help="erase and reprogram every sector instead of only the changed ones",
    )
    parser.add_argument(
        "--erase",
        action="store_true",
        help="run the FLM EraseSector pass (~1.5 s per sector) before programming",
    )
    parser.add_argument(
        "--allow-unsupported-target",
        action="store_true",
        help="override the Apollo510D Lite identity check",
    )
    args = parser.parse_args()

    if args.jlink_lib is None:
        args.jlink_lib = find_jlink_library()

    payload = args.binary.read_bytes()
    validate_payload(payload)
    print(f"Payload SHA-256 {hashlib.sha256(payload).hexdigest()} ({len(payload)} bytes)")
    library = pylink.library.Library(str(args.jlink_lib))
    jlink = pylink.JLink(lib=library)

    if args.flm is None:
        args.flm = find_latest(
            str(
                arm_pack_root()
                / "AmbiqMicro/Apollo_DFP"
                / SUPPORTED_DFP_VERSION
                / "Flash/Apollo330P_510L.FLM"
            ),
            f"Apollo DFP {SUPPORTED_DFP_VERSION} Apollo510L flash loader",
        )
    validate_flm(args.flm, args.allow_unverified_flm)
    image, symbols = load_flm(args.flm)

    try:
        connect(jlink, args.serial)
        flash_target(
            jlink,
            payload,
            image,
            symbols,
            args.allow_unsupported_target,
            full=args.full,
            erase=args.erase,
        )
    finally:
        if jlink.opened():
            jlink.close()


if __name__ == "__main__":
    main()
