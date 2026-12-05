/* radial.h — the ring's panel geometry and the shared medallion walk.
 *
 * The standalone C ring renderer and its preview tool are retired: the
 * shipped HOME ring is the generated nav view, painted through the AS World path.
 * What remains here are the constants that live readers still use and the
 * declaration of lk_radial_blit_medallion, whose one implementation is in
 * src/components/medallion.c. The derivations stay beside the numbers: a
 * bare 49152 or 109 with no derivation is the magic number the style gate
 * refuses.
 *
 * Integer only (AGENTS.md §2): no float, no heap, no RNG, no libm. Every angle
 * is BAM16 in gyrfalcon's y-down frame (`0 = +x`, `16384 = +y`), every radius
 * is whole pixels, and trigonometry is Q16.16.
 */
#ifndef LEAFOS_RADIAL_H
#define LEAFOS_RADIAL_H

#include "leafos_core.h"
#include "leafos_styles.h"

/* ── Band geometry (pixels from the panel centre) ──────────────────────────
 *
 * T2: every radius below IS the style table's (styles/leafos.styles.json →
 * leafos_styles.h), not a second copy of its number. RADIAL_OS.md §3 gives
 * the radii (88 / 91 / 116 / 118 / 120). The predicate is a squared
 * comparison, so no pixel can be in two bands (a `<=`/`<` pair on r^2 is a
 * partition; an r^2 test on integers never needs a square root).
 *
 * The bezel's outer edge is aperture minus rim width (120 - 2 = 118): the
 * style owns both ends, the subtraction is the only arithmetic here, and the
 * _Static_assert below pins the result. */
#define LK_RADIAL_CX 120
#define LK_RADIAL_CY 120
/* The hub is the medallion (one radius, 88): both are the style medallion
 * radius itself, so no sector band can start inside the medallion. */
#define LK_RADIAL_HUB_R LEAFOS_STYLE_MEDALLION_R /* hub fill:  r2 <= 88^2  */
#define LK_RADIAL_RING_IN \
  LEAFOS_STYLE_MEDALLION_R /* item ring: 88^2 < r2 <= 116^2 */
#define LK_RADIAL_RING_OUT LEAFOS_STYLE_SLICE_BAND_OUT
#define LK_RADIAL_BEZEL_IN LK_RADIAL_RING_OUT /* bezel:  116^2 < r2 <= 118^2 */
#define LK_RADIAL_BEZEL_OUT \
  (LEAFOS_STYLE_APERTURE_R - LEAFOS_STYLE_RIM_W)
#define LK_RADIAL_APERTURE_R \
  LEAFOS_STYLE_APERTURE_R /* the rim: nothing is painted past 118 */
/* The item band's mid radius: where a label sits and where the tangent
 * baseline is anchored. The style label radius. */
#define LK_RADIAL_MID_R LEAFOS_STYLE_LABEL_R
/* Half of the 1.2-degree inter-slice gap, in BAM: 0.6 * 65536 / 360 = 109.
 * Derived from the style gap width (12 decidegrees): half the gap in BAM is
 * gap_x10 * 65536 / 3600 / 2 = 12 * 65536 / 3600 / 2 = 109. */
#define LK_RADIAL_SLICE_IN LEAFOS_STYLE_SLICE_BAND_IN
#define LK_RADIAL_GAP_HALF_BAM \
  ((LEAFOS_STYLE_SLICE_GAP_DEG_X10 * 65536) / 3600 / 2)
#define LK_RADIAL_SPIKE_APEX_R LEAFOS_STYLE_SPIKE_APEX_R
/* 2.6 degrees in BAM: 2.6 * 65536 / 360 = 473. Derived from the style spike
 * half-width (26 decidegrees): half_x10 * 65536 / 3600 = 473. */
#define LK_RADIAL_SPIKE_HALF_BAM \
  ((LEAFOS_STYLE_SPIKE_HALF_DEG_X10 * 65536) / 3600)
/* Unselected slice brightness: the SELECTION token blended at 44/255 over
 * the wash, snapped to an exact level by the retired renderer's sector_ink.
 * NOT a style role (T2): no palette role carries 44. */
#define LK_RADIAL_SLICE_DIM 44
/* Boundary spike brightness: the accent-dim role (SELECTION at 96/255). */
#define LK_RADIAL_SPIKE_DIM LEAFOS_STYLE_ACCENT_DIM_ALPHA

/* The derived geometry still orders: medallion-r < slice-band-in <=
 * slice-band-out < aperture. The style header asserts the same relation on
 * its own macros; this asserts it on the names live readers use. */
_Static_assert(LK_RADIAL_HUB_R < LK_RADIAL_SLICE_IN &&
                   LK_RADIAL_SLICE_IN <= LK_RADIAL_RING_OUT &&
                   LK_RADIAL_RING_OUT < LK_RADIAL_APERTURE_R,
               "radial: medallion-r < slice-band-in <= slice-band-out < "
               "aperture");
_Static_assert(LK_RADIAL_BEZEL_OUT == 118,
               "radial: bezel-out is aperture-r minus rim-w (118)");
_Static_assert(LK_RADIAL_GAP_HALF_BAM == 109,
               "radial: gap half-width derives to 109 BAM");
_Static_assert(LK_RADIAL_SPIKE_HALF_BAM == 473,
               "radial: spike half-width derives to 473 BAM");

/* The reading slot: the fixed angular origin of the retired grid — the top
 * of the panel (270 degrees in the y-down frame, i.e. -16384 BAM). Item 0's
 * bisector was the slot; the sectors did not rotate. */
#define LK_RADIAL_SLOT_BAM 49152

/* The retired renderer's count domain (nautilus NT_POLAR_I_COUNT_MAX = 16).
 * The floor was lowered to 2 when two-position HOME rings landed; these
 * values survive as geometry/test constants, not as a live model bound. */
#define LK_RADIAL_ITEM_MIN 2
#define LK_RADIAL_ITEM_MAX 16

/* Dirty-band mask from the retired renderer: a turn rotated the ITEM and
 * BEZEL bands and never touched the HUB. */
#define LK_RADIAL_BAND_HUB 0x01u
#define LK_RADIAL_BAND_ITEM 0x02u
#define LK_RADIAL_BAND_BEZEL 0x04u
#define LK_RADIAL_BAND_ALL 0x07u

/* Label orientation choices from the retired label renderer: TANGENT was the
 * default, RADIAL pointed outward along the bisector ray. */
#define LK_RADIAL_LABEL_TANGENT 0u
#define LK_RADIAL_LABEL_RADIAL 1u

/* Optical-centre fraction (92/256 em) and index-glyph size (56 px) from the
 * retired label renderer. Neither is a style token. */
#define LK_RADIAL_LABEL_CAP_Q8 92
#define LK_RADIAL_INDEX_EM 56

/* The retired renderer's default label em: the style label step (12 px). */
#define LK_RADIAL_EM_DEFAULT LEAFOS_STYLE_TYPE_LABEL_EM_PX

/* UTF-8 scalar buffer bound for the retired index-glyph derivation. */
#define LK_RADIAL_INITIAL_MAX 8

/* The status band's old placement angles (clock-frame BAM): HOME's back/
 * browse boundary gap, PLAYING's right quadrant, and the bottom arc. Kept
 * as historical geometry; no live painter reads them. */
#define LK_STATUS_HOME_BAM 3096
#define LK_STATUS_PLAYING_BAM 11833
#define LK_STATUS_BOTTOM_BAM 32768

/* ── The one live verb declared here ──────────────────────────────────────
 *
 * THE MEDALLION ROTATION: the inverse map that turns the destination offset
 * (dx, dy) by the core's medallion angle, clamps into an LK_MEDALLION_D
 * snapshot, QUANTISES AT THE DESTINATION PIXEL and composites one c_point
 * per pixel. `snap` is the caller's 176x176 UNDITHERED RGB444 snapshot
 * (2 B/texel: components/medallion.c lk_cover_resample for the cover,
 * pack.c snapshot_load for the mount) and the caller keeps its own
 * readiness guard.
 *
 * The dither belongs at the destination: (u, v) is art space, so a Bayer
 * phase fixed there rotates with the disc, while (cx + dx, y) is the panel's
 * lattice. Both medallion painters call it — src/components/medallion.c
 * lk_cover_blit_medallion and pack.c lk_pack_draw_medallion — so the
 * rounding, clamp and dither are one fact, not two agreeing copies. The
 * fused `(dx*cos + dy*sin + 32768) >> 16` is deliberate; see the comment on
 * the definition in src/components/medallion.c before touching it. Returns
 * the number of destination rows that painted at least one pixel.
 *
 * NOT lk_image_draw's job: that verb's map is a RECTANGLE of destination
 * pixels, so it has no rotation and its 176-px medallion square stops at
 * dx == r - 1 while this walk paints the rim at dx == +r. */
int lk_radial_blit_medallion(lk_core *c, const uint8_t *snap, int cx, int cy,
                             int r);

#endif /* LEAFOS_RADIAL_H */
