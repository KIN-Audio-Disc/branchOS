#!/usr/bin/env python3
"""Shared developer-tool discovery helpers."""

import glob
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import time

JLINK_EXECUTABLES = {
    "commander": ("JLinkExe",),
    "gdbserver": (
        "JLinkGDBServerCLExe",
        "JLinkGDBServerCL",
        "JLinkGDBServer",
    ),
}


def tool_versions(root=None):
    """Load the checked-in host and hardware version manifest."""
    project_root = pathlib.Path(root) if root is not None else pathlib.Path(__file__).parents[1]
    path = project_root / "config/tool-versions.json"
    return json.loads(path.read_text(encoding="utf-8"))


def timestamp_prefix(ts=None):
    """Return the shared host-side log prefix "[HH:MM:SS.mmm] ".

    Single implementation of the RTT line timestamp (docs/AUDIT_ARCH_DRAFT.md
    F-13): tools/rtt_log.py, tools/arachnid.py (--out tee / rtt stream) and
    tools/ble_radio_health.py all emit the identical shape, and the .mmm
    suffix is load-bearing for the tools' line-matchers, so it must never
    be dropped. ts defaults to the current wall clock.
    """
    now = time.time() if ts is None else ts
    base = time.strftime("%H:%M:%S", time.localtime(now))
    return f"[{base}.{int((now % 1.0) * 1000):03d}] "


def jlink_install_version():
    """Return the pinned SEGGER J-Link software version, e.g. "9.62".

    The J-Link version pin lives once, in config/tool-versions.json
    (docs/AUDIT_ARCH_DRAFT.md F-17); find_jlink_library() and AGENTS.md both
    derive the install-path literal from it, so a SEGGER upgrade is a
    one-line config change instead of two hand-edits. Falls back to the
    last-known-good literal only if the manifest is unreadable, so probe
    behavior never silently changes.
    """
    try:
        return tool_versions()["jlink"]
    except (KeyError, OSError):
        return "9.62"


def file_sha256(path):
    """Return the SHA-256 of a file without loading it all into memory."""
    digest = hashlib.sha256()
    with pathlib.Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def find_jlink_executable(tool, root=None, which=shutil.which):
    """Return a usable J-Link executable across SEGGER's macOS/Linux names."""
    try:
        names = JLINK_EXECUTABLES[tool]
    except KeyError as error:
        raise ValueError(f"unknown J-Link tool: {tool}") from error

    root_value = root if root is not None else os.environ.get("JLINK_ROOT")
    if root_value:
        root_path = pathlib.Path(root_value).expanduser()
        for name in names:
            candidate = root_path / name
            if candidate.is_file() and os.access(candidate, os.X_OK):
                return candidate

    for name in names:
        executable = which(name)
        if executable:
            return pathlib.Path(executable)

    searched = ", ".join(names)
    location = f" under {root_value}" if root_value else " on PATH"
    raise FileNotFoundError(f"J-Link {tool} not found{location}; tried {searched}")


def arm_pack_root(value=None):
    """Return the configured CMSIS pack root."""
    configured = value if value is not None else os.environ.get("ARM_PACK_ROOT")
    if configured:
        return pathlib.Path(configured).expanduser()
    return pathlib.Path.home() / ".cache/arm/packs"


def find_jlink_library(root=None, override=None):
    """Return the J-Link shared library used by pylink."""
    explicit = override if override is not None else os.environ.get("JLINK_LIB")
    if explicit:
        path = pathlib.Path(explicit).expanduser()
        if path.is_file():
            return path
        raise FileNotFoundError(f"J-Link library does not exist: {path}")

    patterns = []
    root_value = root if root is not None else os.environ.get("JLINK_ROOT")
    if root_value:
        root_path = pathlib.Path(root_value).expanduser()
        patterns.extend(
            (
                str(root_path / "libjlinkarm.*.dylib"),
                str(root_path / "libjlinkarm.so*"),
            )
        )
    # Install-path literals derive from config/tool-versions.json
    # (jlink_install_version, F-17): a SEGGER upgrade is a config edit, not
    # a second hand-edit of the globs. The version digit run is the install
    # dir suffix (9.62 -> JLink_V962).
    seg_version = jlink_install_version()
    seg_dir = f"JLink_V{seg_version.replace('.', '')}"
    patterns.extend(
        (
            str(pathlib.Path("/Applications/SEGGER") / seg_dir / "libjlinkarm.*.dylib"),
            f"/opt/SEGGER/{seg_dir}*/libjlinkarm.so*",
            "/usr/local/lib/libjlinkarm.so*",
        )
    )
    for pattern in patterns:
        candidates = sorted(glob.glob(pattern))
        if candidates:
            return pathlib.Path(candidates[-1])
    raise FileNotFoundError("J-Link runtime library not found; set JLINK_LIB or JLINK_ROOT")


def symbol_address(elf_path, name):
    """Resolve a symbol address from the build's linker map, falling back to nm.

    The GNU ld map file (.map) is a build artifact that lists every symbol's
    address, so resolution needs zero external binaries in the common case.
    Only the map file is consulted; if it is missing (no build yet), nm is
    used as a fallback. Prefer this over hardcoded addresses: the image layout
    moves between builds, and every stale hardcoded address silently returns
    wrong data.

    Map format (per symbol, two lines):
        .bss.s_advertising
                0x20020909        0x1 CMakeFiles/.../ble_peripheral.c.obj
    """
    elf = pathlib.Path(elf_path)
    map_file = elf.with_suffix(".map")
    if map_file.exists():
        lines = map_file.read_text().splitlines()
        for i, line in enumerate(lines):
            # Section header line: " .bss.symbol" / " .text.symbol" / " .data.symbol"
            stripped = line.strip()
            if not stripped.startswith("."):
                continue
            # Symbol name is everything after the SECOND dot (section.symbol).
            dot = stripped.find(".", 1)
            if dot < 0:
                continue
            sym = stripped[dot + 1 :].strip()
            if sym != name:
                continue
            # The address is on the next non-empty line.
            for j in range(i + 1, min(i + 4, len(lines))):
                nxt = lines[j].strip()
                if not nxt:
                    continue
                if nxt.startswith("0x"):
                    return int(nxt.split()[0], 16)
                break
    nm = shutil.which("arm-none-eabi-nm")
    if nm is None:
        raise RuntimeError(f"arm-none-eabi-nm not found and {map_file} is missing")
    result = subprocess.run([nm, "-n", str(elf)], capture_output=True, text=True)
    for line in result.stdout.splitlines():
        fields = line.split()
        if len(fields) >= 3 and fields[2] == name:
            return int(fields[0], 16)
    raise RuntimeError(f"{name} not found in {elf}")


# Debug connection helpers (self-contained; no flash-tool dependency).
# Same probe/Target identity checks ap510l_flash uses, inlined so the debug
# path never imports the flash tool.
MCUCTRL_CHIPPN = 0x4000A800
MCUCTRL_VENDORID = 0x4000A810
MCUCTRL_SKU = 0x4000A814
AMBIQ_VENDOR_ID = 0x414D4251
APOLLO330P_510L_PART = 0x11
APOLLO510L_DEVTYPE = 0
APOLLO510L_MRAM_2MB = 1


def select_probe(jlink, requested_serial):
    serials = sorted(int(info.SerialNumber) for info in jlink.connected_emulators())
    if requested_serial is not None:
        if requested_serial not in serials:
            available = ", ".join(str(s) for s in serials) or "none"
            raise RuntimeError(
                f"J-Link probe {requested_serial} is not connected; available: {available}"
            )
        return requested_serial
    if not serials:
        raise RuntimeError("no USB J-Link probe is connected")
    if len(serials) > 1:
        available = ", ".join(str(s) for s in serials)
        raise RuntimeError(
            f"multiple J-Link probes are connected ({available}); select one with --serial"
        )
    return serials[0]


def connect_debug(jlink, serial, device="Cortex-M55", speed_khz=8000):
    """Open the probe over SWD and validate the Apollo510L target."""
    from pylink.enums import JLinkInterfaces

    selected = select_probe(jlink, serial)
    jlink.open(selected)
    jlink.set_tif(JLinkInterfaces.SWD)
    jlink.connect(device, speed=speed_khz)
    print(f"Connected to J-Link {selected} over SWD at {speed_khz} kHz")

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
    if supported:
        print(f"Target identity OK (CHIPPN=0x{chippn:08x}, SKU=0x{sku:08x})")
    else:
        warning = f"WARNING: unsupported target CHIPPN=0x{chippn:08x} "
        warning += f"VENDORID=0x{vendor_id:08x}; continuing"
        print(warning)
    return jlink


def default_elf():
    """Return the current firmware ELF path, robust to CWD (uses this file's
    repo location so tools work from any directory)."""
    return pathlib.Path(__file__).resolve().parents[1] / "build/gcc-release/ap510dl_template"


# The firmware's RTT control block (src/segger_rtt.c, .rtt_cb section) is a
# file-static whose address is NOT exported by the linker and moves between
# builds, so J-Link's default RTT search does not always find it. The single
# authoritative discovery is rtt_cb_address() below: ELF symbol first, then a
# brute-force SRAM scan for the 16-byte "SEGGER RTT" signature. Every tool
# that needs the control block goes through this helper — no per-tool copies.
RTT_SIGNATURE = b"SEGGER RTT\x00\x00\x00\x00\x00\x00"
RTT_SCAN_RANGES = (
    (0x20000000, 0x20040000),  # MCU_TCM (current .rtt_cb home)
    (0x20080000, 0x20200000),  # SHARED_SRAM (prior layout)
)


def _rtt_scan(jlink):
    """Brute-force SRAM scan for the RTT control block signature.

    Fallback used only when ELF symbol resolution fails (stale map file,
    missing build, or a different image flashed than the ELF on disk).
    Returns the control block address or None.
    """
    for base, size in RTT_SCAN_RANGES:
        addr = base
        while addr < base + size:
            try:
                chunk = bytes(jlink.memory_read(addr, 4096))
            except Exception:
                chunk = b""
            offset = chunk.find(RTT_SIGNATURE)
            if offset >= 0:
                return addr + offset
            addr += max(len(chunk), 4)
    return None


def rtt_cb_address(elf, jlink):
    """Resolve the RTT control block address for rtt_start().

    Strategy, in order:
      1. Resolve ``s_rtt_cb`` from the ELF symbol table (exact, build-matched).
      2. Verify the 16-byte "SEGGER RTT\0..." signature at that address by
         reading SRAM through the probe — trust the symbol only if the magic
         is present (a stale map file can resolve the right name at the wrong
         address, and the firmware may not have called SEGGER_RTT_Init yet).
      3. Fall back to a signature scan over RTT_SCAN_RANGES only if symbol
         resolution fails or the signature check does not pass.

    Raises RuntimeError when no control block can be located (e.g. the
    firmware is not running).
    """
    addr = None
    try:
        addr = symbol_address(elf, "s_rtt_cb")
    except (RuntimeError, FileNotFoundError):
        addr = None
    if addr is not None:
        try:
            signature = bytes(jlink.memory_read(addr, 16))
            if signature == RTT_SIGNATURE:
                return addr
        except Exception:
            pass
        # Symbol resolved but the signature is wrong — do not trust it.
    addr = _rtt_scan(jlink)
    if addr is None:
        raise RuntimeError("RTT control block not found in SRAM (is the firmware running?)")
    return addr


# ── Up-buffer RdOff sync (RTT unblock) ────────────────────────────────────
#
# The J-Link RTT client drains its OWN copy of the ring and never writes the
# device's aUp[0].RdOff back. With SEGGER_RTT_MODE_NO_BLOCK_SKIP the device
# therefore wedges forever once its ring fills: WrOff freezes, every write is
# silently dropped, and the console goes quiet (observed live: WrOff=16312,
# RdOff=0 for 8+ s while the device kept running). Mirroring RdOff = WrOff
# makes the device see free ring space again — this works with the shipped
# SKIP-mode image and keeps the TRIM-mode image sane.
#
# Offsets below are the FIRMWARE's SEGGER standard layout (src/segger_rtt.h,
# AAPCS32 — 4-byte pointers), verified with arm-none-eabi-gcc offsetof
# asserts and pinned in tests/test_rtt_unblock.c. aUp[0] starts at CB+0x18:
#   sName@+0x18(4) pBuffer@+0x1C(4) SizeOfBuffer@+0x20(u32)
#   WrOff@+0x24(u32) RdOff@+0x28(u32) Flags@+0x2C(u32)
# All three offsets are 32-bit — the J-Link polls them as u32, never u16.
RTT_UP0_SIZE_OFFSET = 0x20
RTT_UP0_WROFF_OFFSET = 0x24
RTT_UP0_RDOFF_OFFSET = 0x28


def rtt_sync_rd_off(wr_off, rd_off, size_of_buffer):
    """Decide the aUp[0].RdOff value to write back so the device's RTT write
    path never sees a full ring (SEGGER up-buffer unblock).

    Pure decision logic (no probe involved): returns the u32 value to store
    at aUp[0].RdOff, or None when the read control-block bytes are
    inconsistent (non-positive buffer size, or an offset outside
    [0, SizeOfBuffer)) — the caller must then leave the control block
    untouched so behavior degrades to the current one (never crash the
    streamer).
    """
    if size_of_buffer <= 0:
        return None
    if not 0 <= wr_off < size_of_buffer:
        return None
    if not 0 <= rd_off < size_of_buffer:
        return None
    return wr_off


def rtt_unblock_up0(jlink, cb_addr):
    """Sync aUp[0].RdOff = aUp[0].WrOff through the probe so the device's
    RTT write path is never wedged by a full ring.

    Reads the CB fields at the verified SEGGER offsets and writes the RdOff
    mirror. Every probe call is guarded: a read/write failure or inconsistent
    bytes leaves the control block untouched and returns False (the caller
    keeps streaming exactly as before). Returns True when a sync write
    happened; False when nothing was written (already synced, inconsistent,
    or a probe failure).
    """
    try:
        size, wr, rd = jlink.memory_read32(cb_addr + RTT_UP0_SIZE_OFFSET, 3)
    except Exception:
        return False
    value = rtt_sync_rd_off(wr, rd, size)
    if value is None or value == rd:
        return False
    try:
        jlink.memory_write32(cb_addr + RTT_UP0_RDOFF_OFFSET, [value])
    except Exception:
        return False
    return True
