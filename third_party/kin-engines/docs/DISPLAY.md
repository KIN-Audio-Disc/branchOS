# The display contract

Authoritative for: geometry, the colour model, packing, the flush model, dithering
and what "deterministic frame" means. Everything below is a rule; anything not
stated here is free (panel driver, bus, backlight, vendor GPU internals).

Cross-cutting by design: the engine owns formats and packing, leafOS owns what it
asks to be drawn, the platform owns how it leaves the chip. After the repository
split this document lives in `kin-engines` (the format authority) and the platform
driver doc references it rather than restating it.

## 1. One working format, many packings

**The working buffer is `RRGGBB` — 24-bit, 3 bytes per pixel, no alpha stored.**

Alpha is a *paint* property, consumed while compositing into the working
buffer — source-over by default, or whichever mode `c_blend_mode()` sets, which
is the same one composite. It is never stored per pixel, because the buffer
holds the *result*; keeping alpha per pixel would double the cost to preserve
information nobody reads.

Why 8 bits per channel rather than the panel's own depth:

1. **Compositing, gradients and dithering need headroom the panel does not have.**
   Quantising before compositing is how you get banded gradients and a
   half-resolved alpha blend.
2. **The consumers with the most range are the ones that would suffer most.** The
   browser, desktop and iOS targets are 8-bit-per-channel (LCD/OLED class). A
   work buffer quantised to the *panel's* depth would band on exactly the output
   that could have shown the full range.
3. It is already the built shape: the colour path composites into a caller-owned
   RGB888 buffer and a single writer packs it (`c_quantize_frame`).

**Single-writer rule:** only the frame writer packs. Nothing else writes a packed
panel buffer. This is what makes "the panel shows what the mirror shows" true by
construction rather than by discipline.

### Packings

| Consumer | Packing | Bytes/px | Notes |
|---|---|---|---|
| V1 colour panel (LS012B7DD06) | **RGB222** | 1 | 64 colours, `rrggbb` in the low 6 bits; the datasheet GPU's TSC6 compression is 6-bit, so the packing is hardware-aligned |
| Mono tier (LS013B7DH03) | **1-bit** | 1/8 | line-addressed; ON/OFF/PATTERN/DITHER paint vocabulary |
| Wire / mirror (KDP) | **RGB565** | 2 | frozen wire format; the mirror decodes it |
| Browser / desktop / iOS | **RGBA8888** | 4 | the display's full range, so the emulator is not a degraded view |
| Native + wasm goldens | RRGGBB (working) | 3 | hashed directly — the byte-identity surface |

Adding a panel adds a **packing**, never an engine. That is the rule that keeps
the mono tier and the colour tier from becoming two renderers.

## 2. Geometry and timing

- **Canvas: 240×240.** The panel is round; the canvas stays a rectangle and every
  consumer applies the inscribed circle at compositor time. The aperture is
  centre `(120, 120)`, radius `120`: a pixel shows iff
  `(x-120)² + (y-120)² ≤ 120²`.
- **Frame rate: 30 Hz** (33.3 ms). The panel's own operational cycle is ~30–33 ms
  and its `fV` max is 33 Hz.
- **Tick vs frame.** The logical tick is the simulation clock; the frame is the
  output clock. They are **phase-locked** so frames stay reproducible, and a port
  runs a whole number of ticks per frame. `AGENTS.md` §2 fixes the tick at 60 Hz,
  so a 30 Hz frame is **two ticks**.

  The reason the tick is not simply equal to the frame is **input latency**: ring
  events are drained by the tick, so the tick rate bounds how long a tap or a
  rotation sits in the queue before it can change state. At 30 Hz that bound is
  33 ms of added latency for no visual benefit, because the extra state can only
  be seen on the next frame either way; at 60 Hz it is 16 ms. Presentation stays
  at 30 Hz regardless. If CPU time ever becomes the binding constraint, 1:1
  (30/30) is the fallback — but it is a latency decision, not a free one.

  A port never passes elapsed milliseconds into the core; if a sketch wants
  milliseconds it derives them from the tick.
- **A full-frame transfer essentially consumes the whole budget**, so partial
  flushing is **mandatory**, not an optimisation. A frame that must be rebuilt in
  full cannot hit 30 Hz with anything else on the bus.

## 3. The flush model

- **Dirty lines** — one bit per gate line, maintained incrementally, plus a dirty
  rect (union bbox) for diagnostics. `panel_bytes == dirty_lines × stride`.
- On the colour tier the flush is **line-only**: region addressing is not settled
  (`KIN_SPEC` O13b), so anything finer is provisional.
- Cost is measured, never estimated: `dirty_lines`, `panel_bytes`, `gfx_ops`,
  `touched_pixels`, an estimated cycle count, and a **relative** power score. The
  power figure stays labelled relative until real coefficients exist — a
  fabricated number is worse than no number.
- Panels spend power **on change**. Dirty lines are the currency of this design.

## 4. Dithering

- **Ordered Bayer 4×4, in the frame writer only.** An op is defined in the working
  format; dither is a packing decision, never part of op semantics.
- **Exact levels snap.** Where the working value is already representable in the
  target (0/85/170/255 for RGB222), the output is that value exactly and no dither
  is applied — so flat fills and text stay clean and only in-between values spread.
- Dithering is the **last** step and off by default in development; it is polish,
  not render-path architecture.
- **Spatial only, and that is a power decision.** No temporal dither, no error
  diffusion. A per-pixel temporal phase would make every dithered pixel dirty on
  every frame, so the panel would be rewritten continuously instead of flushed by
  dirty lines — the flush model in §3 is the reason the answer is no, not an
  aesthetic preference. Bits 7..6 of an RGB222 pixel are therefore **reserved and
  never written**: `fb` stays a pure function of the draw calls, which is what
  makes the golden hashes mean anything.

### 4.1 The output-side palette LUT

`c_quantize_frame_lut(c, lut[64])` packs through a caller-owned 64-entry table:

```
fb = (lut[v & 0x3f] & 0x3f) | (v & 0xc0)
```

- The **index** is masked to the 6-bit code space, so the read is always in
  bounds; the **table's result** is masked to `0x3f`, so an entry cannot inject
  bits 6..7; the input byte's `0xc0` is ORed back, so the reserved field survives
  a colour remap. `lut == NULL` is exactly `c_quantize_frame`.
- An **identity table reproduces `c_quantize_frame` byte for byte**, and that is
  a gate, not a claim: a palette stage that is not provably a no-op when bypassed
  is a way to move pixels silently.
- It exists for palette swaps, tints and fades **without redrawing an op**, and
  for palette cycling by rotating the table between frames. It is a fused pass,
  not a post-pass, precisely because the pack would have zeroed the reserved bits
  before a post-pass could preserve them.
- It costs about one third again a plain frame pack (~+34 % measured, one
  destination read and one dependent table load per aperture pixel). A caller
  that does not need it should keep calling `c_quantize_frame`.

## 5. Determinism

- Same `(registry, input log, tick count)` ⇒ byte-identical **working buffer** and
  byte-identical **packed output**, on every consumer, every backend, every
  compiler.
- The hash is taken over the working buffer (FNV-1a), so goldens are
  packing-independent where they should be and per-packing where they must be.
- **A backend is admitted only when byte-identical to the software reference.** No
  tolerance windows: a tolerance is a drift you have agreed not to notice. This
  includes the GPU backend and the browser.

## 6. The scenarios this must fit

| # | Scenario | Geometry | Packing | Flush | Constraint |
|---|---|---|---|---|---|
| 1 | V1 colour device | 240×240 round | RGB222 | dirty lines, line-only | full frame ≈ the whole 33 ms budget |
| 2 | Mono tier | per LS013 (128×128 class) | 1-bit | line-addressed, explicit rows | 2 KB/frame; the low-power tier |
| 3 | Browser emulator | 240×240 round | RGBA8888 | full repaint per rAF | must be the *reference* view, not a degraded one |
| 4 | Desktop / iOS mirror | 240×240 round | RGB565 on the wire | per op stream | decodes the recorded stream; never re-renders from state |
| 5 | Native + wasm goldens | 240×240 | working RRGGBB | — | byte-identity is the test |
| 6 | A future panel | its own | **add a packing** | its own | no new engine, no fork of the op model |

Scenarios 1 and 3 are the pair that matters most: the same ops, the same tick
sequence, two packings — and the browser must be *helpful*, not merely correct,
which is why it gets the widest output rather than the panel's.

## 7. Memory, stated honestly

| Buffer | Bytes | Note |
|---|---|---|
| Working RRGGBB | 172,800 | the cost of accurate compositing |
| Packed RGB222 | 57,600 | one byte per pixel |
| Packed 1-bit mono | 2,048 | the mono tier's whole frame |
| Wire RGB565 | 115,200 | if a second full frame is ever held |
| KDP resource store | 787,456 | **optional, caller-owned** — see below |

The working buffer is ~30 % of `kin-base`'s 576 KB SRAM — a real cost, and the
reason the alternative exists:

- **RGB888 work (chosen):** correct compositing, correct gradients, correct web.
- **RGB565 work (rejected):** 115,200 B, saves ~57 KB, but alpha blends and
  gradients are quantised before they resolve, and the web view bands.

If memory pressure ever forces the smaller buffer, it must be a *tier* decision
with its own goldens — not a silent downgrade of the same code.

### 7.1 The KDP resource store

A host that streams images or glyph atlases over KDP pays for a store:
`gfx_res_store` in `gyrfalcon/include/gyrfalcon_res.h`, 787,456 B, **allocated by
the caller** and handed to `gfx_exec_frame_res(canvas, store, frame, len)`.
`gfx_exec_frame` takes none, so a host that streams nothing pays nothing and
behaves exactly as it did before the store existed.

```
pool   = GFX_RES_SLOTS (2) x GFX_RES_LODS (2) x GFX_RES_LOD_BYTES (196,608)
       = 786,432 B          one fixed window per LOD of each resource id
+      <= GFX_RES_BOOKKEEPING_BYTES (1,024 B)   slots, LOD records, faces
=      GFX_RES_STORE_BYTES (787,456 B)
_Static_assert(sizeof(gfx_res_store) <= GFX_RES_STORE_BYTES, ...)
```

The old window was 65,536 B. It held a medallion, a tile and a 1-bit atlas,
but not the original 32 px / pxrange 4 Book MSDF face (24 B header + 99 x 16 B
glyph records + 161,472 B atlas = 163,080 B, kerns omitted). The 16 px /
pxrange 2 rebake fitted but changed glyph topology (holes in T/M/N/Z/*), so the
owner chose the full quality cascade for leafOS v0.35.0: one window is
196,608 B (three wasm pages), a 768 KiB pool plus at most 1 KiB of
bookkeeping.

It is not a field in `lk_ccanvas` on purpose: leafOS embeds `lk_ccanvas` **by
value** in `lk_core` and gates `lk_core`'s exact size, so 769 KiB inside the
canvas would be a cost every core pays for a capability only a streaming
producer uses — and it would stop that gate at the next pin bump.

**A missing resource draws nothing** (`KDP.md` §4 rule 3). `blit` of a resource
with no committed LOD — never declared, declared but never committed, or
evicted — is a counted, named skip. It does not blank the frame, substitute a
placeholder or stall the stream: the pixels already on the canvas are exactly
the pixels that remain, and the op appears in `ops_skipped` with a reason. The
same holds for a LOD that never finishes arriving: the previously committed LOD
stays on screen (`KDP.md` §4 rule 2), so a dropped chunk costs a frame's
sharpness and never a frame's content. `OPS_STREAM.md` §5.1 is the wire-level
half of this.

### 7.2 The store's refusals, in full

Every entry point validates before it writes and returns a static reason string
instead of half-applying (`src/res_store.c`), so the LOD a reader can see is
always one that was committed. The reason a producer receives is deliberately
terse — the op's NAME and one clause saying what is missing — because those
strings are compiled into the shipped leafOS `wasm32` module's data section.
The explanations live here.

**`res_declare` (0x80)**

| reason | the explanation |
|---|---|
| no resource store is attached to this frame | the caller used `gfx_exec_frame` rather than `gfx_exec_frame_res`, so there is no pool to declare into. Not a degraded mode: a host that streams nothing pays nothing (§7.1). |
| `kind` is not IMAGE (0) or GLYPH_ATLAS (1) | the store has exactly two payload shapes, and `blit`/`text` each read one of them. |
| `fmt` is not 0 rgb565, 1 rgb565a, 2 jpeg or 3 png | the wire's format enum is closed. jpeg/png are ACCEPTED here and then refused by `blit`: the store holds their bytes, but nothing validates or draws them. |
| a LOD must declare a non-zero box | every validation downstream (pixel count, atlas geometry) reads w × h, so a zero box is not a small image, it is an unvalidatable one. |
| the declared payload is larger than GFX_RES_LOD_BYTES (196608) | refused BY NAME, never truncated to the window: a producer told "too big" can raise the budget or shrink the image, while one whose payload was silently clipped ships a resource that is wrong. The number is the owner's budget — a 176×176 medallion (61,952 B), a worst-case 96-glyph atlas (3,076 B), the full-quality Book MSDF face (163,080 B) and a 240×240 RGB565 frame (115,200 B) fit it; a 320×320 RGB565 frame (204,800 B) does not. |
| `lod` is not a wire u8 | the field is one byte on the wire, and a value it cannot carry is a decoder mistake, not a level. |
| every GFX_RES_SLOTS (2) slot is taken | two resource ids are live; one must be evicted before a third is declared, because there is no free list to grow. |
| this resource id was declared with another kind | a resource does not change from an image into a glyph atlas between LODs — that would make `blit` and `text` disagree about one id. Evict it to change what it is. |
| this LOD level is already COMMITTED | the store holds ONE payload window per level. A second copy would either corrupt the pixels that are drawing or need a buffer the budget does not have, so the escalation path is a higher level or an explicit evict, never a re-send over what is on screen. |
| every GFX_RES_LODS (2) level of this resource is COMMITTED | both levels hold drawable payloads and neither may be taken away to make room, so the resource must be evicted first. That is the rule that keeps "progressive" honest: a stalled stream never costs a frame its content. |

**`res_chunk` (0x81)**

| reason | the explanation |
|---|---|
| no resource store is attached to this frame | a chunk has nowhere to land. |
| no RES_DECLARE is open for this resource id | the id is unknown, or its last LOD was already committed, so there is no record to append to. |
| `offset` is not the byte count already received | chunks arrive in order and the receiver enforces contiguity (`ops.json` `res_chunk`). A gap would leave a hole in the payload that no commit could distinguish from real data, so the chunk is dropped WHOLE. |
| this chunk runs past the size RES_DECLARE promised | writing it would run past the LOD's own window and into its neighbour's, so it is refused whole rather than clamped. The proof that a refusal moved nothing is that the correct chunk at offset 0 is still accepted. |
| a non-empty chunk with no blob | the wire says `n` bytes follow; zero of them is a malformed op, not an empty stream. |

**`res_commit` (0x82) and payload validation**

A commit is the drawable barrier (`KDP.md` §4 rule 2), and payload validation
runs ONCE here rather than in every reader.

| reason | the explanation |
|---|---|
| no resource store is attached to this frame | there is nothing to commit. |
| no RES_DECLARE is open for this resource id | the id is unknown, or every level of it is already committed. |
| the LOD is incomplete (received != declared) | the record stays INVISIBLE and the previously committed LOD keeps drawing, so a stalled stream costs a frame's sharpness and never a frame's content. |
| the payload's crc32 does not match the sender's | a zero CRC means the sender computed none (`ops.json` `res_commit`); a non-zero one must match, or the bytes that arrived are not the bytes that were described. |
| the declared size cannot hold w x h pixels at this format | rgb565 needs `w·h·2` bytes and rgb565a `w·h·3`; a short payload would be drawn from bytes the producer never sent. jpeg/png have no decoder, so there is nothing to validate and nothing to draw. |
| a glyph atlas needs the four byte cell header | the header is `cell_w, cell_h, first, count`; without it the table cannot be indexed at all. |
| the atlas cell is outside 1..GFX_RES_ATLAS_CELL_MAX (16) | a zero-width cell draws nothing and an oversized one cannot be indexed by its own row bytes. 16 is the ceiling a 1-bit cell has in this budget. |
| the atlas glyph count is outside 1..96 | zero glyphs is not an atlas, and 96 printable ASCII cells is the format's own bound (a 16x16 cell at 96 glyphs is only 3,076 B, well inside the 196,608 B window). |
| the atlas header claims more glyph bytes than the declared size holds | the table is `header + count × rowbytes × cell_h`; a payload shorter than its own header claims is truncated data dressed as a table. |
| the resource kind is not one this build stores | the two shapes above are the whole store; anything else is a producer that disagrees with the wire. |

**`font_face` (0x84)**

| reason | the explanation |
|---|---|
| no resource store is attached to this frame | a face has nowhere to be declared. |
| `font` is not a wire u8 / `fallback` is not a wire u8 | both are one byte on the wire; an out-of-range value is a decoder mistake. |
| `flags` sets a bit the wire does not define | the defined bits are `0x01` italic, `0x02` monospace, `0x04` has_atlas. An unknown bit is refused rather than ignored, so a producer cannot believe it asked for a capability that does not exist. |
| a non-empty family name with no blob | the length field says bytes follow and none do. |
| every GFX_RES_FACES (8) face slot is taken | eight faces are live; a ninth would need a face slot the store does not have. |

Nothing here allocates and nothing compacts: every refusal above is a validation
that runs BEFORE the first write, which is why the entry points can return a
string and still guarantee that a refused op changed no drawable byte.

## 8. Settled and open

### 8.1 Settled by the colour-only merge

The 1-bit rasteriser has been removed from `gyrfalcon`; the colour path is the
only engine. That closes several questions this section used to leave open.

- **Radius/coverage convention: lattice, and it is now measurable.** `c_disc`
  includes a pixel at integer offset `(dx, dy)` iff `dx² + dy² ≤ r²` — no
  half-pixel term. Measured coverage for `r = 0..8` is **1, 5, 13, 29, 49, 81,
  113, 149, 197** pixels. The sequence previously written here (`0, 4, 12, 32,
  52, 80, 112, 156, 208`) described a pixel-centre rule that no code in this
  repository implements; it is withdrawn.
- **Ring geometry is a coverage-antialiased band, not sampled spokes.**
  `c_ring` / `c_arc` walk the pixel-centre annulus `[r-t, r]` by row, using the
  disc predicate for the outer `r+½` reach and the `(r-t-1)` inner exclusion;
  the cost is perimeter × thickness, never a full-canvas scan. Every centre in
  the band has integer Q8 coverage 255; a half-pixel ramp outside each edge is
  folded into the one Bayer 4×4 decision at the destination pixel. Pen alpha
  scales coverage before that decision, and `c_plot` receives either full ink
  or nothing — never fractional alpha that the frame writer would dither
  again. Measured thickness-1 ring pixels versus ideal circumference at
  `r = 3, 8, 62, 119` are **28/18.8, 72/50.3, 622/389.6, 1160/747.7** (ratio
  1.43–1.60: a 1px core plus two half-pixel ramps). The old spoke counts
  (20/48/397/752) and the old sample counts (25/64/497/964) are withdrawn:
  `touched_pixels` now counts distinct accepted pixels, one `c_plot` each, so
  a semi-transparent ring or arc cannot composite a pixel twice. The outer
  edge still lands on the `c_disc(r)` rim — all four compass points are inked
  at every un-clipped radius. The band is inside the disc lattice at small
  radii (ring/disc **4/5, 12/13, 28/29** at `r = 1, 2, 3`), and the centre is
  never painted even when `t > r`.
- **Arc endpoints are BAM16 rays with a half-pixel angular ramp, not one
  rounded pixel.** The far endpoint still lands exactly on `ang1` in angle;
  an in-band pixel whose perpendicular distance to that ray is within half a
  pixel is accepted. The independently rounded nearest pixel can lie more than
  half a pixel outside the radial band and is deliberately *not* inked: at
  `r = 40, ang1 = 37*256` that pixel is `(145, 152)` at 40.6 px, while
  `(145, 151)` on the ray in the band is inked. Sweep length remains
  `(ang1 - ang0) mod LK_TURN`; `0 -> 37*256` accepts 53 pixels (old 48 spoke
  samples) and a quarter turn accepts 96 (old 82).
- **The aperture clips only the outermost ramp.** The round aperture keeps
  `dx² + dy² ≤ 120²`. At `r = 120` the band `[119, 120]` is itself inside the
  aperture, so 932 of the 1160 pixels of the `r = 119` band survive: only the
  outer half-pixel fringe is lost, not the stroke. The old "380 of ~754, full
  rim only at `r ≤ 119`" measurement belongs to spoke sampling and is
  withdrawn.
- **Blend: in the working format, once.** `c_composite` composites into the
  RGB888 `work` buffer in the canvas' blend mode (integer source-over by
  default, or the LK_BLEND_* mode `c_blend_mode()` set) and `c_quantize_frame`
  packs to
  RGB222 exactly once per frame. The in-depth blend described above is retired;
  it was the defect class §1 exists to remove, not a rounding preference.
  Blend channels are sRGB and non-premultiplied (W3C Compositing and Blending
  9.1), never linearised: the design language was authored against browser
  behaviour, and a linear MULTIPLY/SCREEN disagrees with that reference.
- **Tiers: RGB222 only.** There is no 1-bit tier and no tier selector. The
  working buffer and ordered dither are always on, because the panel is
  64-colour and the working buffer is the only place compositing is correct.
  A future 16-bit tier would be a *packer* change (§8.2), not a second engine.
- **Text face: `font_6x8` is the only face in the engine, and a streamed atlas
  is a TABLE, not a second rasteriser.** It is the single glyph table compiled
  into the repository, and it is both the local face and the system face. Any
  other face must arrive as a `FONT_FACE`-declared glyph-atlas resource
  (`OPS_STREAM.md` §5.1, `include/gyrfalcon_res.h`): the producer streams
  one-bit cells, `text` resolves them in `KDP.md` §5's order (committed atlas
  for the face, then the face's fallback chain, then this system face) and plots
  them through the same `c_plot` per inked pixel `c_text` uses. No MSDF sampler,
  no implicit second table.
- **One canvas.** `lk_ccanvas` is the sole canvas type; `work` is RGB888 3 B/px
  and `fb` is RGB222 1 B/px, both caller-owned, with `c_quantize_frame` the
  **only** writer of `fb` and it now defines every byte (aperture-outside pixels
  are written as 0, so a frame no longer depends on the caller pre-zeroing
  `work`).
- **RGB222 is a legal *source* format as well as a destination, and it is
  opaque by contract.** `c_image(c, x, y, w, h, src, src_stride)` blits a
  `w × h` block of packed RGB222 bytes (one byte per pixel, `src_stride` bytes
  per row, so a sub-rect of a wider buffer needs no copy) onto the canvas. It
  exists because the paint vocabulary stops at 16 colours (TEXEL, `bpp ≤ 4`) and
  the panel's own 64-colour packing is what a server-side pipeline already
  bakes: cover art is delivered as 240×240 RGB222, circle-masked and dithered,
  so the panel's packing became an input rather than a second format. Bits 7..6
  of a source byte are **RESERVED and ignored** exactly as
  `c_quantize_frame_lut` ignores them; the byte carries **no alpha**, so every
  source pixel replaces the destination at alpha 255, and **a producer bakes
  the mask** (the round aperture, and the dither) into the bytes it ships. Both
  sides agreeing on the same 6-bit levels is what makes a masked producer buffer
  blitted 1:1 at the origin and packed by `c_quantize_frame` come back
  **byte-identical** — an identity that is gated, not asserted in prose. Every
  pixel goes through the single work writer, so the dirty-line flush, the cost
  record and the aperture gate are the same as for a `c_rect` of that area.
- **8-bit coverage is a first-class *source*, and it carries no colour.**
  `c_blit_a8(c, x, y, w, h, cov, stride, paint)` composites a `w × h` mask — one
  byte per pixel, `0` transparent … `255` fully the paint's colour, `stride`
  bytes per row so a sub-rect of a wider mask needs no copy — in a `lk_cpaint`.
  It is the source kind everything antialiased already produces: an MSDF/SDF
  glyph sampled on the CPU, a soft shape mask, a matte. Text is one *producer*
  of a mask, not a mode of the verb, so the renderer never learns about fonts.
  Alpha is `(paint.a * cov + 127) / 255` (the `c_composite` rounding), i.e.
  coverage modulates the paint's alpha rather than replacing it, and `cov == 0`
  skips the pixel entirely — no write, no dirty bit, no touched count, the
  `c_blit` `trans_idx` convention. Every plotted pixel goes through the single
  work writer, so clip, the clip stack, the aperture and the dirty record are
  the shared ones: **a mask composites between other draws, so z-order is call
  order** — which is exactly what text needs and what neither `c_blit` (a
  palette index) nor `c_image` (opaque by contract) could provide. A 240×240
  full-coverage blit measures 247 µs (`host-release`, ~0.75% of the 33 ms
  frame); a 16×16 glyph cell measures 1.3 µs.

### 8.2 Open

- **Partial flush.** Line-level dirty tracking exists (`dirty_lines`,
  `dirty_line_count`, `dirty_rect`) and is asserted by the goldens, but
  `c_quantize_frame` still writes all 240 rows. Honouring the dirty mask is
  documented here as mandatory and is not yet implemented; the transfer saving
  is large and measurable (`pal_blit` touches 48 of 240 lines, `text_color` 29).
- **Region addressing (O13b)** — would allow sub-line flushes; unresolved, so the
  flush stays line-only.

### 8.3 Rejected, recorded so they are not re-proposed

A decision that lives only in a conversation gets re-litigated. These were
considered and refused on measured grounds; the numbers are here so the next
person (or agent) starts from them rather than from the idea.

- **A z-buffer / depth test.** Refused. Compositing here is painter's order:
  a draw call paints over what came before, and the clip stack and the aperture
  are the only masks. A 16-bit depth plane for 240×240 is **115,200 B — two
  thirds again the 172,800 B work buffer** — spent to decide an order that call
  order already decides for free, in a budget where the whole arena is 245,760 B.
  The consequence is recorded rather than hidden: **z-order is call order**, so
  a draw cannot be reordered by a z value, and a backend that batches out of
  order (a GPU command list, a hardware VG accelerator) must preserve submission
  order or give up the guarantee.
- **Temporal (per-frame phase) dithering.** Refused in §4 on power grounds: it
  dirties every dithered pixel every frame, which forfeits the dirty-line flush
  — the whole point of the line-level tracking in §3 — and makes `fb` no longer
  a pure function of the draw calls, which is what makes the goldens mean
  anything.
- **Bézier curves, paths, stroke geometry.** An explicit **non-goal** for
  gyrfalcon; the reasoning and the alternative live in
  `sepia/docs/SEPIA_ARCHITECTURE.md`. Curves are tessellated to primitives
  before they reach a draw verb, so the renderer stays flat-fill only.
- **An independent wheel period inside `nautilus`.** `nt_wheel`'s `period` is
  the IQS7222A's own `Slider Resolution`; a copy in the library would be a
  second source of truth for a hardware register. `NT_WHEEL_PERIOD_DEFAULT` is
  `0` = UNCONFIGURED (inert) rather than a plausible-looking default.
- **`long` for coordinate arithmetic.** Refused: `long` is 32-bit on the ILP32
  (Cortex-M) target, so a derived coordinate overflows there while passing on
  LP64 hosts. Every widened coordinate path uses `int64_t`, and the failure was
  found by a gate, not by a review.
- **Full-frame transfer time on the 6-bit bus.** Still unverified arithmetic
  against `KIN_SPEC`'s bus numbers, and it is a *transfer* budget: host
  render-plus-quantise for a full 240×240 frame measures ~786 µs, i.e. ~3% of
  25 ms. Do not conflate the two, and note this was measured on an M1 Pro — an
  MCU-class core will be several times slower per pixel.
- **RGB565 / RGBA8888 packings (§1) — settled: a packing is a packer.**
  `lk_color_pack_t` now selects RGB222 (1 B/px, 57,600 B per frame), RGB565
  (2 B/px, 115,200 B) or RGBA8888 (4 B/px, 230,400 B), and `c_quantize_to()`
  writes into a caller-supplied `dst`/`dst_stride`. `lk_ccanvas.fb` is
  therefore optional — `c_init(c, work, NULL, w, h)` is legal and
  `c_quantize_frame` no-ops — and the invariant is: **`work` is the only source
  of pixels; `fb` is one possible destination.** Dithering remains RGB222-only
  and is asserted inert for the other two: §1 fixes truncation for 565 and a
  straight copy for 8888, so a dithered 565 would be a new format decision, not
  an implementation detail. RGBA8888's 230,400 B of destination remains why it
  is not the default.
- **Region addressing (O13b)** — still open, and it is the one remaining
  framebuffer-structure question. `dirty_lines` is tracked and asserted, and
  `c_dirty_lines()` / `c_dirty_rect()` expose it so a consumer can flush only
  changed lines; sub-line flushes would need region addressing.
- **Blend modes (settled for the separable set).** `c_blend_mode()` puts the
  mode on the canvas as state, so every verb honours it through the one
  composite: MULTIPLY, SCREEN, DARKEN, LIGHTEN, DIFFERENCE, EXCLUSION,
  HARD_LIGHT, OVERLAY, COLOR_DODGE, COLOR_BURN, SOFT_LIGHT, plus LIGHTER
  (additive), COPY (replace) and DESTINATION_OUT (erase). The numbers are the
  frozen KDP `blend_mode` enum; 0 SRC and 2 SRC_IN stay reserved because their
  result needs a destination alpha this buffer does not store. Not implemented:
  the non-separable HSL modes (hue/saturation/color/luminosity) and the
  Porter-Duff pair above.
- **Transforms, scaled or alpha-keyed sprites.**
  Declared out of scope for the colour engine as shipped. `ops/ops.json` still
  lists them as wire ops; that table is a spec for the emulator mirror, not a
  statement about what the library implements.
- **Backlight / frontlight PWM** — a power lever, not a format concern, but it
  belongs in the same budget.
