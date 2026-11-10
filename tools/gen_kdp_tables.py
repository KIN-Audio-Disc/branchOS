#!/usr/bin/env python3
"""Regenerate every artifact derived from the KDP v2 opcode/length table.

The frozen wire table of docs/KDP_V2.md section 3.2 lives once, in
tools/kdp_table.py (opcodes, names, payload-length rules), and the catalog
layout lives once, in tools/catalog_format.py. This generator emits the
hand-written copies that used to drift:

  * src/kdp_protocol_table.inc            C enum + kdp_op_payload_length()
                                          (#included by src/kdp_protocol.h)
  * src/kdp_protocol.h                    wrapper: #include of the table
  * desktop/kdp_v2_decoder.h              desktop KDP_V2_* aliases over the
                                          generated table
  * ios/KDPKit/Sources/KDPKit/KDPProtocol.swift
                                          KDPOpcode enum + KDPProtocolLength
  * src/kin_catalog_format.h              KINCAT constants block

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

import catalog_format  # noqa: E402  (same tools/ dir when run as a script)
import kdp_table  # noqa: E402

# ---------------------------------------------------------------------------
# Targets and marker pairs.
# ---------------------------------------------------------------------------
KDP_INC = ROOT / "src" / "kdp_protocol_table.inc"
KDP_PROTOCOL_H = ROOT / "src" / "kdp_protocol.h"
DESKTOP_DECODER_H = ROOT / "desktop" / "kdp_v2_decoder.h"
SWIFT_FILE = ROOT / "ios" / "KDPKit" / "Sources" / "KDPKit" / "KDPProtocol.swift"
KIN_CATALOG_H = ROOT / "src" / "kin_catalog_format.h"

KDP_C_BEGIN = "/* >>> GENERATED from tools/kdp_table.py — do not edit by hand. */"
KDP_C_END = "/* <<< END GENERATED (tools/kdp_table.py) */"
CAT_C_BEGIN = "/* >>> GENERATED from tools/catalog_format.py — do not edit by hand. */"
CAT_C_END = "/* <<< END GENERATED (tools/catalog_format.py) */"
SWIFT_BEGIN = "// >>> GENERATED from tools/kdp_table.py — do not edit by hand."
SWIFT_END = "// <<< END GENERATED (tools/kdp_table.py)"

_GENERATED_NOTE = "GENERATED from tools/kdp_table.py — do not edit by hand."

# ---------------------------------------------------------------------------
# C helpers.
# ---------------------------------------------------------------------------
_SECTIONS = (
    ("core drawing", 0x00, 0x3F),
    ("render state", 0x40, 0x7F),
    ("resource streaming", 0x80, 0xBF),
)


def _dash_line(title: str, lo: int, hi: int) -> str:
    head = f"    /* --- {title}, 0x{lo:02X}-0x{hi:02X} "
    fill = 100 - len(head) - 4
    return head + "-" * fill + " */"


def _emit_c_enum() -> list[str]:
    lines = ["typedef enum {"]
    for title, lo, hi in _SECTIONS:
        rows = [row for row in kdp_table.CORE_OPS if lo <= row[1] <= hi]
        if not rows:
            continue
        lines.append(_dash_line(title, lo, hi))
        for name, opcode, _length, layout in rows:
            prefix = f"    {kdp_table.C_ENUM_PREFIX}{name} = 0x{opcode:02X},"
            pad = max(1, 34 - len(prefix))
            lines.append(f"{prefix}{' ' * pad}/* {layout} */")
        lines.append("")
    # Extension range + the firmware-pinned extension ops.
    lines.append(_dash_line("extension", kdp_table.EXTENSION_FIRST, 0xFF))
    prefix = (
        f"    {kdp_table.C_ENUM_PREFIX}{kdp_table.C_EXTENSION_FIRST_NAME} = "
        f"0x{kdp_table.EXTENSION_FIRST:02X},"
    )
    pad = max(1, 34 - len(prefix))
    lines.append(f"{prefix}{' ' * pad}/* start of the length-prefixed extension range */")
    lines.append("")
    lines.append("    /*")
    lines.append("     * Input-channel extension ops (KDP_V2.md sections 3.4/3.5), pinned to")
    lines.append("     * match the clients. Both are extension-range ops, so the length walk")
    lines.append("     * skips them blind via their u8 length byte; the payload layouts below")
    lines.append("     * are for the input pipelines that emit/decode them.")
    lines.append("     */")
    for name, opcode, layout in kdp_table.EXTENSION_OPS:
        prefix = f"    {kdp_table.C_ENUM_PREFIX}{name} = 0x{opcode:02X},"
        pad = max(1, 34 - len(prefix))
        lines.append(f"{prefix}{' ' * pad}/* {layout} */")
    lines.append("} kdp_opcode_t;")
    return lines


_VAR_COMMENTS = {
    kdp_table.LEN_TEXT: "/* i16 x, i16 y, u8 font, u8 size, u16 colour, u8 len -> len at [8]"
    " (needs 9 bytes). */",
    kdp_table.LEN_GRADIENT_LINEAR: "/* i16 x0,y0,x1,y1 (8) + u8 n (1) + u8 reserved (1) + stops"
    " (3n), n at [8] (needs 9 bytes). */",
    kdp_table.LEN_GRADIENT_RADIAL: "/* i16 cx,cy (4) + u16 r (2) + u8 n (1) + u8 reserved (1) +"
    " stops (3n), n at [6] (needs 7 bytes). */",
    kdp_table.LEN_RES_CHUNK: "/* u16 res, u32 offset, u16 len -> len at [6..7] (needs 8 bytes). */",
    kdp_table.LEN_FONT_FACE: "/* u8 font, u8 flags, u16 weight, u8 fallback, u8 len -> len at [5]"
    " (needs 6 bytes). */",
}


def _emit_c_length_function() -> list[str]:
    lines = [
        "static inline bool kdp_op_payload_length(uint8_t opcode, const uint8_t *payload,",
        "                                         size_t available, size_t *out_length) {",
        "    size_t length;",
        "",
        "    if (out_length == NULL) {",
        "        return false;",
        "    }",
        "",
        "    /* Extension opcodes report the length stored in their first payload byte,",
        "     * plus that byte itself (1 + payload[0]). */",
        "    if (opcode >= (uint8_t)KDP_OP_EXTENSION_FIRST) {",
        "        if (payload == NULL || available < 1U) {",
        "            return false;",
        "        }",
        "        *out_length = (size_t)payload[0] + 1U;",
        "        return true;",
        "    }",
        "",
        "    switch (opcode) {",
    ]

    # Fixed-length groups, ascending length (deterministic generated order).
    groups: dict[int, list[tuple[str, str]]] = {}
    for name, _opcode, rule, layout in kdp_table.CORE_OPS:
        if isinstance(rule, int):
            groups.setdefault(rule, []).append((name, layout))
    for length in sorted(groups):
        for name, layout in groups[length]:
            lines.append(f"    case {kdp_table.C_ENUM_PREFIX}{name}: /* {layout} */")
        lines.append(f"        length = {length}U;")
        lines.append("        break;")
        lines.append("")

    # Variable-length ops, table order.
    for name, _opcode, rule, _layout in kdp_table.CORE_OPS:
        if isinstance(rule, int):
            continue
        needed, _length_fn = kdp_table._LEN_RULES[rule]
        lines.append(f"    case {kdp_table.C_ENUM_PREFIX}{name}:")
        lines.append(f"        {_VAR_COMMENTS[rule]}")
        lines.append(f"        if (payload == NULL || available < {needed}U) {{")
        lines.append("            return false;")
        lines.append("        }")
        if rule == kdp_table.LEN_RES_CHUNK:
            lines.append("        length = 8U + ((size_t)payload[6] | ((size_t)payload[7] << 8));")
        elif rule == kdp_table.LEN_TEXT:
            lines.append("        length = 9U + (size_t)payload[8];")
        elif rule == kdp_table.LEN_GRADIENT_LINEAR:
            lines.append("        length = 10U + 3U * (size_t)payload[8];")
        elif rule == kdp_table.LEN_GRADIENT_RADIAL:
            lines.append("        length = 8U + 3U * (size_t)payload[6];")
        elif rule == kdp_table.LEN_FONT_FACE:
            lines.append("        length = 6U + (size_t)payload[5];")
        else:  # pragma: no cover - guarded by the table definition
            raise AssertionError(f"unhandled length rule {rule!r}")
        lines.append("        break;")
        lines.append("")

    lines.extend(
        [
            "    default:",
            "        return false;",
            "    }",
            "",
            "    *out_length = length;",
            "    return true;",
            "}",
        ]
    )
    return lines


def _emit_c_inc() -> str:
    body = [
        "/* SPDX-License-Identifier: BSD-3-Clause */",
        "/*",
        f" * {_GENERATED_NOTE}",
        " *",
        " * The frozen KDP v2 opcode enum + payload-length walk, generated from",
        " * tools/kdp_table.py (docs/KDP_V2.md section 3.2). #included by",
        " * src/kdp_protocol.h (firmware wrapper) and by the desktop decoder",
        " * (desktop/kdp_v2_decoder.h). Core opcodes 0x00-0xBF have fixed, frozen",
        " * lengths; extension opcodes 0xC0-0xFF carry an explicit u8 length byte",
        " * so any decoder can step over them blind.",
        " *",
        " * Regenerate with:",
        " *",
        " *     python3 tools/gen_kdp_tables.py",
        " */",
        "#ifndef AP510_KDP_PROTOCOL_TABLE_INC",
        "#define AP510_KDP_PROTOCOL_TABLE_INC",
        "",
        "#include <stdbool.h>",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
    ]
    body += _emit_c_enum()
    body += [""]
    body += [
        "/*",
        " * Payload length of a core opcode, given the bytes that follow it.",
        " *",
        " * `payload` points just past the opcode byte and `available` is how many bytes",
        " * remain. Returns false when the opcode is unknown, or when `available` is too",
        " * small to determine the length of a variable-length opcode. Extension opcodes",
        " * (>= KDP_OP_EXTENSION_FIRST) report the length stored in their first payload",
        " * byte, plus that byte itself.",
        " */",
    ]
    body += _emit_c_length_function()
    body += ["", "#endif"]
    return "\n".join(body) + "\n"


def _emit_kdp_include_block() -> str:
    return (
        "\n".join(
            [
                KDP_C_BEGIN,
                "/*",
                f" * {_GENERATED_NOTE}",
                " *",
                " * The v2 opcode enum (kdp_opcode_t) and the payload-length walk",
                " * (kdp_op_payload_length()) are generated from tools/kdp_table.py.",
                " * Regenerate with:",
                " *",
                " *     python3 tools/gen_kdp_tables.py",
                " */",
                '#include "kdp_protocol_table.inc"',
                KDP_C_END,
            ]
        )
        + "\n"
    )


def _emit_desktop_block() -> str:
    aliases = []
    for name, _opcode, _rule, _layout in kdp_table.CORE_OPS:
        aliases.append(f"#define KDP_V2_OP_{name} KDP_OP_{name}")
    aliases.append("#define KDP_V2_OP_EXTENSION_FIRST KDP_OP_EXTENSION_FIRST")
    body = [
        KDP_C_BEGIN,
        "/*",
        f" * {_GENERATED_NOTE}",
        " *",
        " * The desktop decoder uses the generated v2 table (src/kdp_protocol_table.inc)",
        " * under its historical KDP_V2_* spellings; the length walk is the generated",
        " * kdp_op_payload_length(). Regenerate with:",
        " *",
        " *     python3 tools/gen_kdp_tables.py",
        " */",
        '#include "../src/kdp_protocol_table.inc"',
        "",
        "typedef kdp_opcode_t kdp_v2_opcode_t;",
        *aliases,
        "",
        "static inline bool kdp_v2_op_payload_length(uint8_t opcode, const uint8_t *payload,",
        "                                            size_t available, size_t *out_length) {",
        "    return kdp_op_payload_length(opcode, payload, available, out_length);",
        "}",
        KDP_C_END,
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
    contents[KDP_INC] = _emit_c_inc()
    contents[KDP_PROTOCOL_H] = _patch(
        KDP_PROTOCOL_H, KDP_C_BEGIN, KDP_C_END, _emit_kdp_include_block()
    )
    contents[DESKTOP_DECODER_H] = _patch(
        DESKTOP_DECODER_H, KDP_C_BEGIN, KDP_C_END, _emit_desktop_block()
    )
    contents[SWIFT_FILE] = _patch(SWIFT_FILE, SWIFT_BEGIN, SWIFT_END, _emit_swift_block())
    contents[SWIFT_FILE] = _patch_swift_transport(contents[SWIFT_FILE])
    contents[KIN_CATALOG_H] = _patch(
        KIN_CATALOG_H, CAT_C_BEGIN, CAT_C_END, catalog_format.emit_c_block()
    )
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
