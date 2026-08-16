#!/usr/bin/env python3
"""Regenerate every artifact derived from the BLE device identity table.

The advertised device names and the KDP / Device Information UUIDs live once,
in tools/ble_ids.py (docs/AUDIT_ARCH_DRAFT.md findings F-06/F-07). This
generator emits the hand-written copies that used to drift:

  * src/ble_ids.h                                     C macros: device names,
                                                      canonical UUID strings,
                                                      ns_ble_char2uuid() hex
                                                      form and the 16-byte
                                                      little-endian wire bytes
                                                      (#included by the Cordio
                                                      peripheral, the miniBLE
                                                      host header and the
                                                      desktop mirror)
  * ios/KDPKit/Sources/KDPKit/KDPDeviceIdentity.swift KDPDeviceIdentity enum:
                                                      names + canonical UUID
                                                      strings + LE byte arrays

Run from the repo root:

    python3 tools/gen_ble_ids.py

Idempotent: every target is entirely generated and carries a GENERATED
marker, so running this on a clean checkout produces a zero diff. The
idempotency is pinned by tests/test_arachnid.py (BleIdsGeneratorTests, the
KdpTableGeneratorTests pattern).
"""

from __future__ import annotations

import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]

import ble_ids  # noqa: E402  (same tools/ dir when run as a script)

# ---------------------------------------------------------------------------
# Targets and markers.
# ---------------------------------------------------------------------------
BLE_IDS_H = ROOT / "src" / "ble_ids.h"
SWIFT_FILE = ROOT / "ios" / "KDPKit" / "Sources" / "KDPKit" / "KDPDeviceIdentity.swift"

C_BEGIN = "/* >>> GENERATED from tools/ble_ids.py — do not edit by hand. */"
C_END = "/* <<< END GENERATED (tools/ble_ids.py) */"
SWIFT_BEGIN = "// >>> GENERATED from tools/ble_ids.py — do not edit by hand."
SWIFT_END = "// <<< END GENERATED (tools/ble_ids.py)"

_GENERATED_NOTE = "GENERATED from tools/ble_ids.py — do not edit by hand."


# ---------------------------------------------------------------------------
# C helpers.
# ---------------------------------------------------------------------------
def _c_bytes(bytes_le: bytes) -> str:
    return "{" + ", ".join(f"0x{b:02X}" for b in bytes_le) + "}"


def _c_bytes_define(macro: str, bytes_le: bytes) -> str:
    """A #define whose initializer may need clang-format's backslash wrap.

    When the macro name + initializer fit in the 100-column limit it stays on
    one line; otherwise the name is padded to column 99 and the initializer
    continues on an indented line (exactly what clang-format emits, so the
    generated header stays format-clean and regeneration is a fixed point).
    """
    head = f"#define {macro} "
    tail = _c_bytes(bytes_le)
    if len(head) + len(tail) <= 99:
        return head + tail
    return head.ljust(99) + "\\\n    " + tail


def _emit_c_header() -> str:
    """src/ble_ids.h — pure-macro identity header (no includes, no types)."""
    body = [
        "/* SPDX-License-Identifier: BSD-3-Clause */",
        C_BEGIN,
        "/*",
        f" * {_GENERATED_NOTE}",
        " *",
        " * The BLE device identity constants (advertised local names + the KDP /",
        " * Device Information UUIDs) previously hand-mirrored across the firmware,",
        " * host tools, desktop mirror and iOS client (docs/AUDIT_ARCH_DRAFT.md",
        " * findings F-06/F-07). Everything below is derived from the single table",
        " * in tools/ble_ids.py; the 16-byte wire arrays are the little-endian",
        " * byte-reverse of the canonical strings (BT Core Spec Vol 3 Part C",
        " * §11.1), matching ns_ble_char2uuid() and the gatt_mini.c serialisation.",
        " *",
        " * Regenerate with:",
        " *",
        " *     python3 tools/gen_ble_ids.py",
        " */",
        "#ifndef AP510_BLE_IDS_H",
        "#define AP510_BLE_IDS_H",
        "",
        "/*",
        " * Advertised local names (scan response). The firmware advertises",
        " * AP510_BLE_DEVICE_NAME; AP510_BLE_DEVICE_NAME_ALT is the historical",
        " * alternate the iOS client and older tools still match against.",
        " */",
        f'#define AP510_BLE_DEVICE_NAME "{ble_ids.DEVICE_NAME}"',
        f'#define AP510_BLE_DEVICE_NAME_ALT "{ble_ids.DEVICE_NAME_ALT}"',
        "",
    ]
    for name, canonical, prose in ble_ids.UUID_TABLE:
        body.append(f"/* {prose} — {canonical}. */")
        body.append(f'#define {ble_ids.C_MACRO_PREFIX}STR_{name} "{canonical}"')
        body.append(f'#define {ble_ids.C_MACRO_PREFIX}HEX_{name} "{ble_ids.uuid_hex(canonical)}"')
        body.append(
            _c_bytes_define(
                f"{ble_ids.C_MACRO_PREFIX}BYTES_{name}", ble_ids.uuid_bytes_le(canonical)
            )
        )
        body.append("")
    body.append(C_END)
    body.append("#endif")
    return "\n".join(body) + "\n"


# ---------------------------------------------------------------------------
# Swift helpers.
# ---------------------------------------------------------------------------
def _swift_member(name: str) -> str:
    parts = [part.lower() for part in name.split("_")]
    return parts[0] + "".join(part.capitalize() for part in parts[1:])


def _swift_bytes(bytes_le: bytes) -> str:
    return "[" + ", ".join(f"0x{b:02X}" for b in bytes_le) + "]"


def _emit_swift() -> str:
    """ios/KDPKit KDPDeviceIdentity.swift — pure-Swift identity constants."""
    members: list[str] = []
    for name, canonical, prose in ble_ids.UUID_TABLE:
        member = _swift_member(name)
        members.append(f"    /// {prose} — {canonical}.")
        members.append(f'    public static let {member}UUIDString = "{canonical}"')
    members.append("")
    for name, canonical, _prose in ble_ids.UUID_TABLE:
        member = _swift_member(name)
        members.append(
            f"    /// 16-byte little-endian wire order of {member}UUIDString "
            f"(what the firmware advertises)."
        )
        members.append(
            f"    public static let {member}UUIDBytes: [UInt8] = "
            f"{_swift_bytes(ble_ids.uuid_bytes_le(canonical))}"
        )
    body = [
        "//",
        "// KDPDeviceIdentity.swift — BLE device identity constants for KIN clients.",
        "//",
        SWIFT_BEGIN,
        f"// {_GENERATED_NOTE}",
        "// Regenerate with: python3 tools/gen_ble_ids.py",
        "//",
        "// The advertised device names and the KDP / Device Information UUIDs are",
        "// the single-source tools/ble_ids.py table, emitted byte-for-byte (the",
        "// 16-byte arrays are the little-endian wire order). KINView's scan filter",
        "// accepts every name in deviceNames — the firmware advertises",
        '// "KIN Media", never the historical "AP510DL-BLE" alternate.',
        "//",
        "// This file imports nothing beyond Foundation and stays pure Swift.",
        "",
        "import Foundation",
        "",
        "/// BLE device identity constants for the KIN peripheral.",
        "public enum KDPDeviceIdentity {",
        "    /// Primary advertised local name (both the Cordio and miniBLE hosts).",
        f'    public static let deviceName = "{ble_ids.DEVICE_NAME}"',
        "",
        "    /// Historical alternate name, kept for scan compatibility.",
        f'    public static let deviceNameAlternate = "{ble_ids.DEVICE_NAME_ALT}"',
        "",
        "    /// Every name the firmware may advertise; scan filters match this set.",
        f"    public static let deviceNames: Set<String> = "
        f'["{ble_ids.DEVICE_NAME}", "{ble_ids.DEVICE_NAME_ALT}"]',
        "",
        "    // MARK: - UUIDs (canonical strings)",
        *members,
        SWIFT_END,
        "}",
    ]
    return "\n".join(body) + "\n"


# ---------------------------------------------------------------------------
# Whole-file assembly.
# ---------------------------------------------------------------------------
def generate_all() -> dict[pathlib.Path, str]:
    """{path: full desired contents} for every generated artifact.

    Both targets are written whole (like src/kdp_protocol_table.inc), so
    regeneration is a fixed point and never grows or shrinks surrounding
    content — which is what tests/test_arachnid.py pins.
    """
    return {
        BLE_IDS_H: _emit_c_header(),
        SWIFT_FILE: _emit_swift(),
    }


def write_all(dry_run: bool = False) -> list[pathlib.Path]:
    """Write every generated artifact that differs from disk.

    Returns the list of files that would change (changed files when not a
    dry run). A clean checkout regenerates nothing.
    """
    changed: list[pathlib.Path] = []
    for path, content in generate_all().items():
        if path.exists() and path.read_text(encoding="utf-8") == content:
            continue
        if dry_run:
            changed.append(path)
            continue
        path.write_text(content, encoding="utf-8")
        changed.append(path)
    return changed


def main() -> int:
    changed = write_all(dry_run="--dry-run" in sys.argv)
    if "--dry-run" in sys.argv:
        for path in changed:
            print(f"would regenerate {path.relative_to(ROOT)}")
        return 0 if not changed else 1
    if not changed:
        print("ble ids: all generated artifacts up to date")
        return 0
    for path in changed:
        print(f"regenerated {path.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
