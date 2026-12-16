# CDC Line Protocol (USB CDC ACM "KIN Sync")

The branchOS firmware exposes a line-oriented command protocol over its USB CDC ACM
port (0xCAFE:0x4002, 115200 8N1). Commands are `\n`-terminated lines; every
command replies with one or more `\n`-terminated lines.

**This document is not the protocol definition.** The single source of truth
is **`tools/cdc_protocol.py`**:

* `CDC_PROTOCOL_VERSION` / `REPLY_PREFIX` / `REPLY_INFO` — the INFO reply
  header every client must validate;
* `COMMAND_TABLE` — every command name the firmware dispatches, with the
  exact wire bytes and whether the dispatch matches with `strcmp` (exact) or
  `strncmp` prefix;
* `PUT_FIELDS` / `escape_field` / `build_put_command` — the PUT record
  grammar and escaping.

The C header **`src/cdc_protocol_ids.h`** is generated from that module
(`python3 tools/cdc_protocol.py`); the firmware includes it via
`src/cdc_protocol.h`, and the desktop tree includes it directly
(`#include "../src/cdc_protocol_ids.h"`). Do not hand-edit the generated
header. Changing a wire byte is a live-protocol change and requires a
`CDC_PROTOCOL_VERSION` bump.

## INFO reply and the version assertion

`INFO` replies with exactly:

```
KIN|branchOS|1.0.0|<CDC_PROTOCOL_VERSION>
```

i.e. today `KIN|branchOS|1.0.0|2.1` (`CDC_REPLY_INFO`).

Every client **must** compare the whole INFO reply against the single-sourced
constant and fail loudly on mismatch — a firmware/tool protocol split must
never be guessed past:

* `tools/kin_sync.py` — `parse_info_reply()` raises `CdcProtocolError` on
  drift and `main()` exits non-zero (the reply is printed before the check).
* `desktop/kin_sync.c` — `kin_device_connect()` sends `INFO` and compares
  the reply to `CDC_REPLY_INFO`; a mismatch fails the connect
  (`KIN_ERR_WRONG_DEVICE`) instead of silently continuing.

Both are pinned by tests: `tests/test_cdc_protocol.c` asserts the exact INFO
reply bytes on the wire, and `CdcProtocolTests` in `tests/test_arachnid.py`
pins `parse_info_reply` (accept frozen header / raise on drift) plus the
source text of both clients.

## Command table

The authoritative command list (names, wire bytes, exact-vs-prefix matching)
lives in `COMMAND_TABLE` in `tools/cdc_protocol.py` and is emitted as
`CDC_CMD_*` macros into `src/cdc_protocol_ids.h`. It covers the full
dispatch in `src/cdc_protocol.c` `process()`: PING, INFO, STORAGE, STATUS,
PAUSE, STOP, NEXT, PREV, PLAY, SEEK, VOLUME, PUT, DEL, LIST, GET, TRACKS,
COUNT, SCAN/RESCAN, and the MIXTAPE-* family (LIST/GET/CREATE/DELETE/RENAME/
NOTE/ENTRY-ADD/ENTRY-REMOVE/ENTRY-MOVE/ENTRY-TRIM/PLAY/STOP).

## PUT / GET record grammar

A catalog record is eight pipe-delimited fields:

```
PUT <id>|<path>|<title>|<artist>|<album>|<duration_ms>|<year>|<track_number>
```

(`PUT_FIELDS` in `tools/cdc_protocol.py`; `handle_put` in
`src/cdc_protocol.c`.) `GET <id>` replies with the same eight fields,
`TRACKS [start [limit]]` with a count header followed by record lines, and
`LIST` with a count header followed by id lines.

Text fields are escaped with a backslash before `\`, `|`, LF and CR
(`escape_field` / C `buf_put_str_escaped` — the parser `put_field_unescape`
inverts exactly that). `build_put_command()` is the only sanctioned way for
Python clients to build a PUT line; the desktop `main.c` fallback PUT uses
the same eight-field order with `escape_field()`.

### Grammar parity tests

The golden record + wire line are byte-identical on both sides and each side
pins the other:

* `tests/test_cdc_protocol.c` feeds the golden PUT line through the real
  `handle_put` parser and asserts `OK`, then asserts `GET` re-emits the
  identical escaped fields, and asserts the malformed lines (`PUT 1`,
  `PUT abc|…`, `PUT 1|p|t|a`, `PUT 1|p|t|a|b|1000|1999`, `GET 999`,
  `GET abc`) are rejected with `ERR`.
* `CdcProtocolTests` in `tests/test_arachnid.py` asserts
  `build_put_command(GOLDEN_RECORD) == GOLDEN_PUT` (the same literal the C
  test feeds), pins the negative corpus text, and asserts the generator
  dry-run is a zero diff.

## Regeneration

```sh
python3 tools/cdc_protocol.py          # regenerate src/cdc_protocol_ids.h
python3 tools/cdc_protocol.py --dry-run  # verify zero diff (CI/test pin)
```

The generated header carries a `GENERATED` marker and is a fixed point:
regenerating a clean checkout produces no diff, enforced by
`CdcProtocolTests.test_regeneration_is_idempotent`.
