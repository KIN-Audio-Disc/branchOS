#!/usr/bin/env python3
"""Regenerate the include/translation sites of the KDP wire table.

The wire table itself is not authored here. It is projected from the pinned
kin-engines `kdp/ops/ops.json` by tools/check_generated.py into
src/kdp_protocol_table.inc, which is the one authority for opcode values,
payload lengths and framing constants. This generator emits the two places in
this repository that expose that table to local callers:

  * src/kdp_protocol.h               the generated #include of the table
  * desktop/kdp_decoder.h            the desktop decoder's include + walk shim

There used to be a second, hand-maintained table (tools/kdp_table.py) and a
fixture encoder that consumed it; both are retired. The desktop namespace no
longer carries version-suffixed aliases: it spells the pin's own KDP_OP_*
names, so a wire rename lands in one place, the pin, instead of here.

Run from the repo root:

    python3 tools/gen_kdp_tables.py            # regenerate
    python3 tools/gen_kdp_tables.py --dry-run  # verify (0 = no drift)

Idempotency is pinned by tests/test_arachnid.py (KdpTableGeneratorTests);
the generated table bytes are pinned separately by tools/check_generated.py.
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]

KDP_PROTOCOL_H = ROOT / "src" / "kdp_protocol.h"
DESKTOP_DECODER_H = ROOT / "desktop" / "kdp_decoder.h"

# src/kdp_protocol.h's include site carries its own marker text: the region it
# wraps is the #include of the pin-derived table, which this generator does not
# emit (tools/check_generated.py owns src/kdp_protocol_table.inc). The text here
# is the text that is in the file, so regeneration is a fixed point instead of a
# RuntimeError.
KDP_C_BEGIN = "/* >>> GENERATED from the kin-engines op table - do not edit by hand. */"
KDP_C_END = "/* <<< END GENERATED */"
DESKTOP_C_BEGIN = "/* >>> GENERATED from tools/gen_kdp_tables.py — do not edit by hand. */"
DESKTOP_C_END = "/* <<< END GENERATED (tools/gen_kdp_tables.py) */"


def _emit_kdp_include_block() -> str:
    return (
        "\n".join(
            [
                KDP_C_BEGIN,
                "/*",
                " * The opcode enum (kdp_opcode_t) and the payload-length walk",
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


def _emit_desktop_block() -> str:
    return (
        "\n".join(
            [
                DESKTOP_C_BEGIN,
                "/*",
                " * GENERATED from tools/gen_kdp_tables.py — do not edit by hand.",
                " *",
                " * The desktop decoder walks the pin-derived table (src/kdp_protocol_table.inc)",
                " * with the KDP_OP_* names the pin itself defines: no version-suffixed aliases",
                " * remain. The walk is kdp_op_payload_length_dialect(), so it takes the frame",
                " * header's flags byte: a flag-clear frame CLOSES the 0xC0-0xFF range (a known",
                " * extension takes its table payload bytes, an unknown one is refused), while a",
                " * flagged frame carries a generated u8 length per extension. Assuming the",
                " * flagged shape for every extension is what mis-steps an IMAGE row, whose",
                " * first payload byte is the low byte of `res`, not a length. Regenerate with:",
                " *",
                " *     python3 tools/gen_kdp_tables.py",
                " */",
                '#include "../src/kdp_protocol_table.inc"',
                "",
                "static inline bool kdp_decode_op_payload_length(uint8_t opcode, "
                "const uint8_t *payload,",
                "                                                size_t available, uint8_t flags,",
                "                                                size_t *out_length) {",
                "    return kdp_op_payload_length_dialect(opcode, payload, available, "
                "flags, out_length);",
                "}",
                DESKTOP_C_END,
            ]
        )
        + "\n"
    )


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

    On a clean checkout the result equals the checked-in files byte-for-byte,
    which is what tests/test_arachnid.py pins.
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
    """Write every generated artifact that differs from disk."""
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
