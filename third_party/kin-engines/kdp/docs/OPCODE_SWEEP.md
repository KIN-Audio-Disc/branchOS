# The opcode sweep — both dialects, one byte golden

The sweep answers one question mechanically: **does every opcode declared by
the table produce the same bytes in the flag-clear and flag-set walks, and are
the places where they must differ named?** It is not a prose list of opcodes.

## Authority — no third catalogue

`ops/ops.json` is THE table; `tools/genops/genops.py` renders it. Both sides of
the sweep read the **generated, pinned view** of that one table:

- `ops/generated/ops_table.inc` — every `GFX_OP_ROW`, its field schema and its
  record schema;
- `ops/generated/ops_layout.inc` — blob kind, fixed bytes, length offset;
- `ops/generated/ops_wire.h` — wire version, header size, dialect flag, blob
  kind constants, and the `GFX_RETIRED_OPS` rows for the seven reserved ids.

`tools/opsweep/opsweep.py --emit` derives the payload for each row from those
field schemas (asymmetric signed/unsigned values, table-derived blob counts, a
TLV record built from the generated record fields) and writes
`tests/fixtures/op-sweep.golden.txt`: one line per `GFX_OP_ROW`, with the
payload, the flag-clear frame and the flag-set frame. No vector in that file is
hand-written, and the generator copies no opcode list of its own.

`tests/test_op_sweep.c` **compiles** `ops_table.inc` and `ops_layout.inc`, so it
walks exactly the same rows. It looks up the golden by position and name, emits
each payload through `kdp_frame_append` with `flags=0` and `flags=1`, closes
with `kdp_frame_end`, compares every frame byte, then decodes it with
`kdp_frame_decode` and compares the delivered opcode and payload bytes again.
A row missing from either side, a renamed/reordered op, a changed opcode, an
extra golden row, or a byte mismatch is a failure.

`op-sweep-golden-check` runs `opsweep.py --check`, which regenerates the golden
in memory and fails if the committed bytes drifted from the generated table.
The wire version is read from `ops_wire.h`; the v5 bump is therefore part of
the golden, not a comment: every `core_frame_hex` and `ext_frame_hex` starts
with header byte `05`. Regenerate deliberately with `opsweep.py --emit`.

## Sweep result — wire version 5, 45 rows

| expectation | rows | what is asserted |
|---|---:|---|
| `fixed-dialects` | 32 | Core-range opcodes keep identical op bytes in both walks; only the flagged header flag and its CRC-protected header change. |
| `ext-length` | 9 | `input_desc` 0xC0, `input_state` 0xC1, `palette_set` 0xC4, `line_rgba` 0xC5, `rect_outline_rgba` 0xC6, `point_rgba` 0xC7, `coverage_blit` 0xC8, `image` 0xCA and `text_run` 0xCC gain exactly one generated u8 length byte in the flagged walk. The length equals the golden payload size; all other op bytes are identical; the decoder hands back the same payload in both dialects. |
| `flagged-only` | 2 | `state_core` 0xCD and `state_host` 0xCB are TLV records whose extent **is** that length byte. The flag-clear writer refuses them (`KDP_FRAME_BAD_ARG`) and commits nothing; a frame rebuilt from the golden flagged bytes with the length byte removed and its CRC repaired is refused by the decoder as `KDP_FRAME_MALFORMED` / `KDP_EXT_RECORD_WITHOUT_LENGTH`. |
| `framing` | 1 | `end_frame` 0x00 is written only by `kdp_frame_end`; both dialects produce a 9-byte bare frame and the decoder reports zero content ops. |
| `no-wire` | 1 | `log_i32` is a wasm import with no opcode (the table's 0xFF sentinel): no payload, no frame, and the writer refuses the sentinel. |

Total: 44 wire opcodes and one ABI-only import. 42 rows are emitted in both
dialects; the two TLV rows are the named, tested exception. Every flagged frame
is also refused by `kdp_frame_flag_blind` with
`KDP_FLAG_BLIND_REFUSED_FLAGGED_FRAME`, and every flag-clear frame is accepted
by it.

## Seven retired ids — reserved, not unallocated

The golden contains ONLY active wire-v5 rows. The seven legacy rows of the
pre-v3/v4 catalogue are not in it and are never decoded as valid ops. Wire v5
reserves their numbers: the decoder refuses each one in both dialect walks
with status `KDP_FRAME_RETIRED_OPCODE` and reason `KDP_RETIRED_OPCODE`, and the
writer refuses them before committing a byte. An unknown extension is still
skipped by name, but a RETIRED one never takes that path.

| retired id | name | replacement | v5 refusal |
|---|---|---|---|
| 0x06 | `text` | `text_run` 0xCC | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0x07 | `blit` | `image` 0xCA | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0x51 | `pen_rect` | `fill_rect` 0x02 | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0x52 | `pen_disc` | `circle` 0x04 | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0xC2 | `text_angle` | `text_run` 0xCC | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0xC3 | `text_styled` | `text_run` 0xCC | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0xC9 | `sprite` | `image` 0xCA | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |

`state_core` used 0xC9 in wire v4, reusing `sprite`'s old number. v5 moves it
to 0xCD so no active row reissues a retired id; that move is part of the same
header bump, so a v4 frame carrying 0xC9 is refused as `KDP_FRAME_BAD_VERSION`
before any op is read. The ids, names and replacements come from
`wire.retired` in `ops/ops.json` through `GFX_RETIRED_OPS`; the separate
`retired-opcode-refusal` CTest row checks all seven against the active
`GFX_OP_ROW` list.

## Gates

```sh
cd /Volumes/KIN/FIRMWARE/kin-engines/kdp && cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-tests
cd /Volumes/KIN/FIRMWARE/kin-engines/kdp && python3 tools/opsweep/opsweep.py --check
cd /Volumes/KIN/FIRMWARE/kin-engines && cmake --preset host-debug && ctest --preset host-tests
```

`host-tests` is a local alias of kdp's `host-debug` test preset (the same seven
CTest rows, including the retired-id row). The golden check is also runnable on
its own with the second command; the repository-root gate is the third.

Regenerate deliberately with `python3 tools/opsweep/opsweep.py --emit`; a clean
`--check` afterwards is what makes the regeneration reviewable. A wire change
also requires `python3 kdp/tools/genops/genops.py --mirror ../gyrfalcon` so the
compatibility mirror and the cross-engine gate stay green.
