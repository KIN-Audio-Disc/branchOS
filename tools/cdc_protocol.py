#!/usr/bin/env python3
"""Single source of truth for the USB CDC line protocol (F-08).

The CDC command/version constants used to live only in the firmware
(src/cdc_protocol.h CDC_PROTOCOL_VERSION, the reply header in
handle_info, and the command literals in the cdc_protocol.c dispatch
wall), while tools/kin_sync.py and the desktop app guessed command
strings and never validated the version — a firmware/tool protocol split
could go undetected (docs/AUDIT_ARCH_DRAFT.md finding F-08).

Everything below is the single definition:

  * CDC_PROTOCOL_VERSION / REPLY_PREFIX / REPLY_INFO — the INFO reply
    header every client must validate byte-for-byte.
  * COMMAND_TABLE — every command name the firmware dispatches, with the
    exact wire bytes and whether the dispatch matches it with strcmp
    (EXACT) or strncmp prefix (PREFIX).
  * PUT_FIELDS / escape_field / build_put_command — the PUT record
    grammar (id|path|title|artist|album|duration_ms|year|track_number)
    and its |\\/\\n/\\r escaping, so a client can never construct a PUT
    line the firmware cannot parse.
  * parse_info_reply / CdcProtocolError — the version assertion both
    tools/kin_sync.py and the desktop app use to fail loudly on drift.

The C header (src/cdc_protocol_ids.h) is generated from this module —
run this file as a script to regenerate it:

    python3 tools/cdc_protocol.py

Idempotent: the header is entirely generated and carries a GENERATED
marker, so running this on a clean checkout produces a zero diff. The
idempotency is pinned by tests/test_arachnid.py (CdcProtocolTests, the
BleIdsGeneratorTests pattern) and the wire bytes are pinned by
tests/test_cdc_protocol.c.
"""

from __future__ import annotations

import pathlib
import sys

# ---------------------------------------------------------------------------
# Protocol version + INFO reply header.
#
# handle_info (src/cdc_protocol.c) replies with exactly
# "KIN|branchOS|1.0.0|<CDC_PROTOCOL_VERSION>". Clients must compare the
# whole line against REPLY_INFO — a prefix, model or version change then
# fails loudly instead of being guessed past.
# ---------------------------------------------------------------------------
CDC_PROTOCOL_VERSION = "2.1"
REPLY_PREFIX = "KIN|branchOS|1.0.0"
REPLY_INFO = f"{REPLY_PREFIX}|{CDC_PROTOCOL_VERSION}"

# ---------------------------------------------------------------------------
# Command names.
#
# The firmware dispatch (src/cdc_protocol.c process()) matches EXACT
# commands with strcmp(line, <wire>) and PREFIX commands with
# strncmp(line, <wire>, <len>) where <len> is len(<wire>). The wire bytes
# below are byte-identical to the current dispatch; changing any of them
# is a wire change and forbidden without a protocol version bump.
# ---------------------------------------------------------------------------
EXACT = "exact"
PREFIX = "prefix"

CMD_PING = "PING"
CMD_INFO = "INFO"
CMD_STORAGE = "STORAGE"
CMD_STATUS = "STATUS"
CMD_PAUSE = "PAUSE"
CMD_STOP = "STOP"
CMD_NEXT = "NEXT"
CMD_PREV = "PREV"
CMD_PLAY = "PLAY"
CMD_SEEK = "SEEK"
CMD_VOLUME = "VOLUME"
CMD_PUT = "PUT "
CMD_DEL = "DEL "
CMD_LIST = "LIST"
CMD_GET = "GET "
CMD_TRACKS = "TRACKS"
CMD_COUNT = "COUNT"
CMD_SCAN = "SCAN"
CMD_RESCAN = "RESCAN"
CMD_MIXTAPE_LIST = "MIXTAPE-LIST"
CMD_MIXTAPE_GET = "MIXTAPE-GET "
CMD_MIXTAPE_CREATE = "MIXTAPE-CREATE "
CMD_MIXTAPE_DELETE = "MIXTAPE-DELETE "
CMD_MIXTAPE_RENAME = "MIXTAPE-RENAME "
CMD_MIXTAPE_NOTE = "MIXTAPE-NOTE "
CMD_MIXTAPE_ENTRY_ADD = "MIXTAPE-ENTRY-ADD "
CMD_MIXTAPE_ENTRY_REMOVE = "MIXTAPE-ENTRY-REMOVE "
CMD_MIXTAPE_ENTRY_MOVE = "MIXTAPE-ENTRY-MOVE "
CMD_MIXTAPE_ENTRY_TRIM = "MIXTAPE-ENTRY-TRIM "
CMD_MIXTAPE_PLAY = "MIXTAPE-PLAY "
CMD_MIXTAPE_STOP = "MIXTAPE-STOP"

# (row name -> C macro suffix, wire bytes, dispatch mode, prose).
# Row order mirrors the dispatch wall in cdc_protocol.c process().
COMMAND_TABLE = (
    ("PING", CMD_PING, EXACT, "liveness probe; replies OK"),
    ("INFO", CMD_INFO, EXACT, "device identity + protocol version header"),
    ("STORAGE", CMD_STORAGE, EXACT, "total/free MiB as total|free"),
    ("STATUS", CMD_STATUS, EXACT, "player state|position_ms|duration_ms"),
    ("PAUSE", CMD_PAUSE, EXACT, "pause playback"),
    ("STOP", CMD_STOP, EXACT, "stop playback"),
    ("NEXT", CMD_NEXT, EXACT, "next track"),
    ("PREV", CMD_PREV, EXACT, "previous track"),
    ("PLAY", CMD_PLAY, PREFIX, "resume, or play catalog id: PLAY <id>"),
    ("SEEK", CMD_SEEK, PREFIX, "seek to position_ms: SEEK <ms>"),
    ("VOLUME", CMD_VOLUME, PREFIX, "set volume (Q8 dB): VOLUME <db_q8>"),
    ("PUT", CMD_PUT, PREFIX, "upsert catalog record (see PUT_FIELDS)"),
    ("DEL", CMD_DEL, PREFIX, "remove catalog record by id: DEL <id>"),
    ("LIST", CMD_LIST, EXACT, "catalog ids: count header + id lines"),
    ("GET", CMD_GET, PREFIX, "one catalog record by id: GET <id>"),
    ("TRACKS", CMD_TRACKS, PREFIX, "paged records: TRACKS [start [limit]]"),
    ("COUNT", CMD_COUNT, EXACT, "catalog record count"),
    ("SCAN", CMD_SCAN, EXACT, "on-device ID3 rescan; replies found count"),
    ("RESCAN", CMD_RESCAN, EXACT, "alias of SCAN"),
    ("MIXTAPE_LIST", CMD_MIXTAPE_LIST, EXACT, "mixtape headers, one per line"),
    ("MIXTAPE_GET", CMD_MIXTAPE_GET, PREFIX, "header + entry lines: MIXTAPE-GET <id>"),
    ("MIXTAPE_CREATE", CMD_MIXTAPE_CREATE, PREFIX, "create mixtape; replies id"),
    ("MIXTAPE_DELETE", CMD_MIXTAPE_DELETE, PREFIX, "delete: MIXTAPE-DELETE <id>"),
    ("MIXTAPE_RENAME", CMD_MIXTAPE_RENAME, PREFIX, "rename: MIXTAPE-RENAME <id> <name>"),
    ("MIXTAPE_NOTE", CMD_MIXTAPE_NOTE, PREFIX, "set note: MIXTAPE-NOTE <id> <note>"),
    ("MIXTAPE_ENTRY_ADD", CMD_MIXTAPE_ENTRY_ADD, PREFIX, "append entry; replies index"),
    ("MIXTAPE_ENTRY_REMOVE", CMD_MIXTAPE_ENTRY_REMOVE, PREFIX, "remove entry by index"),
    ("MIXTAPE_ENTRY_MOVE", CMD_MIXTAPE_ENTRY_MOVE, PREFIX, "move entry from/to index"),
    ("MIXTAPE_ENTRY_TRIM", CMD_MIXTAPE_ENTRY_TRIM, PREFIX, "trim entry start/end ms"),
    ("MIXTAPE_PLAY", CMD_MIXTAPE_PLAY, PREFIX, "play mixtape: MIXTAPE-PLAY <id>"),
    ("MIXTAPE_STOP", CMD_MIXTAPE_STOP, EXACT, "stop mixtape playback"),
)

# ---------------------------------------------------------------------------
# PUT field grammar (handle_put in src/cdc_protocol.c).
#
# PUT <id>|<path>|<title>|<artist>|<album>|<duration_ms>|<year>|<track>
#
# The firmware parses exactly these eight fields: id is a u32, the four
# text fields are unescaped with \\, \|, \n and \r, then duration_ms,
# year and track_number are u32s (year/track saturate to u16). A line
# missing the |year or |track separator is rejected with
# "ERR bad PUT: expected |year" / "ERR bad PUT: expected |track".
# ---------------------------------------------------------------------------
PUT_FIELDS = (
    "id",
    "path",
    "title",
    "artist",
    "album",
    "duration_ms",
    "year",
    "track_number",
)


def escape_field(value: str) -> str:
    """Escape a text field for the |/backslash/newline/CR wire grammar.

    Matches buf_put_str_escaped() in src/cdc_protocol.c: backslash is
    escaped first (so the backslashes introduced below are not doubled),
    then |, \\n and \\r.
    """
    return value.replace("\\", "\\\\").replace("|", "\\|").replace("\n", "\\n").replace("\r", "\\r")


def build_put_command(record: dict) -> str:
    """Build the exact PUT wire line for a catalog record dict.

    The record must carry every PUT_FIELDS key (id, path, title, artist,
    album, duration_ms, year, track_number); anything else raises
    ValueError instead of emitting a line the firmware would reject.
    """
    missing = [f for f in PUT_FIELDS if f not in record]
    if missing:
        raise ValueError(f"PUT record missing fields: {', '.join(missing)}")
    text_fields = ("path", "title", "artist", "album")
    fields = [str(record["id"])]
    for field in PUT_FIELDS[1:]:
        value = record[field]
        fields.append(escape_field(str(value)) if field in text_fields else str(value))
    return CMD_PUT + "|".join(fields)


class CdcProtocolError(Exception):
    """A device reply contradicts the single-sourced CDC protocol."""


def parse_info_reply(reply) -> str:
    """Validate an INFO reply against REPLY_INFO; return the version.

    The reply must equal REPLY_INFO byte-for-byte ("KIN|branchOS|1.0.0|2.1"
    today). A drift in the header prefix, model or version field raises
    CdcProtocolError instead of being guessed past — the concrete drift
    tooth F-08 asked for. Accepts bytes or str (the trailing newline is
    stripped).
    """
    text = (
        reply.decode("utf-8", errors="replace")
        if isinstance(reply, (bytes, bytearray))
        else str(reply)
    ).strip()
    if text != REPLY_INFO:
        raise CdcProtocolError(
            f"CDC INFO reply {text!r} does not match the single-sourced "
            f"{REPLY_INFO!r} (tools/cdc_protocol.py) — firmware/tool "
            "protocol split; refusing to continue"
        )
    return CDC_PROTOCOL_VERSION


# ---------------------------------------------------------------------------
# C header generation (src/cdc_protocol_ids.h).
#
# Emitted whole, like src/ble_ids.h from tools/gen_ble_ids.py, so
# regeneration is a fixed point and never grows or shrinks surrounding
# content. Run `python3 tools/cdc_protocol.py [--dry-run]` to check or
# apply. Pure macros, no includes: both the firmware (via cdc_protocol.h)
# and the desktop tree (relative #include "../src/cdc_protocol_ids.h")
# consume the same header.
# ---------------------------------------------------------------------------
C_IDS_H = pathlib.Path(__file__).resolve().parents[1] / "src" / "cdc_protocol_ids.h"

C_BEGIN = "/* >>> GENERATED from tools/cdc_protocol.py — do not edit by hand. */"
C_END = "/* <<< END GENERATED (tools/cdc_protocol.py) */"

_GENERATED_NOTE = "GENERATED from tools/cdc_protocol.py — do not edit by hand."


def _emit_c_header() -> str:
    body = [
        "/* SPDX-License-Identifier: BSD-3-Clause */",
        C_BEGIN,
        "/*",
        f" * {_GENERATED_NOTE}",
        " *",
        " * The USB CDC line protocol constants (protocol version, the INFO",
        " * reply header and every command name the firmware dispatches)",
        " * previously lived only in src/cdc_protocol.c/.h while the host tools",
        " * and desktop app guessed them (docs/AUDIT_ARCH_DRAFT.md finding",
        " * F-08). Everything below is derived from the single table in",
        " * tools/cdc_protocol.py; the wire bytes are frozen — changing any of",
        " * them is a live-protocol change and requires a version bump.",
        " *",
        " * Regenerate with:",
        " *",
        " *     python3 tools/cdc_protocol.py",
        " */",
        "#ifndef AP510_CDC_PROTOCOL_IDS_H",
        "#define AP510_CDC_PROTOCOL_IDS_H",
        "",
        "/* Protocol version + INFO reply header (handle_info in cdc_protocol.c). */",
        f'#define CDC_PROTOCOL_VERSION "{CDC_PROTOCOL_VERSION}"',
        f'#define CDC_REPLY_PREFIX "{REPLY_PREFIX}"',
        f'#define CDC_REPLY_INFO "{REPLY_INFO}"',
        "",
        "/* Command names (exact wire bytes, as dispatched in cdc_protocol.c). */",
    ]
    for name, wire, mode, prose in COMMAND_TABLE:
        body.append(f"/* {prose}. */")
        body.append(f'#define CDC_CMD_{name} "{wire}"')
        if mode == PREFIX:
            body.append(f"#define CDC_CMD_{name}_LEN {len(wire)}U")
        body.append("")
    body.append(C_END)
    body.append("#endif")
    return "\n".join(body) + "\n"


def generate_all() -> dict[pathlib.Path, str]:
    """{path: full desired contents} for every generated artifact."""
    return {C_IDS_H: _emit_c_header()}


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
            print(f"would regenerate {path.relative_to(C_IDS_H.parents[1])}")
        return 0 if not changed else 1
    if not changed:
        print("cdc protocol: generated artifacts up to date")
        return 0
    for path in changed:
        print(f"regenerated {path.relative_to(C_IDS_H.parents[1])}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
