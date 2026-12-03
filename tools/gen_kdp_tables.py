#!/usr/bin/env python3
"""Regenerate every artifact derived from the KDP v2 opcode/length table.

The frozen wire table of docs/KDP_V2.md section 3.2 lives once, in
tools/kdp_table.py (opcodes, names, payload-length rules). This generator emits
the hand-written copies that used to drift:

  * src/kdp_protocol_table.inc            NOT one of them any more: the frozen
                                          wire table is the pinned kin-engines
                                          one, and tools/check_generated.py
                                          derives that file from the pin (see
                                          docs/PINS.md). This generator no
                                          longer owns a table of opcodes; it
                                          only emits the aliases and copies
                                          that name them.
  * src/kdp_protocol.h                    wrapper: #include of the table
  * desktop/kdp_v2_decoder.h              desktop KDP_V2_* aliases over the
                                          generated table
  * ios/KDPKit/Sources/KDPKit/KDPProtocol.swift
                                          KDPOpcode enum + KDPProtocolLength

src/kin_catalog_format.h used to be a fifth target (the KINCAT constants block,
generated from tools/catalog_format.py). Both files are deleted with the KINCAT
dialect, so this generator emits no catalog artifact and imports no
catalog format: the catalogue wire this repository reads is pica v2, frozen in
kin-engines/pica/docs/FORMAT_V2.md and consumed by src/catalog_mount.c.

Run from the repo root:

    python3 tools/gen_kdp_tables.py

Idempotent: every target carries a marker-delimited GENERATED region (or is
entirely generated), and regeneration replaces exactly that region, so
running this on a clean checkout produces a zero diff. The idempotency is
pinned by tests/test_arachnid.py (KdpTableGeneratorTests).
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]

import kdp_table  # noqa: E402

# ---------------------------------------------------------------------------
# Targets and marker pairs.
# ---------------------------------------------------------------------------
KDP_PROTOCOL_H = ROOT / "src" / "kdp_protocol.h"
DESKTOP_DECODER_H = ROOT / "desktop" / "kdp_v2_decoder.h"
SWIFT_FILE = ROOT / "ios" / "KDPKit" / "Sources" / "KDPKit" / "KDPProtocol.swift"

# src/kdp_protocol.h's include site carries its own marker text: the region it
# wraps is the #include of the pin-derived table, which this generator does not
# emit (tools/check_generated.py owns src/kdp_protocol_table.inc). The text here
# is the text that is in the file, so regeneration is a fixed point instead of a
# RuntimeError.
KDP_C_BEGIN = "/* >>> GENERATED from the kin-engines op table - do not edit by hand. */"
KDP_C_END = "/* <<< END GENERATED */"
DESKTOP_C_BEGIN = "/* >>> GENERATED from tools/kdp_table.py — do not edit by hand. */"
DESKTOP_C_END = "/* <<< END GENERATED (tools/kdp_table.py) */"
SWIFT_BEGIN = "// >>> GENERATED from tools/kdp_table.py — do not edit by hand."
SWIFT_END = "// <<< END GENERATED (tools/kdp_table.py)"

_GENERATED_NOTE = "GENERATED from tools/kdp_table.py — do not edit by hand."


def _emit_kdp_include_block() -> str:
    return (
        "\n".join(
            [
                KDP_C_BEGIN,
                "/*",
                " * The v2 opcode enum (kdp_opcode_t) and the payload-length walk",
                " * (kdp_op_payload_length()) come from the pinned kin-engines op",
                " * table, and that file is GENERATED from tools/check_generated.py -",
                " * not from this one. Regenerate it with:",
                " *",
                " *     python3 tools/check_generated.py --write",
                " *",
                " * This include site is emitted by tools/gen_kdp_tables.py:",
                " */",
                '#include "kdp_protocol_table.inc"',
                KDP_C_END,
            ]
        )
        + "\n"
    )


# ---------------------------------------------------------------------------
# Opcodes tools/kdp_table.py still carries that KDP v4 retired.
#
# tools/kdp_table.py is frozen at the v2 wire (it also drives the iOS Swift enum,
# which this template's v4 port does not touch). The pinned v4 table no longer
# declares these five names, so emitting a KDP_V2_OP_* alias for them would
# point at an enum member that does not exist - and re-pointing the alias at the
# successor would make a v2 byte mean a v4 op. They are filtered out of the
# generated desktop block instead, each with the row that replaced it. The
# numbers stay unallocated: a frame carrying one is refused as MALFORMED by the
# generated walk, never re-meant.
RETIRED_IN_V4 = {
    "TEXT": "KDP_OP_TEXT_RUN (0xCC)",
    "BLIT": "KDP_OP_IMAGE (0xCA)",
}
# The other two retired core numbers, 0x51 (pen rect) and 0x52 (pen disc), have
# no row in tools/kdp_table.py at all, so there is nothing to filter for them; the
# survivors named in the pin are FILL_RECT (0x02) and CIRCLE (0x04).


def _emit_desktop_block() -> str:
    # The desktop namespace keeps its historical KDP_V2_* spellings; the target
    # enum name is always the pin's own (no KDP_OP_* aliases exist any more).
    pinned_name = {"RECT": "FILL_RECT", "RECT_ROUND": "ROUND_RECT"}
    aliases = []
    retired = []
    for name, opcode, _rule, _layout in kdp_table.CORE_OPS:
        if name in RETIRED_IN_V4:
            retired.append((name, opcode, RETIRED_IN_V4[name]))
            continue
        aliases.append(f"#define KDP_V2_OP_{name} KDP_OP_{pinned_name.get(name, name)}")
    retired_note = [
        " *",
        " * v4 retired these rows, so no alias is emitted for them:",
        *[f" *   {name} 0x{opcode:02X} -> {survivor}" for name, opcode, survivor in retired],
        " * Their numbers stay unallocated; the generated walk refuses them by name.",
    ]
    aliases.append("#define KDP_V2_OP_EXTENSION_FIRST KDP_OP_EXTENSION_FIRST")
    body = [
        DESKTOP_C_BEGIN,
        "/*",
        f" * {_GENERATED_NOTE}",
        " *",
        " * The desktop decoder uses the generated v2 table (src/kdp_protocol_table.inc)",
        " * under its historical KDP_V2_* spellings. The walk is the generated",
        " * kdp_op_payload_length_dialect(), so it takes the frame header's flags byte:",
        " * a flag-clear frame CLOSES the 0xC0-0xFF range (a known extension takes its",
        " * table payload bytes, an unknown one is refused), while a flagged frame",
        " * carries a generated u8 length per extension. Assuming the flagged shape for",
        " * every extension is what mis-steps an IMAGE row, whose first payload byte is",
        " * the low byte of `res`, not a length. Regenerate with:",
        " *",
        " *     python3 tools/gen_kdp_tables.py",
        *retired_note,
        " */",
        '#include "../src/kdp_protocol_table.inc"',
        "",
        "typedef kdp_opcode_t kdp_v2_opcode_t;",
        *aliases,
        "",
        "static inline bool kdp_v2_op_payload_length(uint8_t opcode, const uint8_t *payload,",
        "                                            size_t available, uint8_t flags,",
        "                                            size_t *out_length) {",
        "    return kdp_op_payload_length_dialect(opcode, payload, available, flags, out_length);",
        "}",
        DESKTOP_C_END,
    ]
    return "\n".join(body) + "\n"


# ---------------------------------------------------------------------------
# Swift helpers.
# ---------------------------------------------------------------------------
def _swift_case(name: str) -> str:
    parts = [part.lower() for part in name.split("_")]
    return parts[0] + "".join(part.capitalize() for part in parts[1:])


def _emit_swift_block() -> str:
    lines = [
        SWIFT_BEGIN,
        f"// {_GENERATED_NOTE}",
        "// Regenerate with: python3 tools/gen_kdp_tables.py",
        "//",
        "// KDP v2 opcode enum + frozen core length table, generated from",
        "// tools/kdp_table.py. Raw values mirror the `kdp_opcode_t` enum in",
        "// src/kdp_protocol_table.inc exactly.",
        "/// Opcodes. Raw values mirror the `kdp_opcode_t` enum exactly.",
        "public enum KDPOpcode: UInt8, Equatable, CaseIterable, Sendable {",
    ]
    sections = [
        ("core drawing", 0x00, 0x3F),
        ("render state", 0x40, 0x7F),
        ("resource streaming", 0x80, 0xBF),
    ]
    for title, lo, hi in sections:
        rows = [row for row in kdp_table.CORE_OPS if lo <= row[1] <= hi]
        if not rows:
            continue
        lines.append(f"    // --- {title}, 0x{lo:02X}-0x{hi:02X} ---")
        for name, opcode, _rule, _layout in rows:
            lines.append(f"    case {_swift_case(name)} = 0x{opcode:02X}")
        lines.append("")
    lines.append("    // --- extension range, 0xC0-0xFF ---")
    lines.append("    // Pinned by the firmware (KDP_V2.md sections 3.4/3.5); the length")
    lines.append("    // walk skips them blind via their explicit u8 length byte.")
    for name, opcode, _layout in kdp_table.EXTENSION_OPS:
        lines.append(f"    case {_swift_case(name)} = 0x{opcode:02X}")
    lines.append("")
    lines.append("    /// True for the extension range 0xC0-0xFF.")
    lines.append("    public var isExtension: Bool { rawValue >= KDPProtocol.extensionFirst }")
    lines.append("}")
    lines.append("")
    lines.append("/// The frozen core length table, as `kdp_op_payload_length()`.")
    lines.append("///")
    lines.append("/// - Parameters:")
    lines.append("///   - opcode: the opcode byte.")
    lines.append("///   - payload: the bytes that follow the opcode (`available` in the C port).")
    lines.append("/// - Returns: the payload length in bytes, or `nil` when the opcode is unknown")
    lines.append("///   (outside the frozen table) or when `payload` is too short to determine the")
    lines.append("///   length of a variable-length opcode.")
    lines.append("public enum KDPProtocolLength {")
    lines.append("    public static func length(for opcode: UInt8, payload: [UInt8]) -> Int? {")
    lines.append("        let available = payload.count")
    lines.append("")
    lines.append("        // Extension opcodes report the length stored in their first payload")
    lines.append("        // byte, plus that byte itself.")
    lines.append("        if opcode >= KDPProtocol.extensionFirst {")
    lines.append("            guard available >= 1 else { return nil }")
    lines.append("            return Int(payload[0]) + 1")
    lines.append("        }")
    lines.append("")
    lines.append("        switch opcode {")
    groups: dict[int, list[str]] = {}
    for name, _opcode, rule, _layout in kdp_table.CORE_OPS:
        if isinstance(rule, int):
            groups.setdefault(rule, []).append(f"KDPOpcode.{_swift_case(name)}.rawValue")
    for length in sorted(groups):
        lines.append(f"        case {', '.join(groups[length])}:")
        lines.append(f"            return {length}")
    for name, _opcode, rule, _layout in kdp_table.CORE_OPS:
        if isinstance(rule, int):
            continue
        needed, _length_fn = kdp_table._LEN_RULES[rule]
        lines.append(f"        case KDPOpcode.{_swift_case(name)}.rawValue:")
        lines.append(f"            guard available >= {needed} else {{ return nil }}")
        if rule == kdp_table.LEN_TEXT:
            lines.append("            return 9 + Int(payload[8])")
        elif rule == kdp_table.LEN_GRADIENT_LINEAR:
            lines.append("            return 10 + 3 * Int(payload[8])")
        elif rule == kdp_table.LEN_GRADIENT_RADIAL:
            lines.append("            return 8 + 3 * Int(payload[6])")
        elif rule == kdp_table.LEN_RES_CHUNK:
            lines.append("            return 8 + Int(payload[6]) + (Int(payload[7]) << 8)")
        elif rule == kdp_table.LEN_FONT_FACE:
            lines.append("            return 6 + Int(payload[5])")
        else:  # pragma: no cover
            raise AssertionError(f"unhandled length rule {rule!r}")
    lines.append("        default:")
    lines.append("            return nil")
    lines.append("        }")
    lines.append("    }")
    lines.append("}")
    lines.append(SWIFT_END)
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# String patch helpers.
# ---------------------------------------------------------------------------
SWIFT_TRANSPORT_PREFIXES = {
    "    public static let version: UInt8 = ": str(kdp_table.PROTOCOL_VERSION),
    "    public static let chunkHeaderSize: Int = ": str(kdp_table.CHUNK_HEADER_SIZE),
}


def _patch_swift_transport(text: str) -> str:
    """Single-source the Swift transport constants (KDPProtocol.version /
    chunkHeaderSize) with the table.

    Unlike the opcode block these live in the handwritten `KDPProtocol` enum
    (outside the marker region), so they are patched by exact line prefix. The
    v2 bump is a fixed point: regenerating emits the same values. This closes
    F-01, where the kit carried a v2 opcode table against a v1 4-byte header.
    """
    out = []
    for line in text.splitlines(keepends=True):
        for prefix, value in SWIFT_TRANSPORT_PREFIXES.items():
            # Prefix carries the file's exact indent; a re-indent of the Swift
            # file fails this loudly (and the idempotency test catches it).
            if line.startswith(prefix):
                line = f"{prefix}{value}\n"
                break
        out.append(line)
    return "".join(out)


# ---------------------------------------------------------------------------
# Whole-file assembly.
# ---------------------------------------------------------------------------
def _patch(path: pathlib.Path, begin: str, end: str, block: str) -> str:
    """Replace the marker-delimited generated region of `path` with `block`.

    `block` must start with the BEGIN marker line and end with the END marker
    line (plus its newline); the region matched is the BEGIN line through the
    END line's newline, so regeneration is a fixed point and never grows or
    shrinks surrounding blank lines.
    """
    text = path.read_text(encoding="utf-8")
    pattern = re.compile(
        r"(?m)^" + re.escape(begin) + r".*?^" + re.escape(end) + r"[ \t]*\r?\n",
        re.DOTALL,
    )
    if not pattern.search(text):
        raise RuntimeError(
            f"{path.relative_to(ROOT)}: GENERATED marker region {begin!r} .. {end!r} "
            "not found; cannot regenerate"
        )
    return pattern.sub(block, text, count=1)


def generate_all() -> dict[pathlib.Path, str]:
    """{path: full desired contents} for every generated artifact.

    Patching targets are read from disk and their marker-delimited GENERATED
    region is replaced; the .inc is written whole. On a clean checkout the
    result equals the checked-in files byte-for-byte (idempotent), which is
    what tests/test_arachnid.py pins.
    """
    contents: dict[pathlib.Path, str] = {}
    contents[KDP_PROTOCOL_H] = _patch(
        KDP_PROTOCOL_H, KDP_C_BEGIN, KDP_C_END, _emit_kdp_include_block()
    )
    contents[DESKTOP_DECODER_H] = _patch(
        DESKTOP_DECODER_H, DESKTOP_C_BEGIN, DESKTOP_C_END, _emit_desktop_block()
    )
    contents[SWIFT_FILE] = _patch(SWIFT_FILE, SWIFT_BEGIN, SWIFT_END, _emit_swift_block())
    contents[SWIFT_FILE] = _patch_swift_transport(contents[SWIFT_FILE])
    return contents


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
        print("kdp tables: all generated artifacts up to date")
        return 0
    for path in changed:
        print(f"regenerated {path.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
