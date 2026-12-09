# The glyph run

> **Status: contract, not implementation.** Layout lives in `leafos`; this is the
> interface between layout and whatever rasterises the text.

Text is the one thing this system draws that is **not** owned by the vector
rasteriser. Gyrfalcon draws the wash, the cover and the chrome; text is
rasterised by a backend — MSDF in the browser, the hardware VG engine on device.
Both need the same answer to "which glyph, where, how rotated", and that answer
is a run.

```
string ──► layout (leafos, deterministic) ──► glyph runs ──► coverage ──► c_blit_a8
             metrics from sepia_metrics.h          (array)      (line buf)   into work
```

Layout owns **positions**. The backend owns **coverage**. Neither crosses.

### 1.1 Text is a draw call, not a layer

This is the rule that decides the architecture: **text must be rasterised into the
frame's working buffer, at a call site in the draw order.** It is not a separate
layer composited over the finished frame.

The reason is z-order. A layer is either always above or always below everything;
text that has to sit *between* a cover image and a menu label has to be an ordinary
write in the same buffer, ordered by when it is called. That is the same painter's
algorithm the rest of the renderer uses, and it is why there is no z field anywhere
in this contract.

Consequences:

- Coverage is produced **on the CPU, per frame**, into a small line buffer (one
glyph row at a time), and composited with `c_blit_a8` (8-bit coverage source,
  paint colour, shared `c_plot` path).
- The glyph atlas is sampled the same way in wasm and on device, so the **frame is
  the same frame** on both. There is no second compositing pass and no second
  renderer owning the picture.
- A backend that would rather use a GPU text engine (hardware Bézier, a fragment
  shader) cannot do it *inside* this frame model without giving up z-order or
  giving up single ownership. That trade is recorded, not hidden.

## 1. Two structs: the run, and the record behind it

### 1.0 The run (14 B, `lk_core`)

```c
typedef struct {
  uint16_t atlas_index; /* glyph slot from the metrics table          */
  int16_t  x, y;        /* pen origin: the FLOOR of the exact pen, px */
  uint16_t angle_bam16; /* rotation, 65536 == one turn, in the CORE's frame */
  uint16_t em_q8;       /* em size in pixels, Q8 (32 px -> 8192)      */
  uint8_t  color;       /* palette index, not an RGBA value           */
  uint8_t  flags;       /* bit1: optical weight OFF; other bits 0     */
  uint8_t  frac_x;      /* sub-pixel pen, Q8 of a pixel, 0..255       */
  uint8_t  frac_y;
} lk_glyph_run_t;
```

| off | field | type | meaning |
|---|---|---|---|
| 0 | `atlas_index` | u16 | glyph slot from the metrics table |
| 2 | `x` | i16 | pen x: **floor** of the exact pen, whole panel pixels |
| 4 | `y` | i16 | pen y: floor of the exact pen |
| 6 | `angle_bam16` | u16 | rotation, BAM16, in the core's frame |
| 8 | `em_q8` | u16 | em size in pixels, Q8 |
| 10 | `color` | u8 | palette index |
| 11 | `flags` | u8 | bit1 = optical weight compensation **off** for this run |
| 12 | `frac_x` | u8 | sub-pixel pen x, Q8 of a pixel |
| 13 | `frac_y` | u8 | sub-pixel pen y, Q8 of a pixel |

**14 bytes** per run, alignment 2, no padding (`4 x 2 B + 6 x 1 B`), asserted
field by field in `src/text.c` and `src/text_raster.c`. A 96-run line is
1,344 B; `sizeof(lk_core)` is 3,520 B of the 245,760 B arena, leaving **11,840 B**
of headroom (2 B a run more than before the fraction: `2 x 96 = 192`).

The run carries **no ink geometry** — no bearing, no cell, no rect. Those live in
the record the run points at (`atlas_index`), which is the same table layout
read, and the sampler re-reads it. One table, two readers, no second copy to
drift.

### 1.0.0 The sub-pixel pen (`frac_x`, `frac_y`) — §2.1's sign convention

The pen is exact in **1/256 font units** and only becomes a pixel at the end.
`x` is the **FLOOR** of the exact pen and `frac_x` is the remainder in Q8, so

```
pen_px = x + frac_x / 256          (exactly, to the 1/256 px quantum)
```

**`x` is the floor, not §3's truncation toward zero** — that is the one place
this contract overrides the older rule, and it is forced by the encoding: a
`u8` cannot hold a negative fraction. A pen at **-0.25 px** is `x = -1,
frac_x = 192` (floor -1, remainder +0.75). It is never `x = 0, frac_x = 192`
(that glyph would sit 0.75 px too far right) and never a wrapped `frac = 64`.
For a **non-negative** pen floor == truncation toward zero, so every upright,
integral line is byte-identical to the pre-fraction engine (all 14 frame
goldens, `0xd834de5358b10811` and the synthetic face's draws are pinned exactly
that way).

Why it exists: the old engine converted the pen to Q16 and then kept only the
integer pixel, per glyph. With the reference face's real advances (549, 603,
635, 567, 767, 616 fu = 17.568, 19.296, 20.320, 18.144, 24.544, 19.712 px at
em 32) **every inter-glyph gap was independently wrong by up to 1 px in an
arbitrary direction**. That is what "the letter-spacing looks wrong" is,
mechanically — and it is why `text-subpixel-jitter` prints the gap error of the
fraction-carrying pen *and* of a fraction-free control.

### 1.0.1 The record (16 B, `lk_text_metrics.h` ↔ `sepia_metrics.h`)

The authoritative glyph record. **16 bytes, alignment 2, no padding, no
pointer**, asserted field by field on BOTH sides of the interface:

| off | field | type | meaning |
|---|---|---|---|
| 0 | `codepoint` | u16 | Unicode scalar this glyph is addressed by |
| 2 | `adv_fu` | i16 | advance width, font units |
| 4 | `bear_x_fu` | i16 | ink-box left edge from the pen, y-down X |
| 6 | `bear_y_fu` | i16 | ink-box **TOP** edge, font units DOWN from the baseline |
| 8 | `atlas_x` | u8 | MSDF cell top-left column, baked px |
| 9 | `atlas_y` | u8 | MSDF cell top-left row, baked px |
| 10 | `w_px` | u8 | cell width, baked px |
| 11 | `h_px` | u8 | cell height, baked px |
| 12 | `atlas_index` | u16 | position in the atlas descriptor's glyph array |
| 14 | `flags` | u8 | bit0 = has ink; 0 = no coverage at all |
| 15 | `reserved` | u8 | must be 0; keeps the record a round 16 B |

Why this is written down twice and asserted: the compiler once emitted a **14 B**
record (`cp, adv_fu, bear_x_fu, bear_y_fu, atlas_index, w_px, h_px, flags`) while
this repo assumed a **12 B** one (`codepoint, atlas_index, adv, bearing_x,
bearing_y, reserved`). Every field was a 2-byte-aligned integer, so a generated
header dropped in **compiled and was read as a different table**: no error, no
assertion, silently wrong glyphs. That is the bug class the 16 B layout and the
`text-metrics-abi` gate exist to make impossible.

Rules that follow from the shape:

- **`atlas_x/atlas_y` are the reason a packed atlas can be sampled at all.** An
  `atlas_index` names a slot in the descriptor's array; only the rect says where
  those pixels are. A 232x232 atlas is packed, not uniform.
- **They are `u8` because a baked atlas is small.** The emitter REFUSES a cell
  whose corner would leave 0..255 (it does not clamp, and it never wraps): a
  wider atlas is a format change, not a silent misread.
- **`bear_y_fu` is y-down**, measured from the baseline, so an ascender's top is
  negative (`A` is -715 on the reference face) and a descender's ink hangs
  below. Nothing in the pipeline flips Y.

`sepia_kern_t` is 6 B (`left_cp`, `right_cp`, signed `kern_fu`), and
`sepia_font_t` is the face: two pointers, then `glyph_count`, `kern_count`, `upm`,
`ascender_fu`, `descender_fu`, `linegap_fu`, `pxrange_q8`, `bake_px`, three
reserved bytes. `bake_px` and `pxrange_q8` are the **sampler's** inputs; layout
reads neither.

### 1.0.2 Co-existence: one layout, two headers, no `#include`

`sepia` must not name `leafos`, and `leafos` must not include `sepia` — so both
headers state the layout, and both `_Static_assert` the same literal offsets.
A program that wants both includes `leafos_core.h` (which pulls in
`lk_text_metrics.h`) **first**: that defines `SEPIA_METRICS_NO_TYPES`, which a
generated header honours by emitting only its data, so the two never fight over
the type names and the data is compiled against this repo's definition. The
`text-metrics-abi` gate compiles a real generated table beside the mirror with
the type names remapped, and compares every `offsetof` — so "same layout" is a
build fact, not a promise.

## 2. Rules

1. **Integer pixels, exact pen.** The pen is accumulated in integer **1/256 font
   units** and converted to Q16.16 panel pixels by one 64-bit multiply and one
   division (truncating toward zero, §3). The whole pixel lands in `x`/`y` as the
   **floor** and the remainder lands in `frac_x`/`frac_y` as Q8, so the run
   carries the exact position to 1/256 px and not one bit of it is float. The
   older version of this rule said "a run is never a fractional position: at
   240x240 with 6-bit colour, sub-pixel placement buys nothing" — that was
   **wrong**, and it was the letter-spacing defect: with real advances each gap
   truncated on its own and every gap was up to 1 px out. Two integers and no
   float keep the determinism the old rule was protecting.
2. **Angle in BAM16, in the core's own frame.** 65536 == one turn, matching
   `gfx_bam_sin_q15` / `lk_bam_sincos`, which is **y-down**: 0 = +x,
   16384 = +y. There is no second convention — that table is the authority and
   polar, the CD face and `c_ring` all walk it. A backend that thinks in y-up
   converts at its own boundary; the run never carries a convention.
   Angle 0 must short-circuit to the exact identity, because the Q15 table's
   cos(0) is 65534/65536 and a rotation of nothing must move nothing.
3. **`em_q8` is the authority for size, not the atlas.** The sampler derives,
   in integers and nothing else (see §2.5):
   `scale_q16 = (em_px << 16) / bake_px` and
   `screen_px_range_q8 = pxrange_q8 * em_px / bake_px`; the hardware VG engine
   derives its transform the same way. Neither reads a "font size" from
   anywhere else.
4. **Colour is an index, not a colour.** The run names a SYSTEM COLOUR slot
   (`LK_TOKEN_TEXT` / `LK_TOKEN_BASE` / `LK_TOKEN_SELECTION`, leafos_core.h) so
   the same runs render correctly under the token row; a run carrying RGBA would
   bake the theme into layout.
5. **Order is draw order.** No z field, no sorting: painter's algorithm, same as
   the rest of the renderer.
6. **The array is per frame and complete.** Layout rebuilds it when its inputs
   change; a backend must not cache runs across a layout invalidation unless it
   also tracks the generation counter in §4.

## 2.5 The sampler: runs -> coverage (Sepia, via `src/text_raster.c`)

Layout owns positions; Sepia owns pixels and the sampling math. leafOS's
`src/text_raster.c` is the thin adapter: it binds the atlas, resolves system
colours and hands each run to `sepia_draw_run` with a coverage sink. The sink
emits each row through `coverage_blit` (0xC8), i.e. through the one `c_plot`
writer, so clip, the round aperture, alpha, dirty lines and the cost counters
are shared with every other draw — text is an ordinary draw at a call site,
not a second renderer. The ABI and arithmetic live in the Sepia engine's
runtime document; nothing is duplicated in this core.

All of it is **integer** (`int64_t` intermediates, Q16.16/Q8, no `long`, no
float, no libm, no heap), because the wasm module is `-nostdlib` with zero
imports and the frame must be byte-identical on both backends.

```
 1  scale_q16  = (em_px << 16) / bake_px                  bake_px from the face
 2  ink_x_q16  = trunc(bear_x_fu * em_px * 65536 / upm)   glyph-local, y-down
    ink_y_q16  = trunc(bear_y_fu * em_px * 65536 / upm)   (top edge, negative
                                                           above the baseline)
    ink_w_q16  = w_px * scale_q16,  ink_h_q16 = h_px * scale_q16
 3  rotation   = lk_bam_sincos(angle) -> (sin_q16, cos_q16), Q16, y-down;
                angle 0 is short-circuited to sin=0, cos=65536 (the table's
                cos(0) is 65534/65536 and a rotation of nothing moves nothing)
    forward   : (X cos - Y sin)/65536, (X sin + Y cos)/65536
    inverse   : (X cos + Y sin)/65536, (-X sin + Y cos)/65536   (the transpose)
 4  box        = the four ink corners rotated about the PEN (§0 above), integer AABB,
                floored/ceiled to pixels, translated to the panel, grown by
                1 px, clipped to 0..239 — all in int64
 0  pen        = (x << 16) + (frac_x << 8) per axis   (§1.0.0: the Q8 fraction
                is added BACK, so the translation below is the exact pen and
                not the whole pixel — one coherent translation on both axes)
 5  per pixel  : p = pixel centre (px + 0.5), g = inverse_rotate(p - pen),
                u = g.x - ink_x, v = g.y - ink_y; reject unless
                0 <= u < ink_w and 0 <= v < ink_h
                tx_q16 = u * 65536 / scale_q16      (cell pixels, Q16.16)
                tx = tx_q16 >> 16, frac = (tx_q16 >> 8) & 255   (clamped +1)
                bilinear per channel, two 1-D lerps whose weights
                (256 - f, f) sum to exactly 256, then
                m   = median3(r, g, b)
                d   = m - 128 + (bias_q8 >> 8)      (§2.7; 0 unless em < bake)
                cov = clamp(128 + d * screen_px_range_q8 / 256, 0, 255)
 6  emit       = the coverage row -> c_blit_a8(work, x0, y, n, 1, row, n, paint)
```

Two decisions worth stating rather than hiding:

- **`median3` is the algorithm, not an optimisation.** Averaging the three
  channels smooths exactly the corners the MSDF encoding put into them: it is a
  different picture, and a red gate would be the correct answer to it.
- **The coverage ramp is linear, not the analytic sigmoid.** msdfgen's reference
  shader is derivative-scaled and its closed form needs `exp`/`sqrt`; this build
  has neither. A linear ramp is exact at 0 and 255 and off by a fraction of a
  level in the mid-tones, which `text-raster-alpha-ramp` pins.

The row buffer is `LK_TEXT_ROW_BYTES` (240 B) **in `lk_core`**, not on the wasm
stack. The atlas is a **pointer** (`lk_text_bind_atlas`, raw `atlas.rgb`: 8-bit
RGB, row-major, top-down, no header) — never a copy: 161 KB for the reference
face against ~12 KB of arena.

Palette: the run's `color` index resolves against the registry token row into
`lk_cpaint_solid`. The three slots are NAMED system colours (leafos_core.h,
owner directive 2026-10-31) — **text = `LK_TOKEN_TEXT` (0, fg), base =
`LK_TOKEN_BASE` (1, bg), selection = `LK_TOKEN_SELECTION` (2, ac)** — and those
names are the Look page's three roles, so `lk_text_draw(..., LK_TOKEN_TEXT, ...)`
and "the operator edited the text colour" are the same sentence. Any other
index paints nothing (an index must not wrap into a different colour), and the
token row is the WHOLE palette: the radial selection used to be a fixed orange
outside it and is now the selection token, so a Look edit reaches every pixel.
`text-palette-tokens` measures exactly this: each named slot paints its own
row's colour, and the same names are the `lk_tokens_get` / wasm slot indices.

## 2.6 The style: tracking, word spacing, alignment, optical margins

`lk_text_layout` became a wrapper over

```c
typedef struct {
  int16_t tracking_q8;   /* added to EVERY inter-glyph gap, 1/256 em */
  int16_t word_q8;       /* extra at U+0020, 1/256 em                */
  uint8_t align;         /* 0 left, 1 centre, 2 right                */
  uint8_t flags;         /* bit0 trim first glyph's left bearing (optical margin)
                            bit1 disable optical weight compensation (Task 3) */
} lk_text_style_t;

int lk_text_layout_styled(lk_core*, const char *s, int len, int x, int y,
                          int em_px, uint16_t angle_bam16, uint8_t color,
                          const lk_text_style_t *st);
int lk_text_draw_styled(... same, const lk_text_style_t *st);
```

`st == NULL` and an all-zero style are the same thing, so **every existing
caller and gate is untouched** (`text-tracking-zero-identity` proves the runs
are byte-identical, including under rotation).

**Units.** `tracking_q8` and `word_q8` are **1/256 em**, not pixels: 64 is a
quarter of an em — 8 px at em 32, 16 px at em 64. (A pixel unit would make the
spacing invisible at small sizes and lopsided at large ones; at 1/256 *px*, +64
would be a quarter of a pixel, below what the panel can resolve. The brief that
requested this called "+64 / +128 q8" "0, ¼, ½ px per gap at em 32" — with
1/256 em they are ¼ and ½ **em**, i.e. 8 px and 16 px. The struct's own comment
says "1/256 em" and that is what is implemented.)

**Tracking is exact, and it is a pen-level quantity.** In pen units (1/256 font
unit):

```
tracking_u    = tracking_q8 * upm          [(q8/256) em * upm fu/em * 256 u/fu]
word_u        = word_q8     * upm          [same, and EXACT for every upm]
pen_px_q16    = pen_u * em_px * 65536 / (upm * 256)
```

The `256` cancels for whole-font-unit advances, so an untracked line converts
exactly as before; what the 1/256 grid buys is that a **fractional** tracking
step (`tracking_q8 * upm / 256` font units — 3.90625 fu for q8 = 1 at upm 1000)
is accumulated without rounding. Tracking is added **between** glyphs, never
after the last one, so a line of *n* runs grows by **exactly (n-1) x
tracking_q8/256 x em**; `text-tracking-exact` checks that over 40 glyphs, at q8
64 (exactly 8 px a gap) and at q8 1 (exactly 0.125 px a gap — the case a
font-unit accumulator would round away).

**Word spacing is U+0020 and nothing else.** Not U+00A0, not U+2003, not a tab:
those are ordinary glyphs here, and a face with no glyph for one emits no run,
so there is nothing to widen. The extra rides on the space's **own advance**, so
it lands in the gap after the space, and a line ending in a space carries that
space's extra width (a decision, not an oversight: trimming trailing whitespace
from a measured line is a separate typographic policy that nothing here needs
yet). `text-word-space` proves the U+00A0 case on a fixture that has both.

**Alignment needs the measured width**, which is the pen after the last glyph:

```
width_q16 = trunc(width_u * em_px * 65536 / (upm * 256))     width_u = pen after last glyph
align shift = 0                     (left)
            = -floor(width_q16 / 2) (centre)      <- FLOORED, stated: 17 px -> 8 px
            = -width_q16            (right)
```

There is **no trailing tracking to subtract**: tracking is only added before a
glyph, so the gap after the last glyph never existed. The half-width is
**floored** (not rounded) and the shift is applied in Q16 **before** the
fraction is cut, so a 17.3 px line shifts by 8.65 px and the 0.65 stays in
`frac_x`. `text-align` derives both shifts from the fixture's font units and
asserts the stored pens exactly (`floor(shift/256)`), plus "every run shifts by
the same amount", because an alignment must not re-space a line.

`align` outside 0..2 is a **refusal** (0 runs), never a silent left.

**Optical margin (flags bit0).** The first glyph's left ink bearing is trimmed
off the whole line: every pen shifts by `-bear_x_q16` and the measured width
becomes `width - bear_x_q16`, so a centre line is centred on its *ink*. For
right alignment the two cancel exactly (the right edge is what is pinned), which
`text-align` also asserts.

## 2.7 Optical weight compensation (the bias, flags bit1)

MSDF preserves **shape** at any scale but not **weight**. Measured on the
reference face (bake 32) over the string "Svelte": at em 24 only **18.0%** of
the ink pixels reach full coverage against **31.5%** at em 32, and the mean
coverage per inked pixel is **146.3** against **166.6** — the same glyphs, read
as grey instead of solid. That is the "text looks thin at 24" complaint, and it
is a property of the ramp, not of the geometry.

The sampler therefore adds a size-dependent bias to the distance, before the
ramp:

```
bias_q8 = (bake_px > em_px) ? ((bake_px - em_px) * LK_TEXT_OPTICAL_K_Q8) / bake_px : 0
bias_q8 = min(bias_q8, LK_TEXT_OPTICAL_MAX_Q8)      /* 4096 = 16 distance units */
d       = median3(r,g,b) - 128 + (bias_q8 >> 8)
cov     = clamp(128 + d * screen_px_range_q8 / 256, 0, 255)
```

with `LK_TEXT_OPTICAL_K_Q8 = 8192` chosen **by measurement** (§9 has the table),
**exactly 0 at em >= bake**, monotone non-increasing in em, and clamped so a
1 px em cannot invent a stroke. It never moves a glyph edge: it is a weight bias
on the ramp, not a dilation (the gates assert the ink area stays inside a stated
ceiling).

Default **on**; `style.flags` bit1 turns it off, is copied into the run's
`flags` bit1 (the same bit, `_Static_assert`ed), and the exactness gates
(`text-raster-full-coverage`, `text-raster-alpha-ramp`,
`text-raster-golden`'s em-32 draw, `text-subpixel-jitter`'s pixel half) draw
with it off so they pin the field itself.

## 3. Determinism

The run array is the parity surface between device and browser, so it is gated
exactly:

- positions and advances are computed in integer **1/256 font units** and
  converted once with Q16 fixed-point division — no float, no libm. The
  sub-pixel pen is two integers (`x` floor + Q8 remainder), not a float, so
  "sub-pixel" costs the determinism rule nothing;
- kerning is a sorted binary search over `sepia_kern_t`, miss == 0;
- the same string, metrics and screen state must produce a byte-identical array
  on every host and both backends.

A golden hash over the run array (FNV-1a over the bytes) is the device/browser
parity test. There is now a sampler in this repo (§2.5), so the pixels are gated
too: `text-raster-determinism` compares the native working plane with the wasm
module's for one fixed draw. Runs and pixels must BOTH be byte-identical here —
the "pixels may differ per backend" sentence of the original contract described
a browser GPU rasteriser, which this backend is not. A hardware VG backend that
evaluates curves could still legitimately differ; it would have to gate its own
coverage, not this one's.

## 4. Export surface

```
lk_text_layout(c, str, len, x, y, em_px, angle_bam16, color)  -> int runs written
lk_text_layout_styled(..., const lk_text_style_t *st)         -> int runs written
lk_text_bind_metrics(c, const sepia_font_t *m)               -> void   (NULL unbinds)
lk_text_runs(c)            -> const lk_glyph_run_t *
lk_text_run_count(c)       -> int
lk_text_generation(c)      -> uint32   bumped on every relayout

lk_text_bind_atlas(c, rgb, w, h)  -> int   1 = bound/unbound, 0 = refused
lk_text_draw(c, x, y, str, len, em_px, angle_bam16, color) -> int runs DRAWN
lk_text_draw_styled(..., const lk_text_style_t *st)        -> int runs DRAWN
```

`lk_text_layout` and `lk_text_draw` are the styled entries with a zero style —
kept as separate symbols because every existing caller uses them, and because a
page that does not letterspace should not have to pass four zeroes.

`lk_text_draw` lays the string out (so it bumps the generation like any
relayout) and then rasterises each run. It returns the runs **drawn**, which is
not the runs laid out: a glyph whose record says "no ink" (a space), whose cell
the bound extent cannot address, or that lands wholly off-panel draws nothing
and is not counted.

`lk_text_bind_atlas` is to the sampler what `lk_text_bind_metrics` is to
layout: a pointer, never a copy, `NULL` unbinds. A refusal returns 0 and leaves
the previous binding intact — a non-positive extent, an extent smaller than the
face's `bake_px`, or an extent that cannot cover the furthest cell edge the
bound table names. An unbound atlas makes `lk_text_draw` return 0 and write
**not one byte** rather than sample garbage.

wasm mirror: `lk_wasm_runs_ptr()`, `lk_wasm_runs_count()`, `lk_wasm_text_gen()`,
`lk_wasm_text_layout(...)`, `lk_wasm_text_layout_styled(...)`,
`lk_wasm_text_bind(...)`, and the sampler's entries
`lk_wasm_atlas_bind(rgb_ptr, w, h)` / `lk_wasm_text_draw(...)` /
`lk_wasm_text_draw_styled(...)`.

### 4.1 The drop shadow (v0.10.0)

Sepia emits the MSDF atlas AND owns the sampler: `sepia_draw_run` runs the
glyph pass and the shadow pass over the same field. A drop shadow is therefore
a **second sample in that one sampler** — never a CSS filter, never a blurred
copy of the bitmap, never a second renderer. A shadow pixel needs only its own
distance sample, so the pass is **single-tap and adds 0 B of state**.

```
                  device field            unit            mapped to
  offset          angle_bam16, distance_q8  BAM16, Q8 px   the shadow pen:
                                                            pen + rotate(angle, distance)
                                                            with lk_bam_sincos (angle 0 exact)
  grow / spread   grow_q8                  Q8 px (signed)  the distance THRESHOLD: bias_px
                                                            grows by grow_q8*128/spr_q8
  blur            blur_q8                  Q8 px           the RAMP WIDTH: spr_eff_q8 =
                                                            (spr_q8 << 8) / (256 + blur_q8)
  opacity         opacity                  u8 0..255       the paint's alpha:
                                                            a = (token_a*opacity + 127)/255
  colour          colour                   palette SLOT    fg (0) / bg (1) / ac (2)
```

Why those two conversions are what they are:

- **grow** is a *threshold* shift, not geometry. One screen pixel of growth is a
  coverage shift of 128 by construction (the ramp spans 0..255 over one pixel)
  and the ramp turns distance into coverage as `d * spr / 256`, so the distance
  units that buy that shift are `128 * 256 / spr` — i.e.
  `grow_units = grow_q8 * 128 / spr_q8`, one int64 multiply and one truncating
divide **per run**. A zero pxrange has no ramp to shift, so grow is 0 there.
- **blur** divides the ramp: the transition band is 1 px wide at blur 0 and
  `1 + blur` px wide after, so `spr_eff = (spr << 8) / (256 + blur_q8)`. At
  blur 0 that division is **exact** (`spr_eff == spr`), which is why blur 0 is
  the field's own edge bit for bit.
- the offset is applied in **panel space**, added to the pen *before* the box and
the inverse map: a shadow is a light source, so it does not rotate with the line
it falls on.
- the destination box is expanded by `grow + blur + max(|dx|, |dy|)` and clipped
to the panel, so a halo is never cut off by the box it needs; the per-pixel
distance/ink test still rejects everything outside the glyph.

The record (`leafos_core.h`):

```
typedef struct {            /* 12 B, alignment 2, static-asserted */
  uint8_t  enable;          /* 0 = no pass at all (byte-identical draw) */
  uint8_t  colour;          /* palette SLOT 0..2; any other value paints nothing */
  uint8_t  opacity;         /* paint alpha scale; 0 = no pass */
  uint8_t  reserved;        /* pinned 0 (room for a v2 field, no struct move) */
  uint16_t angle_bam16;     /* PANEL space, 0 = +x, 16384 = +y (y down) */
  int16_t  distance_q8;     /* signed: negative = the opposite direction */
  uint16_t blur_q8;         /* extra ramp width */
  int16_t  grow_q8;         /* signed: positive spreads, negative shrinks */
} lk_text_shadow_t;
#define LK_TEXT_SHADOW_NONE { 0u, 0u, 0u, 0u, 0u, 0, 0u, 0 }
```

**Shadow off is byte-identical BY CONSTRUCTION**: `enable == 0` (or
`opacity == 0`, a shadow that paints nothing, or a system colour the core
cannot paint — the record's `colour` is a `LK_TOKEN_*` slot) skips the pass
entirely — not "neutralises" it — so the frame is the frame the glyphs alone
produce. `text-shadow-offset` pins that against the
pre-shadow `text-raster-golden` hash; the retired `radial-shadow-off-golden`
gate pinned the five polar frames of the C renderer.

Entry points (the two `lk_radial_shadow*` C entry points belonged to the
retired C renderer; the wasm mirrors below are the surviving host API):

```
lk_text_draw_shadowed(c, x, y, str, len, em_px, angle_bam16, color,
                      const lk_text_style_t *st,
                      const lk_text_shadow_t *shadow)   -> int runs DRAWN
lk_radial_shadow(lk_radial_t *r, const lk_text_shadow_t *sh)   -> void (NULL clears)  [retired]
lk_radial_shadow_get(const lk_radial_t *r, lk_text_shadow_t *out) -> int  [retired]
```

wasm mirror (scalars only, never a struct):

```
lk_wasm_text_shadow_set(enable, angle_bam16, distance_q8, blur_q8, grow_q8,
                        opacity, colour)                    -> 0 ok / -1 refused
lk_wasm_text_shadow_get(field)                              -> value / -1 unknown
lk_wasm_text_draw_shadowed(str_ptr, len, x, y, em_px, angle_bam16, color,
                           tracking_q8, word_q8, align, flags) -> int runs DRAWN
lk_wasm_radial_shadow(enable, angle_bam16, distance_q8, blur_q8, grow_q8,
                      opacity, colour)                      -> 0 ok / -1 refused
lk_wasm_radial_shadow_get(field)                            -> value / -1 unknown
```

The text shadow is a record the bridge holds (set once, used by the next draw);
radial shadows were written into the retired renderer's `lk_radial_t.shadow`,
while `lk_wasm_radial_shadow_*` now writes the core's ring-shadow record.
Readback field order: 0 enable, 1 angle_bam16,
2 distance_q8, 3 blur_q8, 4 grow_q8, 5 opacity, 6 colour. **Ranges are
refusals, not truncations**, and a refusal leaves the previous record armed.

**Not in v1, stated rather than implied** (the v2 fork): arbitrary RGB beyond
the token row, blend modes, inner shadows, knockout, and slice-shaped
(per-shape) shadows — those need either a second colour source or an SDF bake
per shape, and shipping them as "shadow" would be a different feature wearing
its name. A shadow colour IS reachable today: the Look page can make any of the
three system colours any colour, and the shadow indexes that row.

In the retired C renderer the hub label and the index-mode glyph on the ring
were deliberately NOT shadowed: the hub is the quiet band (RADIAL_OS.md §3), and
a shadow under a 56 px initial would be a second visual weight in the one place
that must not have one.

**The style never crosses the ABI as a struct.** `lk_wasm_text_layout_styled`
takes four scalars — `tracking_q8, word_q8, align, flags` — and the bridge
assembles the style, exactly as it assembles the metrics record from scalars.
Range checks are refusals, not truncations (a `tracking_q8` of 70000 would
otherwise arrive as 4464).
**The module cannot compile the table or the atlas in**, so the host writes both
into linear memory first:

```
lk_wasm_text_bind(glyphs_ptr, nglyphs, kerns_ptr, nkerns, upm, ascender,
                  descender, pxrange_q8, bake_px, linegap_fu)
lk_wasm_atlas_bind(rgb_ptr, w, h)          /* atlas.rgb bytes; 0 unbinds */
```

The host writes the two flat record arrays into linear memory — the same bytes a
generated header compiles in — and the bridge assembles the font record from
scalars, so **no struct layout crosses the ABI boundary**; only the 16 B / 6 B
record strides do, static-asserted on both sides. `bake_px` is on the wire
because the sampler divides by it: a table bound without it could never be
rasterised, so the bridge rejects it.

The page reads runs out of wasm memory and, for pixels, calls
`lk_wasm_text_draw`; it never computes a position itself.

### 4.2 The outline band (v6 style 0x0C)

Sepia's `sepia_draw_run_stroked` samples the SAME committed field a second
time per run, as a band centred on d=0: total screen width
`style.text_stroke_weight`, span `[-w/2, +w/2]`, and a one-pixel coverage ramp
at each edge (`cov = clamp(128 + w*128 - |d*ramp/128|, 0, 255)`). Optical
bias, median/bilinear sampling, the Q16 row walk and the destination box are
the fill path's; there is no second rasteriser. The band rows are emitted
BEFORE the glyph rows, so the fill owns the band's inner half.

The paint is `style.text_r/g/b/a` from the ONE v6 record, carried on the
existing `coverage_blit` ink selector 2 — no new op, no new id, no second colour
source. Weight 0 or a clear TEXT_STROKE bit skips the pass entirely, so an
unstroked frame is byte-identical by construction. A weight above the engine's
bounded band cap is a named refusal before layout, never a clipped imitation.
At em 8 the 8-bit ramp quantises subpixel edges, and a band wider than a thin
stem can fuse its two sides; `tests/test_text_stroke.c` measures both limits
against the committed Book atlas.

## 5. Gates

| gate | fails when |
|---|---|
| `text-run-golden` | a fixed string + state does not hash to the recorded value |
| `text-run-kerning` | a kerned pair advances by the unkerned sum |
| `text-run-integer` | any position is non-integral or any run exceeds the panel |
| `text-run-rotate` | rotating a run changes its advance or its glyph index |
| `text-run-generation` | a relayout does not bump the generation counter |
| `text-run-parity` | native and wasm produce different run bytes for one log |
| `text-metrics-abi` | the generated record and `lk_text_metrics.h` differ in any field offset or size |
| `text-atlas-bind` | a refused bind binds something, or an unbound draw writes a byte |
| `text-raster-full-coverage` | an all-255 cell is not byte-identical to a `c_rect` of its box |
| `text-raster-alpha-ramp` | a ramp cell does not produce the coverage ramp derived from §2.5 |
| `text-raster-golden` | a fixed draw at a fixed em/angle/position does not hash to the pinned plane |
| `text-raster-rotation` | angle 0 is not the exact identity, or 16384 does not turn the line |
| `text-raster-determinism` | native and wasm produce different PIXELS for one draw |
| `text-raster-headroom` | `sizeof(lk_core)` grew past the arena, or the row buffer is not accounted |
| `text-subpixel-jitter` | an ink gap is more than 2/256 px from the exact Q16 pen — or the fraction-free control is NOT worse (no teeth), or the sampler's ink centroid does not move by the run's `frac_x` |
| `text-subpixel-monotone` | the pen is not strictly increasing, two runs share a pen at em 1, or a negative pen is encoded with a wrapped fraction |
| `text-tracking-exact` | a per-gap delta is not the tracking contribution, the total does not move by exactly (n-1) x T x em, or a pen drifts from the exact Q16 pen over 40 glyphs |
| `text-word-space` | word spacing moves a line with no U+0020, or U+00A0 is widened |
| `text-align` | centre/right does not shift by exactly floor(width/2) / width, the runs do not all shift by the same amount, the optical trim is wrong, or `align > 2` is not refused |
| `text-tracking-zero-identity` | a zero style (or a NULL one) does not produce byte-identical runs to `lk_text_layout` |
| `text-optical-weight` | the bias formula is not 0 at em >= bake, not monotone, or unbounded; em 32/48 are not byte-identical with it on and off; em 16/24 do not gain coverage; or the ink area grows past the no-dilation ceiling |
| `text-shadow-offset` | an all-zero shadow record is not the pinned pre-shadow bytes; a shadow pixel is not the glyph pixel it was shifted from; the plane is not the glyph over its shifted copy; opacity is not the paint's alpha; or opacity 0 / an unpaintable slot draws a shadow |
| `text-shadow-spread` | grow 0 is not the plain shifted glyph, or a whole pixel of grow does not add ink (monotone growth) |
| `text-shadow-ramp` | blur 0 is not byte-identical, blur 1 px does not halve the ramp exactly (`128 + (g-128)/2` on unclamped pixels), or the partially-covered band does not widen with blur |
| `text-shadow-determinism` | the same shadowed draw on two cores differs, or the shadow does not change the frame (no teeth); prints the hash the node gate compares with the wasm module |
| `text-shadow-headroom` | the record is not 12 B, `lk_core` did not grow by exactly the 8 B of alignment the record costs, headroom is not positive, or a fresh core's radial shadow is not the all-zero (off) record |

## 6. Behaviour the contract left unspecified (now decided)

These were gaps. They are recorded so the next implementation does not choose
differently.

- **The Q16 step cannot change an unrotated pixel** — *for a whole-pixel pen.*
  The old sentence read "sub-pixel precision only participates once a glyph is
  rotated", and that was the letter-spacing bug: it is true of one glyph and
  false of a line, because each gap truncated independently. What is still true
  is that the FLOOR of `q16 / 65536` equals `trunc(fu * em / upm)` for a
  non-negative pen, so an integral upright line is byte-identical to the
  pre-fraction engine. That is what the 14 frame goldens and
  `text-raster-golden` pin.
- **`frac_x`/`frac_y` are the FLOOR's remainder**, so they are never negative
  and never wrap (§1.0.0). The Q8 quantum means the reconstructed pen is within
  1/256 px of the exact Q16 pen — not bit-exact, and that is stated rather than
  hidden: 8 bits of sub-pixel is twice what the MSDF ramp can resolve.
- **A saturated position takes `frac = 0`.** The fraction of a clamped position
  is not a position; it is not evidence about where the glyph really is.
- **Tracking is 1/256 em, and only the gaps take it** — never after the last
  glyph, which is why "minus trailing tracking" is satisfied by construction
  rather than by subtraction.
- **The half-width is FLOORED** (`floor(width_q16 / 2)`), the same truncation
  direction §3 uses. Rounded half was the alternative and would have been a
  second rounding rule in the same function.
- **Trailing whitespace counts in the measured width** (the space's advance and
  its word extra are part of the pen after the last glyph). Trimming it is a
  separate policy; nothing here needs it yet, and it is recorded so nobody
  assumes it happens.
- **Word spacing is U+0020 only**, by codepoint, not by Unicode category.
- **Input is UTF-8.** The catalog stores canonical UTF-8, so layout decodes it.
  An unknown codepoint or a malformed byte emits **no run and advances nothing**
  — no `.notdef` box, no substitution.
- **`em_px` is `[1, 255]`**, because `em_q8` is a `u16`.
- **Overflow is all-or-nothing.** A layout needing more than `LK_TEXT_MAX_RUNS`
  runs writes **none** and returns 0; it never writes a truncated line.
- **`(x, y)` is the pen origin on the baseline.** Bearings live in the metrics
  table and are applied by the backend, with the angle.
- **A refused layout still bumps the generation**, so a backend can never draw
  stale runs after a failed relayout.
- **Wire validation:** `angle_bam16` masks mod 65536 (an angle is modular);
  `color` outside 0..255 is **rejected** (a palette slot is an index, not an
  angle) — the two are deliberately different.

## 7. What layout must never do

- read a font file, or a distance field, or a bitmap of glyphs
- quantise to RGB222, or dither, or own a colour
- upscale, resample or hint — that is the backend's problem
- allocate; the run array is a bounded member of `lk_core`

## 8. Decided while landing the sampler

- **`bear_y_fu` is y-down, from the baseline** — the ink's TOP edge, so an
  ascender is negative. Both headers say so, `text-metrics-abi` reads a real
  glyph (`A` = -715) and nothing in the pipeline flips Y.
- **The atlas rect is per glyph, in the record**, even cells that are uniform.
  A packed atlas has no other way to say where a glyph is, and the cell can be
  shared by two codepoints (the demo fixture does exactly that).
- **A cell corner is a whole pixel, rounded half up at bake time**, and the
  emitter refuses any cell whose corner would leave 0..255. Up to half a baked
  pixel of cell-origin offset is accepted and documented; a wrap never is.
- **`NULL` unbinds.** `lk_text_bind_atlas(c, NULL, 0, 0)` returns 1 (a state
  change, like `lk_text_bind_metrics`), and an unbound sampler then returns 0
  from `lk_text_draw` and writes nothing. The alternative — NULL reported as a
  refusal *and* unbinding — would make "refused" and "unbound" the same answer
  to a caller that needs to tell them apart; the contract's
  "a refusal leaves the previous binding intact" is only meaningful if NULL is
  not a refusal.
- **The palette is the registry's token row, and its slots are the system
  colours: `LK_TOKEN_TEXT` (0, fg), `LK_TOKEN_BASE` (1, bg), `LK_TOKEN_SELECTION`
  (2, ac).** Anything else paints nothing. Nothing in the frame is outside that
  row (the radial selection used to be a fixed orange; since 2026-10-31 it is
  the selection token; since v0.11.0 the three names are also the Look page's
  roles, text / selection / base).
- **Text is not wired into `lk_draw`.** Nothing calls `lk_text_draw` from the
  draw path yet — the four `layers.c` layers are still stubs, and wiring text in
  is a separate decision. `tools/textpreview/` is how you look at it until then.


## 9. Decided while landing the sub-pixel pen, tracking and optical weight

- **The anchor that MOVED, loudly.** The real-font anchor "LEAFOS" at em 32,
  origin (24, 150) was `0x4fdb6b71da9d5158` with 1,057 inked pixels; it is now
  `0x905ed230ca049ee1` with 1,051. The run array did not change its geometry by
  a pixel per glyph by accident: that draw's advances are 549/603/635/567/767/616
  fu, so its fractions are 145, 221, 47, 135 and 18 — genuinely non-zero, which
  is exactly the case the old engine got wrong. The synthetic goldens (whole
  pixel advances at em 32) are byte-identical, and so are the 14 frame goldens
  (text is not wired into `lk_draw` yet). Reproduce with
  `textpreview --text LEAFOS --x 24 --y 150 --em 32`.
- **The run record grew 12 -> 14 B and the run-array golden was re-pinned**
  (`tests/leafos-text-runs.test.mjs`, `RUN_BYTES` 12 -> 14, `text-run-golden` hash
  `0xf0814064e08141ab` -> `0x3c4defa58e0c52e0`). The geometry is unchanged; the
  BYTES changed because two fields were added, and the parity gate hashes bytes.
- **K was chosen by measurement, not by taste.** On the reference face
  (upm 1000, bake 32), string "Svelte":

  | em | bias | ink px | solid (cov 255) | mean cov | mass / em² |
  |---|---|---|---|---|---|
  | 16 | off | 266 | 0.8% | 124.2 | 129,000 |
  | 16 | **on** | 294 | **6.1%** | **141.6** | 162,586 |
  | 24 | off | 505 | 18.0% | 146.3 | 128,286 |
  | 24 | **on** | 538 | **23.6%** | **155.6** | 145,333 |
  | 32 | — | 790 | 31.5% | 166.6 | 128,534 |
  | 48 | — | 1568 | 48.7% | 189.0 | 128,607 |

  K = 8192 closes **41% of the em-24 gap** in solid-pixel population and 46% of
  the mean-coverage gap. **The honest caveat:** the metric that cannot be
  matched is the pair. Before the bias, ink mass per em² was already flat
  (±0.7%); what was missing was density. Lifting density necessarily grows ink
  area, and at em 16 the bias overshoots the em-square budget by 26% while still
  not reaching em 32's mean coverage — no single constant can match both, and
  the brief's target ("em 16..32 look comparably weighted") does not say which
  one it means. K was chosen to fix em 24 (the size the complaint names) at
  +7% ink area, and the em-16 overshoot is recorded here rather than tuned away.
  K = 12288/16384 were measured and rejected: ink area +20%/+26% at em 16 is
  visible fattening — dilation by another name.
- **The `frac` convention overrides §3's truncation-toward-zero** for the pixel
  (floor instead), because a `u8` fraction cannot be negative. §1.0.0 states it;
  `text-subpixel-monotone` asserts the -3.2 px case.
- **`lk_text_draw_styled` / `lk_wasm_text_draw_styled` exist** even though the
  brief only asked for the layout entries: a style that can lay out but not draw
  is a style nothing can show, and `tools/textpreview` needs it for the sheet.
