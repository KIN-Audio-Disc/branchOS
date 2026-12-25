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
        The pinned leafOS v0.41.1 creative guest as C bytes, derived from
        third_party/leafos/dist/leafos-creative.wasm and its pin JSON. The
        device flash and the host WAMR test instantiate the same 104,960 B.
  * src/generated/leafos_core_wasm.inc
        The pinned leafOS v0.41.0 core wasm as C bytes, derived from
        third_party/leafos/dist/leafos-core.wasm and its pin JSON. It has zero
        imports; the host instantiates it in WAMR and bridges the guest's
        leafos imports to its exports.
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
import json
import re
import subprocess
import sys

import kdp_fixtures  # scenario list for the fixture-corpus count
import power_report  # the power schema is generated locally, not from a pin
from check_generated_lib import (  # noqa: F401 - re-exported for importers of this script
    PIN_NAME,
    PINS_PATH,
    REPO_ROOT,
    PinUnusable,
    pin_identity,
    pin_text,
)
from check_generated_lib.guest import (  # noqa: F401 - re-exported derivation family
    ADOPT_INC,
    ADOPT_PIN,
    ADOPT_WASM,
    ALBATROSS_DOORS,
    ALBATROSS_MODULE,
    ALBATROSS_SIGNATURES,
    ALBATROSS_SYMBOLS_C,
    CORE_INC,
    CORE_PIN,
    CORE_WASM,
    CREATIVE_GUEST_H,
    LEAFOS_ABI_H,
    LEAFOS_DIR,
    LEAFOS_WASM_H,
    SKETCH_API,
    SKETCH_FACADE,
    SYMBOLS_C,
    _adopted_core,
    _adopted_guest,
    _albatross_door_facts,
    _c_door_declarations,
    _guest_wasm_facts,
    _leafos_door_table,
    _leafos_pin_identity,
    _sketch_facade_signatures,
    _uleb,
    _wasm_signature,
    derive_albatross_symbols,
    derive_core_wasm,
    derive_guest_wasm,
    derive_leafos_symbols,
)
from check_generated_lib.record_machinery import (  # noqa: F401
    RECORD_MACHINERY,
)
from check_generated_lib.record_machinery import (
    emit_record_machinery as _emit_record_machinery,
)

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
# The generic TLV record walk C template lives in
# check_generated_lib/record_machinery.inc, loaded by
# check_generated_lib/record_machinery.py and re-exported above.
# ---------------------------------------------------------------------------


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
# The v8 creative GUEST derivation family (leafOS v0.37.1, 02d48dd) lives in
# check_generated_lib/guest.py, split at this seam. It is re-exported above and
# wired into derivations() below; this file stays the single orchestration and
# CLI authority.
# ---------------------------------------------------------------------------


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


def check_contract_emitter(write: bool) -> bool:
    """Verify (or regenerate) the ONE contract emitter's C view in this repo.

    The emitted header owns the state_host CRC, TLV walk and mirror used by
    src/creative_guest.c. Its authority is the pinned ops.json plus the host
    pin and pin registry; a hand-edited view fails this row by digest.
    """
    emitter = (
        REPO_ROOT / ".." / ".." / "KIN-AGENTS" / "tools" / "contract-emitter" / "emit.mjs"
    ).resolve()
    command = ["node", str(emitter), "--write" if write else "--check", "--consumer", "branchos"]
    result = subprocess.run(command, cwd=REPO_ROOT, text=True, capture_output=True)
    for stream in (result.stdout, result.stderr):
        for line in stream.splitlines():
            if write or line.startswith("contract-emitter:"):
                print(line)
    if result.returncode != 0:
        print("[FAIL] src/generated/contract_generated.h: emitted view drifted", file=sys.stderr)
        return False
    print("[OK]   src/generated/contract_generated.h: emitted C view matches the pin")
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
    contract_ok = check_contract_emitter(write)
    if not contract_ok:
        failures += 1

    if write:
        return 0 if fixtures_ok and contract_ok else 1

    if failures:
        print(f"check_generated: {failures} artefact(s) disagree with the pin", file=sys.stderr)
        return 1
    print(f"check_generated: {len(derivations()) + 2} artefact(s) match the pin")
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
