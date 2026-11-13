# Gyrfalcon merge spec

Status: **proposal record, partly superseded.** Written when nothing was merged;
gyrfalcon has since shipped 0.4.0 → 0.6.0, including the ops wire (`eb07feb`,
"the op table becomes a wire the engine writes and executes"), so the items below
must be checked against the engine rather than assumed unstarted. Kept because it
is the only record of the colour-rule decisions (§ colour table) and of the
three-way comparison, whose conclusions still hold even where the plan does not.
Every claim below is from a read-only comparison of the two engines, cited to the
code.

## 1. The decision

**The engine is upstream's four-layer stack** (`core` → `raster` → `prim` →
`compositor`), because its ops *are* the KDP v2 wire and that is what makes
disagreement visible. **The website's canvas engine is retired**, and its unique
value is folded in.

The principle that emerged from the three comparisons — each found the same
shape — is:

> **Take the engine's structure and contract; correct its granularity from the
> website's implementation.**

Structure: four layers, ops-as-wire, resources, the frozen protocol. Granularity:
composite-then-quantise, pixel-centre coverage, fonts-as-resources. In every case
the engine does something at the wrong granularity and the website happens to be
right — but has no wire contract, which is why the engine wins the structure.

## 2. Geometry: byte identity per primitive

| Primitive | Coverage | Evidence |
|---|---|---|
| filled rect, `w,h > 0` | **identical** | both `x1 = x + w`, loop `xx < x1` |
| line, width 1 | **byte-identical** | same variant *and* same tie-breaking (`e2 = 2*err`, `if (e2 >= dy)`, `if (e2 <= dx)`) |
| disc / circle | **divergent** (12 vs 13 px at r=2) | engine tests the pixel **centre** (`2px + 1 - 2cx`, `≤ 4r²`); website tests **lattice points** (`dx = floor(sqrt(r² - dy²))`). At `r = 2`: **12 px vs 13 px** — the half-pixel column, the engine taking `cx-2` and dropping `cx+2`. Engine counts r=0..8: 0, 4, 12, 32, 52, 80, 112, 156, 208, so no radius renders 5 px. An earlier "**5 px** vs 13 px" in this table compared the website's lattice count at `r = 1` against the engine's count at `r = 2`; the divergence is real but one pixel wide, not a factor of two |
| round-rect, triangle, arc/ring | no overlap | engine has `fill_round_rect` + `fill_triangle`; website has `rect_outline` + `gfx_ring(a0,a1,thickness)` |

**Decision:** adopt the **pixel-centre** rule — it is the correct reading of
"radius", and the engine's own reference. Consequences to schedule, not to
forget: the ring art is sized by ratios tuned against the lattice renderer, so
**the ring ratios and every disc-bearing golden must be re-verified**, and the
browser's discs shrink by roughly a pixel at first sight.

> **SUPERSEDED 2026-10-22 by `docs/DISPLAY.md` §8.1, which is the geometry
> authority.** The engine kept the *lattice* rule (`dx² + dy² ≤ r²`, counts
> `1, 5, 13, 29, 49, 81, 113, 149, 197` for r=0..8), and `DISPLAY.md` §8.1
> withdraws the pixel-centre rule explicitly: the counts it documented
> (`0, 4, 12, 32, 52, 80, 112, 156, 208`) described "a pixel-centre rule that
> no code in this repository implements". Read this section as the audit that
> *found* the divergence, not as a live instruction: the decision recorded
> above was reversed in favour of the lattice. `tests/test_geometry.c` now
> pins the lattice counts, the ring ink-set, the ring-vs-disc relation and
> gap-free adjacency, so a future change back toward pixel-centre fails a
> named gate instead of a golden.

**Merge items:** take the engine's algorithms with the website's arithmetic
guards — `long` end-coordinates (the engine's `x + w` in `int32` is the overflow
class fixed on the device today) and the input caps (`GFX_RECT_MAX_SIDE`,
`GFX_DISC_MAX_R`). And pick one behaviour for negative geometry: the website
no-ops on `w ≤ 0`, the engine mirrors via `if (x1 < x0) swap`. Recommend the
engine's mirror, since the wire carries signed coordinates and every consumer must
agree with the panel.

## 3. Colour: one rule per depth, and blending out of depth

| Path | Rule | Status |
|---|---|---|
| RGBA8888 → RGB565 | **truncate** (top bits) | **identical in all three implementations for all 2³² inputs**, proved by construction and pinned by `host.test.mjs:96-105` → the wire and panel paths need **no change** |
| RGB888 → RGB222 | **round** `(v*3 + 127)/255`, exact levels snap | correct for a 2-bit channel; dither ties round **up** (`>=`); `ch*85` expansion complete at 0..3 |
| alpha blend | **composite in the working format, then quantise once** | the change this spec exists to make |

**The blending change is the real colour work.** The engine blends *in panel
depth* — `(sr*alpha + dr*(255-alpha))/255` over 5/6-bit components, truncating —
which is materially lossy: 50 % red over black yields **123** that way, versus
**170** when composited in RGB888 and quantised once. `DISPLAY.md` §1's RRGGBB
working buffer already mandates the latter, so this is the engine catching up to
the display contract.

No implementation uses a lookup table for colour maths, so a table is a future
optimisation rather than a divergence risk. The wire's 565 stays frozen at
truncation so nothing downstream changes.

## 4. Text: fonts become resources

Both faces are `font8x5`-family — 5×7 glyphs, column-major, bit 0 = top row,
6-px advance at scale 1, `scale = max(1, (size_px+3)/7)` — but they are **different
faces**: a glyph diff shows **92 differing cells** (`<`/`>` are the same shape
shifted a column; `W`, `Y`, `A`, `*`, `p`, `q` are different designs; `A`'s
crossbar is a row apart). The website also stores a redundant all-zero 6th column
and carries one extra glyph (`0x7F`).

Because a `TEXT` op carries a **font id and a UTF-8 run, not pixels**, every
consumer renders text with its own face — so **the browser and the device
currently draw different letterforms for the same string, and no golden catches
it.**

**Decision:** the engine's baked face is the **system default** (it is the one
deliberately copied from the desktop mirror, which is the entire point), and any
other face is a **`FONT_FACE`-declared glyph-atlas resource**, not a compiled-in
second table. The website's face is either retired or shipped as such a resource —
owner call; its byte cost is trivial either way.

## 5. Defects found (fix on landing, not before)

1. **`gfx_argb8888_from_rgb565` returns `0xGGBBFFFF`.** Verified: it shifts
   `0xRRGGBBFF` **left** by 8, discarding red, and `| 0xFF` yields a malformed
   layout with no red — contradicting its own header contract
   ("`0xAARRGGBB`"). `0xF800` → `0x0000FFFF` instead of `0xFFFF0000`. No callers
   today, so latent, but it is public API. Fix is a one-liner: rotate **right**
   (`(rgba8888_from_rgb565(colour) >> 8) | 0xFF000000U`).
2. **Blending in panel depth** — §3.
3. **`fill_rect` computes `x + w` in `int32`** — the overflow class fixed on the
   device today; use `int64` or the website's `long` form.
4. **Negative-geometry behaviour differs** — §2; one behaviour must be chosen.

## 6. Work items, ordered

1. **The op table + `genops`** — the spine. The confirmed op set is in
   `kdp_protocol_table.inc`: 11 draw + 5 state + 5 resource + 2 input opcodes.
2. **Merge the rasteriser**: engine algorithms, website arithmetic guards,
   pixel-centre circles.
3. **Move blending into the working format**; add the RGB222 and 1-bit format
   backends with dither at the compositor.
4. **Fold in the website's art primitives** — `disc`, `ring(a0,a1,thickness)`,
   `rect_outline` — plus `lk_bam_sincos` into `core`. New opcodes go in the
   **extension range (`0xC0+`)**, which is length-prefixed and non-breaking;
   promote to core opcodes only if they prove stable.
5. **Fonts**: baked default + the `FONT_FACE` resource path; retire the second
   table.
6. **Re-verify the ring ratios** against the new renderer and regenerate goldens.
7. **Gates**: byte-identity per backend, determinism (two-run), ABI regeneration,
   and the split checks.

## 7. Open

- **Ring ratios** after the pixel-centre change — measure, then adjust or accept.
- **The `0x7F` glyph** — keep or drop.
- **Whether the website's face is worth keeping** as a resource at all.
- **Whether the engine's rasteriser is byte-exact against the *device* renderer**
  for the primitives that survived adoption — the comparisons covered engine vs
  website, not engine vs the older device path, which is retired but still the
  thing the JS host was matched to.
