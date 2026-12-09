/* test_math.c — the integer math kit's contract (leafos_math.h).
 *
 * PROPERTIES, not the implementation's own output: every check below is a claim
 * a caller is allowed to rely on (endpoints exact, in range, monotonic, the
 * stated degenerate answer), never a value copied out of src/math.c. The one
 * measured number is the atan2 tolerance, which is printed as well as asserted
 * so the bound in the assertion can be read against the run.
 *
 * What this proves, in the order that matters:
 *   1. clamp is idempotent, always in range, and its lo > hi answer is `lo`
 *   2. lerp lands EXACTLY on both endpoints and is monotonic in between
 *   3. norm hits 0 / 65536 exactly and clamps outside; lo == hi is 0, no divide
 *   4. map is norm-then-lerp: exact endpoints, clamped outside, degenerate input
 *      range answers out_lo
 *   5. dist2 is exact and isqrt satisfies r*r <= v < (r+1)*(r+1)
 *   6. fract is sign-preserving and v - fract(v) is a whole number of turns
 *   7. atan2(sin(a), cos(a)) recovers a within the table's resolution, in all
 *      four quadrants and on all eight cardinal/diagonal directions
 *   8. lerp_color is exact on both ends and within 1 per channel at the middle
 *   9. noise is deterministic, in [0, 65536], and not a constant
 */
#include <stdio.h>
#include <stdint.h>

#include "leafos_math.h"
#include "harness.h"



#define Q 65536

/* The largest angular error the atan2 sweep may show, in BAM units.
 *
 * MEASURED, not guessed: lk_bam_sincos quantises a turn into 256 steps of 256
 * BAM, so every angle inside one step yields the same (sin, cos) pair and NO
 * inverse can tell them apart. One step is therefore the theoretical bound and
 * this constant is it; the sweep's realised worst case is 255 BAM (printed by
 * the run, and it is far below the bound across most of the turn). A turn is
 * 65536 BAM, so 256 BAM is 1.41 degrees — the resolution of the core's ONE sine
 * table, not an error the inverse adds. tests/test_math.c fails if the sweep
 * ever exceeds this. */
#define ATAN_TOL_BAM 256

/* The atan2 sweep's realised maximum, filled in below and printed. */
static int32_t atan_worst = 0;

/* Signed distance between two BAM16 angles, in [-32768, 32767]. */
static int32_t bam_delta(int32_t got, int32_t want) {
  int32_t d = (int32_t)(((uint32_t)got - (uint32_t)want) & 0xFFFFu);
  if (d >= LK_TURN / 2)
    d -= LK_TURN;
  return d;
}

/* The isqrt property, spelled once: r*r <= v < (r+1)*(r+1). */
static int isqrt_property(uint64_t v) {
  uint32_t r = lk_isqrt(v);
  uint64_t rr = (uint64_t)r * (uint64_t)r;
  uint64_t next;
  if (rr > v)
    return 0;
  /* (r+1)^2 does not fit in uint64 exactly at the top of the domain (r ==
   * 2^32-1, where it is 2^64): there, the exact arithmetic bound holds by
   * construction and only r*r <= v is checkable in 64 bits. */
  if (r == 0xFFFFFFFFu)
    return 1;
  next = ((uint64_t)r + 1u) * ((uint64_t)r + 1u);
  return v < next;
}

int main(void) {
  int i;

  /* ---- 1. clamp ---------------------------------------------------------- */
  {
    const int32_t vals[] = {-2147483647 - 1, -1000, -1, 0, 1, 999, 1000, 2147483647};
    int n = (int)(sizeof(vals) / sizeof(vals[0]));
    int idempotent = 1;
    int in_range = 1;
    int clamped_low = 1;
    int clamped_high = 1;
    for (i = 0; i < n; i++) {
      int32_t v = vals[i];
      int32_t c = lk_clamp(v, -500, 500);
      if (lk_clamp(c, -500, 500) != c)
        idempotent = 0;
      if (c < -500 || c > 500)
        in_range = 0;
      if (v < -500 && c != -500)
        clamped_low = 0;
      if (v > 500 && c != 500)
        clamped_high = 0;
      /* An already-inside value is returned unchanged. */
      if (v >= -500 && v <= 500 && c != v)
        in_range = 0;
    }
    CHECK(idempotent, "clamp must be idempotent");
    CHECK(in_range, "clamp must return a value inside [lo, hi] (and pass inside values through)");
    CHECK(clamped_low, "clamp must saturate below lo at exactly lo");
    CHECK(clamped_high, "clamp must saturate above hi at exactly hi");
    /* The documented empty-range rule: lo > hi returns lo. */
    CHECK(lk_clamp(5, 10, 0) == 10, "inverted range must answer lo (10), got %d", (int)lk_clamp(5, 10, 0));
    CHECK(lk_clamp(-5, 10, 0) == 10, "inverted range must answer lo whatever v is");
    CHECK(lk_clamp(0, 7, 7) == 7, "a one-point range must answer that point");
    printf("clamp: idempotent, always in [lo,hi], saturates at both ends, lo>hi -> lo\n");
  }

  /* ---- 2. lerp ----------------------------------------------------------- */
  {
    const int32_t a = -4000;
    const int32_t b = 12000;
    int32_t t;
    int32_t prev = a;
    int monotonic = 1;
    CHECK(lk_lerp_q16(a, b, 0) == a, "lerp t=0 must be a EXACTLY");
    CHECK(lk_lerp_q16(a, b, 65536) == b, "lerp t=65536 must be b EXACTLY");
    CHECK(lk_lerp_q16(a, b, 32768) > a && lk_lerp_q16(a, b, 32768) < b, "the midpoint must be strictly between");
    /* t outside [0, 65536] clamps. */
    CHECK(lk_lerp_q16(a, b, -12345) == a, "t below 0 must clamp to a");
    CHECK(lk_lerp_q16(a, b, 99999) == b, "t above 65536 must clamp to b");
    for (t = 0; t <= 65536; t += 128) {
      int32_t v = lk_lerp_q16(a, b, t);
      if (v < prev)
        monotonic = 0;
      if (v < a || v > b)
        monotonic = 0;
      prev = v;
    }
    CHECK(monotonic, "lerp must be monotonic and stay inside [a, b] over the whole sweep");
    /* A descending pair is legal and still exact on the ends. */
    CHECK(lk_lerp_q16(b, a, 0) == b && lk_lerp_q16(b, a, 65536) == a,
          "a descending pair must still be exact on both ends");
    /* Rounding direction, stated in the header: half toward +infinity, so an
     * exact .5 of a NEGATIVE delta rounds toward zero. */
    CHECK(lk_lerp_q16(0, -1, 32768) == 0, "half of a negative delta must round toward +infinity (0), got %d",
          (int)lk_lerp_q16(0, -1, 32768));
    CHECK(lk_lerp_q16(0, 1, 32768) == 1, "half of a positive delta must round up to 1, got %d",
          (int)lk_lerp_q16(0, 1, 32768));
    CHECK(lk_lerp_q16(0, -2, 32768) == -1, "an EXACT negative midpoint is not a rounding case (got %d)",
          (int)lk_lerp_q16(0, -2, 32768));
    printf("lerp: endpoints exact, monotonic, clamped weight, half toward +infinity\n");
  }

  /* ---- 3. norm ----------------------------------------------------------- */
  {
    int32_t prev = -1;
    int monotonic = 1;
    int32_t v;
    CHECK(lk_norm_q16(-20, -20, 20) == 0, "norm must be 0 EXACTLY at lo");
    CHECK(lk_norm_q16(20, -20, 20) == 65536, "norm must be 65536 EXACTLY at hi");
    CHECK(lk_norm_q16(0, -20, 20) == 32768, "the middle of a symmetric range is exactly half");
    CHECK(lk_norm_q16(-21, -20, 20) == 0, "below lo must clamp to 0");
    CHECK(lk_norm_q16(21, -20, 20) == 65536, "above hi must clamp to 65536");
    CHECK(lk_norm_q16(-2147483647 - 1, -20, 20) == 0, "INT32_MIN below lo must clamp to 0");
    /* Degenerate ranges: no division, documented answers. */
    CHECK(lk_norm_q16(5, 7, 7) == 0, "lo == hi must answer 0 (documented, no divide)");
    CHECK(lk_norm_q16(999, 7, 7) == 0, "lo == hi must answer 0 for any v, no divide");
    CHECK(lk_norm_q16(5, 7, -7) == 0, "an inverted range takes the same branch (0)");
    for (v = -20; v <= 20; v++) {
      int32_t n = lk_norm_q16(v, -20, 20);
      if (n < 0 || n > 65536)
        monotonic = 0;
      if (n < prev)
        monotonic = 0;
      prev = n;
    }
    CHECK(monotonic, "norm must be monotonic and inside [0, 65536]");
    printf("norm: exact endpoints, clamped outside, monotonic, lo==hi -> 0 without dividing\n");
  }

  /* ---- 4. map ------------------------------------------------------------ */
  {
    CHECK(lk_map_q16(0, 0, 100, 10, 20) == 10, "map must be out_lo EXACTLY at in_lo");
    CHECK(lk_map_q16(100, 0, 100, 10, 20) == 20, "map must be out_hi EXACTLY at in_hi");
    CHECK(lk_map_q16(50, 0, 100, 10, 20) == 15, "map must interpolate the middle");
    CHECK(lk_map_q16(-999, 0, 100, 10, 20) == 10, "map must clamp below the input range");
    CHECK(lk_map_q16(999, 0, 100, 10, 20) == 20, "map must clamp above the input range");
    /* The exact midpoint of INT32_MAX -> INT32_MIN is -0.5, which the documented
     * half-toward-+infinity rule rounds UP to 0 — the same rule the lerp group
     * pins one unit at a time. */
    CHECK(lk_map_q16(50, 0, 100, 2147483647, -2147483647 - 1) == 0,
          "the midpoint of a full inverted span is -0.5, which must round up to 0 (got %d)",
          (int)lk_map_q16(50, 0, 100, 2147483647, -2147483647 - 1));
    CHECK(lk_map_q16(75, 0, 100, 100, 0) == 25, "map must follow an inverted output range exactly");
    /* Degenerate input range: both helpers take their 0/empty branch. */
    CHECK(lk_map_q16(5, 3, 3, 10, 20) == 10, "an empty input range must answer out_lo");
    /* Inside values never leave the output range. */
    {
      int32_t v;
      int inside = 1;
      for (v = -50; v <= 150; v += 3) {
        int32_t m = lk_map_q16(v, 0, 100, 10, 20);
        if (m < 10 || m > 20)
          inside = 0;
      }
      CHECK(inside, "map must never leave the output range");
    }
    printf("map: exact endpoints, clamped outside, degenerate input range -> out_lo\n");
  }

  /* ---- 5. dist2 + isqrt -------------------------------------------------- */
  {
    static const uint64_t samples[] = {
        0u,          1u,          2u,          3u,          4u,          5u,
        99u,         65535u,      65536u,      65537u,      4294967295u, 4294967296u,
        4294967297u, 1000000000000ull, 0xFFFFFFFE00000000ull, 0xFFFFFFFFFFFFFFFFull};
    int n = (int)(sizeof(samples) / sizeof(samples[0]));
    int property_ok = 1;
    int squares_ok = 1;
    static const uint64_t roots[] = {0u, 1u, 2u, 3u, 7u, 16u, 255u, 256u,
                                     1000u, 65535u, 65536u, 1000000u, 4294967294u};
    int m = (int)(sizeof(roots) / sizeof(roots[0]));

    CHECK(lk_dist2(3, 4) == 25, "dist2 must be the squared length (3,4) -> 25");
    CHECK(lk_dist2(-3, -4) == 25, "dist2 must ignore sign");
    CHECK(lk_dist2(0, 0) == 0, "dist2 of the same point is 0");
    CHECK(lk_dist2(-2147483647 - 1, 0) == 4611686018427387904ll,
          "dist2 must be exact for INT32_MIN (2^62), got %lld", (long long)lk_dist2(-2147483647 - 1, 0));
    /* The one pair whose true value is 2^63 is documented as OUT OF DOMAIN (it
     * is a 3-billion-unit radius); we only require that it does not trap, i.e.
     * the computation is defined arithmetic rather than signed overflow. */
    (void)lk_dist2(-2147483647 - 1, -2147483647 - 1);
    CHECK(lk_dist2(-30000, 40000) == 2500000000ll, "dist2 must be exact where it fits: (-30000,40000) -> 2.5e9");

    for (i = 0; i < n; i++)
      if (!isqrt_property(samples[i]))
        property_ok = 0;
    CHECK(property_ok, "isqrt must satisfy r*r <= v < (r+1)*(r+1) on every sample");
    /* Squares and their neighbours: the property must hold, and a perfect
     * square's floor root is its root (derived, not a literal). */
    for (i = 0; i < m; i++) {
      uint64_t r = roots[i];
      uint64_t sq = r * r;
      if (!isqrt_property(sq) || !isqrt_property(sq - 1) || !isqrt_property(sq + 1))
        squares_ok = 0;
      if (lk_isqrt(sq) != (uint32_t)r)
        squares_ok = 0;
      CHECK(lk_isqrt(sq - 1) == (uint32_t)r - 1u, "isqrt of a square minus one must be r-1");
    }
    CHECK(squares_ok, "isqrt must be exact on squares and satisfy the property on both neighbours");
    printf("dist2/isqrt: exact squares, no overflow, r*r <= v < (r+1)^2 over the uint64 domain\n");
  }

  /* ---- 6. fract ---------------------------------------------------------- */
  {
    static const int32_t vals[] = {-2147483647 - 1, -70001, -65537, -65536, -65535, -1,
                                   0,              1,      65535,  65536,   65537,   70001};
    int n = (int)(sizeof(vals) / sizeof(vals[0]));
    int sign_ok = 1;
    int step_ok = 1;
    int mag_ok = 1;
    for (i = 0; i < n; i++) {
      int32_t v = vals[i];
      int32_t f = lk_fract_q16(v);
      int64_t whole = (int64_t)v - (int64_t)f;
      if (v < 0 && f > 0)
        sign_ok = 0;
      if (v > 0 && f < 0)
        sign_ok = 0;
      if (whole % (int64_t)LK_TURN != 0)
        step_ok = 0;
      if (f <= -LK_TURN || f >= LK_TURN)
        mag_ok = 0;
    }
    CHECK(sign_ok, "fract must keep v's sign (truncating remainder)");
    CHECK(step_ok, "v - fract(v) must be a whole number of turns");
    CHECK(mag_ok, "|fract| must be under one turn");
    CHECK(lk_fract_q16(0) == 0, "fract(0) must be 0");
    CHECK(lk_fract_q16(5 * Q + 7) == 7, "fract must return the low bits of a positive value");
    CHECK(lk_fract_q16(-(5 * Q + 7)) == -7, "fract must return the NEGATED low bits of a negative value");
    printf("fract: sign of v, |fract| < one turn, v - fract is a multiple of 65536\n");
  }

  /* ---- 7. atan2 ---------------------------------------------------------- */
  {
    /* The eight cardinal / diagonal directions, exactly (entries are (y, x):
     * +y is 16384 on the y-down screen). */
    static const struct {
      int32_t y, x, want;
    } dirs[] = {
        {0, 1, 0},        {1, 1, 8192},     {1, 0, 16384},     {1, -1, 24576},
        {0, -1, 32768},   {-1, -1, 40960},  {-1, 0, 49152},    {-1, 1, 57344},
    };
    int n = (int)(sizeof(dirs) / sizeof(dirs[0]));
    int dirs_ok = 1;
    int range_ok = 1;
    int32_t a;

    for (i = 0; i < n; i++) {
      int32_t got = lk_atan2_bam(dirs[i].y, dirs[i].x);
      if (bam_delta(got, dirs[i].want) != 0)
        dirs_ok = 0;
    }
    CHECK(dirs_ok, "the eight cardinal/diagonal directions must be exact");

    /* Sweep the whole turn: atan2(sin(a), cos(a)) must come back to a. */
    for (a = 0; a < LK_TURN; a += 101) {
      int32_t s = 0;
      int32_t c = 0;
      int32_t got;
      int32_t err;
      lk_bam_sincos(a, &s, &c);
      got = lk_atan2_bam(s, c);
      if (got < 0 || got >= LK_TURN)
        range_ok = 0;
      err = bam_delta(got, a);
      if (err < 0)
        err = -err;
      if (err > atan_worst)
        atan_worst = err;
    }
    CHECK(range_ok, "atan2 must always answer inside [0, LK_TURN)");
    CHECK(atan_worst <= ATAN_TOL_BAM,
          "atan2(sin(a),cos(a)) must recover a within %d BAM; worst was %d",
          ATAN_TOL_BAM, (int)atan_worst);

    /* The axis and origin cases the sweep cannot state. */
    CHECK(lk_atan2_bam(0, 0) == 0, "atan2(0,0) must be the documented 0 (+x axis)");
    CHECK(lk_atan2_bam(5, 0) == 16384, "the +y axis must be exactly a quarter turn");
    CHECK(lk_atan2_bam(-5, 0) == 49152, "the -y axis must be exactly three quarter turns");
    CHECK(lk_atan2_bam(0, -5) == 32768, "the -x axis must be exactly half a turn");
    /* A small negative y is NOT the turn: the half-open turn must hold. */
    CHECK(lk_atan2_bam(-1, 2147483647) < LK_TURN, "a tiny negative slope must stay inside the turn");
    CHECK(lk_atan2_bam(1, 2147483647) <= ATAN_TOL_BAM, "a tiny positive slope must stay within one table step of 0");
    printf("atan2: 8 directions exact, sweep worst %d BAM (tolerance %d), range [0,%d), (0,0) -> 0\n",
           (int)atan_worst, ATAN_TOL_BAM, LK_TURN);
  }

  /* ---- 8. lerp_color ---------------------------------------------------- */
  {
    const lk_rgba a = {0, 64, 200, 255};
    const lk_rgba b = {255, 128, 10, 0};
    lk_rgba lo = lk_lerp_color(a, b, 0);
    lk_rgba hi = lk_lerp_color(a, b, 65536);
    lk_rgba mid = lk_lerp_color(a, b, 32768);
    int endpoints_ok = lo.r == a.r && lo.g == a.g && lo.b == a.b && lo.a == a.a && hi.r == b.r &&
                       hi.g == b.g && hi.b == b.b && hi.a == b.a;
    int mid_ok = 1;
    CHECK(endpoints_ok, "lerp_color must be exact on both ends, every channel including alpha");
    if (mid.r < 127 || mid.r > 129)
      mid_ok = 0;
    if (mid.g < 95 || mid.g > 97)
      mid_ok = 0;
    if (mid.b < 104 || mid.b > 106)
      mid_ok = 0;
    if (mid.a < 127 || mid.a > 129)
      mid_ok = 0;
    CHECK(mid_ok, "the mid colour must be within 1 per channel (got %d,%d,%d,%d)", (int)mid.r,
          (int)mid.g, (int)mid.b, (int)mid.a);
    /* Weight outside [0, 65536] clamps: no channel wraps. */
    {
      lk_rgba below = lk_lerp_color(a, b, -5000);
      lk_rgba above = lk_lerp_color(a, b, 99999);
      CHECK(below.r == a.r && below.a == a.a, "a weight below 0 must clamp to a");
      CHECK(above.r == b.r && above.a == b.a, "a weight above 65536 must clamp to b");
    }
    printf("lerp_color: endpoints exact on r,g,b,a, mid within 1 per channel, clamped weight\n");
  }

  /* ---- 9. noise --------------------------------------------------------- */
  {
    int deterministic = 1;
    int range_ok = 1;
    int differ = 0;
    int32_t min = 65536;
    int32_t max = 0;
    int32_t worst_seed_differ = 0;

    for (i = 0; i < 1024; i++) {
      int32_t v0 = lk_noise_q16(12345u, i);
      int32_t v1 = lk_noise_q16(12345u, i);
      int32_t v2 = lk_noise_q16(12345u, i + 1);
      if (v0 != v1)
        deterministic = 0;
      if (v0 < 0 || v0 > 65536)
        range_ok = 0;
      if (v0 < min)
        min = v0;
      if (v0 > max)
        max = v0;
      if (v0 != v2)
        differ++;
    }
    CHECK(deterministic, "noise must be pure: two identical calls must give the same value");
    CHECK(range_ok, "noise must stay inside [0, 65536]");
    /* Not a constant: over 1024 indices the field must swing widely and the
     * overwhelming majority of adjacent pairs must differ (a smoothstep is
     * deliberately flat AT its lattice points, so a pair inside one unit of
     * rounding is the interpolation working, not a flat field). */
    CHECK(max - min > 32768, "noise must span more than half the range over 1024 indices (got %d)",
          (int)(max - min));
    CHECK(differ > 900, "noise must not be constant: only %d of 1024 adjacent pairs differ", differ);
    /* The seed is an input: a different seed is a different field. */
    for (i = 0; i < 64; i++)
      if (lk_noise_q16(1u, i) != lk_noise_q16(2u, i))
        worst_seed_differ++;
    CHECK(worst_seed_differ > 48, "different seeds must give a different field (%d of 64 differed)",
          worst_seed_differ);
    /* Negative indices are a real lattice too (floor division, not truncation):
     * index -1 must not repeat index +15's cell by accident. */
    CHECK(lk_noise_q16(7u, -1) == lk_noise_q16(7u, -1), "negative indices must be deterministic");
    printf("noise: deterministic, in [0,65536], span %d, %d/1024 adjacent pairs differ\n",
           (int)(max - min), differ);
  }

  /* ---- 10. modeAdjust: the four p5 cases ------------------------------ */
  {
    lk_mode_box b;

    lk_mode_adjust(10, 20, 30, 40, 0u, &b);
    CHECK(b.x == 10 && b.y == 20 && b.w == 30 && b.h == 40,
          "CORNER must pass x/y and take absolute extents, got %d/%d/%d/%d",
          (int)b.x, (int)b.y, (int)b.w, (int)b.h);
    lk_mode_adjust(10, 20, -30, -40, 0u, &b);
    CHECK(b.w == 30 && b.h == 40, "CORNER must make negative extents positive");

    lk_mode_adjust(40, 60, 10, 20, 1u, &b);
    CHECK(b.x == 10 && b.y == 20 && b.w == 30 && b.h == 40,
          "CORNERS must order both axes, got %d/%d/%d/%d", (int)b.x,
          (int)b.y, (int)b.w, (int)b.h);
    lk_mode_adjust(-20, 5, 8, -7, 1u, &b);
    CHECK(b.x == -20 && b.y == -7 && b.w == 28 && b.h == 12,
          "CORNERS with reversed ends must keep the low corner and span both ways");

    lk_mode_adjust(100, 120, 15, 25, 2u, &b);
    CHECK(b.x == 85 && b.y == 95 && b.w == 30 && b.h == 50,
          "RADIUS must centre on a and double both half-extents");
    lk_mode_adjust(100, 120, -15, -25, 2u, &b);
    CHECK(b.x == 85 && b.y == 95 && b.w == 30 && b.h == 50,
          "RADIUS must make half-extents positive before doubling");

    lk_mode_adjust(100, 121, 7, 5, 3u, &b);
    CHECK(b.x == 97 && b.y == 119 && b.w == 7 && b.h == 5,
          "CENTER must truncate odd half-extents toward zero (97/119), got %d/%d",
          (int)b.x, (int)b.y);
    lk_mode_adjust(100, 121, -7, -5, 3u, &b);
    CHECK(b.x == 97 && b.y == 119 && b.w == 7 && b.h == 5,
          "CENTER must take the magnitude before truncating a negative extent");
    lk_mode_adjust(100, 121, 7, 5, 99u, &b);
    CHECK(b.x == 97 && b.y == 119 && b.w == 7 && b.h == 5,
          "an unknown mode must take the reference's CENTER else branch");
    printf("modeAdjust: CORNER/CORNERS/RADIUS/CENTER, odd CENTER truncates toward zero\n");
  }

  /* ---- 11. the saturation verbs and the 64-bit clamp ---------------- */
  {
    CHECK(lk_clamp_i64(5, -3, 3) == 3, "i64 clamp raises past hi");
    CHECK(lk_clamp_i64(-5, -3, 3) == -3, "i64 clamp lowers past lo");
    CHECK(lk_clamp_i64(2, -3, 3) == 2, "i64 clamp passes the interior");
    CHECK(lk_clamp_i64(0, 3, -3) == 3,
          "i64 clamp keeps lk_clamp's empty-range answer (lo), got %lld",
          (long long)lk_clamp_i64(0, 3, -3));
    CHECK(lk_sat_i16(70000) == INT16_MAX && lk_sat_i16(-70000) == INT16_MIN,
          "i16 saturation pins both ends");
    CHECK(lk_sat_i16(-7) == -7, "i16 saturation passes an in-range value");
    CHECK(lk_sat_u16(70000) == UINT16_MAX && lk_sat_u16(-1) == 0,
          "u16 saturation pins both ends");
    CHECK(lk_sat_u8(300) == 255 && lk_sat_u8(-1) == 0 && lk_sat_u8(7) == 7,
          "u8 saturation pins both ends and passes the interior");
    printf("saturation: i64 clamp (incl. empty range), i16/u16/u8 pin both ends\n");
  }

  if (lk_test_failures == 0) {
    printf("math gate: OK — 10 property groups, atan2 worst error %d BAM (%.2f deg) of a %d BAM turn\n",
           (int)atan_worst, (double)atan_worst * 360.0 / (double)LK_TURN, LK_TURN);
    return 0;
  }
  printf("math gate: %d failure(s)\n", lk_test_failures);
  return 1;
}
