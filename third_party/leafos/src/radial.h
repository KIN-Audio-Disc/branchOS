/* radial.h — the polar OS: four bands, n sectors, one wheel (docs/RADIAL_OS.md).
 *
 * WHAT THIS IS. The HOME pie menu described by docs/RADIAL_OS.md §3. Text,
 * the wheel and the polar model already exist; this is the first thing that
 * puts them in the same picture:
 *
 *   1  HUB       r2 <= 88^2            the medallion: one line of context
 *   2  ITEM RING 88^2 < r2 <= 116^2    n sectors, one selected, each labelled
 *   3  BEZEL    116^2 < r2 <= 118^2    no ticks any more; kept as a boundary
 *   4  RIM      118^2 < r2 <= 120^2    nothing is drawn; the aperture edge
 *
 * The bands are r^2 THRESHOLDS, not overlapping fills, so every aperture pixel
 * belongs to exactly one band (r^2 <= 14400 is the aperture, the same
 * `lk_color_visible` predicate gyrfalcon gates every plot with).
 *
 * WHY THE STATE IS NOT caller-owned ANY MORE. The context below is embedded
 * in lk_core now that the renderer is wired: the core is the one writer, and
 * a pointer in the published header would be another allocation contract.
 * lk_core is inside the PUBLISHED wasm module and inside the pinned arena
 * budget, so the 56 B it costs is a pin decision — taken here, once, because
 * the HOME screen is the product's landing screen. `radial-frame-determinism`
 * still runs its own core + context in the unpublished module.
 *
 * WHAT IS NOT HERE (the boundary this header exists to state):
 *
 *  - The INDEX MODE TRIGGER used to be the item here and is now WIRED
 *    (2026-10-26, second pass): `lk_radial_wheel_scroll()` pushes
 *    `nautilus/nt_scroll` (which IS in the pin, nautilus 0.5.0) and mirrors
 *    its `fast` latch into `lk_radial_set_index_mode()`, so the ring collapses
 *    to one glyph on a fling and stays item-by-item when turned slowly. The
 *    model is not restated here: there is still no local velocity ladder, and
 *    the gear, the gain, the dwell and the click cadence are all the pin's
 *    (RADIAL_OS.md §5). What remains open is what the collapse looks like —
 *    see §9/§10 of the contract.
 *  - LIVE COMPOSITION. HOME's page (src/screens/home/page.c, `lk_home_draw`)
 *    draws the ring while `lk_menu_polar` is on (the default), and the core
 *    routes wheel/scroll input through `lk_radial_input` and the per-tick
 *    follow/park through `lk_radial_home_tick`. The four band bodies are the
 *    shipped composition; the flat-strip/arc stubs are gone.
 *  - Antialiasing. Sector edges are hard, exactly as `c_arc`'s are
 *    (RADIAL_OS.md §9 leaves AA open). The sector fill below does not use
 *    `c_arc` at all — see "TILING" in radial.c for why the contract's
 *    "t == r for a pie sector" does not survive its own tiling gate.
 *
 * Integer only (AGENTS.md §2): no float, no heap, no RNG, no libm. Every angle
 * is BAM16 in gyrfalcon's y-down frame (`0 = +x`, `16384 = +y`), every radius is
 * whole pixels, and the only trigonometry is `lk_bam_sincos`.
 */
#ifndef LEAFOS_RADIAL_H
#define LEAFOS_RADIAL_H

#include "leafos_core.h"
#include "leafos_styles.h"

/* ── Band geometry (pixels from the panel centre) ──────────────────────────
 *
 * T2: every radius below IS the style table's (styles/leafos.styles.json →
 * leafos_styles.h), not a second copy of its number. RADIAL_OS.md §3 gives
 * the radii (88 / 91 / 116 / 118 / 120); the style table owns them now, and
 * this header derives them, so a style edit moves the composition instead of
 * disagreeing with it. The band predicate is the squared comparison, so no
 * pixel can be in two bands (a `<=`/`<` pair on r^2 is a partition; an r^2
 * test on integers never needs a square root).
 *
 * The bezel's outer edge is aperture minus rim width (120 - 2 = 118): the
 * style owns both ends, the subtraction is the only arithmetic here, and the
 * _Static_assert below pins the result, so the derivation cannot drift. */
#define LK_RADIAL_CX 120
#define LK_RADIAL_CY 120
/* THE HUB IS THE MEDALLION (one radius, 88). Both are the style medallion
 * radius itself — not a second copy of 88 — so "the ring's inner radius
 * equals the medallion radius" is true by construction and no sector band
 * can start inside the medallion. */
#define LK_RADIAL_HUB_R LEAFOS_STYLE_MEDALLION_R /* hub fill:  r2 <= 88^2  */
#define LK_RADIAL_RING_IN \
  LEAFOS_STYLE_MEDALLION_R /* item ring: 88^2 < r2 <= 116^2 */
#define LK_RADIAL_RING_OUT LEAFOS_STYLE_SLICE_BAND_OUT
#define LK_RADIAL_BEZEL_IN LK_RADIAL_RING_OUT /* bezel:  116^2 < r2 <= 118^2 */
#define LK_RADIAL_BEZEL_OUT \
  (LEAFOS_STYLE_APERTURE_R - LEAFOS_STYLE_RIM_W)
#define LK_RADIAL_APERTURE_R \
  LEAFOS_STYLE_APERTURE_R /* the rim: nothing is painted past 118 */
/* The item band's mid radius: where a label sits, where the tangent baseline is
 * anchored, and the ONE sample point an angle-to-sector query uses (so the query
 * and the drawing agree by construction). The style label radius. */
#define LK_RADIAL_MID_R LEAFOS_STYLE_LABEL_R
/* ── The approved ring (RADIAL_OS.md §10): dark slices, dim spikes, gaps ──
 *
 * The pie is not a full disc of sectors. The SLICES are the dark annular
 * band r 91..116 (LK_RADIAL_SLICE_IN..LK_RADIAL_RING_OUT): between the
 * medallion rim (88..90) and the slices sits a 1 px wash hairline, and
 * between neighbouring slices sits a 1.2-degree GAP at each boundary — the
 * gap is where the boundary spike shows through (below). The SELECTED slice
 * paints the device SELECTION token; every unselected slice paints it
 * dimmed by LK_RADIAL_SLICE_DIM (dark, not black — the ring reads as one
 * physical surface with one highlight). Both inks are opaque exact
 * RGB222 levels (radial.c sector_ink), so neither checkers under the
 * Bayer pass.
 *
 * The SPIKES are the boundary ornament: ONE dim spike per boundary, an
 * isosceles triangle in (radius, angle) with its apex at
 * LK_RADIAL_SPIKE_APEX_R (72, hidden behind the medallion) widening
 * linearly to LK_RADIAL_SPIKE_HALF_BAM half-width at the outer edge
 * (r = 116). Painted at LK_RADIAL_SPIKE_DIM under the slices — visible as
 * short stubs in the 88..91 annulus and as thin separators inside the gaps,
 * never as a bright bar flanking a label. Integer only: the half-width at
 * radius r is (2974 * (r - 72) + 22) / 44 Q16 units of sine (≈ 2.6 degrees
 * at r = 116, 2974 = round(65536 * sin(2.6 deg))), and the in/out test is a
 * squared cross-product comparison, never an angle and never a root. */
#define LK_RADIAL_SLICE_IN LEAFOS_STYLE_SLICE_BAND_IN
/* Half of the 1.2-degree inter-slice gap, in BAM: 0.6 * 65536 / 360 = 109.
 * Derived from the style gap width (12 decidegrees): half the gap in BAM is
 * gap_x10 * 65536 / 3600 / 2 = 12 * 65536 / 3600 / 2 = 109. */
#define LK_RADIAL_GAP_HALF_BAM \
  ((LEAFOS_STYLE_SLICE_GAP_DEG_X10 * 65536) / 3600 / 2)
#define LK_RADIAL_SPIKE_APEX_R LEAFOS_STYLE_SPIKE_APEX_R
/* 2.6 degrees in BAM: 2.6 * 65536 / 360 = 473. Derived from the style spike
 * half-width (26 decidegrees): half_x10 * 65536 / 3600 = 473. */
#define LK_RADIAL_SPIKE_HALF_BAM \
  ((LEAFOS_STYLE_SPIKE_HALF_DEG_X10 * 65536) / 3600)
/* Unselected slice brightness: the SELECTION token blended at 44/255
 * over the wash, then snapped to the nearest exact level by sector_ink
 * (the returned ink is opaque; 44 is a brightness factor, not a
 * translucency — a translucent ink composites to a non-exact 888 and
 * Bayer-checkers). NOT a style role (T2): no palette role carries 44.
 * The factor scales with the gate's `alpha` in sector_ink. */
#define LK_RADIAL_SLICE_DIM 44
/* Boundary spike brightness: the accent-dim role (SELECTION at 96/255),
 * snapped exact like the slices — dim, but lighter than them. */
#define LK_RADIAL_SPIKE_DIM LEAFOS_STYLE_ACCENT_DIM_ALPHA

/* The derived geometry still orders: medallion-r < slice-band-in <=
 * slice-band-out < aperture. The style header asserts the same relation on
 * its own macros; this asserts it on the names the renderer uses, so a
 * derivation error fails the compile, not a frame. */
_Static_assert(LK_RADIAL_HUB_R < LK_RADIAL_SLICE_IN &&
                   LK_RADIAL_SLICE_IN <= LK_RADIAL_RING_OUT &&
                   LK_RADIAL_RING_OUT < LK_RADIAL_APERTURE_R,
               "radial: medallion-r < slice-band-in <= slice-band-out < "
               "aperture");
/* The arithmetic derivations evaluate to the shipped integers: identical by
 * construction, pinned here so a style edit that moves a token re-verifies
 * instead of silently adopting. */
_Static_assert(LK_RADIAL_BEZEL_OUT == 118,
               "radial: bezel-out is aperture-r minus rim-w (118)");
_Static_assert(LK_RADIAL_GAP_HALF_BAM == 109,
               "radial: gap half-width derives to 109 BAM");
_Static_assert(LK_RADIAL_SPIKE_HALF_BAM == 473,
               "radial: spike half-width derives to 473 BAM");

/* PLAYING's centre medallion (src/components/medallion.c lk_medallion_draw)
 * reuses the component's rotating medallion sampler (`lk_cover_blit_medallion`)
 * at these
 * panel-centre coordinates with `LK_PLAYING_COVER_R` (leafos_core.h) — the
 * same sampler family the HOME hub uses, so one surface serves both screens
 * and the end-of-frame dither is the only quantiser in the path. The
 * medallion shows the rotating cover by default and the CD plate only while
 * a rewind / fast-forward hold is live (the flip side,
 * LK_PLAYING_SCRUB_TICKS); the hit-test radius IS the medallion radius
 * (LK_PLAYING_DEAD_R = LK_MEDALLION_R = 88). */

/* The reading slot: the FIXED angular origin of the grid. The contract does
 * not name it, so this file decides: the top of the panel (270 degrees in the
 * y-down frame, i.e. -16384 BAM). Item 0's bisector is the slot; the sectors
 * do not rotate (docs/INTERACTION.md §2). A pie menu read by a thumb on a
 * round wheel is read at 12 o'clock. */
#define LK_RADIAL_SLOT_BAM 49152

/* Item count. The ceiling is nautilus's NT_POLAR_I_COUNT_MAX (16), asserted in
 * radial.c against the pin so a pin change cannot silently move the skeleton's
 * domain.
 *
 * THE FLOOR IS 2, not 3 (v0.12.0). It was 3 with the reasoning "two sectors is a
 * toggle, not a ring" — and that reasoning was wrong for this product: a
 * two-position ring is EXACTLY what HOME needed once NOW PLAY stopped being a
 * dead sector (owner directive 2026-11-01: the ring offered three choices and
 * two of them landed on blank panels). A floor of 3 silently clamped the
 * two-sector HOME back to three while the layer supplied only two labels, which
 * is precisely the class of quiet lie the gates exist to stop — the frame did
 * not change, and only `golden-frames-core` noticed. nautilus's model already
 * accepts 1..16 (nt_polar_i.h:105), so the floor was leafos's invention and
 * leafos can lower it.
 *
 * A two-sector ring is two half-discs; there is no top slot special case, the
 * seam is still one boundary, and `radial-selection-moves` proves one detent is
 * one item across the whole 2..16 domain. */
#define LK_RADIAL_ITEM_MIN 2
#define LK_RADIAL_ITEM_MAX 16

/* Dirty-band mask: which bands a redraw covers. A turn rotates the ITEM and
 * BEZEL bands and must not touch the HUB (RADIAL_OS.md §6: "a selection change
 * repaints the ring band, not the hub"). */
#define LK_RADIAL_BAND_HUB 0x01u
#define LK_RADIAL_BAND_ITEM 0x02u
#define LK_RADIAL_BAND_BEZEL 0x04u
#define LK_RADIAL_BAND_ALL 0x07u

/* Label orientation (RADIAL_OS.md §9 left this open; decided in §10 there).
 *
 *   TANGENT  the run is perpendicular to the radius, reading along the arc at
 *            the bisector's mid-radius point: a straight chord, because
 *            `lk_text_draw` places ONE angle for the whole line — a curved
 *            baseline would need per-glyph angles and a second layout pass.
 *   RADIAL   the run points outward along the bisector ray, reading from the
 *            hub to the bezel.
 *
 * TANGENT is the default: measured over 3..16 sectors (tools/radialpreview,
 * RADIAL_OS.md §10) it fits at every count where RADIAL does, and it keeps
 * every label the same distance from the edge, which is what makes a ring look
 * like a wheel instead of a starburst. */
#define LK_RADIAL_LABEL_TANGENT 0u
#define LK_RADIAL_LABEL_RADIAL 1u

/* The label's optical centre: the baseline is placed this far 'below' the
 * anchor in the run's own frame (Q8 of an em), because a run's pen sits ON the
 * baseline and cap height is above it. 92/256 em ~= the centre of Arial's cap
 * band (-1491..0 fu of 2048 = 0.728 em, half of it is 0.364 em).
 *
 * NOT a style token (T2): no type step carries an optical-centre fraction.
 * Stays a renderer-local constant. */
#define LK_RADIAL_LABEL_CAP_Q8 92

/* Index mode's glyph size: one large initial, centred on the hub. 56 px fills
 * the 92 px hub diameter with a cap height of ~41 px and leaves the ring
 * legible as a ring.
 *
 * NOT a style token (T2): no type step is 56. Stays a renderer-local
 * constant. */
#define LK_RADIAL_INDEX_EM 56

/* ── The context (owned by lk_core; see leafos_core.h) ────────────────────
 *
 * `lk_radial_t` is declared in include/leafos/leafos_core.h because lk_core
 * embeds it by value: this header includes leafos_core.h, so the struct
 * cannot live here without a cycle. The fields and their contract are the
 * same as when it was caller-owned — the model overlay, the caller's label
 * pointers, the em/mode/arm/index inputs. */

/* The ring's default label size: the style label step (12 px). One em holds
 * across the whole 2..16 count range on the 25 px slice band (RADIAL_OS.md
 * §10), so the struct default, the init default and both layer setups are
 * this one token, not four copies of 12. */
#define LK_RADIAL_EM_DEFAULT LEAFOS_STYLE_TYPE_LABEL_EM_PX

/* ── Setup ────────────────────────────────────────────────────────────────
 *
 * `lk_radial_init` configures the model on the product grid: `count` items,
 * `spacing = LK_TURN / count` (truncated), parked on item 0. It is the ONLY
 * place the grid is configured, so `nt_polar_i_init`'s clamps are the only
 * clamps. A count outside 3..16 is CLAMPED (init cannot report failure, the
 * model's own precedent) — and the renderer's domain is then the model's.
 */
void lk_radial_init(lk_radial_t *r, int count);
void lk_radial_set_count(lk_radial_t *r, int count); /* re-inits: parks item 0 */
int lk_radial_count(const lk_radial_t *r);
int lk_radial_selection(const lk_radial_t *r);
int32_t lk_radial_spacing(const lk_radial_t *r);

/* Labels, em and orientation. `n` is how many strings the table has; entries
 * beyond it are treated as absent. A NULL table clears. */
void lk_radial_labels(lk_radial_t *r, const char *const *labels, int n);
void lk_radial_em(lk_radial_t *r, int em_px);
void lk_radial_label_mode(lk_radial_t *r, int mode);
void lk_radial_arm(lk_radial_t *r, int on); /* 0 disarms: nothing draws */

/* ── The sector labels' drop shadow (v0.10.0) ─────────────────────────────
 *
 * `lk_radial_shadow` writes the ONE shadow the ring's sector labels are drawn
 * with (leafos_core.h: `lk_text_shadow_t` — enable, panel-space angle, distance,
 * blur, grow, opacity, palette slot). NULL clears it. It is a RENDER parameter,
 * not model state: it moves no selection, changes no angle and is deliberately
 * outside the save blob (same rule as the wheel and the CD face — a look is
 * re-armed per session, not persisted as a device fact).
 *
 * DEFAULT OFF. The record starts all-zero and an all-zero record skips the
 * shadow pass entirely, so every committed polar golden is byte-identical
 * until a host arms one; `radial-shadow-off-golden` pins exactly that.
 *
 * The label shadow uses the SAME sampler as the glyphs (one extra tap per
 * pixel, 0 B of state) — there is no blurred bitmap, no CSS filter and no
 * second renderer anywhere in this path. The hub label and the index-mode
 * glyph are deliberately NOT shadowed (see radial.c).
 *
 * `lk_radial_shadow_get` copies the live record out (0 for a NULL context or
 * NULL out), so a host reads the renderer's value instead of mirroring it. */
void lk_radial_shadow(lk_radial_t *r, const lk_text_shadow_t *sh);
int lk_radial_shadow_get(const lk_radial_t *r, lk_text_shadow_t *out);

/* ── Index mode: the contextual UI shift ─────────────────────────────────
 *
 * `glyph_or_index` >= 0 turns index mode ON and shows the FIRST GLYPH of
 * `labels[glyph_or_index]` (uppercased, see lk_radial_initial) as one large
 * glyph (`LK_RADIAL_INDEX_EM`) centred on the hub, with the item-ring labels
 * suppressed. A value < 0 turns it OFF.
 *
 * THE TRIGGER IS `nautilus/nt_scroll`'s, VIA lk_radial_wheel_scroll() above.
 * RADIAL_OS.md §5 gives velocity -> gear -> index mode to the pin, so the
 * POLICY (when, and which item) lives in that call and this entry point stays
 * an INPUT: a caller with a different staging model can still drive it, and
 * nothing in radial.c decides when. Do not add a second velocity test here. */
void lk_radial_set_index_mode(lk_radial_t *r, int glyph_or_index);
int lk_radial_index_mode(const lk_radial_t *r); /* -1 = off */

/* ── Input: one detent, one item, at any speed ────────────────────────────
 *
 * `lk_radial_turn` pushes ONE `spacing` per detent through `nt_polar_i_push`,
 * so the model's own nearest-item reselect moves the selection by exactly one
 * item per detent whatever n is and however fast the detents arrive: a detent
 * is a step in the GRID, not in the finger's BAM travel. (Pushing raw wheel
 * steps instead would move 8184 BAM per click — 12 steps on the shared 96-grid
 * — which is 1.5 sectors at n=12 and 2 at n=16, i.e. a skipped item; that is
 * the mutation `radial-selection-moves` was written to catch.)
 *
 * `lk_radial_wheel` is the same thing wired to the IQS7222A: it drains the
 * click edges `nt_wheel` counted (lk_wheel_take_detents, read-and-clear) and
 * feeds them here, so the wheel's own detent count (sensor clicks per turn)
 * and the ring's item count stay independent — you cannot have "one click is
 * one item" mandated by two different curves.
 *
 * Both return the selection after the move. lk_radial_wheel still drains the
 * wheel's click edges into a caller-side ring (tools, gates); it never
 * touches core selection. */
int lk_radial_turn(lk_radial_t *r, int32_t detents);
int lk_radial_wheel(lk_core *c, lk_radial_t *r);

/* ── ABSOLUTE selection: the ring is a slider (owner directive 2026-10-31) ──
 *
 * `lk_radial_select(r, index)` selects sector `index` (0..count-1) NOW: it
 * pushes `(sel - index) * spacing` through `nt_polar_i_push` — the model's
 * own unit and sign convention, its own nearest-item reselect — and returns
 * the selection the model now reports. The sectors are fixed in panel space
 * (lk_radial_angle), so one angle-to-index mapping on the host is enough to
 * make a tap land on the slice under the finger; there is no relative step
 * accumulation on this path and the wheel's click detents stay on
 * `lk_radial_turn`.
 *
 * An index outside 0..count-1 is a REFUSAL: nothing moves and the CURRENT
 * selection is returned (an off-by-one in a host's angle mapping must not
 * read as a working gesture). -1 only for a NULL context. */
int lk_radial_select(lk_radial_t *r, int index);

/* ── The absolute-grid path: the shipped HOME ring ────────────────────────
 *
 * `lk_radial_turn_steps` pushes `steps` on the shared 96-grid straight into
 * the model as BAM16 (nt_polar_i_push_steps: `steps * 65536 / 96`). That is
 * the motion the shipped home screen uses, and it is deliberately NOT
 * `lk_radial_turn`: a wheel sample is a fraction of a sector, so the grid
 * moves the selection while the sectors stay fixed and the highlight changes
 * only when the command angle crosses a sector's midpoint. Using
 * `lk_radial_turn` here would move the selection one whole item per detent —
 * a 16x gain at 96 grid steps per turn — which is the jumpy ring this path
 * replaced.
 *
 * `lk_radial_tick_to` is one damp step of the model's `phi` toward an explicit
 * target (the live command angle while the finger is traced, the parked angle
 * after the hold window). It does not move the fixed sectors; it keeps the
 * model's selection coordinate consistent. `lk_radial_tick` remains the
 * park-only convenience the radial gates and the preview use.
 *
 * `lk_radial_input` is the core-facing entry (kestrel era: always -1 — no
 * screen owns a polar ring; rotation is the context parameter).
 * `lk_radial_home_tick` is a no-op for the same reason; the picture is
 * fixed. */
int lk_radial_turn_steps(lk_radial_t *r, int32_t steps);
int lk_radial_tick_to(lk_radial_t *r, int32_t target_bam);
int lk_radial_input(lk_core *c, int32_t steps);
void lk_radial_home_tick(lk_core *c);

/* The ring the CURRENT screen owns (kestrel era: NONE — always NULL). Kept
 * for the wasm readbacks' shape; HOME's selection lives in home_sel and
 * BROWSE's in the browse cursor. A caller that picks a context by hand is
 * still a defect. NULL core or menu off also NULL. */
lk_radial_t *lk_radial_active(lk_core *c);

/* ── The STAGED wheel path: nt_scroll decides how far, nt_polar_i where ────
 *
 * RADIAL_OS.md §4/§5: "fast travel is not a different gesture; it is the same
 * gesture with velocity staging", the staging is `nautilus/nt_scroll`, and the
 * ring's own model (`nt_polar_i`) owns the window, the seam, the damp and the
 * snap-exact settle. This entry point is the wiring between the three:
 *
 *   1. lk_wheel_scroll()   drains the detent edges and pushes the model with
 *                          the converted velocity (src/wheel.c) -> ITEMS;
 *   2. `items`             goes through nt_polar_i as ONE push of
 *                          `items * spacing_bam` — the model's own grid unit,
 *                          never a second selection path (a wrap is a
 *                          homomorphism mod count*spacing, so one push of N
 *                          spaced items selects exactly what N pushes of one
 *                          would; the slow path's "exactly one item per
 *                          detent" is preserved because out == steps there);
 *   3. nt_scroll_fast()    drives lk_radial_set_index_mode(), the input that
 *                          used to have no trigger.
 *
 * `remaining_items` is the CALLER's count of items behind the ring — how much
 * list there is to index, which is not the number of visible sectors (the
 * model's window is at most 16). It is the model's §4 "remaining list" input;
 * below NT_SCROLL_INDEX_MIN_ITEMS index mode cannot be entered and a short
 * menu therefore never collapses to a letter. `dt_ticks` is ticks since the
 * previous push (1 at the core's 60 Hz tick).
 *
 * THE GLYPH. Index mode shows the initial of the RANGE a push crossed; this
 * file takes the range's LEADING item (the model's post-push selection, i.e.
 * the item the ring has arrived at) because that is the letter the dwell
 * leaves on screen — a range is read at its end. The character itself is
 * derived from the ring's OWN labels (lk_radial_initial below), never from a
 * hard-coded alphabet, so a ring labelled with numbers or punctuation still
 * collapses to something real. A ring with no usable initial does not enter
 * index mode at all (there is nothing to show, and a blank hub is worse than
 * a labelled ring).
 *
 * Returns the selection after the move (-1 on a NULL argument). */
int lk_radial_wheel_scroll(lk_core *c, lk_radial_t *r, int remaining_items,
                           unsigned dt_ticks);

/* ── The index glyph: derived from the ring's labels ──────────────────────
 *
 * Copies the FIRST UTF-8 scalar of `labels[item]` into `out` (NUL-terminated
 * bytes, at most 4 of them) and returns the byte count, or 0 when the item has
 * no label, an empty one, or `item` is outside the table.
 *
 * UPPERCASED FOR DISPLAY. The ring's labels are lowercase because a label is
 * a word, and the collapse is one large glyph, which is an INITIAL: the first
 * render of the sheet showed a lowercase "r" filling the hub and it reads as a
 * bug, not as a style. ASCII a..z and the Latin-1 supplement's lowercase
 * letters are folded with the language-independent range rule (subtract 0x20);
 * everything else — digits, punctuation, symbols, an uppercase letter — is
 * left exactly as the caller wrote it. A NON-LETTER INITIAL IS NOT AN ERROR:
 * a ring labelled "01", "100%", "#tags" collapses to '0', '1', '#', all of
 * which are one scalar and none of which is special-cased. Nothing here
 * substitutes a letter for a missing glyph: whether the face can draw what we
 * derived is the sampler's answer (an absent codepoint emits no run).
 *
 * Not language-aware case mapping, deliberately: full Unicode casing needs a
 * table, a table is data this core would have to ship, and the faces here are
 * baked to a short codepoint set (FONT_ARTEFACT §2.3). The rule above covers
 * every lowercase letter those faces carry. */
#define LK_RADIAL_INITIAL_MAX 8
int lk_radial_initial(const lk_radial_t *r, int item,
                      char out[LK_RADIAL_INITIAL_MAX]);

/* One damp tick of the model's selection coordinate toward its parked angle
 * (`nt_polar_i_park_target`), snap-exact inside the model's 0.1 degree band.
 * Returns 1 when settled. This does NOT rotate the picture: the sectors are
 * fixed; the highlight follows `sel` (docs/INTERACTION.md §2). */
int lk_radial_tick(lk_radial_t *r);

/* ── Geometry (all of it, so a gate can check it without reading pixels) ──
 *
 * `lk_radial_angle` is the ring's leading edge in BAM16: sector 0 starts here
 * and sector i spans [edge + i*spacing, edge + (i+1)*spacing) modulo a turn
 * (the LAST sector absorbs the truncation remainder, so the n spans add up to
 * exactly LK_TURN).
 * `lk_radial_bisector` is sector i's centre angle.
 * `lk_radial_sector_at` is the owner of a panel pixel: the same function the
 * fill uses, so "the picture" and "the query" cannot disagree. Returns -1 for a
 * pixel outside the item band or outside the aperture. */
int32_t lk_radial_angle(const lk_radial_t *r);
int32_t lk_radial_bisector(const lk_radial_t *r, int item);
int lk_radial_sector_at(const lk_radial_t *r, int x, int y);

/* The same ownership test in POLAR form: which sector owns the direction `bam`?
 * One point at LK_RADIAL_MID_R along the angle, handed to lk_radial_sector_at —
 * not a second implementation. Returns 0..count-1, or -1 outside the model.
 * This is the ONLY angle->index conversion in the product; a host that derives
 * one itself is a second renderer's opinion of the geometry. */
int lk_radial_sector_at_bam(const lk_radial_t *r, int32_t bam);

/* ── Shared ornaments (one implementation, two geometries) ───────────────
 *
 * The approved sp_rays ornament — selected/full vs dimmed slice inks, the
 * gap test, the spike test, the interpolated trig — is implemented in
 * radial.c and read by BOTH the nautilus-grid fill and the kestrel HOME
 * painter (layers.c). Only the boundary rays differ — so the band's own
 * traversal (lk_radial_band_fill) is written once too, and takes them as
 * its arguments. The two inks return opaque exact RGB222 levels (alpha
 * only scales the brightness they snap from), so c_point replaces the
 * wash pixel and no Bayer checker can form. */
lk_rgba lk_radial_sector_ink(const lk_core *c, int item, int sel, int alpha);
lk_rgba lk_radial_spike_ink(const lk_core *c, int alpha);
int lk_radial_in_gap(int dx, int dy, int r2, int32_t rx, int32_t ry);
int lk_radial_in_spike(int dx, int dy, int32_t rx, int32_t ry);
void lk_radial_sincos_q16(int32_t ang, int32_t *sin_q16, int32_t *cos_q16);
/* THE BAND WALK ITSELF, and the only one: the annulus RING_IN..RING_OUT
 * painted once per pixel in the composed form (spike ink, slice wash, gap,
 * sector ink), with `bx[1..n-1]` and (ex, ey) the boundary rays in grid_ray's
 * indexing (ray 0 and ray n are the origin) and `sel` the highlighted sector.
 * `only` >= 0 is the partition probe (that sector's pure slice pixels).
 * lk_radial_fill_sectors calls it with the grid's rays; the former kestrel
 * copy in layers.c was retired with the C pages. Returns the pixels painted. */
int lk_radial_band_fill(lk_core *c, const int32_t *bx, const int32_t *by,
                        int32_t ex, int32_t ey, int n, int sel, int only,
                        int alpha);
/* THE MEDALLION ROTATION, and the only one: the inverse map that turns the
 * destination offset (dx, dy) by the core's medallion angle, clamps into a
 * LK_MEDALLION_D snapshot, QUANTISES AT THE DESTINATION PIXEL and composites
 * one c_point per pixel. `snap` is the caller's 176x176 UNDITHERED RGB444
 * snapshot (2 B/texel: src/components/medallion.c lk_cover_resample for the
 * cover, pack.c snapshot_load for the mount) and the caller keeps its own
 * readiness guard;
 * the angle, the arithmetic and the dither's coordinates are this walk's.
 *
 * The dither belongs HERE and not at snapshot time: (u, v) is art space, so a
 * Bayer phase fixed there rotates with the disc, while (cx + dx, y) is the
 * panel's lattice. Quantising after the inverse rotation keeps the phase on the
 * panel — the same single quantise lk_image_draw and the tile blit make.
 *
 * Both medallion painters call it — src/components/medallion.c
 * lk_cover_blit_medallion (the host-bound cover) and pack.c
 * lk_pack_draw_medallion (the mounted release) — so the rounding, the clamp,
 * the clip and the dither are one fact, not two agreeing copies. The fused
 * `(dx*cos + dy*sin + 32768) >> 16` is deliberate; see the comment on the
 * definition in src/components/medallion.c before touching it. Returns the
 * number of destination rows that painted at least one pixel.
 *
 * NOT lk_image_draw's job, and this is why: that verb's map is a RECTANGLE of
 * destination pixels, so it has no rotation and its 176-px medallion square
 * stops at dx == r - 1 while this walk paints the rim at dx == +r. It is the
 * class that reads and expands the bytes (lk_image_at) and quantises them
 * (lk_color_quant_px); the rotated plot stays here. */
int lk_radial_blit_medallion(lk_core *c, const uint8_t *snap, int cx, int cy,
                             int r);
/* Kestrel-sourced geometry (the shipped HOME ring): boundaries derived from
 * the table at runtime, rays in panel pixels, owner in 0..5. */
void lk_kestrel_bounds(uint16_t b[6]);
void lk_kestrel_rays(int32_t bx[6], int32_t by[6], int32_t *ex, int32_t *ey);
int lk_kestrel_owner(int dx, int dy, const int32_t *bx, const int32_t *by,
                     int32_t ex, int32_t ey);
void lk_kestrel_point(uint16_t centre_bam, int rad, int *px, int *py);

/* ── Drawing ──────────────────────────────────────────────────────────────
 *
 * `lk_radial_draw` paints the bands in `bands` (a LK_RADIAL_BAND_* mask) into
 * the core's working buffer, in the contract's order (hub, item, bezel). The
 * caller owns the backdrop: this draws ON what is already there, so a preview
 * clears first and the shipped frame path would wash first.
 *
 * `lk_radial_fill_sectors` is the item band ALONE, with every pixel painted
 * exactly once with its owner's colour (see TILING in radial.c):
 *   only < 0  every sector
 *   only >= 0 just that one sector (the partition probe: n of these, run
 *             separately, must be disjoint and cover the band)
 * `alpha` scales the sector colours (255 = the composed picture); the tiling
 * gate paints at 128 to prove no pixel is composited twice.
 *
 * `lk_radial_draw_labels` paints ONLY the labels, on a clean buffer: it is the
 * probe `radial-labels-rotated` measures, so "every painted pixel" is a
 * statement about labels and not about the pie under them.
 *
 * Every entry point returns the number of glyph runs drawn (0 when it painted
 * no text), and no-ops on a NULL core / NULL context / disarmed context. */
void lk_radial_draw(lk_core *c, lk_radial_t *r, unsigned bands);
/* The same composition split for the scrim: FACE paints hub art + sectors
 * (everything BELOW the scrim), CTRL paints hub label + sector labels +
 * bezel (everything ABOVE it). lk_radial_draw is face then ctrl, so the
 * skeleton module and every committed gate see the same picture as before. */
void lk_radial_draw_face(lk_core *c, lk_radial_t *r, unsigned bands);
void lk_radial_draw_ctrl(lk_core *c, lk_radial_t *r, unsigned bands);
int lk_radial_fill_sectors(lk_core *c, lk_radial_t *r, int only, int alpha);
int lk_radial_draw_labels(lk_core *c, lk_radial_t *r);
/* ONE sector's label. After the call `lk_text_runs(c)` holds exactly that
 * item's runs, so a gate can read the runs of a sector without re-deriving the
 * style the renderer chose (which would be a test of its own copy). */
int lk_radial_draw_label(lk_core *c, lk_radial_t *r, int item);

/* The per-item label colour slot (LK_TEXT palette index) and the pen the label
 * is drawn at, exposed so the rotated-label gate can check the anchor instead
 * of trusting the draw. `pen_angle` is the run angle the label is laid out
 * with, `pen_x`/`pen_y` the pen origin on the baseline. Returns 0 when the
 * item has no label. */
int lk_radial_label_pen(const lk_radial_t *r, int item, int *pen_x, int *pen_y,
                        uint16_t *pen_angle, uint8_t *colour);

/* ── The status band's pen: the ring band's free-arc line ────────────────
 *
 * The three overlays the status band owns (refusal, back hint, tick clock;
 * src/components/chrome.c lk_layer_ind) ride the item band TANGENTIALLY, placed
 * through this pen: the anchor at
 * the band's mid radius (LK_RADIAL_MID_R) for a CLOCK-frame angle
 * (kestrel's: 0 = 12 o'clock, clockwise — the same units as
 * kestrel_sector_angles), the baseline shifted by the cap fraction
 * (LK_RADIAL_LABEL_CAP_Q8 of an em), drawn with lk_text_draw_styled at
 * the returned run angle. Same machinery as the sector labels
 * (lk_radial_label_pen): the tangent of the clock-β point is panel angle
 * β, flipped by half a turn when the reading direction points leftwards.
 *
 * The per-screen angles are the free arcs (layers.c status_arc_bam names
 * the reasoning):
 *   HOME     17° clock (3096 BAM) — the back/browse boundary gap, offset
 *            toward back clear of the boundary spike; the only HOME string
 *            is the clock (the hint never arms on HOME, a refusal keeps
 *            the centre).
 *   PLAYING  65° clock (11833 BAM) — the right quadrant between the
 *            diagonal divider (45°) and the next glyph (90°), clear of
 *            both corner text rows, the liked pip and the top chevron.
 *   every other screen 180° clock (32768 BAM) — the bottom arc, below the
 *   BROWSE grid, the HISTORY/PLAYLIST row blocks and the titles.
 * A suppressed clock is a decision, an overlapped one is the bug: where
 * no arc is free (a refusal on HOME or PLAYING) the refusal keeps the
 * centre rather than covering a label or a glyph. */
#define LK_STATUS_HOME_BAM 3096
#define LK_STATUS_PLAYING_BAM 11833
#define LK_STATUS_BOTTOM_BAM 32768
void lk_status_band_pen(int32_t clock_bam, int em, int *pen_x, int *pen_y,
                        uint16_t *pen_angle);

#endif /* LEAFOS_RADIAL_H */
