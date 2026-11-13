# gyrfalcon — colour-only refactor (architecture audit + plan)

Status: **proposal, awaiting decision** on §8.
Scope: `gyrfalcon/` only. Noctilio and nautilus are untouched by this plan.
Authority: `docs/DISPLAY.md` remains the format/geometry authority. This document
does not override it; §8 lists the places where DISPLAY.md is currently ambiguous
and must be tightened.

Decision that frames everything below: **the 1-bit mono path is deleted; the
240×240 RGB888→RGB222 colour path is the single product.**

---

## 1. What gyrfalcon actually is today

Library = 2,849 lines (1,618 `src/`, 334 `include/`, 897 `ops/`).

Two half-engines share one static library and duplicate each other:

| | mono (`gfx_*`) | colour (`c_*`) |
|---|---|---|
| surface | 1-bpp `fb`, Bayer stipple | RGB888 `work` → RGB222 `fb` |
| canvas | `lk_canvas` | `lk_ccanvas` |
| verbs | clear, rect, rect_outline, line, disc, ring, bitmap, text, clip | rect, disc, text, paletted blit, clip |
| gate | 2 of 10 goldens in C; 8 in Node only | all 5 goldens in C (`test_color.c:28-32`) |

Neither engine is complete against the docs, and they are not the same engine:
mono has **line, ring, rect outline, stipple paint** — the colour path has none
of them. Colour has **alpha, gradient, palette blit, dither** — mono has none.

### 1.1 The declared API is ~4% real

`ops/ops.json` declares **25 ops**. Exactly **one** has a symbol:
`cd_disc → c_cd_disc` (`ops_table.inc:44`). The other 15 `engine` names
(`gfx_prim_clear|rect|circle|line|text|blit|triangle|gradient_*|clip*|
blend_mode|transform*`) have **zero** grep hits repo-wide.

`ops/ops_codec.c` (714 lines) is compiled by **nothing**: absent from
`build/compile_commands.json`, no CMake reference. It is the only implementation
of the cross-repo API that `README.md:20-25` advertises, and it has no test.

> **Resolved in 0.6.0** (`docs/OPS_STREAM.md` §2). The phantom names are gone:
> `op.engine` must now name a symbol a public header declares (genops fails the
> build otherwise), the eight surviving names are the real verbs, and an op with
> no verb carries `engine: null` and is reported UNSUPPORTED by the executor
> rather than pretending to dispatch. The codec was replaced, not resurrected:
> its emit bodies and payload layout are generated from the table, and the
> `ops-stream` gate proves writer+executor is byte-identical to calling the
> engine verbs directly.

### 1.2 The colour verb set, verified

| verb | symbol | tested |
|---|---|---|
| solid / gradient fill | `c_rect` `color.c:352` | yes |
| circle fill | `c_disc` `color.c:373` | yes |
| text 6×8 | `c_text` `color.c:824` | yes |
| 1/2/4-bpp palette blit | `c_blit` `color.c:855` | partly (4-bpp untested) |
| clip push/pop | `color.c:306,345` | **no caller, no test** |
| alpha source-over | `c_composite` `color.c:158` | yes |
| dither / quantise | `color.c:886`, `color_dither.c:40` | yes |
| dirty lines + rect | `color.c:186-222` | written, **never read** |
| stats | `c_stats_get` `color.c:299` | yes |
| CD plate | `c_cd_disc` `color.c:544` | **no caller, no test** |

Missing vs `DISPLAY.md`: **RGB565** (`:44`), **RGBA8888** (`:45`), **partial
flush** (called "mandatory", `:78-79,119-121`), radial gradient, line, ring,
outline, transform, blend modes.

---

## 2. The cut: what dies, what must port

### 2.1 Naively deleting mono does not compile

Every surviving TU includes `leafos_gfx.h` transitively (`leafos_gfx_color.h:37`,
`leafos_gfx_internal.h:6`), and four helpers the colour path calls live in mono
files:

| helper | defined | called from |
|---|---|---|
| `gfx_bam_sin_q15` | `ring.c:10` | `color.c:147,149` |
| `gfx_bayer4` | `paint.c:9` | `color_dither.c:21` |
| `gfxi_clip_test` | `canvas.c:10` | `color.c:180,258` |
| `gfxi_dirty_stats` | `canvas.c:126` | `color.c:300` |

Plus the *types* `lk_rect`, `LK_TURN`, `gfx_stats`, `lk_font_id` used by
`tests/scenes_color.c:17,101,170`.

**Proven sufficient** (build agent, /tmp): port those four bodies into one TU and
a types-only header, build `color.c color_dither.c font_6x8.c hash.c support.c
test_color.c scenes_color.c` → `OK 5 cscenes`, all five hashes unchanged
(`0x6592116b4eb40ee5 … 0x29a6ff68a66d233d`). This is P0.

### 2.2 Port before delete — mono capabilities the colour path lacks

These are *features*, not mono artefacts. Dropping them loses capability.

| capability | source | target | LOC |
|---|---|---|---|
| Bresenham line (adopted tie-break, `GYRFALCON_MERGE.md:30`) | `line.c:8-33` | `c_line` | ~30 |
| Rect outline (4-bar + `t*2>=w` degenerate fold) | `rect.c:31-48` | `c_rect_outline` | ~20 |
| Arc sweep + thickness (`step=LK_TURN/(8r)`, endpoint always emitted) | `ring.c:41-87` | `c_ring` via `lk_bam_sincos` | ~45 |
| Stipple/hatch paint | `paint.c:16,25` | `LK_CPATTERN` in `c_paint_at` | ~25 |
| MSB-first bit extraction | `paint.c:16` | one shared helper (also fixes ad-hoc math in `c_blit:874` and `dump.c:262`) | ~10 |
| Raw pixel access | — | `c_point` / `c_get` | ~12 |

### 2.3 Delete outright, no port

`disc.c` (loop already byte-identical at `color.c:383-389`), `rect.c` fill half,
`bitmap.c` (`c_blit` is a superset), `text.c` (`c_text` is a superset),
`canvas.c` remainder, `leafos_gfx.h` mono half, `tests/scenes.c` + `test_main.c`
mono goldens (after P0 gates land).

**Not dead:** `hash.c` (the colour gate's hasher), `support.c` (supplies
`memcpy/memset/memcmp` for the `-nostdlib` wasm link, `support.c:23-65`),
`font_6x8.c` (used by `c_text`).

---

## 3. `color.c` teardown — target module map

899 lines → 9 honest TUs, no file over ~160 lines.

| new file | source lines | LOC |
|---|---|---|
| `rgb222.c` | `38-52`, `886-899` + **absorbs all of `color_dither.c`** | 75 |
| `cpaint.c` | `54-138` | 85 |
| `ccanvas.c` | `22`, `31-36`, `152-302` + `gfxi_clip_test`, `gfxi_dirty_stats` | 157 |
| `clip.c` | `304-350` | 47 |
| `prims_rect.c` | `29`, `352-369` | 19 |
| `prims_disc.c` | `30`, `371-391` | 22 |
| `ctext.c` | `823-853` | 31 |
| `cblit.c` | `855-884` | 30 |
| `cd_spectrum.c` + `cd_plate.c` | see §8.1 | 438 |

Name collision note: `src/paint.c`, `src/canvas.c`, `src/text.c` exist today
(mono). The `c-` prefix avoids the collision, or the mono delete lands first and
bare names are free.

### 3.1 Split blockers (named, not hand-waved)

- `c_plot`, `c_composite`, `c_op_begin` are `static` but needed by 5 TUs →
  promote into `leafos_gfx_internal.h` (one ~16-line group). **Do not** repeat the
  existing anti-pattern of leaking internals into the public header
  (`leafos_gfx.h:117-131` currently exports `gfxi_clip_test`, `gfxi_dirty_stats`).
- `cd_perturb` (`color.c:449`) is TU-static, written at `451`, read at `509` →
  state + setter + reader must stay in one TU or the negative control silently
  becomes a no-op.
- `dirty_lines` / `dirty_rect` have **two** hand-duplicated writers
  (`color.c:186-194` vs `265-273`, rect union `196-222` vs `canvas.c:53-76`).
  `c_clear` then *overwrites* the union with the full canvas on a cumulative
  `touched_pixels > 0` test (`color.c:277-282`) — a clip-scoped clear misreports
  the rect. Extract `c_dirty_mark` / `c_dirty_union` **before** splitting.
- `work`/`fb` are caller-owned struct members, no TU-static state → the split is
  safe; the invariant to enforce is §5.2.

---

## 4. Phase plan — every phase compiles, every phase keeps goldens byte-identical

**P0 — gates before surgery.** Add a `cd_disc` golden scene; wire
`c_cd_perturb_set(1)` as a real negative control (the hook exists at
`color.c:451`, is documented as "the parity gate" at `leafos_gfx_color.h:152-155`,
and **has no caller**); add clip push/pop and `c_init`-leaves-`work`-garbage
tests; port the four helpers + types header (§2.1).

**P1 — identity leaf.** `rgb222.c` (`38-52`, `886-899`, fold `color_dither.c`).
Covered by `test_color.c:57-79`.

**P2 — paint leaf.** `cpaint.c` (`54-138`). Covered by `gradients`/`pal_blit`.

**P3 — canvas seam.** Header group + `ccanvas.c`. Only phase that introduces
cross-TU `c_plot`; must be green before anything moves.

**P4 — primitives.** `clip.c`, `prims_rect.c`, `prims_disc.c`; then *add*
`c_line`, `c_rect_outline`, `c_ring`, `c_point` from §2.2 and delete the mono
files.

**P5 — text/blit.** `ctext.c`, `cblit.c`; delete `text.c`, `bitmap.c`.

**P6 — CD plate.** Last: only region with TU-static state *and* (today) zero
gate. `cd_spectrum.c` (`140-150`, `422-542`) then `cd_plate.c`
(`393-420`, `544-821`) decomposed into `cd_zone`, `cd_fresnel`, `cd_hub`,
`cd_lip`, `cd_surface_u`, `cd_spectrum`, `cd_groove`, `cd_coat`, `cd_assemble`,
`cd_glitter` leaving a ~100-line row loop.

**P7 — performance** (§6), **P8 — packings** (§7).

---

## 5. Defects found during the audit

### 5.1 Clip stack corrupts past depth 8 (probe-verified)

`c_clip_push` (`color.c:337-342`) silently *replaces* the innermost rect at
depth 8 instead of rejecting. 9 balanced push/pops leave `depth_after=0`; 12/12
also 0. Twin implementation at `canvas.c:176-178`. Benign only because nothing
calls it — undefined the moment `clip.c` owns it. Fix as part of P4.

### 5.2 `work` is half-undefined and nothing says so

`c_quantize_frame` walks all 57,600 px (`color.c:886-899`) but `c_plot:182` and
`c_clear:260` never write outside the round aperture. Probe: **12,377 of 57,600
`fb` bytes (21.5%) are undefined** unless the caller pre-zeroes `work`, and
`c_clear` does not establish that. Today's goldens pass only because
`tests/scenes_color.c:165` happens to zero the buffer.

Enforce, don't document: either `c_clear` fills the whole box, or
`c_quantize_frame` writes 0 outside the aperture. Either choice re-baselines the
aperture-outside goldens — do it in P0.

### 5.3 `long` as an overflow guard is undefined behaviour, not a guard

`color.c:362` and `rect.c:15-16` use `long` to "de-wrap" `x+w`. On ILP32
(wasm32) `long` is 32-bit: probe shows `x=2147483000, w=1024` → LP64 `x1=2147484024`,
ILP32 `x1=-2147483272` (loop skipped) — signed overflow UB, not de-wrapping.
Goldens miss it entirely because coordinates are in-range. Replace with
saturating compares in P4.

### 5.4 The public header states a bus-transfer number as compute fact

`leafos_gfx_color.h:26-28` says "~25 ms"; `DISPLAY.md:188-190` correctly calls it
unverified arithmetic. Measured host frame (render + quantise, 240×240) =
**786 µs**, i.e. 3.2% of 25 ms. The 25 ms is 57,600 B over a 6-bit bus at
2.3 MB/s — a *transfer* budget. Fix the header, keep the doc's hedge.

---

## 6. Performance: measured, and what was done

Host: M1 Pro, clang 17, `-O2`, arm64. **Status: done.**

| target | baseline | after | ratio |
|---|---|---|---|
| clip test per pixel | extern `bl` call | 0 calls (inlined) | — |
| clear | 99.6 µs | 7.2 µs | 13.8× |
| solid 240×240 rect | 284.7 µs | 7.7 µs | 37× |
| gradient 240×70 | 113.8 µs | 2.6 µs | 44× |
| disc r=62 | 66.6 µs | 3.0 µs | 22× |
| quantise d=0 | 132.8 µs | 68.1 µs | 2.0× |
| quantise d=1 | 261.1 µs | 72.6 µs | 3.6× |
| full "home" frame | 786 µs | 90 µs | **8.7×** |

All eleven hashes and every `dirty_lines`/`gfx_ops`/`touched_pixels` triple are
byte-and-value identical to the baseline, so this was a pure speed change.
Quantise is now ~76% of a full frame — the remaining headroom is there, not in
the draw verbs. One variant was measured and rejected: an arithmetic quantise
(`q = v/85; r = v − 85q`) replaced the LUT at 73.5 → 98.3 µs (d=0) and
84.7 → 146.2 µs (d=1).

Baseline (pre-optimisation), for the record:

```
clear               105.0 us   2.32 ns/px
c_rect solid 240x240 258.6 us  5.72 ns/px
c_rect alpha=128      8.11 us   9.02 ns/px
c_rect grad 240x70   104.7 us  6.23 ns/px
c_disc r=62           64.99 us  4.16 ns/px
c_blit 32x32 1bpp      5.16 us  5.04 ns/px
c_text "LeafOS"        0.59 us  2.03 ns/px
c_quantize d=0       120.9 us   2.10 ns/px
c_cd_disc r=62       334.2 us  21.39 ns/px
home frame            786 us   (32% quantise, 46% gradient backdrop)
```

The binder is not painting, it is bookkeeping: `gfxi_clip_test` is an
**unresolved extern call per pixel** (`nm color.o` → `U _gfxi_clip_test`), and
`c_plot:196-219` does an 8-load/4-store dirty-rect union **per pixel**. There is
no solid fast path — `c_paint_at` is re-evaluated inside the row loop.

| win | measured effect | LOC | byte risk |
|---|---|---|---|
| row-specialised solid fill (clip + aperture hoisted per row) | **17.6×** (262.8→15.0 µs) | +40 | keep dirty bookkeeping |
| LUT quantise (Bayer row-hoisted) | **2.95×** (278.9→94.6 µs), hash MATCH | +16 | pin table by unit test |
| hoist dirty-line bit to once per row | **1.38×** (106.5→77.1 µs) | −6 | none |
| inline `gfxi_clip_test` | −1 call/px | +4 | none |
| resolve gradient per row, solid inner loop | kills 4× `c_grad_ch`/px | +10 | re-hash |
| honour `dirty_lines` in `c_quantize_frame` | 5–8× less transfer (`pal_blit` 48/240 rows, `text_color` 29/240) | **6** | needs a persist-across-frames gate |

Reconciliation: `c_grad_ch` has 8 source-level integer divides per gradient pixel,
but clang strength-reduces `/255` and `/239` to multiplies — `color.c`'s object
file contains **zero** divides outside `c_cd_disc`. Do not "optimise divides"
blind; measure.

**Gate recommendation:** no wall-clock assertions in ctest (they flake and get
relaxed). Instead assert **operation counts** — `touched_pixels` and `gfx_ops`
against the analytic pixel count per verb — plus a non-gating `bench-color`
target printing the table above.

---

## 7. Packings, and what "more powerful" should mean

`fb` is RGB222 **wire** format with exactly one writer
(`c_quantize_frame`) and no reader in the library. RGB565 packing is therefore
a *packing*, not a fork: make the packer take `(dst, stride)` instead of `c->fb`,
drop `fb` from `lk_ccanvas`, and `LK_COLOR_FB_BYTES` stops being an identity
macro (~40 LOC). RGBA8888 needs 230,400 B of destination — that is the honest
blocker (`DISPLAY.md:§7` table stops at 115,200).

"More powerful" should mean, concretely: **one painter, more verbs, transfer
proportional to change.**

- delete `ops/` from the library (714 LOC, 0 consumers, 15/16 fictional engines);
- add `c_line`, `c_ring`, `c_rect_outline`, `c_point` (~120 LOC) on the existing
  `c_paint_at` + `c_plot` sampler;
- honour `dirty_lines` on flush (6 LOC, 5–8× transfer);
- move `fb` out of the canvas struct so RGB565 is a packing (§7.1).

**Out of scope for v0.2, and DISPLAY.md should say so:** transforms (3×3 Q16.16,
~250 LOC, rewrites every inner loop), blend modes beyond source-over, scaled or
alpha sprites (narrow to unscaled + alpha: ~150 LOC), polygon/triangle
(undocumented in DISPLAY.md — add both to the doc or drop both from `ops.json`).

**Cheap and worth taking:** radial gradient (~60 LOC, one `isqrt` or distance
LUT; the UI is disc-heavy).

---

## 8. Decisions (settled by owner delegation)

**8.1 `c_cd_disc` — the 438-line CD plate: EXTRACT, do not delete.** It survives
as `cd_plate.c` + `cd_spectrum.c`, behind a paint/plot hook, and it gains a
golden plus a real perturbation negative control in P0. Deleting a shipped visual
identity to save LOC contradicts the goal of conserving features; extracting it
buys the same reduction in `color.c` without losing the widget.

**8.2 `ops/`: delete `ops_codec.c` + `ops_codec.h` (897 LOC), keep the spec.**
`ops.json` and `ops/generated/**` (80 KB total: `OPS.md`, `ops_table.inc`,
`ops_host.mjs`, `ops_sketch.h`, `ops_abi.h`) stay in the tree as the wire spec
for the emulator mirror. The codec is compiled by nothing, tested by nothing, and
implements 15 engine symbols that do not exist — it is liability, not capability.

**8.3 Rename `leafos_*` → `gyrfalcon_*`: done in the same pass as the cut.**
Both transformations touch the same files and are gated by the same byte-identical
goldens, so splitting them would mean two tree-wide passes. Consumer-visible
breaks to absorb: target `leafos_gfx` → `gyrfalcon`, `libleafos_gfx.a` →
`libgyrfalcon.a`, headers `leafos_gfx*.h` → `gyrfalcon*.h`, `-DLEAFOS_GFX_WASM`
→ `-DGYRFALCON_WASM`, `leafos_gfx_wasm` → `gyrfalcon_wasm`, ctest
`golden-frames*` → `colour-goldens`.

**8.4 The gate: C-only, single source of truth.** `test_color.c` was already the
real gate (all five hashes in C); the Node harness only ever matched mono `SCENE`
lines, never `CSCENE`, so colour had no Node-level gate at all. With mono gone,
`../tests/gyrfalcon.test.mjs` + `gyrfalcon-golden.json` retire and ctest in
`gyrfalcon/tests/` is the one gate.

**8.5 `fb` → packer: deferred to P8.** Clean win, not on the critical path to a
good state.

**8.6 wasm: the colour path is already wasm-clean** (six TUs compile with
`--target=wasm32 -nostdlib -ffreestanding -fno-builtin -fvisibility=hidden
-mbulk-memory -Wall -Wextra -Werror` → rc=0; the link produces a 237-byte module
with **zero imports**). Deleting mono does not kill the browser build. The one
defect — under `LEAFOS_GFX_WASM=ON` the STATIC target still builds and emits an
empty archive (`ranlib: the table of contents is empty`) — is fixed in the cut
by building only the OBJECT library in that configuration.

**Execution order.** P0 (gates + helper port + `work` invariant) → cut + rename →
split `color.c` into 9 TUs → power-ups (`c_line`, `c_ring`, `c_rect_outline`,
`c_point`, pattern paint) → performance (§6) → packings (§7).

---

## 9. LOC ledger (projection, from the teardown — not yet measured)

| item | lines |
|---|---|
| today: `src/` 1,618 + `include/` 334 + `ops/` 897 | **2,849** |
| mono delete (`canvas rect line disc ring bitmap paint text`) | −481 |
| `leafos_gfx.h` → types-only common header | −92 |
| `ops/` out of the library | −897 |
| `color.c` + `color_dither.c` (945) → 9 TUs | −479 |
| **survivor core** | **718** |
| new verbs: line, ring, outline, point, pattern, bit helper | +120 |
| **colour engine, CD plate extracted** | **~1,276 (−55%)** |
| **colour engine, CD plate deleted (§8.1b)** | **~838 (−71%)** |

**Actual (after execution):** `src/` **1,907** lines across 17 files, `include/`
66 + 286 + 59. The core landed at the projected size (~1,591 after the cut, split
and verbs); the +314 is the performance step (§6), not scope. Nothing exceeds
399 lines (`ccanvas.c`, which now holds the plot core *and* the row-span fast
paths — the one file worth a further split if it grows). Against the 2,849 the
tree started with, the library is **−33%** with four more verbs and 8.7× the
frame rate.

Tests: `test_main.c` 108 + `scenes.c` 121 + `scenes.h` 30 = 259 lines of mono
harness retire; `test_color.c` 188 + `scenes_color.c` 186 survive and grow by the
P0 gates. `tools/kin-emu/dump.c` 279 has two 49-line-identical PNG writers
(`dump.c:65-153` vs `161-248`) — one survives.
