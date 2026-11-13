/* xform.c — the transform stage: 16.16 integer vertex mapping and its state.
 *
 * THE ONE PLACE A COORDINATE IS MAPPED. gyrfalcon.h states the matrix layout,
 * the rounding rule (nearest integer, ties toward +infinity, ONE rounding after
 * the whole dot product) and the saturation to the 16-bit vertex domain; this
 * file is the only implementation of it. Nothing below rounds anything twice,
 * because two roundings of the same point disagree by a pixel and a pixel is
 * the entire class of bug a transform invites.
 *
 * WHERE THE MAPPING BITES, and where it deliberately does not. The matrix moves
 * the VERTICES of the primitives that are DEFINED by vertices — line, triangle,
 * polygon (78), curve (79) — and, for ring/arc, the centre when the map is a
 * pure translation (the radius and the BAM16 angles are invariant under one,
 * so that case is exact and it is the case a HUD that slides a gauge uses).
 * Every primitive defined by an axis-aligned EXTENT (fill_rect, round_rect,
 * circle, ellipse, text, blit, cd_disc) and every stroked extent that would
 * have to become an ellipse (ring/arc under a scale or a rotation) is REFUSED
 * BY NAME while a non-identity matrix is in force (src/ops_exec.c
 * xform_refusal). It is never drawn untransformed: a picture that looks right
 * while the matrix is a lie is the failure mode this split exists to prevent.
 * Inverse-mapping an extent is a different rasteriser and is not this op.
 *
 * The matrix is canvas STATE exactly like the pen (src/pstate.c) and the blend
 * mode: it survives any number of draws, it is not a draw (no pixel, no
 * gfx_ops), c_init starts it at the identity, and lk_cstate snapshots it so a
 * push/pop scope restores it by construction rather than by memory.
 *
 * Integer only: no float, no heap, no RNG, no clock.
 */
#include "gyrfalcon_color.h"

const lk_xform lk_xform_identity = {LK_XFORM_ONE, 0, 0, LK_XFORM_ONE, 0, 0};

int lk_xform_is_identity(const lk_xform *m) {
  if (m == 0)
    return 0;
  return (m->a == (int32_t)LK_XFORM_ONE && m->b == 0 && m->c == 0 &&
          m->d == (int32_t)LK_XFORM_ONE && m->e == 0 && m->f == 0)
             ? 1
             : 0;
}

int lk_xform_is_translation(const lk_xform *m) {
  if (m == 0)
    return 0;
  return (m->a == (int32_t)LK_XFORM_ONE && m->b == 0 && m->c == 0 &&
          m->d == (int32_t)LK_XFORM_ONE)
             ? 1
             : 0;
}

/* |v| as a magnitude, so the determinant test below multiplies unsigned values:
 * |a|, |b|, |c|, |d| <= 2^31 and a product of two of them <= 2^62, which fits
 * uint64_t with room to spare. Writing the test this way is what keeps
 * |a| = |b| = |c| = |d| = 2^31 (four INT32_MIN entries) from overflowing a
 * signed subtraction — the one input where `a*d - b*c` in int64 is UB. */
static uint64_t xform_mag(int32_t v) {
  return (v < 0) ? (uint64_t)(-(int64_t)v) : (uint64_t)v;
}

int lk_xform_is_singular(const lk_xform *m) {
  uint64_t ad, bc;
  int ad_neg, bc_neg;
  if (m == 0)
    return 0;
  ad = xform_mag(m->a) * xform_mag(m->d);
  bc = xform_mag(m->b) * xform_mag(m->c);
  if (ad != bc) {
    return 0; /* |a*d| != |b*c|: the products of the two rows cannot cancel */
  }
  if (ad == 0U) {
    return 1; /* both products are zero, so the determinant is zero */
  }
  ad_neg = (m->a < 0) != (m->d < 0);
  bc_neg = (m->b < 0) != (m->c < 0);
  /* Equal magnitudes: det = ad - bc is zero exactly when the signs agree. */
  return (ad_neg == bc_neg) ? 1 : 0;
}

/* floor(v / LK_XFORM_ONE) for a negative or positive v, without relying on the
 * implementation-defined right shift of a negative value: C's `/` truncates
 * toward zero, so one case is adjusted (the same discipline as prims_tri.c's
 * tri_floor_div). This IS the rounding rule's second half — "nearest, ties
 * toward +infinity" applied to (num + LK_XFORM_HALF). */
static int64_t xform_floor_one(int64_t v) {
  int64_t q = v / LK_XFORM_ONE;
  if (v % LK_XFORM_ONE < 0) {
    q--;
  }
  return q;
}

/* The one rounding, and the one saturation. |num| <= (2^31 * 32768) * 2 + 2^31
 * < 2^48 for any coordinate the vertex verbs can carry, so the addition of
 * LK_XFORM_HALF cannot overflow int64. */
static int32_t xform_round_sat(int64_t num) {
  int64_t v = xform_floor_one(num + LK_XFORM_HALF);
  if (v > 32767) {
    return 32767;
  }
  if (v < -32768) {
    return -32768;
  }
  return (int32_t)v;
}

int lk_xform_map_x(const lk_xform *m, int x, int y) {
  if (m == 0) {
    return x;
  }
  return (int)xform_round_sat((int64_t)m->a * (int64_t)x +
                              (int64_t)m->c * (int64_t)y + (int64_t)m->e);
}

int lk_xform_map_y(const lk_xform *m, int x, int y) {
  if (m == 0) {
    return y;
  }
  return (int)xform_round_sat((int64_t)m->b * (int64_t)x +
                              (int64_t)m->d * (int64_t)y + (int64_t)m->f);
}

/* ---- The canvas's matrix: state, not a draw ---------------------------- */

const lk_xform *c_xform(const lk_ccanvas *c) {
  /* A NULL canvas reads as the identity so the op executor's validation-only
   * walk maps nothing: it has no matrix to read and, by the NULL-canvas
   * contract, no pixel to move either way. */
  return (c != 0) ? &c->xform : &lk_xform_identity;
}

void c_xform_set(lk_ccanvas *c, const lk_xform *m) {
  if (c == 0 || m == 0) {
    return;
  }
  /* Verbatim: the matrix is not validated here. A matrix with a projective
   * third row cannot arrive through this API (lk_xform has no third row), and a
   * singular one is legal state whose draws are refused by name at the op
   * boundary — refusing it here would be a second, disagreeing gate. */
  c->xform = *m;
}

void c_xform_reset(lk_ccanvas *c) {
  if (c == 0) {
    return;
  }
  c->xform = lk_xform_identity;
}
