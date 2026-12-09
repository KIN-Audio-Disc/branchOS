/* math.c — the integer math kit (leafos_math.h).
 *
 * Integer only, no libm, no float (D2). Every intermediate that could overflow
 * a 32-bit int is int64: a full int32 interpolation span is 2^32, and a squared
 * int32 distance is 2^63. Truncation direction is documented per function in
 * the header, because "toward zero" and "toward -infinity" differ for negative
 * deltas and that difference is exactly the kind of off-by-one this kit exists
 * to remove.
 *
 * No state anywhere: every function is a pure function of its arguments, so a
 * replay is byte-identical (I1) and nothing here can be a per-frame input.
 */
#include "leafos_math.h"

int32_t lk_clamp(int32_t v, int32_t lo, int32_t hi) {
  /* Empty range first: documented as "returns lo", never an artefact of the
   * comparison order (the raise-then-lower pair would answer hi). */
  if (hi < lo)
    return lo;
  if (v < lo)
    return lo;
  if (v > hi)
    return hi;
  return v;
}

int64_t lk_clamp_i64(int64_t v, int64_t lo, int64_t hi) {
  /* Same empty-range answer as lk_clamp: `lo`, not the comparison order's hi. */
  if (hi < lo)
    return lo;
  if (v < lo)
    return lo;
  if (v > hi)
    return hi;
  return v;
}

int16_t lk_sat_i16(int64_t v) {
  if (v > (int64_t)INT16_MAX)
    return INT16_MAX;
  if (v < (int64_t)INT16_MIN)
    return INT16_MIN;
  return (int16_t)v;
}

uint16_t lk_sat_u16(int64_t v) {
  if (v > (int64_t)UINT16_MAX)
    return UINT16_MAX;
  if (v < 0)
    return 0u;
  return (uint16_t)v;
}

uint8_t lk_sat_u8(int64_t v) {
  if (v > 255)
    return 255u;
  if (v < 0)
    return 0u;
  return (uint8_t)v;
}

int32_t lk_lerp_q16(int32_t a, int32_t b, int32_t t_q16) {
  int64_t d;
  /* Endpoints are answered directly so they are EXACT, not "exact after
   * rounding": a caller that animates to a target must land on it. */
  if (t_q16 <= 0)
    return a;
  if (t_q16 >= 65536)
    return b;
  d = (int64_t)b - (int64_t)a;
  /* Half toward +infinity: the +32768 bias before an arithmetic shift floors a
   * non-negative quantity, so a negative delta's exact .5 rounds up (toward
   * zero) rather than away from it. */
  return (int32_t)((int64_t)a + ((d * (int64_t)t_q16 + 32768) >> 16));
}

int32_t lk_norm_q16(int32_t v, int32_t lo, int32_t hi) {
  int64_t span;
  /* Zero-width (or inverted) input range: no interior exists, answer 0 and
   * never divide. */
  if (hi <= lo)
    return 0;
  if (v <= lo)
    return 0;
  if (v >= hi)
    return 65536;
  span = (int64_t)hi - (int64_t)lo;
  return (int32_t)((((int64_t)v - (int64_t)lo) * 65536) / span);
}

int32_t lk_map_q16(int32_t v, int32_t in_lo, int32_t in_hi, int32_t out_lo, int32_t out_hi) {
  /* norm clamps to [0, 65536] and lerp clamps its weight, so the output range
   * is closed by construction: nothing outside [out_lo, out_hi] can escape. */
  return lk_lerp_q16(out_lo, out_hi, lk_norm_q16(v, in_lo, in_hi));
}

int64_t lk_dist2(int32_t dx, int32_t dy) {
  /* Unsigned 64-bit squares: arithmetic that can only wrap, never UB (a signed
   * int64 overflow here would be undefined and UBSan-visible). The sum is exact
   * whenever it fits INT64_MAX, i.e. for every pair except |dx| == |dy| == 2^31,
   * whose true value is 2^63 — a radius no caller has, documented in the
   * header. */
  uint64_t x = (uint64_t)((dx < 0) ? -(int64_t)dx : (int64_t)dx);
  uint64_t y = (uint64_t)((dy < 0) ? -(int64_t)dy : (int64_t)dy);
  return (int64_t)(x * x + y * y);
}

uint32_t lk_isqrt(uint64_t v) {
  uint64_t r = 0;
  uint64_t bit = (uint64_t)1 << 62; /* the highest power of four in uint64 */

  while (bit > v)
    bit >>= 2;
  /* Each step asks "does the current root plus this power of four still fit in
   * v?" — the classic digit-by-digit restoring square root, exact for every
   * input, no division and no float. */
  while (bit != 0) {
    if (v >= r + bit) {
      v -= r + bit;
      r = (r >> 1) + bit;
    } else {
      r >>= 1;
    }
    bit >>= 2;
  }
  return (uint32_t)r;
}

int32_t lk_fract_q16(int32_t v) {
  /* C's % truncates toward zero, which is exactly the sign-preserving rule
   * documented in the header (-1.25 -> -0.25). int64 keeps INT32_MIN legal. */
  return (int32_t)((int64_t)v % (int64_t)LK_TURN);
}

/* The first-octant half of atan2: the direction of the vector (den, num) with
 * 0 <= num <= den, as an angle in [0, 8192].
 *
 * tan(ang) <= num/den  <=>  sin(ang)*den <= cos(ang)*num, compared as int64
 * products: this needs no division by a hypotenuse and no second sine — it uses
 * the ONE table through lk_bam_sincos, so the inverse can never disagree with
 * the forward transform.
 *
 * THE SEARCH IS OVER TABLE STEPS, NOT OVER BAM UNITS. lk_bam_sincos quantises
 * the turn into 256 steps of 256 BAM (its index is ang >> 8), so the predicate
 * is a STEP FUNCTION: within one step it answers the same for all 256 angles.
 * Searching BAM units would therefore return the edge of a flat region, up to a
 * full step out. Searching the octant's 33 table entries finds the step the
 * target ratio falls inside; the crossing is then interpolated BETWEEN those
 * two entries using the same predicate's own residuals, so a ratio that sits a
 * tenth of a step past a table entry is answered a tenth of a step past it
 * instead of at the midpoint or the edge. When the ratio IS a table entry (the
 * common case: the input pair was produced by this table) the residual is
 * exactly 0 and the answer is that entry's angle.
 */
static int32_t atan_first_octant(int64_t num, int64_t den) {
  int32_t lo = 0;  /* predicate always holds at step 0: sin(0) == 0 */
  int32_t hi = 32; /* one octant = 32 table steps; tan(45 deg) = 1 > num/den */
  int32_t s0 = 0;
  int32_t c0 = 0;
  int32_t s1 = 0;
  int32_t c1 = 0;
  int64_t f0;
  int64_t f1;
  int i;

  /* Exactly the diagonal: the quantised pair is (s, s), and 45 deg is exact. */
  if (num == den)
    return 8192;

  for (i = 0; i < 8; i++) {
    int32_t mid = lo + (hi - lo) / 2;
    int32_t s = 0;
    int32_t c = 0;
    if (mid == lo || mid == hi)
      break; /* bracket closed: the crossing is between two table steps */
    lk_bam_sincos(mid * 256, &s, &c);
    if ((int64_t)s * den <= (int64_t)c * num)
      lo = mid;
    else
      hi = mid;
  }
  if (lo >= 32)
    return 8192;

  /* Residuals of the predicate at the two entries that bracket the ratio:
   * f0 <= 0 < f1. Their difference is the step's whole swing, so -f0 / (f1-f0)
   * is where inside the step the target sits. */
  lk_bam_sincos(lo * 256, &s0, &c0);
  lk_bam_sincos((lo + 1) * 256, &s1, &c1);
  f0 = (int64_t)s0 * den - (int64_t)c0 * num;
  f1 = (int64_t)s1 * den - (int64_t)c1 * num;
  if (f1 <= f0)
    return lo * 256; /* no swing to interpolate across: answer the step */
  return lo * 256 + (int32_t)(((-f0) * 256) / (f1 - f0));
}

int32_t lk_atan2_bam(int32_t y, int32_t x) {
  int64_t ax;
  int64_t ay;
  int32_t base;
  int32_t theta; /* |angle from +x| inside the first quadrant, [0, 16384] */
  int32_t ang;

  /* No direction: the +x axis, by definition. */
  if (x == 0 && y == 0)
    return 0;

  ax = (x < 0) ? -(int64_t)x : (int64_t)x;
  ay = (y < 0) ? -(int64_t)y : (int64_t)y;

  /* Fold onto the first octant: the search always sees the SHORT side over the
   * LONG side, so its tangent argument stays in [0, 1]. */
  if (ay <= ax)
    base = atan_first_octant(ay, ax);
  else
    base = atan_first_octant(ax, ay);

  /* Unfold the octant into the quadrant. When |y| <= |x| the angle is measured
   * from the x axis (0..45 deg); otherwise the base IS the angle from the y
   * axis, so the x-axis angle is its complement. */
  if (ay <= ax)
    theta = base;
  else
    theta = 16384 - base;

  /* Reflect the first-quadrant angle into the quadrant the signs name. */
  if (x >= 0 && y >= 0)
    ang = theta;
  else if (x < 0 && y >= 0)
    ang = 32768 - theta;
  else if (x < 0)
    ang = 32768 + theta;
  else
    ang = 65536 - theta;

  /* Mask rather than assume: theta == 0 with y < 0 produces exactly LK_TURN,
   * and the contract is the half-open turn [0, 65536). */
  return (int32_t)((uint32_t)ang & (uint32_t)(LK_TURN - 1));
}

static int32_t lerp_channel(int32_t a, int32_t b, int32_t t_q16) {
  /* 0..255 in, 0..255 out: t is clamped by lk_lerp_q16 and the endpoints are
   * a and b, so both the sum and the result stay inside a byte. */
  return lk_lerp_q16(a, b, t_q16);
}

lk_rgba lk_lerp_color(lk_rgba a, lk_rgba b, int32_t t_q16) {
  lk_rgba out;
  out.r = (uint8_t)lerp_channel(a.r, b.r, t_q16);
  out.g = (uint8_t)lerp_channel(a.g, b.g, t_q16);
  out.b = (uint8_t)lerp_channel(a.b, b.b, t_q16);
  out.a = (uint8_t)lerp_channel(a.a, b.a, t_q16);
  return out;
}

/* The lattice hash (leafos_math.h states it): multiply-xorshift-multiply, the
 * Murmur/xxHash finaliser shape. Multiplication is mod 2^32 by unsigned
 * arithmetic, so this is exactly reproducible on every target (no shifts of
 * signed values, no implementation-defined behaviour). */
static uint32_t noise_hash(uint32_t seed, int32_t cell) {
  uint32_t h = seed * 0x9E3779B1u + (uint32_t)cell * 0x85EBCA6Bu;
  h ^= h >> 15;
  h *= 0xC2B2AE35u;
  h ^= h >> 13;
  h *= 0x27D4EB2Fu;
  h ^= h >> 16;
  return h;
}

int32_t lk_noise_q16(uint32_t seed, int32_t index) {
  int32_t frac = index % LK_NOISE_SPAN;
  int32_t cell;
  int32_t v0;
  int32_t v1;
  int64_t t;
  int64_t u2;
  int64_t u3;
  int64_t s;

  if (frac < 0)
    frac += LK_NOISE_SPAN;
  /* index - frac is an exact multiple of the span, so this is FLOOR division
   * (not C's truncating /): negative indices land in the cell below zero, as
   * the lattice requires. */
  cell = (index - frac) / LK_NOISE_SPAN;

  v0 = (int32_t)(noise_hash(seed, cell) >> 16);
  v1 = (int32_t)(noise_hash(seed, cell + 1) >> 16);

  /* Position inside the cell, Q16 (0 .. 61440 for a span of 16). */
  t = (int64_t)frac * (65536 / LK_NOISE_SPAN);
  u2 = (t * t) >> 16;   /* u^2 */
  u3 = (u2 * t) >> 16;  /* u^3 */
  s = 3 * u2 - 2 * u3;  /* smoothstep(u) = 3u^2 - 2u^3, Q16 */

  return lk_lerp_q16(v0, v1, (int32_t)s);
}

/* The Q16.16 multiply, rounded half toward +infinity. It had SEVEN private
 * copies across draw.c, input.c, layers.c, radial.c, hsb.c and this file before
 * it had an owner; the rounding rule is the kind of thing that must be stated
 * once. */
int32_t lk_q16_mul(int32_t a, int32_t b) {
  return (int32_t)(((int64_t)a * (int64_t)b + 32768) >> 16);
}

/* Magnitude in int64, so negating INT32_MIN is arithmetic and not undefined.
 * The one out-of-range magnitude is saturated: a 2-billion-unit extent is not
 * a drawable box, and saturating is preferable to a wrapping negative width. */
static int32_t extent32(int32_t v) {
  int64_t m = (v < 0) ? -(int64_t)v : (int64_t)v;

  if (m > INT32_MAX)
    m = INT32_MAX;
  return (int32_t)m;
}

static int32_t span32(int32_t a, int32_t b) {
  int64_t d = (int64_t)b - (int64_t)a;

  if (d < 0)
    d = -d;
  if (d > INT32_MAX)
    d = INT32_MAX;
  return (int32_t)d;
}

static int32_t widen32(int64_t v) {
  if (v > INT32_MAX)
    return INT32_MAX;
  if (v < INT32_MIN)
    return INT32_MIN;
  return (int32_t)v;
}

/* Resolve the four p5 modes before a draw op is built. The extents are made
 * absolute here so a negative width cannot reach the wire as a negative u16;
 * CENTER's half-extent is integer division, i.e. truncation toward zero for
 * the only case that can be negative (an already-absolute w/2 never is). */
void lk_mode_adjust(int32_t a, int32_t b, int32_t c, int32_t d, uint8_t mode,
                    lk_mode_box *box) {
  int32_t w;
  int32_t h;

  if (mode == 0u) { /* CORNER */
    box->x = a;
    box->y = b;
    box->w = extent32(c);
    box->h = extent32(d);
    return;
  }
  if (mode == 1u) { /* CORNERS */
    box->x = (a < c) ? a : c;
    box->y = (b < d) ? b : d;
    box->w = span32(a, c);
    box->h = span32(b, d);
    return;
  }
  w = extent32(c);
  h = extent32(d);
  if (mode == 2u) { /* RADIUS */
    box->x = widen32((int64_t)a - w);
    box->y = widen32((int64_t)b - h);
    box->w = widen32((int64_t)w * 2);
    box->h = widen32((int64_t)h * 2);
    return;
  }
  box->x = widen32((int64_t)a - w / 2); /* CENTER, and the unknown-mode else */
  box->y = widen32((int64_t)b - h / 2);
  box->w = w;
  box->h = h;
}
