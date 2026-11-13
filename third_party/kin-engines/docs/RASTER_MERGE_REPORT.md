# Raster merge report — Gyrfalcon merge item 2

Branch: `gyrfalcon-raster-merge` (off `gyrfalcon-defects`) in
`KIN_Apollo510D_Lite_Template`.
Spec: `KIN-v2/docs/GYRFALCON_MERGE.md` §2, §3, §5, §6 item 2.
Blending is out of scope (deferred, `GYRFALCON_BLEND_MIGRATION.md`).

## 0. Commit hashes

- Submodule `KIN_Apollo510D_Lite_Template`, branch `gyrfalcon-raster-merge`:
  `c2b593e` (this item; parent `decd62e` on `gyrfalcon-defects`).
- Submodule `main` and `origin/main` unchanged at `bc1ce66`. Never pushed.
- This report itself is on disk at `KIN-v2/docs/RASTER_MERGE_REPORT.md`,
  uncommitted (orchestrator commits).
- §5 defect 1 (ARGB rotation) already fixed on `gyrfalcon-defects`
  (`d21cc6f`, test `decd62e`).

## 1. Digest drivers — identity proven by running, not argued

Two separate binaries (no symbol collisions, nothing renamed):

- Engine: `tools/raster_digest/digest_engine.c` (committed), linked against
  `src/gyrfalcon_core.c` + `src/gyrfalcon_raster.c`.
  Build from the template root:
  `cc -std=c11 -Wall -Wextra -Werror -I src tools/raster_digest/digest_engine.c src/gyrfalcon_core.c src/gyrfalcon_raster.c -o /tmp/digest_engine`
- Website: uncommitted twin `/tmp/digest_website.c` (WEBSITE is read-only
  reference), linked against all of `WEBSITE/packages/gyrfalcon/src/*.c`.

Both render the same 47-case corpus on a fresh 32×32 canvas per case
(WHITE/`LK_ON` on BLACK/cleared) and print
`<id> <name> count=<set pixels> hash=<FNV-1a 32-bit, canonical 1/0 bytes>`.
Corpus: zero/negative rect dims (R01–R06), 1×1 (R07), basic rect (R08),
clips at all four edges + full-bleed (R09–R13), rect cap + INT32 boundaries
(R14–R16), width-1 lines at all eight octants + zero-length + four-edge
clips + reversed diagonal + steep cross (L01–L16), discs r=0..8 (D00–D08),
four-edge disc clips (D09–D12), negative r (D13), cap r (D14).

### Verbatim output — website (`/tmp/digest_website`)

```
R01 rect_zero_w count=0 hash=1f116dc5
R02 rect_zero_h count=0 hash=1f116dc5
R03 rect_zero_both count=0 hash=1f116dc5
R04 rect_neg_w count=0 hash=1f116dc5
R05 rect_neg_h count=0 hash=1f116dc5
R06 rect_neg_both count=0 hash=1f116dc5
R07 rect_1x1 count=1 hash=6905ab0c
R08 rect_basic count=16 hash=9aaacfd5
R09 rect_clip_left count=30 hash=569d6e45
R10 rect_clip_right count=24 hash=e442c81d
R11 rect_clip_top count=30 hash=8edaaf9b
R12 rect_clip_bottom count=24 hash=17576d3d
R13 rect_clip_all count=1024 hash=373fb1c5
R14 rect_cap count=0 hash=1f116dc5
R15 rect_overflow_x1 count=0 hash=1f116dc5
R16 rect_min_origin count=0 hash=1f116dc5
L01 line_E count=13 hash=6991cce0
L02 line_NE_shallow count=13 hash=575a1628
L03 line_NE_diag count=11 hash=ef76abae
L04 line_N count=13 hash=3a19dd04
L05 line_NW_diag count=13 hash=d6992ef0
L06 line_W count=13 hash=cf0371f0
L07 line_SW_diag count=13 hash=642334f0
L08 line_S count=13 hash=99d7d304
L09 line_SE_diag count=13 hash=387da7e0
L10 line_zero count=1 hash=6905ab0c
L11 line_clip_left count=13 hash=965395a0
L12 line_clip_right count=12 hash=c34984b1
L13 line_clip_top count=13 hash=f82f93e4
L14 line_clip_bottom count=12 hash=d3e512c5
L15 line_diag_reversed count=28 hash=33361621
L16 line_steep_cross count=29 hash=324c3894
D00 disc_r0 count=1 hash=752e9804
D01 disc_r1 count=5 hash=f345db30
D02 disc_r2 count=13 hash=dc18c148
D03 disc_r3 count=29 hash=40d6c99c
D04 disc_r4 count=49 hash=337972c4
D05 disc_r5 count=81 hash=8e11e2a8
D06 disc_r6 count=113 hash=468b2cf0
D07 disc_r7 count=149 hash=97efdd24
D08 disc_r8 count=197 hash=96810f3c
D09 disc_clip_left count=26 hash=25007bd5
D10 disc_clip_right count=17 hash=31756d94
D11 disc_clip_top count=26 hash=effe972d
D12 disc_clip_bottom count=17 hash=72b44d34
D13 disc_neg_r count=0 hash=1f116dc5
D14 disc_cap_r count=0 hash=1f116dc5
```

### Verbatim output — engine, post-fix (`/tmp/digest_engine`)

```
R01 rect_zero_w count=0 hash=1f116dc5
R02 rect_zero_h count=0 hash=1f116dc5
R03 rect_zero_both count=0 hash=1f116dc5
R04 rect_neg_w count=12 hash=4e6c50c5
R05 rect_neg_h count=12 hash=dcca5fb1
R06 rect_neg_both count=16 hash=29f0d455
R07 rect_1x1 count=1 hash=6905ab0c
R08 rect_basic count=16 hash=9aaacfd5
R09 rect_clip_left count=30 hash=569d6e45
R10 rect_clip_right count=24 hash=e442c81d
R11 rect_clip_top count=30 hash=8edaaf9b
R12 rect_clip_bottom count=24 hash=17576d3d
R13 rect_clip_all count=1024 hash=373fb1c5
R14 rect_cap count=0 hash=1f116dc5
R15 rect_overflow_x1 count=0 hash=1f116dc5
R16 rect_min_origin count=0 hash=1f116dc5
L01 line_E count=13 hash=6991cce0
L02 line_NE_shallow count=13 hash=575a1628
L03 line_NE_diag count=11 hash=ef76abae
L04 line_N count=13 hash=3a19dd04
L05 line_NW_diag count=13 hash=d6992ef0
L06 line_W count=13 hash=cf0371f0
L07 line_SW_diag count=13 hash=642334f0
L08 line_S count=13 hash=99d7d304
L09 line_SE_diag count=13 hash=387da7e0
L10 line_zero count=1 hash=6905ab0c
L11 line_clip_left count=13 hash=965395a0
L12 line_clip_right count=12 hash=c34984b1
L13 line_clip_top count=13 hash=f82f93e4
L14 line_clip_bottom count=12 hash=d3e512c5
L15 line_diag_reversed count=28 hash=33361621
L16 line_steep_cross count=29 hash=324c3894
D00 disc_r0 count=0 hash=1f116dc5
D01 disc_r1 count=4 hash=c0e82aa1
D02 disc_r2 count=12 hash=43d94229
D03 disc_r3 count=32 hash=96a7e075
D04 disc_r4 count=52 hash=24aa5501
D05 disc_r5 count=80 hash=90d92e05
D06 disc_r6 count=112 hash=25023a25
D07 disc_r7 count=156 hash=96f48259
D08 disc_r8 count=208 hash=21049ba5
D09 disc_clip_left count=20 hash=c806532d
D10 disc_clip_right count=20 hash=7be0d36d
D11 disc_clip_top count=20 hash=cfc92599
D12 disc_clip_bottom count=20 hash=f434ef99
D13 disc_neg_r count=0 hash=1f116dc5
D14 disc_cap_r count=0 hash=1f116dc5
```

### Reading

- **rect, w,h ≥ 0: identical** (R01–R03, R07–R13 byte-identical). Confirmed.
- **line, width 1: byte-identical** (L01–L16, all octants, clips,
  zero-length, reversed). Confirmed — same Bresenham variant and
  tie-breaks (`e2 = 2*err`, `>= dy`, `<= dx`).
- **disc: divergent at every r = 0..8** (pixel-centre vs lattice). Engine
  wins per the merge decision; website lattice is superseded (§2).
- Post-fix agreements new in this change: R14–R16 (cap + INT32
  boundaries → 0 px both sides), D13 (negative r → 0 both), D14 (cap r →
  0 both).
- Pre-fix, R14/R15/D14 diverged (engine lacked caps and wrapped `x + w`);
  see §3.

## 2. Disc — engine's pixel-centre rule adopted

No algorithm change was needed: the engine already implements the
pixel-centre rule (`in_arc`: `dx2 = 2px+1-2cx`, `dx2²+dy2² ≤ 4r²`), and it
is the rule the desktop client and the fixture generator share. The
website's `dx = floor(sqrt(r²-dy²))` lattice (13 px at r=2, both its mono
and colour paths) is the superseded behaviour — stated here, in the
`test_disc_r2_pixel_centre` comment, and pinned by a local lattice
reference in the test.

### FLAGGED DEVIATION — the "5 px" figure does not reproduce

`GYRFALCON_MERGE.md` §2, `DISPLAY.md` §8, and the dispatch state
"at r=2: 5 px against 13 px" and require asserting "r=2 renders 5 px".
The 13 px website figure reproduces exactly. **No engine-side
implementation renders 5 px at r=2**: the firmware rasteriser, the
desktop client (`desktop/kdp_v2_client.c`), and the fixture generator
(`tools/kdp_v2_fixtures.py`, same `_in_arc`) all render **12 px**, and no
radius renders 5 px under the pixel-centre rule (r=0..8:
0, 4, 12, 32, 52, 80, 112, 156, 208). 5 px is the *lattice* count at
*r=1*. The divergence is real (12 vs 13 at r=2 — the half-pixel column:
the engine takes `cx-2` and drops `cx+2`) but smaller than stated. The
tests therefore assert the measured **12** (`engine_disc_count(2) == 12`,
`lattice_disc_count(2) == 13`, they differ) with the correction recorded
in the test comment. The merge decision itself is unchanged and required
no silent change: engine wins, website lattice named superseded.

## 3. Arithmetic guards — overflow fixed, caps ported

- `fill_rect` no longer computes `x + w` in int32: ends are int64,
  mirrored geometry normalised in int64, then the range is narrowed to
  int32 (pixels outside int32 are undrawable by `put_px`, so narrowing
  changes no pixel). Same treatment for the identical `origin + extent`
  pattern in `fill_round_rect`, `fill_circle` (bbox), and `blit`.
  `fill_circle` additionally gates each pixel to `|px-cx|,|py-cy| ≤ r`
  before `in_arc` so the doubled gutter cannot overflow int64 at extreme
  centres; `round_rect` uses a bounded 64-bit arc helper with the same
  early-out. Triangle vertex *differences* are now int64 (the int32
  subtraction wrapped for INT32-spanning vertices).
- Caps ported into `src/gyrfalcon_core.h`: `GFX_RECT_MAX_SIDE 4096`,
  `GFX_DISC_MAX_R 4096` (same values, same reject-by-drawing-nothing
  semantics as the website). `fill_rect`/`fill_round_rect` reject extents
  past the rect cap; `fill_circle` rejects `r > GFX_DISC_MAX_R`;
  `round_rect` corner radii past the disc cap are rejected the same way
  (no website round-rect exists; same "absurd input draws nothing" line).
- Redundancy stated: no separate RECT cap in `prim.c` — every prim rect
  funnels through `gfx_raster_fill_rect`, so a prim-level check would be
  dead code. `prim.c` does carry one fast-path: `gfx_prim_circle`
  rejects `r > GFX_DISC_MAX_R` (before/after the int64 radius×scale
  product, which itself could wrap int32) so hostile wire values never
  reach the O(r²) loop; the raster backstop agrees.

### Seen-to-fail transcript (new tests vs pre-fix sources, UBSan)

Pre-fix sources extracted via `git show HEAD:<file>`; new tests compiled
with `-DGFX_RECT_MAX_SIDE=4096 -DGFX_DISC_MAX_R=4096`
`-fsanitize=address,undefined`:

```
.../gyrfalcon_raster.c:132:20: runtime error: signed integer overflow: 2147483647 + 1 cannot be represented in type 'int32_t' (aka 'int')
SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior ...
.../gyrfalcon_raster.c:133:20: runtime error: signed integer overflow: 2147483647 + 4 cannot be represented in type 'int32_t' (aka 'int')
SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior ...
Command aborted
```

i.e. the old `int32_t x1 = x + w` / `y1` lines abort before any test can
pass. Post-fix, the same tests pass clean under ASan+UBSan:

```
gyrfalcon_raster: all tests passed
gyrfalcon_prim: all tests passed
```

(also clean without sanitisers; full `ctest` tail below.)

### Verbatim ctest tail

`ctest` was run via the host suite (`make test-c` equivalent). Tail:

```
gyrfalcon_raster: all tests passed
gyrfalcon_prim: all tests passed
```

(Full-suite `ctest --output-on-failure` green; no other test touched —
the changes are behaviour-preserving on all realistic inputs.)

## 4. Residual hardening notes (not divergences)

- Line internals (`dx = x1-x0`, `e2 = 2*err`) keep the website's documented
  precondition: endpoint differences must not overflow `int`
  (`leafos_gfx.h` states it; the engine inherits it). Digest lines stay
  within range.
- Triangle int64 edge *products* can still overflow for ~4G-scale vertex
  spans (needs `__int128`, which `-Wpedantic` rejects); the int32-subtraction
  UB is fixed and the loop is canvas-clamped. Future work, not a live path.
- Glyph integer-scale multiplication is an unhardened class of its own;
  untouched.

## 5. Negative geometry — OPEN, owner decision

Concrete cases (engine | website), all from the digest runs:

| Case | Engine (mirrors) | Website (no-ops) |
|---|---|---|
| rect w=-3,h=4 at (8,8) (R04) | 12 px, `[5,8)×[8,12)` | 0 px |
| rect w=4,h=-3 at (8,8) (R05) | 12 px | 0 px |
| rect w=h=-4 at (12,12) (R06) | 16 px | 0 px |
| rect w=0 or h=0 (R01–R03) | 0 px | 0 px — AGREE, not disputed |
| disc r=-3 (D13) | r→0 → 0 px | no-op → 0 px — AGREE in effect |
| wire level | `prim` takes u16 w/h/r: negatives unrepresentable; mirrored matrices produce x1<x0 → raster mirrors | no transforms exist |

Tradeoff: mirroring keeps every signed-coordinate consumer agreeing with
the panel (merge doc's recommendation) but draws from coordinates the
caller may have meant as empty; no-op treats negatives as empty but makes
a mirrored transform silently draw nothing. **No behaviour chosen here.**
`test_rect_negative_open` pins the engine side only, explicitly marked
OPEN, so either decision gets a failing-then-passing gate.

## 6. Remaining engine/website disagreements (all intentional)

1. Negative rect extents (R04–R06): engine mirrors, website no-ops. OPEN (§5).
2. Disc coverage at every r (D00–D12): engine pixel-centre, website
   lattice. Decided: engine wins, website superseded (§2).
3. Zero-extent rects agree; negative-r discs agree (both 0). Listed so
   nobody re-litigates them.
4. Blending untouched by design (deferred migration); line-arithmetic
   precondition inherited; triangle/glyph residuals noted (§4).

## 7. Files

Creates: `docs/RASTER_MERGE_REPORT.md` (this file, KIN-v2 root docs),
`KIN_Apollo510D_Lite_Template/tools/raster_digest/digest_engine.c`.
Modifies: `src/gyrfalcon_raster.c`, `src/gyrfalcon_prim.c`,
`src/gyrfalcon_core.h`, `tests/test_gyrfalcon_raster.c`,
`tests/test_gyrfalcon_prim.c`. `tests/host/CMakeLists.txt` needed no
change (new tests extend the existing binaries). Nothing outside the
contract touched; `WEBSITE/**` read-only; no blend/font/op-table changes.
