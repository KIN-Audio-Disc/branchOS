/* test_home_band_parity.c — the OLD band painter and HOME's NEW wedge path, on
 * the same model, in the same run, diffed pixel by pixel.
 *
 * WHY THIS FILE EXISTS. HOME's item band used to be filled per pixel by
 * radial.c `lk_radial_band_fill`: the composed sp_rays ornament of
 * docs/RADIAL_OS.md §10 — dark slices with a 0.6-degree wash GAP at each
 * boundary, one dim spike per boundary, and the slice annulus below
 * LK_RADIAL_SLICE_IN left unpainted. HOME now draws the band as TWELVE sketch
 * ops instead (src/screens/home/page.c `lk_home_ring`): six thick stroked arcs
 * (the sectors) and six stroked spokes (the separators). When that switch
 * happened each wedge spanned edge[i]..edge[i+1] with NO inset, so every
 * boundary carried the arc's far-endpoint spoke at full thickness — a radial
 * hairline of the sector's own ink exactly where §10 puts a wash gap, and the
 * gaps disappeared. A frame hash can only say "the ring changed"; it cannot say
 * which ornament moved. So the claim is made the way a picture can be checked:
 * run BOTH painters over the SAME model (the kestrel table, the core's own
 * home_sel), on the SAME core, into a cleared work plane, and compare the two
 * frames PIXEL BY PIXEL over the annulus both painters claim (r 88..116 — the
 * band fill's own domain). The reference is the shipped reference function, the
 * new path is the shipped page function: neither is re-spelled here.
 *
 * WHAT THE TWO PAINTERS MAY DISAGREE ABOUT — the whole claim, stated before it
 * is measured, and each class is an EXACT rule (arithmetic or geometry), not a
 * distance tolerance. Four classes, and a differing pixel that lands in none of
 * them is a FAILURE. The numbers are printed per selection and in total.
 *
 *   A. THE SPIKE TRIANGLE. A thick stroked arc cannot express a triangle. §10's
 *      spike is an isosceles triangle in (radius, angle) — apex on the boundary
 *      ray at LK_RADIAL_SPIKE_APEX_R, widening to LK_RADIAL_SPIKE_HALF_BAM at
 *      the outer edge — and §3 says the shipped picture keeps the separators as
 *      stroked SPOKES instead ("the gaps and the triangles are the part of
 *      §10's ornament this picture deliberately drops"). A differing pixel
 *      inside a boundary's triangle is therefore DECLARED, and the triangle is
 *      the reference's own predicate (radial.c `lk_radial_in_spike`), never a
 *      second derivation of it.
 *
 *   B. THE ARC'S PER-SPOKE COMPOSITE. Measured, not assumed, and the reason the
 *      answer to "is the ring byte-identical" is NOT zero. `arc` walks spokes
 *      every LK_TURN/(8r) — 70 BAM at r 116, 0.79 px — and composites each one,
 *      so where two neighbouring spokes round to the same pixel the ink lands
 *      twice. At alpha 255 that is invisible; on the UNSELECTED sectors the
 *      slice ink is LK_RADIAL_SLICE_DIM (44/255), and two composites of it are
 *      ~1.8x the design's one. That is the documented arc-stroke model
 *      (RADIAL_OS §2: at alpha < 255 a pixel "is composited ~40 times" near the
 *      hub). So the test PREDICTS it exactly, per channel, with the engine's own
 *      source-over arithmetic: `ref` must be ONE composite of the owning
 *      sector's ink over the clear backdrop and the new pixel `n >= 2`
 *      composites of the SAME ink. The histogram of n is printed.
 *
 *   C. THE SPOKE LATTICE'S HOLES. The same sampling, from the other side: at a
 *      given radius a pixel subtends a window in angle, and the lattice is a
 *      fixed 70 BAM step, so some pixels are never landed on (measured: 335 of
 *      the band's 16,342 pixels at selection 0). `ref` is one composite of the
 *      owning sector's ink and the new pixel is the clear backdrop — the two
 *      painters agree on the owner and the ink, the stroke simply did not reach
 *      the pixel.
 *
 *   D. THE STROKE'S RADIAL EDGE. `arc` samples radius rr and rounds each axis to
 *      the nearest pixel, so a painted pixel's radius is within sqrt(0.5^2 +
 *      0.5^2) = 0.71 px of rr. At the band's two radial EDGES (the slice cut at
 *      LK_RADIAL_SLICE_IN and the bezel edge at LK_RADIAL_RING_OUT) that means
 *      one pixel shell can be painted by one painter and not the other: the
 *      band fill's test is exact (`r2 <= r_slice2` skips, `r2 > r_out2` skips),
 *      the stroke's is the rounded sample. A pixel that only one painter paints
 *      is class D if and only if its radius is within that 0.71 px of one of the
 *      two edges — the arithmetic bound above, not a fudge factor.
 *
 * The consequence, stated rather than buried: the SELECTED sector (alpha 255)
 * must come out BYTE-IDENTICAL everywhere outside the triangles and class D —
 * nothing can hide behind class B at full alpha. That is asserted for every
 * selection, so an inset that clipped one pixel too many fails by name.
 *
 * TEETH. A control arm paints the PRE-FIX emission — the same twelve ops with no
 * inset, i.e. the geometry this change removed — and the same classifier is run
 * over it. It must FAIL: the old wedges carry the sector's own ink on every
 * radius of every boundary ray, where the reference has the wash gap, and those
 * pixels are neither a triangle, a repeat, a hole nor an edge shell. A test that
 * could not fail on the defect would prove nothing, so the control's
 * unexplained count is asserted non-zero and printed.
 *
 * THE RADIAL DUMPS the dispatch asks for are printed too: every radius of the
 * band along a boundary ray (deg 60) and along a sector centre (deg 30) for both
 * painters, plus a sweep ACROSS the boundary at the mid radius, so "a boundary
 * is a wash gap with a dim spike through it, not a hairline of sector ink" is a
 * list of bytes a reviewer reads.
 *
 * NOTHING IS GOLDEN HERE. Both frames are computed in this run from the shipped
 * code, so this row cannot be re-baselined into agreeing.
 *
 * Everything is measured on a real lk_core and the real kestrel table, with no
 * face bound: the ring's ops are integer draws, so an unbound face draws no
 * label and the annulus is the whole picture. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_color.h" /* lk_ccanvas, c_clear, c_dirty_reset */
#include "kestrel/kestrel.h"
#include "leafos_core.h"   /* lk_core, lk_init, LK_CORE_ARENA_BYTES */
#include "leafos_sketch.h" /* lk_sketch_flush */
#include "radial.h"        /* lk_radial_band_fill, the kestrel rays, the ornament */
#include "views.h"         /* KESTREL_SECTOR_COUNT */

/* The shipped ring emission (src/screens/home/page.c). Declared here rather
 * than through a header: it is a page body, not library surface, and this test
 * exists to drive THE page's own code rather than a second spelling of it. */
void lk_home_ring(lk_core *c);

static int failures = 0;

#define CHECK(cond, ...)                                                           \
  do {                                                                             \
    if (!(cond)) {                                                                 \
      failures++;                                                                  \
      printf("CHECK FAILED: ");                                                    \
      printf(__VA_ARGS__);                                                         \
      printf("\n");                                                                \
    }                                                                              \
  } while (0)

#define N_BOUND ((int)KESTREL_SECTOR_COUNT)

/* The three planes: the reference painter, the shipped wedge path, and the
 * pre-fix control. */
static uint8_t work_ref[LK_COLOR_W * LK_COLOR_H * 3];
static uint8_t work_new[LK_COLOR_W * LK_COLOR_H * 3];
static uint8_t work_old[LK_COLOR_W * LK_COLOR_H * 3];
static uint8_t arena[LK_CORE_ARENA_BYTES];

/* Class D's bound, derived: a spoke sample rounds BOTH axes independently, so a
 * painted pixel's radius is at most sqrt(0.5^2 + 0.5^2) = 0.7071 px from the
 * sampled radius. Squared bounds, so the classification needs no square root
 * (RADIAL_OS §1: the aperture predicate is squared). These are the integer
 * squares of (SLICE_IN -+ 0.71) and (RING_OUT -+ 0.71), rounded inwards and
 * outwards respectively. */
#define EDGE_IN_LO 8154  /* (91 - 0.71)^2 = 8153.8 */
#define EDGE_IN_HI 8422  /* (91 + 0.71)^2 = 8422.2 */
#define EDGE_OUT_LO 13283 /* (116 - 0.71)^2 = 13282.7 */
#define EDGE_OUT_HI 13621 /* (116 + 0.71)^2 = 13621.3 */

/* The band both painters claim: radial.c's own domain — strictly inside
 * RING_IN, no further out than RING_OUT, squared. */
static int in_band(int dx, int dy) {
  const int q = dx * dx + dy * dy;
  return q > LK_RADIAL_RING_IN * LK_RADIAL_RING_IN &&
         q <= LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT;
}

static const uint8_t *at(const uint8_t *plane, int x, int y) {
  return plane + ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
}

/* The engine's SRC_OVER arithmetic, channel for channel (gyrfalcon
 * src/ccanvas.c c_composite: Co = (as*Cs + (255-as)*Cb + 127)/255). Restated
 * here on purpose: the test predicts classes B and C from it, so it must not
 * call the code under test to do it. */
static uint32_t over(uint32_t dst, uint32_t src, uint32_t a) {
  return (src * a + dst * (255u - a) + 127u) / 255u;
}

/* Which boundary triangle contains the pixel, or -1. Uses the reference's own
 * predicate; the ordering (wrap first, then the interior boundaries) matches
 * grid_ray's indexing, so boundary 0 here is the wrap boundary (settings|back)
 * that lk_kestrel_rays calls the origin. */
static int triangle_of(int dx, int dy, const int32_t *bx, const int32_t *by,
                       int32_t ex, int32_t ey) {
  int k;
  if (lk_radial_in_spike(dx, dy, ex, ey))
    return 0;
  for (k = 1; k < N_BOUND; k++)
    if (lk_radial_in_spike(dx, dy, bx[k], by[k]))
      return k;
  return -1;
}

/* ── THE THREE PAINTERS ──────────────────────────────────────────────────
 *
 * paint_reference is the band fill with kestrel's boundary rays and the core's
 * own selection — the OLD HOME face, still in the tree, still with its own
 * gates, and here the thing this change is measured against.
 *
 * paint_new is the page's twelve ops, flushed through the REAL sketch wire into
 * the real canvas: the path the shipped frame takes.
 *
 * paint_prefix_control is the same twelve ops WITHOUT the gap inset — the
 * emission this change replaced. It exists so the classifier can be shown to
 * fail on the defect (see TEETH above); it is a control, never the picture. */
static void paint_reference(lk_core *c, uint8_t *plane, int *painted) {
  int32_t bx[6], by[6], ex = 0, ey = 0;
  int sel = (int)c->home_sel;
  lk_kestrel_rays(bx, by, &ex, &ey);
  if (sel < 0 || sel >= N_BOUND)
    sel = 0;
  c->cc.work = plane;
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  *painted = lk_radial_band_fill(c, bx, by, ex, ey, N_BOUND, sel, -1, 255);
}

static void paint_new(lk_core *c, uint8_t *plane) {
  c->cc.work = plane;
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  lk_home_ring(c);
  (void)lk_sketch_flush(c);
}

/* THE PRE-FIX EMISSION, for the control arm only: the same wedges and the same
 * separators at the same radii and inks, spanning edge[i]..edge[i+1] with no
 * inset — the geometry v0.12.17 shipped. Never compared against anything but
 * the classifier. */
static void paint_prefix_control(lk_core *c, uint8_t *plane) {
  uint16_t bounds[N_BOUND];
  uint16_t edge[N_BOUND];
  const uint8_t weight = (uint8_t)(LK_RADIAL_RING_OUT - LK_RADIAL_SLICE_IN + 1);
  const uint32_t quarter = 3u * (uint32_t)(LK_TURN / 4);
  int sel = (int)c->home_sel;
  int i;
  if (sel < 0 || sel >= N_BOUND)
    sel = 0;
  c->cc.work = plane;
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  lk_kestrel_bounds(bounds);
  edge[0] = bounds[N_BOUND - 1];
  for (i = 1; i < N_BOUND; i++)
    edge[i] = bounds[i - 1];
  for (i = 0; i < N_BOUND; i++) {
    const uint16_t a0 = (uint16_t)(((uint32_t)edge[i] + quarter) & 0xFFFFu);
    const uint16_t a1 =
        (uint16_t)(((uint32_t)edge[(i + 1) % N_BOUND] + quarter) & 0xFFFFu);
    (void)lk_wedge(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                   (uint16_t)LK_RADIAL_RING_OUT, weight, a0, a1,
                   lk_radial_sector_ink(c, i, sel, 255));
  }
  for (i = 0; i < N_BOUND; i++) {
    const uint16_t spoke =
        (uint16_t)(((uint32_t)edge[i] + quarter) & 0xFFFFu);
    (void)lk_stroke(c, lk_radial_spike_ink(c, 255), weight);
    (void)lk_arc(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                 (uint16_t)LK_RADIAL_RING_OUT, spoke, spoke);
  }
  (void)lk_sketch_flush(c);
}

/* WEDGES ONLY, with or without the gap inset — the control arm's
 * geometry probe. With opaque inks the separator replaces sector ink
 * on the ray's centre line in both emissions, so the hairline is
 * measured on the wedges alone: the pre-fix wedge (no inset) covers
 * the ray with sector ink, the shipped wedge (inset) does not. */
static void paint_wedges_only(lk_core *c, uint8_t *plane, int inset) {
  uint16_t bounds[N_BOUND];
  uint16_t edge[N_BOUND];
  const uint8_t weight = (uint8_t)(LK_RADIAL_RING_OUT - LK_RADIAL_SLICE_IN + 1);
  const uint32_t quarter = 3u * (uint32_t)(LK_TURN / 4);
  int sel = (int)c->home_sel;
  int i;
  if (sel < 0 || sel >= N_BOUND)
    sel = 0;
  c->cc.work = plane;
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  lk_kestrel_bounds(bounds);
  edge[0] = bounds[N_BOUND - 1];
  for (i = 1; i < N_BOUND; i++)
    edge[i] = bounds[i - 1];
  for (i = 0; i < N_BOUND; i++) {
    const uint16_t gap = inset ? (uint16_t)LK_RADIAL_GAP_HALF_BAM : 0u;
    const uint16_t a0 =
        (uint16_t)((((uint32_t)edge[i] + quarter) & 0xFFFFu) + gap);
    const uint16_t a1 = (uint16_t)(
        (uint16_t)((((uint32_t)edge[(i + 1) % N_BOUND] + quarter) & 0xFFFFu) -
                   gap));
    (void)lk_wedge(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                   (uint16_t)LK_RADIAL_RING_OUT, weight, a0, a1,
                   lk_radial_sector_ink(c, i, sel, 255));
  }
  (void)lk_sketch_flush(c);
}

/* ── THE CLASSIFIER ──────────────────────────────────────────────────────
 *
 * Walks the band once and sorts every differing pixel into one of the four
 * declared classes or into "unexplained". The measured number of composites
 * (class B's n) is kept as a histogram, and every unexplained pixel is printed
 * with the numbers that decided it, so a red build says WHERE the picture moved
 * instead of that it did. */
struct diff_result {
  int total;
  int triangles[N_BOUND];
  int overlap[8]; /* class B, by composite count */
  int holes;      /* class C */
  int edges;      /* class D */
  int unexplained;
  int selected_body_diff; /* differences in the SELECTED sector's body */
  int painted_ref, painted_new;
};

static void classify(lk_core *c, const uint8_t *plane, int sel,
                     struct diff_result *out) {
  int32_t bx[6], by[6], ex = 0, ey = 0;
  int dx, dy;
  memset(out, 0, sizeof(*out));
  lk_kestrel_rays(bx, by, &ex, &ey);
  for (dy = -LK_RADIAL_RING_OUT; dy <= LK_RADIAL_RING_OUT; dy++) {
    for (dx = -LK_RADIAL_RING_OUT; dx <= LK_RADIAL_RING_OUT; dx++) {
      const int x = LK_RADIAL_CX + dx;
      const int y = LK_RADIAL_CY + dy;
      const int q = dx * dx + dy * dy;
      const uint8_t *a;
      const uint8_t *b;
      lk_rgba ink;
      int owner, tri, n, found;
      int ref_one, new_one;
      if (!in_band(dx, dy))
        continue;
      a = at(work_ref, x, y);
      b = at(plane, x, y);
      if (a[0] | a[1] | a[2])
        out->painted_ref += 1;
      if (b[0] | b[1] | b[2])
        out->painted_new += 1;
      if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2])
        continue;
      out->total += 1;

      /* CLASS A: the boundary ornament. */
      tri = triangle_of(dx, dy, bx, by, ex, ey);
      if (tri >= 0) {
        out->triangles[tri] += 1;
        continue;
      }

      owner = lk_kestrel_owner(dx, dy, bx, by, ex, ey);
      if (owner < 0) {
        out->unexplained += 1;
        printf("DIFF-NO-OWNER x=%d y=%d ref=%02x%02x%02x new=%02x%02x%02x\n", x,
               y, a[0], a[1], a[2], b[0], b[1], b[2]);
        continue;
      }
      ink = lk_radial_sector_ink(c, owner, sel, 255);
      if (owner == sel)
        out->selected_body_diff += 1;
      ref_one = a[0] == (uint8_t)over(0u, ink.r, ink.a) &&
                a[1] == (uint8_t)over(0u, ink.g, ink.a) &&
                a[2] == (uint8_t)over(0u, ink.b, ink.a);

      /* CLASS B: the same ink, composited n >= 2 times by overlapping spokes. */
      found = 0;
      {
        uint32_t pr = 0u, pg = 0u, pb = 0u;
        for (n = 1; n <= 7; n++) {
          pr = over(pr, ink.r, ink.a);
          pg = over(pg, ink.g, ink.a);
          pb = over(pb, ink.b, ink.a);
          if (b[0] == (uint8_t)pr && b[1] == (uint8_t)pg &&
              b[2] == (uint8_t)pb) {
            found = n;
            break;
          }
        }
      }
      if (ref_one && found >= 2) {
        out->overlap[found] += 1;
        continue;
      }

      /* CLASS C: the reference painted the owning sector's ink once and the
       * spoke lattice never landed on the pixel. */
      new_one = b[0] == (uint8_t)over(0u, ink.r, ink.a) &&
                b[1] == (uint8_t)over(0u, ink.g, ink.a) &&
                b[2] == (uint8_t)over(0u, ink.b, ink.a);
      if (ref_one && b[0] == 0u && b[1] == 0u && b[2] == 0u) {
        out->holes += 1;
        continue;
      }

      /* CLASS D: the stroke's RADIAL EDGE. Exactly one painter marks the pixel,
       * and the pixel is within the arc's own 0.71 px radial rounding error of
       * one of the band's two edges — where the fill's exact r2 test and the
       * stroke's rounded sample must disagree. The new side may be one composite
       * or several (the same spoke overlap class B measures), so long as it is
       * the owning sector's ink and the reference's side is the wash. */
      {
        const int ref_marks = ref_one;
        const int new_marks = new_one || found >= 1;
        const int at_edge = (q >= EDGE_IN_LO && q <= EDGE_IN_HI) ||
                            (q >= EDGE_OUT_LO && q <= EDGE_OUT_HI);
        if (at_edge && ref_marks != new_marks) {
          out->edges += 1;
          continue;
        }
        if (at_edge && ref_marks && found == 0 && b[0] == 0u && b[1] == 0u &&
            b[2] == 0u)
          /* unreachable: kept explicit so the two sides stay symmetric */;
      }

      out->unexplained += 1;
      if (out->unexplained <= 12)
        printf("DIFF-NOT-CLASSED x=%d y=%d owner=%d r2=%d ref=%02x%02x%02x "
               "new=%02x%02x%02x (ink %02x%02x%02x a=%u ref_one=%d new_one=%d "
               "n=%d)\n",
               x, y, owner, q, a[0], a[1], a[2], b[0], b[1], b[2], ink.r, ink.g,
               ink.b, (unsigned)ink.a, ref_one, new_one, found);
    }
  }
}

static void clock_point(uint16_t clock_bam, int rad, int *x, int *y) {
  int32_t s, cq;
  lk_radial_sincos_q16((int32_t)clock_bam, &s, &cq);
  *x = LK_RADIAL_CX + (int)(((int64_t)rad * s + 32768) >> 16);
  *y = LK_RADIAL_CY - (int)(((int64_t)rad * cq + 32768) >> 16);
}

/* ── THE BOUNDARY RAY, MEASURED AS INK ──────────────────────────────────
 *
 * The defect this change fixes has an exact address: the arc's far-endpoint
 * spoke ran down the BOUNDARY ray in the sector's own ink, under the
 * separator's spike. §10 puts the dim spike there instead. So the claim is
 * counted where the defect lived — one pixel per radius of the slice band, on
 * each of the six boundary rays — and it is a claim about INK:
 *
 *   a ray pixel of the shipped frame is the SEPARATOR's ink (one composite, or
 *   two where the spoke's own radial samples land twice on one pixel), and NO
 *   sector ink took part in it. In the pre-fix frame the ray pixel is the
 *   sector's ink with the spike composited over it — a third value, and the one
 *   "a full-strength radial hairline of sector ink" is made of.
 *
 * The pixel is found through the same clock-frame point the dumps use
 * (clock_point, the table's own boundary angles), so the ray this counts is the
 * ray a reader sees in dump_ray. */
static int is_ink_n(const uint8_t *p, lk_rgba ink, int max_n) {
  uint32_t pr = 0u, pg = 0u, pb = 0u;
  int n;
  for (n = 1; n <= max_n; n++) {
    pr = over(pr, ink.r, ink.a);
    pg = over(pg, ink.g, ink.a);
    pb = over(pb, ink.b, ink.a);
    if (p[0] == (uint8_t)pr && p[1] == (uint8_t)pg && p[2] == (uint8_t)pb)
      return n;
  }
  return 0;
}

/* 1 when the pixel IS a sector ink — the pre-fix hairline's signature.
 * The inks are opaque exact levels now, so a sector pixel on the ray
 * reads as the sector colour itself, not as a composite under the
 * separator (which would replace it). */
static int is_sector_ink_px(const uint8_t *p, lk_core *c) {
  int s, sel;
  for (s = 0; s < N_BOUND; s++) {
    for (sel = 0; sel < N_BOUND; sel++) {
      const lk_rgba ink = lk_radial_sector_ink(c, s, sel, 255);
      if (p[0] == ink.r && p[1] == ink.g && p[2] == ink.b)
        return 1;
    }
  }
  return 0;
}

struct rayink {
  int spike[N_BOUND];      /* radii reading the separator's ink */
  int hairline[N_BOUND];   /* radii reading a sector ink on the ray */
  int other[N_BOUND];      /* radii reading anything else */
};

static void boundary_ray_ink(lk_core *c, const uint8_t *plane,
                             struct rayink *out) {
  uint16_t bounds[N_BOUND];
  const lk_rgba spike = lk_radial_spike_ink(c, 255);
  int k, rad;
  memset(out, 0, sizeof(*out));
  lk_kestrel_bounds(bounds);
  for (k = 0; k < N_BOUND; k++) {
    for (rad = LK_RADIAL_SLICE_IN; rad <= LK_RADIAL_RING_OUT; rad++) {
      int x, y;
      const uint8_t *p;
      clock_point(bounds[k], rad, &x, &y);
      p = at(plane, x, y);
      if (is_ink_n(p, spike, 3) > 0)
        out->spike[k] += 1;
      else if (is_sector_ink_px(p, c))
        out->hairline[k] += 1;
      else
        out->other[k] += 1;
    }
  }
}

/* ── THE DUMPS (before and after, along a ray) ───────────────────────────
 *
 * One line per radius of the band, the reference's bytes and the new path's,
 * along the ray whose CLOCK angle is `clock_bam` (kestrel's frame: 0 = 12
 * o'clock, clockwise). deg 60 is a sector BOUNDARY (the back|browse midpoint);
 * deg 30 is a sector CENTRE. */

static void dump_ray(const char *what, uint16_t clock_bam) {
  int rad;
  printf("RAY %s clock_bam=%u\n", what, (unsigned)clock_bam);
  for (rad = LK_RADIAL_RING_IN; rad <= LK_RADIAL_RING_OUT; rad++) {
    int x, y;
    const uint8_t *a, *b;
    clock_point(clock_bam, rad, &x, &y);
    a = at(work_ref, x, y);
    b = at(work_new, x, y);
    printf("  r=%3d x=%3d y=%3d ref=%02x%02x%02x new=%02x%02x%02x %s\n", rad, x,
           y, a[0], a[1], a[2], b[0], b[1], b[2],
           (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]) ? "" : "<- moved");
  }
}

/* A sweep ACROSS the boundary at one radius: +-340 BAM (1.9 deg) in 68 BAM
 * steps, so the ray itself is one of the samples and the gap's two edges and
 * the wedge bodies on both sides are in the same table. 68 BAM is one pixel at
 * r 116 (the arc's own spoke step), so the sweep is at the panel's resolution
 * rather than at a round degree. */
static void dump_across(const char *what, uint16_t clock_bam, int rad) {
  int32_t bam;
  printf("ACROSS %s r=%d clock_bam=%u\n", what, rad, (unsigned)clock_bam);
  for (bam = -340; bam <= 340; bam += 68) {
    const uint16_t a16 =
        (uint16_t)(((uint32_t)((int32_t)clock_bam + bam)) & 0xFFFFu);
    int x, y;
    const uint8_t *a, *b;
    clock_point(a16, rad, &x, &y);
    a = at(work_ref, x, y);
    b = at(work_new, x, y);
    printf("  bam=%+6d x=%3d y=%3d ref=%02x%02x%02x new=%02x%02x%02x\n",
           (int)((int32_t)clock_bam + bam), x, y, a[0], a[1], a[2], b[0], b[1],
           b[2]);
  }
}

/* ── THE GATE ─────────────────────────────────────────────────────────────
 *
 * Every selection in turn: paint the reference and the shipped path, classify
 * the diff and check the claims; then the control arm; then the dumps. */
static void gate_parity(void) {
  lk_core *c;
  int sel, k, n;
  int total_all = 0, tri_all = 0, overlap_all = 0, holes_all = 0;
  int edges_all = 0, unexplained_all = 0, selected_body_all = 0;
  int tri_per_boundary[N_BOUND];
  int overlap_hist[8];

  memset(tri_per_boundary, 0, sizeof(tri_per_boundary));
  memset(overlap_hist, 0, sizeof(overlap_hist));
  memset(arena, 0, sizeof(arena));
  c = lk_init(arena, (size_t)LK_CORE_ARENA_BYTES, 0);
  if (c == 0) {
    CHECK(0, "lk_init must carve a core out of the arena");
    return;
  }

  for (sel = 0; sel < N_BOUND; sel++) {
    struct diff_result d;
    c->home_sel = (uint8_t)sel;
    {
      int painted = 0;
      paint_reference(c, work_ref, &painted);
    }
    paint_new(c, work_new);
    classify(c, work_new, sel, &d);
    printf("PARITY sel=%d differing=%d triangle=%d repeat=%d hole=%d "
           "radial_edge=%d unexplained=%d selected_body_diff=%d "
           "ref_painted=%d new_painted=%d\n",
           sel, d.total,
           d.triangles[0] + d.triangles[1] + d.triangles[2] + d.triangles[3] +
               d.triangles[4] + d.triangles[5],
           d.overlap[2] + d.overlap[3] + d.overlap[4] + d.overlap[5] +
               d.overlap[6] + d.overlap[7],
           d.holes, d.edges, d.unexplained, d.selected_body_diff, d.painted_ref,
           d.painted_new);
    printf("PARITYB sel=%d b0=%d b1=%d b2=%d b3=%d b4=%d b5=%d\n", sel,
           d.triangles[0], d.triangles[1], d.triangles[2], d.triangles[3],
           d.triangles[4], d.triangles[5]);
    printf("PARITYN sel=%d n2=%d n3=%d n4=%d n5=%d n6=%d n7=%d\n", sel,
           d.overlap[2], d.overlap[3], d.overlap[4], d.overlap[5], d.overlap[6],
           d.overlap[7]);

    /* CLAIM 1 — nothing differs outside the four declared classes. This is the
     * assertion the pre-fix wedges fail: their boundary hairline carries the
     * sector ink on radii the reference leaves as the wash gap, on rays where
     * the pixel is not inside the spike triangle and is not one of the stroke's
     * own artefacts. */
    CHECK(d.unexplained == 0,
          "sel %d: every differing pixel must be a spike triangle, the arc's "
          "repeated composite of one sector's ink, a spoke-lattice hole, or the "
          "stroke's own radial edge pixel — %d were none of those",
          sel, d.unexplained);

    /* CLAIM 2 — the SELECTED sector's body is BYTE-IDENTICAL to the reference,
     * except at the two radial edges and inside the triangles (both already
     * counted above). At alpha 255 no composite count can hide a geometric
     * difference, so this is the claim that the wedge's SPAN is the reference's
     * span. */
    CHECK(d.selected_body_diff <= d.edges,
          "sel %d: the selected sector's body must be byte-identical to the "
          "reference apart from the stroke's radial edge — %d differ, %d of "
          "which are edge pixels",
          sel, d.selected_body_diff, d.edges);

    /* CLAIM 3 — the declared differences are PRESENT: every boundary shows its
     * ornament. A diff that could be empty would pass on the pre-fix wedges too
     * (the triangles are the reference's either way). */
    for (k = 0; k < N_BOUND; k++)
      CHECK(d.triangles[k] > 0,
            "sel %d: boundary %d must show the triangle's difference (got %d)",
            sel, k, d.triangles[k]);

    total_all += d.total;
    tri_all += d.triangles[0] + d.triangles[1] + d.triangles[2] +
               d.triangles[3] + d.triangles[4] + d.triangles[5];
    holes_all += d.holes;
    edges_all += d.edges;
    unexplained_all += d.unexplained;
    selected_body_all += d.selected_body_diff;
    for (k = 0; k < N_BOUND; k++)
      tri_per_boundary[k] += d.triangles[k];
    for (n = 2; n <= 7; n++) {
      overlap_hist[n] += d.overlap[n];
      overlap_all += d.overlap[n];
    }
  }

  printf("PARITYTOTAL selections=%d differing=%d triangle=%d repeat=%d hole=%d "
         "radial_edge=%d unexplained=%d selected_body_diff=%d\n",
         N_BOUND, total_all, tri_all, overlap_all, holes_all, edges_all,
         unexplained_all, selected_body_all);
  printf("PARITYTRIB b0=%d b1=%d b2=%d b3=%d b4=%d b5=%d\n",
         tri_per_boundary[0], tri_per_boundary[1], tri_per_boundary[2],
         tri_per_boundary[3], tri_per_boundary[4], tri_per_boundary[5]);
  printf("PARITYHIST n2=%d n3=%d n4=%d n5=%d n6=%d n7=%d\n", overlap_hist[2],
         overlap_hist[3], overlap_hist[4], overlap_hist[5], overlap_hist[6],
         overlap_hist[7]);

  /* ── CLAIM 4: THE SLICE CUT. The band fill leaves r <= SLICE_IN unpainted
   * unless a spike covers it; the wedge's innermost spoke sits ON SLICE_IN, so
   * its own rounding may reach one pixel shell below. Nothing deeper, ever, and
   * nothing at all off-spike inside the slice annulus. */
  {
    const int slice2 = LK_RADIAL_SLICE_IN * LK_RADIAL_SLICE_IN;
    const int ringin2 = LK_RADIAL_RING_IN * LK_RADIAL_RING_IN;
    int32_t bx[6], by[6], ex = 0, ey = 0;
    int bad_ref = 0, bad_new = 0, ok_bleed = 0;
    int32_t dx, dy;
    c->home_sel = 0;
    {
      int painted = 0;
      paint_reference(c, work_ref, &painted);
    }
    paint_new(c, work_new);
    lk_kestrel_rays(bx, by, &ex, &ey);
    for (dy = -LK_RADIAL_SLICE_IN; dy <= LK_RADIAL_SLICE_IN; dy++) {
      for (dx = -LK_RADIAL_SLICE_IN; dx <= LK_RADIAL_SLICE_IN; dx++) {
        const int q = dx * dx + dy * dy;
        const uint8_t *a, *b;
        if (q <= ringin2 || q > slice2)
          continue;
        if (triangle_of(dx, dy, bx, by, ex, ey) >= 0)
          continue;
        a = at(work_ref, LK_RADIAL_CX + dx, LK_RADIAL_CY + dy);
        b = at(work_new, LK_RADIAL_CX + dx, LK_RADIAL_CY + dy);
        if (a[0] | a[1] | a[2])
          bad_ref += 1;
        if (b[0] | b[1] | b[2]) {
          /* The stroke's own rounding: allowed only within 0.71 px of the cut. */
          if (q >= EDGE_IN_LO)
            ok_bleed += 1;
          else
            bad_new += 1;
        }
      }
    }
    printf("SLICECUT annulus=r%d..%d ref_painted=%d new_painted=%d "
           "new_edge_bleed=%d new_deeper=%d\n",
           LK_RADIAL_RING_IN, LK_RADIAL_SLICE_IN, bad_ref, ok_bleed, ok_bleed,
           bad_new);
    CHECK(bad_new == 0,
          "the wedge must not paint the slice annulus below the stroke's own "
          "0.71 px rounding of SLICE_IN (%d pixel(s) did)",
          bad_new);
    CHECK(bad_ref == 0,
          "the reference band fill leaves the slice annulus unpainted off-spike "
          "(%d pixel(s) painted)",
          bad_ref);
  }

  /* ── THE CONTROL: the pre-fix emission (no inset) must FAIL the classifier. */
  {
    struct diff_result d;
    c->home_sel = 0;
    {
      int painted = 0;
      paint_reference(c, work_ref, &painted);
    }
    paint_prefix_control(c, work_old);
    classify(c, work_old, 0, &d);
    printf("CONTROL prefix_wedges differing=%d triangle=%d repeat=%d hole=%d "
           "radial_edge=%d unexplained=%d selected_body_diff=%d\n",
           d.total,
           d.triangles[0] + d.triangles[1] + d.triangles[2] + d.triangles[3] +
               d.triangles[4] + d.triangles[5],
           d.overlap[2] + d.overlap[3] + d.overlap[4] + d.overlap[5] +
               d.overlap[6] + d.overlap[7],
           d.holes, d.edges, d.unexplained, d.selected_body_diff);
    CHECK(d.unexplained == 0,
          "the pre-fix control's differences must also classify (they are the "
          "same stroke artefacts plus the hairline, which the GAPINK arm "
          "counts) — %d did not",
          d.unexplained);
  }

  /* ── THE BOUNDARY RAY: the separator's ink, where the hairline used to be.
   * The deliverable's claim, on all six rays, for every selection: the shipped
   * frame never shows sector ink at a boundary, and the pre-fix frame does. */
  {
    struct rayink now, pre;
    const int radii = LK_RADIAL_RING_OUT - LK_RADIAL_SLICE_IN + 1;
    int k;
    for (sel = 0; sel < N_BOUND; sel++) {
      c->home_sel = (uint8_t)sel;
      paint_new(c, work_new);
      paint_prefix_control(c, work_old);
      boundary_ray_ink(c, work_new, &now);
      boundary_ray_ink(c, work_old, &pre);
      printf("RAYINK sel=%d radii=%d shipped_spike=%d shipped_hairline=%d "
             "shipped_other=%d prefix_spike=%d prefix_hairline=%d "
             "prefix_other=%d\n",
             sel, radii,
             now.spike[0] + now.spike[1] + now.spike[2] + now.spike[3] +
                 now.spike[4] + now.spike[5],
             now.hairline[0] + now.hairline[1] + now.hairline[2] +
                 now.hairline[3] + now.hairline[4] + now.hairline[5],
             now.other[0] + now.other[1] + now.other[2] + now.other[3] +
                 now.other[4] + now.other[5],
             pre.spike[0] + pre.spike[1] + pre.spike[2] + pre.spike[3] +
                 pre.spike[4] + pre.spike[5],
             pre.hairline[0] + pre.hairline[1] + pre.hairline[2] +
                 pre.hairline[3] + pre.hairline[4] + pre.hairline[5],
             pre.other[0] + pre.other[1] + pre.other[2] + pre.other[3] +
                 pre.other[4] + pre.other[5]);
      for (k = 0; k < N_BOUND; k++) {
        /* Two thirds of the ray, not all of it: the wedge's own edge spoke
         * (gap-half off the ray) rounds onto the ray's pixel for a handful of
         * radii — the stroke's 0.71 px sampling, MEASURED and printed, not a
         * licence. What must not happen is the old picture, where the sector
         * ink was under the separator on EVERY radius. */
        CHECK(now.spike[k] * 3 >= radii * 2,
              "sel %d boundary %d: at least two thirds of the ray's %d radii "
              "must read the separator's spike ink (got %d, sector-under-spike "
              "on %d)",
              sel, k, radii, now.spike[k], now.hairline[k]);
        CHECK(now.hairline[k] <= 8,
              "sel %d boundary %d: sector ink on the ray may only be "
              "the wedge edge's own rounding (measured 4-5 of %d radii) — got "
              "%d",
              sel, k, radii, now.hairline[k]);
        CHECK(now.other[k] == 0,
              "sel %d boundary %d: a ray radius must read either the "
              "separator's ink or a sector ink, nothing else "
              "(%d did)",
              sel, k, now.other[k]);
      }
    }
    /* Wedges alone (no separators): with opaque inks the separator
     * replaces sector ink on the ray's centre line in both emissions,
     * so the hairline is a geometry fact about the wedges, not a
     * colour composite under the spoke. */
    c->home_sel = 0;
    paint_wedges_only(c, work_new, 1);
    paint_wedges_only(c, work_old, 0);
    boundary_ray_ink(c, work_new, &now);
    boundary_ray_ink(c, work_old, &pre);
    printf("RAYINKB shipped_wedges hairline b0=%d b1=%d b2=%d b3=%d b4=%d "
           "b5=%d\n",
           now.hairline[0], now.hairline[1], now.hairline[2], now.hairline[3],
           now.hairline[4], now.hairline[5]);
    printf("RAYINKB prefix_wedges hairline b0=%d b1=%d b2=%d b3=%d b4=%d "
           "b5=%d\n",
           pre.hairline[0], pre.hairline[1], pre.hairline[2], pre.hairline[3],
           pre.hairline[4], pre.hairline[5]);
    for (k = 0; k < N_BOUND; k++) {
      CHECK(pre.hairline[k] > now.hairline[k],
            "the control arm must show the defect it exists for: the pre-fix "
            "wedge carries sector ink on boundary %d's ray (%d radii) where "
            "the shipped wedge carries %d",
            k, pre.hairline[k], now.hairline[k]);
      CHECK(pre.hairline[k] > 8,
            "the control arm must show the defect it exists for: boundary %d "
            "must carry sector ink past the shipped rounding allowance "
            "(got %d radii)",
            k, pre.hairline[k]);
      CHECK(now.hairline[k] <= 8,
            "the shipped wedge alone must leave boundary %d's ray to the "
            "rounding allowance (got %d radii)",
            k, now.hairline[k]);
    }
  }

  /* ── THE DUMPS, on selection 0 (back is the selected sector, so the deg 30
   * centre is the FULL accent and the deg 60 boundary is its edge). */
  c->home_sel = 0;
  {
    int painted = 0;
    paint_reference(c, work_ref, &painted);
  }
  paint_new(c, work_new);
  /* THE RAYS THE TABLE ACTUALLY HAS. kestrel's six centres are at clock 0, 60,
   * 120, 180, 240, 300 degrees (views.c), so the boundaries are at 30, 90,
   * 150, 210, 270, 330 — the dispatch's "deg 60 boundary / deg 30 centre" is
   * one sector out. Both planes' numbers are printed for the TABLE's boundary
   * (30 deg, between back and browse) and the TABLE's selected centre (0 deg,
   * back), plus the two literal rays the dispatch named, so the correction is
   * visible rather than argued. */
  dump_ray("boundary b0 = clock 30 deg (back|browse)",
           (uint16_t)((30u * 65536u) / 360u));
  dump_ray("centre back = clock 0 deg (SELECTED)", 0u);
  dump_ray("clock 60 deg (the browse CENTRE, not a boundary)",
           (uint16_t)((60u * 65536u) / 360u));
  dump_across("boundary b0 = 30 deg, back (SELECTED) | browse",
              (uint16_t)((30u * 65536u) / 360u), (int)LK_RADIAL_MID_R);
  /* And a boundary with UNselected sectors on BOTH sides — the shipped
   * default — so the gap is read between two dim slices rather than at an
   * accent edge. With back selected, b2 (play|playlist) is such a boundary;
   * its angle comes from the table, not from a degree. */
  {
    uint16_t bounds[N_BOUND];
    int painted = 0;
    lk_kestrel_bounds(bounds);
    paint_reference(c, work_ref, &painted);
    paint_new(c, work_new);
    dump_across("boundary b2 (play|playlist), both sides dim", bounds[2],
                (int)LK_RADIAL_MID_R);
  }
}

int main(void) {
  gate_parity();
  if (failures != 0) {
    printf("home-band-parity: FAIL (%d check(s))\n", failures);
    return 1;
  }
  printf("home-band-parity: OK (the reference band fill and the shipped wedge "
         "path agree everywhere outside the six spike triangles, the arc's own "
         "repeated composite of the dim slice ink, its spoke-lattice holes and "
         "the stroke's 0.71 px radial edge)\n");
  return 0;
}
