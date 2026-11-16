/* radial.c — the polar OS skeleton: four bands, n sectors, one wheel.
 *
 * Contract: docs/RADIAL_OS.md (bands §3, navigation §4, ownership §5, budget
 * §6, gates §8). This file implements §3 and the HOME wiring: it paints the
 * hub, the item ring and the bezel for `n` items, puts each sector's label on
 * its bisector, moves the model from the wheel/scroll grid, and exposes the
 * index-mode input the staged path drives.
 *
 * ── TILING: why this file does not use c_arc for a pie sector ──────────────
 *
 * RADIAL_OS.md §2 says "the renderer's only curved verb is c_arc with t == r
 * for a filled pie sector". That sentence does not survive §8's own gate, and
 * the measurement is in gyrfalcon's prims_ring.c:
 *
 *   1. c_arc samples SPOKES at `LK_TURN/(8r)` (78 BAM at r = 104) and walks
 *      `t` pixels inward per spoke. At r = 104 the outer samples are 0.79 px
 *      apart — but at rr = 20 they are 0.15 px apart and at rr = 3 they are
 *      0.02 px apart, so ~40 consecutive spokes land on THE SAME pixel near the
 *      centre. At alpha < 255 that pixel is composited 40 times.
 *   2. c_arc always emits the far endpoint (`base + span`) so a sweep "lands
 *      exactly on ang1". n sectors of LK_TURN/n means sector k's far endpoint
 *      IS sector k+1's start spoke: shared boundary pixels are painted twice
 *      even at the rim, and the wrap sector 0/n-1 does it at angle 0.
 *
 * Both are correct for an ARC OUTLINE (a stroke wants to be continuous) and
 * both are fatal for a pie fill under §8's "every pixel painted exactly once at
 * alpha 255, none twice". So the fill here is a scanline with an exact integer
 * angular ownership test — one `c_point` per pixel, never two:
 *
 *   boundary k (k = 1..n-1) is the ray at angle `edge + k*spacing`;
 *   rel(a) <= rel(b)  <=>  cross(a, b) > 0 is FALSE, i.e.
 *      cross(p, b) = px*by - py*bx  ( >0 => p is BEFORE b going round )
 *   owner(p) = number of boundaries with rel(boundary) <= rel(p)
 *
 * which is a partition of the item band for ANY n: each pixel has one owner, no
 * pixel is skipped, and the boundary rays themselves belong to the sector that
 * STARTS there (the half-open rule; the collinear test uses the dot product so
 * the opposite ray, 180 degrees away, is NOT counted as equal). The last
 * sector absorbs the truncation remainder, so the n spans add up to exactly
 * LK_TURN and the sectors are LK_TURN/n wide to within one BAM.
 *
 * The boundary vectors come from `radial_sincos_lerp` — lk_bam_sincos
 * interpolated between its two neighbouring table entries, the same treatment
 * prims_ring.c documents. The raw table quantises to 256 BAM = 1.40625 degrees,
 * and at r = 104 that is 2.5 px of boundary error: with raw samples the pies at
 * n = 12/16 are visibly uneven (sector widths would vary by +-0.7 degrees
 * against a 22.5 degree sector, i.e. +-3%). Both the fill AND
 * lk_radial_sector_at walk the same helper, so the query cannot disagree with
 * the picture.
 *
 * ── Selection ─────────────────────────────────────────────────────────────
 *
 * `sel` and `phi` are the model's (nt_polar_i_t) — there is no copy in
 * lk_radial_t. A detent pushes ONE `spacing` through nt_polar_i_push, so the
 * selection moves exactly one item at any n and any speed. The SECTORS ARE
 * FIXED in panel space: `phi` is the model's selection coordinate, not a
 * screen rotation (docs/INTERACTION.md §2). The selected sector's highlight,
 * the hub label and the extended bezel tick move; the picture does not.
 *
 * Integer only: no float, no heap, no RNG, no libm, no file-scope mutable
 * state. Two contexts in one process share nothing.
 */
#include "radial.h"

#include <stddef.h>

#include "kestrel/kestrel.h"
#include "views.h"
#include "leafos_image.h" /* lk_image_at: the snapshot's RGB444 expansion, defined
                             once (each texel is 4 bits per channel; the dither
                             is decided at the destination pixel, below) */
#include "leafos_math.h" /* lk_clamp, lk_q16_mul: the kit, not a local copy */
#include "nautilus/nt_polar_i.h"

/* The pin's domain is this file's domain: a nautilus change that widens or
 * narrows NT_POLAR_I_COUNT_MAX must be a build error here, not a silent
 * re-scope of the ring (the model clamps at 16 and would fold 17 items into a
 * 16-item window). */
_Static_assert(NT_POLAR_I_COUNT_MAX == LK_RADIAL_ITEM_MAX,
               "LK_RADIAL_ITEM_MAX must match nautilus NT_POLAR_I_COUNT_MAX");
_Static_assert(sizeof(nt_polar_i_t) ==
                   (size_t)LK_POLAR_CTX_WORDS * sizeof(int32_t),
               "LK_POLAR_CTX_WORDS no longer matches sizeof(nt_polar_i_t)");
_Static_assert(_Alignof(nt_polar_i_t) <= _Alignof(int32_t),
               "nt_polar_i_t needs stronger alignment than its word storage");

/* ── The model overlay (same pattern as src/wheel.c and src/tick.c) ────────
 *
 * The context is held as int32_t words so radial.h compiles without the
 * nautilus include path; the _Static_asserts above are the tripwire that turns
 * a layout change into a build error. CMakeLists compiles THIS file with
 * -fno-strict-aliasing so the pun is not an optimisation gamble. */
static nt_polar_i_t *model(lk_radial_t *r) {
  return (nt_polar_i_t *)(void *)r->polar;
}

static const nt_polar_i_t *model_c(const lk_radial_t *r) {
  return (const nt_polar_i_t *)(const void *)r->polar;
}

/* ── Trigonometry: the authority, interpolated ────────────────────────────
 *
 * lk_bam_sincos (gyrfalcon) is the ONE table; this is not a second one, it is
 * that table read at sub-entry resolution. Both corners of the lerp come from
 * lk_bam_sincos, so nothing is re-derived and the engine keeps a single
 * trigonometric source (RADIAL_OS.md §1). Q16.16 in, Q16.16 out; `>> 8` because
 * the fraction is 8 bits of the 256-entry index. */
static void radial_sincos_lerp(int32_t ang, int32_t *sin_q16, int32_t *cos_q16) {
  int a = (int)(ang % (int32_t)LK_TURN);
  int base, frac;
  int32_t s0, c0, s1, c1;
  if (a < 0)
    a += (int)LK_TURN;
  base = a & ~0xFF;
  frac = a & 0xFF;
  lk_bam_sincos(base, &s0, &c0);
  lk_bam_sincos(base + 0x100, &s1, &c1); /* wraps to entry 0 */
  *sin_q16 = (int32_t)((int64_t)s0 + (((int64_t)(s1 - s0) * frac) >> 8));
  *cos_q16 = (int32_t)((int64_t)c0 + (((int64_t)(c1 - c0) * frac) >> 8));
}

void lk_radial_sincos_q16(int32_t ang, int32_t *sin_q16, int32_t *cos_q16) {
  radial_sincos_lerp(ang, sin_q16, cos_q16);
}

/* One polar point at radius `rad`, Q16.16 trig, rounded to the nearest pixel
 * (lk_q16_mul's half-toward-+infinity rule, the convention c_arc uses so a
 * radius-r sample lands on the pixel c_disc's lattice calls radius r). */
static void polar_point(int cx, int cy, int rad, int32_t sin_q16,
                        int32_t cos_q16, int *px, int *py) {
  *px = cx + (int)lk_q16_mul(rad, cos_q16);
  *py = cy + (int)lk_q16_mul(rad, sin_q16);
}

/* Rotate a local (lx, ly) offset by an angle and add it to an anchor: the same
 * forward transform the text sampler documents (§2.5 step 3), in int64 because
 * the anchor is a panel coordinate. */
static void place_from(int ax, int ay, int lx, int ly, int32_t sin_q16,
                       int32_t cos_q16, int *px, int *py) {
  *px = ax + (int)(((int64_t)lx * cos_q16 - (int64_t)ly * sin_q16) >> 16);
  *py = ay + (int)(((int64_t)lx * sin_q16 + (int64_t)ly * cos_q16) >> 16);
}

/* ── The grid ──────────────────────────────────────────────────────────── */

void lk_radial_set_count(lk_radial_t *r, int count) {
  int n = count;
  if (r == 0)
    return;
  n = lk_clamp(n, LK_RADIAL_ITEM_MIN, LK_RADIAL_ITEM_MAX);
  /* ONE place configures the grid. `LK_TURN / n` truncates (21845 for n = 3),
   * which is exactly why the fill's last sector takes the remainder instead of
   * assuming n * spacing == LK_TURN. */
  nt_polar_i_init(model(r), n, (int32_t)((int32_t)LK_TURN / (int32_t)n));
}

void lk_radial_init(lk_radial_t *r, int count) {
  int i;
  if (r == 0)
    return;
  for (i = 0; i < LK_POLAR_CTX_WORDS; i++)
    r->polar[i] = 0;
  r->labels = 0;
  r->nlabels = 0;
  r->em_px = (int16_t)LK_RADIAL_EM_DEFAULT;
  r->label_mode = (uint8_t)LK_RADIAL_LABEL_TANGENT;
  r->armed = 1u;
  r->index_glyph = (int16_t)-1;
  /* The label shadow starts OFF for a CALLER-OWNED context too: this struct is
   * embedded in lk_core (zeroed by lk_init) but the gates and the radial wasm
   * bridge also own one on the stack, and an uninitialised shadow record there
   * would be a shadow nobody armed — a look that depends on stack garbage is
   * the opposite of deterministic (AGENTS.md §2). */
  r->shadow = (lk_text_shadow_t)LK_TEXT_SHADOW_NONE;
  lk_radial_set_count(r, count);
}

int lk_radial_count(const lk_radial_t *r) {
  if (r == 0)
    return 0;
  return (int)model_c(r)->count;
}

int32_t lk_radial_spacing(const lk_radial_t *r) {
  if (r == 0)
    return 0;
  return model_c(r)->spacing_bam;
}

int lk_radial_selection(const lk_radial_t *r) {
  if (r == 0)
    return -1;
  return (int)model_c(r)->sel;
}

void lk_radial_labels(lk_radial_t *r, const char *const *labels, int n) {
  if (r == 0)
    return;
  if (labels == 0 || n <= 0) {
    r->labels = 0;
    r->nlabels = 0;
    return;
  }
  r->labels = labels;
  r->nlabels = n > LK_RADIAL_ITEM_MAX ? LK_RADIAL_ITEM_MAX : n;
}

void lk_radial_em(lk_radial_t *r, int em_px) {
  if (r == 0)
    return;
  em_px = lk_clamp(em_px, 1, LK_TEXT_EM_PX_MAX);
  r->em_px = (int16_t)em_px;
}

void lk_radial_label_mode(lk_radial_t *r, int mode) {
  if (r == 0)
    return;
  r->label_mode = mode == (int)LK_RADIAL_LABEL_RADIAL
                      ? (uint8_t)LK_RADIAL_LABEL_RADIAL
                      : (uint8_t)LK_RADIAL_LABEL_TANGENT;
}

void lk_radial_arm(lk_radial_t *r, int on) {
  if (r == 0)
    return;
  r->armed = on != 0 ? (uint8_t)1u : (uint8_t)0u;
}

/* ── Index mode: an explicit input (see radial.h) ───────────────────────── */

void lk_radial_set_index_mode(lk_radial_t *r, int glyph_or_index) {
  if (r == 0)
    return;
  r->index_glyph = glyph_or_index < 0 ? (int16_t)-1 : (int16_t)glyph_or_index;
}

int lk_radial_index_mode(const lk_radial_t *r) {
  if (r == 0)
    return -1;
  return (int)r->index_glyph;
}

/* ── Input: one detent, one item ────────────────────────────────────────── */

int lk_radial_turn(lk_radial_t *r, int32_t detents) {
  nt_polar_i_t *m;
  int32_t i;
  if (r == 0)
    return -1;
  m = model(r);
  /* One PUSH per detent, signed, in the model's own grid unit. Pushing the
   * SIGNED count in one call would be the same number (the wrap is a
   * homomorphism mod count*spacing), and doing it one at a time is what makes
   * "a detent is a step in the grid" visible in the code. `spacing` is at least
   * LK_TURN/16 = 4096 BAM, far from zero, so the loop always moves. */
  if (detents > 0) {
    for (i = 0; i < detents; i++)
      nt_polar_i_push(m, m->spacing_bam);
  } else if (detents < 0) {
    for (i = 0; i > detents; i--)
      nt_polar_i_push(m, -m->spacing_bam);
  }
  return (int)m->sel;
}

/* The standalone grid path (tools, gates): push GRID STEPS, not items. nt_polar_i_push_steps
 * converts the shared 96-grid to BAM16 (`steps * 65536 / 96`), so the grid
 * moves the selection and the nearest-item reselect fires when the command
 * angle crosses a sector midpoint. The sectors stay put; the highlight moves.
 *
 * THE SIGN, and why it is negated here: a positive `steps` is a CLOCKWISE
 * finger sample (`src/wheel.c` odometer grows clockwise), and sectors are
 * painted at `edge + k * spacing` with the index advancing clockwise
 * (`lk_radial_fill_sectors`). A clockwise finger must therefore reach a
 * HIGHER index. The model's `phi` runs the other way — item i sits at
 * `(i - 1) * spacing + phi`, so ADDING to phi brings a LOWER index into the
 * fixed reading slot (the same reason `lk_radial_select` pushes
 * `(sel - index) * spacing`). Pushing `-steps` makes the wheel path and the
 * geometry path agree: turning clockwise and dragging clockwise both select
 * the sector the finger moved toward. */
int lk_radial_turn_steps(lk_radial_t *r, int32_t steps) {
  nt_polar_i_t *m;
  if (r == 0)
    return -1;
  m = model(r);
  nt_polar_i_push_steps(m, -steps);
  return (int)m->sel;
}

/* One damp step toward an explicit target. The caller owns WHEN (the
 * finger-recency window / park policy), exactly as the model documents. */
int lk_radial_tick_to(lk_radial_t *r, int32_t target_bam) {
  if (r == 0)
    return 1;
  return nt_polar_i_tick(model(r), target_bam);
}

/* ── ABSOLUTE selection: the ring is a slider, not a cursor ──────────────
 *
 * The owner's 2026-10-31 directive: a tap on the annulus selects the sector
 * UNDER THE FINGER. The sectors are fixed in panel space (lk_radial_angle),
 * so "the sector under the finger" is an ABSOLUTE grid coordinate and the
 * model's command angle is not the caller's to accumulate. This entry point
 * is therefore a deliberate SET: it moves `phi` by the signed grid distance
 * between the current selection and `index` — one push of
 * `(sel - index) * spacing` through nt_polar_i_push, which is the model's own
 * unit and its own reselect — and returns what the model selected.
 *
 * WHY A PUSH AND NOT A PHI WRITE. `sel` is the model's, derived from its
 * command angle; writing the selection directly would be a second selection
 * implementation (the exact thing radial.h forbids for the wheel path). The
 * push is one call, the distance is at most n-1 sectors (16 * 21845 BAM, far
 * under nt_polar_i_push's documented bound), and the result is the nearest
 * item to the new command angle — which is `index` because the step is a
 * whole sector.
 *
 * Returns the selected index (0..n-1), or -1 for a NULL context. An index
 * outside 0..n-1 is a REFUSAL, not a clamp: the ring has no such sector, and
 * silently selecting a neighbour would make an off-by-one in a host's angle
 * mapping look like a working gesture. It returns the CURRENT selection and
 * moves nothing. */
int lk_radial_select(lk_radial_t *r, int index) {
  nt_polar_i_t *m;
  int32_t delta;
  if (r == 0)
    return -1;
  m = model(r);
  if (index < 0 || index >= (int)m->count)
    return (int)m->sel;
  delta = m->sel - (int32_t)index;
  if (delta != 0) {
    /* THE SIGN. `sel` is the item nearest the reading slot, and item i's
     * offset is `(i - 1) * spacing + phi` (nt_polar_i), so ADDING to phi
     * moves the selection toward LOWER indices: the push that lands on
     * `index` is `(sel - index) * spacing`, not `(index - sel) * spacing`.
     * A whole sector per item is the same grid unit lk_radial_turn pushes, so
     * "select item i" and "turn until item i" cannot disagree. |delta| <=
     * n-1, and 16 * 21845 BAM is far under nt_polar_i_push's documented
     * bound, so one call is exact for every count. */
    nt_polar_i_push(m, delta * m->spacing_bam);
  }
  return (int)m->sel;
}

/* The core-facing input (kestrel era): no screen owns a nautilus polar ring
 * any more — HOME's ring is kestrel's table (input.c resolves through
 * kestrel_resolve) and BROWSE is a cursor grid — so there is no core context
 * to push steps into. Kept as the documented refusal (-1): rotation is the
 * context parameter (volume / cursor / seek, input.c lk_apply_param), never
 * a ring move. The standalone renderer and its gates (below) are untouched:
 * they own caller-side contexts, not core state. */
int lk_radial_input(lk_core *c, int32_t steps) {
  (void)steps;
  if (c == 0 || c->menu_polar == 0)
    return -1;
  return -1;
}

/* The ring the CURRENT screen owns, or NULL when the screen has none.
 *
 * Kestrel era: NONE — no screen owns a nautilus polar ring. HOME's ring is
 * kestrel's table (selection: lk_home_selection, input.c dispatches through
 * kestrel_resolve) and BROWSE is a cursor grid (leafos_browse.h). This
 * function keeps its signature for the wasm readbacks and returns NULL, so
 * a caller that guesses a context gets the documented refusal instead of a
 * silently moved selection on a ring nobody can see. */
lk_radial_t *lk_radial_active(lk_core *c) {
  (void)c;
  return 0;
}

/* Per-tick follow/park: while input arrived inside the hold window the model's
 * render angle tracks the command angle (the finger); after it, it damps onto
 * the model's park target. This keeps `phi`/`sel` consistent for selection and
 * for any caller reading the model, but it does NOT move the fixed sectors on
 * screen (docs/INTERACTION.md §2). */
void lk_radial_home_tick(lk_core *c) {
  /* Kestrel era: the shipped HOME ring has no nautilus model to follow or
   * park — the selection is one byte (home_sel), the sectors fixed in the
   * table. Kept as a no-op so the tick path and the standalone gates share
   * one call-site spelling. */
  (void)c;
}

int lk_radial_wheel(lk_core *c, lk_radial_t *r) {
  int32_t edges;
  if (c == 0 || r == 0)
    return -1;
  /* nt_wheel counted the click edges; it is read-and-clear, so a host that
   * calls this once per frame neither loses nor duplicates a click. */
  edges = lk_wheel_take_detents(c);
  return lk_radial_turn(r, edges);
}

/* ── The staged wheel path (docs/RADIAL_OS.md §4/§5) ──────────────────────
 *
 * One call = one tick of the wheel: nt_scroll answers HOW FAR (items), and
 * nit_polar_i answers WHERE (its window, seam, damp and snap). The two are not
 * alternatives — the count is handed to the model in the model's own unit, so
 * there is exactly one place selection moves.
 *
 * WHY ONE PUSH AND NOT `items` PUSHES. nt_polar_i_push adds to the command
 * angle and wraps into the window `count * spacing_bam`, so it is a
 * homomorphism of the group Z/(count*spacing): pushing N spaced items selects
 * exactly what N single pushes would, and it costs one call instead of up to
 * a few thousand. (The slow path is unaffected: at stage 0, out == steps, so
 * one detent is still one push of one item.) The product is int64 and CLAMPED:
 * nt_polar_i_push takes an int32 delta, and the model's own contract bounds
 * a caller delta at 3145728 BAM, so the clamp is at that bound divided by the
 * spacing — far above anything a 60 Hz frame can report (the wheel emits at
 * most NT_WHEEL_RANGE steps per sample, at gain 32 that is 3072 items).
 */
#define LK_RADIAL_SCROLL_ITEMS_MAX 128 /* 128 * 21845 = 2.8e6 < 3145728 BAM */

int lk_radial_wheel_scroll(lk_core *c, lk_radial_t *r, int remaining_items,
                           unsigned dt_ticks) {
  nt_polar_i_t *m;
  int32_t items;
  if (c == 0 || r == 0)
    return -1;
  m = model(r);
  items = lk_wheel_scroll(c, remaining_items, dt_ticks);
  if (items > LK_RADIAL_SCROLL_ITEMS_MAX)
    items = LK_RADIAL_SCROLL_ITEMS_MAX;
  else if (items < -LK_RADIAL_SCROLL_ITEMS_MAX)
    items = -LK_RADIAL_SCROLL_ITEMS_MAX;
  if (items != 0) {
    const int32_t delta = (int32_t)((int64_t)items * (int64_t)m->spacing_bam);
    nt_polar_i_push(m, delta);
  }
  /* THE COLLAPSE. nt_scroll_fast() is the WHOLE policy — enter on gear +
   * enough remaining items, hold through the hysteresis band, exit after the
   * dwell — so mirroring it is the wiring, not a re-decision. The glyph is the
   * leading item of the range this push crossed (see radial.h); a ring whose
   * labels cannot yield an initial does not collapse, because a blank hub is a
   * worse answer than the ring it replaced. */
  if (lk_wheel_scroll_fast(c) != 0) {
    char glyph[LK_RADIAL_INITIAL_MAX];
    if (lk_radial_initial(r, (int)m->sel, glyph) > 0)
      lk_radial_set_index_mode(r, (int)m->sel);
  } else {
    lk_radial_set_index_mode(r, -1);
  }
  return (int)m->sel;
}

int lk_radial_tick(lk_radial_t *r) {
  nt_polar_i_t *m;
  if (r == 0)
    return 1;
  m = model(r);
  /* Park-only convenience for the gates and the preview: the shipped core
   * calls lk_radial_home_tick, which picks the live command angle while the
   * finger is inside the hold window and this park target after it. */
  return nt_polar_i_tick(m, nt_polar_i_park_target(m));
}

/* ── Geometry ──────────────────────────────────────────────────────────── */

int32_t lk_radial_angle(const lk_radial_t *r) {
  const nt_polar_i_t *m;
  int32_t a;
  if (r == 0)
    return 0;
  m = model_c(r);
  /* FIXED SECTORS. The item ring does not rotate with `phi`: the wheel moves
   * the selection highlight, not the world. The grid's leading edge is the
   * parked edge at item 0, so sector i's bisector is
   *
   *   edge       = SLOT - s/2
   *   bisector(i) = edge + i*s + s/2
   *
   * and item 0 is centred on the top reading slot. `phi` remains the model's
   * command/damp state (and the source of `sel`), but it is deliberately not
   * read here. This is the Fitts/power-law decision in
   * docs/INTERACTION.md §2: a target must not move while it is acquired. */
  a = (int32_t)LK_RADIAL_SLOT_BAM - m->spacing_bam / 2;
  a = (a % (int32_t)LK_TURN + (int32_t)LK_TURN) % (int32_t)LK_TURN;
  return a;
}

int32_t lk_radial_bisector(const lk_radial_t *r, int item) {
  const nt_polar_i_t *m;
  int32_t a;
  if (r == 0)
    return 0;
  m = model_c(r);
  if (item < 0 || item >= (int)m->count)
    return lk_radial_angle(r);
  a = lk_radial_angle(r) + (int32_t)item * m->spacing_bam +
      m->spacing_bam / 2;
  a = (a % (int32_t)LK_TURN + (int32_t)LK_TURN) % (int32_t)LK_TURN;
  return a;
}

/* The n-1 interior boundary rays of the grid, in increasing angle from the
 * leading edge, plus the leading edge itself (the angular ORIGIN of every
 * comparison below). Both the fill and the query mint them here so they cannot
 * differ. */
static void boundary_rays(const lk_radial_t *r, int32_t *bx, int32_t *by,
                          int32_t *ex, int32_t *ey, int n) {
  const int32_t edge = lk_radial_angle(r);
  const int32_t sp = model_c(r)->spacing_bam;
  int k;
  radial_sincos_lerp(edge, ey, ex);
  for (k = 1; k < n; k++) {
    int32_t s, c;
    radial_sincos_lerp(edge + (int32_t)k * sp, &s, &c);
    bx[k] = c;
    by[k] = s;
  }
}

/* THE ANGULAR COMPARATOR (this is where a pie-menu renderer gets it wrong).
 *
 * "Is boundary k at or before p?" is a question in a LINEAR frame whose origin
 * is the ring's leading edge, and no single cross product can answer it: p and
 * b can lie on either side of that origin, and then the sign of cross(p, b)
 * describes the wrap, not the order. The first version of this file did exactly
 * that and produced sectors of 1, 2 and 3 sixths — the partition was still
 * exact (every pixel owned once), which is why only the EVENNESS measurement
 * and the slot-ownership check caught it.
 *
 * The fix is the standard angular total order: split the turn into the two
 * half-turns relative to the origin, order by half first, and only then by
 * cross product inside one half (where a cross product's sign IS the order,
 * because the angle difference is then inside (0, 180)).
 *
 *   half(v) = 0 for rel(v) in [0, 180), 1 for rel(v) in [180, 360)
 *   rel(b) <= rel(p)  <=>  NOT( less(p, b) )
 *   less(x, y) = half(x) < half(y) OR (same half AND cross(x, y) > 0)
 *
 * Equal directions (cross == 0 inside a half) count as "b <= p", which is the
 * leading-edge rule: a pixel exactly on a boundary belongs to the sector that
 * STARTS there. That is what makes the partition exact. */
static int half_of(int px, int py, int32_t ex, int32_t ey) {
  const int64_t cr = (int64_t)ex * (int64_t)py - (int64_t)ey * (int64_t)px;
  if (cr > 0)
    return 0;
  if (cr < 0)
    return 1;
  return ((int64_t)ex * (int64_t)px + (int64_t)ey * (int64_t)py) > 0 ? 0 : 1;
}

static int boundary_le(int px, int py, int hp, int32_t bx, int32_t by, int hb) {
  if (hp < hb)
    return 0; /* p is in the earlier half: p < b */
  if (hp > hb)
    return 1; /* p is in the later half: b <= p */
  return !(((int64_t)px * (int64_t)by - (int64_t)py * (int64_t)bx) > 0);
}

/* Owner of the direction (dx, dy): the count of boundaries at or before it.
 * The boundaries are strictly increasing in rel (k*spacing, spacing >= 4096), so
 * the predicate is monotone in k and a binary search is exact — 4 comparisons
 * at the 16-item ceiling instead of 15. */
static int sector_of(int dx, int dy, const int32_t *bx, const int32_t *by,
                     int32_t ex, int32_t ey, int n) {
  const int hp = half_of(dx, dy, ex, ey);
  int lo = 1;
  int hi = n; /* sentinel: boundary n does not exist, and rel(=one turn) > rel(p) */
  while (lo < hi) {
    const int mid = (lo + hi) >> 1;
    if (boundary_le(dx, dy, hp, bx[mid], by[mid],
                    half_of(bx[mid], by[mid], ex, ey)))
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo - 1;
}

/* ── Kestrel-sourced geometry (the shipped HOME ring) ─────────────────────
 *
 * The boundaries are DERIVED from the table at runtime — the midpoint
 * between consecutive sector centres (B[i] between centre i and centre
 * i+1 mod 6, the wrap boundary B[5] between settings and back) — never
 * from a leafos constant. Ownership, gap and spike are the SAME predicates
 * the nautilus-grid fill walks (sector_of / lk_radial_in_gap /
 * lk_radial_in_spike above): the picture and kestrel_resolve agree because
 * the boundary IS the equidistant point between the two centres the
 * resolver compares. Rays are expressed directly in panel pixels: for a
 * clock angle b the unit vector is (sin b, -cos b) (clock 0 = up, 90 deg =
 * +x), so no clock-to-panel frame offset appears anywhere on this path. */
void lk_kestrel_bounds(uint16_t b[6]) {
  int i;
  if (b == 0)
    return;
  for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++) {
    uint32_t a0 = (uint32_t)kestrel_sector_angles[i];
    uint32_t a1 =
        (uint32_t)kestrel_sector_angles[(i + 1) % (int)KESTREL_SECTOR_COUNT];
    /* The midpoint. For the wrap boundary (i == 5) the second centre is one
     * turn further round, so the mean lands between settings and back. */
    b[i] = (uint16_t)(((i < 5 ? a0 + a1 : a0 + a1 + 65536u) / 2u) & 65535u);
  }
}

void lk_kestrel_rays(int32_t bx[6], int32_t by[6], int32_t *ex, int32_t *ey) {
  uint16_t b[6];
  int k;
  int32_t s, c;
  if (bx == 0 || by == 0 || ex == 0 || ey == 0)
    return;
  lk_kestrel_bounds(b);
  /* The origin is the wrap boundary B[5] (rel 0); the interior boundaries
   * B[0..4] are strictly increasing in rel from it (B[0] between back and
   * browse, ..., B[4] between history and settings), so sector_of's binary
   * search applies unchanged with n = 6 and bx[k] = ray(B[k-1]). */
  radial_sincos_lerp((int32_t)b[5], &s, &c);
  *ex = s;
  *ey = (int32_t)(-(int64_t)c);
  for (k = 1; k < (int)KESTREL_SECTOR_COUNT; k++) {
    radial_sincos_lerp((int32_t)b[k - 1], &s, &c);
    bx[k] = s;
    by[k] = (int32_t)(-(int64_t)c);
  }
  bx[0] = *ex;
  by[0] = *ey;
}

int lk_kestrel_owner(int dx, int dy, const int32_t *bx, const int32_t *by,
                     int32_t ex, int32_t ey) {
  if (bx == 0 || by == 0)
    return -1;
  return sector_of(dx, dy, bx, by, ex, ey, (int)KESTREL_SECTOR_COUNT);
}

/* The panel pixel of a sector centre at radius `rad`: direction
 * (sin b, -cos b), rounded like polar_point. */
void lk_kestrel_point(uint16_t centre_bam, int rad, int *px, int *py) {
  int32_t s, c;
  if (px == 0 || py == 0)
    return;
  radial_sincos_lerp((int32_t)centre_bam, &s, &c);
  *px = LK_RADIAL_CX + (int)lk_q16_mul(rad, s);
  *py = LK_RADIAL_CY - (int)lk_q16_mul(rad, c);
}

/* Angle -> sector, in the ring's own polar frame.
 *
 * THE HOST MUST NOT DERIVE THIS. `/kin` used to map the finger's angle to an
 * index with its own `ringIndex(deg)` and a hard-coded `RING_SECTORS = 3`; when
 * the HOME ring became two sectors, one third of the ring mapped to index 2 —
 * out of range, refused by lk_radial_select — and taps there did nothing, while
 * LIBRARY's eight crate items were only ever reachable at 0..2. A second
 * derivation of the device's geometry is the same defect RADIAL_OS §11 names for
 * the click cadence ("the page should read it from the module").
 *
 * So the conversion lives HERE, and it is not a second implementation: it takes
 * one POINT at the item band's mid radius along `bam` and hands it to
 * `lk_radial_sector_at`, the documented owner of "which sector owns this pixel".
 * Whatever the ownership test says about that point is what the angle means.
 *
 * Returns 0..count-1, or -1 outside the model (NULL, unarmed, count < 1). */
int lk_radial_sector_at_bam(const lk_radial_t *r, int32_t bam) {
  int32_t s, c;
  int x, y;
  if (r == 0)
    return -1;
  if ((int)model_c(r)->count < 1)
    return -1;
  radial_sincos_lerp(bam, &s, &c);
  polar_point(LK_RADIAL_CX, LK_RADIAL_CY, LK_RADIAL_MID_R, s, c, &x, &y);
  return lk_radial_sector_at(r, x, y);
}

int lk_radial_sector_at(const lk_radial_t *r, int x, int y) {
  int32_t bx[LK_RADIAL_ITEM_MAX];
  int32_t by[LK_RADIAL_ITEM_MAX];
  int32_t ex, ey;
  int n, dx, dy, r2;
  if (r == 0)
    return -1;
  n = (int)model_c(r)->count;
  dx = x - LK_RADIAL_CX;
  dy = y - LK_RADIAL_CY;
  r2 = dx * dx + dy * dy;
  /* The item band's half-open definition, the same one the fill walks: a pixel
   * in the hub or the bezel has no sector, and neither has one outside the
   * aperture (c_plot would reject it anyway). */
  if (r2 <= LK_RADIAL_RING_IN * LK_RADIAL_RING_IN)
    return -1;
  if (r2 > LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT)
    return -1;
  boundary_rays(r, bx, by, &ex, &ey, n);
  return sector_of(dx, dy, bx, by, ex, ey, n);
}

/* ── Colour ────────────────────────────────────────────────────────────── */

/* Sector ink: TWO inks, because the product has THREE system colours and a
 * ring must not invent a fourth. The SELECTED slice is the device SELECTION
 * token, not a fixed colour, so a Look edit moves it. Unselected slices are
 * the same token dimmed by LK_RADIAL_SLICE_DIM, spikes by LK_RADIAL_SPIKE_DIM.
 *
 * Both inks are returned OPAQUE at the nearest exact RGB222 level
 * (0/85/170/255), never as a translucent token. A translucent ink is
 * composited by c_point over the wash into a non-exact 888 value
 * (unselected (14,24,44), spike (30,53,96), and even the selected token
 * (80,140,255) verbatim), and the Bayer pass at dither 1 checkers every
 * such value — selected and unselected alike. Snapping the blend to its
 * exact level first — (0,0,85), (0,85,85), (85,170,255) for the default
 * token — makes every slice flat under either dither setting. For a
 * single composite it is the byte the dither-0 writer already printed;
 * the HOME wedge's repeated composites no longer brighten a pixel, so
 * those pixels flatten to the single-composite byte. eff alpha 0 still
 * paints nothing. */
/* Exposed for the kestrel HOME painter (layers.c): the approved sp_rays
 * ornament — two inks, gap and spike tests — has ONE implementation, in
 * this unit. The kestrel ring reads the same pixels through the same
 * predicates; only the boundary rays come from the table instead of the
 * nautilus grid. */
/* One channel of an ink: the token channel blended over the black wash
 * at eff alpha, snapped to the nearest exact level (the dither-0
 * quantise: (v*3+127)/255, times 85). Integer only. */
static uint8_t ink_exact_ch(uint8_t v, unsigned eff_a) {
  const uint32_t blended = ((uint32_t)v * eff_a + 127u) / 255u;
  const uint32_t level = (blended * 3u + 127u) / 255u;
  return (uint8_t)(level * 85u);
}

static lk_rgba exact_ink(const lk_core *c, unsigned eff_a) {
  lk_rgba o;
  if (eff_a == 0u) {
    o.r = o.g = o.b = 0u;
    o.a = 0u;
    return o;
  }
  o.r = ink_exact_ch(c->reg.tokens.ac_r, eff_a);
  o.g = ink_exact_ch(c->reg.tokens.ac_g, eff_a);
  o.b = ink_exact_ch(c->reg.tokens.ac_b, eff_a);
  o.a = 255u;
  return o;
}

lk_rgba lk_radial_sector_ink(const lk_core *c, int item, int sel, int alpha) {
  const unsigned a = (uint8_t)alpha;
  if (item == sel)
    return exact_ink(c, a);
  return exact_ink(c, (LK_RADIAL_SLICE_DIM * a + 127u) / 255u);
}

/* Boundary spike ink: the SELECTION token dimmed by LK_RADIAL_SPIKE_DIM,
 * lighter than the unselected slices, snapped exact like sector_ink. */
lk_rgba lk_radial_spike_ink(const lk_core *c, int alpha) {
  const unsigned a = (uint8_t)alpha;
  return exact_ink(c, (LK_RADIAL_SPIKE_DIM * a + 127u) / 255u);
}

/* The angular tests, both without angles and without roots (RADIAL_OS.md §1:
 * integer radii, BAM16 trig, Q16 vectors). (rx, ry) is a boundary ray in
 * Q16 (walked from lk_bam_sincos by boundary_rays); (dx, dy) the pixel
 * offset from the centre.
 *
 * in_gap: the pixel is within LK_RADIAL_GAP_HALF_BAM (0.6 deg) of the ray:
 * |cross| <= r * 65536 * sin(0.6 deg), squared to
 * cross^2 <= r2 * 686^2 (686 = round(65536 * sin(0.6 deg))). The dot test
 * keeps the opposite ray (180 degrees away, cross == 0 there too) out.
 *
 * in_spike: the pixel is inside the boundary's spike triangle — apex at
 * LK_RADIAL_SPIKE_APEX_R on the ray, widening to LK_RADIAL_SPIKE_HALF_BAM
 * (2.6 deg) half-width at the outer edge. The triangle's half-angle has
 * tan = (116 * sin 2.6) / (116 * cos 2.6 - 72), so with the Q16-rounded
 * sine 2973 and cosine 65468 the test is
 * |cross| * 2875696 <= (dot - 72*65536) * 344868
 * (344868 = 116*2973; 2875696 = 116*65468 - 72*65536), all int64. The apex
 * test (dot >= 72*65536) hides the spike's tip behind the medallion by
 * construction — the medallion (r 88) covers everything below it. */
int lk_radial_in_gap(int dx, int dy, int r2, int32_t rx, int32_t ry) {
  int64_t dot = (int64_t)dx * (int64_t)rx + (int64_t)dy * (int64_t)ry;
  int64_t cross;
  if (dot <= 0)
    return 0;
  cross = (int64_t)dx * (int64_t)ry - (int64_t)dy * (int64_t)rx;
  if (cross < 0)
    cross = -cross;
  return cross * cross <= (int64_t)r2 * 470596;
}

int lk_radial_in_spike(int dx, int dy, int32_t rx, int32_t ry) {
  int64_t dot = (int64_t)dx * (int64_t)rx + (int64_t)dy * (int64_t)ry;
  int64_t cross, over, under;
  if (dot < (int64_t)LK_RADIAL_SPIKE_APEX_R * 65536)
    return 0;
  cross = (int64_t)dx * (int64_t)ry - (int64_t)dy * (int64_t)rx;
  if (cross < 0)
    cross = -cross;
  over = cross * 2875696;
  under = (dot - (int64_t)LK_RADIAL_SPIKE_APEX_R * 65536) * 344868;
  return over <= under;
}

/* Ray j of the grid (0..n): the leading edge for j == 0 or j == n, else
 * boundary j. The fill and both angular tests mint rays here so the picture
 * and the ornaments cannot disagree. */
static void grid_ray(const int32_t *bx, const int32_t *by, int32_t ex,
                     int32_t ey, int j, int n, int32_t *rx, int32_t *ry) {
  if (j <= 0 || j >= n) {
    *rx = ex;
    *ry = ey;
  } else {
    *rx = bx[j];
    *ry = by[j];
  }
}

/* The selection token (LK_TOKEN_SELECTION), for the bezel's extended tick.
 * Before the 2026-10-31 directive this was the fixed selection orange; the tick
 * and the selected sector now share one system colour so one Look edit moves
 * both. */
static lk_rgba sel_ink(const lk_core *c, int alpha) {
  lk_rgba o;
  o.r = c->reg.tokens.ac_r;
  o.g = c->reg.tokens.ac_g;
  o.b = c->reg.tokens.ac_b;
  o.a = (uint8_t)alpha;
  return o;
}

/* ── The item band: n sectors, each pixel painted exactly once ────────────
 *
 * ONE WALK, TWO GEOMETRIES (the fold). The band's per-pixel decision — which
 * sector owns the pixel, whether it is on a boundary spike, inside the gap,
 * below the slice start, and which of the two inks it takes — is written
 * ONCE, here, and each painter hands it its own boundary rays:
 *   lk_radial_fill_sectors   the nautilus grid's (boundary_rays, below)
 *   layers.c home_ring_face  the kestrel table's (lk_kestrel_rays)
 * The kestrel painter used to carry a second copy of this loop in layers.c;
 * the copy differed only in where the rays came from and in whose selection
 * byte it highlighted, which is exactly the interface here. `sel` is the
 * highlighted sector of whichever geometry called (the model's `sel` for the
 * grid, the core's `home_sel` for HOME).
 *
 * `bx[1..n-1]` are the interior boundaries and (ex, ey) the angular ORIGIN
 * (ray 0 and ray n), in the indexing grid_ray uses; `n` is the sector count
 * and `only` >= 0 paints just that sector's pure slice pixels (the partition
 * probe), which is why the probe branch lives in the one walk rather than in
 * a second one. The inks here are already exact levels (sector_ink),
 * so no dither pass of their own is needed and the end-of-frame writer
 * snaps them verbatim at either dither setting. */
int lk_radial_band_fill(lk_core *c, const int32_t *bx, const int32_t *by,
                        int32_t ex, int32_t ey, int n, int sel, int only,
                        int alpha) {
  int dy, painted = 0;
  const int r_in2 = LK_RADIAL_RING_IN * LK_RADIAL_RING_IN;
  const int r_out2 = LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT;
  const int r_slice2 = LK_RADIAL_SLICE_IN * LK_RADIAL_SLICE_IN;
  if (c == 0 || bx == 0 || by == 0 || n < 1)
    return 0;
  /* The band's rows: |dy| <= RING_OUT is a superset and the r2 test rejects
   * the rest, so the loop needs no square root (RADIAL_OS.md §1: integer radii,
   * the aperture predicate is squared). Columns are bounded the same way; the
   * centre is never painted (r2 == 0 is inside the hub). */
  for (dy = -LK_RADIAL_RING_OUT; dy <= LK_RADIAL_RING_OUT; dy++) {
    const int y = LK_RADIAL_CY + dy;
    const int dy2 = dy * dy;
    int dx;
    for (dx = -LK_RADIAL_RING_OUT; dx <= LK_RADIAL_RING_OUT; dx++) {
      const int r2 = dx * dx + dy2;
      int32_t rax, ray, rbx, rby;
      int x, k, spike;
      if (r2 <= r_in2 || r2 > r_out2)
        continue;
      x = LK_RADIAL_CX + dx;
      k = sector_of(dx, dy, bx, by, ex, ey, n);
      if (only >= 0 && k != only)
        continue;
      /* The sector's two bounding rays: the spike and the gap are properties
       * of the boundary, so they are tested against exactly the rays the
       * ownership search walked. */
      grid_ray(bx, by, ex, ey, k, n, &rax, &ray);
      grid_ray(bx, by, ex, ey, k + 1, n, &rbx, &rby);
      spike = lk_radial_in_spike(dx, dy, rax, ray) ||
          lk_radial_in_spike(dx, dy, rbx, rby);
      if (only >= 0) {
        /* The partition probe: pure slice pixels only. Spikes and gaps
         * belong to no sector — they are skipped here and measured by the
         * full-band pass, which is what keeps the n maps disjoint. */
        if (spike || r2 <= r_slice2 ||
            lk_radial_in_gap(dx, dy, r2, rax, ray) ||
            lk_radial_in_gap(dx, dy, r2, rbx, rby))
          continue;
        c_point(&c->cc, x, y, lk_radial_sector_ink(c, k, sel, alpha));
        painted += 1;
        continue;
      }
      /* The composed band (RADIAL_OS.md §10): the spike wins where it runs
       * (short stubs in the 88..91 annulus, thin separators inside the
       * gaps), the slice annulus below SLICE_IN stays wash, the gap stays
       * out of the slices, and everything else is the sector's ink. ONE
       * c_point per pixel: the shared c_plot path (clip, round aperture,
       * source-over, dirty-bit, cost counters), and never a second composite
       * of the same pixel. */
      if (spike) {
        c_point(&c->cc, x, y, lk_radial_spike_ink(c, alpha));
        painted += 1;
      } else if (r2 <= r_slice2) {
        continue;
      } else if (lk_radial_in_gap(dx, dy, r2, rax, ray) ||
                 lk_radial_in_gap(dx, dy, r2, rbx, rby)) {
        continue;
      } else {
        c_point(&c->cc, x, y, lk_radial_sector_ink(c, k, sel, alpha));
        painted += 1;
      }
    }
  }
  return painted;
}

/* The grid's entry point (lk_radial_draw_face, the tiling probe, the tools):
 * mint the nautilus boundaries from the model, then take the ONE walk. */
int lk_radial_fill_sectors(lk_core *c, lk_radial_t *r, int only, int alpha) {
  int32_t bx[LK_RADIAL_ITEM_MAX];
  int32_t by[LK_RADIAL_ITEM_MAX];
  int32_t ex, ey;
  int n;
  if (c == 0 || r == 0 || r->armed == 0)
    return 0;
  n = (int)model_c(r)->count;
  boundary_rays(r, bx, by, &ex, &ey, n);
  return lk_radial_band_fill(c, bx, by, ex, ey, n, (int)model_c(r)->sel, only,
                             alpha);
}

/* ── The medallion: ONE rotated walk, TWO snapshots ──────────────────────
 *
 * The inverse map is written ONCE, here, and both medallion painters hand it
 * the snapshot they own:
 *   draw.c lk_cover_blit_medallion  the host-bound cover's (lk_cover_resample)
 *   pack.c lk_pack_draw_medallion   the mounted release's MEDALLION
 * pack.c used to carry a second copy of this loop; the two differed only in
 * whose snapshot they read and in the guard that decides there IS one — which
 * is exactly the interface here. The angle is the core's own
 * (lk_medallion_angle, draw.c): one LK_MEDALLION_STEP_BAM step a second,
 * derived from the tick, never from a clock.
 *
 * THE ARITHMETIC IS FUSED ON PURPOSE. `(dx*cos + dy*sin + 32768) >> 16` is
 * load-bearing: lk_bam_sincos is twice the Q15 table (cos 0 is 65534, not
 * 65536), so a truncating shift would shrink every offset by a pixel and the
 * unrotated frame would not match the snapshot. The +32768 is the half-up
 * bias polar_point documents, the sum is int64 so no offset the panel can
 * hold overflows, and the shift is 16 because both operands are Q16.16. Do
 * NOT split it into lk_q16_mul calls: the earlier math migration left this
 * expression fused because the committed frame pins move if the rounding does
 * (tests/test_layers.c HOME_LABEL_FRAME_PIN, tests/test_pack_bind.c
 * BROWSE_PACK_PIN and PLAYING_PACK_PIN).
 *
 * The destination square is walked CLIPPED to the panel, so a medallion that
 * hangs off the panel still paints only panel pixels and a medallion entirely
 * off the panel walks nothing; the circle is the clip (dx^2 + dy^2 <= r^2), so
 * the hub stays round and the ring's inner lattice pixel is never touched; and
 * every pixel goes through ONE c_point, so clip, aperture, dirty-line mask and
 * cost counter stay gyrfalcon's.
 *
 * THE MAP IS INVERSE, hence no holes: the destination offset is rotated
 * BACKWARD by the angle and the result is read out of the snapshot. Rotation
 * preserves the norm, so (u, v) stay inside [0, 2r] up to one pixel of integer
 * rounding at the exact rim, and the clamp below absorbs that without moving
 * any interior sample.
 *
 * THE SNAPSHOT IS UNDITHERED AT RGB444, AND THE DITHER HAPPENS HERE, AT THE
 * DESTINATION PIXEL (always ordered: dither 1 — the frame writer itself
 * runs dither 0 so ring and text are exact-level; see draw.c). The texels are box averages at four bits per channel
 * (draw.c lk_cover_resample for the cover, pack.c snapshot_load for the mount)
 * — precision the RGB222 panel does not have, kept because THIS walk is the
 * one place that knows where a texel lands. A rotation cannot dither "at the
 * snapshot cell" and be right: (u, v) is ART space, and every angle maps one
 * texel onto a different panel cell, so a pattern fixed there turns with the
 * disc. (cx + dx, y) is the panel's own lattice, so quantising after the
 * inverse rotation pins the Bayer phase to the PANEL — the rule lk_image_draw
 * (image.c) and the tile blit (pack.c) have always kept. ONE quantiser, moved:
 * no second matrix, no second snapshot format, and the end-of-frame writer
 * then snaps these exact levels through unchanged. Returns the number of
 * destination ROWS that painted at least one pixel. */
int lk_radial_blit_medallion(lk_core *c, const uint8_t *snap, int cx, int cy,
                             int r) {
  const int64_t rr = (int64_t)r * (int64_t)r;
  lk_image tex;
  int dither;
  int32_t ang, sin_q16, cos_q16;
  int64_t dy0, dy1, dy;
  int rows = 0;

  if (c == 0 || snap == 0 || r <= 0)
    return 0;

  ang = lk_medallion_angle(c);
  lk_bam_sincos(ang, &sin_q16, &cos_q16);
  /* The snapshot is one tight RGB444 surface (2 B/texel), so the class owns the
   * nibble * 17 expansion — exactly as it does for the pack's wire art. */
  tex = lk_image_new(snap, LK_MEDALLION_D, LK_MEDALLION_D, LK_FMT_RGB444, 0);
  if (tex.px == 0)
    return 0;
  /* Photographic art: always the ordered dither (dither 1). The frame
   * writer (draw.c lk_draw) quantizes with dither 0 so the ring and text
   * snap to exact levels; this medallion (and image.c's draws) pre-
   * quantize here and the writer snaps the exact levels through. */
  dither = 1;

  dy0 = (int64_t)(-r) > -(int64_t)cy ? (int64_t)(-r) : -(int64_t)cy;
  dy1 = (int64_t)r < (int64_t)(LK_COLOR_H - 1 - cy)
            ? (int64_t)r
            : (int64_t)(LK_COLOR_H - 1 - cy);
  for (dy = dy0; dy <= dy1; dy++) {
    const int y = cy + (int)dy;
    int64_t dx0, dx1, dx;
    int painted = 0;

    dx0 = (int64_t)(-r) > -(int64_t)cx ? (int64_t)(-r) : -(int64_t)cx;
    dx1 = (int64_t)r < (int64_t)(LK_COLOR_W - 1 - cx)
              ? (int64_t)r
              : (int64_t)(LK_COLOR_W - 1 - cx);
    for (dx = dx0; dx <= dx1; dx++) {
      int64_t rx, ry, u, v;
      if (dx * dx + dy * dy > rr)
        continue;
      rx = (dx * (int64_t)cos_q16 + dy * (int64_t)sin_q16 + 32768) >> 16;
      ry = (-dx * (int64_t)sin_q16 + dy * (int64_t)cos_q16 + 32768) >> 16;
      u = rx + (int64_t)LK_MEDALLION_R;
      v = ry + (int64_t)LK_MEDALLION_R;
      if (u < 0)
        u = 0;
      else if (u > (int64_t)LK_MEDALLION_D - 1)
        u = (int64_t)LK_MEDALLION_D - 1;
      if (v < 0)
        v = 0;
      else if (v > (int64_t)LK_MEDALLION_D - 1)
        v = (int64_t)LK_MEDALLION_D - 1;
      /* Snapshot texel (u, v): expanded to 8-bit RGB444 levels by the class,
       * then quantised ONCE at the DESTINATION pixel — the panel coordinate —
       * so the Bayer phase is the panel's and never the art's. The value is an
       * exact quantiser level, so the frame writer keeps it byte for byte
       * (readable back from the frame for the pipeline gate). */
      {
        const int x = cx + (int)dx;
        const lk_rgba t = lk_image_at(tex, (int)u, (int)v);
        const uint8_t q = lk_color_quant_px(t.r, t.g, t.b, x, y, dither);
        c_point(&c->cc, x, y, lk_rgba_from222(q, (uint8_t)255u));
      }
      painted += 1;
    }
    if (painted > 0)
      rows += 1;
  }
  return rows;
}

/* ── Labels ────────────────────────────────────────────────────────────── */

/* 1 when a run laid out at `ang` would read RIGHT-TO-LEFT, i.e. upside down.
 *
 * A label in the lower half of a wheel is the geometry bug this skeleton was
 * expected to find: with a plain tangential run, every sector from 3 o'clock
 * round to 9 o'clock draws its text mirrored. The rule that fixes it is the
 * one every radial menu uses: flip the run by half a turn when the reading
 * direction points leftwards.
 *
 * The test is on the ANGLE, not on a rounded cosine: the reading direction is
 * (cos ang, sin ang), which points into the left half exactly when
 * cos < 0 <=> ang in (16384, 49152) in this y-down BAM16 frame. Integer and
 * exact, and the gate applies the same predicate — a lerped cosine could
 * disagree with a raw one within a hair of 90 degrees, an angle comparison
 * cannot. */
static int runs_backwards(int32_t ang) {
  const int32_t a = (ang % (int32_t)LK_TURN + (int32_t)LK_TURN) % (int32_t)LK_TURN;
  return a > (int32_t)(LK_TURN / 4) && a < (int32_t)(3 * (LK_TURN / 4));
}

static int label_em(const lk_radial_t *r) {
  int em = (int)r->em_px;
  if (em <= 0)
    em = LK_RADIAL_EM_DEFAULT;
  if (em > LK_TEXT_EM_PX_MAX)
    em = LK_TEXT_EM_PX_MAX;
  return em;
}

/* Byte length of a C string. `lk_text_layout` takes an explicit length and
 * REFUSES a negative one (GLYPH_RUN §2: an unbounded line is a refusal, not a
 * strlen), so the renderer must measure. No libc here (the core is
 * freestanding), and no locale: bytes are bytes until layout decodes them. */
static int str_len(const char *s) {
  int n = 0;
  while (s != 0 && s[n] != '\0')
    n += 1;
  return n;
}

static const char *label_of(const lk_radial_t *r, int item) {
  if (r->labels == 0 || item < 0 || item >= r->nlabels)
    return 0;
  return r->labels[item];
}

static uint8_t label_colour(const lk_radial_t *r, int item) {
  /* The row is the three system colours (LK_TOKEN_TEXT / LK_TOKEN_BASE /
   * LK_TOKEN_SELECTION). A label ON the selection needs the BASE colour
   * behind it to be legible; every other label is TEXT. */
  if (item >= 0 && item == lk_radial_selection(r))
    return (uint8_t)LK_TOKEN_BASE;
  return (uint8_t)LK_TOKEN_TEXT;
}

/* ── the sector labels' drop shadow (v0.10.0) ──────────────────────────────
 *
 * ONE setter, because the shadow is a RENDER PARAMETER and not a second model:
 * the ring has one shadow, every sector label uses it, and the record is the
 * core's published `lk_text_shadow_t` (leafos_core.h) — the same one a plain
 * lk_text_draw_shadowed takes, so the Look page's "label shadow" folder and
 * the Labs text playground drive the SAME struct rather than two lookalikes.
 *
 * DEFAULT OFF, and that is load-bearing: an all-zero record skips the shadow
 * pass entirely, so every committed polar golden (radial-frame-determinism's
 * five frames) is byte-identical until a host arms one. `sh` NULL clears.
 *
 * Two fields are NORMALISED, not copied: `enable` (nonzero -> 1) and
 * `reserved` (pinned 0). Both are readback honesty — a host that passes 7 for
 * "on" must read back what the renderer tests (1), and a byte the core never
 * reads must not be an indeterminate byte in the arena (AGENTS.md §2).
 *
 * `lk_radial_shadow_get` copies the record out (returns 0 for a NULL context
 * or NULL out, 1 otherwise), so a host never mirrors it in its own language. */
void lk_radial_shadow(lk_radial_t *r, const lk_text_shadow_t *sh) {
  if (r == 0)
    return;
  if (sh == 0) {
    static const lk_text_shadow_t none = LK_TEXT_SHADOW_NONE;
    r->shadow = none;
    return;
  }
  r->shadow = *sh;
  r->shadow.enable = sh->enable != 0u ? (uint8_t)1u : (uint8_t)0u;
  r->shadow.reserved = 0u;
}

int lk_radial_shadow_get(const lk_radial_t *r, lk_text_shadow_t *out) {
  if (r == 0 || out == 0)
    return 0;
  *out = r->shadow;
  return 1;
}

int lk_radial_label_pen(const lk_radial_t *r, int item, int *pen_x, int *pen_y,
                        uint16_t *pen_angle, uint8_t *colour) {
  int em, rad, cap;
  int32_t th, ang, bs, bc, s, c;
  int ax, ay;
  if (r == 0 || label_of(r, item) == 0)
    return 0;
  em = label_em(r);
  th = lk_radial_bisector(r, item);
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  if (r->label_mode == (uint8_t)LK_RADIAL_LABEL_RADIAL) {
    /* RADIAL: the anchor is the bisector's OUTER end and the run points in.
     * The pen starts a little inside the band so the first glyph's ink is in
     * the band, not on its edge. */
    rad = LK_RADIAL_RING_OUT - 4;
    ang = th;
  } else {
    /* TANGENT: the anchor is the bisector at the band's mid radius and the run
     * is perpendicular to the radius (a chord; one angle for the whole line is
     * all lk_text_draw carries). */
    rad = (LK_RADIAL_RING_IN + LK_RADIAL_RING_OUT) / 2;
    ang = (th + (int32_t)(LK_TURN / 4)) % (int32_t)LK_TURN;
  }
  /* The half-turn flip (see runs_backwards): a run whose reading direction
   * points leftwards is upside down, so it is mirrored about the anchor. The
   * ANCHOR does not move — only the direction the baseline runs — which is why
   * the tangent case needs nothing else and the radial case only has to walk
   * inward from the outer edge instead of outward from the inner one. */
  if (runs_backwards(ang) != 0)
    ang = (ang + (int32_t)(LK_TURN / 2)) % (int32_t)LK_TURN;
  *pen_angle = (uint16_t)(ang & 0xFFFF);
  /* The anchor: the bisector point at `rad`. */
  radial_sincos_lerp(th, &bs, &bc);
  polar_point(LK_RADIAL_CX, LK_RADIAL_CY, rad, bs, bc, &ax, &ay);
  /* A run's pen sits ON the baseline and caps sit ABOVE it, so the baseline is
   * placed `cap` px on the glyph side of the anchor: that is the local +y
   * offset rotated by the RUN angle, which is what place_from does. */
  radial_sincos_lerp(ang, &s, &c);
  place_from(ax, ay, 0, cap, s, c, pen_x, pen_y);
  if (colour != 0)
    *colour = label_colour(r, item);
  return 1;
}

int lk_radial_draw_label(lk_core *c, lk_radial_t *r, int item) {
  const char *s = label_of(r, item);
  lk_text_style_t st;
  int px, py;
  uint16_t ang;
  uint8_t colour;
  if (s == 0)
    return 0;
  if (lk_radial_label_pen(r, item, &px, &py, &ang, &colour) == 0)
    return 0;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  /* CENTRE for a tangential chord (the line straddles the bisector); RIGHT for
   * a radial run, whose pen is its OUTER end and which therefore grows inward
   * (LEFT for the flipped one, which starts at the inner end — the flip moves
   * the anchor, so the alignment follows the anchor, not the mode). */
  if (r->label_mode == (uint8_t)LK_RADIAL_LABEL_RADIAL) {
    /* The radial pen is the OUTER end of the run, so the line has to grow
     * INWARD: as a right-aligned line (it ends at the pen, running back along
     * the baseline toward the hub) when the run is upright, and as a
     * left-aligned one when the half-turn flip has already pointed the
     * baseline inward. Either way the ink occupies the same radial span —
     * only the glyphs are the right way up. */
    st.align = runs_backwards(lk_radial_bisector(r, item)) != 0
                   ? (uint8_t)LK_TEXT_ALIGN_LEFT
                   : (uint8_t)LK_TEXT_ALIGN_RIGHT;
  } else {
    st.align = (uint8_t)LK_TEXT_ALIGN_CENTRE;
  }
  st.flags = 0;
  /* The sector label rides the shadow path (v0.10.0). `r->shadow` is all-zero
   * by default, which lk_text_draw_shadowed treats as "no pass" — so this is
   * byte-identical to the pre-shadow draw until a host arms a shadow. The HUB
   * label and the index-mode glyph stay unshadowed on purpose: the hub is the
   * quiet band (RADIAL_OS.md §3), and a shadow under a 56 px initial would be
   * a second visual weight in the one place that must not have one. */
  return lk_text_draw_shadowed(c, px, py, s, str_len(s), label_em(r), ang,
                               colour, &st, &r->shadow);
}

int lk_radial_draw_labels(lk_core *c, lk_radial_t *r) {
  int n, i, drawn = 0;
  if (c == 0 || r == 0 || r->armed == 0)
    return 0;
  if (r->index_glyph >= 0)
    return 0; /* index mode replaces the labels (RADIAL_OS.md §4) */
  n = (int)model_c(r)->count;
  for (i = 0; i < n; i++)
    drawn += lk_radial_draw_label(c, r, i);
  return drawn;
}

/* ── The status band's pen: the ring band's free-arc line ─────────────────
 *
 * The transient overlays lk_layer_ind owns (refusal, back hint) ride the
 * band through this pen. The media time does NOT: it is upright, centred at
 * (CX, CY + 50) with angle 0 (src/screens/layout.c), so it never calls this
 * pen. The three overlays used to print axis-aligned across the medallion
 * (pen CX, CY + 22): over
 * the art on HOME and PLAYING, and through row 3 on HISTORY and PLAYLIST
 * (the suppression test was cover_src != 0, and only a host-bound cover
 * sets it — a pack medallion or the list faces never did). They now ride
 * the item band instead, TANGENTIALLY, through the same recipe the sector
 * labels use: anchor at the band's mid radius (LK_RADIAL_MID_R), baseline
 * shifted by the cap fraction (LK_RADIAL_LABEL_CAP_Q8 of an em), drawn
 * with lk_text_draw_styled at a run angle.
 *
 * The input angle is CLOCK-FRAME (kestrel's: 0 = 12 o'clock, clockwise,
 * 65536 per turn — the same units as kestrel_sector_angles), because the
 * free arcs are named against screen content that is clock-framed (sector
 * words at 60-degree clock spacing, quadrant glyphs at clock 0/90/180/270,
 * the back bar at clock 0). The tangent identity is the sector labels'
 * own (layers.c home_label): the tangent of the clock-β point IS panel
 * angle β, flipped by half a turn when the reading direction points
 * leftwards (runs_backwards above, the same predicate). The caller owns
 * the screen → angle choice (layers.c lk_status_arc_bam); this is only
 * the placement machinery, so the layer and the gates share one pen and
 * the test reads the runs of the real placement instead of re-deriving
 * one. Integer only: no float, no heap, no RNG. */
void lk_status_band_pen(int32_t clock_bam, int em, int *pen_x, int *pen_y,
                        uint16_t *pen_angle) {
  int32_t base, run;
  int32_t rs, rc;
  int ax, ay, cap;
  if (em < 1)
    em = 1;
  if (em > LK_TEXT_EM_PX_MAX)
    em = LK_TEXT_EM_PX_MAX;
  base = (clock_bam % (int32_t)LK_TURN + (int32_t)LK_TURN) % (int32_t)LK_TURN;
  run = base;
  if (runs_backwards(run) != 0)
    run = (run + (int32_t)(LK_TURN / 2)) % (int32_t)LK_TURN;
  /* The anchor is the CLOCK angle's own point (lk_kestrel_point reads the
   * same clock frame the table does) and does NOT move on the flip — only
   * the direction the baseline runs (the sector labels' own rule). */
  lk_kestrel_point((uint16_t)base, LK_RADIAL_MID_R, &ax, &ay);
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  lk_radial_sincos_q16(run, &rs, &rc);
  if (pen_x == 0 || pen_y == 0) {
    if (pen_angle != 0)
      *pen_angle = (uint16_t)(run & 0xFFFF);
    return;
  }
  place_from(ax, ay, 0, cap, rs, rc, pen_x, pen_y);
  if (pen_angle != 0)
    *pen_angle = (uint16_t)(run & 0xFFFF);
}

/* The first UTF-8 scalar of `s`, copied to `out` (at most 4 bytes) with its
 * length in `*len`. Invalid sequences are copied byte for byte (layout refuses
 * them, which draws nothing — no substitution, per GLYPH_RUN §6). */
static int first_scalar(const char *s, char *out, int *len) {
  unsigned char b0;
  int n;
  if (s == 0 || s[0] == '\0')
    return 0;
  b0 = (unsigned char)s[0];
  n = b0 < 0x80u ? 1 : (b0 >> 5) == 0x06u ? 2 : (b0 >> 4) == 0x0Eu ? 3 : 4;
  *len = n;
  out[0] = s[0];
  if (n > 1) {
    int i;
    for (i = 1; i < n; i++) {
      if (s[i] == '\0') {
        *len = 1;
        return 1;
      }
      out[i] = s[i];
    }
  }
  return 1;
}

/* Uppercase ONE already-decoded UTF-8 scalar in place, with the range rule
 * (radial.h states the boundary): ASCII a..z subtract 0x20; a two-byte scalar
 * whose lead byte is 0xC3 and whose trail byte is in A0..BE is a Latin-1
 * lowercase letter and its uppercase twin is the same trail byte minus 0x20
 * (0xB7, the division sign, is not a letter and is excluded by sitting below
 * the range's upper end — it would map to 0x97, which is not a letter either,
 * so it is excluded explicitly). Everything else is left as written. */
static void uppercase_scalar(char *b, int len) {
  if (len < 1)
    return;
  if (len == 1) {
    if (b[0] >= 'a' && b[0] <= 'z')
      b[0] = (char)(b[0] - 32);
    return;
  }
  if (len == 2 && (unsigned char)b[0] == 0xC3u) {
    const unsigned char t = (unsigned char)b[1];
    if (t >= 0xA0u && t <= 0xBEu)
      b[1] = (char)(t - 0x20u);
  }
}

int lk_radial_initial(const lk_radial_t *r, int item,
                      char out[LK_RADIAL_INITIAL_MAX]) {
  /* ZEROED because first_scalar writes only the bytes it decoded and this
   * function copies all four out: with a 1-byte scalar, buf[1..3] were
   * uninitialized stack read into out[]. GCC only reports it at -O3
   * (-Wmaybe-uninitialized), which is how the firmware builds this file and
   * how leafos's own gate never did.
   *
   * Measured 2026-11-17, and the first draft of this comment was wrong about
   * it. The garbage DID reach pixels: HOME's frame 1 hashes 5212df86… before
   * this line and 1cc201b9… after (nonzero frame bytes 26,326 -> 14,153), so
   * the index glyph was rendering stack contents. No committed golden moved —
   * the 14 pinned frames do not cover that frame — which is exactly why it
   * survived: a scene nobody pinned was the only one drawing it. */
  char buf[4] = {0};
  int len = 0;
  if (r == 0 || out == 0)
    return 0;
  if (first_scalar(label_of(r, item), buf, &len) == 0)
    return 0;
  uppercase_scalar(buf, len);
  out[0] = buf[0];
  out[1] = buf[1];
  out[2] = buf[2];
  out[3] = buf[3];
  out[len] = '\0';
  return len;
}

/* INDEX MODE's ONE glyph: the initial of `labels[index_glyph]`, at
 * LK_RADIAL_INDEX_EM, upright, centred on the hub. The glyph comes from
 * lk_radial_initial, i.e. from the ring's own labels and UPPERCASED — the
 * first render of the sheet showed a lowercase "r" filling the hub and it
 * reads as a bug. The trigger is lk_radial_wheel_scroll (radial.h). */
static int draw_index_glyph(lk_core *c, const lk_radial_t *r) {
  char buf[LK_RADIAL_INITIAL_MAX];
  int len = 0;
  int em = LK_RADIAL_INDEX_EM;
  int cap, px, py;
  lk_text_style_t st;
  len = lk_radial_initial(r, (int)r->index_glyph, buf);
  if (len == 0)
    return 0;
  /* An em larger than the hub is allowed to overflow into the ring — that is
   * what "one large glyph" means — but it must not outgrow the panel. */
  if (em > label_em(r) * 8)
    em = label_em(r) * 8;
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  px = LK_RADIAL_CX;
  py = LK_RADIAL_CY + cap;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = (uint8_t)LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  return lk_text_draw_styled(c, px, py, buf, len, em, 0,
                             (uint8_t)LK_TOKEN_TEXT, &st);
}

/* ── The three painted bands, split for the scrim ──────────────────────────
 *
 * FACE paints everything BELOW the touch scrim (hub art, sectors);
 * CTRL paints everything ABOVE it (hub label, sector labels, bezel).
 * lk_radial_draw is face then ctrl, so the skeleton module and every
 * committed gate see the same picture as before the split. */

/* Whether the medallion composer will show cover art rather than the
 * placeholder: the same guards the rotating sampler enforces, so the hub
 * label below agrees with the art above without painting twice. Scrub never
 * applies here — the standalone renderer never runs on a live screen (the
 * shipped menu is HOME's kestrel ring, BROWSE's grid, the stubs), and the
 * scrub window only exists on PLAYING. */
static int hub_art_showing(const lk_core *c) {
  return c->cover_src != 0 && c->cover_stride >= LK_COLOR_W &&
         c->cover_h > 0;
}

static void band_hub_face(lk_core *c, lk_radial_t *r) {
  if (r->index_glyph >= 0) {
    /* Index mode: the hub IS the glyph. No disc, so the glyph is the only
     * thing in the middle and nothing competes with it. */
    (void)draw_index_glyph(c, r);
    return;
  }
  /* THE ONE CENTRE (leafos_core.h: the medallion block). Every screen
   * reaches the same surface through the same verb — the rotating cover when
   * bound, the dark disc + rim + pip unbound — and no screen owns centre
   * code any more. `lk_cover_blit_hub` stays the unrotated verb its gate
   * pins; the product path is the composer. The hub is still BASE under the
   * art (never a blend — see the 2026-11-01 note the composer carries), and
   * the repeated action label still yields to artwork: it is already drawn
   * on the selected sector, and a disc over art reads as a hole. */
  (void)lk_medallion_draw(c);
}

static void band_hub_label(lk_core *c, lk_radial_t *r) {
  /* The focused item's detail: the selected label, upright, one line (the hub
   * is the only band allowed two). Em is capped by the hub's diameter.
   * Drawn only when the art is not showing — the composer owns those pixels.
   * Index mode draws no label either (the glyph is the hub). */
  lk_text_style_t st;
  const char *s;
  int em;
  int cap;
  if (r->index_glyph >= 0)
    return;
  if (hub_art_showing(c))
    return;
  s = label_of(r, lk_radial_selection(r));
  em = label_em(r);
  if (s == 0)
    return;
  /* The hub cap: 14 px, so the focused line never outgrows the 92 px hub.
   * NOT a type step (T2) — the steps are 9/12/13/16/22 and none is a cap.
   * Pinned by tests/style-allowlist.json, not rounded to TITLE 16. */
  if (em > 14)
    em = 14;
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = (uint8_t)LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  (void)lk_text_draw_styled(c, LK_RADIAL_CX, LK_RADIAL_CY + cap, s, str_len(s),
                            em, 0, (uint8_t)LK_TOKEN_TEXT, &st);
}

static void band_bezel(lk_core *c, lk_radial_t *r) {
  /* ACTIVATION FLASH: while `flash_ticks` is live the position ring is painted
   * in the full accent, so it visibly lights on the same tick as the tap
   * (Doherty, INTERACTION §1). It adds no colour — full accent is the ring's
   * own ink at a different weight, the same rule the unselected bezel ticks
   * used.
   *
   * The per-item ticks are GONE (sp_rays ring, RADIAL_OS.md §10): the dark
   * slices and their tangential labels carry position now, and a bright bar
   * at a bisector would flank a label. What remains is the one 1 px outline
   * at the bezel's outer radius, so the band reads as a ring. */
  const int flash = c->flash_ticks > 0u;
  (void)r;
  /* THE APERTURE EDGE IS BARE AT REST. This used to paint a permanent 1 px accent
   * ring at r 118 — and layers.c had a second copy (bezel_outline, now gone), so
   * the border was drawn twice and removing either one alone left it visible. A
   * lit ring 2 px inside a panel that already ends at r 120 does not separate
   * anything: it reads as a border printed on the glass and fights the mask edge.
   *
   * The ring is now TRANSIENT: it exists only while the tap flash lives, so the
   * device still visibly answers a tap on the same tick (Doherty, INTERACTION §1)
   * without carrying a permanent frame. Nothing is drawn in the rim at rest. */
  if (flash == 0)
    return;
  /* NOT MIGRATED TO THE PEN — AND THIS IS THE ONE OF THE FIVE THE GATE CANNOT
   * SEE. A trial migration of exactly this call (lk_pen_alpha +
   * lk_pen_stroke(colour565, 1) + lk_pen_ring + gfx_exec_frame into this
   * canvas) leaves ./scripts/gate.sh 100% GREEN — 105 of 105 — while 47 RGB222
   * panel bytes of the ring move: the pen's colour field is RGB565 and this ink
   * is the 8-bit SELECTION token, so 80,140,255 becomes 82,142,255, and the
   * green channel's dither threshold differs between 140 and 142. No committed
   * golden arms a tap flash, and frame-golden-status' flash check compares a
   * live core against a twin that carries the same moved bytes.
   *
   * The alpha is NOT the reason: gyrfalcon 0.9.0 added pen_alpha (op 80) and
   * leafos_pen.h exposes it as lk_pen_alpha, so this site's 255 round-trips
   * exactly. The colour field is the reason. The measurement, the other four
   * sites and which of them the goldens DO catch are written up at
   * lk_playing_face (src/layers.c, the panel rim ring). This site keeps its
   * inline paint until the wire's pen carries a colour that round-trips. */
  c_ring(&c->cc, LK_RADIAL_CX, LK_RADIAL_CY, LK_RADIAL_BEZEL_OUT, 1,
         lk_cpaint_solid(sel_ink(c, LEAFOS_STYLE_ACCENT_ALPHA)));
}

void lk_radial_draw_face(lk_core *c, lk_radial_t *r, unsigned bands) {
  if (c == 0 || r == 0 || r->armed == 0)
    return;
  /* Contract order (RADIAL_OS.md §3, gyrfalcon z-order is call order): hub,
   * then the item ring. The bezel paints nothing on the face pass — its
   * ticks are controls, above the scrim. */
  if ((bands & LK_RADIAL_BAND_HUB) != 0u)
    band_hub_face(c, r);
  if ((bands & LK_RADIAL_BAND_ITEM) != 0u)
    /* Full-strength composite (255): the strength, not an ink — every role
     * is 255 at full, and the tiling gate's single-composite arithmetic is
     * about this value. Pinned by tests/style-allowlist.json, not a role. */
    (void)lk_radial_fill_sectors(c, r, -1, 255);
}

void lk_radial_draw_ctrl(lk_core *c, lk_radial_t *r, unsigned bands) {
  if (c == 0 || r == 0 || r->armed == 0)
    return;
  if ((bands & LK_RADIAL_BAND_HUB) != 0u)
    band_hub_label(c, r);
  if ((bands & LK_RADIAL_BAND_ITEM) != 0u)
    (void)lk_radial_draw_labels(c, r);
  if ((bands & LK_RADIAL_BAND_BEZEL) != 0u)
    band_bezel(c, r);
}

void lk_radial_draw(lk_core *c, lk_radial_t *r, unsigned bands) {
  lk_radial_draw_face(c, r, bands);
  lk_radial_draw_ctrl(c, r, bands);
}
