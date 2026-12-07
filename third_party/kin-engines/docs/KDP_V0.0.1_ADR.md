## Amendment: wire v8 / library 0.1.0 (2026-12-06) — owner waiver

LIVE KDP IDENTITY: wire.version=8; library=0.1.0; active=35; retired=33; rect=0x13.

The wire stays **8**: header byte 8, both dialect walks unchanged, **35**
generated rows (34 wire opcodes plus the ABI-only `log_i32`) and **33** retired
rows (two at `0x0D`). Active `rect` is `0x13` with the 9-byte payload; the one
`text` row `0xD0` keeps its 16-byte fixed payload. The library identity for
this first public release is **0.1.0** from `kdp/include/kdp_version.h`; the
earlier `0.0.x` text below is historical pre-release framing. The dependency
pin is the gated commit SHA; `kdp-v0.1.0` is a tag name the owner may later
authorize, not a pin and not created by this change.

**Explicit waiver of the "never re-mean" rule.** The v6 amendment below says
"No opcode number is ever re-meaning across versions". That rule is waived
ONCE, for active opcode `0x43` (`transform`) when the following op is `text`:
wire v8 re-means its matrix semantics for text points (identity, translation
or orientation-preserving similarity compose the BAM16 angle and Q8 em;
shear/mirror/non-uniform/singular are named refusals) while leaving every OTHER
draw's meaning unchanged. **No opcode is added, renumbered or retired; no
payload layout or frame dialect changes.** The header byte still separates the
old meaning from the new, and a non-text draw under `0x43` keeps its prior
rule. This waiver is not precedent for any other opcode.

---

# Amendment: wire v7 (2026-12-06)

Wire v7 keeps the v6 one-record style authority and the v5 closed dialect but
makes the previously declared capabilities native. Header byte 7; v6 and older
frames are refused `KDP_FRAME_BAD_VERSION`. **33** retired rows are reserved
forever (v5's 7, v6's 25 and v7's `rect_v6` at `0x0D`); because two retired
names share `0x0D`, the newest (`rect_v6`) is the decoder's canonical name for
that number. Active `rect` moved to `0x13` with a 9-byte payload and no
reserved word. The one `text` row at `0xD0` carries u16 `em_q8` (true Q8, the
Sepia run ABI) and u16 `angle_bam16` plus the pinned 12-byte shadow record;
size 1 is not a law and bitmap-only fallback is gone. Native MSDF faces are
bound from the wire by `FONT_FACE` 0x84's HAS_MSDF flag and a committed MSDF
resource, so `font` selects a face without any host-side metrics call.
Gradients 0x09/0x0A and thick capped lines are native engine paths. One
generated domain table (`ops.json` → `ops_wire.h`) owns weights, text and
gradient/image domains, including rgb444=4 in the generated ABI header.
Clip capacity is a named refusal and frame unwind order is state then clip.

Oversized geometry is explicitly NOT a KDP validation concern.

---

# ADR — KDP v0.0.1: one protocol engine, two compatible walks (historical title; library now 0.1.0)

## Amendment: wire v6 (2026-12-05)

The v0.0.1 framing and validation order are unchanged, but the header version
is now 6. v5 frames are historical only; a v6 decoder refuses them
`KDP_FRAME_BAD_VERSION` before reading an op. Wire v6 moves all ink into the
18-byte `style` state row (`0x0C`), gives colour-bearing draws fresh
geometry-only opcodes, and reserves the 21 retired v5 authorities in addition
to the seven already retired. No opcode number is ever re-meaning across
versions: a retired name is refused in both walks and never downgraded to an
unknown-extension skip. The two dialect walks, CRC ranges and the rule that
validation precedes drawing are unaffected by this amendment.


Status: **IMPLEMENTED — both walks enforced** (accepted 2026-11-19).
The core wire, flagged extension walk and named refusals are pinned by `kdp`'s
`frame-dialect` and `cross-engine-byte-identity` gates.

## Amendment: wire version 3 (accepted 2026-12-01)

The header byte moved from 2 to 3, and this is the only change of that kind in
the engine's history. It was forced by a PAYLOAD change, not a policy change:

* `image` (0xCA) gained a `u16 angle` field at offset 10, the position `sprite`
  (0xC9) carried it in. A v2 frame's image payload would have its `flags` byte
  read as the angle's low half and every field after it shifted by two, so the
  two dialects cannot share a version byte.
* `sprite` (0xC9) is retired. Its whole payload is `image`'s, and `image` is the
  superset because it also scales — with one deliberate limit: the engine has an
  axis-aligned scaler (`src/image_draw.c`) and a native-box rotator
  (`src/sprite.c`), but no scaled-and-rotated sampler. The **angle selects the
  sampler**, so angle 0 is the scaler for any box and a rotation is the rotator
  at the LOD's own box; a rotated non-native box is a named refusal rather than
  a stretched approximation.
* 0xC9 is left UNALLOCATED, never reused. A v3 frame carrying it is an unknown
  core opcode and is refused by name, like any other unallocated opcode.

What did NOT change: the frame dialect (flags bit 0), the CRC range, the header
layout, the chunk refusal, and every other opcode and payload. The
`text`/`text_angle`/`text_styled` rows survive because `text_run` (0xCC) is not
drawable in this engine yet (`src/ops_exec.c` classifies it as a named skip), so
deleting them would delete text on the device; `blit` survives because it is the
only non-RGB444 path; `pen_rect`/`pen_disc` survive because they are the only
rect/disc that honour `pen_alpha`. Each of those is blocked on engine work, not
on a table edit.

Conformance vectors were regenerated (`kdp_v3_core.hex`, `kdp_v3_scene.hex`) by
`gyrfalcon-ops-tests --emit`, and `kdp/tests/test_frame.c`'s committed literals
are checked against them byte for byte.

## Amendment: wire version 5 (accepted 2026-12-04)

The header byte moved from 4 to 5. This is a **reservation**, not a re-meaning:
no active opcode, payload, frame dialect, CRC range, chunk rule or rasterised
pixel moved. The v3 decision above stands unchanged — its published frames,
its vectors and its reason for folding `sprite` into `image` are history, not
something v5 rewrites.

Wire v3 and v4 dropped seven legacy rows into survivors. v5 **reserves their
numbers forever** so no future op can reissue one, and names them from
`wire.retired` in `ops/ops.json` (`GFX_RETIRED_OPS` in `ops/generated/ops_wire.h`):

| retired id | name | replaced by |
|---|---|---|
| `0x06` | `text` | `text_run` (`0xCC`) |
| `0x07` | `blit` | `image` (`0xCA`) |
| `0x51` | `pen_rect` | `fill_rect` (`0x02`) |
| `0x52` | `pen_disc` | `circle` (`0x04`) |
| `0xC2` | `text_angle` | `text_run` (`0xCC`) |
| `0xC3` | `text_styled` | `text_run` (`0xCC`) |
| `0xC9` | `sprite` | `image` (`0xCA`) |

The first six are the v4 consolidation; `sprite` is the v3 one. `text_run`
carries the run's ink, angle, alignment and palette slot on one opcode;
`image` carries every committed-format picture, with angle selecting the
scaler or the native-box rotator; `fill_rect` and `circle` carry their own ink
and take coverage from the pen's alpha. No pixel path was added or removed by
the reservation.

`state_core` moved from `0xC9` to `0xCD` in v5. `0xC9` had been given to the
state record after v3 retired `sprite`, which made one wire version's number
mean two things across versions. The header bump is what makes the move safe: a
v4 frame is refused as `KDP_FRAME_BAD_VERSION` before any op is read, so a v4
`0xC9` can never be re-read as v5's core state record (or vice versa).

**Compatibility refusal.** Every retired id is refused in **both** dialect
walks, before a length byte is read: the KDP writer with
`KDP_FRAME_RETIRED_OPCODE`, the KDP decoder with status
`KDP_FRAME_RETIRED_OPCODE`, reason `KDP_RETIRED_OPCODE` and the retired op's
name, and zero ops handed to the consumer (`kdp/tests/test_retired_opcode.c`,
gate `retired-opcode-refusal`). A flagged frame never downgrades one of these
ids to an unknown-extension skip, and a flag-clear frame never treats it as a
fresh core opcode. The gyrfalcon mirror refuses the same seven ids through its
`gfx_exec_frame_res` path with `GFX_EXEC_RETIRED_OPCODE` and the same reason
string (`gyrfalcon/tests/test_retired_ops.c`), so an engine called directly and
an engine called through KDP cannot disagree about a legacy frame.

The v5 conformance vectors (`kdp_v5_core.hex`, `kdp_v5_scene.hex`) are
regenerated by `gyrfalcon-ops-tests --emit` / `--emit-core`; the v3/v4 vectors
remain in the tree as historical captures. Cross-engine byte identity,
`genops-authority` (both trees), the opsweep golden and the retired-id gate all
run in the kdp and repository-root gates.

## Context

Three read-only maps were taken before writing this:

1. `gyrfalcon/ops/` owns the wire authority today: `ops.json`, nine generated
   artefacts, `tools/genops/genops.py`, the CRC/writer in `src/ops_wire.c`, the
   classifier in `src/ops_exec.c`, and the conformance vectors. Everything else
   in `gyrfalcon/src` is rasterisation. Most renderer tests reach verbs through
   emitted ops, so a hard path move breaks includes and CMake, not pixels.
2. The template already calls its wire **KDP** (`docs/KDP.md`, `src/kdp_protocol.h`,
   `src/kdp_protocol_table.inc`, `kdp_v3_*.hex`). Four artefacts are generated
   from the pinned table; transport, MTU/BLE chunking, UUIDs and checkpoints are
   template-owned. The extension rule is the unresolved conflict: the pin is
   CLOSED (fixed table payloads, unknown opcode = MALFORMED), while KDP 3.1
   length-prefixes `0xC0+` so an unknown extension can be skipped. The local
   table now has `0xC9` sprite and `0xCA` image rows; the vendored pin has only
   through `0xC8`.
3. Consumers pin the *path as well as the bytes*: leafOS's op-surface record and
   test name `gyrfalcon/ops/ops.json` and `ops/generated/ops_wire.h`; the site
   gate hardcodes `gyrfalcon/tools/genops/genops.py`; the template's
   `check_generated.py` reads four pinned paths; a forwarding header cannot
   satisfy any of those string checks.

`ECOSYSTEM.md` F5 still governs the whole change: leafOS owns the pixels,
FreeRTOS is the system OS, WASM is glue. This ADR creates a **protocol engine**,
not a second renderer and not a second UI.

## Proposed decision

Create `kin-engines/kdp` as a first-class engine (a row in `KIN_GATE_ENGINES`,
its own CMake root, version header, README, presets and gate). It owns the
protocol; gyrfalcon keeps every pixel verb and remains the only rasteriser.

**Versioning (owner decision 2026-11-19, HISTORICAL):** KDP pre-release
engine version `0.0.1`, then-planned tag `kdp-v0.0.1`; the live library version
is `0.1.0` and the live tag name to authorize is `kdp-v0.1.0`. The wire header
byte was then `2` (now 8, from `kdp/ops/ops.json`); bit 0 of the `flags` byte
selects the extension walk. `flags & 1 == 0` is today's CLOSED dialect (fixed
payloads from the table, unknown opcode MALFORMED). `flags & 1 == 1` is the
self-describing extension dialect. A flag-aware decoder understands both; an
older decoder refuses a flagged frame by name rather than guessing. The engine
version is the pin's identity; the flag is the frame's dialect marker.

**Frame header stays six bytes** (`version, frame_seq, chunk_index, chunk_count,
flags, reserved`). `reserved` stays `0`. CRC-16/CCITT-FALSE stays byte-wise with
init `0xFFFF` and the known answer `0x29B1`, covering every payload byte
including any extension length byte.

**The dialect flag is inside the CRC, and that is the only header change.** The
flag picks the walk, and the two walks disagree about where every extension
field starts, so a flag outside the CRC lets one flipped header bit re-parse a
frame that already passed its CRC into a different picture — same bytes, same
CRC, different geometry. A flagged frame's CRC therefore covers the six header
bytes as well as the payload (`KDP_CRC_OFFSET` / `GFX_CRC_OFFSET`); a flag-clear
frame keeps the payload-only range, so every committed core vector, every
recorded capture and every published byte is unchanged. The residual is a
CRC-16 collision (1 in 65536) rather than the certainty it was before; removing
the dialect entirely is the only way to make it zero, and that is a separate
decision because the flag is what buys forward-compatible skips.

**Core range `0x00–0xBF`: fixed walk, unchanged bytes.** Payload length comes
from the generated table; unknown opcode is MALFORMED. All committed core
vectors and frames remain byte-identical. This is the part of the pin that
fifteen consumers already rely on.

**Extension range `0xC0–0xCF`, allocated opcodes only, and only when `flags & 1
== 1`: self-describing walk.** The range is sparse — `0xCB` and `0xCD–0xCF` are
unallocated — so "in range" never means "skippable": a decoder skips an
UNKNOWN opcode by its length byte, and refuses a frame whose flag is set but
whose extension bytes cannot be validated. An extension op is `opcode, u8 n,
payload[n]`. `n` is emitted from the same table that declares the
op's fixed fields and blob; for a KNOWN opcode the decoder must verify
`n == table_payload_bytes`, counting and naming a malformed length if not. For
an UNKNOWN opcode the decoder can skip `n` bytes, count a named skip and
continue the frame. This keeps the closed-wire safety for ops we know (no
silent approximation, no hand-mirrored length) while gaining the template's
skippability for ops we do not. Because `n` is a u8, a flagged variable-length
op's ceiling is `255 - fixed_bytes`, generated per row as `GFX_OP_*_N_MAX`
(`text_angle`/`text_styled` 244, `text_run` 242) and never restated by hand.

**One table, both walks.** `kdp/ops/ops.json` declares for every row its opcode,
fields, blob rule and range. The generator emits both the fixed-length table
and the extension length constants, plus the host bindings and vectors. No
consumer hand-writes a KDP opcode length. The template's `kdp_op_payload_length`
becomes generated from the KDP table; transport constants stay in the template.

**Compatibility shim, then removal.** During the move, `gyrfalcon/ops/*` may
forward to `kdp/ops/*` so renderer includes keep resolving. The shim is removed
in the same commit that updates leafOS's op-surface paths, the site gate's
genops path, and the template's generated artefact paths. A shim that any path
check still names is stale debt, not compatibility.

## Why this is the best of both

- Fixed core preserves every shipped frame and every golden.
- Length-prefixed extensions stop a newer sketch from making an older mirror
  desynchronise — the original reason for the template rule.
- Table-validated lengths keep the closed-wire guarantee that a known op is
  never silently mis-decoded.
- A header flag removes the need to guess which rule applies to a frame, while
  leaving every shipped header byte untouched.

## Consequences

- The generator owns nine artefacts today plus the new extension-length column;
  `genops --check` must compare all of them byte-for-byte.
- Vectors split into flag-clear core (unchanged) and flag-set core + extension
  (new). Both are known-answer tests, not screenshots.
- Cross-engine proof: emit a flagged frame with `kdp`, execute it with gyrfalcon,
  compare work buffer, `gfx_stats`, touched pixels and frame hash against the
  same picture emitted directly.
- The pin cascade remains kin-engines → template → leafos → site → website. No
  push, tag, release or device flash is part of this ADR.

## Owner decisions (all resolved 2026-11-19)

1. **Dialect marker:** bit 0 of the header `flags` byte; wire version byte stays
   `2`.
2. **First pin:** names the kin-engines commit that introduces `kdp/`. The
   later move of every consumer off the compatibility shim is a separate
   cascade, not a precondition for the first pin.
3. **Mixing:** a flagged frame MAY mix fixed-walk core ops and length-prefixed
   extensions. The flag selects the extension walk, not the whole frame.

## What would invalidate this ADR

A core opcode whose bytes change, a known extension whose generated length is
not table-checked, an unknown extension that desynchronises the next op, or a
second rasteriser appearing under the KDP name.
