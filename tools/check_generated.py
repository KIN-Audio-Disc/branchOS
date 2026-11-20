#!/usr/bin/env python3
"""Verify (or rewrite) every artefact this repository derives from its pins.

The pinned kin-engines tree (`third_party/kin-engines`, commit recorded in
`third_party/PINS.json`) OWNS the KDP v2 wire op table. This repository consumes
that table in three places and, before this gate existed, kept hand-made copies
of all three; they went stale against the pin without anything noticing. Each is
now derived, never edited:

  * src/kdp_protocol_table.inc
        The frozen opcode enum + the payload-length walk every decoder here
        walks a display list with. Derived from the pinned
        `gyrfalcon/ops/ops.json` (names, opcodes, wire fields, blob rules) and
        `gyrfalcon/ops/generated/ops_layout.inc` (the generated payload-layout
        rows), cross-checked against the `GFX_OP_*` opcodes in
        `gyrfalcon/ops/generated/ops_wire.h`.
  * platform/wasm/player_api.h
        The guest sketch ABI. The pinned `gyrfalcon/ops/generated/ops_abi.h`,
        copied verbatim, with this template's additions spliced in from the
        hand-written `platform/wasm/player_api.local.inc`.
  * src/generated/creative_wasm.inc
        The pinned creative AS module as C bytes, derived from
        assets/creative/leafos-creative.wasm and its pin JSON. The device flash
        and the host WAMR tests must instantiate the same 45,989 B.
  * tests/vectors/kdp_v2_core.hex, tests/vectors/kdp_v2_scene.hex
        The conformance vectors, copied verbatim from the pinned
        `gyrfalcon/ops/vectors/`, under a provenance header. A stale copy of
        one of these is exactly the bug this gate exists to catch: the repo
        shipped a v0.5.0 vector (87 payload bytes) against a pin whose vector
        is 114.

  python3 tools/check_generated.py            # verify; exit 1 on drift, by name
  python3 tools/check_generated.py --write    # regenerate from the pin
  python3 tools/check_generated.py --check    # explicit spelling of the default

Nothing here reads `src/` or `tools/` as an authority, and nothing here writes
under `third_party/`: the direction is pin -> this repository, always. A pin
bump therefore changes the derivation (the commit is in every provenance
header), and this gate stays red until `--write` re-derives the copies.

Dialect. The pin spells its opcodes `GFX_OP_*`; this repository's C sources
spell them `KDP_OP_*`. That is a rename, generated from the pin's own table
names, not a second table: `KDP_OP_CD_DISC` is `GFX_OP_CD_DISC` and nothing
else. Every name maps by identity, including `KDP_OP_FILL_RECT` and
`KDP_OP_ROUND_RECT`; there are no local aliases.

KDP v0.0.1 resolves the old extension-channel divergence in the PIN, not by
hand-editing a copy here. `kdp/ops/ops.json` now declares two walks: core
0x00-0xBF always takes its fixed payload length from the table, while header
flags bit 0 selects a self-describing walk for 0xC0+ (opcode, generated u8
payload length, payload). A known extension's declared length is checked
against the same table row; an unknown extension is skipped by that length.
`gyrfalcon/ops/*` is still a byte-identical compatibility mirror at this pin,
so the checked-in vectors below keep their gyrfalcon path and their bytes.
The generated table carries both walks: `kdp_op_payload_length_dialect()` takes
the header flags, and `kdp_frame_op_payload_length()` reads flags from the
pinned header byte. The legacy four-argument `kdp_op_payload_length()` keeps
the template's original flagged channel for callers that cannot change here;
`_check_local_table_agrees()` still pins the core range they share.
"""

import argparse
import hashlib
import json
import pathlib
import re
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
PINS_PATH = REPO_ROOT / "third_party" / "PINS.json"
PIN_NAME = "kin-engines"

# KDP v0.0.1 makes `kdp/ops` the authority. The gyrfalcon copies are a
# byte-identical mirror at the pinned commit, but reading the mirror would make
# this tool follow the shim instead of the engine that owns the wire.
OPS_JSON = "kdp/ops/ops.json"
OPS_LAYOUT = "kdp/ops/generated/ops_layout.inc"
OPS_WIRE = "kdp/ops/generated/ops_wire.h"
OPS_ABI = "kdp/ops/generated/ops_abi.h"

OPS_INC = REPO_ROOT / "src" / "kdp_protocol_table.inc"
PLAYER_API = REPO_ROOT / "platform" / "wasm" / "player_api.h"
PLAYER_API_ADDENDUM = REPO_ROOT / "platform" / "wasm" / "player_api.local.inc"
VECTORS = (
    REPO_ROOT / "tests" / "vectors" / "kdp_v2_core.hex",
    REPO_ROOT / "tests" / "vectors" / "kdp_v2_scene.hex",
)
# Where each committed vector comes from, inside the pinned kin-engines tree.
# The pinned creative AS module is template-owned INPUT, not a build output.
# Its pin JSON records the bytes, hash and exports; the generated C array below
# is derived from BOTH, so a swapped wasm or a stale pin fails this gate by name.
CREATIVE_DIR = REPO_ROOT / "assets" / "creative"
CREATIVE_WASM = CREATIVE_DIR / "leafos-creative.wasm"
CREATIVE_PIN = CREATIVE_DIR / "leafos-creative.pin.json"
CREATIVE_INC = REPO_ROOT / "src" / "generated" / "creative_wasm.inc"

VECTOR_SOURCES = {
    VECTORS[0]: "gyrfalcon/ops/vectors/kdp_v2_core.hex",
    VECTORS[1]: "gyrfalcon/ops/vectors/kdp_v2_scene.hex",
}

# The pin declares the same boundary in kdp/ops/generated/ops_wire.h
# (GFX_KDP_EXT_MIN_OPCODE); wire_constants() cross-checks it at every run.
EXTENSION_FIRST = 0xC0
EXTENSION_LAST = 0xFF

BLOB_NONE, BLOB_LEN8, BLOB_LEN16, BLOB_CONST = 0, 1, 2, 3


class PinUnusable(Exception):
    """The pinned inputs cannot produce the artefacts: report, never repair."""


class Row:
    """One pinned wire-op layout row (ops_layout.inc) joined to its ops.json row."""

    def __init__(self, name, ident, opcode, fixed, blob, unit, len_off, wire, range_name):
        self.name = name
        self.ident = ident
        self.opcode = opcode
        self.fixed = fixed
        self.blob = blob
        self.unit = unit
        self.len_off = len_off
        self.wire = wire
        self.range_name = range_name

    @property
    def enum_name(self):
        return f"KDP_OP_{self.name.upper()}"

    @property
    def is_extension(self):
        return self.opcode >= EXTENSION_FIRST

    @property
    def total_fixed(self):
        """Payload bytes before the blob (a CONST blob is not variable)."""
        return self.fixed + (self.unit if self.blob == BLOB_CONST else 0)

    @property
    def needed(self):
        """Bytes that must be available before the op's own length field is readable.

        That is the field's offset plus its width, which is the pre-existing
        contract of this repository's walk (and of the freestanding oracle twin
        in tests/test_kdp_v2_fixtures.c): an op whose length field cannot be read
        refuses rather than guesses.
        """
        if self.blob == BLOB_LEN8:
            return self.len_off + 1
        if self.blob == BLOB_LEN16:
            return self.len_off + 2
        return self.total_fixed

    @property
    def layout_comment(self):
        if not self.wire:
            return "no payload"
        return ", ".join(self.wire)


ROW_RE = re.compile(
    r"GFX_WIRE_ROW\(GFX_OP_(\w+), 0x([0-9A-Fa-f]{2})U, (\d+)U, (\d+)U, (\d+)U, "
    r'0x([0-9A-Fa-f]{2})U, "(\w+)"\)'
)
WIRE_DEFINE_RE = re.compile(r"#define\s+GFX_OP_(\w+)\s+0x([0-9A-Fa-f]+)U\s*$")
FIELD_BYTES = {"u8": 1, "i16": 2, "u16": 2, "u32": 4, "i32": 4}


def pin_identity():
    """(commit, vendoredAt) for kin-engines, straight from the pin manifest."""
    try:
        recorded = json.loads(PINS_PATH.read_text(encoding="utf-8"))["pins"][PIN_NAME]
    except (OSError, KeyError, ValueError) as error:
        raise PinUnusable(
            f"{PINS_PATH.relative_to(REPO_ROOT)}: cannot read the pin: {error}"
        ) from error
    return recorded["commit"], recorded["vendoredAt"]


def pin_text(relative):
    """Read one file out of the vendored kin-engines tree."""
    _, vendored = pin_identity()
    path = REPO_ROOT / vendored / relative
    try:
        return path.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{path.relative_to(REPO_ROOT)}: cannot read the pin: {error}") from error


def wire_constants():
    """Framing constants, read from the pinned KDP wire header, not guessed.

    `ops.json` is the table authority; `ops_wire.h` is generated from it and
    declares the flag bit and the extension boundary the decoder must use.
    Cross-checking both directions makes a hand-edit of either pinned artefact
    a named failure rather than a different wire contract.
    """
    header = pin_text(OPS_WIRE)
    macros = {
        "GFX_WIRE_VERSION": r"(\d+)U",
        "GFX_WIRE_HEADER_BYTES": r"(\d+)U",
        "GFX_WIRE_HDR_FLAGS": r"(\d+)U",
        "GFX_KDP_EXT_FLAG": r"0x([0-9A-Fa-f]+)U",
        "GFX_KDP_EXT_MIN_OPCODE": r"0x([0-9A-Fa-f]+)U",
    }
    values = {}
    for name, pattern in macros.items():
        match = re.search(rf"^#define\s+{name}\s+{pattern}\s*$", header, re.MULTILINE)
        if match is None:
            raise PinUnusable(f"{OPS_WIRE}: no #define for {name}")
        values[name] = int(match.group(1), 16 if pattern.startswith("0x") else 10)

    try:
        wire = json.loads(pin_text(OPS_JSON))["wire"]
    except (ValueError, KeyError) as error:
        raise PinUnusable(f"{OPS_JSON}: cannot read wire framing: {error}") from error
    if values["GFX_WIRE_VERSION"] != wire["version"]:
        raise PinUnusable(
            f"{OPS_WIRE}: wire version {values['GFX_WIRE_VERSION']} != "
            f"{OPS_JSON} version {wire['version']}"
        )
    if values["GFX_WIRE_HEADER_BYTES"] != wire["header_bytes"]:
        raise PinUnusable(
            f"{OPS_WIRE}: header {values['GFX_WIRE_HEADER_BYTES']} B != "
            f"{OPS_JSON} header {wire['header_bytes']} B"
        )
    try:
        flags_offset = wire["header"].index("u8 flags")
    except ValueError as error:
        raise PinUnusable(f"{OPS_JSON}: header has no flags byte") from error
    if values["GFX_WIRE_HDR_FLAGS"] != flags_offset:
        raise PinUnusable(
            f"{OPS_WIRE}: flags offset {values['GFX_WIRE_HDR_FLAGS']} != "
            f"{OPS_JSON} flags offset {flags_offset}"
        )
    if values["GFX_KDP_EXT_MIN_OPCODE"] != EXTENSION_FIRST:
        raise PinUnusable(
            f"{OPS_WIRE}: extension boundary "
            f"0x{values['GFX_KDP_EXT_MIN_OPCODE']:02X} != 0x{EXTENSION_FIRST:02X}"
        )
    return values


def rows():
    """Every pinned wire op, in the pin's own order, with ops.json's field list.

    The three inputs are cross-checked against each other: a layout row whose
    opcode disagrees with ops_wire.h, whose name disagrees with ops.json, or
    whose field list does not sum to its own fixed byte count is a defect in
    the PIN, not something this repository may quietly work around.
    """
    try:
        table = json.loads(pin_text(OPS_JSON))
    except ValueError as error:
        raise PinUnusable(f"{OPS_JSON}: not JSON: {error}") from error
    by_opcode = {}
    for op in table["ops"]:
        if op.get("wire") is None:
            continue
        by_opcode[op["opcode"]] = op

    defines = {}
    for line in pin_text(OPS_WIRE).splitlines():
        match = WIRE_DEFINE_RE.match(line.strip())
        if match:
            defines[match.group(1)] = int(match.group(2), 16)

    found = []
    for line in pin_text(OPS_LAYOUT).splitlines():
        match = ROW_RE.search(line)
        if not match:
            continue
        ident, opcode, fixed, blob, unit, len_off, name = match.groups()
        row = Row(
            name=name,
            ident=f"GFX_OP_{ident}",
            opcode=int(opcode, 16),
            fixed=int(fixed),
            blob=int(blob),
            unit=int(unit),
            len_off=int(len_off, 16),
            wire=by_opcode.get(int(opcode, 16), {}).get("wire", []),
            range_name=by_opcode.get(int(opcode, 16), {}).get("range"),
        )
        if defines.get(ident) != row.opcode:
            seen = f"0x{defines[ident]:02X}" if ident in defines else "absent"
            raise PinUnusable(
                f"{OPS_WIRE}: {row.ident} is {seen} "
                f"but {OPS_LAYOUT} lays it out at 0x{row.opcode:02X}"
            )
        source = by_opcode.get(row.opcode)
        if source is None:
            raise PinUnusable(f"{OPS_JSON}: no wire row for opcode 0x{row.opcode:02X}")
        if source["name"] != name:
            raise PinUnusable(
                f"{OPS_JSON}: opcode 0x{row.opcode:02X} is {source['name']!r} but "
                f"{OPS_LAYOUT} calls it {name!r}"
            )
        want_range = "extension" if row.is_extension else "core"
        if source.get("range") != want_range:
            raise PinUnusable(
                f"{OPS_JSON}: {name} declares range {source.get('range')!r}, "
                f"but opcode 0x{row.opcode:02X} is {want_range}"
            )
        fixed_sum = sum(FIELD_BYTES.get(spec.split()[0], 0) for spec in row.wire)
        if fixed_sum != row.fixed:
            raise PinUnusable(
                f"{OPS_JSON}: {name}: the wire fields sum to {fixed_sum} bytes but "
                f"{OPS_LAYOUT} declares {row.fixed} fixed bytes"
            )
        found.append(row)

    if not found:
        raise PinUnusable(f"{OPS_LAYOUT}: no GFX_WIRE_ROW rows found")
    unknown = sorted(set(defines.values()) - {row.opcode for row in found})
    if unknown:
        listed = ", ".join(f"0x{op:02X}" for op in unknown)
        raise PinUnusable(f"{OPS_WIRE}: opcode(s) {listed} have no layout row in {OPS_LAYOUT}")
    return found


def extension_rows(all_rows):
    """The pinned rows inside the extension range, in the pin's order."""
    return [row for row in all_rows if row.is_extension]


def payload_length(row, payload, available):
    """The pinned rule, as the generated C walk implements it.

    `payload` is the bytes after the opcode; `available` is how many of them are
    really there. Returns the payload length, or None when it is undeterminable
    (too few bytes to read the op's own length field) - the same refusal
    kdp_op_payload_length() reports as false.
    """
    if row.blob == BLOB_NONE:
        return row.fixed
    if row.blob == BLOB_CONST:
        return row.total_fixed
    if available < row.needed or len(payload) < row.needed:
        return None
    if row.blob == BLOB_LEN8:
        return row.fixed + row.unit * payload[row.len_off]
    if row.blob == BLOB_LEN16:
        count = payload[row.len_off] | (payload[row.len_off + 1] << 8)
        return row.fixed + row.unit * count
    raise PinUnusable(f"{row.name}: unknown blob kind {row.blob}")


# ---------------------------------------------------------------------------
# src/kdp_protocol_table.inc
# ---------------------------------------------------------------------------
SECTIONS = (
    ("core drawing", 0x00, 0x3F),
    ("render state", 0x40, 0x7F),
    ("resource streaming", 0x80, 0xBF),
    ("extension range", 0xC0, 0xFF),
)


def _dash_line(title, lo, hi):
    head = f"    /* --- {title}, 0x{lo:02X}-0x{hi:02X} "
    return head + "-" * (100 - len(head) - 4) + " */"


def _emit_enum(all_rows):
    lines = ["typedef enum {"]
    for title, lo, hi in SECTIONS:
        group = [row for row in all_rows if lo <= row.opcode <= hi]
        if not group:
            continue
        lines.append(_dash_line(title, lo, hi))
        if lo == EXTENSION_FIRST:
            entry = f"    KDP_OP_EXTENSION_FIRST = 0x{EXTENSION_FIRST:02X},"
            pad = max(1, 34 - len(entry))
            lines.append(f"{entry}{' ' * pad}/* range selected by header flags bit 0 */")
        for row in group:
            entry = f"    {row.enum_name} = 0x{row.opcode:02X},"
            pad = max(1, 34 - len(entry))
            lines.append(f"{entry}{' ' * pad}/* {row.layout_comment} */")
        lines.append("")
    lines.append("} kdp_opcode_t;")
    return lines


def _extension_length_expr(row):
    """C expression for a known extension's pinned payload byte count."""
    if row.blob == BLOB_NONE:
        return f"{row.fixed}U"
    if row.blob == BLOB_CONST:
        return f"{row.total_fixed}U"
    if row.blob == BLOB_LEN8:
        count = f"(size_t)payload[{row.len_off}]"
    else:
        count = f"((size_t)payload[{row.len_off}] | ((size_t)payload[{row.len_off + 1}] << 8))"
    if row.unit != 1:
        count = f"{row.unit}U * {count}"
    return f"{row.fixed}U + {count}"


def _emit_core_length_walk(all_rows):
    """The fixed 0x00-0xBF walk. Every case comes from a pinned layout row."""
    lines = [
        "/*",
        " * Payload length of a CORE opcode (0x00-0xBF), given the bytes after it.",
        " *",
        " * `payload` points just past the opcode byte and `available` is how many bytes",
        " * remain. Returns false when the opcode is unknown, or when `available` is too",
        " * small to determine the length of a variable-length opcode. Core payloads are",
        " * fixed by the pinned table in BOTH dialect walks, so their bytes are unchanged.",
        " */",
        "static inline bool kdp_op_payload_length_core(uint8_t opcode, const uint8_t *payload,",
        "                                              size_t available, size_t *out_length) {",
        "    size_t length;",
        "",
        "    if (out_length == NULL) {",
        "        return false;",
        "    }",
        "",
        "    switch (opcode) {",
    ]

    core = [row for row in all_rows if not row.is_extension]
    fixed_groups = {}
    for row in core:
        if row.blob in (BLOB_NONE, BLOB_CONST):
            fixed_groups.setdefault(row.total_fixed, []).append(row)
    for total in sorted(fixed_groups):
        for row in fixed_groups[total]:
            note = row.layout_comment
            if row.blob == BLOB_CONST:
                note = f"{note} ({row.unit} constant bytes)"
            lines.append(f"    case {row.enum_name}: /* {note} */")
        lines.append(f"        length = {total}U;")
        lines.append("        break;")
        lines.append("")

    for row in core:
        if row.blob in (BLOB_NONE, BLOB_CONST):
            continue
        lines.append(f"    case {row.enum_name}: /* {row.layout_comment} */")
        lines.append(
            f"        /* The length field at payload[{row.len_off}] must be readable:"
            f" {row.needed} byte(s) including it. */"
        )
        lines.append(f"        if (payload == NULL || available < {row.needed}U) {{")
        lines.append("            return false;")
        lines.append("        }")
        if row.blob == BLOB_LEN8:
            if row.unit == 1:
                lines.append(f"        length = {row.fixed}U + (size_t)payload[{row.len_off}];")
            else:
                lines.append(
                    f"        length = {row.fixed}U + {row.unit}U * (size_t)payload[{row.len_off}];"
                )
        else:
            lines.append(
                f"        length = {row.fixed}U + {row.unit}U * "
                f"((size_t)payload[{row.len_off}] | "
                f"((size_t)payload[{row.len_off + 1}] << 8));"
            )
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
            "",
        ]
    )
    return lines


def _emit_extension_helpers(extension):
    """Known-op recognition and table payload sizes for the 0xC0+ walk."""
    lines = [
        "/*",
        " * A KNOWN extension opcode is one the pinned table declares. The table's own",
        " * payload byte count is recomputed from its layout row below; the generated u8",
        " * length on the wire is checked against it, never trusted in its place.",
        " */",
        "static inline bool kdp_extension_is_known(uint8_t opcode) {",
        "    switch (opcode) {",
    ]
    for row in extension:
        lines.append(f"    case {row.enum_name}:")
    lines.extend(
        [
            "        break;",
            "    default:",
            "        return false;",
            "    }",
            "    return true;",
            "}",
            "",
            "/* Table payload bytes for a known extension. `payload` starts just after the",
            " * opcode (and, in the flagged walk, just after its generated length byte). */",
            "static inline bool kdp_extension_table_length(uint8_t opcode,",
            "                                              const uint8_t *payload,",
            "                                              size_t available, size_t *out_length) {",
            "    if (out_length == NULL) {",
            "        return false;",
            "    }",
            "",
            "    switch (opcode) {",
        ]
    )
    # Rows sharing an expression share one arm: consecutive identical arms are
    # a clang-tidy bugprone-branch-clone error, and one arm is a truer statement
    # of the table's single length rule for that group.
    groups = {}
    for row in extension:
        groups.setdefault(
            (row.blob != BLOB_NONE, row.needed, _extension_length_expr(row)), []
        ).append(row)
    for (_variable, needed, expression), group in groups.items():
        for row in group:
            lines.append(f"    case {row.enum_name}: /* {row.layout_comment} */")
        if _variable:
            lines.append(
                f"        /* The length field at payload[{group[0].len_off}] needs "
                f"{needed} byte(s). */"
            )
            lines.append(f"        if (payload == NULL || available < {needed}U) {{")
            lines.append("            return false;")
            lines.append("        }")
        lines.append(f"        *out_length = {expression};")
        lines.append("        return true;")
    lines.extend(
        [
            "    default:",
            "        return false;",
            "    }",
            "}",
            "",
        ]
    )
    return lines


def _emit_length_walk(all_rows, constants, extension):
    """Both KDP v0.0.1 walks, plus the legacy single-walk export."""
    version = constants["GFX_WIRE_VERSION"]
    header_bytes = constants["GFX_WIRE_HEADER_BYTES"]
    flags_offset = constants["GFX_WIRE_HDR_FLAGS"]
    flag = constants["GFX_KDP_EXT_FLAG"]
    lines = [
        "/*",
        " * KDP v0.0.1 framing, from the pinned kdp/ops/generated/ops_wire.h:",
        f" * wire version {version}, {header_bytes}-byte header, flags byte at offset",
        f" * {flags_offset}, bit 0 (0x{flag:02X}) selects the self-describing extension walk.",
        " * The header is outside the CRC; every payload byte, including any generated",
        " * extension length byte, is inside it. A flag-blind decoder refuses a flagged",
        " * frame by name rather than guessing which walk it carries.",
        " */",
        f"#define KDP_WIRE_VERSION {version}U",
        f"#define KDP_WIRE_HEADER_BYTES {header_bytes}U",
        f"#define KDP_WIRE_HDR_FLAGS {flags_offset}U",
        f"#define KDP_FLAG_EXTENSIONS 0x{flag:02X}U",
        "",
    ]
    lines += _emit_core_length_walk(all_rows)
    lines += _emit_extension_helpers(extension)
    lines.extend(
        [
            "/*",
            " * Legacy single-walk export, kept byte-for-byte for this template's existing",
            " * clients (desktop decoder, fixture dump, encoder tests). They emit and read the",
            " * flagged channel, so 0xC0+ still means opcode + u8 length + payload here.",
            " * New frame decoders must use kdp_op_payload_length_dialect() with the header",
            " * flags, or kdp_frame_op_payload_length() which reads the header for them.",
            " */",
            "static inline bool kdp_op_payload_length(uint8_t opcode, const uint8_t *payload,",
            "                                         size_t available, size_t *out_length) {",
            "    if (out_length == NULL) {",
            "        return false;",
            "    }",
            "",
            "    if (opcode >= (uint8_t)KDP_OP_EXTENSION_FIRST) {",
            "        if (payload == NULL || available < 1U) {",
            "            return false;",
            "        }",
            "        *out_length = (size_t)payload[0] + 1U;",
            "        return true;",
            "    }",
            "",
            "    return kdp_op_payload_length_core(opcode, payload, available, out_length);",
            "}",
            "",
            "/*",
            " * Flag-aware payload length. Core 0x00-0xBF is fixed in either dialect.",
            " * With flags bit 0 clear the extension range is CLOSED: a known op takes its",
            " * table payload bytes and an unknown op is refused. With the bit set an",
            " * extension carries a generated u8 length; a known op's declared length must",
            " * equal the table's payload bytes, while an unknown op is skipped by that",
            " * length. `payload` points just past the opcode byte in both cases.",
            " */",
            "static inline bool kdp_op_payload_length_dialect(uint8_t opcode,",
            "                                                 const uint8_t *payload,",
            "                                                 size_t available, uint8_t flags,",
            "                                                 size_t *out_length) {",
            "    if (out_length == NULL) {",
            "        return false;",
            "    }",
            "",
            "    if (opcode < (uint8_t)KDP_OP_EXTENSION_FIRST) {",
            "        return kdp_op_payload_length_core(opcode, payload, available, out_length);",
            "    }",
            "",
            "    if ((flags & (uint8_t)KDP_FLAG_EXTENSIONS) == 0U) {",
            "        return kdp_extension_table_length(opcode, payload, available, out_length);",
            "    }",
            "",
            "    if (payload == NULL || available < 1U) {",
            "        return false;",
            "    }",
            "    size_t declared = (size_t)payload[0];",
            "    if (available < 1U + declared) {",
            "        return false;",
            "    }",
            "    if (kdp_extension_is_known(opcode)) {",
            "        size_t expected = 0U;",
            "        if (!kdp_extension_table_length(opcode, payload + 1U, available - 1U,",
            "                                        &expected) || expected != declared) {",
            "            return false; /* table mismatch or unvalidatable known extension */",
            "        }",
            "    }",
            "    *out_length = 1U + declared; /* unknown extensions are skippable */",
            "    return true;",
            "}",
            "",
            "/* Convenience for a frame decoder holding the pinned 6-byte header: read the",
            " * frame's own flags byte instead of assuming every 0xC0+ op is length-prefixed.",
            " * `opcode_offset` indexes the opcode inside `frame`; END_FRAME is handled by",
            " * the caller as a core opcode with its two CRC bytes.",
            " */",
            "static inline bool kdp_frame_op_payload_length(const uint8_t *frame,",
            "                                               size_t frame_length,",
            "                                               size_t opcode_offset,",
            "                                               size_t *out_length) {",
            f"    if (frame == NULL || frame_length < {header_bytes}U ||",
            "        opcode_offset >= frame_length) {",
            "        return false;",
            "    }",
            "    return kdp_op_payload_length_dialect(frame[opcode_offset],",
            "                                         frame + opcode_offset + 1U,",
            "                                         frame_length - opcode_offset - 1U,",
            f"                                         frame[{flags_offset}U], out_length);",
            "}",
        ]
    )
    return lines


def derive_ops_inc():
    """src/kdp_protocol_table.inc, from the pin."""
    commit, vendored = pin_identity()
    all_rows = rows()
    constants = wire_constants()
    short = commit[:12]
    extension = extension_rows(all_rows)
    head = [
        "/* SPDX-License-Identifier: BSD-3-Clause */",
        "/* GENERATED from tools/check_generated.py - do not edit by hand.",
        " *",
        " * Provenance: the wire op surface below is derived from the vendored",
        f" * kin-engines tree {vendored}/, pinned commit",
        f" * {commit} (third_party/PINS.json), and from nothing",
        " * else. The two pinned inputs are",
        " *",
        f" *   {OPS_JSON}",
        f" *   {OPS_LAYOUT}",
        " *",
        " * cross-checked against the GFX_OP_* opcodes and framing constants in",
        f" * {OPS_WIRE}. Upstream generates that header from the",
        " * same ops.json, so this file is a projection of the pinned KDP authority,",
        " * never a second opinion about it.",
        " *",
        " * Regenerate with:",
        " *",
        " *     python3 tools/check_generated.py --write",
        " *",
        " * and verify with:",
        " *",
        " *     python3 tools/check_generated.py",
        " *",
        f" * Pin: {short} - {len(all_rows)} wire ops.",
        " *",
        " * The pinned table spells its opcodes GFX_OP_*; this repository spells them",
        " * KDP_OP_*. That is a rename of the pin's own names (KDP_OP_CD_DISC is",
        " * GFX_OP_CD_DISC and nothing else).",
        " * #included by src/kdp_protocol.h (firmware), desktop/kdp_v2_decoder.h",
        " * (desktop client) and tests/test_kdp_v2_fixtures.c (the conformance oracle).",
        " *",
        " * Core opcodes 0x00-0xBF keep their frozen lengths in both dialect walks.",
        " * KDP v0.0.1 declares the extension walk in the pin: header flags bit 0 makes",
        " * 0xC0+ ops carry a generated u8 payload length, checked against the table for",
        " * a known op and used to skip an unknown one. With the bit clear the extension",
        " * range is CLOSED. kdp_op_payload_length_dialect() implements both walks;",
        " * kdp_frame_op_payload_length() reads the flag from a 6-byte frame header.",
        " * The four-argument kdp_op_payload_length() is the legacy flagged-channel",
        " * wrapper this template's existing clients still call.",
        " */",
        "#ifndef AP510_KDP_PROTOCOL_TABLE_INC",
        "#define AP510_KDP_PROTOCOL_TABLE_INC",
        "",
        "#include <stdbool.h>",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
    ]
    body = _emit_enum(all_rows) + [""]
    if extension:
        body.append(
            "/* The pinned extension-range rows above are the table half of the"
            " flag-aware\n"
            " * walk below: their payload bytes are the lengths a flagged frame must"
            " declare. */"
        )
        body.append("")
    body += _emit_length_walk(all_rows, constants, extension)
    body += ["", "#endif"]
    return "\n".join(head + body) + "\n"


# ---------------------------------------------------------------------------
# platform/wasm/player_api.h
# ---------------------------------------------------------------------------
LOCAL_BEGIN = (
    "/* >>> LOCAL ADDITIONS - hand-written source:"
    " platform/wasm/player_api.local.inc.\n"
    " * Everything above this marker is the pinned kin-engines ops_abi.h verbatim. */"
)
LOCAL_END = "/* <<< END LOCAL ADDITIONS */"


def derive_player_api():
    """platform/wasm/player_api.h: the pinned ABI header plus this template's block."""
    commit, vendored = pin_identity()
    pinned = pin_text(OPS_ABI)
    try:
        addendum = PLAYER_API_ADDENDUM.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{PLAYER_API_ADDENDUM.relative_to(REPO_ROOT)}: {error}") from error
    marker = "#endif\n"
    split = pinned.rfind(marker)
    if split < 0:
        raise PinUnusable(f"{OPS_ABI}: no closing #endif to splice before")
    head = [
        "/* GENERATED from tools/check_generated.py - do not edit by hand.",
        " *",
        " * Provenance: everything outside the LOCAL ADDITIONS markers is the pinned",
        f" * kin-engines guest ABI header {OPS_ABI},",
        f" * copied verbatim from {vendored}/ at commit",
        f" * {commit} (third_party/PINS.json).",
        " *",
        " * The hand-written block inside the markers comes from",
        " * platform/wasm/player_api.local.inc: this template's additions to the",
        " * pinned ABI (the export macro and export docs the touch ring needs, and",
        " * player_circle, which the pin's abi.ops list does not publish). Add to THAT",
        " * file, never to this one.",
        " *",
        " * Regenerate with:",
        " *",
        " *     python3 tools/check_generated.py --write",
        " *",
        " * and verify with:",
        " *",
        " *     python3 tools/check_generated.py",
        " */",
    ]
    local = [LOCAL_BEGIN, addendum.rstrip("\n"), LOCAL_END, ""]
    return "\n".join(head) + "\n" + pinned[:split] + "\n".join(local) + "\n" + pinned[split:]


# ---------------------------------------------------------------------------
# tests/vectors/*.hex
# ---------------------------------------------------------------------------
def _hex_byte_count(text):
    """Wire bytes in a hex vector, counting only what a `#` comment leaves."""
    count = 0
    for line in text.splitlines():
        count += len(re.findall(r"[0-9A-Fa-f]{2}", line.split("#", 1)[0]))
    return count


def derive_vector(path):
    """One conformance vector: a provenance header plus the pinned file verbatim."""
    commit, vendored = pin_identity()
    relative = VECTOR_SOURCES[path]
    body = pin_text(relative)
    wire_bytes = _hex_byte_count(body)
    header = [
        "# GENERATED from tools/check_generated.py - do not edit by hand.",
        "#",
        f"# Provenance: {vendored}/{relative},",
        "# copied verbatim from kin-engines at commit",
        f"# {commit} (third_party/PINS.json). {wire_bytes} wire bytes:",
        "# the 6-byte frame header plus the op stream, END_FRAME's CRC-16 included.",
        "#",
        "# This repository's encoder reproduces this vector byte for byte",
        "# (tests/test_kdp_encoder.c), so a disagreement is a red test here rather",
        "# than a mismatched mirror in front of the owner.",
        "#",
        "# Regenerate: python3 tools/check_generated.py --write",
        "# Verify:     python3 tools/check_generated.py",
        "#",
    ]
    return "\n".join(header) + "\n" + body


# ---------------------------------------------------------------------------
# src/generated/creative_wasm.inc
# ---------------------------------------------------------------------------
def derive_creative_wasm():
    """Embed the pinned creative module as C bytes, verified against its pin.

    The device cannot open a file, and it must not fetch an unpinned sketch at
    boot: the same bytes the host tests instantiate are the bytes flashed in
    the image. Nothing here edits the wasm; it is copied verbatim into the
    generated array from the pin-named file (docs/PINS.md's rule, applied to a
    template-owned asset rather than third_party/).
    """
    try:
        blob = CREATIVE_WASM.read_bytes()
        pin = json.loads(CREATIVE_PIN.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"assets/creative: {error}") from error
    digest = hashlib.sha256(blob).hexdigest()
    if len(blob) != pin.get("wasmBytes") or digest != pin.get("wasmSha256"):
        raise PinUnusable(
            "assets/creative/leafos-creative.wasm disagrees with its pin: "
            f"{len(blob)} B / {digest}, pin says {pin.get('wasmBytes')} B / "
            f"{pin.get('wasmSha256')}"
        )
    rows = []
    for at in range(0, len(blob), 16):
        rows.append("    " + ", ".join(f"0x{byte:02X}U" for byte in blob[at : at + 16]) + ",")
    header = [
        "/* GENERATED from tools/check_generated.py - do not edit by hand. */",
        "/* Provenance: assets/creative/leafos-creative.pin.json, source commit",
        f" * {pin['sourceCommit']}; sha256 {digest}. */",
        "#ifndef AP510_GENERATED_CREATIVE_WASM_INC",
        "#define AP510_GENERATED_CREATIVE_WASM_INC",
        "",
        "#include <stdint.h>",
        "",
        f"#define CREATIVE_WASM_BYTES {len(blob)}U",
        f'#define CREATIVE_WASM_SHA256 "{digest}"',
        "",
        "static const uint8_t g_creative_wasm[CREATIVE_WASM_BYTES] = {",
        *rows,
        "};",
        "",
        "#endif /* AP510_GENERATED_CREATIVE_WASM_INC */",
        "",
    ]
    return "\n".join(header)


# ---------------------------------------------------------------------------
# Derivation table, and the local-table cross-check.
# ---------------------------------------------------------------------------
def derivations():
    return [
        (OPS_INC, derive_ops_inc),
        (PLAYER_API, derive_player_api),
        (VECTORS[0], lambda: derive_vector(VECTORS[0])),
        (VECTORS[1], lambda: derive_vector(VECTORS[1])),
        (CREATIVE_INC, derive_creative_wasm),
    ]


def _check_local_table_agrees(all_rows):
    """The legacy local table must not contradict the pin on a core opcode.

    tools/kdp_table.py still drives the fixture encoder, the desktop
    KDP_V2_OP_* aliases and the iOS enum, and it declares its own payload rules
    for the 21 opcodes it knows. Nothing stops it drifting from the pin without
    this: the shipped table (src/kdp_protocol_table.inc) no longer reads it.
    Only the core range is compared -- see the module docstring's extension note
    -- and only opcodes it actually declares.
    """
    tools_dir = REPO_ROOT / "tools"
    if str(tools_dir) not in sys.path:
        sys.path.insert(0, str(tools_dir))
    import kdp_table  # noqa: PLC0415 - optional: the local table is not the authority

    by_opcode = {row.opcode: row for row in all_rows if not row.is_extension}
    probes = (0, 1, 5, 6, 7, 8, 9, 16, 31, 255)
    problems = []
    for name, opcode, _rule, _layout in kdp_table.CORE_OPS:
        row = by_opcode.get(opcode)
        if row is None:
            continue
        for available in probes:
            payload = bytes((opcode + index * 7 + 3) & 0xFF for index in range(available))
            want = payload_length(row, payload, available)
            got, ok = kdp_table.payload_length(opcode, payload)
            if (want is not None) != bool(ok) or (want is not None and want != got):
                problems.append(
                    f"tools/kdp_table.py: op 0x{opcode:02X} ({name}) disagrees with the pin "
                    f"at {available} available byte(s): pin "
                    f"{'refuses' if want is None else str(want)}B, local table "
                    f"{str(got) + 'B' if ok else 'refuses'}"
                )
                break
    return problems


def check(write):
    """Verify (or rewrite) every derivation. Returns a process exit code."""
    try:
        all_rows = rows()
    except PinUnusable as error:
        print(f"[FAIL] pin: {error}", file=sys.stderr)
        print("check_generated: the pinned inputs are unusable; nothing to verify", file=sys.stderr)
        return 2

    failures = 0
    for path, derive in derivations():
        relative = path.relative_to(REPO_ROOT)
        try:
            wanted = derive()
        except PinUnusable as error:
            print(f"[FAIL] {relative}: {error}", file=sys.stderr)
            failures += 1
            continue
        if write:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(wanted, encoding="utf-8")
            print(f"[wrote] {relative}")
            continue
        try:
            committed = path.read_text(encoding="utf-8")
        except OSError:
            print(f"[FAIL] {relative}: missing (run --write)", file=sys.stderr)
            failures += 1
            continue
        if committed == wanted:
            print(f"[OK]   {relative}")
            continue
        failures += 1
        print(f"[FAIL] {relative}: differs from its derivation from the pin", file=sys.stderr)
        for index, (got, want) in enumerate(
            zip(committed.splitlines(), wanted.splitlines(), strict=False), start=1
        ):
            if got != want:
                print(f"       first difference at line {index}:", file=sys.stderr)
                print(f"         committed: {got}", file=sys.stderr)
                print(f"         derived:   {want}", file=sys.stderr)
                break
        else:
            print(
                f"       committed {len(committed.splitlines())} line(s), "
                f"derived {len(wanted.splitlines())} line(s) with a common prefix",
                file=sys.stderr,
            )
        print("       fix: python3 tools/check_generated.py --write", file=sys.stderr)

    if write:
        return 0

    for problem in _check_local_table_agrees(all_rows):
        print(f"[FAIL] {problem}", file=sys.stderr)
        failures += 1

    if failures:
        print(f"check_generated: {failures} artefact(s) disagree with the pin", file=sys.stderr)
        return 1
    print(f"check_generated: {len(derivations())} artefact(s) match the pin")
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="verify (the default)")
    mode.add_argument("--write", action="store_true", help="regenerate from the pin")
    args = parser.parse_args(argv)
    return check(write=args.write)


if __name__ == "__main__":
    sys.exit(main())
