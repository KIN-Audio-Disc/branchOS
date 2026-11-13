/* test_vec2.c — the Q16.16 2-D vector kit (leafos_vec2.h).
 *
 * PROPERTIES, not this implementation's output: every assertion is a claim a
 * caller is allowed to rely on, and every measured number (the length bound,
 * the heading/rotate worst error, the angle-between worst error) is PRINTED as
 * well as asserted so the bound in the assertion can be read against the run
 * instead of being restated as a constant.
 *
 * What this proves, in the order that matters:
 *   1. add / sub / scale / dot round-trip EXACTLY: (a+b)-b == a (also AT THE
 *      int32 EDGES, where the intermediate wraps), scale(v, 1.0) == v bit for
 *      bit, dot is symmetric, dot(v,v) == mag2 / 65536, and an int32 result
 *      outside int32 WRAPS through unsigned (defined) instead of overflowing
 *      (UB) — the header's range rule, checked rather than described
 *   2. mag satisfies mag*mag == dot(v,v) inside a DERIVED tolerance (see below),
 *      and mag is the FLOOR of the true length (m*m <= mag2 < (m+1)^2)
 *   3. heading/rotate round-trip: heading(rotate(v, a)) == heading(v) + a within
 *      a bound the run MEASURES, not one borrowed from the 255-BAM table
 *      constant (the rotation is compared against the table's own effective
 *      angle, so the 256-BAM quantisation is not silently counted as error)
 *   4. limit / setMag / normalize hold their length to within 2 Q16 units and
 *      never invent a direction for the zero vector
 *   5. lerp is exact at both ends, clamps its weight, and its middle is the
 *      arithmetic midpoint
 *   6. reflect flips the component along the unit normal, keeps the length, and
 *      is its own inverse
 *   7. angle_between is symmetric, in [0, half a turn], 0 for one direction and
 *      exactly half a turn for opposite ones
 *   8. dist is mag of the difference (one implementation, not two)
 *
 * WHY THE mag*mag TOLERANCE IS 2*|v| + 2 Q16 UNITS, DERIVED. lk_isqrt FLOORS,
 * so with m = floor(sqrt(mag2)) we have (m+1)^2 > mag2, i.e.
 * m*m - mag2 lies in (-2m-1, 0]. Divided by 65536 that is an error of at
 * most (2m+1)/65536 in the Q16.16 squared length, i.e. 2*|v| units for a vector
 * |v| pixels long — plus one unit for each of the three lk_q16_mul roundings
 * involved (two in dot(v,v), one in mag*mag). So the bound is 2*(mag>>16) + 2
 * and it is DERIVED from isqrt's floor, not measured and then rounded up. Note
 * what it means: the error is an ABSOLUTE 2 units per pixel of length, so it is
 * a relative error of 2/|v| — the tolerance in the assertion tightens as the
 * vector grows, which is the opposite of a fudge factor.
 *
 * WHY THE SWEEPS ARE BOUNDED (120 px per component, 170 px diagonal). dot is an
 * int32 Q16.16 sum, exact only while |a|*|b| <= 2^47 — two 181 px vectors, the
 * header's domain. A sweep past that compares WRAPPED values, and a wrapped
 * dot(v,v) can equal a wrapped mag*mag for the wrong reason: the check would
 * pass without testing anything. So the value claims live inside the domain, and
 * the domain's edge is tested separately (the explicit wrap check in group 1).
 * This file is also built under UBSan/ASan: every arithmetic expression here goes
 * through the same wrap rule the kit uses, because a signed add that leaves
 * int32 is UB in the TEST too.
 */
#include <stdint.h>
#include <stdio.h>

#include "leafos_vec2.h"

static int failures = 0;

#define CHECK(cond, ...)                                                                           \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      failures++;                                                                                  \
      printf("CHECK FAILED: ");                                                                    \
      printf(__VA_ARGS__);                                                                         \
      printf("\n");                                                                                \
    }                                                                                              \
  } while (0)

#define Q 65536
#define PX(n) ((int32_t)((n) * Q))

/* A deterministic LCG: the sweep must be the same on every run and every host
 * (no clock, no rand()), because a tolerance that only holds on one machine's
 * random sequence is not a tolerance. */
static uint32_t lcg_state = 0x12345678u;

static uint32_t lcg_next(void) {
  lcg_state = lcg_state * 1664525u + 1013904223u;
  return lcg_state;
}

/* A Q16.16 component in [-span_px, span_px] pixels. */
static int32_t lcg_q16(int32_t span_px) {
  int32_t r = (int32_t)(lcg_next() & 0xFFFFu); /* [0, 65535] */
  return (int32_t)(((int64_t)(r - 32768) * (int64_t)span_px * 2));
}

/* int32 addition through unsigned words — the kit's documented wrap rule
 * (leafos_vec2.h, "THE RANGE RULE"). The test needs it too: a signed `p + q`
 * that leaves int32 is UB, and this file is held to the same sanitizer as the
 * source it checks. */
static int32_t wrap_add32(int32_t a, int32_t b) {
  return (int32_t)((uint32_t)a + (uint32_t)b);
}

/* Signed distance between two BAM16 angles, in [-32768, 32767] (the same helper
 * tests/test_math.c uses: comparing unwrapped angles calls 65530 and 6 far
 * apart when they are 12 units apart). */
static int32_t bam_delta(int32_t got, int32_t want) {
  int32_t d = (int32_t)(((uint32_t)got - (uint32_t)want) & (uint32_t)(LK_TURN - 1));
  if (d >= LK_TURN / 2)
    d -= LK_TURN;
  return d;
}

static int32_t abs32(int32_t v) { return v < 0 ? -v : v; }

/* The mag*mag == dot(v,v) tolerance, derived in the header comment:
 * 2*|v| (isqrt's floor, doubled through the square) + 2 (three roundings). */
static int32_t mag_dot_tol(int32_t mag) { return (int32_t)((2 * (int64_t)mag) / Q) + 2; }

/* The exact floor property of a length: m*m <= mag2 < (m+1)*(m+1). The
 * components are Q16.16, so mag2 is Q32 and the root is already Q16.16. */
static int mag_is_floor(int32_t m, int64_t mag2) {
  int64_t r = (int64_t)m;
  return r * r <= mag2 && mag2 < (r + 1) * (r + 1);
}

/* A fixed fixture set: the four axes, the four diagonals, two Pythagorean
 * triples (exact lengths, so an error there is a real error), and a couple of
 * screen-scale vectors. The LCG sweep covers the rest. */
static const int32_t fixture_px[][2] = {
    {1, 0},   {0, 1},   {-1, 0},  {0, -1},  {1, 1},   {-1, 1},  {3, 4},   {-3, 4},
    {6, 8},   {-8, 6},  {5, 12},  {12, -5}, {0, 0},   {40, 0},  {0, -40}, {120, 120},
};

int main(void) {
  int i;

  /* ---- 1. add / sub / scale / dot round-trips --------------------------- */
  {
    int rt_ok = 1;
    int comm_ok = 1;
    int scale_ok = 1;
    int dot_sym_ok = 1;
    int dot_lin_ok = 1;
    int dot_mag2_ok = 1;
    int wrap_ok = 1;
    int32_t worst_linear = 0;

    /* THE SWEEP'S SPAN IS BOUNDED BY DOT'S CEILING, deliberately. dot is an int32
     * Q16.16 sum, exact only while |a|*|b| <= 2^47 (two 181 px vectors, the
     * header's domain); a sweep past that would compare WRAPPED values and could
     * "pass" on garbage. 120 px per component keeps the longest diagonal at 170
     * px, inside the ceiling, so every assertion below is about the true dot. The
     * out-of-domain behaviour is not left untested: it is a separate, explicit
     * check further down (the wrap rule). */
    for (i = 0; i < 64; i++) {
      lk_vec2 a;
      lk_vec2 b;
      lk_vec2 c;
      lk_vec2 la;
      lk_vec2 lb;
      lk_vec2 lc;
      lk_vec2 r;
      int64_t m2;

      a.x = lcg_q16(120);
      a.y = lcg_q16(120);
      b.x = lcg_q16(120);
      b.y = lcg_q16(120);
      c.x = lcg_q16(120);
      c.y = lcg_q16(120);
      /* Small stand-ins for the linearity check: dot(a, b+c) needs |b+c| too, and
       * 170 px + 170 px would leave the domain. 40 px per component keeps
       * |a|*|b+c| at 6400 px^2, a factor of 200 inside the ceiling. */
      la.x = lcg_q16(40);
      la.y = lcg_q16(40);
      lb.x = lcg_q16(40);
      lb.y = lcg_q16(40);
      lc.x = lcg_q16(40);
      lc.y = lcg_q16(40);

      /* (a + b) - b == a, exactly: integer addition has no rounding to lose. */
      r = lk_vec2_sub(lk_vec2_add(a, b), b);
      if (r.x != a.x || r.y != a.y)
        rt_ok = 0;

      /* a + b == b + a */
      r = lk_vec2_add(a, b);
      if (r.x != lk_vec2_add(b, a).x || r.y != lk_vec2_add(b, a).y)
        comm_ok = 0;

      /* scale by one is the identity, bit for bit; scale by zero is zero. */
      r = lk_vec2_scale(a, Q);
      if (r.x != a.x || r.y != a.y)
        scale_ok = 0;
      r = lk_vec2_scale(a, 0);
      if (r.x != 0 || r.y != 0)
        scale_ok = 0;

      /* dot is symmetric, and linear in its first argument up to the two
       * lk_q16_mul roundings that the split into two products costs. */
      if (lk_vec2_dot(a, b) != lk_vec2_dot(b, a))
        dot_sym_ok = 0;
      {
        int32_t lhs = lk_vec2_dot(la, lk_vec2_add(lb, lc));
        int32_t rhs = wrap_add32(lk_vec2_dot(la, lb), lk_vec2_dot(la, lc));
        int32_t err = abs32(lhs - rhs);
        if (err > worst_linear)
          worst_linear = err;
        if (err > 2)
          dot_lin_ok = 0;
      }

      /* dot(v,v) is mag2 / 65536 within one unit — the same quantity, in the
       * two scales the header names. */
      m2 = lk_vec2_mag2(a);
      if (abs32(lk_vec2_dot(a, a) - (int32_t)(m2 / Q)) > 1)
        dot_mag2_ok = 0;
    }
    CHECK(rt_ok, "(a+b)-b must return a exactly");
    CHECK(comm_ok, "a+b must equal b+a exactly");
    CHECK(scale_ok, "scale(v, 1.0) must return v bit for bit and scale(v, 0) the zero vector");
    CHECK(dot_sym_ok, "dot(a,b) must equal dot(b,a) bit for bit");
    CHECK(dot_lin_ok, "dot must be linear: dot(a,b+c) == dot(a,b)+dot(a,c) within 2 (worst %d)",
          (int)worst_linear);
    CHECK(dot_mag2_ok, "dot(v,v) must equal mag2/65536 within 1 Q16 unit");
    CHECK(lk_vec2_dot((lk_vec2){Q, 0}, (lk_vec2){0, Q}) == 0, "axis vectors must be orthogonal: "
                                                              "dot((1,0),(0,1)) == 0");

    /* THE WRAP RULE, tested rather than asserted in prose (see the header: an
     * int32 result outside int32 WRAPS through unsigned arithmetic, it is never
     * signed overflow — which would be UB and which UBSan fails).
     *
     * (1) the group law survives the wrap: (a+b)-b == a at the int32 EDGES, where
     *     every intermediate wraps. */
    {
      lk_vec2 hi = {INT32_MAX, INT32_MIN};
      lk_vec2 one = {1, -1};
      lk_vec2 back = lk_vec2_sub(lk_vec2_add(hi, one), one);
      if (back.x != hi.x || back.y != hi.y)
        wrap_ok = 0;
    }
    /* (2) dot past its ceiling returns the exact sum MODULO 2^32, and is
     *     observably wrapped (two squares of 150 px sum to 2.95e9 > INT32_MAX, so
     *     the answer is negative — impossible for a true sum of squares). */
    {
      lk_vec2 big = {PX(150), PX(150)};
      int32_t p = lk_q16_mul(big.x, big.x);
      int32_t want = wrap_add32(p, p);
      int32_t got = lk_vec2_dot(big, big);
      if (got != want)
        wrap_ok = 0;
      if (got >= 0)
        wrap_ok = 0;
      if (lk_vec2_mag2(big) < 0)
        wrap_ok = 0; /* mag2 is int64: the SAME quantity, exact, positive */
    }
    CHECK(wrap_ok, "int32 results must WRAP through unsigned (defined), not overflow (UB): the "
                   "group law holds at the int32 edges and an out-of-domain dot is the exact sum "
                   "mod 2^32 while mag2 stays exact and positive");
    printf("arith: add/sub/scale exact, dot symmetric, linear (worst %d), dot(v,v) == mag2>>16, "
           "defined wrap at the int32 edges\n",
           (int)worst_linear);
  }

  /* ---- 2. mag: the isqrt floor and mag*mag == dot(v,v) ------------------ */
  {
    int floor_ok = 1;
    int mag_dot_ok = 1;
    int32_t worst_mag_dot = 0;
    int32_t worst_mag_abs = 0;
    int32_t worst_tol = 0;
    int32_t worst_mag = 0;

    for (i = 0; i < 64; i++) {
      lk_vec2 v;
      int32_t m;
      int64_t m2;
      int32_t err;
      int32_t tol;

      /* 120 px keeps the longest diagonal at 170 px: inside dot's 181 px ceiling,
       * so mag*mag and dot(v,v) are compared as TRUE values rather than as two
       * identically wrapped ones (a 150 px sweep reaches 212 px and would have
       * compared wrapped garbage that happened to wrap the same way). */
      v.x = lcg_q16(120);
      v.y = lcg_q16(120);
      m2 = lk_vec2_mag2(v);
      m = lk_vec2_mag(v);
      if (!mag_is_floor(m, m2))
        floor_ok = 0;

      err = abs32(lk_q16_mul(m, m) - lk_vec2_dot(v, v));
      tol = mag_dot_tol(m);
      if (err > worst_mag_dot) {
        worst_mag_dot = err;
        worst_mag_abs = m;
        worst_tol = tol;
      }
      if (err > tol)
        mag_dot_ok = 0;
      if (m > worst_mag)
        worst_mag = m;
    }

    /* The fixtures too: exact lengths must come out exact, and the zero vector
     * must be a zero length (not a 1-unit root artefact). */
    for (i = 0; i < (int)(sizeof(fixture_px) / sizeof(fixture_px[0])); i++) {
      lk_vec2 v;
      int32_t m;
      v.x = PX(fixture_px[i][0]);
      v.y = PX(fixture_px[i][1]);
      m = lk_vec2_mag(v);
      if (!mag_is_floor(m, lk_vec2_mag2(v)))
        floor_ok = 0;
      if (m > 0 && abs32(lk_q16_mul(m, m) - lk_vec2_dot(v, v)) > mag_dot_tol(m))
        mag_dot_ok = 0;
    }
    CHECK(lk_vec2_mag((lk_vec2){0, 0}) == 0, "the zero vector must have length 0");
    CHECK(lk_vec2_mag((lk_vec2){PX(3), PX(4)}) == PX(5), "(3,4) must be exactly 5 px long");
    CHECK(lk_vec2_mag((lk_vec2){PX(5), PX(12)}) == PX(13), "(5,12) must be exactly 13 px long");
    CHECK(lk_vec2_mag((lk_vec2){0, PX(7)}) == PX(7), "a pure axis vector must be its own length");
    CHECK(floor_ok, "mag must be the FLOOR: m*m <= mag2 < (m+1)^2 on every sample");
    CHECK(mag_dot_ok,
          "mag*mag must equal dot(v,v) within 2*|v|+2 Q16 units (worst %d at |v|=%d, tol %d)",
          (int)worst_mag_dot, (int)(worst_mag_abs / Q), (int)worst_tol);
    printf("mag: floor exact over 64 samples + 16 fixtures, mag*mag == dot within %d units "
           "(tol %d at |v|=%d px, longest %d px)\n",
           (int)worst_mag_dot, (int)worst_tol, (int)(worst_mag_abs / Q), (int)(worst_mag / Q));
  }

  /* ---- 3. heading / rotate --------------------------------------------- */
  {
    /* The sweep's realised worst, filled in below. */
    int32_t worst_vs_effective = 0;
    int32_t worst_vs_requested = 0;
    int round_trip_ok = 1;
    int requested_ok = 1;
    int cardinal_ok = 1;
    int heading_ok = 1;
    int len_ok = 1;
    int32_t worst_len_err = 0;
    static const int32_t angles[] = {0,     1,     255,   256,   4096,  8192,  16384,
                                     24576, 30000, 32768, 49152, 65280, 65535};
    int ai;

    /* The eight cardinals/diagonals, exact by lk_atan2_bam's contract. */
    static const int32_t dirs[][2] = {
        {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1},
    };
    for (i = 0; i < 8; i++)
      if (lk_vec2_heading((lk_vec2){dirs[i][0], dirs[i][1]}) != (int32_t)(i * 8192))
        cardinal_ok = 0;
    CHECK(cardinal_ok, "heading must be exact on the eight cardinals/diagonals (8192 BAM apart)");
    CHECK(lk_vec2_heading((lk_vec2){0, 0}) == 0, "heading(0,0) must be the documented 0 (+x)");
    /* Magnitude is not an input: the direction of a scaled vector is the same
     * direction. (Scale is a positive Q16 multiply, so this is the same claim
     * as "heading ignores length".) */
    for (i = 0; i < (int)(sizeof(fixture_px) / sizeof(fixture_px[0])); i++) {
      lk_vec2 v;
      lk_vec2 s;
      v.x = PX(fixture_px[i][0]);
      v.y = PX(fixture_px[i][1]);
      if (v.x == 0 && v.y == 0)
        continue;
      s = lk_vec2_scale(v, 3 * Q);
      if (abs32(bam_delta(lk_vec2_heading(s), lk_vec2_heading(v))) > 1)
        heading_ok = 0;
    }
    CHECK(heading_ok, "heading must ignore magnitude: heading(scale(v,k)) == heading(v) within 1 BAM");

    for (i = 0; i < (int)(sizeof(fixture_px) / sizeof(fixture_px[0])); i++) {
      lk_vec2 v;
      v.x = PX(fixture_px[i][0]);
      v.y = PX(fixture_px[i][1]);
      if (v.x == 0 && v.y == 0)
        continue;
      for (ai = 0; ai < (int)(sizeof(angles) / sizeof(angles[0])); ai++) {
        int32_t ang = angles[ai];
        /* lk_bam_sincos indexes the turn in steps of 256 (ang >> 8), so the
         * angle it actually rotates by is the step's own start — arithmetic
         * shift, i.e. floor, which for -1 is -256. Comparing against THAT is
         * what keeps this test a measurement of the round trip rather than a
         * restatement of the table's quantisation. */
        int32_t eff = (int32_t)(((uint32_t)ang >> 8) << 8);
        lk_vec2 rot = lk_vec2_rotate(v, ang);
        int32_t want = (int32_t)(((uint32_t)lk_vec2_heading(v) + (uint32_t)eff) &
                                 (uint32_t)(LK_TURN - 1));
        int32_t d_eff = abs32(bam_delta(lk_vec2_heading(rot), want));
        int32_t d_req = abs32(bam_delta(lk_vec2_heading(rot),
                                        (int32_t)(((uint32_t)lk_vec2_heading(v) + (uint32_t)ang) &
                                                  (uint32_t)(LK_TURN - 1))));
        int32_t len_err = abs32(lk_vec2_mag(rot) - lk_vec2_mag(v));

        if (d_eff > worst_vs_effective)
          worst_vs_effective = d_eff;
        if (d_req > worst_vs_requested)
          worst_vs_requested = d_req;
        if (len_err > worst_len_err)
          worst_len_err = len_err;
        if (d_eff > 8)
          round_trip_ok = 0;
        /* Requested-angle error: the quantisation (up to 255 BAM, since the
         * effective angle is the step's floor) plus the round trip's own 8. */
        if (d_req > 8 + 255)
          requested_ok = 0;
        /* The table's amplitude is 65534, not 65536, and each entry is rounded to
         * a 1-LSB grid of 32767 before the x2 scaling, so the components of the
         * unit vector it rotates by are each within ~3 units of the exact sine:
         * a rotation's length factor is therefore 1 +- ~4/65536, and the drift
         * bound is 4 units per px of length plus the two component roundings. */
        if (len_err > (int32_t)((4 * (int64_t)lk_vec2_mag(v)) / Q) + 8)
          len_ok = 0;
      }
    }

    /* The LCG sweep, magnitudes from a fraction of a pixel to screen scale: a
     * short vector is where the component roundings bite hardest. */
    for (i = 0; i < 48; i++) {
      lk_vec2 v;
      int32_t ang = (int32_t)(lcg_next() & 0xFFFFu);
      int32_t eff = (int32_t)(((uint32_t)ang >> 8) << 8);
      int32_t want;
      int32_t d;

      if (i % 4 == 0) {
        v.x = lcg_q16(1); /* sub-pixel: 16384 units and up */
        v.y = lcg_q16(1);
      } else if (i % 4 == 1) {
        v.x = lcg_q16(4);
        v.y = lcg_q16(4);
      } else {
        v.x = lcg_q16(150);
        v.y = lcg_q16(150);
      }
      if (v.x == 0 && v.y == 0)
        continue;
      want = (int32_t)(((uint32_t)lk_vec2_heading(v) + (uint32_t)eff) & (uint32_t)(LK_TURN - 1));
      d = abs32(bam_delta(lk_vec2_heading(lk_vec2_rotate(v, ang)), want));
      if (d > worst_vs_effective)
        worst_vs_effective = d;
      if (d > 8)
        round_trip_ok = 0;
    }

    /* ang 16384 is a quarter turn and is exact in DIRECTION: +x goes to +y on a
     * y-down screen. The length shrinks by the table's own amplitude (65534 of
     * 65536), so the tolerance on a 10 px arm is 2 units per px of it. */
    {
      const int32_t arm = PX(10);
      const int32_t tol = (int32_t)((2 * (int64_t)arm) / Q) + 4;
      lk_vec2 q = lk_vec2_rotate((lk_vec2){arm, 0}, 16384);
      if (abs32(q.x) > tol || abs32(q.y - arm) > tol)
        round_trip_ok = 0;
      q = lk_vec2_rotate((lk_vec2){0, arm}, 16384);
      if (abs32(q.y) > tol || abs32(q.x + arm) > tol)
        round_trip_ok = 0;
    }

    CHECK(round_trip_ok,
          "heading(rotate(v,a)) must be heading(v)+a within 8 BAM against the table's effective "
          "angle (worst %d)",
          (int)worst_vs_effective);
    CHECK(requested_ok,
          "the same round trip against the REQUESTED angle must stay inside 8+255 BAM (worst %d)",
          (int)worst_vs_requested);
    CHECK(len_ok, "rotate must preserve the length within 4 units/px of it (worst %d)",
          (int)worst_len_err);
    printf("heading/rotate: worst %d BAM vs the table's effective angle, %d BAM vs the requested "
           "angle (bound 8+255), length drift worst %d units\n",
           (int)worst_vs_effective, (int)worst_vs_requested, (int)worst_len_err);
  }

  /* ---- 4. limit / setMag / normalize ----------------------------------- */
  {
    int limit_ok = 1;
    int setmag_ok = 1;
    int norm_ok = 1;
    int32_t worst_norm_err = 0;
    lk_vec2 v = {PX(30), PX(40)}; /* exactly 50 px */

    /* A short vector is returned untouched, bit for bit. */
    if (lk_vec2_limit(v, PX(50)).x != v.x || lk_vec2_limit(v, PX(50)).y != v.y)
      limit_ok = 0;
    if (lk_vec2_limit(v, PX(80)).x != v.x || lk_vec2_limit(v, PX(80)).y != v.y)
      limit_ok = 0;
    /* A long vector is capped. */
    if (lk_vec2_mag(lk_vec2_limit(v, PX(20))) > PX(20))
      limit_ok = 0;
    if (abs32(lk_vec2_mag(lk_vec2_limit(v, PX(20))) - PX(20)) > 2)
      limit_ok = 0;
    /* A non-positive cap leaves no length at all. */
    if (lk_vec2_limit(v, 0).x != 0 || lk_vec2_limit(v, 0).y != 0)
      limit_ok = 0;
    if (lk_vec2_limit(v, -PX(5)).x != 0 || lk_vec2_limit(v, -PX(5)).y != 0)
      limit_ok = 0;

    if (abs32(lk_vec2_mag(lk_vec2_set_mag(v, PX(13))) - PX(13)) > 2)
      setmag_ok = 0;
    /* setMag to its own length is the identity. */
    if (lk_vec2_set_mag(v, PX(50)).x != v.x || lk_vec2_set_mag(v, PX(50)).y != v.y)
      setmag_ok = 0;
    /* No direction can be invented for the zero vector, and a non-positive
     * length is the zero vector. */
    if (lk_vec2_set_mag((lk_vec2){0, 0}, PX(10)).x != 0)
      setmag_ok = 0;
    if (lk_vec2_set_mag(v, 0).x != 0 || lk_vec2_set_mag(v, 0).y != 0)
      setmag_ok = 0;

    for (i = 0; i < (int)(sizeof(fixture_px) / sizeof(fixture_px[0])); i++) {
      lk_vec2 u;
      int32_t err;
      u.x = PX(fixture_px[i][0]);
      u.y = PX(fixture_px[i][1]);
      if (u.x == 0 && u.y == 0) {
        lk_vec2 n = lk_vec2_normalize(u);
        if (n.x != 0 || n.y != 0)
          norm_ok = 0;
        continue;
      }
      err = abs32(lk_vec2_mag(lk_vec2_normalize(u)) - Q);
      if (err > worst_norm_err)
        worst_norm_err = err;
      if (err > 2)
        norm_ok = 0;
      /* Direction survives the normalise: the scale factor is non-negative. */
      if (abs32(bam_delta(lk_vec2_heading(lk_vec2_normalize(u)), lk_vec2_heading(u))) > 1)
        norm_ok = 0;
    }

    /* setMag to a screen-scale length from a sub-pixel vector (the direction of
     * a 0.25 px vector still means something). */
    if (abs32(lk_vec2_mag(lk_vec2_set_mag((lk_vec2){16384, 0}, PX(120))) - PX(120)) > 2)
      setmag_ok = 0;

    CHECK(limit_ok, "limit must return a short vector untouched, cap a long one, zero a "
                    "non-positive max");
    CHECK(setmag_ok, "setMag must hit its length within 2 units, be the identity at its own "
                     "length, and never invent a direction");
    CHECK(norm_ok, "normalize must give |v| == 65536 within 2 units without moving the direction "
                   "(worst %d)",
          (int)worst_norm_err);
    printf("length: limit exact when inside the cap, capped within 2 units, normalize worst %d "
           "units off 65536\n",
           (int)worst_norm_err);
  }

  /* ---- 5. lerp ---------------------------------------------------------- */
  {
    lk_vec2 a = {PX(10), -PX(20)};
    lk_vec2 b = {PX(50), PX(8)};
    lk_vec2 m;
    int lerp_ok = 1;

    if (lk_vec2_lerp(a, b, 0).x != a.x || lk_vec2_lerp(a, b, 0).y != a.y)
      lerp_ok = 0;
    if (lk_vec2_lerp(a, b, Q).x != b.x || lk_vec2_lerp(a, b, Q).y != b.y)
      lerp_ok = 0;
    /* Out-of-range weight clamps to the same endpoints. */
    if (lk_vec2_lerp(a, b, -Q).x != a.x || lk_vec2_lerp(a, b, 3 * Q).y != b.y)
      lerp_ok = 0;
    /* The middle is the arithmetic midpoint within one unit per component. */
    m = lk_vec2_lerp(a, b, Q / 2);
    if (abs32(m.x - (a.x + b.x) / 2) > 1 || abs32(m.y - (a.y + b.y) / 2) > 1)
      lerp_ok = 0;
    CHECK(lerp_ok, "lerp must be exact at both ends, clamp its weight, and land on the arithmetic "
                   "midpoint within 1");

    /* A lerp of a vector to itself is that vector at every weight. */
    {
      int32_t t;
      int stable = 1;
      for (t = 0; t <= Q; t += 4096) {
        lk_vec2 r = lk_vec2_lerp(a, a, t);
        if (r.x != a.x || r.y != a.y)
          stable = 0;
      }
      CHECK(stable, "lerp(v, v, t) must be v at every weight");
    }
    printf("lerp: endpoints exact, weight clamps, midpoint within 1, v->v stable at every weight\n");
  }

  /* ---- 6. reflect ------------------------------------------------------- */
  {
    /* TWO normals, because they prove different things. `exact` is a normal that
     * IS unit to the last bit (an axis), so the reflection must be an isometry up
     * to the dot/scale roundings only. `n` is lk_vec2_normalize's output, unit to
     * within the 2 units that function guarantees — and a reflection about a
     * normal that is 2 units short of unit is not quite an isometry, so its bound
     * scales with |v|. Testing only the normalised one would hide the roundings
     * inside that slack. */
    const lk_vec2 exact = {Q, 0};
    lk_vec2 n = lk_vec2_normalize((lk_vec2){PX(1), PX(1)});
    int reflect_ok = 1;
    int exact_ok = 1;
    int32_t worst_twice = 0;
    int32_t worst_mag = 0;
    int32_t worst_twice_n = 0;

    /* The axis cases are exact: along a unit normal the component flips, across
     * it nothing moves. */
    {
      lk_vec2 r = lk_vec2_reflect((lk_vec2){PX(3), PX(4)}, exact);
      if (r.x != -PX(3) || r.y != PX(4))
        exact_ok = 0;
      r = lk_vec2_reflect((lk_vec2){0, PX(7)}, exact);
      if (r.x != 0 || r.y != PX(7))
        exact_ok = 0;
    }

    for (i = 0; i < (int)(sizeof(fixture_px) / sizeof(fixture_px[0])); i++) {
      lk_vec2 v;
      lk_vec2 once;
      lk_vec2 twice;
      int32_t d;
      int32_t dm;

      v.x = PX(fixture_px[i][0]);
      v.y = PX(fixture_px[i][1]);

      /* --- the exact unit normal: the strong claims --- */
      once = lk_vec2_reflect(v, exact);
      twice = lk_vec2_reflect(once, exact);
      d = abs32(twice.x - v.x);
      if (abs32(twice.y - v.y) > d)
        d = abs32(twice.y - v.y);
      if (d > worst_twice)
        worst_twice = d;
      if (d > 4)
        exact_ok = 0;
      /* An isometry: the length survives, up to the same roundings. */
      dm = abs32(lk_vec2_mag(once) - lk_vec2_mag(v));
      if (dm > (int32_t)((4 * (int64_t)lk_vec2_mag(v)) / Q) + 4)
        exact_ok = 0;
      /* The component along n flips sign: dot(reflect, n) == -dot(v, n). */
      if (abs32(lk_vec2_dot(once, exact) + lk_vec2_dot(v, exact)) > 3)
        exact_ok = 0;

      /* --- the normalised normal: the practical case --- */
      once = lk_vec2_reflect(v, n);
      twice = lk_vec2_reflect(once, n);
      d = abs32(twice.x - v.x);
      if (abs32(twice.y - v.y) > d)
        d = abs32(twice.y - v.y);
      if (d > worst_twice_n)
        worst_twice_n = d;
      /* |n| is 1 - 2/65536 by construction, so two applications scale the
       * normal component by (1 - 2/65536)^2: the identity holds to ~4 units per
       * 65536 of |v|, and the bound says so instead of pretending to 4 units. */
      if (d > (int32_t)((8 * (int64_t)lk_vec2_mag(v)) / Q) + 8)
        reflect_ok = 0;
      dm = abs32(lk_vec2_mag(once) - lk_vec2_mag(v));
      if (dm > worst_mag)
        worst_mag = dm;
      if (dm > (int32_t)((8 * (int64_t)lk_vec2_mag(v)) / Q) + 8)
        reflect_ok = 0;
      if (abs32(lk_vec2_dot(once, n) + lk_vec2_dot(v, n)) >
          (int32_t)((4 * (int64_t)lk_vec2_mag(v)) / Q) + 3)
        reflect_ok = 0;
    }
    CHECK(exact_ok, "reflect about an EXACT unit normal must flip the normal component, keep the "
                    "length and be its own inverse (worst twice %d)",
          (int)worst_twice);
    CHECK(reflect_ok, "reflect about a normalised normal must be within 8 units/px of the identity "
                      "(worst twice %d, worst length %d)",
          (int)worst_twice_n, (int)worst_mag);
    printf("reflect: exact normal -> twice within %d units; normalised normal (|n| one unit short) "
           "-> twice within %d, length within %d\n",
           (int)worst_twice, (int)worst_twice_n, (int)worst_mag);
  }

  /* ---- 7. angle_between ------------------------------------------------ */
  {
    int32_t worst_angle = 0;
    int angle_ok = 1;
    int32_t sym_ok = 1;
    int32_t worst_angle_raw = 0;
    static const int32_t turns[] = {0, 8192, 16384, 24576, 30000, 32768};
    int ti;

    if (lk_vec2_angle_between((lk_vec2){PX(3), PX(4)}, (lk_vec2){PX(3), PX(4)}) != 0)
      angle_ok = 0;
    if (lk_vec2_angle_between((lk_vec2){PX(3), PX(4)}, (lk_vec2){-PX(3), -PX(4)}) != 32768)
      angle_ok = 0;
    if (lk_vec2_angle_between((lk_vec2){Q, 0}, (lk_vec2){0, Q}) != 16384)
      angle_ok = 0;
    /* Magnitude is not an argument. */
    if (lk_vec2_angle_between((lk_vec2){PX(3), PX(4)}, lk_vec2_scale((lk_vec2){PX(3), PX(4)}, 7 * Q)) !=
        0)
      angle_ok = 0;

    for (i = 0; i < (int)(sizeof(fixture_px) / sizeof(fixture_px[0])); i++) {
      lk_vec2 v;
      v.x = PX(fixture_px[i][0]);
      v.y = PX(fixture_px[i][1]);
      if (v.x == 0 && v.y == 0)
        continue;
      for (ti = 0; ti < (int)(sizeof(turns) / sizeof(turns[0])); ti++) {
        int32_t ang = turns[ti];
        /* The rotation actually applied is the sine table's step floor (see the
         * heading/rotate group), so both numbers are measured: against the
         * effective angle (this function's own error) and against the requested
         * one (which carries the table's quantisation). */
        int32_t eff = (int32_t)(((uint32_t)ang >> 8) << 8);
        lk_vec2 w = lk_vec2_rotate(v, ang);
        int32_t got = lk_vec2_angle_between(v, w);
        int32_t err = abs32(got - eff);
        int32_t err_raw = abs32(got - ang);
        if (lk_vec2_angle_between(w, v) != got)
          sym_ok = 0;
        if (got < 0 || got > 32768)
          angle_ok = 0;
        if (err > worst_angle)
          worst_angle = err;
        if (err_raw > worst_angle_raw)
          worst_angle_raw = err_raw;
        if (err > 16)
          angle_ok = 0;
        if (err_raw > 16 + 255)
          angle_ok = 0;
      }
    }
    CHECK(sym_ok, "angle_between must be symmetric in its arguments");
    CHECK(angle_ok,
          "angle_between must be in [0,32768], 0 for one direction, half a turn for opposites, "
          "and reconstruct a rotation within 16 BAM (worst %d vs effective, %d vs requested)",
          (int)worst_angle, (int)worst_angle_raw);
    printf("angle_between: 0/16384/32768 exact, symmetric, rotation reconstructed worst %d BAM "
           "(%d vs the requested angle)\n",
           (int)worst_angle, (int)worst_angle_raw);
  }

  /* ---- 8. dist --------------------------------------------------------- */
  {
    int dist_ok = 1;
    lk_vec2 a = {PX(10), PX(12)};
    lk_vec2 b = {PX(13), PX(16)};
    for (i = 0; i < 32; i++) {
      lk_vec2 p;
      lk_vec2 q;
      p.x = lcg_q16(150);
      p.y = lcg_q16(150);
      q.x = lcg_q16(150);
      q.y = lcg_q16(150);
      /* One implementation, not two: dist IS mag of the difference. */
      if (lk_vec2_dist(p, q) != lk_vec2_mag(lk_vec2_sub(p, q)))
        dist_ok = 0;
      if (lk_vec2_dist(p, q) != lk_vec2_dist(q, p))
        dist_ok = 0;
      if (lk_vec2_dist(p, p) != 0)
        dist_ok = 0;
    }
    CHECK(dist_ok, "dist must equal mag of the difference, be symmetric, and be 0 at zero");
    /* (10,12) -> (13,16) is a (3,4) step: exactly 5 px. */
    CHECK(lk_vec2_dist(a, b) == PX(5), "a (3,4) displacement must be exactly 5 px");
    printf("dist: mag of the difference, symmetric, exact on a (3,4) displacement\n");
  }

  if (failures == 0) {
    printf("vec2 gate: OK — 8 property groups\n");
    return 0;
  }
  printf("vec2 gate: %d failure(s)\n", failures);
  return 1;
}
