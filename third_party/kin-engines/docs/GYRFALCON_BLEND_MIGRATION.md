# Gyrfalcon blend migration — census, not a refactor

Status: measurement and decision inputs only. No refactor performed.
Scope: `KIN_Apollo510D_Lite_Template` on branch `gyrfalcon-defects`
(base `bc1ce66704c81b608c9f8ee9022ebd0ab5ff6ed0`, same as `main`/`origin/main`
for every file cited below except the two fix files).
`KIN-v2/docs/DISPLAY.md` is the contract authority (§1, §7, §8).

Contract rule being violated: DISPLAY.md §1 — "The working buffer is `RRGGBB`
— 24-bit, 3 bytes per pixel, no alpha stored. ... compositing, gradients and
dithering need headroom the panel does not have. Quantising before
compositing is how you get banded gradients and a half-resolved alpha blend."
plus the single-writer rule ("only the frame writer packs").

Current behaviour: blending happens **in panel depth** — the truncating
channel formula `(sr*alpha + dr*inv)/255` computed over already-packed
5/6/5 components — so it quantises before blending.

This document lists every blend call site as `file:line`, the exact minimal
fix site, the honest blast radius, whether the framebuffer must move to
satisfy DISPLAY.md, and three measured before/after cases.

## 1. Census — every blend call site

All `file:line` below were read on `gyrfalcon-defects` at
`bc1ce66` + fix (blend files identical to `main`; the fix touched only
`src/gyrfalcon_core.c` and `tests/test_gyrfalcon_core.c`, neither of which
contains a blend site). Depths are stated as read-depth → write-depth.

### 1a. Firmware live path — Gyrfalcon engine (RGB565 → RGB565)

- `src/gyrfalcon_raster.c:64`
  `*dst = gfx_raster_blend_rgb565(colour, *dst, alpha);`
  inside `gfx_raster_put_px` (line 35). Reads RGB565 `colour` + RGB565 `*dst`
  from `gfx_framebuffer_t`, writes RGB565 `*dst`. This is the single write
  path for every rasteriser (header comment `src/gyrfalcon_raster.h:79-85`).
  Fast paths at `:52-53` (SRC replaces ignoring alpha), `:57-58`
  (`alpha==0` skip), `:60-62` (`alpha==255` replace) bypass the blend.

- `src/gyrfalcon_raster.c:67-78`
  definition `uint16_t gfx_raster_blend_rgb565(uint16_t src, uint16_t dst,
  unsigned int alpha)`:
  `sr=(src>>11)&0x1F` etc., `r=(sr*alpha+dr*inv)/255` per 5/6/5 channel,
  truncating C division, repacks `(r<<11)|(g<<5)|b`. Reads 5/6/5, writes
  5/6/5. **This is the exact formula the task cites.**

- `src/gyrfalcon_raster.c:642`
  `gfx_raster_put_px(painter, px, py, src_pixel, (uint8_t)effective);`
  inside `gfx_raster_blit` (line 593). `src_pixel` is RGB565 from
  `gfx_rd_u16` (line 632, little-endian wire layout); `effective` is
  `(plane*alpha)/255` (line 635, RGB565A) or `alpha` (line 637, RGB565);
  `0` skips (639), funnelled through the `:64` blend. Reads RGB565
  resource + RGB565 fb, writes RGB565 fb.

- `src/gyrfalcon_raster.c:578`
  `gfx_raster_put_px(painter, x+px, y+py, colour, (uint8_t)alpha);`
  inside `gfx_raster_glyph_scaled` (line 548). `alpha` is 0/255 (1-bit,
  `gfx_glyph_alpha` line 537) or 0..255 (alpha8). Reads 1-bit/alpha8 glyph
  + RGB565 fb, writes RGB565 fb via `:64`.

- `src/gyrfalcon_raster.c:493,525`
  gradient fills funnel via `gfx_raster_put_px(..., 255U)` — no blend
  (opaque fast path). Listed so the reader does not mistake them for blend
  sites. The related quantisation site is `gfx_raster_stop_colour`
  (`src/gyrfalcon_raster.c:430-456`): interpolates per 5/6/5 channel in
  16.16 (`r=gfx_interp_channel((c0>>11)&0x1F, (c1>>11)&0x1F, 31, frac16)`
  etc., line 453-455), reads RGB565 stops, writes RGB565. Same
  quantise-before-resolve class as blending, but it is interpolation, not
  alpha compositing.

- `src/gyrfalcon_raster.h:54-59`
  `typedef struct { uint16_t *pixels; ... } gfx_framebuffer_t;`
  `pixels` comment: `RGB565, row-major`. The buffer depth itself.

- `src/gyrfalcon_raster.h:87-92`
  declaration + contract comment: "Truncating channel-wise blend in RGB565
  space: dst = (src*a + dst*(255-a)) / 255 per channel (5/6/5), matching
  src/kdp_images.c blend_rgb565() and the fixture generator."

- `src/gyrfalcon_prim.c:320`
  `gfx_raster_blit(&p, img, x0, y0, dw, dh, alpha);` inside `gfx_prim_blit`
  (line 291). Funnel: builds painter from `gfx_state_t` (blend mode at
  line 80, `p.blend`), transform-maps rect, delegates to raster blit →
  put_px → `:64` blend. Reads RGB565 resource, writes RGB565 fb.

### 1b. Firmware live path — legacy image path (RGB565 → RGB565)

- `src/kdp_images.c:71-82`
  `static uint16_t blend_rgb565(uint16_t src, uint16_t dst, unsigned int
  alpha)` — byte-identical formula to raster `:67` (same `>>11/>>5/&31`,
  same `/255` truncation, same repack). Reads 5/6/5, writes 5/6/5.

- `src/kdp_images.c:160`
  `*dst_pixel = blend_rgb565(src_pixel, *dst_pixel, effective);`
  RGB565A path (`effective=(plane_alpha*alpha)/255` line 151; `0` skip,
  `255` replace at 153-159). Reads RGB565 + alpha plane, writes RGB565.

- `src/kdp_images.c:171`
  `*dst_pixel = blend_rgb565(src_pixel, *dst_pixel, alpha);`
  RGB565 path (`0` skip, `255` replace at 164-170). Reads RGB565, writes
  RGB565.

- `src/display_service.c:521-522`
  `(void)kdp_images_blit(g_display.pixels, DISPLAY_WIDTH, ...);`
  inside the resource-BLIT handler (line ~505-523). `g_display.pixels` is
  `uint16_t *` (line 61; storage `g_software_framebuffer` line 77 when
  `DISPLAY_USE_NEMAGFX` is off, else NEMA RGB565 buffer line 104-105,
  `NEMA_RGB565`). Reads/writes RGB565 display pixels. This is the second
  writer of packed pixels alongside the Gyrfalcon painter.

- `src/display_service.c:61,77,144,149`
  `uint16_t *pixels` / `g_software_framebuffer[DISPLAY_WIDTH*DISPLAY_HEIGHT]`
  / `g_display.pixels = ...`. Display framebuffer depth: RGB565.
  `src/display_service.h:12-15`: `DISPLAY_WIDTH 240U`, `DISPLAY_HEIGHT
  240U`, `DISPLAY_BYTES_PER_PIXEL 2U`.

### 1c. Mirror / fixture / test — parity copies (must stay in sync or goldens diverge)

- `desktop/kdp_v2_client.c:285-296`
  `static uint16_t blend_rgb565(...)` — same 565 truncating formula.
  `desktop/kdp_v2_client.c:322`
  `plot(client, x, y, blend_rgb565(colour, dst, alpha));` inside `put_px`
  (line 300) with identical SRC/0/255 fast paths (309-320). Reads/writes
  `uint16_t working[]` (RGB565, line 282).

- `tools/kdp_v2_fixtures.py:339-351`
  `def blend_rgb565(src, dst, alpha)` — same formula (`//255`
  truncating). `tools/kdp_v2_fixtures.py:431`
  `self.px[y][x] = blend_rgb565(colour, self.px[y][x], alpha)` inside
  `Rasteriser.put` (425-431, same SRC/0/255 fast paths). Reads/writes
  Python ints as RGB565. Doc at `:320-323` pins this as "matching
  src/kdp_images.c blend_rgb565()".

- `tests/test_gyrfalcon_raster.c:290-295`
  `test_blend_rgb565()` pins the current 565 outputs:
  `(0xF800,0x001F,255)==0xF800`, `(…,0)==0x001F`,
  `(0xF800,0x001F,128)==0x780F`, `(0x07E0,0x0000,128)==0x03E0`.
  Any blend-math change must update these.

- `tests/fixtures/kdp_v2/README.md:100`
  documents the frozen rule: "truncating, identical to
  `src/kdp_images.c blend_rgb565()`".

### 1d. Already in RGB888 — the reference, not the defect

- `ios/KDPKit/Sources/KDPKit/KDPGeometry.swift:80-92`
  `kdpBlend(_:dst:alpha:)` blends `KDPPixel` (`r,g,b,a: UInt8`,
  RGBA8888, line 57-61) as
  `(sr*a+dr*inv+127)/255` per 8-bit channel (round-half-up, lines 88-91),
  including alpha. Reads 8/8/8/8, writes 8/8/8/8. This is already a
  working-format blend (with rounding, not truncation).

- `ios/KDPKit/Sources/KDPKit/KDPCanvas.swift:446-447,452-453`
  `effective=(perPixelAlpha*alpha+127)/255` then
  `kdpBlend(colour, pixels[i+x], alpha:)`; RGB565 resources are expanded
  first (`KDPPixel(rgb565:)` line 441 → `kdpRGB888(fromRGB565:)` bit
  replication). Reads RGB565 resource → 8-bit working, writes 8-bit.

The iOS path is what DISPLAY.md §1 mandates; the engine/desktop/fixture
paths are the violation. The iOS rounding (`+127`) vs engine truncation
is a second, smaller divergence to settle at migration time.

## 2. Exact minimal fix site

If "fix the blend math and nothing else" is the goal, the minimal site is:

- `src/gyrfalcon_raster.c:67` — `gfx_raster_blend_rgb565`.

Change only its body to expand both inputs to 8-bit by bit replication,
blend `(sr8*alpha+dr8*inv)/255` per 8-bit channel, and repack once with
top-bits truncation (`gfx_rgb565_from_rgb`-equivalent). All callers
(`:64`, hence `:642`, `:578`, via `gfx_prim_blit` `:320`) inherit the fix
with no signature change and no framebuffer-type change.

Caveat (why "minimal" is plural in practice):

- `src/kdp_images.c:71` (`blend_rgb565`) is a second, independent copy on
  the legacy `display_service` BLIT path (`src/display_service.c:521`).
  Fixing only raster `:67` leaves the legacy path blending in panel depth.
  The honest minimal set is **both** `:67` and `kdp_images.c:71`, or the
  retirement of one path (see §4). The desktop mirror
  (`desktop/kdp_v2_client.c:285`) and fixture generator
  (`tools/kdp_v2_fixtures.py:339`) are frozen parity copies: fixing the
  firmware without them makes every golden fail by design (see §3).

What the minimal site is *not*: the framebuffer type
(`src/gyrfalcon_raster.h:54`), the painter, the clip, the gradient
interpolator, the glyph/BLIT funnels, the compositor mask (pure replace,
`src/gyrfalcon_compositor.c:62`), or any geometry algorithm.

## 3. Blast radius — split honestly

### 3a. Changes that only affect intermediate values (no sketch-observable pixel change)

- Refactoring the blend body to compute in 8-bit registers but repack to
  the *same* 565 value for inputs where panel-depth and working-format
  math coincide. These exist but are rare: fully opaque/transparent
  (`alpha==0/255` bypass at raster `:57-62`, images `:153-159,164-170`,
  client `:314-320`, fixtures `:426-430`) never enter the blend, so those
  pixels are bit-identical before/after under any blend-body change.
- Gradient *control* logic (axis projection `value=(num*255)/den` at
  `:490`, radial `isqrt` at `:523`, stop selection at `:436-441`) is
  untouched by a blend-only fix; only the stop *interpolation* (`:453-455`)
  would change if gradients are later moved to 888.
- Compositor round mask (`apply_round_mask` writes `0x0000`, replace never
  blends), `CLEAR` (`gfx_raster_clear` writes `colour` directly), and
  `SRC` mode (`painter->blend==GFX_BLEND_SRC` writes `colour` ignoring
  alpha at `:52-53`) are unaffected by blend-math changes.
- Signature-preserving per-pixel expand-blend-pack keeps
  `gfx_framebuffer_t` (`uint16_t *`), stride, and every caller intact;
  RAM, DMA, and the NEMA binding (`NEMA_RGB565` at
  `src/display_service.c:104-105`) do not move.

### 3b. Changes a sketch can observe in its output pixels

- **Every partial-alpha composite changes packed output.** Any
  `SRC_OVER`/`SRC_IN` pixel with `0<alpha<255` and `src!=dst` resolves to
  a different 565 code under working-format math (measured §5:
  `0x7800→0x8000`, `0x7BEF→0x8410`, `0x780F→0x800F`, `0x03E0→0x0400`).
  Affected surfaces: solid primitives with translucent paint (via
  `put_px :64`), `BLIT` with op-alpha or plane-alpha (`:642`,
  `kdp_images.c:160,171`), alpha8 glyphs (`:578`), and any gradient edge
  pixel composited with alpha (gradients themselves emit opaque colours
  but the *put* can still blend them).
- **Goldens and mirrors diverge by design.** `test_blend_rgb565`
  (`tests/test_gyrfalcon_raster.c:290-295`), the `kdp_v2` golden PPMS
  (generated by `tools/kdp_v2_fixtures.py`), and the desktop mirror
  (`desktop/kdp_v2_client.c`) all pin the old 565 outputs. Fixing the
  firmware without regenerating fixtures + mirror + prim/compositor
  replay tests turns the whole parity suite red. The iOS mirror already
  blends in 888 (with `+127` rounding), so it moves *closer* but still
  differs by rounding until the rounding rule is unified.
- **Gradients change if (and only if) stop interpolation moves to 888.**
  A blend-only fix leaves `gfx_raster_stop_colour (:430-456)` in 565;
  DISPLAY.md §1 requires gradients in the working format too, so the full
  migration changes every gradient pixel whose interpolated value is not
  exactly representable — a second, larger observable set on top of the
  blend set. Dither (DISPLAY.md §4, writer-only Bayer 4×4) would then
  change packed output a third time wherever it is enabled.
- **RGB222 panel output amplifies the 5-LSB error.** The working
  difference in §5 is 5 LSB (123 vs 128); after the DISPLAY.md §8
  `(v*3+127)/255` RGB222 packing that straddles a level boundary
  (123→85 vs 128→170). Sketches targeting the colour tier observe a
  full-step band shift, not a 5-LSB nudge.

## 4. Must the framebuffer become RGB888?

**To satisfy DISPLAY.md: yes. To fix the blend math alone: no.**

- DISPLAY.md §1 + §7 require the *working buffer* to be `RRGGBB`
  (240×240×3 = 172,800 B, ~30% of `kin-base` SRAM), with alpha as a paint
  property consumed during compositing, a single writer that packs
  (`c_quantize_frame`), the FNV-1a hash taken over the working buffer (§5),
  gradients/dither resolved in the working format (§1, §4), and the
  "panel shows what the mirror shows" construction (§1). A per-pixel
  expand-blend-pack inside `gfx_raster_blend_rgb565` keeps storage at
  `uint16_t` RGB565 (`src/gyrfalcon_raster.h:54-59`,
  `src/display_service.c:61,77`), keeps hashing packed pixels, keeps
  gradients in 565 (`:430-456`), keeps two packed writers (raster +
  `kdp_images_blit`), and keeps dither anywhere-but-the-writer. It fixes
  the three measured pixels and still violates the contract it was meant
  to satisfy.
- Expand-blend-pack without moving the buffer **is achievable and is the
  correct stopgap if RAM forbids 172.8 KB**: keep the signature, expand
  with `(r5<<3)|(r5>>2)` / `(g6<<2)|(g6>>4)` / `(b5<<3)|(b5>>2)`, blend in
  8-bit, pack once with top-bits truncation. §5 proves the math closes
  (`0x7800→0x8000` etc.) with zero RAM, DMA, or API churn. DISPLAY.md §7
  explicitly names this trade ("RGB565 work (rejected): 115,200 B, saves
  ~57 KB, but alpha blends and gradients are quantised before they
  resolve") and requires it to be a *tier decision with its own goldens*,
  not a silent downgrade — i.e. document the deviation, keep the 565
  goldens, and do not claim DISPLAY.md compliance.
- Recommendation for the owner decision: either (A) adopt the RGB888
  working buffer + single packer + regenerated goldens/mirrors (correct,
  large: framebuffer, `gfx_painter_t`, all raster signatures, NEMA
  binding, display_service ownership, desktop client, fixtures, parity
  harness, hash surface, gradient + dither placement), or (B) land the
  two-function expand-blend-pack stopgap (raster `:67` + images `:71`)
  with its own goldens as a tier, explicitly non-compliant. There is no
  option that is both small and compliant.

## 5. Measured before/after — verbatim program output (not predictions)

Method: standalone C harness replicating the exact firmware formula
(`(sr*a+dr*inv)/255` over 5/6/5, truncating) as BEFORE and the
working-format formula (bit-replicate to 8-bit, `(sr8*a+dr8*inv)/255`,
pack once with top-bits truncation) as AFTER. Expansion uses the frozen
rule `r8=(r5<<3)|(r5>>2); g8=(g6<<2)|(g6>>4); b8=(b5<<3)|(b5>>2)`
(`src/gyrfalcon_core.c:13-15`). Opaque (`alpha==255`) takes the firmware
fast-path replace in both. Built with `cc -std=c11 -Wall -Wextra`,
run on macOS host; output below is copy-pasted, unedited.

```
50% red over black: src=0xF800 dst=0x0000 alpha=128
  panel-depth 565: packed=0x7800 (r5=15 g6=0 b5=0) expanded888=(123,0,0)
  RGB888 working: 888=(128,0,0) packed-after=0x8000
  DIVERGE packed 0x7800 -> 0x8000
50% white over black: src=0xFFFF dst=0x0000 alpha=128
  panel-depth 565: packed=0x7BEF (r5=15 g6=31 b5=15) expanded888=(123,125,123)
  RGB888 working: 888=(128,128,128) packed-after=0x8410
  DIVERGE packed 0x7BEF -> 0x8410
opaque red over blue: src=0xF800 dst=0x001F alpha=255
  panel-depth 565: packed=0xF800 (r5=31 g6=0 b5=0) expanded888=(255,0,0)
  RGB888 working: 888=(255,0,0) packed-after=0xF800
  IDENTICAL packed
```

Two extra cases from the same run (same binary, same method):

```
50% red over blue (extra): src=0xF800 dst=0x001F alpha=128
  panel-depth 565: packed=0x780F (r5=15 g6=0 b5=15) expanded888=(123,0,123)
  RGB888 working: 888=(128,0,127) packed-after=0x800F
  DIVERGE packed 0x780F -> 0x800F
50% green over black (extra): src=0x07E0 dst=0x0000 alpha=128
  panel-depth 565: packed=0x03E0 (r5=0 g6=31 b5=0) expanded888=(0,125,0)
  RGB888 working: 888=(0,128,0) packed-after=0x0400
  DIVERGE packed 0x03E0 -> 0x0400
```

Note on the task's "123 vs ~170": the harness measures working red
123 (panel-depth, `0x7800` → `r8=123`) vs 128 (working-format). The
`~170` is the *RGB222-packed* rendering of 128 under DISPLAY.md §8's
`(v*3+127)/255` rule (128→level 2→170), versus 123→level 1→85. The 5-LSB
working error straddles an RGB222 boundary, so the panel-visible symptom
is 85 vs 170 — consistent with the task's numbers once the packing stage
is included. The harness above reports the working stage; the RGB222
stage is arithmetic from DISPLAY.md, not a second measurement.

## 6. What was deliberately not done

- No refactor performed: `gfx_raster_blend_rgb565`,
  `src/kdp_images.c:blend_rgb565`, the framebuffer type, the desktop
  mirror, the fixture generator, gradients, glyphs, BLIT, the compositor,
  and goldens are all byte-identical to the base commit.
- No geometry change: disc/line/rect algorithms untouched (separate merge
  item per contract).
- No files outside this document were written for the census; in
  particular `platform/web/**`, `platform/wasm/**`, `src/wasm_engine.c`,
  `src/display_service.c`, `third_party/**`, `ghidra/**`, and
  `KIN-v2/gyrfalcon/**` were read, never modified.

---

## Status: OPEN — owner decision, deferred

Recorded 2026-10-17. The owner chose to defer this rather than apply a fix now.
**Do not** apply the interim expand-blend-pack change and **do not** move the
framebuffer as a standalone change. Revisit as part of the Gyrfalcon merge,
where the display path is rewritten once instead of twice.

The deviation is real and stands: `DISPLAY.md` puts packing at flush; the engine
packs and then blends. Measured magnitude — 123 against 128 before the 565 pack
spreads it to `0x7800` against `0x8000`, roughly 2 %, not the ~70 first
predicted. The cost of leaving it is compounding error under repeated blending;
the cost of fixing it prematurely is doing the display refactor twice.
