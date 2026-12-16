/* leafos_core.h — the only public surface of leafos-core (LEAFOS §2).
 *
 * No platform headers, no host types. Freestanding, integer-only (D2),
 * allocation-free after init (D3), deterministic (D5): identical
 * (registry, input log, tick count) gives a byte-identical framebuffer
 * on every host. Wall-clock readout is a host job (D1); the core keeps
 * only the tick index.
 *
 * Layout: the caller hands lk_init one arena; the core struct plus the
 * colour working buffer (240x240x3) and the RGB222 frame (240x240) are all
 * carved from it. lk_init returns NULL when the arena is short.
 */
#ifndef LEAFOS_CORE_H
#define LEAFOS_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "leafos_core_events.h"
#include "leafos_core_registry.h"
#include "leafos_styles.h"
#include "leafos_browse.h"
#include "leafos_motion.h"
#include "leafos_pack.h"
#include "lk_text_metrics.h"
#include <sepia/sepia.h>
#include "gyrfalcon.h"
#include "gyrfalcon_color.h"

/* Fixed logical tick rate per build (D6). The panel refresh rate is a
 * profile property and may be lower — never a simulation input. */
#define LK_TICK_HZ 60
/* Bounded per-tick event drain: more than this many events in one tick
 * sets the sticky overflow flag and the remainder is dropped. */
#define LK_EV_MAX 16
/* Steps per selection detent: 96 host steps per turn, 8 detents. */
#define LK_STEPS_PER_DETENT 12
/* Host wheel grid: 96 steps per full turn (both sim and IQS7222C maps). */
#define LK_WHEEL_RANGE 96

/* Largest absolute slider position the EVENT path can carry: lk_wasm_event
 * saturates its a/b/c fields to int16 (src/wasm_bridge.c), so a position
 * arriving as LK_EV_WHEEL_POS tops out at INT16_MAX. That is a wire limit,
 * not a model limit — nautilus's NT_WHEEL_MAX_PERIOD is 21845 and the
 * IQS7222A's maximum Slider Resolution is 255*16 = 4080, so no real sensor
 * configuration reaches it. A host with a wider range must use
 * lk_wasm_wheel_pos (int32), which has no such ceiling. */
#define LK_WHEEL_POS_MAX 32767

/* Opaque word count for the nautilus wheel context (nt_wheel_t is 68 bytes
 * = 17 int32 on the tested ABIs; src/wheel.c static-asserts size AND
 * alignment, so a nautilus change that outgrows this fails the build rather
 * than truncating silently). The context is stored as words because this
 * header must stay compilable WITHOUT the nautilus include path, with only
 * the gfx include dir. That is a contract of the freestanding surface, not
 * a test: no gate here re-checks the include closure.
 */
#define LK_WHEEL_CTX_WORDS 17

/* The HOME ring (docs/RADIAL_OS.md §3, INTERACTION.md §2). The home ring is
 * the product's landing screen: kestrel's six sectors at 60 degrees — back,
 * browse, play, playlist, history, settings — read FROM the generated table
 * (kestrel/views.h: lk_nav_sector_angles / lk_nav_sector_names), never
 * from a leafos copy. There is no leafos sector-angle table: no item-count
 * macro, no slot constant, no per-sector bisector derivation lives in this
 * tree beside kestrel's. The wheel is the context parameter (volume on
 * HOME), never the selection: tap selects a sector absolutely and the link
 * navigates. The selected sector is one byte of live state (home_sel in
 * lk_core), outside the save blob like every other finger fact.
 *
 * HISTORY. Two sectors until the kestrel cut (v0.12.0 owner directive
 * 2026-11-01: PLAY/PAUSE and LIBRARY, LK_POLAR_ITEMS = 2): the ring offered
 * a choice and the route to PLAYING ran through the LIBRARY crate ring. The
 * six-sector ring replaces both the count macro and the crate ring — BROWSE
 * is a cursor grid now (leafos_browse.h), and PLAYING is reached from it. */
/* Finger-recency window: 100 ms at 60 Hz. It was kept for the standalone
 * polar renderer and its preview (both retired): the shipped HOME ring no
 * longer runs the nautilus follow/park tick, so nothing in the core reads
 * this.
 *
 * STYLE REFUSAL (T2): LEAFOS_STYLE_HOLD_TICKS is 30, not 6. The style's
 * hold is the press-and-hold threshold; this was the follow/park recency
 * the tick read. Adopting 30 would stretch the follow window 5x. This
 * keeps 6. */
#define LK_POLAR_HOLD_TICKS 6u

/* Opaque word count for the nautilus polar context (nt_polar_i_t is 8 int32
 * = 32 bytes on the tested ABIs; the retired polar renderer static-asserted
 * size AND alignment, so a nautilus change that outgrew it failed the build
 * rather than truncating silently). Stored as words for the same reason as
 * LK_WHEEL_CTX_WORDS: this header must stay compilable WITHOUT the nautilus
 * include path, with only the gfx include dir (see above). */
#define LK_POLAR_CTX_WORDS 8

/* ── Text drop shadow (v1: the single-tap distance-field shadow) ───────────
 *
 * Sepia bakes the MSDF atlas AND owns the runtime sampler: the leafOS
 * adapter (src/text_raster.c) hands each run, atlas and coverage sink to
 * `sepia_draw_run`. A drop shadow is therefore a SECOND SAMPLE in that one
 * sampler — never a CSS filter, never a blurred copy of the bitmap, never a
 * second renderer.
 *
 * WHY ONE TAP IS ENOUGH. A shadow pixel needs only its own distance sample,
 * so the shadow pass adds **0 B of state** and one sample per shadow pixel:
 *
 *   offset   the shadow pen is the glyph pen shifted by `distance_q8` along
 *            `angle_bam16`, rotated with the same `lk_bam_sincos` authority
 *            the run's own rotation uses (0 = +x, 16384 = +y, y down).
 *            PANEL space, not run space: a shadow is a light source, and a
 *            light does not rotate with the line it falls on.
 *   grow     added to the distance THRESHOLD before the ramp (`bias_px`), so
 *            the shadow's outline spreads (positive) or shrinks (negative).
 *            It moves no glyph geometry — it lifts coverage along the ramp,
 *            exactly as the optical-weight bias does.
 *   blur     widens the distance-to-coverage ramp: the ramp is DIVIDED by
 *            (1 + blur_q8/256), so a 0 blur is the field's own 1 px edge and
 *            2 px of blur spreads the same edge over 3 px. One divide per
 *            RUN, not per pixel.
 *   opacity  scales the paint's alpha: a = (token_a * opacity + 127) / 255.
 *   colour   a system-colour SLOT (LK_TOKEN_TEXT / LK_TOKEN_BASE /
 *            LK_TOKEN_SELECTION), the same token row the glyph colour
 *            indexes. There is no second palette: the Look page can
 *            already make any of the three any colour, so arbitrary RGB is
 *            reachable from the theme and does not belong in this struct.
 *
 * WHAT IS DELIBERATELY NOT HERE (the v2 fork, stated rather than implied):
 * arbitrary RGB beyond the token row, blend modes, inner shadows, knockout
 * and slice-shaped (per-glyph/per-shape) shadows. Each of those needs either
 * a second colour source or a second pass over the field; none of them is a
 * parameter of this one-tap contract, and shipping them as "shadow" would be
 * a different feature wearing its name.
 *
 * INTEGER ONLY (AGENTS.md §2): no float, no heap, no RNG, no libm. Every
 * field is an integer in the core's own units and every conversion is a
 * 64-bit multiply plus one truncating divide.
 *
 * SHADOW OFF IS BYTE-IDENTICAL BY CONSTRUCTION. `enable == 0` (and
 * `opacity == 0`, a shadow that paints nothing) skips the pass entirely, so
 * the frame is the frame the glyphs alone produce — the committed text and
 * polar goldens cannot move because of a field nobody set. `LK_TEXT_SHADOW_NONE`
 * is that value, and an all-zero struct IS it (so `{0}` is the off state).
 */
#define LK_TEXT_SHADOW_OPACITY_MAX 255u
typedef struct {
  uint8_t enable;      /* 0 = no shadow pass at all (byte-identical draw) */
  uint8_t colour;      /* LK_TOKEN_TEXT/BASE/SELECTION; else nothing */
  uint8_t opacity;     /* paint alpha scale, 0..255 (0 = no pass) */
  uint8_t reserved;    /* pinned 0: room for a v2 field without a move */
  uint16_t angle_bam16; /* offset direction, BAM16, PANEL space */
  int16_t distance_q8;  /* offset length, Q8 pixels (signed) */
  uint16_t blur_q8;     /* extra ramp width, Q8 pixels (0 = the field's) */
  int16_t grow_q8;      /* distance-threshold bias, Q8 pixels (signed) */
} lk_text_shadow_t;

/* The off/none value, spelled so a caller can write it as a constant. */
#define LK_TEXT_SHADOW_NONE                                                    \
  { 0u, 0u, 0u, 0u, 0u, 0, 0u, 0 }

/* The retired radial renderer's context, held BY VALUE in lk_core with the
 * same size and fields as before: live code uses the type only as a size
 * unit, and removing it would move sizeof(lk_core). This header cannot
 * include src/radial.h (which includes this header). */
typedef struct {
  int32_t polar[LK_POLAR_CTX_WORDS]; /* nt_polar_i_t overlay */
  const char *const *labels;         /* caller-owned strings, never copies */
  int nlabels;
  int16_t em_px;
  uint8_t label_mode;
  uint8_t armed;      /* 0 = every renderer entry point draws nothing */
  int16_t index_glyph; /* -1 = labels; >= 0 = index mode on item i */
  /* The sector labels' drop shadow (formerly set by lk_radial_shadow). It
   * is OFF by default — an all-zero record. 12 B, and it is a render
   * parameter, not layout state: the 14 B glyph run is untouched. */
  lk_text_shadow_t shadow;
} lk_radial_t;

/* Opaque word count for the nautilus SCROLL context (nt_scroll_t is 13 int32
 * = 52 bytes on the tested ABIs; src/wheel.c static-asserts size AND
 * alignment). Same rule as the three contexts above: words in this header so
 * it needs no nautilus include, and a pin layout change is a build error in
 * the TU that overlays the type rather than silent corruption.
 *
 * WHY IT IS HERE AT ALL. docs/RADIAL_OS.md §5 gives velocity -> gear -> index
 * mode -> click cadence to `nautilus/nt_scroll`, and §4 makes that model the
 * trigger for the ring's collapse to one glyph. The model's state is
 * caller-owned by its own contract (NT_SCROLL_CTX_WORDS, "a plain int32_t word
 * array a caller can overlay"), so it lives in the caller's arena exactly as
 * the wheel's and the polar context's do (AGENTS.md §2 determinism: two cores
 * in one process must not share a scroll). */
#define LK_SCROLL_CTX_WORDS 13

/* Opaque word count for the morpho CD-effect context (mg_cd_state is 14 bytes
 * of fields, padded to 16 = 4 int32 on the tested ABIs; src/cd.c
 * static-asserts size AND alignment). Same reason as the two above: the effect
 * is a pin, and this header must not include it. */
#define LK_CD_CTX_WORDS 4

/* Arena budget: struct + 172800 work + 57600 fb + 61952 medallion snapshot
 * + slack. (The 2048 B 128x128 mono debug frame left this budget with
 * gyrfalcon's 1-bit rasteriser — see src/draw.c.) The glyph run array below
 * lives inside lk_core: 96 runs x 14 B = 1344 B of it. src/draw.c
 * static-asserts that sizeof(lk_core) + work + fb + snapshot still fits this
 * number. The snapshot is the area-averaged, UNDITHERED medallion cover at
 * RGB444 (LK_MEDALLION_SMALL_BYTES, src/components/medallion.c — two bytes per
 * texel, because the
 * dither belongs at the destination pixel, not to the art): per-core arena
 * state, not a struct member, so it costs headroom and no ABI.
 *
 * THE TAIL'S FIRST FOUR REGIONS, in this order (lk_med_small, lk_pack_mem,
 * lk_user_mem and lk_sketch_mem below compute them; the state, motion and
 * stage regions follow below):
 *
 *   [0, aligned sizeof)  lk_core
 *   + work, + fb
 *   + LK_MEDALLION_SMALL_BYTES   the medallion snapshot (components/medallion.c)
 *   + LK_PACK_ARENA_BYTES        the mounted catalog (pack.c, leafos_pack.h)
 *   + LK_USER_ARENA_BYTES        the user image (user.c, leafos_user.h)
 *   + LK_SKETCH_ARENA_BYTES      the sketch producer (sketch.c, leafos_sketch.h)
 *
 * The second is why this budget grew no struct field (see the pack note):
 * sizeof(lk_core) is untouched, so the `text-raster-headroom` gate keeps its
 * exact-size claim, and a mount's ~2.5 KB comes out of the slack this number
 * has always carried. src/pack.c static-asserts the WHOLE sum against this
 * budget, which is the assert draw.c cannot make for a region it does not
 * know about. The third region is the same argument one more time: LIKED, the
 * playlists and the history sessions are a PERSISTED USER IMAGE
 * (leafos_user.h), it is 4,848 B of state, and it costs the struct nothing —
 * src/user.c static-asserts the sum that includes it, which is the only assert
 * that covers the arena end to end.
 *
 * THE FOURTH REGION is the SKETCH PRODUCER: the op writer, the pen it binds and
 * the ops buffer the p5-shaped verbs append to (include/leafos/leafos_sketch.h,
 * src/sketch.c). It is the same argument a fourth time — a page draws through
 * `lk_core *c`, so a second pen and a second writer would be exactly the
 * "second ink authority" the sketch verbs exist to delete, and there is no
 * field to add without moving sizeof(lk_core). It is 1,536 B: 96 B of header
 * (writer + pen + the region's own frame counter) and 1,440 B of ops, which is
 * more than one 255-vertex polygon op (1,025 B) with room for the ring's own
 * segment. src/sketch.c static-asserts the WHOLE sum, and the slack restated:
 * 307,712 - (4,304 + 172,800 + 57,600 + 61,952 + 3,328 + 4,864) = 2,864 B
 * after the first four regions; the sketch takes 1,536, the state channel 384
 * and the motion registry 464, leaving exactly 480 B for the stage windows.
 * It is NOT zeroed by lk_init (src/tick.c is not part of the sketch change):
 * the region identifies itself and initialises on first use, which is why
 * nothing in lk_init has to know it exists. */
#define LK_CORE_ARENA_BYTES (245760 + 61952)

/* Arena budget for the user image region (the tail's third block): the state is
 * 4,848 B (leafos_user.h lk_user_state_t, static-asserted in src/user.c) and
 * this is the number that budget is pinned at, 8-aligned so a later field with
 * an 8-byte member cannot straddle it. It is deliberately NOT part of
 * LK_CORE_ARENA_BYTES: the arena had the slack, so the user image costs the
 * budget (and every `text-raster-headroom` figure a consumer pins) nothing. */
#define LK_USER_ARENA_BYTES 4864u

/* Arena budget for the sketch producer (the tail's fourth block): the op
 * writer, the pen and the ops buffer, 1,536 B. The ops arena inside it is
 * what is left after the header, and it is sized so that the largest single
 * op the wire can carry — a 255-vertex polygon, 1,025 B with its count and
 * opcode — always fits: a sketch that could not emit one legal op is a
 * producer the wire's own domain cannot use. src/sketch.c static-asserts that
 * both the header and that op fit, and the whole tail sum against
 * LK_CORE_ARENA_BYTES. It is deliberately NOT part of LK_CORE_ARENA_BYTES: the
 * arena had 1,512 B of slack left after this region, so nothing a consumer
 * pins (the text-raster-headroom figure) moved. */
#define LK_SKETCH_ARENA_BYTES 1536u

/* INTERNAL validation scratch, not an ABI or a consumer-visible region: two
 * windows in the last 480 B of the arena, one per load/mount caller. The
 * image and the mount are parsed into a core's own window and committed only
 * after every check passes, so two cores in one process cannot share a stage.
 * sizeof(lk_core) 4,304 (8-aligned) + 172,800 work + 57,600 fb + 61,952
 * snapshot + 3,328 pack + 4,864 user + 1,536 sketch + 384 state + 464 motion
 * = 307,232 of 307,712 B: this region consumes the exact 480 B remainder,
 * without growing any of the six budgets above. The end-to-end asserts in
 * src/user.c and src/state.c fail the build if that arithmetic drifts. */
#define LK_STAGE_ARENA_BYTES 480u
#define LK_USER_STAGE_BYTES 128u
#define LK_PACK_STAGE_BYTES 352u
_Static_assert(LK_STAGE_ARENA_BYTES ==
                   (LK_USER_STAGE_BYTES + LK_PACK_STAGE_BYTES),
               "the stage window splits exactly between user and pack");
_Static_assert((LK_USER_STAGE_BYTES % 8u) == 0u,
               "the pack stage starts 8-aligned, like the arena tail");

/* ── Text layout: the glyph run (docs/GLYPH_RUN.md) ────────────────────────
 *
 * One positioned glyph. 14 bytes EXACTLY, which is an ABI fact, not a
 * detail: the run array is the device/browser parity surface (GLYPH_RUN §3)
 * and a backend reads it as a packed array out of linear memory. The nine
 * fields are 4 x 2 B + 6 x 1 B = 14 B, alignment 2, so there is NO padding on
 * any ABI this project targets (src/text.c static-asserts the size and every
 * offset): every byte of a run is a field, and a run array has no indeterminate
 * bytes in it.
 *
 *   atlas_index  glyph slot from the metrics table, copied verbatim
 *   x, y         PEN ORIGIN on the baseline, WHOLE panel pixels: the FLOOR of
 *                the exact pen (see frac_x/frac_y). The backend adds the ink
 *                bearings from the same metrics table.
 *   angle_bam16  the angle the layout was asked for, verbatim; the backend
 *                rotates the glyph itself with it
 *   em_q8        em size in pixels, Q8 (32 px -> 8192) — the authority for
 *                size, never an atlas property (GLYPH_RUN §2.3)
 *   color        palette index, not an RGBA value (GLYPH_RUN §2.4)
 *   flags        bit1 = optical weight compensation DISABLED for this run
 *                (copied from lk_text_style_t.flags); every other bit 0
 *   frac_x,      the SUB-PIXEL pen, Q8 of a pixel, in [0, 256): the exact pen
 *   frac_y       is `x + frac_x/256` pixels (idem y). A run is never a
 *                rounded position any more — 96 glyph advances that each
 *                truncate independently put every inter-glyph gap up to 1 px
 *                wrong, in arbitrary directions, which is exactly what
 *                "bad letter spacing" looks like (GLYPH_RUN §2.1).
 *
 * FRACTION SIGN CONVENTION: `x` is the FLOOR, not the truncation toward zero
 * that §3 uses for a single conversion, so the fraction is always
 * NON-NEGATIVE and can never wrap into a large positive number. A pen at
 * -0.25 px is therefore x = -1, frac_x = 192, never x = 0, frac_x = -64 (a
 * uint8 cannot hold that) and never x = 0, frac_x = 192 (that would place the
 * glyph at +0.75 px). For a non-negative pen floor == truncation toward zero,
 * so an upright, integral line is byte-identical to the pre-fraction code.
 * src/text.c static-asserts the convention's arithmetic; the sampler applies
 * it as ONE translation of the pen before the rotation (src/text_raster.c).
 */
typedef sepia_run_t lk_glyph_run_t;

/* Run flag: optical weight compensation is OFF for this run. Same bit the
 * style carries (lk_text_style_t.flags bit1), copied through layout so the
 * sampler can honour it: the exactness gates and text-raster-full-coverage
 * draw with it off, because a size-dependent bias is a deliberate departure
 * from "the coverage is the field" and those gates pin exactly that. */
#define LK_TEXT_RUN_NO_OPTICAL SEPIA_RUN_NO_OPTICAL

/* Run capacity: a fixed member of lk_core, never allocated. 96 runs is a full
 * 240 px line at em 32 through the widest glyphs the fixture font has, and a
 * screen's worth of text fits in 1344 B (14 B a run). A layout whose string
 * needs MORE is refused as a whole (0 runs, see lk_text_layout): a truncated
 * line is a wrong line, and half a string would render as a plausible-looking
 * bug. */
#define LK_TEXT_MAX_RUNS 96

/* ── The text style (GLYPH_RUN §2.6): letter-spacing and alignment ─────────
 *
 * Passed BY POINTER to lk_text_layout_styled, so a NULL style is the same as
 * an all-zero one and lk_text_layout stays exactly what it was (a wrapper with
 * a zero style — every existing caller and gate is untouched).
 *
 *   tracking_q8  added to EVERY inter-glyph gap, 1/256 em. An EM-relative
 *                unit, not a pixel: 64 = a quarter of an em, which is 8 px at
 *                em 32 and 16 px at em 64. (A pixel unit would make tracking
 *                invisible at small sizes and lopsided at large ones — and at
 *                1/256 px, +64 would be a quarter of a PIXEL, which is below
 *                what the panel can show.)
 *   word_q8      extra advance carried by U+0020 — and ONLY U+0020: not
 *                U+00A0, not U+2003, not a tab. Those other space-like
 *                scalars are ordinary glyphs here, and a face that has no
 *                glyph for one emits no run at all, so there is nothing to
 *                widen.
 *   align        0 left, 1 centre, 2 right. Anything else is REFUSED (0 runs),
 *                not clamped: an alignment this core does not know must not
 *                silently draw as left.
 *   flags        bit0 = trim the FIRST glyph's left ink bearing (optical
 *                margin: the ink starts at the origin, and the whole line
 *                shifts left by that bearing); bit1 = disable optical weight
 *                compensation (copied verbatim into the runs' flags).
 */
typedef struct {
  int16_t tracking_q8;
  int16_t word_q8;
  uint8_t align;
  uint8_t flags;
} lk_text_style_t;

#define LK_TEXT_ALIGN_LEFT 0u
#define LK_TEXT_ALIGN_CENTRE 1u
#define LK_TEXT_ALIGN_RIGHT 2u

#define LK_TEXT_STYLE_TRIM_LEFT 0x01u
#define LK_TEXT_STYLE_NO_OPTICAL 0x02u /* == LK_TEXT_RUN_NO_OPTICAL */

/* ── Optical weight compensation (the sampler's size-dependent bias) ───────
 *
 * MSDF keeps SHAPE at any scale but not WEIGHT: below the bake size the stroke
 * edges are resampled and land mid-ramp, so em 24 against a 32 px bake reads
 * thinner than em 32 does. The sampler adds this bias to the distance before
 * the ramp (src/text_raster.c §5):
 *
 *   bias_q8 = (bake_px > em_px) ? ((bake_px - em_px) * K_Q8) / bake_px : 0
 *   bias_q8 = min(bias_q8, LK_TEXT_OPTICAL_MAX_Q8)
 *   d       = median - 128 + (bias_q8 >> 8)
 *
 * K_Q8 was chosen by MEASUREMENT on the reference face (upm 1000, bake 32)
 * over the string "Handgloves" — mean coverage per inked pixel, and ink mass
 * per em square (the size-invariant one). A second string ("Svelte", with a
 * solid-pixel count) is tabulated in GLYPH_RUN §9 and agrees:
 *
 *   em  bias OFF  mean / weight          bias ON   mean / weight
 *   16   125.0 / 237,976                 138.1 / 300,632   (+10.5% mean)
 *   24   147.2 / 239,069                 156.0 / 270,652   (+ 6.0% mean)
 *   32   168.8 / 239,772                 168.8 / 239,772   (unchanged)
 *   48   191.1 / 228,819                 191.1 / 228,819   (unchanged)
 *
 * The mass per em square is already flat — small text does not lose AREA.
 * What falls off below the bake size is DENSITY: 99% of the ink at em 16 sits
 * mid-ramp against 68% at em 32, so the same text reads GREY rather than
 * solid. This bias lifts the density and moves no glyph edge, and K = 8192
 * closes 41% of the em 24 gap while growing ink area 7% (14% at em 16).
 * Larger constants were measured and rejected: 12288 and 16384 buy mean
 * coverage only by visibly fattening the strokes (ink area +20%, +26%), which
 * is dilation by another name.
 *
 * It only ever ADDS coverage (never dilates, never moves a glyph's geometry),
 * it is exactly 0 at em >= bake, and it is clamped by MAX_Q8 so a 1 px em
 * cannot invent a stroke — at or below em 16 the clamp binds and the bias is
 * constant, which is what "bounded, not a runaway" means here. */
#define LK_TEXT_OPTICAL_K_Q8 SEPIA_OPTICAL_K_Q8
#define LK_TEXT_OPTICAL_MAX_Q8 SEPIA_OPTICAL_MAX_Q8

/* The sampler's coverage row buffer (src/text_raster.c): one panel row, so it
 * is exactly LK_COLOR_W bytes and lives in lk_core rather than on the wasm
 * stack (the module has a 16 KiB stack for everything). A destination box
 * cannot be wider than the panel after clipping, so 240 B is the whole row. */
#define LK_TEXT_ROW_BYTES 240

/* Largest em layout accepts, in pixels. `em_q8` is a uint16, so em_px must
 * satisfy em_px * 256 <= 65535; 255 is also wider than the 240 px panel, so
 * nothing above it can be a real text row. */
#define LK_TEXT_EM_PX_MAX 255

/* The units-per-em range a metrics table may declare. BOTH ends are refusals
 * at bind, not clamps:
 *
 *   upm == 0 (or negative)  is the division §3 does — refused, so no division
 *                           on this path can ever see a zero, at bind or in
 *                           layout.
 *   upm >  LK_TEXT_UPM_MAX   makes ONE font unit contribute less than one
 *                           quantum of the Q16.16 intermediate: a unit is
 *                           em_px * 65536 / upm >= 1 iff upm <= em_px * 65536,
 *                           and the smallest em layout accepts is 1, so the
 *                           bound is 65536. Past it the fixed-point form would
 *                           silently drop advances the integer pixel step
 *                           could still show — a units mix-up (px declared as
 *                           font units) rather than a design grid.
 *
 * Within [1, 65536] the conversion cannot overflow ANY type it touches: the
 * widest pen a full line can reach is LK_TEXT_MAX_RUNS * (INT16_MAX advance +
 * INT16_MAX kern) = 6,291,360 font units, so the int64 numerator peaks at
 * 6.29e6 * 255 * 65536 = 1.05e14 — 87,000x inside INT64_MAX — and the int16 run
 * field saturates on the way out. That is the bound's whole job: every upm the
 * core accepts is one where the arithmetic provably fits (see src/text.c). */
#define LK_TEXT_UPM_MIN SEPIA_UPM_MIN
#define LK_TEXT_UPM_MAX SEPIA_UPM_MAX

/* Save blob sketch (save.c, KIN_SPEC §4 / O8): magic + version + length +
 * packed LE payload + crc32. O8 stays OPEN: the ≤4 KB budget is assumed.
 *
 * LK_SAVE_LEN IS 32 AND STAYS 32. The blob is SETTINGS-shaped and frozen: a
 * resume restores registry state, never where the finger was, and it does not
 * grow a like, a playlist or a session either. User state is a SECOND image
 * with its own magic/version/length/crc (leafos_user.h, LK_USER_IMAGE_BYTES =
 * 4814) over a caller buffer, so "persist the playlist" never means "add 4 KB
 * to the 46-byte blob". src/user.c and src/pack.c both static-assert this
 * number, which is the tripwire for the next person who reaches for it. */
#define LK_SAVE_MAGIC0 'L'
#define LK_SAVE_MAGIC1 'K'
#define LK_SAVE_MAGIC2 '0'
#define LK_SAVE_MAGIC3 '1'
#define LK_SAVE_VERSION 1u
#define LK_SAVE_LEN 32u

typedef struct {
  uint16_t type;
  int16_t a, b, c;
} lk_event;

/* Machine profile (LEAFOS §4). kin-base first: the emulator targets the
 * SiFli base tier before kin-pro; behaviour is identical, only the cost
 * report and deadline margins differ. */
typedef struct {
  char name[12];
  uint32_t tick_hz;
  int panel_w, panel_h;
  int cpu_mhz;
  int audio_khz;
} lk_profile;

extern const lk_profile LK_PROFILE_KIN_BASE;
extern const lk_profile LK_PROFILE_KIN_PRO;

/* Activation feedback: how long the index ring stays lit after a tap that
 * activated something. 6 ticks = 100 ms at the core's fixed 60 Hz — inside the
 * ~400 ms Doherty threshold (INTERACTION §1) with room to spare, and short
 * enough that a second tap re-arms it rather than stacking.
 *
 * STYLE REFUSAL (T2): LEAFOS_STYLE_FLASH_TICKS is 12, not 6. The style's
 * flash is a different (longer) linger than the shipped 100 ms feedback this
 * macro pins; adopting it would change every tap frame. This keeps 6.
 * (tests/style-allowlist.json records the style-table side of the split.) */
#define LK_FLASH_TICKS 6

/* Seek range: a normalised track position, 0..255 — the same width as `volume`,
 * and for the same reason (one byte, one arc, no unit argument with the host). */
#define LK_SEEK_MAX 255

/* 30 ticks = 500 ms at 60 Hz: long enough to read a value you just turned to,
 * comfortably inside "the last thing I touched is what I see".
 *
 * STYLE REFUSAL (T2): LEAFOS_STYLE_PARAM_TICKS is 45, not 30. Adopting it
 * would hold the context arc half as long again on every turn. This keeps 30. */
#define LK_PARAM_TICKS 30

/* 120 ticks = 2 s at 60 Hz: long enough to read "HOLD = HOME" on arrival, short
 * enough that it never becomes furniture. */
#define LK_HINT_TICKS 120

/* ── Refusals (v0.12.0) ───────────────────────────────────────────────────
 *
 * Before this, every refusal in the core was a silent `return`: a bad blob, an
 * out-of-range sector, an empty crate, an unknown screen id. `docs/INTERACTION.md`
 * §4.5 says a failure that is not shown is WORSE than one that is shown, and the
 * owner's directive was "visibly refused" — so a refusal now has a name, a
 * transient panel line, and a readback the host can log.
 *
 * The line is TRANSIENT (LK_REASON_TICKS) and it REPLACES the clock while it
 * lives — on the item band's free arc where there is room, in the centre
 * where the longest refusal fits no arc (HOME, PLAYING) — because a refusal
 * is more urgent than the time of day. 90 ticks = 1.5 s at 60 Hz: long
 * enough to read four words, short enough that it leaves on its own. */
#define LK_REASON_TICKS 90

typedef enum {
  LK_REASON_NONE = 0,
  LK_REASON_BAD_BLOB,   /* lk_load: magic, length or crc refused        */
  LK_REASON_BAD_VERSION,/* lk_load: version newer than this core knows   */
  LK_REASON_BAD_SAVE,   /* lk_save: the caller's buffer is too small    */
  LK_REASON_OUT_OF_RANGE,/* a sector index or a screen id that cannot be */
  LK_REASON_EMPTY_CRATE,/* BROWSE with nothing in it (kept name: the     */
                        /* crate is the grid's item source)               */
  LK_REASON_NO_RING,    /* rotation where no ring owns the wheel        */
  LK_REASON_PACK,       /* a pack mount/edit refused (leafos_pack.h has  */
                        /* the specific code; the panel says the class)  */
  LK_REASON_QUEUE_END,  /* NEXT/PREV at the end of the playing queue with */
                        /* repeat OFF: the cursor parks, nothing moves   */
  LK_REASON_NO_QUEUE,   /* PLAYLIST's LOAD reached the transport with no  */
                        /* queue to push into (see lk_playlist_load_row) */
  LK_REASON_NO_CATALOG, /* LIKED is a record bitset; this build has no     */
                        /* record -> (release, track) map to push         */
  LK_REASON_PLAYLIST_FULL, /* a playlist refused an append at its 64 bound */
  LK_REASON_COUNT
} lk_refusal;

/* Screen ids (data rows in screens.c). The ids ARE kestrel's screen ids
 * 1:1 (kestrel/views.h: LK_NAV_SCREEN_HOME/BROWSE/PLAY/PLAYLIST/HISTORY/
 * SETTINGS = 0..5): a sector link target from the table IS a leafos screen
 * id, so navigation needs no translation table of its own. leafos PLAYING
 * is kestrel PLAY (the transport screen is a verb, not a time — renamed
 * from NOW PLAY 2026-11-06, value unchanged at 2; the alias keeps any
 * out-of-tree reader compiling). LIBRARY (1) is deleted: BROWSE owns id 1
 * as the cursor grid (leafos_browse.h). Migration note: any blob, log or
 * test naming screen 1 LIBRARY means BROWSE now. */
typedef enum {
  LK_SCREEN_HOME = 0,
  LK_SCREEN_BROWSE = 1,
  LK_SCREEN_PLAYING = 2,
  LK_SCREEN_NOWPLAY = 2, /* historical alias: NOW PLAY -> PLAYING */
  LK_SCREEN_PLAYLIST = 3,
  LK_SCREEN_HISTORY = 4,
  LK_SCREEN_SETTINGS = 5,
  LK_SCREEN_COUNT = 6
} lk_screen_id;

/* ── The medallion: ONE clipped draw area on every screen ─────────────────
 *
 * There is exactly ONE centre radius in this product: LK_MEDALLION_R = 88.
 * It replaces the three inconsistent centres (the HOME/BROWSE hub at 46,
 * the PLAYING dead zone at 38, the PLAYING cover art at 32). The ring's
 * inner radius (radial.h LK_RADIAL_HUB_R / LK_RADIAL_RING_IN) IS this
 * constant, so no sector band starts inside it; the hit test on every
 * screen refuses input inside it (the cover owns it: HOME, BROWSE and
 * PLAYING alike); and the art fills it. Every screen draws its centre
 * through lk_medallion_draw (src/components/medallion.c) instead of owning
 * centre code, and every centre pixel goes through lk_medallion_inside (the
 * same component) — the one
 * circle clip — so prims painted inside the medallion can never leak past
 * radius 88.
 *
 * DEFAULT CONTENT is the currently playing cover, ROTATING one small step
 * per second: the medallion angle is ((tick / 60) % 64) * LK_MEDALLION_STEP_BAM
 * (lk_medallion_angle, components/medallion.c) — a whole-second step of 1024
 * BAM (5.625 deg,
 * a full turn in 64 s), advanced exactly every 60 ticks, deterministic, and
 * driven by the tick counter, never a clock. The sampler reads the
 * area-averaged, UNDITHERED medallion snapshot at RGB444 (components/medallion.c
 * lk_cover_resample), never the bound full-size source, and quantises each
 * destination pixel with the frame writer's own Bayer dither at its PANEL
 * coordinate (components/medallion.c lk_radial_blit_medallion) — so the dither
 * phase is the
 * panel's and does not rotate with the art. That quantise is the only one in
 * the path; the end-of-frame pass then snaps its exact levels through
 * unchanged.
 *
 * THE SCRIM is the wheel state: a wheel turn that changes volume (HOME) or
 * seek (PLAYING) stamps scrim_touch with the tick (lk_apply_param, input.c),
 * and lk_scrim_alpha derives a 50%-black MEDALLION disc from the tick
 * difference — 0 before any such turn, ramping 32/64/96/128 over the first
 * 4 ticks, holding 128, then fading linearly to 0 over the last 32 of 180
 * idle ticks. The disc is r88 at (120,120), r64 on BROWSE's CoverFlow
 * centre; it never covers the whole screen. No tap, hold, screen arrival
 * or BROWSE cursor walk stamps it. It is a pure function of (stamp tick,
 * now tick): no per-tick counter, no clock, no heap. lk_draw paints it ABOVE the face (wash, sectors, medallion art) and
 * BELOW the controls (labels, glyphs, dividers, bezel, status), so glyphs
 * and dividers stay bright. It is visual only: taps during the scrim still
 * fire (input.c never reads it). Outside the save blob: a moment, not state
 * to resume.
 *
 * T2: the radius, the strength and the idle curve below are the style table's
 * (styles/leafos.styles.json → leafos_styles.h), not second copies of its
 * numbers. LK_MEDALLION_R IS LEAFOS_STYLE_MEDALLION_R (88 == 88); the scrim
 * strength IS the scrim role's alpha (128 == 128); the idle ticks ARE the
 * scrim-fade motion token (180 == 180). Identical by construction: the
 * compiled frames are unchanged, and tests/style-allowlist.json pins every
 * literal that still only coincides with a token value. */
#define LK_MEDALLION_R LEAFOS_STYLE_MEDALLION_R
/* The medallion snapshot's own resolution and depth: the full 2r square
 * (176x176) at RGB444, 2 B per texel = 61,952 B, UNDITHERED. The depth is the
 * point of the format change that moved the dither: an RGB222 texel is a
 * DECISION about one panel cell, and the snapshot does not know which panel
 * cell it will land on (the medallion rotates). RGB444 keeps the box average
 * at four bits per channel — the precision the averaging computed — and
 * the medallion component quantises it at the destination pixel, where a Bayer
 * phase means something. The snapshot lives in the arena TAIL, past work + fb
 * (lk_med_small in this header): it is per-core arena state like work and fb,
 * but it is NOT a
 * member of lk_core, so sizeof(lk_core) does not move and the headroom gate
 * keeps its exact-size claim. lk_init (tick.c) does not carve it — the address
 * is base + aligned sizeof + work + fb, recomputed in one place (lk_med_small)
 * — and it is never zeroed: lk_cover_bind writes every byte on every bind, and
 * unbound cores never read it (cover_src == 0 guards both draws). */
#define LK_MEDALLION_D (2 * LK_MEDALLION_R)
#define LK_MEDALLION_BPP 2u /* RGB444: two bytes per texel */
#define LK_MEDALLION_SMALL_BYTES                                               \
  ((size_t)LK_MEDALLION_D * (size_t)LK_MEDALLION_D * (size_t)LK_MEDALLION_BPP)
/* One medallion step per second: 1024 BAM = 5.625 deg, a full turn in 64 s.
 * Small enough to read as resting art, large enough that the t/t+59/t+60
 * gate can see it move (the rim travels ~9 px a step). */
#define LK_MEDALLION_STEP_BAM 1024
/* The scrim's full strength: the scrim role's alpha (BASE at 128/255). */
#define LK_SCRIM_MAX LEAFOS_STYLE_SCRIM_ALPHA
/* Idle ticks before the scrim is fully gone: the scrim-fade motion token. */
#define LK_SCRIM_IDLE_TICKS LEAFOS_STYLE_SCRIM_FADE_TICKS

/* ── Navigation stack + PLAYING state (kestrel era) ─────────────────────────
 *
 * Back is the generated nav stack, not a gesture and not a leafos re-implementation:
 * the back sector resolves to LK_NAV_LINK_POP through lk_nav_resolve and
 * pops exactly ONE screen off the lk_nav_stack_t in lk_core (src/screens.c
 * overlays it — this header stays compilable without the nav include
 * path, same rule as the nautilus contexts). Pop at root is refused
 * (LK_NAV_REFUSED): the screen does not move. The stack, the PLAYING liked
 * bits, the HOME selection and the BROWSE cursor sit OUTSIDE the 46-byte
 * LK01 save blob (save.c): a resume restores registry state, never where
 * the finger was. The one exception is the BROWSE cursor, which persists in
 * the blob IN PLACE OF crate.selected (same byte): the grid's selection is
 * the crate's selection.
 *
 * THE RING (generated from the AS pages, not a second leafos table). Every
 * page resolves a pointer through lk_nav_resolve on its six sectors, outside
 * the medallion; inside it the pointer is swallowed. leafos keeps NO
 * quadrant-angle constants and NO quadrant function: lk_playing_quadrant
 * and the crate-sector helper are deleted. The clock frame IS the generated
 * frame (0 = 12 o'clock, increasing clockwise), so the event's clock angle
 * passes through unwrapped and unconverted; only the radius classifies the
 * zone (medallion / ring), which the resolver deliberately leaves to the
 * caller that owns the style radii. TAP follows the sector's link; LONGPRESS
 * only records a hold on a sector that declared one. Transport verbs
 * (play/pause, next/prev, scrub, like) are called directly by the host; they
 * are not smuggled onto a sector. A scrub arms LK_PLAYING_SCRUB_TICKS:
 * while it lives the face shows the CD plate instead of the cover — the CD
 * is the flip side of the cover, revealed at scrub moments — and returns to
 * the cover when it expires (the centre composer in src/components/medallion.c).
 *
 * LIKED STATE. There is ONE store: the USER IMAGE's LIKED bitset
 * (`leafos_user.h`, 256 bits over RECORD index, persisted, and the thing the
 * PLAYLIST screen's LIKED row counts). The like verb writes a bit THERE
 * and the PLAYING pip reads the same bit back, so a like on the transport
 * screen is visible in the LIKED playlist — one fact, one home. This struct
 * carries neither the flag nor its address: both live in the user region, so
 * that the address can be validated against the transport's current entry
 * (leafos_user.h "WHICH record").
 *
 * WHICH record, and why the UI never guesses: a like names a RECORD INDEX into
 * the pica image, and PLAYING knows a (release, track) entry. Turning one into
 * the other needs pica's reader, which lives behind src/pack.c, so the core
 * does not derive it — the catalog owner NAMES it (`lk_record_current` /
 * `lk_record_bind`, leafos_user.h) and an unnamed record makes the hold refuse
 * by NAME (LK_REASON_NO_CATALOG) instead of writing a like onto a different
 * song. That is also why this struct holds no crate row for it.
 *
 * SIZE DISCIPLINE. The stack bytes are exactly lk_nav_stack_t (8 ids +
 * depth = 9 B, same footprint as the bespoke stack they replace); the HOME
 * selection byte, the BROWSE model and the ring shadow fit inside the
 * 128 B the two deleted nautilus contexts free, so sizeof(lk_core) SHRINKS
 * and the headroom gates stay green. */
#define LK_NAV_DEPTH 8
/* The medallion hugs nothing: it IS the radius. LK_PLAYING_DEAD_R is the
 * medallion radius (88), so the quadrant hit test refuses input inside the
 * same circle the ring's sectors start at and the art fills. Only the radius
 * became the medallion radius here — the four 90-degree quadrant angles and
 * the flip rule (cover at rest, CD on scrub) are unchanged and still decided. */
#define LK_PLAYING_DEAD_R LK_MEDALLION_R
/* The centre medallion's cover fills the medallion: radius 88, drawn centred
 * through the rotating medallion sampler (src/components/medallion.c
 * lk_cover_blit_medallion) — the SAME sampler family and the SAME end-of-frame
 * dither as the 240x240
 * frame, never a second rasteriser. The quadrant dividers start outside it.
 * Unbound, the medallion is an intentional dark disc with a SELECTION rim
 * and a TEXT pip (src/components/medallion.c lk_medallion_draw), never garbage. */
#define LK_PLAYING_COVER_R LK_MEDALLION_R
/* The scrub window: a rewind / fast-forward HOLD shows the CD plate (the flip
 * side of the cover) for this many ticks after the hold event, then the face
 * returns to the cover on its own. 60 ticks = 1 s at 60 Hz: long enough to
 * read the plate mid-scrub, short enough that the cover is the resting truth.
 * The window counts down in lk_cd_tick (cd.c) — it IS the CD face's visibility
 * clock — and it is cleared whenever the finger leaves PLAYING (input.c), so a
 * revisit always lands on the cover. Outside the save blob: a moment, not
 * state to resume.
 *
 * STYLE NON-ADOPTION (T2): 60 is also LEAFOS_STYLE_COVER_ROTATE_TICKS, but
 * that token is the rotating art's step cadence (components/medallion.c
 * lk_medallion_angle)
 * while this is the plate's visibility window — two concepts sharing one
 * number. Deriving this from the cover token would let a rotation-cadence
 * edit silently change scrub timing, so they stay separate homes. */
#define LK_PLAYING_SCRUB_TICKS 60
#define LK_PLAYING_FF_STEP 32
#define LK_PLAYING_RW_STEP 32
/* Legacy face-highlight slots (top, right, bottom, left). Kept as render
 * nouns for the readback field; no pointer path writes them now. */
typedef enum {
  LK_PLAYING_NONE = 0,
  LK_PLAYING_BACK = 1,
  LK_PLAYING_NEXT = 2,
  LK_PLAYING_PLAY = 3,
  LK_PLAYING_PREV = 4
} lk_playing_quad;

/* Draw-layer kinds: text / gfx (CDs) / menus+UI / indicator icons.
 * Drawn in this order, source-over, alpha resolved pre-quantise. */
typedef enum {
  LK_LAYER_GFX = 0,
  LK_LAYER_TEXT = 1,
  LK_LAYER_MENU = 2,
  LK_LAYER_IND = 3
} lk_layer_kind;

/* Entry transitions on Q16.16 progress; LK_TR_VISIBLE is instant. */
typedef enum {
  LK_TR_VISIBLE = 0,
  LK_TR_FADE = 1,
  LK_TR_RISE = 2,
  LK_TR_ZOOM = 3
} lk_transition_kind;

/* Cost report (LEAFOS §5). power_est is a RELATIVE score (dirty lines +
 * active CPU + radio duty) until bench coefficients exist (KIN_SPEC §7).
 * audio_margin is samples of headroom before the DMA deadline. */
typedef struct {
  int dirty_lines;
  int panel_bytes;
  int gfx_ops;
  int touched_pixels;
  int cycles_est;
  int audio_margin;
  int power_est;
} lk_cost;

typedef struct {
  uint8_t kind;
  uint8_t from;
  uint8_t to;
  uint8_t active;
  int32_t prog_q16;
  int32_t step_q16;
} lk_transition;

/* Phase 3a navigation fact: one HIT (pointer) and one SCROLL (wheel) fact.
 * The kind codes are leafos's, NOT the resolver's LK_NAV_RESOLVE_* numbering: 1 is a
 * ring sector, 3 a swallowed medallion. seq wraps at 16 bits.
 * radius is the CORE'S observed tap radius in panel pixels, 0 for a SCROLL; AS
 * classifies the zone from it and the generated radii. The record is 14 B and
 * 2-aligned; sizeof(lk_core) is pinned to 4200 by gates. */
#define LK_NAV_HIT_NONE 0u
#define LK_NAV_HIT_SECTOR 1u
#define LK_NAV_HIT_MEDALLION 3u
/* A hold on a ring sector whose declaration carries the hold gesture. */
#define LK_NAV_HIT_SECTOR_HOLD 4u

typedef struct {
  uint8_t kind;
  uint8_t sector;
  uint8_t action;
  uint8_t zone;
  uint8_t target;
  uint8_t _hit_pad;
  uint16_t angle_bam16;
  int16_t scroll_steps;
  uint16_t seq;
  uint16_t radius;
} lk_nav_hit_t;

typedef struct lk_core {
  const lk_profile *prof;
  uint32_t tick;
  uint32_t prng;
  uint32_t held_ticks;
  int32_t volume;
  int32_t selection;
  uint8_t screen;
  uint8_t prev_screen;
  uint8_t menu_polar; /* kestrel HOME ring ON, default ON (1) */
  uint8_t overflow;   /* sticky flag; lk_overflow reads it as int */
  uint8_t playing;    /* 0/1 transport state */
  /* THE USER MOVED THE SEEK: armed by the wheel's seek branch and by the
   * FF/REWIND hold, TAKEN by lk_seek_take. It is the old `detent_rem` byte —
   * dead since reg.motion took the real remainder — so `sizeof(lk_core)` does
   * not move. Live session state, outside the save blob: a scrub already
   * answered must not replay after a resume. */
  uint8_t seek_pending;
  /* The navigation stack IS kestrel's (lk_nav_stack_t: 8 ids + depth =
   * 9 B, LK_NAV_STACK_DEPTH == LK_NAV_DEPTH — static-asserted in
   * screens.c, which overlays the type). Stored as raw bytes so this header
   * needs no kestrel include (same rule as the nautilus contexts: the
   * parity gate syntax-checks this header with only the gfx include dir).
   * depth 0 = at root, pop refused. Outside the save blob. */
  uint8_t nav_ids[8]; /* stack[0..7] (oldest first) */
  uint8_t nav_depth;
  /* HOME's selected sector (0..5, kestrel sector order). Set by absolute tap
   * and by the sector-link dispatcher; read by the ring painter and by
   * lk_selection. Live input state, outside the save blob. */
  uint8_t home_sel;
  /* The navigation fact lives HERE, in the core: two cores in one process
   * never share a hit, and none of it enters the 46-byte save blob. */
  lk_nav_hit_t nav_hit;
  /* BROWSE's cursor grid model (leafos_browse.h). The cursor persists in
   * the save blob in place of crate.selected (same byte); the filter is
   * live state, outside it. */
  lk_browse_t browse;
  /* The HOME ring labels' drop shadow (was lk_radial_t.shadow): one render
   * record, OFF by default (all-zero), outside the save blob. */
  lk_text_shadow_t ring_shadow;
  /* ACTIVATION FEEDBACK (owner directive 2026-11-01, Doherty threshold —
   * INTERACTION §1: "feedback inside ~400 ms keeps flow"). Set to
   * LK_FLASH_TICKS by a tap that actually activated something, counted down in
   * lk_tick, and read by band_bezel to paint the index ring full-accent for its
   * duration. It is a RENDER clock, not model state: it moves no selection and
   * is deliberately outside the save blob (a flash must not survive a resume). */
  uint16_t flash_ticks;
  /* POWER: the one indicator with no state behind it before v0.12.0.
   * `power_est` in the cost report is a RELATIVE CPU score (`dirty lines +
   * gfx_ops`), not a battery level, and nothing in this tree ever held one —
   * the retired C indicator stub said "battery shell + level steps from volume",
   * which is a picture of a battery, not a reading. So: three fields and an
   * event.
   *
   * `battery_known` is the important one. 0 means NO SAMPLE HAS ARRIVED, and an
   * unknown level must not render as 0% (a dead battery) or 100% (a full one).
   * A host that never sends LK_EV_POWER gets the documented unknown mark; the
   * indicator degrades to "I don't know" rather than to a lie. */
  uint8_t battery_pct;      /* 0..100, meaningful only when known != 0 */
  uint8_t battery_charging; /* 0/1 */
  uint8_t battery_known;    /* 0 = no sample yet */
  /* SEEK: where the wheel has scrubbed to, 0..LK_SEEK_MAX (0 B extra after
   * alignment). The track's LENGTH is not the core's noun — the platform owns the
   * file — so this is a normalised position, the same contract as `volume`: the
   * core moves the number and the band draws it; whoever owns the transport
   * scales it. Outside the save blob, like every other live control. */
  uint8_t seek;
  /* How long the CONTEXT parameter owns the status arc. Two of the owner's
   * requirements pull against each other — "volume always available" (C1) and
   * "the wheel's job is context dependent" (C2) — and one arc cannot show two
   * numbers. So the arc DEFAULTS to volume everywhere, and any turn that moved a
   * different parameter (seek on PLAYING) takes the arc for half a second, which
   * is long enough to read and short enough that volume comes back on its own.
   * Fits the existing padding after `seek`. */
  uint16_t param_ticks;
  /* The most recent refusal and its countdown (see lk_reason above). Outside the
   * save blob: a refusal is a moment, not state to resume. */
  uint8_t reason;
  /* The last PLAYING quadrant the finger touched (one of lk_playing_quad,
   * LK_PLAYING_NONE when nothing has been touched yet). Written by
   * Legacy touched-quadrant readback, read by the face to paint a glyph in
   * the SELECTION token while the touch is fresh (flash_ticks) or scrubbing
   * (scrub_ticks). No pointer path writes it now. Fits the padding after `reason`
   * (reason_ticks needs 2-alignment at +2), so sizeof does not move. Outside
   * the save blob: a finger fact, not state to resume. */
  uint8_t play_touch;
  uint16_t reason_ticks;
  /* The HOLD-TO-RETURN HINT: on arriving at a screen that is not HOME, the hub's
   * second line says how to leave, then gets out of the way.
   *
   * The shape matters. A circle has no back affordance, so a back control is
   * fixed at 12 o'clock (clock BAM 0) on every non-HOME screen, and nothing on
   * recognition-over-recall failure (INTERACTION §1), not a discoverability
   * nicety. But a PERMANENT hint would displace the clock forever, and the owner
   * asked for the clock to be always available (C1). So it is a TEACHING hint:
   * visible for the first two seconds on a non-HOME screen, then the clock
   * returns. It reappears on every arrival because that is when it is useful. */
  uint16_t hint_ticks;
  /* The scrub window's remaining ticks ( LK_PLAYING_SCRUB_TICKS at a rewind /
   * fast-forward hold, counted down in lk_cd_tick). While nonzero on PLAYING
   * the face shows the CD plate instead of the cover (the flip side, revealed
   * at scrub moments) and returns to the cover when it expires. Fits the
   * padding before cd_ctx (which needs 4-alignment), so sizeof does not move.
   * Outside the save blob, like every other live control. */
  uint16_t scrub_ticks;
  /* CD face state (dormant unless armed): the morpho effect context — phase
   * and step in BAM16, the light azimuth, gain (u8, 128 = 1.0), the packed
   * op word (order/wear/groove/lod) and the per-disc wear seed — held as
   * words so this header needs no morpho include (see LK_CD_CTX_WORDS). The
   * effect itself (presets, phase lock, op call) is morpho's; src/cd.c is the
   * adapter and owns only the face geometry and the preset ids.
   * Deliberately OUTSIDE the lk_save blob (same precedent as polar):
   * the face is a host-armed scene mode, re-armed per session. Formats live
   * in docs/effects/cd-effect.json (the pin's host contract). */
  int32_t cd_ctx[LK_CD_CTX_WORDS];
  /* Wheel state (src/wheel.c): the nautilus nt_wheel context lives HERE, in
   * the caller's arena, never in a file-scope static — determinism rule
   * (AGENTS.md §2): two cores in one process must not share a wheel.
   *   wheel_ctx            opaque nt_wheel_t (LK_WHEEL_CTX_WORDS words; see
   *                        the macro: size + alignment static-asserted in
   *                        src/wheel.c).
   *   wheel_detents        mirror of the configured detents (nt_wheel exposes
   *                        no getter); used only to count detent EDGES.
   *   wheel_reversal       mirror of the configured direction-reversal
   *                        hysteresis (nt_wheel exposes no getter either), in
   *                        slider position units, 0 = OFF. Written by the same
   *                        lk_wheel_config that replaces the context and
   *                        clamped on the library's own boundaries, so a host
   *                        reads back exactly what the wheel is running. 4 B
   *                        of arena; it draws nothing and moves no frame.
   *   wheel_detent_pos     signed grid odometer: the running sum of every
   *                        emitted step, i.e. nt_wheel's emitted position up
   *                        to a constant added by lk_wheel_config.
   *   wheel_detent_last    detent index at the previous sample.
   *   wheel_detent_pending signed detent edges since lk_wheel_take_detents
   *                        last reset them (the click trigger).
   * Deliberately OUTSIDE the lk_save blob (same precedent as polar and CD):
   * a wheel is a live input device, re-armed per session. */
  int32_t wheel_ctx[LK_WHEEL_CTX_WORDS];
  int32_t wheel_detents;
  int32_t wheel_reversal;
  int32_t wheel_detent_pos;
  int32_t wheel_detent_last;
  int32_t wheel_detent_pending;
  /* Scroll state (src/wheel.c): the nautilus nt_scroll context — gear, gain,
   * the Q8 carry, the index-mode latch and its dwell counter — held as words
   * for the same three reasons as the wheel context (caller-owned arena, no
   * file-scope static, this header needs no nautilus include; see
   * LK_SCROLL_CTX_WORDS). Re-armed by lk_wheel_config, i.e. from the sensor's
   * configuration, because the carry is measured against the wheel that
   * produced it. Deliberately OUTSIDE the lk_save blob (same precedent as
   * polar / CD / wheel / cover): live input state, re-armed per session. */
  int32_t scroll_ctx[LK_SCROLL_CTX_WORDS];
  lk_transition tr;
  lk_registry reg;
  /* MEDIA TIME (the element is the authority): the track's DURATION and the
   * element's POSITION, both in whole SECONDS, packed in one int32 so
   * `sizeof(lk_core)` stays 3592 (the headroom gates pin that number exactly —
   * see the note this field replaces: repurposing is allowed, growing is not).
   *   high 16  duration_s: 1..65534, or 0xFFFF / 0 for UNKNOWN
   *   low 16   position_s: 0..65534, clamped to the duration when known
   * UNKNOWN (fresh core, or a track the element has not measured yet) is the
   * honest state: the total then renders as `--:--`, never as `0:00`, and the
   * normalised seek is left alone. When the duration IS known, `lk_media_set`
   * also derives the seek (`position * 255 / duration`, rounded), so the
   * wheel and the device clock both read one number. The position
   * the wheel writes back is `seek * duration / 255` (input.c), so a scrub
   * moves the display even before the element answers. Integer only, no heap,
   * no float. Live control state, outside the save blob, like `seek`.
   *
   * WHY THE PACK, not two fields: the four bytes this replaces were the
   * explicitly-reserved pad (PLAYING like's old address, gone since v0.16.1),
   * and two int32s would have moved `cc` and every exact-size gate with it. */
  int32_t media_pack;
  /* SCROLL fact: the tick index the wheel/rotate delta was recorded on.
   * It uses the old 4-byte pad before cc, so the arena layout is unchanged. */
  uint32_t nav_scroll_tick;
  /* TYPED SETTINGS registry byte (leafos_settings.h): LK_SETTING_CROSSFADE
   * 0..100, fade_ms = value * 100. It uses the 4-byte pad before cc, so
   * sizeof(lk_core) stays 4304 and no second core can share it. Persisted at
   * LK01 payload byte 38; written only by lk_setting_set and lk_load. */
  uint8_t setting_crossfade;
  lk_ccanvas cc;
  uint8_t *work;
  uint8_t *fb;
  /* Cover art binding: a POINTER into caller-owned memory, never a copy.
   * A 240x240 RGB222 cover is 57,600 B and this arena's headroom is the
   * medallion snapshot now, so the bytes stay where they are —
   * memory-mapped flash on the device, wasm linear memory in the emulator.
   * cover_stride is the source row stride in bytes (rejected at bind below
   * LK_COLOR_W: a stride narrower than a row cannot address it) and cover_h
   * the source row count (a taller source is area-averaged in full; a
   * shorter one still covers the snapshot's rows). All zero = unbound,
   * which draws nothing and marks nothing dirty, so an unbound frame is
   * byte-identical to one from before cover art existed.
   * Deliberately OUTSIDE the lk_save blob (same precedent as polar / CD /
   * wheel): a binding is a session fact a host re-establishes after power-on
   * — it names memory the core does not own, so persisting it would persist
   * a dangling pointer. The SNAPSHOT (the downscale below) is outside the
   * blob for the same reason: it is a cache of a binding, re-established
   * by rebinding.
   *
   * THE MEDALLION PIPELINE (RADIAL_OS §10.2, src/components/medallion.c).
   * The bound source is accepted at its own stride/height and AREA-AVERAGED
   * (box filter, integer) down to the medallion's own 2r resolution at BIND
   * time (lk_cover_bind -> lk_cover_resample), stored UNDITHERED as RGB444.
   * The per-frame rotation (lk_cover_blit_medallion, through the shared
   * lk_radial_blit_medallion walk) samples ONLY the snapshot, never the
   * full-size source, and quantises with the frame writer's ordered dither at
   * the DESTINATION pixel — so the art is averaged once at full precision and
   * dithered once per panel pixel: not point-sampled, and not pre-quantised
   * before the downscale. */
  const uint8_t *cover_src;
  int cover_stride;
  int cover_h;
  /* Text layout state (src/text.c). The metrics table is a POINTER into
   * caller-owned (or generated, `const`) memory, never a copy — same rule as
   * cover art, and for the same reason: the table is the font compiler's, not
   * this core's. text_runs is the per-frame run array (LK_TEXT_MAX_RUNS x
   * 14 B); text_run_count is how many of them the last layout wrote; and
   * text_gen is bumped on EVERY relayout so a backend can tell a stale array
   * from a fresh one without comparing bytes.
   * Deliberately OUTSIDE the lk_save blob (same precedent as polar / CD /
   * wheel / cover): a metrics binding names memory the core does not own, so
   * persisting it would persist a dangling pointer, and runs are rebuilt every
   * frame by definition. */
  const sepia_font_t *text_metrics;
  lk_glyph_run_t text_runs[LK_TEXT_MAX_RUNS];
  uint16_t text_run_count;
  uint16_t _text_pad; /* keeps text_gen 4-byte aligned in the arena */
  uint32_t text_gen;
  /* The sampler's side of text (src/text_raster.c): the MSDF atlas as RAW
   * 8-bit RGB (row-major, top-down, w*h*3 bytes — no PNG decoder on device or
   * in wasm), a POINTER into caller-owned memory for the same reason the
   * metrics table is (a 232x232 reference atlas is 161 KB against ~12 KB of
   * arena headroom), and ONE coverage row buffer. All zero = unbound, and an
   * unbound atlas makes lk_text_draw refuse rather than draw garbage. */
  const uint8_t *text_atlas;
  int text_atlas_w;
  int text_atlas_h;
  uint8_t text_row[LK_TEXT_ROW_BYTES];
  gfx_stats last_cstats;
  lk_cost cost;
  /* Wheel overlay scrim (see the medallion block above): the tick index + 1
   * of the last wheel turn that changed volume/seek, 0 = none yet. The
   * alpha is DERIVED from it
   * (lk_scrim_alpha), so this field is the whole state — nothing decays it,
   * and a frame stays a pure function of (events, tick). Appended at the end
   * so every existing offset (and the save-blob shape) is untouched; outside
   * the save blob like every other live control. */
  uint32_t scrim_touch;
} lk_core;

/* The tick: exactly one logical tick (LEAFOS §2). Drains at most
 * LK_EV_MAX events; excess sets the sticky overflow flag (see
 * lk_overflow / lk_overflow_clear). Always redraws and re-costs. */
lk_core *lk_init(void *arena, size_t bytes, const lk_profile *prof);
void lk_tick(lk_core *c, const lk_event *ev, int nev);

/* Registry blob (NVS): versioned, checksummed, failure-atomic by
 * construction (write scratch, commit on valid checksum). lk_save
 * returns the bytes written (0 when cap is short); lk_load returns 0
 * on success, negative on corrupt / version-newer (refuse, keep old). */
size_t lk_save(const lk_core *c, void *out, size_t cap);
int lk_load(lk_core *c, const void *in, size_t len);

/* Cost accessor. The type and the call share the LEAFOS §2 name via a
 * function-like macro (a typedef and a function cannot otherwise share
 * one identifier): `lk_cost` names the struct, `lk_cost(c)` reads it. */
const lk_cost *lk_cost_get(const lk_core *c);
#define lk_cost(c) lk_cost_get(c)

/* Frame + state readers for hosts and golden tests. (There is no mono frame
 * anymore: gyrfalcon retired its 1-bit rasteriser, and with it the debug
 * canvas lk_frame_mono used to expose.) */
const uint8_t *lk_frame(const lk_core *c);
uint64_t lk_frame_hash(const lk_core *c);
gfx_stats lk_frame_stats(const lk_core *c);
int lk_overflow(const lk_core *c);
void lk_overflow_clear(lk_core *c);
int32_t lk_motion_pos(const lk_core *c);
int lk_playing(const lk_core *c);
/* The live selection: HOME's sector (0..5, kestrel order) while the ring is
 * armed and HOME is the active screen; BROWSE's cursor while the grid is on
 * screen; otherwise the legacy screen selection field (kept for the save
 * blob's fixed shape). */
int lk_selection(const lk_core *c);
int lk_screen(const lk_core *c);
uint32_t lk_tick_index(const lk_core *c);

/* ── The two LIST screens: PLAYLIST and HISTORY (v0.16.0) ─────────────────
 *
 * Both are generated screens ALREADY (LK_NAV_SCREEN_PLAYLIST = 3 and
 * LK_NAV_SCREEN_HISTORY = 4 in the generated table, screens.c static-asserts
 * the 1:1 id mirror), so nothing here is navigation: the ring band is
 * generated (the back sector at 12 o'clock resolves to LK_NAV_LINK_POP and
 * pops one screen, src/screens.c lk_screen_back), and the surface plus the
 * wheel are the screen's own two controls — the BROWSE rule, restated: the
 * SURFACE IS THE OPTIONS and the WHEEL IS THE CURSOR. There is no leafos angle
 * table, no local sector table and no second stack anywhere in this block.
 *
 * WHAT THE MODEL ALREADY HAS. `leafos_user.h` owns LIKED (a bitset over record
 * index), the eight playlists (name + up to 64 weaver entries) and the 64
 * history sessions. These screens READ that model and call its verbs; they
 * introduce no store, no list and no ordering of their own. A playlist loaded
 * here is pushed through `lk_playlist_load`, i.e. through weaver's own
 * `weaver_append`: one ordering authority, never a parallel list.
 *
 * WHERE THE CURSOR LIVES, AND WHY IT IS NOT A NEW FIELD. The list cursor is
 * `c->selection` — the legacy screen-selection field `lk_selection` already
 * answers "otherwise" for a screen that is neither the ring nor the grid. No
 * byte is added to lk_core: `sizeof(lk_core)` is pinned TO THE BYTE by the
 * text-raster-headroom gate (tests/test_text_raster.c), which this stage's
 * contract does not own, so a UI cursor that needed a field would be a
 * different change with a different gate. The field is an int and the settings
 * blob persists it as i16 (save.c:22) in place and unchanged in size, so the
 * 46-byte blob keeps its shape.
 *
 * Both screens' row, cursor, tap and label verbs are owned by their pages
 * (src/screens/playlist/page.c and src/screens/history/page.c), beside the
 * face each one paints. The names below are the frozen public surface.
 *
 * The PLAYLIST screen has TWO panes and encodes both of them in that one int:
 *
 *   [0, LK_PLAYLIST_EDIT_BASE)   LIST pane:  row = selection
 *   [LK_PLAYLIST_EDIT_BASE, ..)  EDIT pane:  slot   = selection / 256 - 1
 *                                            cursor = selection % 256
 *
 * so "which playlist am I editing" and "which entry is under the cursor" are
 * two numbers in one field, and neither pane needs its own store.
 *
 * The PLAYLIST screen's rows are ACTIONS, not items with hidden gestures —
 * the BROWSE rule again. Ring sectors own navigation; a HOLD verb here would
 * be a local gesture table, which deliverable 4 forbids:
 *
 *   LIST pane   [0] LIKED   [1..n] each LIVE playlist   [n+1] NEW
 *   EDIT pane   [0..len-1] the open playlist's entries  [len] PLAY
 *               [len+1] ADD  [len+2] CLOSE
 *
 * A TAP is absolute and activates the row under the finger (the HOME ring's
 * rule: one gesture is select-then-activate). A WHEEL step moves the cursor
 * and never activates. The two panes then read a tap as follows — stated here
 * because "tap the row you are pointing at" and "tap the row you want at that
 * point" are different verbs and both are needed:
 *
 *   LIST  a playlist row   OPEN it: the cursor enters the EDIT pane. A READ —
 *                          no transport, so there is nothing to refuse.
 *   LIST  [n+1] NEW        MAKE a playlist and open it.
 *   LIST  [0] LIKED        refused by name today (LK_USER_ERR_NOMAP, the hub
 *                          says "NO CATALOG MAP"): the image's LIKED is a
 *                          bitset over RECORD index and this build has no
 *                          record -> (release, track) map outside
 *                          src/pack.c. The row still shows its real count.
 *   EDIT  the cursor's row REMOVE that entry.
 *   EDIT  any other entry  MOVE that entry to the cursor's position (the
 *                          cursor IS the insertion point; this is how "move"
 *                          costs no gesture of its own).
 *   EDIT  [len] PLAY       LOAD: push the playlist into a weaver queue.
 *   EDIT  [len+1] ADD      APPEND the transport's current entry — the record
 *                          the BROWSE selection resolved to, which is what
 *                          "append from BROWSE" can honestly mean without a
 *                          second catalog reader.
 *   EDIT  [len+2] CLOSE    back to the LIST pane, cursor on that playlist.
 *
 * OPEN AND PLAY ARE TWO ROWS ON PURPOSE. A tap on a playlist row used to LOAD
 * and OPEN at once, so a REFUSED load still moved the cursor and opened the
 * pane — a refusal that writes state, which the next paragraph forbids.
 * Splitting them is what makes that rule true: OPEN is a read that cannot fail,
 * and PLAY is the only verb here that can refuse, from a row where refusing
 * costs nothing.
 *
 * The HISTORY screen has no verbs at all: a session is a RECORD, not a control,
 * so its surface only moves the cursor (a tap selects a row, the wheel walks
 * them) and nothing on it claims to change state. Rows are NEWEST FIRST
 * (lk_history_get_recent) and a session with no host time draws as UNTIMED,
 * never as 00:00 (leafos_user.h, lk_history_stamp).
 *
 * INTEGER ONLY, no heap, no float, no RNG, no clock (AGENTS.md §2). Nothing in
 * this block writes a byte outside `c->selection` except a verb of the user
 * model itself, and every refusal is a named status that writes nothing. */
#define LK_PLAYLIST_EDIT_BASE 256
#define LK_PLAYLIST_ROW_LIKED 0

/* A playlist entry is weaver's 6-byte entry (leafos_user.h); this block names
 * the type only. */
struct weaver_queue;

/* Rows the PLAYLIST screen draws right now: LIKED + live playlists + NEW, so
 * 2 with an empty image. Never 0 — the two verb rows are always there. */
int32_t lk_playlist_rows(const lk_core *c);
/* The PLAYLIST cursor as a ROW: the list pane's row, or the EDIT pane's entry
 * row (LK_PLAYLIST_EDIT_BASE-based selection decoded). Clamped to the pane. */
int32_t lk_playlist_cursor(const lk_core *c);
/* The playlist SLOT the EDIT pane is open on, or -1 when the pane is closed. */
int32_t lk_playlist_open_slot(const lk_core *c);
/* Rows in the EDIT pane (entries + PLAY + ADD + CLOSE): 0 while the pane is
 * closed. */
int32_t lk_playlist_edit_rows(const lk_core *c);
/* Move the cursor by `rows` (wheel detents, NEXT, PREV). CLAMPED, never
 * wrapped: a list that wraps its cursor under the finger is a list nobody can
 * stop on. Returns the new row. */
int32_t lk_playlist_step(lk_core *c, int32_t rows);
/* One absolute TAP on `row` (the row under the finger). Returns LK_USER_OK, or
 * a named LK_USER_ERR code; a refusal writes NOTHING — no cursor move, not one
 * image byte — and the caller does not flash (a lit ring after a failed action
 * is a lie). Every check in the implementation runs before `c->selection` is
 * touched, and tests/test_screens_lists.c `refusal-writes-nothing` proves it by
 * snapshotting the selection, the pane state and the image around refusals. */
int32_t lk_playlist_tap(lk_core *c, int32_t row);
/* The ROW a PANEL y lands on, resolved against the SAME layout constants the
 * draw uses (one copy, in the screen's own TU), so "the picture" and "the tap"
 * cannot disagree — the ring's own invariant. -1 for a y between rows or
 * outside the block. */
int32_t lk_playlist_row_at(const lk_core *c, int py);
/* The row's LABEL as bytes, NUL-terminated: a playlist's own name bytes
 * (NUL-padded to 16 in the image, so the label stops at the first NUL) or a
 * synthetic verb label ("LIKED", "NEW", "ADD", "CLOSE"). Returns the byte
 * count, or LK_USER_ERR_RANGE for a row that is not in the pane. */
int32_t lk_playlist_row_label(const lk_core *c, int32_t row, char *out,
                              int32_t cap);
/* The row's ENTRY COUNT: lk_liked_count() for LIKED, lk_playlist_len() for a
 * playlist, the entry count for an EDIT-pane row. -1 for a verb row (NEW, ADD,
 * CLOSE) and for a bad row. */
int32_t lk_playlist_row_len(const lk_core *c, int32_t row);
/* LOAD the row's playlist into `q` — the queue the CALLER owns, exactly
 * lk_playlist_load's discipline (a load replaces the queue through weaver's own
 * append and keeps repeat/shuffle/seed; a refusal leaves `*q` untouched). When
 * `entries` is not NULL the row's entry count is written there. Statuses:
 * LK_USER_OK, LK_USER_ERR_ARG (NULL core, or a NULL queue), LK_USER_ERR_RANGE
 * (a row that is not a playlist: LIKED, NEW, ADD, CLOSE), LK_USER_ERR_EMPTY (a
 * live playlist with no entries), LK_USER_ERR_FULL (weaver refused).
 *
 * THE TRANSPORT'S OWN QUEUE IS NOW REACHABLE, and the input path uses it: the
 * gap this comment used to name (the queue was private to src/pack.c, so the
 * screen called this verb with no queue and refused every load by name) is
 * closed by lk_transport_queue() below. Tapping PLAY on an open playlist now
 * loads it into the real transport queue and the transport plays it.
 *
 * LIKED is still refused (LK_USER_ERR_NOMAP), and that one is a DIFFERENT gap:
 * turning the record-index bitset into weaver entries needs the record ->
 * (release, track) map, which lives behind the pica reader. It is refused by
 * name rather than guessed, and the row still shows its real count. */
int32_t lk_playlist_load_row(lk_core *c, int32_t row, struct weaver_queue *q,
                             int32_t *entries);
/* HISTORY: rows (0..63, newest first), the cursor, and a step. A tap selects a
 * row and nothing else: a recorded session has no verb. */
int32_t lk_history_rows(const lk_core *c);
int32_t lk_history_cursor(const lk_core *c);
int32_t lk_history_step(lk_core *c, int32_t rows);
/* One absolute TAP on `row`: selects it (a history row is a record; there is no
 * verb to run). LK_USER_OK, or LK_USER_ERR_RANGE for a row that is not there. */
int32_t lk_history_tap(lk_core *c, int32_t row);
/* The ROW a PANEL y lands on (the draw's own layout constants). -1 between
 * rows, outside the block, or with no sessions recorded. */
int32_t lk_history_row_at(const lk_core *c, int py);
/* The timeline painter, owned by src/screens/history/page.c. */
void lk_history_draw(lk_core *c);

/* ── Power + volume readback (v0.12.0) ─────────────────────────────────────
 * `lk_battery` returns 1 when a level is KNOWN and 0 when no LK_EV_POWER has
 * arrived; on 0 it writes NOTHING through the out-pointers, so a caller cannot
 * mistake a zeroed local for a flat battery. Either out-pointer may be NULL.
 * The level is 0..100 and the charging flag 0/1; the READING is the platform's
 * (a fuel gauge in platform/), and the core only stores and renders it. */
int lk_battery(const lk_core *c, int *pct, int *charging);

/* Volume 0..255. `lk_volume_set` clamps; a host or the context-wheel path is the
 * only writer, and the indicator band is the only reader. */
int lk_volume(const lk_core *c);
void lk_volume_set(lk_core *c, int v);

/* Seek 0..LK_SEEK_MAX, the normalised track position the wheel scrubs on
 * PLAYING. `lk_seek_set` clamps; an in-range write with a KNOWN duration is
 * the FF/REWIND transport command: the tab's position follows the seek, then
 * the cursor jumps INSTANTLY to that new normalised position (0..359 degrees)
 * and the generation advances once ONLY when the measured position MOVED.
 * A clamped seek, an unknown duration and a no-delta seek move neither the
 * generation nor the published target. */
int lk_seek(const lk_core *c);
void lk_seek_set(lk_core *c, int v);

/* THE OTHER DIRECTION: the seek the USER moved, read-and-clear — the wheel's
 * seek branch and the FF/REWIND hold both move `seek`, and the tab follows
 * because the derived position is stored, but until this existed nothing told
 * a host that the gesture was the DEVICE's, so `<audio>.currentTime` could
 * only follow it by polling `lk_seek` and diffing.
 *
 * Returns the pending seek, 0..LK_SEEK_MAX, and clears it; -1 when nothing is
 * pending. -1 is the sentinel because a seek is never negative — 0xFF cannot
 * mean "none", because LK_SEEK_MAX is 255 and every legal value must survive
 * the trip. `lk_seek_set` deliberately arms nothing: that write is the HOST's
 * own, and echoing it back would be a loop, not a fact. A track change drops a
 * pending scrub instead of seeking the next track with it. */
int lk_seek_take(lk_core *c);

/* Media time (the element is the authority): the track's DURATION and the
 * element's POSITION, both in whole SECONDS, set together in one call.
 * `lk_media_set(duration_s, position_s)` stores both and derives the seek
 * when the duration is known (`(position * 255 + duration / 2) / duration`,
 * clamped 0..LK_SEEK_MAX). A negative or zero duration means UNKNOWN: the
 * position is still stored, the seek is left alone, and the total renders as
 * `--:--` (layers.c), never as `0:00`. Both inputs clamp to 0..65534; a
 * position past a known duration clamps to it. An element that has not
 * reported a duration passes -1 and the core invents nothing. */
void lk_media_set(lk_core *c, int duration_s, int position_s);
/* -1 for UNKNOWN (no duration reported yet), else 0..65534. */
int lk_media_duration(const lk_core *c);
/* 0..65534 (clamped to the duration when it is known). */
int lk_media_position(const lk_core *c);

/* ── PLAYING's transport queue (leafos_pack.h, src/pack.c, weaver) ────────
 *
 * The transport is a weaver queue of (release_id, track_no) entries, loaded
 * from the mounted catalog: mounting a pack loads the CURRENT release's
 * records in `track_no` order, and moving the BROWSE selection to another
 * release loads THAT release. NEXT / PREV move the queue's cursor first, and
 * when the cursor cannot move (a one-track release, or repeat OFF at the
 * edge) the transport steps the RELEASE instead — the catalogue is the fallback
 * transport, so on a singles catalogue NEXT still advances the asset and PREV
 * still retreats it. Only the catalogue's own ends refuse (END OF QUEUE).
 * At the first/last release the entry that was playing keeps playing.
 *
 * These are the core's own nouns, so `include/leafos/leafos_core.h` names them
 * with no weaver include (the same rule as the wheel and the polar contexts):
 * src/pack.c is the one TU that includes <weaver/weaver.h>.
 *
 * `lk_queue_count` is the entries in the queue (0 with no pack mounted);
 * `lk_queue_track` / `lk_queue_release` / `lk_queue_index` read the entry
 * under the cursor (-1 when the queue is empty); `lk_queue_next` /
 * `lk_queue_prev` move the cursor and return 0 when it moved, -1 when it did
 * not (empty queue, or repeat OFF at the edge — the cursor then stays where
 * it was, which is the entry that keeps playing). `lk_queue_repeat` reads the
 * mode and `lk_queue_set_repeat` sets it (WEAVER_REPEAT_OFF / _ALL / _ONE as
 * plain ints); anything else is ignored, and the mode is kept across a
 * release change because a load is not a settings reset. */
/* The transport's own weaver queue, for the ONE caller that must pass it on: the
 * PLAYLIST screen's LOAD verb (lk_playlist_load_row takes the caller's queue).
 * Returns 0 when no pack is mounted. This closes the gap this header used to
 * name — the queue was private to src/pack.c, so the input path called the verb
 * with no queue and refused every load by name. */
struct weaver_queue *lk_transport_queue(lk_core *c);

int lk_queue_count(const lk_core *c);
int lk_queue_track(const lk_core *c);
int32_t lk_queue_release(const lk_core *c);
int lk_queue_index(const lk_core *c);
int lk_queue_next(lk_core *c);
int lk_queue_prev(lk_core *c);
int lk_queue_repeat(const lk_core *c);
void lk_queue_set_repeat(lk_core *c, int mode);

/* The three modes, restated so this header needs no weaver include (same rule
 * as LK_PACK_ART_* for pica; src/pack.c static-asserts them against
 * WEAVER_REPEAT_*, so a pin that renumbers a mode fails the build). */
#define LK_QUEUE_REPEAT_OFF 0 /* stop at the last/first entry             */
#define LK_QUEUE_REPEAT_ALL 1 /* wrap to the opposite end of the queue    */
#define LK_QUEUE_REPEAT_ONE 2 /* next/prev stay on the current entry      */

/* ── Refusals ─────────────────────────────────────────────────────────────
 * `lk_refuse` records a named refusal and arms the transient hub line; it is how
 * every failing verb reports itself instead of returning a bare negative.
 * `lk_reason` reads the last one (LK_REASON_NONE when nothing has been refused
 * since the last clear), `lk_reason_text` is its four-word panel label (never
 * NULL; an unknown code yields "REFUSED"), and `lk_reason_ticks` is how long the
 * line has left to live. */
void lk_refuse(lk_core *c, int code);
int lk_reason(const lk_core *c);
int lk_reason_ticks(const lk_core *c);
const char *lk_reason_text(int code);

/* The hold-to-return hint's remaining ticks (0 = not showing). The hint has no
 * setter of its own on purpose: it is armed by ARRIVING somewhere, not by a
 * host, so it cannot drift from the navigation that makes it true. */
int lk_hint_ticks(const lk_core *c);

/* The entry transition as STATE (src/transition.c): screens AND transitions is
 * a requested dashboard axis, and before v0.7.0 a host could only INFER that a
 * transition happened by diffing screens and frame hashes.
 *
 * `lk_transition_field` reads one field of `c->tr` BY INDEX, because the wasm
 * boundary carries integers and a five-member record would otherwise need a
 * struct layout agreed across languages:
 *   0 active   1 while a fade/rise/zoom sweep is running, 0 when settled
 *   1 kind     one of lk_transition_kind (LK_TR_VISIBLE/FADE/RISE/ZOOM)
 *   2 from     the screen id the sweep left
 *   3 to       the screen id the sweep is entering
 *   4 prog_q16 Q16.16 progress, 0..LK_Q16_ONE (65536 = settled)
 * Anything else — and a NULL core — returns -1 (unknown), never a field that
 * happens to look plausible. A pure read: no render, no tick, no allocation.
 * Note that LK_TR_VISIBLE sets active 0 and prog_q16 LK_Q16_ONE immediately,
 * so "kind is set but active is 0" is the honest reading of an instant
 * screen change, not a missing transition. */
int32_t lk_transition_field(const lk_core *c, int32_t field);

/* Kestrel HOME ring flag + toggle. Default ON: the six-sector ring IS the
 * landing screen. Turning it off leaves the HOME backdrop (a host/dev
 * switch, mirrored by the website's console); turning it on re-arms the
 * ring without moving the selection. The selection is live input state
 * and is deliberately outside the save blob. */
void lk_menu_polar_set(lk_core *c, int on);
int lk_menu_polar(const lk_core *c);

/* ── Cover art (P1.2): panel-ready RGB222, blitted in place ───────────────
 *
 * A cover is 240 x h bytes of packed RGB222 (one byte per pixel, low 6 bits
 * `rrggbb`; bits 7..6 are reserved and ignored by c_image). It is NEVER
 * copied: the core stores the address, the row stride and the row count and
 * hands them to gyrfalcon's `c_image`, which walks the source through
 * `c_plot` — so the clip stack, the round aperture, the dirty-line mask and
 * the counters are the shared path, not a second rasteriser. */

/* Bind a cover: `src` is h rows of `stride` bytes of packed RGB222, owned by
 * the caller. On the device this points into flash, in the emulator into
 * wasm linear memory (lk_wasm_heap_base names the first writable byte past
 * core state). Passing NULL unbinds. Rejections leave any existing binding
 * untouched: `stride < LK_COLOR_W` (a stride narrower than the 240-pixel row
 * it claims cannot address it) and a negative `h`. `h` larger than the panel
 * is legal — a taller source is clipped by the draw. */
void lk_cover_bind(lk_core *c, const uint8_t *src, int stride, int h);
void lk_cover_clear(lk_core *c);

/* Draw rows [y0, y1) of the bound cover at (x, y): source row r lands on
 * panel row y + (r - y0), so seeking to y0 is pointer arithmetic
 * (src + y0*stride), never a copy or a scan — rows before y0 are not read.
 * Rows outside [0, LK_COLOR_H) after the offset are skipped, so a partially
 * visible cover cannot dirty a line nobody sees (the flusher is
 * line-granular). Returns the number of source rows handed to the blit; a
 * NULL binding, an empty or inverted range, a band that lands off the panel,
 * a negative origin (x < 0 or y < 0), or an origin at/past the right edge
 * draws nothing, reads nothing and marks no line dirty. Partial visibility is
 * expressed by the BAND, not by clipping an origin: choose y0/y1. Integer-only,
 * no allocation, no state outside lk_core. */
int lk_cover_blit_rows(lk_core *c, int x, int y, int y0, int y1);

/* The HOME hub's cover: the WHOLE bound cover, SCALED into a CIRCLE of radius
 * `r` centred on panel (cx, cy) and clipped by it (owner directive 2026-10-31
 * follow-up — the dead zone is 92 px and the display is 240, so a 1:1 crop
 * showed a zoomed fragment instead of the art).
 *
 * The mapping is exact, integer and EDGE TO EDGE (nearest neighbour): with
 * `d = 2r + 1` and `u = dx + r`, `v = dy + r` the destination square is
 * `[-r, +r]^2` and the sample is
 *
 *   sx = u * (LK_COLOR_W - 1) / (d - 1)        (integer division, floor)
 *   sy = v * (cover_h   - 1) / (d - 1)
 *
 * so the cover's first AND last column/row are reachable inside the hub and no
 * destination pixel can address outside the source. Each pixel inside
 * `dx^2 + dy^2 <= r^2` goes through gyrfalcon's `c_point` (the shared c_plot
 * path: clip, round aperture, dirty-line mask, counters) — one paint per pixel,
 * the same pixel count the 1:1 crop painted. No float, no heap, no RNG, no
 * libm, no blend: the same state paints the same bytes.
 *
 * Returns the number of destination rows that painted at least one pixel (2r+1
 * for a hub fully on the panel). A NULL core, no binding, a stride that cannot
 * address a row, a non-positive row count, `r <= 0`, or a hub entirely off the
 * panel draws nothing, reads nothing and marks no line dirty. Integer-only, no
 * allocation, no state outside lk_core. */
int lk_cover_blit_hub(lk_core *c, int cx, int cy, int r);

/* ── Text layout: string + metrics -> positioned glyph runs ───────────────
 *
 * Layout owns POSITIONS; the backend owns PIXELS (docs/GLYPH_RUN.md). No
 * rasterisation, no font parsing, no colour: this is integer geometry only.
 * Nothing calls it yet — lk_draw does not draw text, and these entries move no
 * frame byte — so the parity and golden-frame gates are unaffected until a
 * backend lands. */

/* Bind the metrics table layout converts font units with. NULL UNBINDS, which
 * makes every subsequent layout write 0 runs (never a guess: with no metrics
 * there is no advance to invent). Rejections leave any existing binding
 * untouched — a NULL glyph/kern array with a non-zero count, or `upm <= 0`
 * (the one divisor), is a broken table, and binding it would replace a working
 * font with a table that cannot answer. A successful bind or unbind clears the
 * run array and bumps the generation: runs laid out with the old metrics are
 * stale the moment the table changes. */
void lk_text_bind_metrics(lk_core *c, const sepia_font_t *m);

/* Lay out `len` bytes of UTF-8 at pen origin (x, y) — the baseline start of
 * the first glyph — at `em_px` pixels per em, rotated by `angle_bam16` about
 * that origin, painting the system colour `color` (a LK_TOKEN_* slot).
 * Returns the number of runs written (0 when nothing could be laid out).
 *
 * Rules, all of them gates in docs/GLYPH_RUN.md §5:
 *  - INTEGER ONLY: font units -> Q16.16 pixels by one 64-bit multiply and one
 *    division truncating toward zero, then to whole pixels (§3) plus the Q8
 *    sub-pixel remainder in frac_x/frac_y (§2.1);
 *  - kerning is a sorted binary search with miss == 0, and a table with no
 *    kerns never reads one;
 *  - rotation uses the core's ONE BAM16 trig authority (`lk_bam_sincos`, which
 *    walks gyrfalcon's committed `gfx_bam_sin_q15`); angle 0 is the exact
 *    identity, not a rounded one;
 *  - ALL OR NOTHING: a string that needs more than LK_TEXT_MAX_RUNS runs
 *    writes none and returns 0 (count stays 0) rather than a truncated line;
 *  - no run position wraps: the int16 fields saturate, so an off-panel x is a
 *    large negative or positive number the backend clips, never a wrapped one;
 *  - a codepoint the font does not carry (or a malformed UTF-8 byte) emits no
 *    run and advances nothing — nothing is substituted;
 *  - a NULL core, NULL metrics, NULL string, negative len, em_px outside
 *    1..LK_TEXT_EM_PX_MAX leaves 0 runs.
 * Every call that reaches the core with a non-NULL pointer IS a relayout and
 * bumps lk_text_generation, including one that refuses (see below). */
int lk_text_layout(lk_core *c, const char *s, int len, int x, int y,
                   int em_px, uint16_t angle_bam16, uint8_t color);

/* The same layout with a STYLE (GLYPH_RUN §2.6): letter-spacing, word spacing,
 * alignment and the two optical flags. `st` NULL == all-zero style, so this is
 * strictly more general and lk_text_layout is exactly this call with a zero
 * style — same rules, same run array, same generation bump, same all-or-
 * nothing refusal (plus: an `align` outside 0..2 is refused, not clamped).
 *
 * TRACKING (1/256 em) is accumulated into the PEN, in font units, before the
 * per-glyph Q16 conversion — never added to a rounded pixel position. Only the
 * gaps BETWEEN glyphs take it: a line of n runs gains exactly (n-1) x
 * tracking x em, which is what makes "everything after the first glyph moved"
 * a checkable claim instead of a vibe. Word spacing rides on the U+0020
 * glyph's own advance, so it lands in the gap after the space and counts in
 * the measured line width.
 *
 * ALIGNMENT needs the measured line width: the pen after the LAST glyph, i.e.
 * advances + kerning + tracking + word spacing, with no trailing tracking by
 * construction (tracking is only ever added before a glyph, never after the
 * last one). Centre and right shift the whole line by floor(width/2) and
 * width respectively, in Q16, before the fraction is cut — a half-width is
 * FLOORED, stated here so a centre line cannot drift half a pixel quietly. */
int lk_text_layout_styled(lk_core *c, const char *s, int len, int x, int y,
                          int em_px, uint16_t angle_bam16, uint8_t color,
                          const lk_text_style_t *st);

/* Read back the last layout: `count` is how many runs are valid (always
 * <= LK_TEXT_MAX_RUNS), `gen` increments once per relayout and never on a
 * read. Both NULL-safe; runs of a NULL core is NULL and count 0. */
const lk_glyph_run_t *lk_text_runs(const lk_core *c);
int lk_text_run_count(const lk_core *c);
uint32_t lk_text_generation(const lk_core *c);

/* ── The sampler: glyph runs -> pixels (src/text_raster.c) ───────────────
 *
 * Layout answers "which glyph, where"; the sampler answers "which pixels".
 * It samples the MSDF atlas through the SAME `c_plot` every other verb uses,
 * so clip, the round aperture, alpha, dirty lines and the cost counters are
 * shared — text is an ordinary draw at a call site, not a second renderer. */

/* Bind the MSDF atlas as RAW 8-bit RGB: `w * h * 3` bytes, row-major,
 * top-down, no header, byte offset 0 = the top-left texel (the artefact's
 * atlas.rgb, FONT_ARTEFACT §2.2). A POINTER, never a copy: the bytes stay in
 * flash on the device and in linear memory in the emulator.
 *
 * `rgb` == NULL UNBINDS (returns 1): the next lk_text_draw refuses instead of
 * drawing garbage. Returns 0 on REFUSAL, and a refusal leaves any existing
 * binding intact — a non-positive extent; an extent smaller than the bound
 * table's `bake_px` (it cannot contain one baked em, so it is not this
 * font's atlas); an extent that does not cover the furthest cell edge the
 * bound table names (a cell running off the extent is the wrong atlas, not a
 * clip). The extent is checked against the metrics table as it is at BIND
 * time; binding metrics afterwards is the caller's business. */
int lk_text_bind_atlas(lk_core *c, const uint8_t *rgb, int w, int h);

/* Draw `len` bytes of UTF-8 at pen origin (x, y) on the baseline: lay the
 * string out (lk_text_layout — which bumps the generation and is all-or-
 * nothing), then rasterise each run into the working buffer through
 * c_blit_a8. Returns the number of RUNS DRAWN.
 *
 * INTEGER ONLY, no libm, no heap (GLYPH_RUN §3): ink box from the metrics'
 * bearings in Q16, rotation by `angle_bam16` about the pen (angle 0 is the
 * exact identity), destination AABB in int64, per-pixel inverse map,
 * Q8-weighted bilinear sample of the three distance channels, median3, and
 * `cov = 128 + (median - 128) * screen_px_range / 256` clamped to 0..255.
 * `color` is a SYSTEM COLOUR slot (LK_TOKEN_TEXT = 0 / LK_TOKEN_BASE = 1 /
 * LK_TOKEN_SELECTION = 2 — the registry token row, and the same names the
 * Look page edits); an unknown slot draws nothing.
 *
 * Returns 0 and writes NOT ONE BYTE when: a NULL core, no atlas bound, no
 * metrics bound, a palette slot this core cannot paint, or a string that lays
 * out no runs. A run whose glyph has no ink (flags bit0 clear), whose cell the
 * bound extent cannot address, or that lands entirely off the panel also draws
 * nothing — and does not count. */
int lk_text_draw(lk_core *c, int x, int y, const char *s, int len, int em_px,
                 uint16_t angle_bam16, uint8_t color);

/* The same draw with a STYLE (GLYPH_RUN §2.6) — the pixel twin of
 * lk_text_layout_styled, and what a letterspaced or aligned line is drawn
 * with. `st` NULL == all-zero style, i.e. exactly lk_text_draw: same refusals,
 * same palette rule, same "unbound draws nothing", same return value (runs
 * DRAWN, not runs laid out). A style whose align is outside 0..2 lays out no
 * runs, so it draws nothing and returns 0. */
int lk_text_draw_styled(lk_core *c, int x, int y, const char *s, int len,
                        int em_px, uint16_t angle_bam16, uint8_t color,
                        const lk_text_style_t *st);

/* The same draw with a DROP SHADOW (see lk_text_shadow_t above): one extra
 * single-tap pass per run, drawn BEFORE the glyph pass so the glyph sits on
 * top of its own shadow.
 *
 * `shadow` NULL or `shadow->enable == 0` is exactly lk_text_draw_styled — not
 * "equivalent to", the same code path with the pass skipped — so shadow-off
 * is byte-identical by construction and the committed goldens cannot move.
 * The pass is also skipped when `shadow->opacity == 0` (a fully transparent
 * shadow paints nothing and must not mark a line dirty for it) or when the
 * shadow's palette slot is not a colour this core has.
 *
 * The shadow pass samples the SAME field with the same inverse map; it
 * differs only in the pen (offset), the distance threshold (grow), the ramp
 * width (blur) and the paint (colour slot, opacity). Its destination box is
 * the glyph's box expanded by grow + blur + max(|dx|, |dy|) and clipped to
 * the panel, so a halo is never cut off by the box it needs — the per-pixel
 * distance/ink test still rejects everything outside the glyph.
 *
 * Returns the number of GLYPH runs drawn (the shadow pass does not count), so
 * the return value means the same thing as lk_text_draw_styled's. */
int lk_text_draw_shadowed(lk_core *c, int x, int y, const char *s, int len,
                          int em_px, uint16_t angle_bam16, uint8_t color,
                          const lk_text_style_t *st,
                          const lk_text_shadow_t *shadow);

/* ── The three SYSTEM COLOUR tokens (owner directive 2026-10-31) ──────────
 *
 * EVERY colour leafOS renders is derived from exactly three named tokens, and
 * the names are the Look page's roles (the host's `TRI_ROLE_NAMES`):
 *
 *   LK_TOKEN_TEXT       slot 0  fg  the ink — every glyph, label, index glyph
 *   LK_TOKEN_BASE       slot 1  bg  the ground — the backdrop wash, and the
 *                                   dark half of every unselected tint
 *   LK_TOKEN_SELECTION  slot 2  ac  the selection — the chosen sector at full
 *                                   alpha, the bezel's extended tick
 *
 * They ARE the registry's palette slot indices: the same numbers are
 * `lk_tokens_get`'s `slot`, `lk_text_draw`'s `color` and the shadow's
 * `colour`, so a call site names the SYSTEM COLOUR it means and the token row
 * stays the one palette. A tint was a blend of two of these in the retired
 * radial renderer (`sector_ink` / `band_hub`); there is no second struct, no
 * derived palette
 * and no fixed colour anywhere in the frame.
 *
 * Theme (dashboard tab 9, `theme.ts`) is the SHELL / stage / PCB chrome and is
 * NOT a device palette: nothing in src/ reads a CSS custom property. */
#define LK_TOKEN_TEXT 0
#define LK_TOKEN_BASE 1
#define LK_TOKEN_SELECTION 2
/* The row's width: a slot at or past this is not a colour this core has. */
#define LK_TOKEN_COUNT 3

/* Design-token setters (registry.c). Channels arrive R, G, B, A and are
 * clamped to 0..255; alpha is stored verbatim (it is PRE-QUANTISED — the
 * panel path has no RGBA blends, LEAFOS.md §8 F3). dither normalises
 * nonzero to 1. State-only writes: they never touch the tick path and
 * never move a frame, so they cannot perturb the parity gate.
 *
 * The three setters ARE the three system colours (above): `fg` is
 * LK_TOKEN_TEXT, `bg` is LK_TOKEN_BASE, `ac` is LK_TOKEN_SELECTION. The host
 * Look writes them from its three roles (text / selection / base) and nothing
 * else: no upstream derivation, no near-white/ink branch. */
void lk_tokens_fg_set(lk_core *c, int32_t r, int32_t g, int32_t b, int32_t a);
void lk_tokens_bg_set(lk_core *c, int32_t r, int32_t g, int32_t b, int32_t a);
void lk_tokens_ac_set(lk_core *c, int32_t r, int32_t g, int32_t b, int32_t a);
void lk_tokens_dither_set(lk_core *c, int32_t on);

/* Design-token readers (the other half of the setters above, and the reason a
 * host no longer keeps its own copy of fg/bg/ac/dither).
 *
 * `lk_tokens_get` packs one token row into a single uint32 so every consumer
 * — C, wasm, JS — reads the same expression: `r << 24 | g << 16 | b << 8 | a`,
 * each channel 0..255. Slot is LK_TOKEN_TEXT / LK_TOKEN_BASE /
 * LK_TOKEN_SELECTION (0 / 1 / 2); anything else (and a
 * NULL core) is unknown and returns 0, which no real token can be confused
 * with because a fully transparent black token is still 0x00000000 while
 * a token at ALL is 0xFF000000+ for fg and 0xFF0000xx for bg/ac. 0 means
 * "unknown", so a caller that gets it must treat the row as unavailable.
 *
 * `lk_tokens_dither_get` returns the normalised 0/1 the setter stored.
 * Both are pure reads: integer-only, no allocation, no render, no tick. */
uint32_t lk_tokens_get(const lk_core *c, int32_t slot);
int32_t lk_tokens_dither_get(const lk_core *c);

/* Layer visibility (registry rows 0 gfx, 1 text, 2 menu, 3 ind — the ids a
 * page's draw hook reads for its own gates). The one
 * control the core had no verb for at all before v0.7.0.
 *
 * `lk_layer_visible_set` writes ONE int8: `on` is normalised (nonzero -> 1,
 * zero -> 0) so the readback cannot report a value the layer test would
 * treat differently, and a slot outside 0..n_layers-1 is a NO-OP (it cannot
 * grow the table). State-only: it draws nothing and ticks nothing; the next
 * tick renders differently, which is the point.
 *
 * `lk_layer_visible_get` returns the stored 0/1, or -1 for a NULL core or a
 * slot outside 0..n_layers-1, so a caller never invents the default table in
 * its own language (the drift class this pair exists to remove). */
void lk_layer_visible_set(lk_core *c, int32_t slot, int32_t on);
int32_t lk_layer_visible_get(const lk_core *c, int32_t slot);

/* Internal entry points shared between translation units (one CMake
 * root, native + future wasm alike). Hosts use only the block above. */
void lk_apply_event(lk_core *c, const lk_event *e);

/* ── Wheel: the IQS7222A absolute slider → grid steps (src/wheel.c) ──────
 * The sensor reports a 1-D absolute Slider Position (0..Slider Resolution),
 * NOT a delta: nautilus/nt_wheel owns the seam unwrap, the detent
 * quantisation, the direction-reversal hysteresis and the velocity, and the
 * core owns only the context, the odometer and the click edges. Every
 * entry point is integer-only and no-ops on a NULL core. */

/* (Re)arm the wheel from the SENSOR's configuration: period is the Slider
 * Resolution the IQS7222A was programmed with (0 = unconfigured, i.e. inert:
 * nautilus never divides by it), detents is clicks per revolution
 * (1..LK_WHEEL_RANGE), reversal is hysteresis in slider position units
 * (0 = off). REPLACES the context: accumulated position, velocity window and
 * pending click edges all reset, so a page must configure BEFORE the first
 * sample. Out-of-range values clamp inside nautilus (init cannot fail). */
void lk_wheel_config(lk_core *c, int32_t period, int32_t detents,
                     int32_t reversal);

/* One absolute sample: pos = Slider Position (0..LK_WHEEL_POS_MAX; anything
 * outside is REJECTED, not clamped — a clamped sample would be a reading the
 * sensor never made, and the wheel would turn it into up to half a turn of
 * fabricated travel), touching = nonzero for contact. Returns the signed
 * number of GRID STEPS the sample produced and adds them to the same
 * motion.pos_steps odometer LK_EV_ROTATE feeds. Called in-tick by
 * lk_apply_event for LK_EV_WHEEL_POS and directly by the wasm bridge's
 * lk_wasm_wheel_pos. */
int32_t lk_wheel_sample(lk_core *c, int32_t pos, int32_t touching);

/* Signed velocity over the wheel's fixed sample window, in slider position
 * units per tick: 0 when not touching, stationary or unconfigured. */
int32_t lk_wheel_velocity(const lk_core *c);

/* The configured Slider Resolution (slider position units per full turn), and
 * 0 while UNCONFIGURED. nautilus exposes `period` as a public field but no
 * getter, so this is the one place it is read back out of the overlay. */
int32_t lk_wheel_period(const lk_core *c);

/* The other two configured wheel fields, mirrored for the same reason:
 * nautilus exposes `detents` and `reversal` as public fields and no getters.
 * `lk_wheel_detents_cfg` is the clamped 1..LK_WHEEL_RANGE count the edge
 * counter actually divides with, and `lk_wheel_reversal` is the clamped
 * hysteresis in slider position units (0 = OFF). Both return 0 for a NULL
 * core — an unconfigured wheel, which reads as inert rather than as a guess. */
int32_t lk_wheel_detents_cfg(const lk_core *c);
int32_t lk_wheel_reversal(const lk_core *c);

/* The wheel's velocity in the unit `nautilus/nt_scroll` is specified in:
 * PERMILLE OF A REVOLUTION PER TICK, i.e. `velocity * 1000 / period`
 * (NT_SCROLL.md §1). 1000 means one full turn per tick. 0 when the wheel is
 * unconfigured (`period == 0`), so no caller ever divides by it and the whole
 * staged path is inert. The division is done in int64: `velocity * 1000` is a
 * product of two int32s and is NOT assumed to fit int32 (ILP32 host or not). */
int32_t lk_wheel_vel_pm(const lk_core *c);

/* ── The STAGED wheel path (src/wheel.c): how FAR the content moves ───────
 *
 * RADIAL_OS.md §5 gives "velocity -> gear, exponential gain, index mode, click
 * cadence" to nautilus/nt_scroll. This is the one call site: it drains the
 * detent edges nt_wheel counted (read-and-clear, same as
 * lk_wheel_take_detents), converts the wheel's velocity with lk_wheel_vel_pm
 * and pushes the model with `remaining_items` = how many items the CALLER's
 * list still holds and `dt_ticks` = ticks since the previous push. Returns the
 * signed number of ITEMS the content should move this push (nt_scroll_out).
 *
 * It does NOT move anything itself: the consumer applies the count to its own
 * position, exactly as NT_SCROLL.md §3 requires ("this module does not hold an
 * item index, so two callers cannot disagree about where the list is").
 *
 * INERT when the wheel is unconfigured (period 0): the detent edges are
 * drained (they are always 0 then) and the model is not pushed at all, so no
 * division by `period` happens anywhere on this path.
 *
 * A slow turn is exactly one item per detent by construction, not by tuning:
 * the model is armed with divisor 1 (one detent is one item) and gain 1 at
 * stage 0, so out == steps for every push below the first rung. */
int32_t lk_wheel_scroll(lk_core *c, int remaining_items, unsigned dt_ticks);

/* Read-outs of the model's own state (NT_SCROLL.md §4/§5): the gear, whether
 * index mode is latched (the ring's collapse), and the click cadence. The
 * cadence is REPORTED, never played (decision 17). */
int lk_wheel_scroll_stage(const lk_core *c);
int lk_wheel_scroll_fast(const lk_core *c);
int lk_wheel_scroll_out(const lk_core *c); /* items the last push emitted */
int lk_wheel_scroll_click_ticks(const lk_core *c);
int32_t lk_wheel_scroll_gap_pm(const lk_core *c);

/* Signed detent EDGES since the last call, READ-AND-CLEAR (the click
 * trigger: one unit = one click, sign = direction). */
int32_t lk_wheel_take_detents(lk_core *c);
void lk_screen_request(lk_core *c, uint8_t id);
/* Guest path only: set the displayed screen (the state_core fact) without
 * touching the native nav stack. The AS router owns history on this path. */
void lk_screen_sink(lk_core *c, uint8_t id);
/* Pop exactly ONE screen off the nav stack (the 12 o'clock back control).
 * Returns 0 and moves to the popped screen, or -1 when at root (sp == 0):
 * the screen does not move and nothing else changes. Never pushes. */
int lk_screen_back(lk_core *c);
/* Depth of the nav stack (kestrel native: 1 at root, LK_NAV_STACK_DEPTH
 * full). Pure read. */
int lk_nav_depth(const lk_core *c);
/* Pointer resolution, single source: the generated nav view (deleted: lk_playing_quadrant
 * and the crate-sector helper were leafos's own angle tables alongside
 * the generated view's). The clock frame IS the clock frame (0 = 12 o'clock,
 * clockwise); the radius only classifies the zone (medallion / ring) from
 * the generated medallion radius, which the resolver leaves to the caller.
 *   Every page: RING outside the medallion — the sector resolves through
 *         lk_nav_resolve and its link navigates (POP at 12 o'clock pops).
 *   The medallion is swallowed on every page.
 *   BROWSE: the grid cell (lk_browse_cell_at) inside the medallion, RING
 *         outside it.
 * TAP performs the tap action, HOLD the hold action. Returns 0 on action,
 * -1 on no-action/refusal. */
int lk_pointer_tap(lk_core *c, int32_t clock_bam, int radius);
int lk_pointer_hold(lk_core *c, int32_t clock_bam, int radius);
/* HOME's selected sector (0..5, kestrel sector order). Pure read; -1 on a
 * NULL core. Set by absolute tap and by the sector dispatcher. */
int lk_home_selection(const lk_core *c);
/* HOME's sector count (the generated AS page table — not a leafos
 * copy). Pure read, no core needed. */
int lk_home_sector_count(void);
/* Absolute clock-angle select on HOME's RING zone (lk_nav_resolve, same
 * table the painter reads): sets home_sel and returns it, or the current
 * selection when the angle owns no sector. Select-only: links never fire
 * here. -1 on a NULL core. */
int lk_home_select_bam(lk_core *c, int32_t clock_bam);
/* NO `lk_playing_liked` AND NO `lk_playing_is_liked` (v0.16.1). The PLAYING
 * liked flag was a crate-row bitset in this struct, and the PLAYLIST screen
 * counted the user image's record-index bitset, so a like on PLAYING never
 * reached the LIKED row — two stores, one gesture, one of them dead. The flag
 * is the USER IMAGE's now (leafos_user.h LIKED): the hold toggles
 * `lk_liked(c, lk_record_current(c))` and every reader (the PLAYING pip in
 * layers.c, the LIKED row in screens/playlist/page.c, the wasm readbacks)
 * reads the same bit. `lk_record_current` returns -1 when no record has been NAMED, and
 * the hold refuses LK_REASON_NO_CATALOG rather than guessing one. */
/* The scrub readback: 1 while the rewind / fast-forward hold window owns the
 * PLAYING centre (the CD plate is showing), 0 otherwise (the cover is). Pure
 * read: no render, no tick, no allocation. 0 for a NULL core. */
int lk_playing_scrub(const lk_core *c);
void lk_screen_tick(lk_core *c);
void lk_transition_start(lk_core *c, uint8_t from, uint8_t to, uint8_t kind);
void lk_transition_tick(lk_core *c);
void lk_draw(lk_core *c);
void lk_cost_fill(lk_core *c);
/* The one centre composer (src/components/medallion.c): the rotating cover by
 * default, the CD
 * plate while a rewind / fast-forward hold is live on PLAYING, the dark
 * disc + rim + pip unbound. Every screen's centre goes through here instead
 * of owning centre code. Returns 1 when cover art is showing, 0 otherwise. */
int lk_medallion_draw(lk_core *c);
/* The medallion angle in BAM16: ((tick / 60) % 64) * LK_MEDALLION_STEP_BAM.
 * Pure read: no render, no tick, no allocation. 0 for a NULL core. */
int32_t lk_medallion_angle(const lk_core *c);
/* The one circle clip: 1 when (dx, dy) is inside the medallion, 0 outside.
 * The component's blit, composer and the rect below all test THIS, so
 * "the medallion clips" is one predicate, not three agreeing circles. */
int lk_medallion_inside(int dx, int dy);
/* Freeform clipped surface: paint the rect (x, y, w, h) with `px`, clipped
 * to the medallion circle — pixels outside radius 88 are never touched.
 * Integer-only, no allocation, no state outside lk_core. */
void lk_medallion_rect(lk_core *c, int x, int y, int w, int h, lk_rgba px);
/* The medallion snapshot: the bound cover area-averaged and stored
 * UNDITHERED at the medallion's own 2r resolution (LK_MEDALLION_D x
 * LK_MEDALLION_D RGB444, 2 B/texel, row-major) in the arena tail past work +
 * fb. NULL for a NULL core.
 * A pure address: no render, no tick, no allocation. The address is derived
 * from the lk_init carve (tick.c: aligned sizeof + work + fb), recomputed
 * here rather than stored so sizeof(lk_core) does not move. Unbound cores
 * must not read through it (lk_cover_bind writes every byte on every bind;
 * the tail is never zeroed). */
static inline uint8_t *lk_med_small(lk_core *c) {
  size_t off;
  if (c == 0)
    return 0;
  off = (sizeof(lk_core) + 7u) & ~(size_t)7u;
  off += (size_t)LK_COLOR_WORK_BYTES;
  off += (size_t)LK_COLOR_FB_BYTES;
  return (uint8_t *)(void *)c + off;
}
/* The OTHER arena-tail region: the mounted catalog's state (leafos_pack.h,
 * src/pack.c). It sits past the medallion snapshot, so a mount costs the
 * struct nothing — sizeof(lk_core) does not move and the exact-size gate is
 * unaffected. The region is QWORD-aligned on every ABI this project targets
 * (the aligned struct size, work, fb and the snapshot are all multiples of
 * 8), and it is ZEROED BY lk_init (tick.c calls lk_pack_reset), unlike the
 * snapshot: an absent mount reads zeroes, and zero is "no pack". A caller
 * never sees the layout — leafos_pack.h names accessors, not this memory. */
static inline uint8_t *lk_pack_mem(lk_core *c) {
  uint8_t *p = lk_med_small(c);
  if (p == 0)
    return 0;
  return p + (size_t)LK_MEDALLION_SMALL_BYTES;
}
/* The THIRD arena-tail region: the user image (leafos_user.h, src/user.c) —
 * LIKED, the eight playlists and the history sessions. It sits past the
 * mounted catalog's state, so the user image costs sizeof(lk_core) nothing
 * either, and it is ZEROED BY lk_init (tick.c calls lk_user_reset): an empty
 * image is a real state and the carve does not provide it. LK_USER_ARENA_BYTES
 * is the budget; src/user.c static-asserts the whole tail against
 * LK_CORE_ARENA_BYTES. A caller never sees the layout — leafos_user.h names
 * accessors, not this memory. */
static inline uint8_t *lk_user_mem(lk_core *c) {
  uint8_t *p = lk_pack_mem(c);
  if (p == 0)
    return 0;
  return p + (size_t)LK_PACK_ARENA_BYTES;
}
/* The FOURTH arena-tail region: the SKETCH PRODUCER (include/leafos/
 * leafos_sketch.h, src/sketch.c) — the op writer, the pen bound to it and the
 * ops buffer the p5-shaped verbs append to. It sits past the user image, so the
 * sketch costs sizeof(lk_core) nothing, and it is ADDRESSED here rather than
 * stored for the same reason as the three above. Unlike them it is not zeroed
 * by lk_init: the first sketch verb validates and initialises the header, and
 * src/sketch.c static-asserts the whole sum against LK_CORE_ARENA_BYTES. A
 * caller never sees the layout — leafos_sketch.h names accessors, not this
 * memory. */
static inline uint8_t *lk_sketch_mem(lk_core *c) {
  uint8_t *p = lk_user_mem(c);
  if (p == 0)
    return 0;
  return p + (size_t)LK_USER_ARENA_BYTES;
}
/* The FIFTH arena-tail region: THE STATE CHANNEL (src/state.c) — the three
 * TLV lanes a sketch reads, `state_core`, `state_host` then `motion_state`.
 * It sits past the sketch producer, so the channel costs sizeof(lk_core)
 * nothing, and it is ZEROED BY lk_init (tick.c calls lk_state_emit). The
 * SIXTH region is the motion registry (src/motion.c) past the channel; both
 * are addressed here rather than stored, for the same reason.
 * A caller never sees the layout — the lk_state_* verbs below and
 * leafos_wasm.h's doors name it. */
static inline uint8_t *lk_state_mem(lk_core *c) {
  uint8_t *p = lk_sketch_mem(c);
  if (p == 0)
    return 0;
  return p + (size_t)LK_SKETCH_ARENA_BYTES;
}

/* ── THE STATE CHANNEL (src/state.c) ───────────────────────────────────────
 *
 * One lane per owner: lane = opcode u8, payload length u8, then the pin's TLV
 * record (repeated id u8, width u8, value[width]) — the SAME three bytes the
 * flagged walk puts in a frame, so a lane is the wire's own bytes and a reader
 * that knows neither record SKIPS a field by its declared width. `state_core`
 * (the table's opcode: 0xCD in v5) is this core's, rebuilt in every tick from
 * lk_core alone;
 * `state_host` (0xCB) is the SHELL's and arrives through lk_state_host_append
 * between the core's lane and the motion lane, so a host can never write over
 * either core-owned half;
 * `motion_state` (0xCF) is core-owned too, and holds one record per active
 * registry slot plus a transition pseudo-slot. It is the third lane, not a
 * fourth field of the core record: an old reader still walks the first two.
 * Neither lane is a struct: nothing here is a memory image of lk_core.
 *
 * Bounded and allocation-free: LK_STATE_ARENA_BYTES holds all three lanes at
 * their worst case (core 79 B, host 42 B with an 8-byte label, three motion
 * records at 68 B each plus their lane header), and every verb refuses rather
 * than truncates.
 */
#define LK_STATE_ARENA_BYTES 384u
#define LK_STATE_CORE_LANE 0xCDu
#define LK_STATE_HOST_LANE 0xCBu
#define LK_STATE_MOTION_LANE 0xCFu
static inline lk_motion_registry *lk_motion_mem(lk_core *c) {
  uint8_t *p = lk_state_mem(c);
  if (p == 0)
    return 0;
  return (lk_motion_registry *)(void *)(p + (size_t)LK_STATE_ARENA_BYTES);
}
/* The SEVENTH arena-tail region: validation scratch AFTER the motion registry.
 * Internal to leafos (no public verb names it); the first 128 B belong to
 * src/user.c and the next 352 B to src/pack.c. Both are per-core because the
 * pointer is derived from `c` — a file-scope stage is precisely what this
 * region removes. */
static inline uint8_t *lk_stage_mem(lk_core *c) {
  uint8_t *p = (uint8_t *)(void *)lk_motion_mem(c);
  if (p == 0)
    return 0;
  return p + (size_t)LK_MOTION_ARENA_BYTES;
}
/* 0, or one of these: the append refuses rather than truncates. */
#define LK_STATE_OK 0
#define LK_STATE_REFUSED (-1)   /* NULL core, or no core lane to append to */
#define LK_STATE_MALFORMED (-2) /* not a well-formed (id, width, value) walk */
#define LK_STATE_FULL (-3)      /* the region cannot hold it */
void lk_state_emit(lk_core *c);
/* An accepted cursor reset lands BETWEEN ticks, after the lanes were built.
 * Rebuild the motion lane from the registry's generation/target pair with
 * the generated writers: the state door sees both on this frame without
 * clearing the shell's lane or patching a generic field. Absent lane = no-op. */
void lk_state_publish_cursor_reset(lk_core *c);
/* The lanes present NOW: the core's, the shell's, the motion lane, and their
 * sum. 0 means the lane is absent — never a silent zero-length record. */
size_t lk_state_core_len(const lk_core *c);
size_t lk_state_host_len(const lk_core *c);
size_t lk_state_motion_len(const lk_core *c);
size_t lk_state_len(const lk_core *c);
/* The shell's one door: `rec` is its state_host TLV record, copied after the
 * core lane and BEFORE the motion lane, which is preserved byte for byte. */
int lk_state_host_append(lk_core *c, const uint8_t *rec, size_t len);
/* The rotating medallion sampler: the SNAPSHOT (above), counter-rotated by
 * the medallion angle for the current tick and painted into the circle of
 * radius `r` centred on (cx, cy), clipped by it. It samples ONLY the
 * snapshot, never the bound full-size source — the area average happened at
 * bind time (lk_cover_resample) and the ordered dither happens at each
 * destination pixel (lk_radial_blit_medallion); the rotation moves undithered
 * texels instead of re-averaging the source. Same guards and
 * return contract as lk_cover_blit_hub (rows painted). lk_cover_blit_hub
 * itself is unchanged (its gate pins the unrotated direct map). */
int lk_cover_blit_medallion(lk_core *c, int cx, int cy, int r);
/* Refresh the medallion snapshot from the current binding
 * (src/components/medallion.c): area-average to RGB444, per the pipeline
 * above. Called by lk_cover_bind on
 * every accepted bind; a host that rewrites the source bytes calls it again
 * (or simply rebinds). Same guards as the bind; integer-only, no
 * allocation. */
void lk_cover_resample(lk_core *c);
/* The scrim's composite alpha, 0..LK_SCRIM_MAX, derived from
 * (scrim_touch, tick): 0 with no wheel turn, 32/64/96/128 over the first
 * four ticks after one, 128 held, then a linear fade to 0 at
 * LK_SCRIM_IDLE_TICKS of inactivity. Pure read: no render, no tick, no
 * allocation. */
int lk_scrim_alpha(const lk_core *c);

#endif /* LEAFOS_CORE_H */
