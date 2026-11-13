/* vec2.c — the Q16.16 2-D vector kit (leafos_vec2.h).
 *
 * ONE ARITHMETIC AUTHORITY. Nothing in this file computes a square root, a
 * sine, an angle or a Q16 multiply of its own: those are lk_isqrt,
 * lk_bam_sincos, lk_atan2_bam and lk_q16_mul from src/math.c, called through
 * their documented contracts. What is left here is composition, plus the 64-bit
 * divide per component in lk_vec2_set_mag that leafos_math.h has no entry point
 * for — it is stated in that function and reported in the header rather than
 * hidden.
 *
 * INTEGER ONLY (§2/I4): no float, no double, no libm — the build's
 * -Werror=float-conversion is the enforcement.
 *
 * NO STATE (§2/I2): no file-scope object of any kind below is writable. Every
 * function is value-in / value-out, so a replay is byte-identical (I1) and two
 * cores in one process cannot interfere through this kit.
 */
#include "leafos_vec2.h"

/* Q16.16 one, spelled as a literal exactly as src/math.c spells it: this kit
 * deliberately does not include leafos_core_registry.h (which owns the name
 * LK_Q16_ONE) — a vector type must not drag the core's registry into a caller.
 * Same type, same number, no second constant for a caller to reconcile. */
#define VEC2_ONE 65536
#define VEC2_ZERO ((int32_t)0)

/* THE ONE ARITHMETIC RULE FOR int32 RESULTS in this file: an operation whose
 * exact value leaves int32 is carried out on UNSIGNED words, so it WRAPS
 * deterministically instead of being undefined. That is the rule lk_dist2 already
 * states in src/math.c ("computes in unsigned 64-bit so it WRAPS
 * deterministically rather than being undefined") and it is not optional here: a
 * signed `a + b` that overflows is UB, which UBSan flags and a -O2 build may
 * miscompile. Adding through uint32_t and converting back is the two's-complement
 * result, so the answer is defined for EVERY input. Whether the wrapped value is
 * MEANINGFUL is a domain question, and each function documents its own. */
static int32_t wrap_add32(int32_t a, int32_t b) {
  return (int32_t)((uint32_t)a + (uint32_t)b);
}

static int32_t wrap_sub32(int32_t a, int32_t b) {
  return (int32_t)((uint32_t)a - (uint32_t)b);
}

static lk_vec2 vec2_make(int32_t x, int32_t y) {
  lk_vec2 r;
  r.x = x;
  r.y = y;
  return r;
}

lk_vec2 lk_vec2_add(lk_vec2 a, lk_vec2 b) {
  return vec2_make(wrap_add32(a.x, b.x), wrap_add32(a.y, b.y));
}

lk_vec2 lk_vec2_sub(lk_vec2 a, lk_vec2 b) {
  return vec2_make(wrap_sub32(a.x, b.x), wrap_sub32(a.y, b.y));
}

lk_vec2 lk_vec2_scale(lk_vec2 a, int32_t k_q16) {
  /* lk_q16_mul returns `a` bit for bit at k == 65536: (a*65536 + 32768) >> 16 has
   * no remainder past the shift, so the one-unit identity is exact, not near. */
  return vec2_make(lk_q16_mul(a.x, k_q16), lk_q16_mul(a.y, k_q16));
}

int64_t lk_vec2_mag2(lk_vec2 v) {
  /* lk_dist2 is the exact int64 sum of squares; no root, no rounding, so this is
   * the radius test's comparison key. */
  return lk_dist2(v.x, v.y);
}

int32_t lk_vec2_mag(lk_vec2 v) {
  /* The components are ALREADY Q16.16, so x*x + y*y is Q32 and the root of THAT
   * is the Q16.16 length: no shift belongs here (a << 16 would answer the length
   * 256 times too large — the scale of the input already carries the 65536).
   * The radicand is uint64 because mag2 is an int64 sum of squares.
   *
   * RANGE: the root fits int32 while mag2 <= (2^31-1)^2, i.e. while the vector is
   * shorter than 32768 px — every coordinate the panel can hold, by four
   * decimal orders of magnitude. */
  return (int32_t)lk_isqrt((uint64_t)lk_vec2_mag2(v));
}

int32_t lk_vec2_dist(lk_vec2 a, lk_vec2 b) {
  return lk_vec2_mag(lk_vec2_sub(a, b));
}

lk_vec2 lk_vec2_set_mag(lk_vec2 v, int32_t len_q16) {
  int32_t m;
  lk_vec2 r;

  /* A length is non-negative; a non-positive request is the zero vector. Checked
   * before the division so the zero/negative cases never divide at all. */
  if (len_q16 <= 0)
    return vec2_make(VEC2_ZERO, VEC2_ZERO);

  m = lk_vec2_mag(v);
  if (m == 0)
    return vec2_make(VEC2_ZERO, VEC2_ZERO); /* no direction to keep */
  if (len_q16 == m)
    return v; /* exactly one: no division, no rounding, bit-identical */

  /* THE ONE DIVISION, and why it is a per-component rational scale rather than
   * lk_vec2_scale by a Q16 ratio len/m: a Q16 ratio is only 16 bits precise, so
   * scaling a LONG vector down to a unit length through it loses m^2/(2*65536^2)
   * units of length — 18 units at 189 px, which is an order of magnitude past
   * "within 2". Carrying the exact product and dividing once per component keeps
   * the error under ONE unit per component at any length, which is the guarantee
   * the header states. C's / truncates toward zero, so the result is never
   * longer than requested (a length cap can never be exceeded).
   *
   * 64-bit numerator: |x|,|len| <= 2^31 makes the product at most 2^62. */
  r.x = (int32_t)(((int64_t)v.x * (int64_t)len_q16) / (int64_t)m);
  r.y = (int32_t)(((int64_t)v.y * (int64_t)len_q16) / (int64_t)m);
  return r;
}

lk_vec2 lk_vec2_limit(lk_vec2 v, int32_t max_q16) {
  int32_t m;

  if (max_q16 <= 0)
    return vec2_make(VEC2_ZERO, VEC2_ZERO);
  m = lk_vec2_mag(v);
  /* Comparing the FLOORED length is the safe direction: a vector one unit over
   * the cap is shortened (never left over it), and a vector exactly on the cap
   * is left bit-for-bit alone. */
  if (m <= max_q16)
    return v;
  return lk_vec2_set_mag(v, max_q16);
}

lk_vec2 lk_vec2_normalize(lk_vec2 v) {
  return lk_vec2_set_mag(v, VEC2_ONE);
}

int32_t lk_vec2_dot(lk_vec2 a, lk_vec2 b) {
  /* Two Q16.16 products, summed in a fixed order, so dot(a,b) and dot(b,a) are
   * the same bits (int32 addition commutes before and after the wrap). The SUM
   * goes through wrap_add32: two defined int32 products whose exact sum leaves
   * int32 must WRAP (documented) rather than being signed overflow, which is UB.
   * Inside the documented domain the sum cannot leave int32, so nothing wraps and
   * the result is the exact dot within one unit. */
  return wrap_add32(lk_q16_mul(a.x, b.x), lk_q16_mul(a.y, b.y));
}

int32_t lk_vec2_heading(lk_vec2 v) {
  /* (y, x) in the order lk_atan2_bam takes, and the y-down screen is why +y is a
   * quarter turn rather than -y. */
  return lk_atan2_bam(v.y, v.x);
}

lk_vec2 lk_vec2_rotate(lk_vec2 v, int32_t ang_bam) {
  int32_t s = 0;
  int32_t c = 0;

  /* The core's one sine table. It quantises the turn into 256 steps (index
   * ang >> 8) and its amplitude is 65534, not 65536 — both are the table's
   * contract and are proved by tests/test_math.c and gyrfalcon's seams test, not
   * re-derived here. */
  lk_bam_sincos(ang_bam, &s, &c);
  return vec2_make(lk_q16_mul(v.x, c) - lk_q16_mul(v.y, s),
                   lk_q16_mul(v.x, s) + lk_q16_mul(v.y, c));
}

int32_t lk_vec2_angle_between(lk_vec2 a, lk_vec2 b) {
  /* The turn difference in unsigned arithmetic (two's complement subtraction of
   * the wrapped headings), masked into the half-open turn, then folded onto the
   * near side: an angle between directions is the SMALLER of the two ways round,
   * so the result is in [0, 32768] and is symmetric in its arguments. */
  int32_t d = (int32_t)(((uint32_t)lk_vec2_heading(b) - (uint32_t)lk_vec2_heading(a)) &
                        (uint32_t)(LK_TURN - 1));
  if (d > LK_TURN / 2)
    d = LK_TURN - d;
  return d;
}

lk_vec2 lk_vec2_lerp(lk_vec2 a, lk_vec2 b, int32_t t_q16) {
  /* lk_lerp_q16 answers both endpoints exactly and clamps the weight, so the
   * segment is closed by construction and there is no second rounding rule. */
  return vec2_make(lk_lerp_q16(a.x, b.x, t_q16), lk_lerp_q16(a.y, b.y, t_q16));
}

lk_vec2 lk_vec2_reflect(lk_vec2 v, lk_vec2 n) {
  int32_t d = lk_vec2_dot(v, n);
  /* 2*d as a Q16 multiply by 2.0: lk_q16_mul(d, 131072) == 2*d EXACTLY for every
   * int32 d (the +32768 bias is swallowed by the shift with no carry), so the
   * doubling costs no rounding and stays inside the one multiply rule. */
  int32_t two_d = lk_q16_mul(d, 2 * VEC2_ONE);
  return lk_vec2_sub(v, lk_vec2_scale(n, two_d));
}
