## Wire v8 — native semantics (2026-12-06)

LIVE KDP IDENTITY: wire.version=8; library=0.1.0; active=36; retired=33; rect=0x13.

`kdp/ops/ops.json` declares `wire.version = 8`; header byte 8 and both dialect
walks are unchanged. The generated table has **36 rows** (35 wire opcodes plus
one ABI-only `log_i32` import); the library identity is 0.1.0 from
`kdp/include/kdp_version.h`. The commit SHA is the dependency pin, not either
number. v7 and older frames are historical and refused by name
before an op is read. **33 retired rows** (two at `0x0D`: `rect_v6` and
`fill_rect_v6`) are reserved forever and named-refused in both walks; no active
row shadows a retired number. v8 RE-MEANS opcode `0x43` (`transform`) for text:
no opcode is added or renumbered and no payload layout changes.

v7 moved active `rect` from retired `0x0D` to `0x13` with a **9-byte** payload
(`i16 x, i16 y, u16 w, u16 h, u8 radius`); the zero u32 reserved word is gone.
`text` (0xD0) keeps ONE row with a **16-byte** fixed payload (`i16 x,y; u16
angle_bam16; u16 em_q8; u8 font,align,n; i16 tracking_q8,word_q8; u8 flags`),
`n` 1..239. The pinned 12-byte Sepia shadow record moved to the new STATE op
`text_shadow` (0xD5), which lives in `lk_cstate` and is saved by push/pop and
frame unwind. `em_q8` is true Q8 and `angle_bam16` rotates about the aligned
anchor. Flags bit0 trim-left, bit1 no-optical, others named-refused. Mask bit0
enables face, bit2 band independently (0x06 is band only); one coverage code
orders none=0 < shadow=1 < band=2 < face=3 and reaches one c_plot per pixel.
Owner waivers: one baseline with no wrap, no bidi/complex shaping, dropped
unmapped/malformed UTF-8, stroke weight <=16 style-owned, and no inner or
knockout shadow.

Gradients 0x09/0x0A keep their wasm doors and are native: integer projection,
stop bracketing and one c_plot; line uses one bounded distance-to-segment
coverage raster with native caps and weights 1..32. Generated `GFX_DOMAIN_*`
macros are the one authority for these domains. Oversized geometry is a
drawing-author responsibility: KDP adds no bbox/side/size refusal and the
engine's silent bounds stay. Clip pushes at capacity are named refusals; a
frame unwinds state before clip so a legal `clip; push; clip` frame cannot
ratchet `clip_depth` across ticks.

<!-- historical v5/v6 narrative begin -->
The sections below are HISTORICAL v5/v6 narrative; live numbers are in the
generated `OPS.md` and `ops_wire.h`, and the live identity is the line at the
top of this file.

# The op stream — ops-out

## Historical: wire v6 — the ink authority (2026-12-05)

`kdp/ops/ops.json` now declares `wire.version = 6` (header byte 6). v5 frames
are historical and are refused `KDP_FRAME_BAD_VERSION` before any op is read.
Every ink, enable bit, per-ink alpha, weight, cap, join and blend lives in ONE
18-byte `style` row (`0x0C`); the colour-bearing draws keep geometry only at
fresh opcodes (`0x0D`–`0x12`, `0xD0`–`0xD4`). `text` (`0xD0`) has no angle
field, so a rotated run is refused at the caller, not by a wire byte.
`coverage_blit` (`0xD3`) selects fill/stroke/text-stroke ink by name. Opcode
numbers are never reused: the 28 rows in `wire.retired`, including the original
seven, are reserved forever and refused by name in both dialect walks. The
legacy pen, palette and blend ops are among them; one blend in `style`
governs every draw. Generated mirrors and `ops/generated/OPS.md` carry the
same authority.


Status: **implemented** (`gyrfalcon` 0.6.0) with KDP framing owned by
`kdp/` (library 0.1.0; wire 8; `0.0.1` below is the historical framing decision). Surface: `gyrfalcon/include/gyrfalcon_ops.h` for execution and
`kdp/include/kdp_frame.h` for writing/decoding frames. Wire authority:
`kdp/ops/ops.json`, rendered to `kdp/ops/generated/**`; `gyrfalcon/ops/**` is a
gated byte-identical compatibility mirror written by the same generator. This
document supersedes the 2026-10-21
"the library implements only the C API" decision at the bottom of `README.md`;
§2 records exactly what changed and why the earlier judgement was still right
about the code it deleted.

## 1. The problem

Getting pixels out of one repository and into a device, a browser, a desktop
window and a test runner has two obvious shapes, and both leak:

1. **Every consumer rasterises.** Then the geometry rules, the coverage rule,
   the radius clamp, the dither and the aperture exist N times, and drift the
   moment one of them is edited (`docs/DISPLAY.md` §8.1 exists because three
   independent circle rules were found in one tree).
2. **One consumer rasterises and ships pixels.** Then the wire is a
   framebuffer: 57,600 bytes per RGB222 frame, and a mirror has to decode a
   picture rather than the intent behind it. It also makes partial updates the
   producer's problem, which is backwards.

There is a third shape, and this is it:

3. **The producer emits drawing ops; the host executes them with the engine.**
   One rasteriser, in native integer C, produces every pixel. The same op bytes
   are the mirror transport. Cost scales with *intent*, not area: a typical UI
   frame is tens of bytes, and the design vocabulary was already the frozen KDP
   v2 opcode space — so the mirror wire and the draw list are one artefact
   rather than two that have to agree.

The price is that a decoder has to exist on the consuming side. §5 explains why
that decoder is deliberately a display list and not a scene graph, and §5 lists
exactly which ops it draws and which it refuses to fake.

## 2. The decision, and what it supersedes

**2026-10-21 — deleted `ops/ops_codec.c`** (714 lines). The stated reason, quoted
from `README.md`: 15 of its 16 declared engine symbols never existed; keeping a
serialiser for a model the renderer does not have was pure liability.

That judgement was correct about that file, and the replacement keeps the reason
it was correct as a mechanical check rather than a good intention:

| then | now |
|---|---|
| 15 of 16 `engine` symbols were phantom names (`gfx_prim_*`) | `kdp/tools/genops/genops.py` fails the build if an op's `engine` is not declared in a public header; every surviving name resolves (`c_clear`, `c_rect`, `c_disc`, `c_line`, `c_text`, `c_cd_disc`, `c_clip_push`, `c_clip_pop`) |
| the codec was hand-written against the table's prose | payload sizes, field order and emit bodies are **generated** from `ops.json`; `genops.py --check` regenerates and compares every committed artefact |
| nothing consumed the table, so nothing could catch drift | the executor drives the real colour API, and the `ops-stream` gate proves writer+executor is byte-identical to calling those verbs directly |
| no consumer existed to disagree with | the executor classifies **every** opcode, and the gate proves the classification covers the table in both directions |

**2026-11-02 — ops-out.** The op stream becomes the library's second surface,
because the guest/host split puts the producer on one side of a sandbox
boundary and the rasteriser on the other. The producer cannot call `c_rect`
across that boundary; it can append `0x02`. The 2026-10-21 text is therefore
amended in one sentence: *a consumer that reads the wire decodes it in its own
layer* — and that layer now ships here, because otherwise every host writes it
again and they diverge, which is the failure the 2026-10-21 note was written to
avoid.

## 3. The wire

Authority: `kdp/ops/ops.json` → `wire`, rendered into
`kdp/ops/generated/ops_wire.h` and mirrored byte-for-byte into
`gyrfalcon/ops/generated/ops_wire.h`.

```
frame  := header(6)  op*  END_FRAME(opcode + u16 crc16)
header := u8 version=2, u8 frame_seq, u8 chunk_index, u8 chunk_count,
          u8 flags, u8 reserved
op     := u8 opcode, payload fields in table order, blob when the op declares one
```

* **Little-endian everywhere**, written and read byte by byte
  (`gfxi_put_*` / `gfxi_get_*`). No struct is cast at a buffer, so the wire has
  no dependence on host byte order, alignment or padding — a Cortex-M55 guest
  and a browser produce the same bytes.
* **The CRC is CRC-16/CCITT-FALSE** (poly `0x1021`, init `0xFFFF`, no
  reflection, no final xor) over the payload: everything after the 6-byte header
  up to and excluding the `END_FRAME` opcode. Known answer: `0x29B1` for
  `"123456789"`, asserted by the gate.
* **The flag-clear walk has no per-op length prefix.** An op's payload size
  comes from the generated layout table: `fixed` bytes, plus for a blob either
  `len_field × unit` read out of the op's own payload or a constant. That is
  enough for a decoder to walk a frame without interpreting a single value.
* **The flag-clear walk is closed.** Because length is not self-describing, an
  unknown opcode cannot be skipped; the executor reports `GFX_EXEC_MALFORMED`
  rather than guessing a length and desynchronising the rest of the frame.
  Adding an op is therefore a decoder-visible change — a cost paid
  deliberately at pin time, where the guest module and its host are bound to
  each other by sha256, instead of being discovered at run time.

### 3.1 Two walks, one table (framing accepted as KDP v0.0.1; library now 0.1.0)

The six-byte header is unchanged; bit 0 of `flags` selects the walk and byte 0
stays version 2. Core opcodes `0x00–0xBF` are fixed-walk in **both** dialects,
which is why every committed flag-clear vector and every golden frame is
untouched. When the bit is set, an extension opcode `0xC0+` is emitted as
`opcode, u8 n, payload[n]`; `n` comes from the generated
`GFX_OP_<OP>_EXT_LENGTH` macro, never from a hand-written literal. A known
extension's `n` must equal the table's payload bytes: `kdp_frame_decode`
refuses a mismatch or an extension too short to table-check by name and hands
nothing to the consumer. An unknown extension is skipped and named
(`KDP_UNKNOWN_EXTENSION_SKIPPED`), so a newer sketch cannot desynchronise an
older mirror. The CRC covers the length bytes AND, for a flagged frame, the
6-byte header: the flag picks the walk, so leaving it outside the CRC would let
one flipped header bit re-parse a frame that already passed its CRC into a
different picture. A flag-clear frame keeps the payload-only range, which is why
no frame ever produced changes a byte. A flag-blind decoder refuses every
flagged frame by name (`KDP_FLAG_BLIND_REFUSED_FLAGGED_FRAME`) instead of
guessing a walk. leafOS replay is that flag-blind consumer: a flagged frame is a
counted, named skip before any segment paints.

`text` (`0x06`) is a CORE op, so it never carries a length byte and has no u8
ceiling — its text is bounded by the frame, not by a dialect byte. The two
extension text rows do have one, because their whole payload must fit the
generated u8: `text_angle` (`0xC2`) and `text_styled` (`0xC3`) have an 11-byte
fixed part, so their ceiling is `n <= 244`; `text_run` (`0xCC`) has 13 bytes and
its ceiling is `n <= 242`. Those are the generated `GFX_OP_*_N_MAX` macros
(`GFX_WIRE_EXT_PAYLOAD_MAX - fixed`), not numbers a writer may restate. See
`docs/KDP_V0.0.1_ADR.md` for the accepted decision and `kdp/README.md` for the
gate rows.

`frame-dialect` pins the committed vectors, the CRC known answer `0x29B1`,
flagged extension vectors, the two named refusals and the unknown-op skip.
`cross-engine-byte-identity` emits a flagged core-only frame, then a second
flagged frame with a known extension, an unknown extension and a core op.
Both execute with gyrfalcon's `gfx_exec_frame_res`; work buffer, `gfx_stats`,
touched pixels, packed pixels and frame hashes match the same pictures emitted
directly. The known extension's u8 length is checked against the generated
table, the unknown extension is skipped and named, and no pixel source moves.
* **Chunking is declared and refused, not silently ignored.** `chunk_index` and
  `chunk_count` are carried by the header and reassembled by NOTHING: both
  decoders refuse a frame that declares a split (`KDP_FRAME_CHUNKED_UNSUPPORTED`
  / `GFX_EXEC_CHUNKED_UNSUPPORTED`) and only the default chunk 0 of 1 is
  expressible. Drawing a fragment would paint a truncated scene that still looks
  like a frame, which is the one failure mode validation order exists to
  prevent. If a transport ever needs slices, reassembly lands with its own test
  or not at all.
* **Validate before drawing.** The executor walks the op list once computing
  payload sizes (touching no pixel), checks the CRC, and only then draws. A
  truncated or corrupt frame leaves the canvas byte-identical, which the gate
  asserts by snapshotting the work buffer — "rejected" and "half drawn" are
  indistinguishable to a caller that only reads a status code.

## 4. The two halves

**Writing** (`gfx_op_writer`, `gfx_emit_*`). The caller supplies the arena; the
writer owns no memory. Emit is atomic: `gfx_op_reserve` moves the committed
length in the same call that hands back the slot, so a failed emit changes
nothing and a frame can never end with half an op in it. `w.dropped` counts
rejects, so a full arena is visible rather than silent. `gfx_op_end` appends
`END_FRAME` + CRC in one 3-byte write — and it is the **only** writer of that
op: there is no `gfx_emit_end_frame`, because the CRC covers everything before
it, so a per-op emitter could only produce a frame the decoder rejects or one
whose CRC the caller cannot compute.

Every payload field offset exists as a generated `GFX_OP_<OP>_<FIELD>_OFF`
macro and the decoder spells those instead of literals. Reordering or inserting
a field in `ops.json` therefore moves the emitter and the decoder together; the
remaining hand-written half is the field's *signedness*, which the identity gate
pins by decoding asymmetric values and comparing against the engine verbs.

**Executing** (`gfx_exec_frame`). Decode, dispatch, report. The result is not a
boolean: it carries `status`, the offending `opcode`/`offset`, `ops_seen`,
`ops_drawn`, `ops_skipped`, the first skipped opcode with its reason,
`clip_unwound`, and the canvas' cost record. A frame that carries an op this
build cannot draw still draws everything it can — and says so.

Clip is **frame-scoped**, enforced by an epilogue: whatever a frame leaves
pushed, the executor unwinds at `END_FRAME`, and `clip_unwound` reports it. The
canvas' clip depth after any frame is exactly the depth it had before it, so a
frame cannot brick the display by opening a clip it never resets — and a host
clip installed before the frame survives it.

## 5. What it draws, and what it refuses to fake

Forty-three opcodes are drawable today:

| opcode | op | engine verb |
|---|---|---|
| `0x00` | `end_frame` | — (framing) |
| `0x01` | `clear` | `c_clear` |
| `0x02` | `fill_rect` | `c_rect` |
| `0x03` | `round_rect` | `c_round_rect` (a TRUE rounded rect: the corner is the disc predicate) |
| `0x04` | `circle` | `c_disc` (integer lattice rule, `DISPLAY.md` §8.1) |
| `0x05` | `line`, width 1 | `c_line` |
| `0x06` | `text` | a committed glyph atlas, else `c_text` (built-in 6×8 face) |
| `0x07` | `blit` | a committed IMAGE LOD, 1:1 (`include/gyrfalcon_res.h`) |
| `0x08` | `triangle` | `c_triangle` (top-left fill rule) |
| `0x0B` | `cd_disc` | `c_cd_disc` |
| `0x40` | `clip` | `c_clip_push` |
| `0x41` | `clip_reset` | `c_clip_pop` (unwinds only what this frame pushed) |
| `0x42` | `blend_mode`, a mode the engine composites | `c_blend_mode` (canvas state) |
| `0x43` | `transform` | `c_xform_set` (vertex-defined primitives only; extent ops refuse by name) |
| `0x44` | `transform_reset` | `c_xform_reset` |
| `0x45`–`0x4A` | `push`, `pop`, `fill`, `no_fill`, `stroke`, `no_stroke` | the bounded state stack and the pen (`src/pstate.c`) |
| `0x4B` | `ring` | `c_ring` (the pen's stroke) |
| `0x4C` | `arc` | `c_arc` (the pen's stroke) |
| `0x4D` | `ellipse` | `c_ellipse` (the pen's fill) |
| `0x4E` | `polygon` | `c_polygon` (triangle's top-left rule, one vertex blob) |
| `0x4F` | `curve` | `c_curve` → `c_polygon` (tessellates, then fills through the polygon) |
| `0x50` | `pen_alpha` | `c_pen_set_alpha` (canvas state) |
| `0x51` | `pen_rect` | `c_rect` (the pen's fill) |
| `0x52` | `pen_disc` | `c_disc` (the pen's fill) |
| `0x53` | `pen_rgb888` | `c_pen_set_rgb888` (canvas state) |
| `0x80` | `res_declare` | `gfx_res_declare` (one LOD of a resource) |
| `0x81` | `res_chunk` | `gfx_res_chunk` (contiguous, inside the declared size) |
| `0x82` | `res_commit` | `gfx_res_commit` (the drawable barrier, `KDP.md` §4 rule 2) |
| `0x83` | `res_evict` | `gfx_res_evict` (`KDP.md` §4 rule 4) |
| `0x84` | `font_face` | `gfx_res_font_face` (a face, its atlas flag, its fallback) |
| `0xC3` | `text_styled` | `c_text` (aligned width from the face) |
| `0xC4` | `palette_set` | three 8-bit slots in frame state |
| `0xC5` | `line_rgba` | `c_line` (exact RGB888 + alpha, no 565 round trip) |
| `0xC6` | `rect_outline_rgba` | `c_rect_outline` (the engine's four-bar fold) |
| `0xC7` | `point_rgba` | `c_point` (an exact `lk_rgba` at one pixel) |
| `0xC8` | `coverage_blit` | `c_blit_a8` (frame-local 8-bit mask in an 8-bit ink) |
| `0xC9` | `sprite` | `gfx_res_draw_sprite` (one RGB444 art loop: rotate / 1:1 / mirror-fade) |
| `0xCA` | `image` | `gfx_res_draw_image_scaled` (one RGB444 art loop: source-size-aware scaling into any box) |

Six opcodes are classified unsupported **with a reason**, and the gate pins
that set: `gradient_linear` (`0x09`), `gradient_radial` (`0x0A`), `input_desc`
(`0xC0`), `input_state` (`0xC1`), `text_angle` (`0xC2`) and `text_run` (`0xCC`).
`log_i32` is a wasm import with no wire op, so it is not an opcode at all.
The rule behind it:

> An op the executor cannot draw is reported, not approximated. `g_class`
> in `src/ops_exec.c` is the authority for that decision; a state op can be
> fully supported without naming a single engine draw symbol in `ops.json`.

A rounded rect built from a rect plus four discs, a thick line built from
parallel runs, a gradient built from bands — each is a rasteriser in disguise,
and a second mirror would not share it. The moment two mirrors disagree about a
decomposition, the panel and the browser disagree about pixels, which is the
exact failure this whole layer exists to prevent. So the two gradients, the
two input rows, `text_angle` and `text_run` are named and refused, alongside
the conditional payloads below. Payload-conditional support:
`line` width other than 1; `text` at a size other than 1; `blit` whose box is
not the committed LOD's own box (no scaler) or whose format is jpeg/png (no
decoder); `res_*` past a store bound; and `blend_mode` with one of its two
RESERVED mode bytes (`0` SRC, `2` SRC_IN — Porter-Duff operators that need a
destination alpha the working buffer does not store). Each is skipped with a
reason, never drawn as something else.

Consequence worth stating plainly: **the supported list is the executor's
capability list, as classified by `g_class`.** Pen and state ops are supported
without a named draw verb; the ops that really are unsupported have a reason
in that table. If a producer needs a radial gradient, the answer is an engine
verb and a golden, not an op-level workaround.

### 5.1 The resource store

`res_declare` / `res_chunk` / `res_commit` / `res_evict` (`0x80`–`0x83`) feed a
bounded, allocation-free store that `blit` and `text` read; `font_face` (`0x84`)
declares a face, whether it has a glyph atlas and what it falls back to. The
store is `include/gyrfalcon_res.h`, its implementation is `src/res_store.c`, and
its rules are `KDP.md` §4 and §5.

- **It is the CALLER'S, not the canvas'.** `gfx_exec_frame_res(canvas, store,
  frame, len)` takes it; `gfx_exec_frame` passes none, which is why every
  existing caller keeps its exact behaviour (a `blit` with no store draws
  nothing, a `text` with no store uses the built-in face). The reason it is not
  a field in `lk_ccanvas` is measured: leafOS embeds `lk_ccanvas` **by value** in
  `lk_core` and gates `lk_core`'s exact size.
- **Budget: 769 KiB, stated as a compile-time assert.** The payload pool is
  `GFX_RES_SLOTS` (2) × `GFX_RES_LODS` (2) × `GFX_RES_LOD_BYTES` (196,608) = 786,432 B,
  plus at most `GFX_RES_BOOKKEEPING_BYTES` (1 KiB) of descriptors, so
  `GFX_RES_STORE_BYTES` (787,456) is the ceiling and `_Static_assert(sizeof(
  gfx_res_store) <= GFX_RES_STORE_BYTES)` is what pins it. The window was raised
  from 65,536 B so one LOD holds the original 32 px / pxrange 4 Book MSDF face
  (163,080 B): the 16 px / pxrange 2 rebake fitted the old window but changed
  glyph topology (holes in T/M/N/Z/*), so the full quality cascade won for
  leafOS v0.35.0. Nobody allocates: the
  pool is one array, each LOD owns a fixed window in it, and there is no free
  list, no compaction and no arithmetic that can drift.
- **A missing resource draws NOTHING** (`KDP.md` §4 rule 3). A `blit` of a
  resource with no committed LOD — never declared, declared and never committed,
  or evicted — is a COUNTED, NAMED skip: no placeholder, no blank rectangle, no
  cleared frame, and the pixels already on the canvas are exactly the pixels that
  remain. A LOD that never finishes arriving keeps the previous committed LOD on
  screen, which is the whole point of the commit barrier.
- **`text` resolves the face in `KDP.md` §5's order:** a committed glyph atlas
  for the font id (when its `font_face` set `KDP_FONT_FLAG_HAS_ATLAS`), then the
  face its `fallback_font_id` names and that face's own fallback chain, then the
  system face — which here is the one local face, the built-in 6×8 table. There
  is no second glyph rasteriser: an atlas is a TABLE of one-bit cells the
  producer streamed, plotted by the same `c_plot` per inked pixel that `c_text`
  uses for `font_6x8`.
- **Nothing is decoded.** `KDP.md` §3.1's format enum includes jpeg and png; the
  store holds such a payload and `blit` refuses it BY NAME, because a decoder is
  not this layer's business. A `blit` whose wire box differs from the LOD's own
  box is refused for the same kind of reason: 1:1 or nothing, since there is no
  scaler.

### 5.2 The transform stage: why an extent op is refused by name

`transform` (0x43) puts an affine matrix in force for the emission that
follows. A primitive defined by VERTICES — a segment's two endpoints, a
triangle's three, a polygon's *n*, a curve's control points — is transformed by
moving those vertices. The verb's own fill rule, clip, aperture, dirty
bookkeeping and touched count are untouched, because the matrix changes WHICH
pixels are inside and never how a pixel is written.

A primitive defined by an axis-aligned EXTENT — `x,y,w,h` or a centre plus a
radius — has no vertices to move. Under a rotation its rows become sheared
spans, which is inverse mapping and a different rasteriser. Until that exists
such an extent op is REFUSED — counted, named, no pixels — rather than drawn as
if the matrix were not there. Two consumers refuse something narrower than
"non-identity": `ring` and `arc` TAKE a pure translation, because their centre
is a vertex and their radius and BAM16 angles are invariant, and refuse a scale
or a rotation (a non-uniform scale makes an ellipse this build has no verb
for). `text` is wire v8's one extent-shaped EXCEPTION: a glyph run has Q16
anchor and origin POINTS, so identity, translation and orientation-preserving
similarity maps are exact. The affine part moves those points, the matrix angle
is recovered by nearest match in the committed 256-entry BAM sine table and
composed into `run.angle_bam16`, and the uniform scale (integer square root)
multiplies em and the band/shadow distances. Shear, mirror, non-uniform and
singular matrices are named refusals, because Sepia has one BAM16 angle and one
Q8 em and cannot represent them. Vertical centring remains caller-side.

| op | reason | what the reason means |
|---|---|---|
| `fill_rect` | a non-identity transform is not applied to an extent | rows would shear; no inverse-mapping route |
| `round_rect` | a non-identity transform is not applied to an extent | an extent plus a corner radius: neither is a vertex |
| `circle` | a non-identity transform is not applied to an extent | centre and radius are invariant only under translation |
| `ellipse` | a non-identity transform is not applied to an extent | a sheared ellipse is a different parametric walk |
| `text` | the transform matrix is a shear / a mirror / not a uniform scale / singular | v8: a similarity moves Q16 glyph points and composes the BAM16 angle; these four are not representable by one angle and one em |
| `cd_disc` | a non-identity transform is not applied to an extent | the same centre-and-radius shape as `circle` |
| `blit` | a non-identity transform is not applied to an extent | an image is w × h packed rows with no vertices |
| `image` | a non-identity transform is not applied to an extent | the scaled image's box and source rows have no vertices |
| `rect_outline_rgba` | a non-identity transform is not applied to an extent | the same w × h extent as `fill_rect`, with a bar thickness |
| `coverage_blit` | a non-identity transform is not applied to an extent | a mask is w × h packed rows, like `blit` |
| `pen_rect` | a non-identity transform is not applied to an extent | exactly `fill_rect`'s shape and wire convention |
| `pen_disc` | a non-identity transform is not applied to an extent | exactly `circle`'s shape and wire convention |
| `ring` | the transform matrix is not a pure translation | scale/rotation needs an ellipse or a moved angle |
| `arc` | the transform matrix is not a pure translation | as `ring`, plus rotated BAM16 angles |
| `line`, `line_rgba`, `point_rgba`, `triangle`, `polygon`, `curve` | the transform matrix is singular (determinant 0): the vertex set has no interior | legal state, undrawable content: every vertex collapses onto a line or a point (`line_rgba` maps both endpoints; `point_rgba` maps its one vertex) |

A singular matrix is NOT refused at `transform`: an animation that scales to
zero passes through it, so it is legal canvas state. What it makes undrawable
is refused per emission, counted and named — the difference between "the frame
said so" and "the verb silently drew nothing". The reason is returned once per
emission, BEFORE the op's own gates, so a producer is told about the transform
rather than about its payload.

### 5.3 The payload-conditional skips, in full

These are the run-time refusals a supported op can still produce. Each is one
counted skip with a reason in `first_skipped_reason`; the frame continues.

- **`text` at a size other than 1.** The built-in 6×8 face and every streamed
  atlas have exactly one size, because a glyph cell is a table entry and not a
  scalable outline; scaled text has no engine verb.
- **`blit` with no committed LOD** (`KDP.md` §4 rule 3). Nothing is drawn, and
  the frame is left exactly as it was: no placeholder, no blank rectangle, no
  cleared panel. A LOD whose stream has not finished is the same case, which is
  what the commit barrier is for.
- **`blit` whose box is not the committed LOD's own box.** The op carries `w/h`
  and the LOD declares its own; a box that differs would need a scaler this
  build does not have, and drawing it 1:1 into the wrong box would be a picture
  that looks right while the op is a lie.
- **`blit` of a jpeg or png payload.** Those formats are declared and stored but
  have no decoder here, so there is nothing to draw and nothing to validate.
- **`blend_mode` with one of the two RESERVED mode bytes** (`0` SRC, `2`
  SRC_IN). They are Porter-Duff operators that need a destination alpha, and the
  working buffer stores none.
- **`transform` whose third row is not `{0, 0, 65536}`.** That row is constant in
  an affine map, so a payload that says otherwise is a projective map this
  rasteriser cannot apply. It is refused and the matrix in force is left
  UNCHANGED — taking the first six fields and pretending would draw a frame the
  producer did not ask for.
- **`pen_rgb888` with a `which` that is neither `LK_PEN_INK_FILL` (0) nor
  `LK_PEN_INK_STROKE` (1).** There is no third half of the pen, so nothing is
  written rather than one half being guessed.
- **A draw that needs a pen which is off** (`no_fill`, `no_stroke`), or whose
  stroke weight is 0. Legal state — the wire can say it — and it draws nothing;
  the reason says which pen is missing.
- **`coverage_blit` whose mask blob is shorter than its box's rows.** The
  payload declares `n` bytes, and `c_blit_a8` has no length and would walk row
  `yy` from `cov + yy*stride`; without this bound a malformed frame could read
  past the bytes the op owns. `stride < w` is left to the verb's own guard, so
  that degenerate input stays byte-identical to a direct call.
- **Caps that are structural:** a polygon with fewer than three vertices has no
  interior; a polygon or curve past `C_POLY_MAX_VERTICES` / `C_CURVE_MAX_POINTS`
  is refused whole rather than clipped; and the curve tessellator's own reason
  (`the curve produced nothing to fill`) reaches the frame result rather than
  being replaced by a second explanation.

The reasons themselves are deliberately terse: a NAME (the op) and one clause
saying what is missing. Every byte of a reason string is compiled into the
shipped `wasm32` module's data section, so the essays live here and in
`DISPLAY.md` §7.2 instead. Trimming them to name-plus-one-clause moved the
leafOS module's data section by 2,654 B (13,860 → 11,206) and the module by the
same 2,654 B (133,622 → 130,968); the code section did not move at all (115,812 B
before and after), because only the data segment changed. Both figures are from
`node scripts/build-leafos-wasm.mjs --kin-engines <tree> --out <dir>` on the
parent commit and on this one, with the module's sections read back out of the
`.wasm`. The rule to keep is that a new reason is
`name: missing thing`, and the explanation goes in this section.

### 5.4 The four native RGB888 ops

`line_rgba` (`0xC5`), `rect_outline_rgba` (`0xC6`), `point_rgba` (`0xC7`) and
`coverage_blit` (`0xC8`) are additive wire ops: no existing opcode, payload,
vector or engine verb moved. Each one calls the verb its `ops.json` row names
— `c_line`, `c_rect_outline`, `c_point`, `c_blit_a8` — so the work pixels are
exactly what a direct call paints, including the shared clip, aperture, dirty
lines, `gfx_ops` and `touched_pixels`. `wire-rgbaops-byte-identity` compares all
of those, one op per frame and all four in z-order.

Why they exist: the four colour-bearing legacy draws carry `u16 colour` =
RGB565, and a host token chosen at 8 bits does not survive that word. The
accent `(80,140,255)` comes back as `(82,142,255)`, and on an RGB222 panel with
error diffusion those low bits move dither decisions and pixels. These rows
carry `r`, `g`, `b`, `a` as four `u8` fields instead, build one `lk_rgba` at the
executor boundary and hand it to the verb. There is no new quantiser: the
work buffer is still RGB888 and the panel is still quantised once, by the
existing frame path. `rect_outline_rgba`'s thickness `t` is the verb's own
four-bar fold (including `t*2 >= w/h`), and `coverage_blit` is a frame-local
8-bit mask with the verb's `(paint.a * cov + 127)/255` rule — not a resource
LOD and not a new image format.

They are native wire ops, not sketch imports: like `text_styled` and
`palette_set`, they add no wasm signature and no ABI declaration. The
transform split in §5.2 applies unchanged — the line's endpoints and the
point's coordinate are vertices, the outline's box and the mask's box are
extents. Hard blits and dithering stay on the C path; §5.5 adds the ONE art
loop that owns rotation and destination dithering.

### 5.5 The RGB444 sprite

`sprite` (`0xC9`) is a new DRAW row, additive after `coverage_blit`: no opcode,
payload, vector or engine verb moved. It carries a resource id, a destination
`x/y/w/h`, a BAM16 `angle`, two flag bits, a `dither` mode and a base `alpha`
(15 bytes). Its resource must be `GFX_RES_FMT_RGB444` (format 4, tight
2 B/texel, `(r << 8) | (g << 4) | b` little-endian): declared and byte-counted
at `RES_DECLARE`/`RES_COMMIT` like every other IMAGE LOD, and drawable at 1:1
by `blit` as well as by this op. A committed LOD in another format is a named
refusal, not an accidental 565 expansion.

It exists because leafOS paints three photographic blits with direct c_point
loops: the inverse-rotated medallion (`medallion.c` lk_radial_blit_medallion),
the 1:1 RGB444 tile with destination Bayer (`image.c` lk_image_draw) and the
mirrored, row-faded reflection (`image.c` lk_image_draw_reflect). One integer
loop in `src/sprite.c` covers all three. With `angle == 0`, (x, y) is the
top-left corner and the walk is exactly w x h, 1:1; with a non-zero angle,
(x, y) is the centre of the inclusive dx in [-w/2, w/2], dy in [-h/2, h/2]
square (the medallion's -r..r for a 2r x 2r resource), and each destination
pixel is inverse-mapped with the fused Q16 rule `(dx*cos + dy*sin + 32768) >>
16` / `(-dx*sin + dy*cos + 32768) >> 16`, clamped into the source box. The
+32768 is load-bearing: `lk_bam_sincos` answers twice its Q15 table, so cos 0
is 65534 and a truncating shift would shrink every offset. The FOOTPRINT is
part of that rule, evaluated before a source byte or a Bayer threshold is read:
a non-zero angle paints only the medallion DISC `dx*dx + dy*dy <= (w/2)^2`
(`medallion.c:342`), never the square's corners; an angle-0 square centred on
the panel is that medallion square and gets the same disc (`image.c:349`),
while a tile elsewhere keeps its corners; and MIRROR-Y + ROW-FADE directly
below the centre gets the disc mirrored about its foot, with `R = y - 120`
(`image.c:428`). `MIRROR-Y` reverses source rows; `ROW-FADE` sets each row's
alpha to `base*(h-1-j)/(h-1)` with a zero row skipped. Both are the two bits of
a bounded flags enum; `dither` is
the bounded pair 0 EXACT / 1 ORDERED, where 1 quantises at the DESTINATION
pixel through the existing Bayer 4x4 table, so the phase is the panel's and
never the art's. Unknown bits, unknown dither, a non-RGB444 LOD, a box that is
not the LOD's own box and a non-identity canvas matrix are each counted,
NAMED refusals that move no pixel. There is no scaler, no second rasteriser,
no second transform path and no float. `sprite-blit-leafos-parity` compares the
work buffer byte-for-byte with an independently coded reference of that
integer arithmetic and all three leafOS footprints, over several angles,
sizes, mirror/fade and dither modes, and checks every refusal leaves the frame
unchanged.

### 5.6 The scalable RGB444 image

`image` (`0xCA`) is the additive sibling of `sprite`, not a change to it.
`blit` (7) insists the box is the LOD's own box and `sprite` (0xC9) does too;
leafOS's BROWSE art instead scales source tiles into destination boxes
(`image.c` `lk_image_draw` and `lk_image_draw_reflect`). This row carries the
resource id, destination `x/y/w/h`, bounded flags, a dither mode and a base
alpha (13 bytes), and reads the SOURCE width/height only from the highest
committed RGB444 LOD the store answers — no second hand-mirrored size table.

The mapping is leafOS's integer map, not an approximation: `sx = w==1 ? 0 :
i*(sw-1)/(w-1)`, `sy = h==1 ? 0 : j*(sh-1)/(h-1)`, and REVERSE-Y takes
`(sh-1) - j*(sh-1)/(h-1)` (with `h == 1` keeping `sh-1`). ROW-FADE uses
`base*(h-1-j)/(h-1)` (`h == 1` keeps `base`), skipping rows that round to zero.
Quantisation is ONCE at the DESTINATION pixel through `lk_color_quant_px`, so
the Bayer phase is the panel's; one nested integer loop writes through
`c_plot`, the engine's one work writer. Unknown flags, a non-RGB444 LOD, a
missing/uncommitted LOD, a zero extent, an unaddressable source and a
non-identity canvas matrix are counted, NAMED refusals that move no pixel.

Unlike `sprite`, which infers its three footprints from angle/box/flags, the
two clip predicates here are EXPLICIT producer selectors: `CLIP-MEDALLION`
applies the destination disc `dx*dx + dy*dy <= 88^2` about the panel centre
(the style's `LEAFOS_STYLE_MEDALLION_R` behind `image.c:338-340`), and
`CLIP-REFLECT` applies `rel*rel + (R-j)^2 <= R^2` with `R = w/2` and
`rel = dx-CX` (`image.c:425-432`). Both are evaluated before a source read or
a quantiser call: an excluded pixel is not drawn. There is no float, no
allocation, no second rasteriser and no second transform path.
`image-draw-leafos-parity` compares the whole work buffer against an
independently coded reference of those leafOS loops across scaled-up/down
boxes, 1-pixel axes, both clips, both dither modes and panel-edge clipping,
and checks that every named refusal changes no pixel.

## 6. What the gates prove

`ops-stream` (`gyrfalcon/tests/test_ops.c`) and the companion
`wire-rgbaops-byte-identity` entry (`gyrfalcon/tests/test_wire_rgbaops.c`) are
two CTest entries; the table below names the claims proved by the ops-stream binary:

| claim | proof |
|---|---|
| writer + executor == direct engine calls | the canonical scene (twelve opcodes) renders into two canvases, compared byte-for-byte on `work`, plus `gfx_ops`, `touched_pixels` and `dirty_lines`; a second scene proves `blend_mode` against `c_blend_mode` the same way |
| a rejected frame paints nothing | eight rejection cases (short, bad version, unknown opcode, truncated payload, blob overrun, trailing bytes, bad CRC, NULL frame), each compared against a snapshot |
| nothing is skipped silently | the classification is enumerated and compared to the layout table in **both** directions — a missing row cannot hide behind the "not in the table" fallback; the supported count is pinned at 43, and a reserved `blend_mode` byte is the negative control for "a skip writes nothing" |
| the emitter cannot drift from the wire | the runtime layout row, the generated `GFX_OP_<OP>_PAYLOAD` macro and the row's own size agree for every opcode; `gfx_op_payload_size` is read back for each; the decoder's field offsets are generated macros; a committed 107-byte vector pins a whole frame |
| clip is frame-scoped | an unbalanced frame reports `clip_unwound` and leaves the depth where it found it; a later frame still draws outside it; a host-installed clip survives a balanced frame |
| the CRC and the colour conversions are exact | CRC known-answer `0x29B1`; `from_rgba(to_rgba(v)) == v` for all 65,536 RGB565 words |
| a refusal is its NAME plus ONE clause | every extent op is driven under a non-identity matrix, and each reason must begin with the primitive's name and carry no second clause (no `, so `, no `; `, no definitional preamble) — the pin that stops the §5.3 essays growing back into the module |
| the RGB444 sprite matches the leafOS loops | `sprite-blit-leafos-parity` (`tests/test_sprite_blit.c`) drives the op through `gfx_exec_frame_res` and compares whole work buffers with an independent integer reference across rotations, sizes, mirror/fade, both dither modes and clipped origins; bad format, flags, dither and box are named refusals with no pixel moved |
| the generic image matches the leafOS scaled loops | `image-draw-leafos-parity` (`tests/test_image_draw.c`) drives `0xCA` through `gfx_exec_frame_res` and memcmps the whole work buffer against an independently coded direct reference of `image.c`'s scaled/reversed/faded clip math, over scaled-up/down boxes, `w==1`/`h==1`, both footprint selectors, both dither modes and panel edges; bad format, flags, dither, box and missing LOD are named refusals with no pixel moved |

The vector, `gyrfalcon/ops/vectors/kdp_v3_scene.hex`, is the cross-repo
conformance artefact. Any host that emits KDP v3 — a platform encoder, a
browser mirror, a desktop viewer — reproduces those 107 bytes or finds out why
not. Regenerate deliberately with:

```bash
./build/host-debug/gyrfalcon-ops-tests --emit    # rewrites and prints the file
./build/host-debug/gyrfalcon-ops-tests           # compares
```

## 7. How a host uses it

```c
/* Producer side: an arena, a frame sequence number, ops. */
static uint8_t arena[512];
gfx_op_writer w;
gfx_op_begin(&w, arena, sizeof arena, frame_seq);
gfx_emit_clear(&w, 0x0841);
gfx_emit_fill_rect(&w, 8, 8, 64, 24, 0xF800);
gfx_emit_clip(&w, 0, 0, 120, 120);
gfx_emit_circle(&w, 120, 120, 40, 0x07E0);
gfx_emit_clip_reset(&w);
gfx_op_end(&w);                       /* arena[0..gfx_op_frame_len(&w)) is the frame */

/* Consumer side: validate, then draw with the engine. */
gfx_exec_result r = gfx_exec_frame(&canvas, arena, gfx_op_frame_len(&w));
if (r.status != GFX_EXEC_OK) { /* rejected: nothing was drawn */ }
if (r.ops_skipped != 0) { /* r.first_skipped_opcode / _reason */ }

/* A host that streams resources declares ONE store and passes the same object
 * to every frame, because a LOD committed in frame N is what frame N+5 draws. */
static gfx_res_store res;                    /* 769 KiB, caller-owned (§5.1) */
gfx_res_init(&res);
r = gfx_exec_frame_res(&canvas, &res, arena, gfx_op_frame_len(&w));
```

A producer that wants to know what a host will draw asks `gfx_op_supported()`
before emitting, rather than discovering it as a counted skip.

## 8. Open

* **Text has one streamed face at a time, at one size.** `font_face` and the
  glyph-atlas resource are implemented (§5.1), so a face arrives as a resource
  and `text` resolves it; there is no MSDF sampler and no second glyph
  rasteriser in the engine, and the atlas is one-bit cells at a fixed size.
  The host-side producer now lives in `sepia/` (baker plus integer runtime),
  but the engine still owns no MSDF sampler: leafOS consumes Sepia and emits
  coverage through the wire's `coverage_blit` (0xC8), so `text` here still
  draws the built-in 6×8 face.
* **No image decoder; one integer scaler.** `blit` draws a committed
  RGB565/RGB565A/RGB444 LOD at 1:1; jpeg/png payloads are stored and refused
  by name, and a wire box that differs from the LOD's own box is refused there.
  `sprite` (§5.5) rotates or mirrors that same box with ONE integer loop and
  still does not scale it. `image` (§5.6) is the ONE loop that scales a
  committed RGB444 LOD into an arbitrary box, with the leafOS integer map and
  explicit footprint selectors; it does not decode jpeg/png or apply a canvas
  matrix.
* **No retained scene graph.** What outlives a frame is the clip stack and the
  state stack, and both are restored at `END_FRAME` (§4); the resource store is
  the ONE thing a host keeps across frames on purpose, and it is the caller's
  object rather than canvas state (§5.1).
* **Op vocabulary growth is a wire version question.** See §3's closed-wire
  note; the version byte exists so that a future incompatible framing is
  detectable rather than ambiguous.

<!-- historical v5/v6 narrative end -->
