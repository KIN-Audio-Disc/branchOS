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

This generator ALSO emitted the iOS client's KDPOpcode enum +
KDPProtocolLength (a Swift third target) until the ios/ tree was deleted in E6.
iOS is not being ported: KIN multiplies its display through KIN-CONNECT, so
there is no Swift client to keep in lockstep and no generator writes into a
directory that no longer exists.

src/kin_catalog_format.h used to be a fourth target (the KINCAT constants block,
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

# src/kdp_protocol.h's include site carries its own marker text: the region it
# wraps is the #include of the pin-derived table, which this generator does not
# emit (tools/check_generated.py owns src/kdp_protocol_table.inc). The text here
# is the text that is in the file, so regeneration is a fixed point instead of a
# RuntimeError.
KDP_C_BEGIN = "/* >>> GENERATED from the kin-engines op table - do not edit by hand. */"
KDP_C_END = "/* <<< END GENERATED */"
DESKTOP_C_BEGIN = "/* >>> GENERATED from tools/kdp_table.py — do not edit by hand. */"
DESKTOP_C_END = "/* <<< END GENERATED (tools/kdp_table.py) */"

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
# tools/kdp_table.py is frozen at the v2 wire (it also drove the iOS Swift enum
# that went with ios/ in E6). The pinned v4 table no longer declares these five
# names, so emitting a KDP_V2_OP_* alias for them would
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
# String patch helpers.
# ---------------------------------------------------------------------------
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
