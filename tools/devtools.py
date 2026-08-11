#!/usr/bin/env python3
"""Shared developer-tool discovery helpers."""

import glob
import hashlib
import json
import os
import pathlib
import shutil
import subprocess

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
    patterns.extend(
        (
            "/Applications/SEGGER/JLink_V962/libjlinkarm.*.dylib",
            "/opt/SEGGER/JLink_V962*/libjlinkarm.so*",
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
