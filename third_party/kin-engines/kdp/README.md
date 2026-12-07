## Wire v8 note

LIVE KDP IDENTITY: wire.version=8; library=0.1.0; active=35; retired=33; rect=0x13.

`ops/ops.json` is the sole authority for `wire.version = 8` (header byte 8).
The generated table has **35 rows** (34 wire opcodes plus the ABI-only
`log_i32` import) and **33 retired rows**. Library version 0.1.0 comes from
`include/kdp_version.h`; the dependency pin is a commit SHA. The two axes are
independent.
v8 re-means `transform` (0x43) for `text`: an identity, a translation or an
orientation-preserving similarity maps Q16 glyph anchors/origins and composes
the BAM16 angle; shear/mirror/non-uniform/singular are named refusals. No
opcode is added or renumbered and no payload layout changes. The retired
catalogue has **33 rows**; `rect_v6` (0x0D, retired in 7) joins
`fill_rect_v6` at the same reserved number, and active `rect` is 0x13 with a
9-byte payload. The one text op 0xD0 has a 16-byte fixed payload: u16 em_q8
(true Q8 Sepia size), u16 angle_bam16, u8 font/align/n, i16 tracking_q8/word_q8
and u8 flags; n is 1..239. The pinned 12-byte Sepia shadow record is the new
state op 0xD5. Owner waivers: no wrap/bidi/complex shaping, invalid or
unmapped UTF-8 is dropped, band weight <=16, no inner/knockout shadow. Gradients 0x09/0x0A and capped thick lines are
native engine paths. One generated `GFX_DOMAIN_*` table owns all style/text/
gradient/image domains; generated `ops_abi.h` names rgb444=4. Both dialect
walks refuse every retired row by name, including 0xFF `log_i32` (a wasm-only
sentinel) in both append paths. Below is historical v5/v6 migration text;
live numbers come from the generated files.

# kdp — the KDP protocol engine

<!-- historical v5/v6 narrative begin -->
## Historical: wire v6 note

`ops/ops.json` was the authority for `wire.version = 6` (header byte 6). v5
frames are historical and refused by name before any op is read. All ink is
in the 18-byte `style` row (`0x0C`); draws carry geometry only. The 28 entries
in `wire.retired` are reserved forever and named-refused in both walks. The
generated files in `ops/generated/` and the gyrfalcon mirror are reproduced by
`python3 tools/genops/genops.py --mirror ../gyrfalcon`; the opcode golden is
reproduced by `python3 tools/opsweep/opsweep.py --emit`.


KDP (library 0.1.0, wire 8) is a **protocol engine**, not a second renderer.
`kdp/` owns the op table and the frame codec; gyrfalcon owns every pixel verb.
The accepted design is [docs/KDP_V0.0.1_ADR.md](../docs/KDP_V0.0.1_ADR.md)
(its title is historical; it carries the live v8 amendment).

## Authority and mirrors

`ops/ops.json` is THE op table: opcode, fields, blob rule, `range`, wasm/ABI
surface, and now `wire.retired` (the 33 reserved legacy ids).
`tools/genops/genops.py` regenerates ten artefacts into `ops/generated/`. The
generator also emits the extension dialect's u8 length macros
(`GFX_OP_<OP>_EXT_LENGTH`) and `GFX_RETIRED_OPS` from the same authority, so no
producer hand-writes a KDP length and no decoder guesses a retired number.

```sh
python3 kdp/tools/genops/genops.py                         # regenerate authority
python3 kdp/tools/genops/genops.py --check                 # check authority
python3 kdp/tools/genops/genops.py --mirror ../gyrfalcon --check   # check both
```

The generated view of the table also feeds the opcode sweep:
`ops/generated/ops_table.inc`, `ops/generated/ops_layout.inc` and
`ops/generated/ops_wire.h` are the source for `tools/opsweep/opsweep.py` and
for the compiled row list in `tests/test_op_sweep.c`. See
[docs/OPCODE_SWEEP.md](docs/OPCODE_SWEEP.md).

`gyrfalcon/ops/ops.json` and `gyrfalcon/ops/generated/**` are byte-identical
**compatibility mirrors** written by the same generator with `--mirror`.
`gyrfalcon/tools/genops/genops.py` forwards to this generator and checks both
trees; it contains no table of its own. Both `--check` paths print
`genops: 10 artefact(s) match ops/ops.json`. A wire change must regenerate both
trees in the same change; a mirror left at the old version makes
`genops-authority` and `cross-engine-byte-identity` fail.

## Framing

The six-byte header is version **8** (from `ops/ops.json`; header byte 8).
v7 and older frames are historical and refused as `KDP_FRAME_BAD_VERSION`,
never re-read under the new opcode meanings. `flags` bit 0 selects the walk:

- bit clear — today's CLOSED fixed walk. Core payload sizes come from the
  generated table, and an unknown opcode is MALFORMED. All committed
  flag-clear vectors are byte-identical.
- bit set — 0xC0+ ops carry a generated u8 payload length. A known extension's
  length must equal the table's payload bytes or the whole frame is **refused
  by name**; an unknown extension is skipped and named. Core ops stay fixed,
  so a flagged frame may mix the two walks.

CRC-16/CCITT-FALSE (init `0xFFFF`, known answer `0x29B1` for `123456789`)
covers every payload byte, including generated length bytes, but not the
header. A flag-blind older decoder refuses a flagged frame by name instead of
guessing a walk; `kdp_frame_flag_blind` is that refusal, not a decoder.

`include/kdp_frame.h` / `src/frame.c` are freestanding: no allocation, no libc,
no renderer. Decoding hands ops to a callback; rasterisation stays in
gyrfalcon.

## Historical: wire v5 migration — seven retired ids, none reissued

The seven rows below were dropped by wire v3/v4; the live catalogue has 33
retired rows and active `rect` at `0x13`. Wire v5 **reserves** their
numbers: both walks refuse them with status `KDP_FRAME_RETIRED_OPCODE` and
reason `KDP_RETIRED_OPCODE`, and the writer refuses them too. They are never
unknown-extension skips. `state_core` moved from 0xC9 to 0xCD in v5 because
0xC9 is sprite's retired number.

| retired id | name | replacement | v5 refusal |
|---|---|---|---|
| 0x06 | `text` | `text_run` 0xCC | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0x07 | `blit` | `image` 0xCA | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0x51 | `pen_rect` | `fill_rect` 0x02 | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0x52 | `pen_disc` | `circle` 0x04 | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0xC2 | `text_angle` | `text_run` 0xCC | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0xC3 | `text_styled` | `text_run` 0xCC | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |
| 0xC9 | `sprite` | `image` 0xCA | `KDP_FRAME_RETIRED_OPCODE` / `KDP_RETIRED_OPCODE` |

The names and ids come from the pre-v3/v4 authoritative catalogue and are
generated into `ops/generated/ops_wire.h` (`GFX_RETIRED_OP_*`,
`GFX_RETIRED_OPS`). `tests/test_retired_opcode.c` asserts all rows, in
both dialects, against the generated view and against the active `GFX_OP_ROW`
list. See [docs/OPCODE_SWEEP.md](docs/OPCODE_SWEEP.md).
<!-- historical v5/v6 narrative end -->

## Gates

```sh
cd "$(git rev-parse --show-toplevel)/kdp" && cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-tests
cd "$(git rev-parse --show-toplevel)/kdp" && python3 tools/opsweep/opsweep.py --check
cd "$(git rev-parse --show-toplevel)" && cmake --preset host-debug && ctest --preset host-tests
```

`host-tests` is kdp's local alias of the `host-debug` test preset; the golden
check also runs on its own with the second command above. The third command is
the repository-root gate across all engines.

| CTest row | Claim |
|---|---|
| `frame-dialect` | committed core vectors unchanged; CRC known answer; generated extension lengths; table mismatch and unvalidatable refusals; unknown-op skip; named flag-blind refusal |
| `cross-engine-byte-identity` | kdp emit → gyrfalcon `gfx_exec_frame_res`: flagged core-only frame and flagged frame with known/unknown extensions, compared with the same pictures emitted directly: work buffer, `gfx_stats`, touched pixels, packed pixels and both frame hashes |
| `library-purity` | static archive has no external symbol, heap, clock or random source |
| `genops-authority` | both the authority and the gyrfalcon mirror match the table, including `wire.version` and the retired rows |
| `op-sweep-byte-identity` | every generated `GFX_OP_ROW` is emitted through both dialect walks, compared with the golden bytes and decoded back; the nine extension-length rows and the two TLV rows assert their named differences |
| `retired-opcode-refusal` | all 33 reserved ids are refused by name in both walks by writer and decoder; no active row reuses their numbers; `state_core` is 0xCD |
| `identity-negative-control` | literal library 0.1.0 in `kdp_version.h`, literal wire 8 in `ops.json`/generated header, and the live identity marker in each live doc fail on drift; the two axes are never derived from each other |
| `op-sweep-golden-check` | `opsweep.py --check` re-derives `tests/fixtures/op-sweep.golden.txt` from the generated table and fails on drift |

The first cross-engine frame is flagged but core-only; the second carries a
known extension and an unknown one. Both are executed by the same gyrfalcon
rasteriser, so the length-prefixed walk is proved end to end without a second
decoder or pixel source.

Library version `0.1.0` (`include/kdp_version.h`) with wire 8 is the release
identity; the pin is a gated commit SHA. No tag, pin, push or release is part
of this change — `kdp-v0.1.0` is the tag name to authorize later.
