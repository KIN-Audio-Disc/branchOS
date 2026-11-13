/* prims_ring.c — ring/arc outlines (ops ring, arc) on the committed BAM16
 * sine table, ported from the retired 1-bit `ring.c`.
 *
 * The mono file carried its own copy of the sine table and did the trig
 * inline; this port walks `lk_bam_sincos` (Q16.16, cd_spectrum.c) so the
 * engine has exactly one trigonometry and no second derivation can drift.
 * Everything else is the mono algorithm unchanged:
 *
 *   - angular step = LK_TURN/(8r), floored at one BAM unit. That is ~0.79 px
 *     of arc per step at EVERY radius, which is what makes the ring gap-free
 *     at r = 1 and at r = 500 alike (a fixed sample count would gape).
 *   - thickness walks inward: r, r-1, ... r-t+1, `rr <= 0` never plotted, so
 *     the centre is untouchable no matter how thick the ring.
 *
 * Two deliberate differences from mono, both measured, both required by the
 * "gap-free at every radius" contract:
 *
 * 1. ROUNDING, not truncation (`+ 32768 >> 16`). The table's 1.0 is
 *    65534/65536, so truncation puts the 0-degree sample at (cx + r - 1, cy)
 *    for every radius >= 1; rounding lands it on (cx + r, cy), which is the
 *    pixel c_disc's lattice rule also calls radius r. That is the documented
 *    convention (gyrfalcon_color.h): ring outer edge == disc fill edge.
 * 2. ANGLE INTERPOLATION between the two neighbouring table entries. The
 *    committed table (and so `lk_bam_sincos`) quantises the angle to 256 BAM
 *    = 1.40625 degrees, i.e. up to +-0.0122*r px of offset error. Measured
 *    over r = 1..249 with this exact step, the RAW table already jumps two
 *    pixels between consecutive samples from r = 21 up and seven pixels at
 *    r = 249 — the mono ring therefore beads into a dotted circle at any
 *    radius a UI actually uses. A Q16.16 lerp between entry k and k+1 of the
 *    SAME committed values drops the worst jump to 1 px for every r in that
 *    range, so LK_TURN/(8r) really is <= 0.8 px of movement and the circle is
 *    8-connected (tests/test_color.c floods 8-adjacency over the painted set
 *    to prove it). Nothing is re-derived: both corner values come from
 *    `lk_bam_sincos`.
 *
 * C_RING_MAX_R mirrors the disc ceiling. Everything samples through c_plot:
 * clip, round aperture, alpha composite and dirty-line tracking apply.
 */
#include "gyrfalcon_color.h"

#include "gyrfalcon_internal.h"

#define C_RING_MAX_R 512
#define C_RING_MAX_T 512

/* lk_bam_sincos at sub-table resolution: linear interpolation between the
 * committed entries k and k+1 (Q16.16, floor-shifted — deterministic). The
 * 1.40625-degree quantisation of the raw table costs up to 0.0122*r px of
 * offset error, which is what would bead the ring; interpolating recovers the
 * true angle to within 0.02 px. `ang` must be normalised into [0, LK_TURN). */
static void c_bam_sincos_lerp(int ang, int32_t *sin_q16, int32_t *cos_q16) {
  int base = ang & ~0xFF;
  long frac = (long)(ang & 0xFF);
  int32_t s0_q16, c0_q16, s1_q16, c1_q16;
  lk_bam_sincos(base, &s0_q16, &c0_q16);
  lk_bam_sincos(base + 0x100, &s1_q16, &c1_q16); /* wraps to entry 0 */
  *sin_q16 = (int32_t)((long)s0_q16 + (((long)(s1_q16 - s0_q16) * frac) >> 8));
  *cos_q16 = (int32_t)((long)c0_q16 + (((long)(c1_q16 - c0_q16) * frac) >> 8));
}

/* One radial spoke: `t` samples inward from radius r at BAM angle `ang`. */
static void c_arc_spoke(lk_ccanvas *c, int cx, int cy, int r, int t, int ang,
                        lk_cpaint p) {
  int32_t s_q16, c_q16;
  c_bam_sincos_lerp(ang, &s_q16, &c_q16);
  for (int i = 0; i < t; i++) {
    int rr = r - i;
    /* Never paint the centre (or beyond it): a full-disc "ring" stays a ring
     * and (cx, cy) is never touched. */
    if (rr <= 0)
      break;
    {
      /* Q16.16 -> nearest pixel offset; `int64_t` keeps rr*65534 (~3.4e7 at
       * the r ceiling) exact and, unlike `long` on the ILP32 target, leaves
       * the centre add room so `cx + offset` cannot overflow. */
      int64_t ox = ((int64_t)rr * (int64_t)c_q16 + 32768) >> 16;
      int64_t oy = ((int64_t)rr * (int64_t)s_q16 + 32768) >> 16;
      int64_t px = (int64_t)cx + ox;
      int64_t py = (int64_t)cy + oy;
      /* Off-canvas samples are rejected by c_plot's box gate before the
       * working buffer is touched, so dropping them here moves no pixel. */
      if (px < 0 || px >= (int64_t)c->w || py < 0 || py >= (int64_t)c->h)
        continue;
      c_plot(c, (int)px, (int)py, c_paint_at(p, (int)px, (int)py));
    }
  }
}

/* Shared sweep. `base` is already normalised into [0, LK_TURN); `span` is in
 * [0, LK_TURN], where LK_TURN means the closed full turn. */
static void c_arc_sweep(lk_ccanvas *c, int cx, int cy, int r, int t, int base,
                        int span, lk_cpaint p) {
  int64_t denom = 8 * (int64_t)(r > 1 ? r : 1);
  int step = (int)((int64_t)LK_TURN / denom);
  int k;
  if (step < 1)
    step = 1;
  for (k = 0; k < span; k += step)
    c_arc_spoke(c, cx, cy, r, t, (base + k) % LK_TURN, p);
  /* The far endpoint is always emitted so an arc lands exactly on ang1. If it
   * coincides with the start spoke (a full turn, or a zero-length sweep) the
   * k == 0 spoke already painted it: emitting it twice would darken one pixel
   * of a semi-transparent arc, which the mono 1-bit path could not see. */
  if (span == 0 || (base + span) % LK_TURN != base)
    c_arc_spoke(c, cx, cy, r, t, (base + span) % LK_TURN, p);
}

/* The radius/thickness/paint gate both public verbs share; 1 => draw. */
static int c_ring_ready(int r, int t, lk_cpaint p) {
  if (r <= 0 || r > C_RING_MAX_R)
    return 0;
  if (t <= 0 || t > C_RING_MAX_T)
    return 0;
  /* TEXEL resolves only through c_blit. */
  return p.kind != LK_CTEXEL;
}

void c_ring(lk_ccanvas *c, int cx, int cy, int r, int t, lk_cpaint p) {
  if (c == 0)
    return;
  c_op_begin(c);
  if (!c_ring_ready(r, t, p))
    return;
  c_arc_sweep(c, cx, cy, r, t, 0, LK_TURN, p);
}

void c_arc(lk_ccanvas *c, int cx, int cy, int r, int t, int ang0_bam,
           int ang1_bam, lk_cpaint p) {
  int base, span;
  if (c == 0)
    return;
  c_op_begin(c);
  if (!c_ring_ready(r, t, p))
    return;
  base = ((ang0_bam % LK_TURN) + LK_TURN) % LK_TURN;
  /* `int64_t` (not `long`: 32-bit on the ILP32 target) keeps an extreme BAM
   * pair free of signed overflow. */
  span = (int)((((int64_t)ang1_bam - (int64_t)ang0_bam) % LK_TURN + LK_TURN) %
               LK_TURN);
  c_arc_sweep(c, cx, cy, r, t, base, span, p);
}
