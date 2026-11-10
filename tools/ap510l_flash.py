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

LOAD_BASE = 0x20000000
STATIC_BASE = LOAD_BASE + 0x1D0
# R9 (static base) is set to the FLM's PrgData section for the current FLM.
# load_flm() recomputes this from the actual PrgData address.
LOADER_STATIC_BASE = STATIC_BASE
RETURN_TRAP = LOAD_BASE + 0x600
STACK_TOP = LOAD_BASE + 0x4000
PROGRAM_BUFFER = 0x20080000
FLASH_BASE = 0x00410000
FLASH_END = 0x00522000
APP_MAX_SIZE = FLASH_END - FLASH_BASE
SECTOR_SIZE = 0x2000
# Apollo330P_510L.FLM advertises an 8 KiB page and its ProgramPage entry
# accepts that size.  Using the full page avoids a complete halt/register/
# breakpoint round trip for every 1 KiB of payload.
PROGRAM_CHUNK = 0x2000
VERIFY_CHUNK = 0x1000
# J-Link OB (AP510DLA-CBR) and the Apollo510L SWD port both support >8 MHz;
# 4000 was conservative.  The read-back verify means a marginal high-speed link
# fails loudly (verification mismatch / timeout), never silently corrupts.
# Revert to 4000 if the on-board probe proves unstable at 8000.
SWD_SPEED_KHZ = 8000
MCUCTRL_BASE = 0x4000A800
MCUCTRL_CHIPPN = MCUCTRL_BASE
MCUCTRL_VENDORID = MCUCTRL_BASE + 0x10
MCUCTRL_SKU = MCUCTRL_BASE + 0x14
AMBIQ_VENDOR_ID = 0x414D4251
APOLLO330P_510L_PART = 0x11
APOLLO510L_DEVTYPE = 0
APOLLO510L_MRAM_2MB = 1
DTCM_BASE = 0x20000000
# MCU_TCM spans 0x20000000..0x20040000 in vendor/linker/apollo510l_ble.ld.
# The linker reserves 0x2003C000..0x2003D000 for HEAP and 0x2003D000..
# 0x20040000 for STACK, so a valid initial stack pointer can sit up to
# 0x20040000 (e.g. 0x2003e000 = top of the .stack section).
DTCM_END = 0x20040000
VERSIONS = tool_versions()
SUPPORTED_DFP_VERSION = VERSIONS["apollo_dfp"]
SUPPORTED_FLM_SHA256 = VERSIONS["apollo_dfp_flm_sha256"]
PROGRAM_RESULT_OFFSET = 0x410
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
    # pyelftools is only needed for FLM parsing (flashing), not for debug;
    # import lazily so the debug path (arachnid.py) never pulls it in.
    from elftools.elf.elffile import ELFFile

    with path.open("rb") as stream:
        elf = ELFFile(stream)
        image = bytearray()
        prgdata_offset = None
        for section_name in ("PrgCode", "PrgData"):
            section = elf.get_section_by_name(section_name)
            if section is None:
                raise RuntimeError(f"missing {section_name} in {path}")
            offset = int(section["sh_addr"])
            if section_name == "PrgData":
                prgdata_offset = offset
            data = section.data()
            needed = offset + len(data)
            if offset < 0 or needed > RETURN_TRAP - LOAD_BASE:
                raise RuntimeError(
                    f"{section_name} range 0x{offset:x}..0x{needed:x} overlaps reserved loader RAM"
                )
            if len(image) < needed:
                image.extend(b"\0" * (needed - len(image)))
            image[offset:needed] = data

        global LOADER_STATIC_BASE
        LOADER_STATIC_BASE = LOAD_BASE + (
            prgdata_offset if prgdata_offset is not None else STATIC_BASE - LOAD_BASE
        )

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


def ensure_halted(jlink):
    """Make sure the core is halted without pylink's fixed 1 s sleep.

    pylink's halt() sleeps a full second after every successful
    JLINKARM_Halt (measured 1004 ms/call on the live probe), even when the
    core is already halted.  invokes always leave the core halted at the
    result breakpoint/RETURN_TRAP, so the hot path skips the redundant halt.
    A genuine halt (core actually running, e.g. right after connect) still
    goes through pylink's halt() with its settle semantics — ~1 s once per
    flash instead of ~1 s per invoke.
    """
    if not jlink.halted():
        jlink.halt()


def invoke(jlink, address, arguments, timeout=3.0, stop_address=None):
    ensure_halted(jlink)
    # Establish a clean Armv8-M context independent of the running firmware.
    # JLINKARM_WriteRegs (register_write_multiple) batches the 12 individual
    # SWD register transactions into one call.  pylink documents WriteRegs'
    # returned statuses array as untrustworthy, so any exception here falls
    # back to the per-register writes below in the same order.
    try:
        # [24, 27, 70, 86, 17] = PRIMASK, CONTROL, MSPLIM_S, MSPLIM, MSP
        # arg registers: indices 0..len(arguments)-1, values = arguments
        # [9, 13, 14, 15, 16] = R9, SP/MSP, LR, PC, XPSR
        jlink.register_write_multiple(
            [24, 27, 70, 86, 17] + list(range(len(arguments))) + [9, 13, 14, 15, 16],
            [1, 0, 0, 0, STACK_TOP]
            + list(arguments)
            + [
                LOADER_STATIC_BASE,
                STACK_TOP,
                RETURN_TRAP | 1,
                address | 1,
                0x01000000,
            ],
        )
    except Exception:
        jlink.register_write(24, 1)  # PRIMASK
        jlink.register_write(27, 0)  # CONTROL: privileged, MSP
        jlink.register_write(70, 0)  # MSPLIM_S
        jlink.register_write(86, 0)  # current MSPLIM alias
        jlink.register_write(17, STACK_TOP)  # MSP
        for index, value in enumerate(arguments):
            jlink.register_write(index, value)
        jlink.register_write(9, LOADER_STATIC_BASE)
        jlink.register_write(13, STACK_TOP)
        jlink.register_write(14, RETURN_TRAP | 1)
        jlink.register_write(15, address | 1)
        jlink.register_write(16, 0x01000000)

    breakpoint = None
    try:
        if stop_address is not None:
            breakpoint = jlink.hardware_breakpoint_set(stop_address, thumb=True)
        jlink.restart()

        deadline = time.monotonic() + timeout
        poll_count = 0
        while not jlink.halted():
            if time.monotonic() >= deadline:
                jlink.halt()
                pc = jlink.register_read(15) & 0xFFFFFFFF
                raise TimeoutError(f"flash loader timed out at PC=0x{pc:08x}")
            # Poll fast for the first few iterations so short FLM calls are
            # detected promptly, then slow down so long-running calls like
            # ProgramPage do not burn USB polls.
            if poll_count < 8:
                poll_count += 1
                time.sleep(0.001)
            else:
                time.sleep(0.005)

        pc = jlink.register_read(15) & 0xFFFFFFFF
        result = jlink.register_read(0) & 0xFFFFFFFF
        if breakpoint is not None and (pc & ~1) not in (stop_address, stop_address + 2):
            raise RuntimeError(f"flash loader halted unexpectedly at PC=0x{pc:08x}")
        if breakpoint is None and (pc & ~1) not in (RETURN_TRAP, RETURN_TRAP + 2):
            raise RuntimeError(f"flash loader halted unexpectedly at PC=0x{pc:08x}")
        return result
    finally:
        if breakpoint is not None:
            jlink.breakpoint_clear(breakpoint)


def enable_bootrom(jlink):
    # Apollo_DFP 1.6.0's combined AP330P/AP510L FLM omits the power step that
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


def dirty_tail_sector_addresses(jlink, payload_size):
    first_tail = FLASH_BASE + math.ceil(payload_size / SECTOR_SIZE) * SECTOR_SIZE
    dirty = []
    for address in range(first_tail, FLASH_END, SECTOR_SIZE):
        for offset in range(0, SECTOR_SIZE, VERIFY_CHUNK):
            block = read_exact(jlink, address + offset, VERIFY_CHUNK)
            if block != b"\xff" * len(block):
                dirty.append(address)
                break
    return dirty


def verify_partition(jlink, payload, dirty_tail):
    """Verify every byte that could differ from `payload ++ 0xFF`.

    Reads back the programmed region (payload padded to the final MRAM page
    with 0xFF) and any tail sectors that were explicitly rewritten with 0xFF
    during stale-tail cleanup. Tail sectors the pre-write scan
    (dirty_tail_sector_addresses) proved clean are NOT re-read: the target
    stays halted for the whole sequence and nothing else writes flash, so
    re-reading them would duplicate ~1 MiB of SWD traffic per flash.
    Deliberate trade-off: a pre-scan read glitch on a clean tail sector is no
    longer caught here (it would previously have failed the full-partition
    compare); the new image itself is always fully verified.
    """
    programmed_size = math.ceil(len(payload) / PROGRAM_CHUNK) * PROGRAM_CHUNK
    for offset in range(0, programmed_size, VERIFY_CHUNK):
        address = FLASH_BASE + offset
        size = min(VERIFY_CHUNK, programmed_size - offset)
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

    for address in sorted(set(dirty_tail)):
        for offset in range(0, SECTOR_SIZE, VERIFY_CHUNK):
            actual = read_exact(jlink, address + offset, VERIFY_CHUNK)
            if actual != b"\xff" * VERIFY_CHUNK:
                mismatch = next(index for index, value in enumerate(actual) if value != 0xFF)
                raise RuntimeError(
                    f"stale tail verification failed at 0x{address + offset + mismatch:08x}"
                )

    if dirty_tail:
        print(
            f"Verified {programmed_size} programmed bytes and "
            f"{len(set(dirty_tail))} cleaned tail sector(s)"
        )
    else:
        print(f"Verified {programmed_size} programmed bytes; tail pre-scanned clean")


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
    ensure_halted(jlink)
    jlink.memory_write32(SCB_AIRCR, [AIRCR_VECTKEY_SYSRESETREQ])
    time.sleep(RESET_SETTLE_SECONDS)
    print("Issued SYSRESETREQ; application restarted from the flash vectors")


def _phase(label, started):
    elapsed = time.monotonic() - started
    print(f"  {label:<30} {elapsed:7.2f}s")
    return time.monotonic()


def flash_target(jlink, payload, image, symbols, allow_unsupported_target=False):
    flash_started = time.monotonic()
    phase_started = flash_started
    ensure_halted(jlink)
    validate_target(jlink, allow_unsupported_target)
    phase_started = _phase("target validate", phase_started)

    dirty_tail = dirty_tail_sector_addresses(jlink, len(payload))
    phase_started = _phase("dirty tail scan", phase_started)
    erase_addresses = erase_sector_addresses(len(payload)) + dirty_tail
    print(
        f"Flash plan: {len(payload)} payload bytes, {len(erase_addresses)} sectors to erase, "
        f"{len(dirty_tail)} stale tail sectors to clean"
    )

    write_exact(jlink, LOAD_BASE, image)
    write_exact(jlink, RETURN_TRAP, b"\x00\xbe\xfe\xe7")
    phase_started = _phase("loader write", phase_started)
    result = invoke(jlink, LOAD_BASE + symbols["Init"], [FLASH_BASE, 0, 2])
    phase_started = _phase("Init invoke", phase_started)
    if result != 0:
        raise RuntimeError(f"Init returned {result}")
    enable_bootrom(jlink)
    phase_started = _phase("bootrom power", phase_started)

    destructive_started = False
    try:
        for address in erase_addresses:
            destructive_started = True
            result = invoke(jlink, LOAD_BASE + symbols["EraseSector"], [address])
            if result != 0:
                raise RuntimeError(f"EraseSector(0x{address:08x}) returned {result}")
            print(f"Erased 0x{address:08x}")
        phase_started = _phase(f"erase loop ({len(erase_addresses)} sectors)", phase_started)

        # The FLM's EraseSector entry intentionally returns success without
        # changing MRAM sectors that do not require a physical erase.  Make
        # stale application tail cleanup explicit so a shorter replacement
        # image cannot leave old code or OTA descriptor data behind.
        for address in dirty_tail:
            erased = b"\xff" * SECTOR_SIZE
            write_exact(jlink, PROGRAM_BUFFER, erased)
            result = invoke(
                jlink,
                LOAD_BASE + symbols["ProgramPage"],
                [address, len(erased), PROGRAM_BUFFER],
                timeout=5.0,
                stop_address=LOAD_BASE + PROGRAM_RESULT_OFFSET,
            )
            if result != 0:
                raise RuntimeError(f"ProgramPage(0x{address:08x}) returned {result}")
            print(f"Cleared stale MRAM page at 0x{address:08x}")
        phase_started = _phase(f"tail clean loop ({len(dirty_tail)} sectors)", phase_started)

        for offset in range(0, len(payload), PROGRAM_CHUNK):
            block = payload[offset : offset + PROGRAM_CHUNK]
            # The Apollo510L FLM programs a complete 8 KiB MRAM page even when
            # its byte-count argument describes a shorter final block.  Fill
            # the entire staging page so bytes beyond the payload cannot come
            # from the previous chunk.
            padded = block + b"\xff" * (PROGRAM_CHUNK - len(block))
            write_exact(jlink, PROGRAM_BUFFER, padded)
            address = FLASH_BASE + offset
            result = invoke(
                jlink,
                LOAD_BASE + symbols["ProgramPage"],
                [address, len(padded), PROGRAM_BUFFER],
                timeout=5.0,
                stop_address=LOAD_BASE + PROGRAM_RESULT_OFFSET,
            )
            if result != 0:
                raise RuntimeError(f"ProgramPage(0x{address:08x}) returned {result}")
            print(f"Programmed {len(block):4d} payload bytes at 0x{address:08x}")
        page_count = math.ceil(len(payload) / PROGRAM_CHUNK)
        phase_started = _phase(f"program loop ({page_count} pages)", phase_started)

        verify_partition(jlink, payload, dirty_tail)
        phase_started = _phase("verify", phase_started)
        result = invoke(jlink, LOAD_BASE + symbols["UnInit"], [2])
        phase_started = _phase("UnInit invoke", phase_started)
        if result != 0:
            raise RuntimeError(f"UnInit returned {result}")
        start_application(jlink)
        _phase("restart", phase_started)
    except Exception:
        if destructive_started:
            try:
                jlink.halt()
            except Exception:
                pass
            print("FLASH FAILED after erase began; target left halted for recovery")
        raise
    _phase("flash_target total", flash_started)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=pathlib.Path)
    parser.add_argument("--serial", type=int)
    parser.add_argument("--flm", type=pathlib.Path)
    parser.add_argument("--jlink-lib", type=pathlib.Path)
    parser.add_argument(
        "--allow-unverified-flm",
        action="store_true",
        help="override the pinned Apollo DFP 1.6.0 FLM checksum",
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

    script_started = time.monotonic()
    try:
        connect_started = time.monotonic()
        connect(jlink, args.serial)
        _phase("connect", connect_started)
        flash_target(jlink, payload, image, symbols, args.allow_unsupported_target)
    finally:
        if jlink.opened():
            jlink.close()
    _phase("script total", script_started)


if __name__ == "__main__":
    main()
