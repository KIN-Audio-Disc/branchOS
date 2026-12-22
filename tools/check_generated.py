#!/usr/bin/env python3
"""Verify (or rewrite) every artefact this repository derives from its pins.

The pinned kin-graphics tree (`third_party/kin-graphics`, commit recorded in
`third_party/PINS.json`) OWNS the KDP wire op table. This repository consumes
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
  * src/generated/guest_wasm.inc
        The pinned leafOS v0.41.0 creative guest as C bytes, derived from
        third_party/leafos/dist/leafos-creative.wasm and its pin JSON. The
        device flash and the host WAMR test instantiate the same 55,725 B.
  * src/generated/leafos_core_wasm.inc
        The pinned leafOS v0.41.0 core wasm as C bytes, derived from
        third_party/leafos/dist/leafos-core.wasm and its pin JSON. It has zero
        imports; the host instantiates it in WAMR and bridges the guest's
        `leafos` imports to its exports.
  * tests/fixtures/kdp/ (frames, streams, .dump, .json)
        The KDP conformance corpus, rendered by tools/kdp_fixtures.py from
        the real C encoder/transport. check_generated runs that generator's
        `--check` mode (fresh render in a temp dir, byte comparison) so a
        corpus edit cannot pass as a pin match. `--write` re-renders it.
  * tests/vectors/kdp_v8_core.hex, tests/vectors/kdp_v8_scene.hex
        The conformance vectors, copied verbatim from the pinned
        `gyrfalcon/ops/vectors/`, under a provenance header. A stale copy of
        one of these is exactly the bug this gate exists to catch: the repo
        shipped a v0.5.0 vector (87 payload bytes) against a pin whose vector
        is 114. The names carry the wire version because the bytes do: the pin
        keeps only versioned vectors, and an unversioned name here would
        assert a wire this repository no longer speaks.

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
else. Every name maps by identity, including `KDP_OP_RECT` and
`KDP_OP_ELLIPSE`; there are no local aliases.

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
the template's original flagged channel for callers that cannot change here.
"""

import argparse
import hashlib
import json
import pathlib
import re
import subprocess
import sys

import kdp_fixtures  # scenario list for the fixture-corpus count
import power_report  # the power schema is generated locally, not from a pin

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
PINS_PATH = REPO_ROOT / "third_party" / "PINS.json"
PIN_NAME = "kin-graphics"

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
    REPO_ROOT / "tests" / "vectors" / "kdp_v8_core.hex",
    REPO_ROOT / "tests" / "vectors" / "kdp_v8_scene.hex",
)
# The pinned creative GUEST and CORE modules live in the vendored leafOS tree
# (third_party/leafos/dist/): both pin JSONs record the bytes, hash, imports
# and exports, and the generated C arrays below are derived from BOTH, so a
# swapped wasm or a stale pin fails this gate by name.

# The power budget documents are schemas, not pin derivatives: no measured
# values are ever committed. Their single authority is power_report.py's
# no-input renderer, so --check fails if a hand-edited budget looks measured.
POWER_CSV = REPO_ROOT / "docs" / "power_budget.csv"
POWER_JSON = REPO_ROOT / "docs" / "power_budget.json"

VECTOR_SOURCES = {
    # The pin still names its v8 vectors by the last pre-break filename;
    # the bytes and their header comment are v8. Derive once, from that one
    # authority.
    VECTORS[0]: "gyrfalcon/ops/vectors/kdp_v6_core.hex",
    VECTORS[1]: "gyrfalcon/ops/vectors/kdp_v6_scene.hex",
}

# The pin declares the same boundary in kdp/ops/generated/ops_wire.h
# (GFX_KDP_EXT_MIN_OPCODE); wire_constants() cross-checks it at every run.
EXTENSION_FIRST = 0xC0
EXTENSION_LAST = 0xFF

BLOB_NONE, BLOB_LEN8, BLOB_LEN16, BLOB_CONST, BLOB_TLV = 0, 1, 2, 3, 4
BLOB_KINDS = (BLOB_NONE, BLOB_LEN8, BLOB_LEN16, BLOB_CONST, BLOB_TLV)
# The flagged walk's generated length byte is a u8, so no variable payload it
# describes can exceed 255 bytes. One fact, derived from the wire itself.
EXT_PAYLOAD_MAX = (1 << 8) - 1
# A record field type the pin marks `variable` (str8): its wire width byte IS
# the value's byte count, so the generated C table declares width 0.
VARIABLE_WIDTH = 0


class PinUnusable(Exception):
    """The pinned inputs cannot produce the artefacts: report, never repair."""


class RecordField:
    """One field of a TLV record op, from an ops.json `record` entry.

    `width` is the value's wire byte count, derived from the pin's own
    `field_types`; `width == 0` is a self-describing field (str8), whose wire
    width byte is the value's length instead of a fixed count.
    """

    def __init__(self, ident, ftype, name, width):
        self.ident = ident
        self.ftype = ftype
        self.name = name
        self.width = width


class Row:
    """One pinned wire-op layout row (ops_layout.inc) joined to its ops.json row."""

    def __init__(self, name, ident, opcode, fixed, blob, unit, len_off, wire, range_name, widths):
        self.name = name
        self.ident = ident
        self.opcode = opcode
        self.fixed = fixed
        self.blob = blob
        self.unit = unit
        self.len_off = len_off
        self.wire = wire
        self.range_name = range_name
        self.widths = widths
        self.record = []

    @property
    def enum_name(self):
        return f"KDP_OP_{self.name.upper()}"

    @property
    def is_extension(self):
        return self.opcode >= EXTENSION_FIRST

    @property
    def is_record(self):
        """True when the payload IS a TLV record instead of fixed fields."""
        return self.blob == BLOB_TLV

    @property
    def field_offsets(self):
        """(FIELD_NAME, offset) for every fixed field, in the pin's own order.

        The pin's field names, upper-cased: `u16 angle` in the image row is the
        macro KDP_OP_IMAGE_ANGLE_OFF. A blob entry (stops, verts, utf8, ...) has
        no width in `field_types`, so it takes no offset and moves nothing.
        """
        offsets = []
        at = 0
        for spec in self.wire:
            parts = spec.split()
            width = self.widths.get(parts[0])
            if width is None:
                continue
            offsets.append((parts[1].upper(), at))
            at += width
        return offsets

    @property
    def total_fixed(self):
        """Payload bytes before the blob (a CONST blob is not variable)."""
        return self.fixed + (self.unit if self.blob == BLOB_CONST else 0)

    @property
    def needed(self):
        """Bytes that must be available before the op's own length field is readable.

        That is the field's offset plus its width, which is the pre-existing
        contract of this repository's generated walk: an op whose length field
        cannot be read refuses rather than guesses.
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
    """(commit, vendoredAt) for kin-graphics, straight from the pin manifest."""
    try:
        recorded = json.loads(PINS_PATH.read_text(encoding="utf-8"))["pins"][PIN_NAME]
    except (OSError, KeyError, ValueError) as error:
        raise PinUnusable(
            f"{PINS_PATH.relative_to(REPO_ROOT)}: cannot read the pin: {error}"
        ) from error
    return recorded["commit"], recorded["vendoredAt"]


def pin_text(relative):
    """Read one file out of the vendored kin-graphics tree."""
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

    widths = pin_field_widths(table)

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
            widths=widths,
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
        if row.blob not in BLOB_KINDS:
            listed = ", ".join(str(kind) for kind in BLOB_KINDS)
            raise PinUnusable(
                f"{OPS_LAYOUT}: {name} declares blob kind {row.blob}, "
                f"and this projection knows only {listed}"
            )
        fixed_sum = sum(widths.get(spec.split()[0], 0) for spec in row.wire)
        if fixed_sum != row.fixed:
            raise PinUnusable(
                f"{OPS_JSON}: {name}: the wire fields sum to {fixed_sum} bytes but "
                f"{OPS_LAYOUT} declares {row.fixed} fixed bytes"
            )
        row.record = record_fields(source, row, widths)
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
    if row.blob == BLOB_TLV:
        # A record has no length field inside it: its extent IS the flagged
        # walk's u8 length byte, so the flag-clear walk cannot compute it.
        return None
    if available < row.needed or len(payload) < row.needed:
        return None
    if row.blob == BLOB_LEN8:
        return row.fixed + row.unit * payload[row.len_off]
    if row.blob == BLOB_LEN16:
        count = payload[row.len_off] | (payload[row.len_off + 1] << 8)
        return row.fixed + row.unit * count
    raise PinUnusable(f"{row.name}: unknown blob kind {row.blob}")


# ---------------------------------------------------------------------------
# The pin's own generator output, cross-checked name by name
# ---------------------------------------------------------------------------
# ops_wire.h IS the pinned authority's own projection of ops.json. This tool
# derives the same numbers from the layout rows; if the two disagree, the
# disagreement is the finding, not something to write down. Every macro family
# this repository projects is compared, by name, in both directions.
# A trailing `/* ... */` is the pin's own annotation (GFX_OP_STATE_CORE_PAYLOAD
# carries one), so it is part of the line, not a reason to stop reading it.
PIN_MACRO_RE = re.compile(
    r"^#define\s+(GFX_OP_\w+(?:_PAYLOAD|_OFF|_FIELD_COUNT)|GFX_OP_\w+_ID_\w+)"
    r"\s+(\d+)U(?:\s*/\*.*\*/)?\s*$",
    re.MULTILINE,
)


def pin_field_widths(table):
    """Field type -> wire bytes, from ops.json's own `field_types` map.

    A `variable` type (str8) has no fixed width: its wire width byte is the
    value's length, so it projects as 0. The widths this repository assumed by
    hand are checked against the pin's declaration here, so a pin that narrows
    u16 to u8 fails by name instead of silently re-laying every offset.
    """
    declared = table.get("field_types")
    if not isinstance(declared, dict) or not declared:
        raise PinUnusable(f"{OPS_JSON}: no `field_types` map to derive widths from")
    widths = {}
    for name, spec in declared.items():
        if not isinstance(spec, dict) or "bytes" not in spec:
            raise PinUnusable(f"{OPS_JSON}: field type {name!r} declares no byte width")
        if spec.get("variable"):
            widths[name] = VARIABLE_WIDTH
            continue
        if FIELD_BYTES.get(name) != spec["bytes"]:
            raise PinUnusable(
                f"{OPS_JSON}: field type {name!r} is {spec['bytes']} byte(s) at the pin "
                f"but {FIELD_BYTES.get(name)!r} here"
            )
        widths[name] = spec["bytes"]
    return widths


def record_fields(source, row, widths):
    """The TLV record fields an ops.json row declares, ids and widths derived.

    `record` entries use the table's existing 'type name' convention with a
    leading id ('15 u8 reason'), so the on-wire width comes from field_types
    exactly as a fixed wire field's does: no consumer types a number. A record
    is only legal on an extension-range op, because a record carries no length
    of its own and the flag-clear walk would have no way to find its extent.
    """
    declared = source.get("record") or []
    if row.is_record != bool(declared):
        if row.is_record:
            raise PinUnusable(
                f"{OPS_JSON}: {row.name} is laid out as a TLV record (blob kind "
                f"{BLOB_TLV}) but declares no `record` fields"
            )
        raise PinUnusable(
            f"{OPS_JSON}: {row.name} declares `record` fields but its layout blob "
            f"kind is {row.blob}, not {BLOB_TLV}"
        )
    if not declared:
        return []
    if not row.is_extension:
        raise PinUnusable(
            f"{OPS_JSON}: {row.name} carries a record at opcode 0x{row.opcode:02X}, "
            "and only an extension-range op may: the flag-clear walk has no length "
            "to find its extent by"
        )
    fields = []
    seen = {}
    for spec in declared:
        parts = spec.split()
        if len(parts) != 3:
            raise PinUnusable(f"{OPS_JSON}: {row.name} record entry {spec!r} is not 'id type name'")
        ident, ftype, name = int(parts[0], 0), parts[1], parts[2]
        if not 1 <= ident <= 255:
            raise PinUnusable(f"{OPS_JSON}: {row.name} record id {ident} does not fit its u8")
        if ident in seen:
            raise PinUnusable(
                f"{OPS_JSON}: {row.name} declares record id {ident} twice ({seen[ident]}, {name})"
            )
        if ftype not in widths:
            raise PinUnusable(
                f"{OPS_JSON}: {row.name} record field {name!r} has type {ftype!r}, "
                "which field_types does not declare"
            )
        seen[ident] = name
        fields.append(RecordField(ident, ftype, name, widths[ftype]))
    return fields


def projected_macros(all_rows):
    """The GFX_OP_* macro names and values this projection derives per row.

    Named in the pin's spelling so the comparison below is name for name: a
    KDP_ macro here is a GFX_ macro there, and nothing else.
    """
    projected = {}
    for row in all_rows:
        upper = row.name.upper()
        projected[f"GFX_OP_{upper}_PAYLOAD"] = row.fixed
        for field_name, offset in row.field_offsets:
            projected[f"GFX_OP_{upper}_{field_name}_OFF"] = offset
        if row.is_record:
            projected[f"GFX_OP_{upper}_FIELD_COUNT"] = len(row.record)
            for field in row.record:
                projected[f"GFX_OP_{upper}_ID_{field.name.upper()}"] = field.ident
    return projected


def cross_check_pin_macros(all_rows):
    """Fail by name unless the pin's own generator published what we derive.

    Every payload length, field offset, record id and field count is compared
    against ops_wire.h, in both directions, and the record families are made
    non-vacuous: a pin that declares records must publish their _ID_ macros, and
    a pin that publishes _ID_ macros must declare the records they belong to.
    """
    pinned = {}
    for match in PIN_MACRO_RE.finditer(pin_text(OPS_WIRE)):
        pinned[match.group(1)] = int(match.group(2))
    if not pinned:
        raise PinUnusable(
            f"{OPS_WIRE}: publishes no GFX_OP_*_PAYLOAD/_OFF/_FIELD_COUNT/_ID_* macro "
            "to cross-check this projection against"
        )
    projected = projected_macros(all_rows)
    problems = []
    for name in sorted(set(projected) - set(pinned)):
        problems.append(
            f"this projection derives {name} = {projected[name]}, and {OPS_WIRE} does not "
            "declare it"
        )
    for name in sorted(set(pinned) - set(projected)):
        problems.append(f"{OPS_WIRE} declares {name} = {pinned[name]}, and no layout row here")
    for name in sorted(set(projected) & set(pinned)):
        if projected[name] != pinned[name]:
            problems.append(
                f"{name}: the pin's generator says {pinned[name]} and the layout rows "
                f"derive {projected[name]}"
            )
    declared = sorted(row.name for row in all_rows if row.is_record)
    published = sorted({name.split("_ID_")[0] + "_ID_*" for name in pinned if "_ID_" in name})
    if declared and not published:
        problems.append(
            f"{OPS_JSON} declares record op(s) {', '.join(declared)} and {OPS_WIRE} "
            "publishes no GFX_OP_*_ID_* macro: the id space would be unpinned"
        )
    if published and not declared:
        problems.append(
            f"{OPS_WIRE} publishes {', '.join(published)} and {OPS_JSON} declares no "
            "`record` for any op"
        )
    length_cap = re.search(
        r"^#define\s+GFX_WIRE_EXT_PAYLOAD_MAX\s+(\d+)U\s*$", pin_text(OPS_WIRE), re.MULTILINE
    )
    if length_cap is not None and int(length_cap.group(1)) != EXT_PAYLOAD_MAX:
        problems.append(
            f"GFX_WIRE_EXT_PAYLOAD_MAX: the pin says {length_cap.group(1)} and the flagged "
            f"walk's u8 length byte derives {EXT_PAYLOAD_MAX}"
        )
    if problems:
        listed = "\n  ".join(problems)
        raise PinUnusable(
            f"the projection disagrees with the pin's own generator by name:\n  {listed}"
        )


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
    """The opcode enum: exactly the pin's op rows, one member each.

    The extension range boundary is NOT a member. The pin declares it as
    `#define GFX_KDP_EXT_MIN_OPCODE 0xC0U`, a boundary value, not an op; a
    member for it here would make this enum one row larger than the pin's op
    table and would sit a non-op next to the op that happens to share 0xC0
    (input_desc). It is emitted as `KDP_OP_EXTENSION_FIRST` with the other
    wire constants instead.
    """
    lines = ["typedef enum {"]
    for title, lo, hi in SECTIONS:
        group = [row for row in all_rows if lo <= row.opcode <= hi]
        if not group:
            continue
        lines.append(_dash_line(title, lo, hi))
        for row in group:
            entry = f"    {row.enum_name} = 0x{row.opcode:02X},"
            pad = max(1, 34 - len(entry))
            lines.append(f"{entry}{' ' * pad}/* {row.layout_comment} */")
        lines.append("")
    lines.append("} kdp_opcode_t;")
    return lines


def _emit_payload_table(all_rows):
    """One payload macro per pinned row, at the pin's own fixed byte count.

    This is the table half of the layout: a producer reserves this many bytes and
    a decoder steps them, so neither spells a literal that a re-pin can move.
    """
    lines = [
        "/*",
        " * Fixed payload bytes per wire op, exactly as the pin's own generator declares",
        " * them (its GFX_OP_<NAME>_PAYLOAD macros). The op's blob, when it has one, is",
        " * EXTRA. A producer that reserves or a decoder that steps one of these instead of",
        " * a literal follows the table: a row that grows moves the macro, not the caller.",
        " */",
    ]
    for row in all_rows:
        lines.append(f"#define {row.enum_name}_PAYLOAD {row.fixed}U")
    lines.extend(
        [
            "",
            "/* The flagged walk's length byte is a u8, so a payload it describes can never",
            " * exceed this. It is the only wire-level cap on a variable payload, and it",
            " * comes from the wire's own length byte rather than a producer's guess: a",
            " * comment bounded by it (a record's extent, a text run's byte count) is capped",
            " * by the same number the wire is. */",
            f"#define KDP_WIRE_EXT_PAYLOAD_MAX {EXT_PAYLOAD_MAX}U",
        ]
    )
    lines.append("")
    return lines


def _emit_field_offsets(all_rows):
    """One offset macro per pinned layout field, at its payload byte offset.

    Named from the pin's own field names, so a decoder writes
    payload[KDP_OP_IMAGE_ANGLE_OFF] rather than payload[10] and follows an
    inserted field instead of reading the wrong bytes.
    """
    lines = [
        "/*",
        " * A fixed field's byte offset inside its op's payload, one macro per layout",
        " * field, in the pin's own field-name spelling. A blob entry (stops, verts, utf8,",
        " * ...) has no fixed width and takes no offset.",
        " */",
    ]
    for row in all_rows:
        for field_name, offset in row.field_offsets:
            lines.append(f"#define {row.enum_name}_{field_name}_OFF {offset}U")
    lines.append("")
    return lines


# ---------------------------------------------------------------------------
# The generic TLV record walk. Emitted unconditionally and INERT until the pin
# declares a `record`: every function takes the field table as an argument, so a
# new record (IMU, world state, ...) is a re-pin with no C change here.
# ---------------------------------------------------------------------------
RECORD_MACHINERY = """/* ---- TLV records: the state channel -----------------------------------
 *
 * A record op's payload is repeated
 *
 *   id u8, width u8, value[width]
 *
 * little-endian, field by field, never a struct cast. The record's extent IS the
 * flagged extension walk's u8 payload length, so the payload carries no length
 * of its own and NO GLOBAL VERSION BYTE exists: an id plus its width identifies
 * a field, and a reader SKIPS an id it does not know by that width, which is
 * what makes a field appended later non-breaking. Nothing here allocates, and
 * there is no floating point on the path.
 */
typedef struct {
    uint8_t id;
    uint8_t width; /* declared value bytes; 0 = self-describing, i.e. the wire's
                    * own width byte is the value's length (str8) */
    const char *name;
} kdp_record_field;

enum {
    KDP_RECORD_OK = 0,
    KDP_RECORD_BAD_ARG,   /* an id the record does not declare, or a width that
                           * disagrees with the type the caller wrote */
    KDP_RECORD_FULL,      /* the caller's buffer cannot hold it: nothing written */
    KDP_RECORD_MALFORMED  /* not a well-formed (id, width, value) walk */
};

typedef struct {
    uint8_t *buf; /* caller-owned, >= cap bytes */
    size_t cap;
    size_t len; /* record bytes committed so far */
    const kdp_record_field *fields;
    size_t count;
} kdp_record_writer;

typedef struct {
    const uint8_t *buf;
    size_t len; /* the record's extent, never more */
    size_t at;  /* walk position; at == len at the record's end */
} kdp_record_reader;

/* A field row by id, or NULL when the table does not declare it. */
static inline const kdp_record_field *kdp_record_find(const kdp_record_field *fields,
                                                      size_t count, uint8_t id) {
    size_t i;

    if (fields == NULL) {
        return NULL;
    }
    for (i = 0U; i < count; ++i) {
        if (fields[i].id == id) {
            return &fields[i];
        }
    }
    return NULL;
}

static inline int kdp_record_init(kdp_record_writer *w, uint8_t *buf, size_t cap,
                                  const kdp_record_field *fields, size_t count) {
    if (w == NULL || buf == NULL || fields == NULL || count == 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    w->buf = buf;
    w->cap = cap;
    w->len = 0U;
    w->fields = fields;
    w->count = count;
    return (int)KDP_RECORD_OK;
}

/* The record's byte count: the number the extension walk's u8 length byte must
 * carry, so no producer computes it by hand. */
static inline size_t kdp_record_len(const kdp_record_writer *w) {
    return (w == NULL) ? 0U : w->len;
}

/* One field's (id, width) header. An id the record does not declare, or a width
 * the table does not have for it, is refused with NOTHING written. */
static inline int kdp_record_head(kdp_record_writer *w, uint8_t id, uint8_t width) {
    const kdp_record_field *field;

    if (w == NULL || w->buf == NULL) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    field = kdp_record_find(w->fields, w->count, id);
    if (field == NULL || field->width != width) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    if (w->cap < w->len || w->cap - w->len < 2U + (size_t)width) {
        return (int)KDP_RECORD_FULL;
    }
    w->buf[w->len] = id;
    w->buf[w->len + 1U] = width;
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u8 field: 1 wire byte. */
static inline int kdp_record_put_u8(kdp_record_writer *w, uint8_t id, uint8_t value) {
    int rc = kdp_record_head(w, id, 1U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->len += 1U;
    return (int)KDP_RECORD_OK;
}

/* One i16 field: 2 wire bytes, little-endian, byte by byte. */
static inline int kdp_record_put_i16(kdp_record_writer *w, uint8_t id, int16_t value) {
    uint16_t bits = (uint16_t)value;
    int rc = kdp_record_head(w, id, 2U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(bits & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((bits >> 8) & 0xFFU);
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u16 field: 2 wire bytes. */
static inline int kdp_record_put_u16(kdp_record_writer *w, uint8_t id, uint16_t value) {
    int rc = kdp_record_head(w, id, 2U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((value >> 8) & 0xFFU);
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u32 field: 4 wire bytes. */
static inline int kdp_record_put_u32(kdp_record_writer *w, uint8_t id, uint32_t value) {
    int rc = kdp_record_head(w, id, 4U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((value >> 8) & 0xFFU);
    w->buf[w->len + 2U] = (uint8_t)((value >> 16) & 0xFFU);
    w->buf[w->len + 3U] = (uint8_t)((value >> 24) & 0xFFU);
    w->len += 4U;
    return (int)KDP_RECORD_OK;
}

/* One i32 field: 4 wire bytes. */
static inline int kdp_record_put_i32(kdp_record_writer *w, uint8_t id, int32_t value) {
    return kdp_record_put_u32(w, id, (uint32_t)value);
}

/* One str8 field: the wire's width byte IS the byte count, so the value is
 * exactly those bytes (UTF-8 for a label, no NUL needed). A length the u8 cannot
 * express, or one the buffer cannot hold, is refused whole with nothing
 * written. */
static inline int kdp_record_put_str8(kdp_record_writer *w, uint8_t id,
                                      const char *bytes, size_t count) {
    const kdp_record_field *field;
    size_t i;

    if (w == NULL || w->buf == NULL || (bytes == NULL && count != 0U)) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    field = kdp_record_find(w->fields, w->count, id);
    if (field == NULL || field->width != 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    if (count > 255U) {
        return (int)KDP_RECORD_FULL;
    }
    if (w->cap < w->len || w->cap - w->len < 2U + count) {
        return (int)KDP_RECORD_FULL;
    }
    w->buf[w->len] = id;
    w->buf[w->len + 1U] = (uint8_t)count;
    w->len += 2U;
    for (i = 0U; i < count; ++i) {
        w->buf[w->len + i] = (uint8_t)bytes[i];
    }
    w->len += count;
    return (int)KDP_RECORD_OK;
}

/* Walk one field. Returns 1 when a field was consumed (an id the table does not
 * declare is STILL consumed, skipped by the wire's own declared width), 0 when
 * the record ended exactly here, and -1 when the bytes are not a well-formed
 * (id, width, value[width]) walk. A known id whose declared width disagrees with
 * the table is malformed; a declared width of 0 is self-describing, so any width
 * is accepted for it. */
static inline int kdp_record_next(kdp_record_reader *r, const kdp_record_field *fields,
                                  size_t count, uint8_t *id, uint8_t *width,
                                  const uint8_t **value) {
    size_t left;
    uint8_t declared;
    const kdp_record_field *field;

    if (id != NULL) {
        *id = 0U;
    }
    if (width != NULL) {
        *width = 0U;
    }
    if (value != NULL) {
        *value = NULL;
    }
    if (r == NULL || r->at > r->len) {
        return -1;
    }
    left = r->len - r->at;
    if (left == 0U) {
        return 0;
    }
    if (r->buf == NULL || left < 2U) {
        return -1;
    }
    declared = r->buf[r->at + 1U];
    if (left - 2U < (size_t)declared) {
        return -1;
    }
    field = kdp_record_find(fields, count, r->buf[r->at]);
    if (field != NULL && field->width != 0U && field->width != declared) {
        return -1;
    }
    if (id != NULL) {
        *id = r->buf[r->at];
    }
    if (width != NULL) {
        *width = declared;
    }
    if (value != NULL) {
        *value = r->buf + r->at + 2U;
    }
    r->at += 2U + (size_t)declared;
    return 1;
}

/* Validate a whole record and report ITS END: the extent the walk consumed,
 * which must equal the extent the caller declared. A partial triple, or a width
 * that overruns the record, is MALFORMED - never a guessed length. */
static inline int kdp_record_span(const uint8_t *buf, size_t len,
                                  const kdp_record_field *fields, size_t count,
                                  size_t *end) {
    kdp_record_reader r;
    int rc;

    if (buf == NULL && len != 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    r.buf = buf;
    r.len = len;
    r.at = 0U;
    do {
        rc = kdp_record_next(&r, fields, count, NULL, NULL, NULL);
    } while (rc == 1);
    if (rc != 0) {
        return (int)KDP_RECORD_MALFORMED;
    }
    if (end != NULL) {
        *end = r.at;
    }
    return (int)KDP_RECORD_OK;
}

/* Open a record for reading: OK only when the WHOLE span is a well-formed walk,
 * so a caller cannot read past a truncated record. */
static inline int kdp_record_open(kdp_record_reader *r, const uint8_t *buf, size_t len,
                                  const kdp_record_field *fields, size_t count) {
    int rc;

    if (r == NULL) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    r->buf = buf;
    r->len = len;
    r->at = 0U;
    rc = kdp_record_span(buf, len, fields, count, NULL);
    return rc;
}

/* A field's value as an integer: little-endian, 1..4 bytes, byte by byte and
 * never a cast of a wider object at the buffer. `width` is the record's own
 * width byte, so an unknown id can be read without any table. */
static inline uint32_t kdp_record_get_u(const uint8_t *value, uint8_t width) {
    uint32_t out = 0U;
    uint8_t i;

    if (value == NULL || width == 0U || width > 4U) {
        return 0U;
    }
    for (i = 0U; i < width; ++i) {
        out |= (uint32_t)value[i] << (8U * i);
    }
    return out;
}

/* The same bytes as a SIGNED value of that width: the top bit of the last byte
 * is sign-extended, so a 2-byte 0xFFFF reads as -1 and not as 65535. */
static inline int32_t kdp_record_get_i(const uint8_t *value, uint8_t width) {
    uint32_t raw;

    if (value == NULL || width == 0U || width > 4U) {
        return 0;
    }
    raw = kdp_record_get_u(value, width);
    if (width < 4U && (raw & ((uint32_t)1U << (8U * width - 1U))) != 0U) {
        raw |= ~((((uint32_t)1U) << (8U * width)) - 1U);
    }
    return (int32_t)raw;
}
"""


def _emit_record_machinery():
    """The generic record walk: always emitted, inert without a declared record."""
    return RECORD_MACHINERY.rstrip("\n").splitlines() + [""]


def _emit_record_ids(record_rows):
    """Record field ids and field counts, one family per record op.

    Inert (nothing emitted) until the pin declares a `record` for some op: the
    ids, the widths and the counts are the pin's, so an id appended later is a
    re-pin with no C change here.
    """
    if not record_rows:
        return []
    lines = [
        "/* ---- Record field ids ---------------------------------------------",
        " * A record op carries a TLV record instead of fixed fields; these are its",
        " * ids, named. A reader SKIPS an id it does not know by that id's declared",
        " * width, so a field appended later is non-breaking: there is no global",
        " * version byte, and adding an id is a re-pin, never a C change here. */",
    ]
    for row in record_rows:
        lines.append(f"/* {row.name} (0x{row.opcode:02X}) - {len(row.record)} field(s) */")
        for field in row.record:
            macro = f"KDP_RECORD_{row.name.upper()}_ID_{field.name.upper()}"
            lines.append(f"#define {macro} {field.ident}U")
        lines.append(f"#define {row.enum_name}_FIELD_COUNT {len(row.record)}U")
        lines.append("")
    lines.append("")
    return lines


def _emit_op_names(all_rows):
    """The pin's own name per opcode, so no caller invents a local alias."""
    lines = [
        "/*",
        " * The pin's own name for an opcode, or NULL when the table declares none.",
        " * Derived from the layout rows' name column, so a renamed row renames here and a",
        " * decoder that prints an opcode prints the wire's name.",
        " */",
        "static inline const char *kdp_op_name(uint8_t opcode) {",
        "    switch (opcode) {",
    ]
    for row in all_rows:
        lines.append(f"    case {row.enum_name}:")
        lines.append(f'        return "{row.name}";')
    lines.extend(["    default:", "        return NULL;", "    }", "}", ""])
    return lines


def _emit_record_tables(record_rows):
    """The generated field tables, per-record lookups and record-opcode routing.

    Inert until the pin declares records: with none, nothing here is emitted.
    """
    if not record_rows:
        return []
    lines = []
    for row in record_rows:
        upper = row.name.upper()
        table = f"kdp_record_{row.name}_fields"
        count = f"KDP_RECORD_{upper}_COUNT"
        lines.extend(
            [
                f"/* {row.name} (0x{row.opcode:02X}): the generated field table. width 0 is a",
                " * self-describing field, whose wire width byte is its length. */",
                f"static const kdp_record_field {table}[] = {{",
            ]
        )
        for field in row.record:
            lines.append(f'    {{{field.ident}U, {field.width}U, "{field.name}"}},')
        lines.extend(
            [
                "};",
                "",
                f"#define {count} \\",
                f"    (sizeof({table}) / sizeof({table}[0]))",
                "",
                "/* The field row for one id, or NULL when this record does not declare",
                " * it: a consumer skips what it does not know. */",
                f"static inline const kdp_record_field *kdp_record_{row.name}(uint8_t id) {{",
                f"    return kdp_record_find({table}, {count}, id);",
                "}",
                "",
                "/* Start a record in the caller's buffer. The walk below is the only",
                " * thing that knows this record's ids and widths. */",
                f"static inline int kdp_record_begin_{row.name}(kdp_record_writer *w,",
                "                                              uint8_t *buf, size_t cap) {",
                f"    return kdp_record_init(w, buf, cap, {table}, {count});",
                "}",
                "",
            ]
        )
    lines.extend(
        [
            "/* A TLV record opcode's payload IS the record: no fixed fields and no",
            " * in-payload length, so only a flagged frame can carry one. */",
            "static inline bool kdp_extension_is_tlv(uint8_t opcode) {",
            "    switch (opcode) {",
        ]
    )
    for row in record_rows:
        lines.append(f"    case {row.enum_name}:")
    lines.extend(
        [
            "        return true;",
            "    default:",
            "        return false;",
            "    }",
            "}",
            "",
        ]
    )
    lines.extend(
        [
            "/* The generated field table for a record opcode, or NULL when the opcode",
            " * carries fixed fields instead. `count` receives this record's field count. */",
            "static inline const kdp_record_field *kdp_record_table(uint8_t opcode,"
            "                                                        size_t *count) {",
            "    if (count != NULL) {",
            "        *count = 0U;",
            "    }",
            "    switch (opcode) {",
        ]
    )
    for row in record_rows:
        upper = row.name.upper()
        lines.extend(
            [
                f"    case {row.enum_name}:",
                "        if (count != NULL) {",
                f"            *count = KDP_RECORD_{upper}_COUNT;",
                "        }",
                f"        return kdp_record_{row.name}_fields;",
            ]
        )
    lines.extend(["    default:", "        return NULL;", "    }", "}", ""])
    lines.extend(
        [
            "/* Well-formedness of a record op's payload over exactly `len` bytes: every",
            " * field is a known id at the width the table declares (or an unknown id, which",
            " * is SKIPPED by its own width) and the walk lands exactly on the extent, so a",
            " * truncated triple is refused rather than length-skipped.",
            " */",
            "static inline bool kdp_record_span_ok(uint8_t opcode, const uint8_t *buf,"
            "                                           size_t len) {",
            "    const kdp_record_field *fields;",
            "    size_t count = 0U;",
            "    size_t end = 0U;",
            "",
            "    fields = kdp_record_table(opcode, &count);",
            "    if (fields == NULL) {",
            "        return false;",
            "    }",
            "    return kdp_record_span(buf, len, fields, count, &end) == (int)KDP_RECORD_OK &&",
            "           end == len;",
            "}",
            "",
        ]
    )
    return lines


def _extension_length_expr(row):
    """C expression for a known extension's pinned payload byte count.

    A TLV record row has no such expression: its extent is not inside the payload
    at all, so asking for one is the out-of-bounds read this projection refuses
    rather than writes.
    """
    if row.blob == BLOB_NONE:
        return f"{row.fixed}U"
    if row.blob == BLOB_CONST:
        return f"{row.total_fixed}U"
    if row.blob == BLOB_TLV:
        raise PinUnusable(
            f"{row.name}: a TLV record payload carries no length field, and its extent "
            "comes from the flagged walk's length byte, not from a payload offset"
        )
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


def _emit_extension_helpers(extension, record_rows):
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
        key = (
            "tlv"
            if row.is_record
            else (row.blob != BLOB_NONE, row.needed, _extension_length_expr(row))
        )
        groups.setdefault(key, []).append(row)
    for key, group in groups.items():
        for row in group:
            lines.append(f"    case {row.enum_name}: /* {row.layout_comment} */")
        if key == "tlv":
            lines.append(
                "        /* A record has no length field inside it: its extent IS the flagged"
            )
            lines.append(
                "         * walk's u8 length byte, so this (flag-clear) walk cannot compute it."
            )
            lines.append(
                "         * Refused by name rather than guessed, which is what keeps the rest of"
            )
            lines.append("         * the frame in sync. */")
            lines.append("        (void)payload;")
            lines.append("        (void)available;")
            lines.append("        return false;")
            continue
        _variable, needed, expression = key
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


def _tlv_guard(record_rows):
    """The record arm of the flagged walk: emitted only when records exist.

    A record's extent IS the length byte just read, so the walk is verified to
    land exactly on it instead of trusting the byte for a value's length. The
    table check below stays for fixed-payload extension ops.
    """
    if not record_rows:
        return []
    return [
        "    if (kdp_extension_is_tlv(opcode)) {",
        "        /* The record's extent is this length byte, so the walk must land",
        "         * exactly on it: a truncated triple is refused, never skipped. */",
        "        if (!kdp_record_span_ok(opcode, payload + 1U, declared)) {",
        "            return false;",
        "        }",
        "        *out_length = 1U + declared;",
        "        return true;",
        "    }",
    ]


def _emit_length_walk(all_rows, constants, extension, record_rows):
    """Both KDP v0.0.1 walks, plus the legacy single-walk export."""
    version = constants["GFX_WIRE_VERSION"]
    header_bytes = constants["GFX_WIRE_HEADER_BYTES"]
    flags_offset = constants["GFX_WIRE_HDR_FLAGS"]
    flag = constants["GFX_KDP_EXT_FLAG"]
    ext_min = constants["GFX_KDP_EXT_MIN_OPCODE"]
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
        "/* The range boundary, spelled as the pin spells it (GFX_KDP_EXT_MIN_OPCODE)\n"
        " * and deliberately NOT an enum member: the opcode enum above is exactly the\n"
        " * pin's op rows, and 0xC0 is already an op (input_desc). A boundary that\n"
        " * shared an enum row with an op would make 'count the rows' unanswerable. */",
        f"#define KDP_OP_EXTENSION_FIRST 0x{ext_min:02X}U",
        "/* The CRC's first covered byte is selected by that same flag, so the flag bit",
        " * cannot be flipped under a CRC-valid frame: a flagged frame's CRC covers the",
        " * 6-byte header as well, a flag-clear frame's CRC covers the payload only. That",
        " * supersedes 'the header is outside the CRC' above, which is the flag-clear",
        " * rule. The receiver canonicalises chunk_index/chunk_count to (0, 1) on the",
        " * reassembled frame before verifying, because chunking is the transport's and",
        " * the CRC is the codec's.",
        " */",
        "#define KDP_CRC_OFFSET(flags) \\",
        "    (((flags) & (uint8_t)KDP_FLAG_EXTENSIONS) != 0U ? 0U : (size_t)KDP_WIRE_HEADER_BYTES)",
        "",
    ]
    lines += _emit_core_length_walk(all_rows)
    lines += _emit_extension_helpers(extension, record_rows)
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
            *_tlv_guard(record_rows),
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
    record_rows = [row for row in all_rows if row.is_record]
    # Before deriving a single line: the numbers this projection would write must
    # be the ones the pin's own generator published, name for name.
    cross_check_pin_macros(all_rows)
    head = [
        "/* SPDX-License-Identifier: BSD-3-Clause */",
        "/* GENERATED from tools/check_generated.py - do not edit by hand.",
        " *",
        " * Provenance: the wire op surface below is derived from the vendored",
        f" * kin-graphics tree {vendored}/, pinned commit",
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
        " * #included by src/kdp_protocol.h (firmware) and desktop/kdp_decoder.h",
        " * (desktop client): one table, shared by both ends of the wire.",
        " *",
        " * Core opcodes 0x00-0xBF keep their frozen lengths in both dialect walks.",
        " * KDP v0.0.1 declares the extension walk in the pin: header flags bit 0 makes",
        " * 0xC0+ ops carry a generated u8 payload length, checked against the table for",
        " * a known op and used to skip an unknown one. With the bit clear the extension",
        " * range is CLOSED. kdp_op_payload_length_dialect() implements both walks;",
        " * kdp_frame_op_payload_length() reads the flag from a 6-byte frame header.",
        " * The four-argument kdp_op_payload_length() is the legacy flagged-channel",
        " * wrapper this template's existing clients still call.",
        " *",
        " * No C source in this repository spells a payload length, a field offset, a CRC",
        " * range, a record id or a wire version: they are projected from the same rows",
        " * (KDP_OP_<NAME>_PAYLOAD, KDP_OP_<NAME>_<FIELD>_OFF, KDP_CRC_OFFSET,",
        " * KDP_RECORD_<NAME>_ID_<FIELD> and KDP_OP_<NAME>_FIELD_COUNT), and each of",
        " * them is cross-checked name by name against the pin's own GFX_OP_*_PAYLOAD /",
        " * _OFF / _FIELD_COUNT / _ID_* macros, so a derivation that disagrees with the",
        " * pin's generator fails by name instead of writing a different wire.",
        " *",
        " * A record op (blob kind TLV: `state_core`, `state_host`, and whatever carries",
        " * an IMU or a world state later) has no fixed fields and no in-payload length:",
        " * its extent IS the flagged walk's u8 length byte. kdp_record_next() walks",
        " * it, skips an id the table does not declare by that id's own width, and",
        " * refuses a known id whose declared width disagrees with the table.",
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
    body += _emit_payload_table(all_rows)
    body += _emit_field_offsets(all_rows)
    body += _emit_record_ids(record_rows)
    body += _emit_record_machinery()
    if record_rows:
        body += _emit_record_tables(record_rows)
    body += _emit_op_names(all_rows)
    body += _emit_length_walk(all_rows, constants, extension, record_rows)
    body += ["", "#endif"]
    return "\n".join(head + body) + "\n"


# ---------------------------------------------------------------------------
# platform/wasm/player_api.h
# ---------------------------------------------------------------------------
LOCAL_BEGIN = (
    "/* >>> LOCAL ADDITIONS - hand-written source:"
    " platform/wasm/player_api.local.inc.\n"
    " * Everything above this marker is the pinned kin-graphics ops_abi.h verbatim. */"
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
        f" * kin-graphics guest ABI header {OPS_ABI},",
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
        "# copied verbatim from kin-graphics at commit",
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
# The v8 creative GUEST (leafOS v0.37.1, 02d48dd):
# src/generated/guest_wasm.inc, src/generated/leafos_symbols.c and
# src/generated/albatross_symbols.c
#
# The guest draws by CALLING DOORS on an adopted core; it does not emit a byte
# stream the host replays. Three artefacts come out of ONE pinned module:
#
#   guest_wasm.inc        the guest's bytes as C, plus the abi and the memory
#                         limits the derivation reads out of those same bytes.
#   leafos_symbols.c      the NativeSymbol[] WAMR binds module "leafos" with:
#                         79 doors (74 core imports + 5 host helpers) and the
#                         refused names. The shipped guest imports 27 of them.
#   albatross_symbols.c   the three host-projection doors the shipped PLAYING
#                         page imports from module "albatross" instead: the two
#                         signed-seconds reads and the one play/pause flip. They
#                         stay out of the 79-door handshake table so a guest that
#                         does not use them keeps the same ABI.
#
# Nothing here trusts a download. The guest bytes are checked against the pin
# JSON's own size and sha256; the pin's abi, memory limits and import list are
# re-derived from the module's sections; and every signature the table hands
# WAMR is cross-checked against BOTH the pin's generated AS facade (what the
# guest compiled against) and the C declaration WAMR will actually call.
# ---------------------------------------------------------------------------
LEAFOS_DIR = REPO_ROOT / "third_party" / "leafos"
SKETCH_API = LEAFOS_DIR / "tools" / "sketch-api.json"
SKETCH_FACADE = LEAFOS_DIR / "src" / "generated" / "sketch.generated.ts"
LEAFOS_WASM_H = LEAFOS_DIR / "include" / "leafos" / "leafos_wasm.h"
LEAFOS_ABI_H = LEAFOS_DIR / "include" / "leafos" / "leafos_abi.generated.h"
ADOPT_WASM = LEAFOS_DIR / "dist" / "leafos-creative.wasm"
ADOPT_PIN = LEAFOS_DIR / "dist" / "leafos-creative.pin.json"
CORE_WASM = LEAFOS_DIR / "dist" / "leafos-core.wasm"
CORE_PIN = LEAFOS_DIR / "dist" / "leafos-core.pin.json"
ADOPT_INC = REPO_ROOT / "src" / "generated" / "guest_wasm.inc"
CORE_INC = REPO_ROOT / "src" / "generated" / "leafos_core_wasm.inc"
SYMBOLS_C = REPO_ROOT / "src" / "generated" / "leafos_symbols.c"
ALBATROSS_SYMBOLS_C = REPO_ROOT / "src" / "generated" / "albatross_symbols.c"
# This template's own header: it declares the seven leafos host helpers, the
# core-door bridge entry and the three albatross doors, because leafOS no
# longer ships a C bridge of its own.
CREATIVE_GUEST_H = REPO_ROOT / "src" / "creative_guest.h"

# The ONLY non-leafos import module the device binds. The six names and their
# signatures come from the pinned guest's own import section; the generator
# refuses every other name, every other signature and every other foreign
# module. The three ping-pong doors are bound here as named refusals because
# this image compiles no noctilio transport (src/creative_guest.c).
ALBATROSS_MODULE = "albatross"
ALBATROSS_DOORS = (
    "alb_as_media_duration",
    "alb_as_media_position",
    "alb_as_toggle",
    "alb_as_pingpong_start",
    "alb_as_pingpong_stop",
    "alb_as_pingpong_status",
)
ALBATROSS_SIGNATURES = {
    "alb_as_media_duration": "()i",
    "alb_as_media_position": "()i",
    "alb_as_toggle": "()i",
    "alb_as_pingpong_start": "(ii)i",
    "alb_as_pingpong_stop": "()i",
    "alb_as_pingpong_status": "()i",
}

# wasm's value types in WAMR's signature letters (wasm_export.h: 'i' i32,
# 'I' i64, 'f' f32, 'F' f64). A door argument that is none of these has no
# letter, and that is a refusal rather than a guess.
_WASM_VALUE_LETTERS = {0x7F: "i", 0x7E: "I", 0x7D: "f", 0x7C: "F"}
# The AS facade spells the same types, and `u32` is i32 on the wire (a wasm32
# export cannot carry a u32), exactly as the pin's own generator documents.
_AS_TYPE_LETTERS = {"i32": "i", "u32": "i", "i64": "I", "f32": "f", "f64": "F"}


def _uleb(blob, at):
    """One unsigned LEB128 and the position after it (wasm's own encoding)."""
    value = 0
    shift = 0
    while True:
        if at >= len(blob):
            raise PinUnusable("guest wasm: truncated LEB128")
        byte = blob[at]
        at += 1
        value |= (byte & 0x7F) << shift
        if byte & 0x80 == 0:
            return value, at
        shift += 7
        if shift > 35:
            raise PinUnusable("guest wasm: LEB128 longer than 5 bytes")


def _wasm_signature(params, results):
    """A function type as WAMR's signature string: 'i' i32, 'I' i64, ...

    A void result carries NO letter after the ')', which is what WAMR's own
    check_symbol_signature reads (it only looks for a result letter when the
    wasm type has one).
    """
    letters = "".join(_WASM_VALUE_LETTERS.get(kind, "?") for kind in params)
    if "?" in letters:
        raise PinUnusable(f"guest wasm: a parameter type is not i32/i64/f32/f64 ({params})")
    if not results:
        return f"({letters})"
    if len(results) != 1 or results[0] not in _WASM_VALUE_LETTERS:
        raise PinUnusable(f"guest wasm: an unbindable result type ({results})")
    return f"({letters}){_WASM_VALUE_LETTERS[results[0]]}"


def _guest_wasm_facts(blob):
    """The module's own import/export/memory facts, read from its sections.

    The pin JSON states all three, and this gate must not take them on trust:
    a swapped or hand-edited module whose JSON was edited to match would
    otherwise hand WAMR a table built for a different guest.
    """
    if blob[:4] != b"\x00asm" or len(blob) < 8:
        raise PinUnusable("guest wasm: not a wasm module (no \\0asm magic)")
    if blob[4:8] != b"\x01\x00\x00\x00":
        raise PinUnusable("guest wasm: not wasm binary version 1")
    types = []
    imports = []
    exports = []
    memory = None
    at = 8
    while at < len(blob):
        section = blob[at]
        at += 1
        size, at = _uleb(blob, at)
        end = at + size
        if end > len(blob):
            raise PinUnusable(f"guest wasm: section {section} overruns the module")
        if section == 1:
            count, pos = _uleb(blob, at)
            for _ in range(count):
                if blob[pos] != 0x60:
                    raise PinUnusable("guest wasm: a type is not a function type")
                pos += 1
                nparams, pos = _uleb(blob, pos)
                params = list(blob[pos : pos + nparams])
                pos += nparams
                nresults, pos = _uleb(blob, pos)
                results = list(blob[pos : pos + nresults])
                pos += nresults
                types.append((params, results))
        elif section == 2:
            count, pos = _uleb(blob, at)
            for _ in range(count):
                length, pos = _uleb(blob, pos)
                module = blob[pos : pos + length].decode("utf-8")
                pos += length
                length, pos = _uleb(blob, pos)
                name = blob[pos : pos + length].decode("utf-8")
                pos += length
                kind = blob[pos]
                pos += 1
                if kind != 0:
                    raise PinUnusable(
                        f"guest wasm: {module}.{name} is not a function import; the "
                        "device binds functions and nothing else"
                    )
                index, pos = _uleb(blob, pos)
                if index >= len(types):
                    raise PinUnusable(f"guest wasm: {module}.{name} names no known type")
                params, results = types[index]
                imports.append((module, name, _wasm_signature(params, results)))
        elif section == 5:
            count, pos = _uleb(blob, at)
            if count != 1:
                raise PinUnusable(f"guest wasm: {count} memories; the device binds one")
            flags = blob[pos]
            pos += 1
            initial, pos = _uleb(blob, pos)
            maximum = None
            if flags & 0x01:
                maximum, pos = _uleb(blob, pos)
            memory = (initial, maximum)
        elif section == 7:
            count, pos = _uleb(blob, at)
            for _ in range(count):
                length, pos = _uleb(blob, pos)
                exports.append(blob[pos : pos + length].decode("utf-8"))
                pos += length
                pos += 1  # the export kind
                _index, pos = _uleb(blob, pos)
        at = end
    return {"imports": imports, "exports": exports, "memory": memory}


def _adopted_guest():
    """The pinned guest bytes, its pin, and the facts read out of the bytes."""
    try:
        blob = ADOPT_WASM.read_bytes()
        pin = json.loads(ADOPT_PIN.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"third_party/leafos/dist: {error}") from error
    digest = hashlib.sha256(blob).hexdigest()
    if len(blob) != pin.get("wasmBytes") or digest != pin.get("wasmSha256"):
        raise PinUnusable(
            "third_party/leafos/dist/leafos-creative.wasm disagrees with its pin: "
            f"{len(blob)} B / {digest}, pin says {pin.get('wasmBytes')} B / "
            f"{pin.get('wasmSha256')}"
        )
    facts = _guest_wasm_facts(blob)
    declared = sorted(pin.get("imports") or [])
    actual = sorted(f"{module}.{name}" for module, name, _signature in facts["imports"])
    if declared != actual:
        raise PinUnusable(
            "leafos-creative.pin.json: the pin's import list is not the module's "
            f"(pin {len(declared)}, module {len(actual)})"
        )
    if sorted(pin.get("exports") or []) != sorted(facts["exports"]):
        raise PinUnusable("leafos-creative.pin.json: the pin's export list is not the module's")
    pinned_memory = pin.get("memory") or {}
    if facts["memory"] is None:
        raise PinUnusable("guest wasm: the module declares no memory")
    initial, maximum = facts["memory"]
    if (initial, maximum) != (pinned_memory.get("initialPages"), pinned_memory.get("maximumPages")):
        raise PinUnusable(
            "leafos-creative.pin.json: the pin's memory limits are not the module's "
            f"({initial}/{maximum} in the bytes)"
        )
    if maximum != initial or pinned_memory.get("fixed") is not True:
        # memory.grow is what makes WAMR MOVE linear memory, which is exactly why
        # the five pointer-retaining doors are refused. A guest whose memory can
        # grow is refused here rather than at the first stale offset.
        raise PinUnusable(
            f"guest wasm: memory is {initial}/{maximum} pages and not FIXED; a guest "
            "whose linear memory may move cannot be adopted"
        )
    return blob, pin, facts


def _adopted_core():
    """The pinned core wasm bytes, its pin, and the facts read out of the bytes.

    The core module is the freestanding leafOS core: zero imports, one memory,
    and the published export surface the guest's doors are bridged to. Both
    the size/sha256 and the import list are re-derived from the bytes, so a
    swapped module or a hand-edited pin fails here by name.
    """
    try:
        blob = CORE_WASM.read_bytes()
        pin = json.loads(CORE_PIN.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"third_party/leafos/dist: {error}") from error
    digest = hashlib.sha256(blob).hexdigest()
    if len(blob) != pin.get("wasmBytes") or digest != pin.get("wasmSha256"):
        raise PinUnusable(
            "third_party/leafos/dist/leafos-core.wasm disagrees with its pin: "
            f"{len(blob)} B / {digest}, pin says {pin.get('wasmBytes')} B / "
            f"{pin.get('wasmSha256')}"
        )
    facts = _guest_wasm_facts(blob)
    if facts["imports"]:
        raise PinUnusable(
            "leafos-core.wasm: the core must stay freestanding (zero imports); the module "
            f"imports {sorted(f'{m}.{n}' for m, n, _s in facts['imports'])}"
        )
    if sorted(pin.get("exports") or []) != sorted(facts["exports"]):
        raise PinUnusable("leafos-core.pin.json: the pin's export list is not the module's")
    if facts["memory"] is None:
        raise PinUnusable("leafos-core.wasm: the module declares no memory")
    return blob, pin, facts


def _sketch_facade_signatures():
    """The 79 wasm signatures, from the pin's generated AS facade.

    sketch-api.json declares every door's parameters but NOT the five host
    helpers' return type (they are host imports; the pin records no result for
    them). The facade is what the guest actually compiled against -- asc emits
    the import type from the declaration below -- so it is the one authority
    that states all 81 signatures, and it is generated from that same JSON by
    the pin's own tools/gen-sketch-bindings.mjs.
    """
    try:
        text = SKETCH_FACADE.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{SKETCH_FACADE.relative_to(REPO_ROOT)}: {error}") from error
    pattern = re.compile(
        r'@external\("([\w]+)",\s*"(\w+)"\)\s*\n\s*declare function \w+\(([^)]*)\)'
        r"\s*(?::\s*(\w+))?;"
    )
    found = {}
    for module, name, params, result in pattern.findall(text):
        if module != "leafos":
            raise PinUnusable(f"{name}: the facade imports it from module {module!r}")
        letters = []
        for param in (piece.strip() for piece in params.split(",")):
            if not param:
                continue
            kind = param.split(":")[-1].strip()
            if kind not in _AS_TYPE_LETTERS:
                raise PinUnusable(f"{name}: parameter type {kind!r} has no wasm letter")
            letters.append(_AS_TYPE_LETTERS[kind])
        tail = ""
        if result is not None and result != "void":
            if result not in _AS_TYPE_LETTERS:
                raise PinUnusable(f"{name}: result type {result!r} has no wasm letter")
            tail = _AS_TYPE_LETTERS[result]
        found[name] = "(" + "".join(letters) + ")" + tail
    return found


def _c_door_declarations(path, exported):
    """name -> (return type, [parameter types]) for one header's lk_wasm_* doors.

    These are the C functions WAMR will CALL. A declaration whose arity or
    return kind disagrees with the wasm type is a crash at the first door call,
    not a compile error, so it is checked here by name. `exported` selects the
    pinned leafos header (every door carries LK_WASM_EXPORT) or this template's
    own host-helper header (plain prototypes).
    """
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{path.relative_to(REPO_ROOT)}: {error}") from error
    text = re.sub(r"/\*[\s\S]*?\*/", " ", text)
    text = re.sub(r"//[^\n]*", " ", text)
    prefix = r"LK_WASM_EXPORT\s+" if exported else ""
    pattern = re.compile(prefix + r"([A-Za-z_][\w\s\*]*?)\b(lk_wasm_\w+)\s*\(([^;{]*?)\)\s*;")
    found = {}
    for result, name, params in pattern.findall(text):
        inside = params.strip()
        args = [] if inside in ("", "void") else [a.strip() for a in inside.split(",")]
        found[name] = (result.strip(), args)
    return found


def _leafos_door_table():
    """The 86-door table and the refused names, cross-checked against the pin.

    Three authorities, and a disagreement between any two is a refusal:

      sketch-api.json            the door surface: names, parameters, cArity,
                                 the blob marker, the refused list, the abi and
                                 the module name.
      sketch.generated.ts        the wasm signature of every door (see
                                 _sketch_facade_signatures).
      leafos-core.wasm + its pin every core door must be a published export of
                                 the freestanding core, and no host helper may
                                 be one. leafos_wasm.h still names the door's
                                 declared result kind (i32/u32/void).
    """
    try:
        api = json.loads(SKETCH_API.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"{SKETCH_API.relative_to(REPO_ROOT)}: {error}") from error
    module = api.get("module")
    if not isinstance(module, str) or not module:
        raise PinUnusable("sketch-api.json: no import module name")
    abi = api.get("abi")
    core_rows = api.get("imports") or []
    host_rows = api.get("hostImports") or []
    refused = api.get("refusedDoors") or []
    if not isinstance(refused, list) or not refused:
        raise PinUnusable(
            "sketch-api.json: no refusedDoors; an empty refusal list is a claim nothing checks"
        )
    facade = _sketch_facade_signatures()
    declarations = _c_door_declarations(LEAFOS_WASM_H, exported=True)
    host_declarations = _c_door_declarations(CREATIVE_GUEST_H, exported=False)
    _core_blob, _core_pin, core_facts = _adopted_core()
    published = set(core_facts["exports"])

    doors = []
    for kind, rows in (("core", core_rows), ("host", host_rows)):
        for row in rows:
            name = row.get("export")
            if not isinstance(name, str) or not name.startswith("lk_wasm_"):
                raise PinUnusable(f"sketch-api.json: {name!r} is not an lk_wasm_* door")
            if name not in facade:
                raise PinUnusable(f"{name}: the pin's AS facade declares no such extern")
            signature = facade[name]
            params = row.get("externParams") or []
            letters = "".join(_AS_TYPE_LETTERS[type_name] for _param, type_name in params)
            if signature[: signature.index(")") + 1] != f"({letters})":
                raise PinUnusable(
                    f"{name}: sketch-api.json declares {len(params)} parameter(s), the "
                    f"facade's signature {signature} is not that many"
                )
            blob = row.get("kind") == "blob"
            if blob and [p[0] for p in params[:2]] != ["ptr", "len"]:
                raise PinUnusable(
                    f"{name}: a blob door must lead with (ptr, len), pin declares "
                    f"{[p[0] for p in params[:2]]}"
                )
            if kind == "core":
                if name not in declarations:
                    raise PinUnusable(
                        f"{name}: a core door must be an LK_WASM_EXPORT in leafos_wasm.h "
                        "(the published core export it is bridged to)"
                    )
                if name not in published:
                    raise PinUnusable(
                        f"{name}: a core door must be a published export of "
                        "third_party/leafos/dist/leafos-core.wasm"
                    )
                result, args = declarations[name]
                if len(args) != len(params):
                    raise PinUnusable(
                        f"{name}: leafos_wasm.h declares {len(args)} parameter(s), the door "
                        f"table {len(params)}"
                    )
                for arg in args:
                    if arg.split()[0] not in ("int32_t", "uint32_t", "void", "int"):
                        raise PinUnusable(
                            f"{name}: leafos_wasm.h parameter {arg!r} is not a 32-bit word; "
                            "WAMR passes i32 and nothing else here"
                        )
                declared_void = result == "void"
                door_void = signature.endswith(")")
                if declared_void != door_void:
                    raise PinUnusable(
                        f"{name}: leafos_wasm.h returns {result!r} but the wasm signature "
                        f"{signature} disagrees about the result"
                    )
            else:
                if name in declarations or name in published:
                    raise PinUnusable(
                        f"{name}: a host helper must not also be a leafos core export"
                    )
                if name not in host_declarations:
                    raise PinUnusable(
                        f"{name}: a host helper must be declared in creative_guest.h "
                        "(the function this device implements)"
                    )
                result, args = host_declarations[name]
                if len(args) != len(params):
                    raise PinUnusable(
                        f"{name}: creative_guest.h declares {len(args)} parameter(s), the "
                        f"door table {len(params)}"
                    )
            doors.append((name, signature, kind, result, blob))

    names = [row[0] for row in doors]
    if len(set(names)) != len(names):
        raise PinUnusable("sketch-api.json: one door is declared twice")
    if len(set(refused)) != len(refused):
        raise PinUnusable("sketch-api.json: one refused door is named twice")
    for name in refused:
        if name in names:
            raise PinUnusable(f"{name}: a refused door cannot also be a door the guest is offered")
        if name not in declarations:
            raise PinUnusable(
                f"{name}: refusedDoors must name a real LK_WASM_EXPORT in leafos_wasm.h"
            )
        if name not in published:
            raise PinUnusable(f"{name}: refusedDoors must name a real export in leafos-core.wasm")
    # LK_WASM_ABI carries the door COUNT in its low half: a door added or removed
    # without bumping it is an arithmetic disagreement, not a guest discovering it
    # at the first call.
    if not isinstance(abi, int) or abi <= 0:
        raise PinUnusable(f"sketch-api.json: abi {abi!r} is not one positive i32")
    if abi & 0xFFFF != len(doors):
        raise PinUnusable(
            f"sketch-api.json: abi {abi} counts {abi & 0xFFFF} door(s), the table has {len(doors)}"
        )
    try:
        header = LEAFOS_ABI_H.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{LEAFOS_ABI_H.relative_to(REPO_ROOT)}: {error}") from error
    declared_abi = re.search(r"#define\s+LK_WASM_ABI\s+(\d+)", header)
    if not declared_abi:
        raise PinUnusable("leafos_abi.generated.h: no LK_WASM_ABI to compare the pin's abi with")
    if int(declared_abi.group(1)) != abi:
        raise PinUnusable(
            f"leafos_abi.generated.h: LK_WASM_ABI is {declared_abi.group(1)}, "
            f"sketch-api.json says {abi}"
        )
    # The slot count the host caches bridged core doors in (creative_guest.h).
    try:
        guest_header = CREATIVE_GUEST_H.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{CREATIVE_GUEST_H.relative_to(REPO_ROOT)}: {error}") from error
    slots = re.search(r"#define\s+CREATIVE_GUEST_CORE_DOOR_SLOTS\s+(\d+)U?", guest_header)
    if not slots:
        raise PinUnusable(
            "creative_guest.h: no CREATIVE_GUEST_CORE_DOOR_SLOTS to bound the bridge cache"
        )
    core_count = sum(1 for row in doors if row[2] == "core")
    if core_count > int(slots.group(1)):
        raise PinUnusable(
            f"creative_guest.h: {core_count} core doors exceed the {slots.group(1)} bridge slots"
        )
    return {
        "module": module,
        "abi": abi,
        "doors": doors,
        "refused": list(refused),
    }


def derive_guest_wasm():
    """src/generated/guest_wasm.inc: the adopted guest as C bytes.

    Same shape as every other generated C array here, and for the same reason:
    the device cannot open a file and must not fetch an unpinned sketch at boot,
    so the bytes the host test instantiates are the bytes flashed in the image.
    The abi and the memory limits beside them are the pin's claims RE-DERIVED
    from these bytes, so no C source spells an ABI or a page count by hand.
    """
    blob, pin, facts = _adopted_guest()
    table = _leafos_door_table()
    digest = hashlib.sha256(blob).hexdigest()
    if pin.get("abi") != table["abi"]:
        raise PinUnusable(
            f"leafos-creative.pin.json: abi {pin.get('abi')} is not the door table's {table['abi']}"
        )
    if pin.get("module") != table["module"]:
        raise PinUnusable(
            f"leafos-creative.pin.json: module {pin.get('module')!r} is not the door table's "
            f"{table['module']!r}"
        )
    by_name = {name: signature for name, signature, _kind, _result, _blob in table["doors"]}
    refused = set(table["refused"])
    albatross_seen = []
    for module, name, signature in facts["imports"]:
        if module == ALBATROSS_MODULE:
            if name not in ALBATROSS_DOORS:
                raise PinUnusable(
                    f"guest wasm: imports {module}.{name}, which is not one of the "
                    f"the named Albatross doors {ALBATROSS_DOORS}"
                )
            if signature != ALBATROSS_SIGNATURES[name]:
                raise PinUnusable(
                    f"guest wasm: imports {module}.{name} as {signature}, the host "
                    f"projection declares {ALBATROSS_SIGNATURES[name]}"
                )
            albatross_seen.append(name)
            continue
        if module != table["module"]:
            raise PinUnusable(
                f"guest wasm: imports from module {module!r}, not {table['module']!r} "
                f"or the one named exception {ALBATROSS_MODULE!r}"
            )
        if name in refused:
            raise PinUnusable(
                f"guest wasm: imports the REFUSED door {name}; a guest that binds by "
                "pointer is device-incompatible"
            )
        if name not in by_name:
            raise PinUnusable(f"guest wasm: imports {name}, which no door in the table declares")
        if by_name[name] != signature:
            raise PinUnusable(
                f"guest wasm: imports {name} as {signature}, the door table declares "
                f"{by_name[name]}"
            )
    if sorted(albatross_seen) != sorted(ALBATROSS_DOORS):
        raise PinUnusable(
            f"guest wasm: Albatross imports {sorted(albatross_seen)}, the shipped "
            f"player declares {sorted(ALBATROSS_DOORS)}"
        )
    initial, maximum = facts["memory"]
    rows = []
    for at in range(0, len(blob), 16):
        rows.append("    " + ", ".join(f"0x{byte:02X}U" for byte in blob[at : at + 16]) + ",")
    header = [
        "/* GENERATED from tools/check_generated.py - do not edit by hand. */",
        "/* Provenance: third_party/leafos/dist/leafos-creative.pin.json, the",
        f" * {pin.get('artefact')} of {pin.get('repo')} {pin.get('tag')}; sha256 {digest}.",
        " *",
        " * The creative GUEST: it draws by CALLING DOORS on the core wasm, so this",
        " * array is instantiated (src/creative_guest.c) beside the pinned core",
        " * module (src/generated/leafos_core_wasm.inc), not replayed. It is the",
        " * DEFAULT UI's module (src/ui_source_as.c).",
        " *",
        " * The abi, the page count and the import count below are re-derived from",
        " * these bytes on every check_generated run, so a swapped module and a",
        " * matching-looking pin fail this gate by name.",
        " */",
        "#ifndef AP510_GENERATED_GUEST_WASM_INC",
        "#define AP510_GENERATED_GUEST_WASM_INC",
        "",
        "#include <stdint.h>",
        "",
        f"#define LEAFOS_ADOPT_WASM_BYTES {len(blob)}U",
        f'#define LEAFOS_ADOPT_WASM_SHA256 "{digest}"',
        f"#define LEAFOS_ADOPT_ABI {table['abi']}U",
        f"#define LEAFOS_ADOPT_MEMORY_PAGES {initial}U",
        f"#define LEAFOS_ADOPT_MEMORY_MAX_PAGES {maximum}U",
        f"#define LEAFOS_ADOPT_IMPORT_COUNT {len(facts['imports'])}U",
        "",
        "static const uint8_t g_leafos_adopt_wasm[LEAFOS_ADOPT_WASM_BYTES] = {",
        *rows,
        "};",
        "",
        "#endif /* AP510_GENERATED_GUEST_WASM_INC */",
        "",
    ]
    return "\n".join(header)


def derive_core_wasm():
    """src/generated/leafos_core_wasm.inc: the pinned core wasm as C bytes.

    The core module is the freestanding leafOS state machine. The device cannot
    open a file and must not fetch an unpinned module at boot, so the bytes the
    host test instantiates are the bytes flashed in the image. The import count,
    export count and memory pages beside them are re-derived from these bytes.
    """
    blob, pin, facts = _adopted_core()
    table = _leafos_door_table()
    digest = hashlib.sha256(blob).hexdigest()
    initial, maximum = facts["memory"]
    rows = []
    for at in range(0, len(blob), 16):
        rows.append("    " + ", ".join(f"0x{byte:02X}U" for byte in blob[at : at + 16]) + ",")
    header = [
        "/* GENERATED from tools/check_generated.py - do not edit by hand. */",
        "/* Provenance: third_party/leafos/dist/leafos-core.pin.json, the",
        f" * leafos-core.wasm of {pin.get('repo')} {pin.get('tag')}; sha256 {digest}.",
        " *",
        " * The freestanding leafOS CORE wasm: zero imports, one linear memory, the",
        " * published export surface the guest's `leafos` imports are bridged to by",
        " * src/creative_guest.c. The core wasm carries no lk_wasm_abi export: the",
        " * handshake number is the door table's ABI (tools/sketch-api.json, 524374),",
        " * emitted below as LEAFOS_CORE_ABI.",
        " *",
        " * The import count, export count and memory pages below are re-derived",
        " * from these bytes on every check_generated run, so a swapped module and",
        " * a matching-looking pin fail this gate by name.",
        " */",
        "#ifndef AP510_GENERATED_LEAFOS_CORE_WASM_INC",
        "#define AP510_GENERATED_LEAFOS_CORE_WASM_INC",
        "",
        "#include <stdint.h>",
        "",
        f"#define LEAFOS_CORE_WASM_BYTES {len(blob)}U",
        f'#define LEAFOS_CORE_WASM_SHA256 "{digest}"',
        f"#define LEAFOS_CORE_ABI {table['abi']}U",
        f"#define LEAFOS_CORE_WASM_IMPORT_COUNT {len(facts['imports'])}U",
        f"#define LEAFOS_CORE_WASM_EXPORT_COUNT {len(facts['exports'])}U",
        f"#define LEAFOS_CORE_WASM_MEMORY_PAGES {initial}U",
        f"#define LEAFOS_CORE_WASM_MEMORY_MAX_PAGES {maximum if maximum is not None else 0}U",
        "",
        "static const uint8_t g_leafos_core_wasm[LEAFOS_CORE_WASM_BYTES] = {",
        *rows,
        "};",
        "",
        "#endif /* AP510_GENERATED_LEAFOS_CORE_WASM_INC */",
        "",
    ]
    return "\n".join(header)


def _leafos_pin_identity():
    """(commit, tag) of the vendored leafos tree, from the generated manifest."""
    try:
        recorded = json.loads(PINS_PATH.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"{PINS_PATH.relative_to(REPO_ROOT)}: {error}") from error
    entry = (recorded.get("pins") or {}).get("leafos") or {}
    commit = entry.get("commit")
    tag = entry.get("tag")
    if not commit:
        raise PinUnusable(f"{PINS_PATH.relative_to(REPO_ROOT)}: no leafos pin recorded")
    return commit, tag or "untagged"


def derive_leafos_symbols():
    """src/generated/leafos_symbols.c: the NativeSymbol[] for module "leafos".

    The pure-WAMR host is C-free: every CORE door is a thin wrapper forwarding
    to the pinned leafos-core.wasm export through creative_guest_core_door()
    (the host owns the core instance; a blob door's guest bytes are staged into
    the core's own scratch first), and every HOST HELPER is the C function
    src/creative_guest.c implements because a guest cannot read the core's
    memory. The table is the FULL 86-door surface (79 core doors + 7 host
    helpers), not the 34 the shipped guest imports: WAMR resolves what the
    module asks for and a guest built against a narrower surface must not need
    a second table here. `.symbol` is the pin's `export` (lk_wasm_*), never the
    AS name -- WAMR resolves an import by its wasm field name.
    """
    table = _leafos_door_table()
    commit, tag = _leafos_pin_identity()
    doors = table["doors"]
    core_count = sum(1 for _n, _s, kind, _r, _b in doors if kind == "core")
    host_count = len(doors) - core_count

    # ONE WRAPPER PER DOOR, and the wrapper is not optional. WAMR's native
    # calling convention puts the exec_env pointer FIRST
    # (wasm_runtime_common.c wasm_runtime_invoke_native: "argv1[j++] = exec_env"
    # before the wasm parameters) and the signature string describes the WASM
    # parameters only. A door registered bare would therefore be handed
    # exec_env as its first argument and every parameter one place to the left.
    wrappers = []
    rows = []
    slot = -1
    for name, signature, kind, declared_result, blob in doors:
        letters = signature[1 : signature.index(")")]
        result = signature[signature.index(")") + 1 :]
        # The wrapper returns the DECLARED C type (int32_t or uint32_t), never a
        # flattened int32_t: a uint32_t door returned as int32_t is a narrowing
        # conversion clang-tidy refuses, and the value is a bit pattern anyway.
        c_result = declared_result
        if c_result not in ("int32_t", "uint32_t", "void"):
            raise PinUnusable(f"{name}: {c_result!r} is not a door return type")
        if (c_result == "void") != (result == ""):
            raise PinUnusable(
                f"{name}: the C declaration returns {c_result} but the wasm signature "
                f"{signature} disagrees"
            )
        n = len(letters)
        params = ", ".join(f"uint32_t arg{i}" for i in range(n))
        formals = "wasm_exec_env_t exec_env" + (f", {params}" if params else "")
        wrapper = f"wasm_door_{name}"
        if kind == "core":
            slot += 1
            inits = ", ".join(f"arg{i}" for i in range(n)) if n else "0U"
            call = f'creative_guest_core_door({slot}U, "{name}", {n}U, argv, {1 if blob else 0})'
            if c_result == "void":
                body = f"(void){call};"
            elif c_result == "uint32_t":
                body = f"return (uint32_t){call};"
            else:
                body = f"return (int32_t){call};"
            source = "core door: bridged to the pinned leafos-core.wasm export"
            lines = [
                f"/* {source} */",
                f"static {c_result} {wrapper}({formals}) {{",
                "    (void)exec_env;",
                f"    uint32_t argv[{max(n, 1)}] = {{{inits}}};",
                f"    {body}",
                "}",
                "",
            ]
        else:
            args = ", ".join(f"(int32_t)arg{i}" for i in range(n))
            forward = f"{name}({args})" if args else f"{name}()"
            body = f"return {forward};" if c_result != "void" else f"{forward};"
            source = "host helper: src/creative_guest.c"
            lines = [
                f"/* {source} */",
                f"static {c_result} {wrapper}({formals}) {{",
                "    (void)exec_env;",
                f"    {body}",
                "}",
                "",
            ]
        wrappers.extend(lines)
        # The cast goes through uintptr_t: a direct function-pointer to
        # object-pointer conversion is not ISO C, and the device build compiles
        # with -Wpedantic -Werror. WAMR's own EXPORT_WASM_API macro does the
        # direct cast; this file cannot afford it.
        rows.append(f'    {{"{name}", (void *)(uintptr_t){wrapper}, "{signature}", NULL}},')
    refused_rows = [f'    "{name}",' for name in table["refused"]]
    count = len(doors)
    return "\n".join(
        [
            "/* SPDX-License-Identifier: BSD-3-Clause */",
            "/* GENERATED from tools/check_generated.py - do not edit by hand.",
            " *",
            f" * Provenance: {SKETCH_API.relative_to(REPO_ROOT)}, the door surface of",
            f" * leafos {tag} at commit {commit}",
            " * (third_party/PINS.json), with every signature cross-checked against",
            f" * {SKETCH_FACADE.relative_to(REPO_ROOT)} (what the guest",
            f" * compiled against), {LEAFOS_WASM_H.relative_to(REPO_ROOT)} (the",
            " * declared result kind) and the published exports of",
            " * third_party/leafos/dist/leafos-core.wasm.",
            " *",
            f" * {count} doors: {core_count} core doors (leafos's own lk_wasm_* wire",
            " * doors, bridged to the core wasm exports by src/creative_guest.c)",
            f" * plus {host_count} HOST HELPERS this device implements (src/creative_guest.c),",
            " * because a guest cannot read the core's memory: the copy-out doors and",
            " * the recorder doors a sketch calls to read the core's state and the",
            " * frame it just drew.",
            " *",
            f" * abi {table['abi']}: the low half IS this count, so a door added or removed",
            " * moves the handshake number in the same edit.",
            " *",
            " * ONE WRAPPER PER DOOR. WAMR's native ABI puts the exec_env pointer first",
            " * and the signature string describes the WASM parameters only, so a door",
            " * registered bare would read exec_env as its first argument. The wrappers",
            " * below are that one-argument shift, generated from the same signatures.",
            " *",
            " * The array is WRITABLE static storage, not const:",
            " * wasm_runtime_register_natives qsorts it in place and keeps the pointer for",
            " * the runtime's life.",
            " *",
            " * Regenerate: python3 tools/check_generated.py --write",
            " * Verify:     python3 tools/check_generated.py",
            " */",
            "#include <stdbool.h>",
            "#include <stddef.h>",
            "#include <stdint.h>",
            "#include <string.h>",
            "",
            "#include <wasm_export.h>",
            "",
            '#include "creative_guest.h"',
            "",
            f'#define LEAFOS_DOOR_MODULE "{table["module"]}"',
            f"#define LEAFOS_DOOR_COUNT {count}U",
            f"#define LEAFOS_REFUSED_COUNT {len(table['refused'])}U",
            "",
            *wrappers,
            "/* One row per door, in the pin's own order so a diff shows a door moving.",
            " * WAMR sorts this array itself. */",
            "/*",
            " * NOLINTBEGIN(performance-no-int-to-ptr): NativeSymbol.func_ptr is a void *",
            " * and a function pointer reaches it through uintptr_t, because a direct",
            " * function-to-object pointer cast is not ISO C and the device build compiles",
            " * with -Wpedantic -Werror. One of the two has to be waived; this is the one",
            " * that leaves the standard C conversion visible, and WAMR's own",
            " * EXPORT_WASM_API macro waives the same thing the other way round.",
            " */",
            "static NativeSymbol g_leafos_doors[LEAFOS_DOOR_COUNT] = {",
            *rows,
            "};",
            "/* NOLINTEND(performance-no-int-to-ptr) */",
            "",
            "/* LK_WASM_EXPORT C symbols a guest must NOT be handed. Four RETAIN a guest",
            " * offset (cover_bind, text_bind, atlas_bind, pack_bind) and WAMR may move",
            " * linear memory on growth, so the offset can go stale; sketch_capture_set",
            " * stages into bridge statics, and the retired fill/stroke doors are",
            " * refused by the pin. Refusing them by name BEFORE instantiate is what",
            " * keeps a device-incompatible guest out of the image instead of drawing",
            " * a wrong picture. */",
            "static const char *const g_leafos_refused[LEAFOS_REFUSED_COUNT] = {",
            *refused_rows,
            "};",
            "",
            "NativeSymbol *leafos_door_table(size_t *count) {",
            "    if (count != NULL) {",
            "        *count = (size_t)LEAFOS_DOOR_COUNT;",
            "    }",
            "    return g_leafos_doors;",
            "}",
            "",
            "const char *leafos_door_module(void) { return LEAFOS_DOOR_MODULE; }",
            "",
            "int32_t leafos_door_abi(void) { return " + str(table["abi"]) + "; }",
            "",
            "size_t leafos_refused_count(void) { return (size_t)LEAFOS_REFUSED_COUNT; }",
            "",
            "const char *leafos_refused_name(size_t index) {",
            "    if (index >= (size_t)LEAFOS_REFUSED_COUNT) {",
            "        return NULL;",
            "    }",
            "    return g_leafos_refused[index];",
            "}",
            "",
            "bool leafos_door_refused(const char *name) {",
            "    size_t i;",
            "",
            "    if (name == NULL) {",
            "        return false;",
            "    }",
            "    for (i = 0U; i < (size_t)LEAFOS_REFUSED_COUNT; ++i) {",
            "        if (strcmp(g_leafos_refused[i], name) == 0) {",
            "            return true;",
            "        }",
            "    }",
            "    return false;",
            "}",
            "",
        ]
    )


def _albatross_door_facts():
    """The pin, bytes and the named doors with their pinned signatures."""
    blob, pin, facts = _adopted_guest()
    found = [
        (name, signature)
        for module, name, signature in facts["imports"]
        if module == ALBATROSS_MODULE
    ]
    if sorted(name for name, _signature in found) != sorted(ALBATROSS_DOORS):
        raise PinUnusable(
            f"guest wasm: Albatross imports {[name for name, _ in found]}, the "
            f"host binds exactly {list(ALBATROSS_DOORS)}"
        )
    for name, signature in found:
        if signature != ALBATROSS_SIGNATURES[name]:
            raise PinUnusable(
                f"{name}: the pinned module imports it as {signature}, the host "
                f"projection declares {ALBATROSS_SIGNATURES[name]}"
            )
    if not pin.get("repo") or not pin.get("tag"):
        raise PinUnusable("leafos-creative.pin.json: no repo or tag for the provenance header")
    return blob, pin, sorted(found)


def derive_albatross_symbols():
    """src/generated/albatross_symbols.c: the six host-projection doors.

    The shipped leafOS PLAYING page imports these from module "albatross",
    outside the 81-door leafos handshake table. WAMR resolves them by field
    name from their OWN module, and their signatures come from the very module
    bytes that guest_wasm.inc carries. The answers are this device's honest
    unbound answers (src/creative_guest.c); no noctilio transport is compiled
    into the firmware image. A fourth name or a second foreign module fails
    this derivation instead of silently gaining a binding.
    """
    blob, pin, doors = _albatross_door_facts()
    digest = hashlib.sha256(blob).hexdigest()
    wrappers = []
    rows = []
    for name, signature in doors:
        wrapper = f"wasm_door_{name}"
        # WAMR passes exec_env first; the signature describes the wasm args.
        # One wrapper per door shifts that argument, including the two int32
        # arguments of alb_as_pingpong_start ((ii)i).
        params = re.fullmatch(r"\((.*)\)i", signature).group(1)
        args = ", ".join(f"(int32_t)arg{i}" for i in range(len(params)))
        formals = "".join(f", uint32_t arg{i}" for i in range(len(params)))
        wrappers.extend(
            [
                "/* src/creative_guest.c: honest unbound answer */",
                f"static int32_t {wrapper}(wasm_exec_env_t exec_env{formals}) {{",
                "    (void)exec_env;",
                f"    return {name}({args});",
                "}",
                "",
            ]
        )
        rows.append(f'    {{"{name}", (void *)(uintptr_t){wrapper}, "{signature}", NULL}},')
    count = len(doors)
    return "\n".join(
        [
            "/* SPDX-License-Identifier: BSD-3-Clause */",
            "/* GENERATED from tools/check_generated.py - do not edit by hand.",
            " *",
            " * Provenance: third_party/leafos/dist/leafos-creative.pin.json, the adopted guest",
            f" * of {pin['repo']} {pin['tag']}; sha256 {digest}.",
            " * The doors below are the guest's ONLY imports outside module",
            ' * "leafos". Their C answers are declared in src/creative_guest.h and',
            " * implemented there as named refusals, not as a device transport.",
            " *",
            " * ONE WRAPPER PER DOOR: WAMR passes exec_env first, while the signature",
            " * string describes only the wasm parameters. The wrapper is that shift.",
            " *",
            " * Regenerate: python3 tools/check_generated.py --write",
            " * Verify:     python3 tools/check_generated.py",
            " */",
            "#include <stdbool.h>",
            "#include <stddef.h>",
            "#include <stdint.h>",
            "#include <string.h>",
            "",
            "#include <wasm_export.h>",
            "",
            '#include "creative_guest.h"',
            "",
            f'#define ALBATROSS_DOOR_MODULE "{ALBATROSS_MODULE}"',
            f"#define ALBATROSS_DOOR_COUNT {count}U",
            "",
            *wrappers,
            "/* One row per import, in the pin's sorted order. WAMR sorts this array. */",
            "/*",
            " * NOLINTBEGIN(performance-no-int-to-ptr): NativeSymbol.func_ptr is a void *",
            " * and a function pointer reaches it through uintptr_t, because a direct",
            " * function-to-object pointer cast is not ISO C and the device build compiles",
            " * with -Wpedantic -Werror.",
            " */",
            "static NativeSymbol g_albatross_doors[ALBATROSS_DOOR_COUNT] = {",
            *rows,
            "};",
            "/* NOLINTEND(performance-no-int-to-ptr) */",
            "",
            "NativeSymbol *albatross_door_table(size_t *count) {",
            "    if (count != NULL) {",
            "        *count = (size_t)ALBATROSS_DOOR_COUNT;",
            "    }",
            "    return g_albatross_doors;",
            "}",
            "",
            "const char *albatross_door_module(void) { return ALBATROSS_DOOR_MODULE; }",
            "",
            "bool albatross_door_named(const char *name) {",
            "    size_t i;",
            "",
            "    if (name == NULL) {",
            "        return false;",
            "    }",
            "    for (i = 0U; i < (size_t)ALBATROSS_DOOR_COUNT; ++i) {",
            "        if (strcmp(g_albatross_doors[i].symbol, name) == 0) {",
            "            return true;",
            "        }",
            "    }",
            "    return false;",
            "}",
            "",
        ]
    )


# ---------------------------------------------------------------------------
# Derivation table, and the local-table cross-check.
# ---------------------------------------------------------------------------
def check_encoder_source():
    """The encoder may own overflow, not the wire: no hand-typed opcodes."""
    source = REPO_ROOT / "src" / "kdp_encoder.c"
    text = source.read_text(encoding="utf-8")
    problems = []
    if '#include "gyrfalcon_ops.h"' not in text:
        problems.append("missing generated emitter header gyrfalcon_ops.h")
    for token in (
        "static void put_u8",
        "static void put_u16",
        "static void put_i16",
        "static void put_u32",
        "static void put_bytes",
        "static bool reserve(",
    ):
        if token in text:
            problems.append(f"hand-written writer survives: {token}")
    for name in set(re.findall(r"KDP_OP_[A-Z0-9_]+", text)):
        if name != "KDP_OP_EXTENSION_FIRST":
            problems.append(f"hand-typed opcode {name}")
    if len(re.findall(r"gfx_emit_\w+", text)) < 20:
        problems.append("fewer than 20 generated emitter calls")
    return problems


def derivations():
    return [
        (OPS_INC, derive_ops_inc),
        (PLAYER_API, derive_player_api),
        (VECTORS[0], lambda: derive_vector(VECTORS[0])),
        (VECTORS[1], lambda: derive_vector(VECTORS[1])),
        (ADOPT_INC, derive_guest_wasm),
        (CORE_INC, derive_core_wasm),
        (SYMBOLS_C, derive_leafos_symbols),
        (ALBATROSS_SYMBOLS_C, derive_albatross_symbols),
        (POWER_CSV, lambda: power_report.render_csv(power_report.schema_report())),
        (POWER_JSON, lambda: power_report.render_json(power_report.schema_report())),
    ]


def check_kdp_fixtures(write: bool) -> bool:
    """Verify or regenerate the fixture corpus through its own generator."""
    command = [
        sys.executable,
        str(REPO_ROOT / "tools" / "kdp_fixtures.py"),
        "--write" if write else "--check",
    ]
    result = subprocess.run(command, cwd=REPO_ROOT, text=True, capture_output=True)
    for stream in (result.stdout, result.stderr):
        for line in stream.splitlines():
            if write or line.startswith("[FAIL]") or "kdp fixtures:" in line:
                print(line)
    if result.returncode != 0:
        print("[FAIL] tests/fixtures/kdp/: generated corpus drifted", file=sys.stderr)
        return False
    print(f"[OK]   tests/fixtures/kdp/ {len(kdp_fixtures.SCENARIOS) * 4} generated files")
    return True


def check(write):
    """Verify (or rewrite) every derivation. Returns a process exit code."""
    try:
        rows()
    except PinUnusable as error:
        print(f"[FAIL] pin: {error}", file=sys.stderr)
        print("check_generated: the pinned inputs are unusable; nothing to verify", file=sys.stderr)
        return 2

    failures = 0
    encoder_problems = check_encoder_source()
    if encoder_problems:
        failures += 1
        print("[FAIL]   src/kdp_encoder.c: not a generated-wire encoder", file=sys.stderr)
        for problem in encoder_problems:
            print(f"         {problem}", file=sys.stderr)
    else:
        print("[OK]   src/kdp_encoder.c: generated emitters only")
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

    fixtures_ok = check_kdp_fixtures(write)
    if not fixtures_ok:
        failures += 1

    if write:
        return 0 if fixtures_ok else 1

    if failures:
        print(f"check_generated: {failures} artefact(s) disagree with the pin", file=sys.stderr)
        return 1
    print(f"check_generated: {len(derivations()) + 1} artefact(s) match the pin")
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
