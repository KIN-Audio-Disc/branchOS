/* leafos_vec2.h — Q16.16 2-D vectors: the arithmetic half of a drawing API.
 *
 * WHY THIS EXISTS. Every centre-relative coordinate in this tree is written by
 * hand as (cx + x, cy + y), and every radial label computes its own sine, its
 * own cosine and its own distance to the hub. A polar menu that wants "the
 * point 40 px out along the 30-degree arm" says so in three lines of int64 that
 * no test owns, and the wheel's snap ring re-derives a squared distance inline.
 * This header is the ONE type those call sites can share: a pair of Q16.16
 * components plus the fifteen operations p5's `p5.Vector` gives a sketch, so
 * geometry is written as arithmetic on vectors instead of per-site trig with
 * per-site rounding.
 *
 * COMPOSES; RE-DERIVES NOTHING. The whole kit stands on leafos_math.h, the
 * landed and green integer math kit:
 *
 *   mag       -> lk_isqrt        (floor integer root, no libm, no division)
 *   mag2      -> lk_dist2        (exact int64 sum of squares)
 *   heading   -> lk_atan2_bam    (BAM16, the renderer's angle unit)
 *   rotate    -> lk_bam_sincos   (the core's ONE sine table)
 *   Q16 mul   -> lk_q16_mul      (one rounding rule: half toward +infinity)
 *   lerp      -> lk_lerp_q16     (exact endpoints, clamped weight)
 *   dist      -> lk_vec2_mag of lk_vec2_sub, i.e. lk_dist2 + lk_isqrt
 *
 * so a vector and the rasteriser cannot disagree about a sine, an angle unit or
 * a rounding direction: there is no second copy of any of them here.
 *
 * TWO OPS lk_math DOES NOT HAVE. Reported, not patched around:
 *
 *   - A Q16 DIVISION. normalize / setMag / limit need a len/mag scale. There is
 *     no lk_q16_div (or lk_rcp_q16) to call, so the 64-bit divide is written in
 *     src/vec2.c, once per component, and its rounding is stated per function
 *     below. REQUEST: add lk_q16_div to leafos_math.h so this file owns no
 *     division at all.
 *   - A WIDENING Q16 MULTIPLY. lk_q16_mul is int32 x int32 -> int32, so
 *     lk_vec2_dot overflows for two vectors larger than 181 px even though the
 *     exact value fits int64 comfortably (see DOT'S DOMAIN). mag2 goes through
 *     lk_dist2, which is int64 and exact, so only the dot-product family is
 *     narrowed. REQUEST: add lk_q16_mul64.
 *
 * Neither gap is closed by hand-rolling a widening multiply or a second
 * rounding direction in this file.
 *
 * INTEGER ONLY (§2 / I4). No float, no double, no libm in this header or in
 * src/vec2.c; the build's -Werror=float-conversion would reject one anyway.
 *
 * STATELESS (§2 / I2). Every entry point is value-in / value-out on an 8-byte
 * struct: no allocation, no static mutable buffer, no init call, so two cores
 * in one process (and a replay) cannot interfere through this kit.
 *
 * ANGLE UNIT. BAM16: LK_TURN (65536) is a full turn, 0 is +x, +16384 is +y —
 * exactly as leafos_math.h and gyrfalcon.h define it. On the y-down screen a
 * POSITIVE angle therefore turns +x toward +y, which reads as CLOCKWISE on the
 * display. That is the renderer's sense, not a second convention.
 *
 * UNITS. Both components are Q16.16 pixels: 65536 is one pixel, LK_Q16_ONE
 * (leafos_core_registry.h) is the same number. A squared length is therefore
 * Q32 in lk_vec2_mag2's int64 and Q16 in lk_vec2_dot's int32; each function
 * says which.
 */
#ifndef LEAFOS_VEC2_H
#define LEAFOS_VEC2_H

#include <stdint.h>

#include "leafos_math.h" /* LK_TURN, lk_q16_mul, lk_lerp_q16, lk_isqrt,
                          * lk_dist2, lk_atan2_bam */

/* A 2-D vector in Q16.16. Two int32s, 8 B of state, no pointer inside it: it
 * passes and returns by value, which is what makes every op here allocation
 * free by construction (I2). */
typedef struct {
  int32_t x;
  int32_t y;
} lk_vec2;

/* ---- arithmetic ---------------------------------------------------------- */

/* THE RANGE RULE, STATED ONCE FOR THE WHOLE KIT. Every int32 result here is
 * computed so that an exact value outside int32 WRAPS (two's complement, carried
 * on unsigned words) instead of being signed overflow — which is UNDEFINED, and
 * which UBSan flags and a -O2 build may miscompile. It is the rule lk_dist2
 * already states in src/math.c. Nothing in this header is UB for ANY input; the
 * domains below say where a result is still MEANINGFUL, which is a different
 * question from whether it is defined. The core's own coordinate range (a 240 px
 * panel, so |component| <= 1.6e7) is four orders of magnitude inside the domains
 * that matter, so a caller with panel geometry never sees a wrap. */

/* a + b, component-wise.
 *
 * GUARANTEES: exact (no rounding — component addition is integer addition),
 * commutative, and the inverse of lk_vec2_sub for EVERY input: (a+b)-b == a even
 * when the intermediate wraps (the wrap is modulo 2^32, so the group law holds).
 * RANGE: outside int32 the result wraps as stated above; this does NOT saturate,
 * because a silently clamped coordinate is a wrong point rather than a loud one. */
lk_vec2 lk_vec2_add(lk_vec2 a, lk_vec2 b);

/* a - b, component-wise. Exact; same wrap rule and inverse property as
 * lk_vec2_add. */
lk_vec2 lk_vec2_sub(lk_vec2 a, lk_vec2 b);

/* a * k_q16, component-wise, through lk_q16_mul.
 *
 * GUARANTEES: k = 0 gives the zero vector; k = 65536 (LK_Q16_ONE) returns `a`
 * BIT FOR BIT (lk_q16_mul(a, 65536) == a for every int32 a, which is why the
 * one-unit identity is a test rather than a hope). Rounding is lk_q16_mul's
 * single rule (half toward +infinity), so a negative component rounds the same
 * way a positive one does — scale is not exactly antisymmetric in the last bit,
 * by design and by one rule, not two. */
lk_vec2 lk_vec2_scale(lk_vec2 a, int32_t k_q16);

/* ---- length ------------------------------------------------------------- */

/* The EXACT squared length, Q32: x*x + y*y in int64 (lk_dist2).
 *
 * GUARANTEES: exact for every int32 pair (64-bit, no rounding, no root) except
 * |x| == |y| == INT32_MIN, the documented lk_dist2 corner, which no coordinate
 * can reach. This is the cheap comparison key: `lk_vec2_mag2(d) <= r*r` is the
 * exact inside-the-circle test at a hub, with no root and no division. */
int64_t lk_vec2_mag2(lk_vec2 v);

/* The length in Q16.16: lk_isqrt(mag2), i.e. the FLOOR of the true magnitude on
 * the Q16 grid.
 *
 * GUARANTEES
 *  - r = floor(|v|) on the Q16 grid: r*r <= mag2 and mag2 < (r+1)*(r+1), so the
 *    error is strictly less than one Q16 unit (1/65536 px). The components are
 *    already Q16.16, so x*x + y*y is Q32 and its root IS the Q16.16 length — no
 *    scaling shift is applied and none is wanted.
 *  - |v| = 0 gives 0; the result is never negative (it is a length).
 *  - RANGE: the root fits int32 while mag2 <= (2^31-1)^2, i.e. for every vector
 *    shorter than 32768 px. The only out-of-domain pair is both components at
 *    ~2^31 (a 32768-px vector), which the 240 px panel cannot express.
 *  - The root FLOORS, so mag is never an over-estimate: a caller using it as a
 *    radius can never spill one unit outside the true circle. */
int32_t lk_vec2_mag(lk_vec2 v);

/* |a - b| in Q16.16 (magnitude of the difference, the same floor as mag). */
int32_t lk_vec2_dist(lk_vec2 a, lk_vec2 b);

/* v scaled to length `len_q16`.
 *
 * GUARANTEES
 *  - The DIRECTION survives: the scale factor is non-negative, so no component
 *    changes sign (it may land on 0 only by truncation).
 *  - |result| <= len_q16 and |result| >= len_q16 - 2 Q16 units, at ANY input
 *    length: the component is the exact product x*len/mag divided once and
 *    truncated toward zero, so each component is short by less than one unit.
 *    It never OVERSHOOTS, which is what makes it safe as a cap's inner step.
 *  - ZERO VECTOR: mag == 0 has no direction to keep, and this returns
 *    (0, 0) — a stated answer, never a division by zero.
 *  - len_q16 <= 0 returns the zero vector (a length is non-negative; there is
 *    no meaning to a negative one here).
 *  - len_q16 == mag returns `v` EXACTLY (no division, no truncation).
 *  - RANGE: the scaled component must fit int32, i.e. len_q16 <= 32768 * mag.
 *    A caller growing a sub-pixel vector to a screen length is inside it by
 *    orders of magnitude. */
lk_vec2 lk_vec2_set_mag(lk_vec2 v, int32_t len_q16);

/* v shortened to at most `max_q16`, unchanged if it is already short enough.
 *
 * GUARANTEES
 *  - |result| <= max(0, max_q16), and |result| == |v| EXACTLY when |v| is
 *    inside the limit (the short case returns `v` untouched, bit for bit — a
 *    clamp must not move what it does not clamp).
 *  - max_q16 <= 0 gives the zero vector (a non-positive cap leaves no length).
 *  - Direction is preserved in the clamped case, by lk_vec2_set_mag. */
lk_vec2 lk_vec2_limit(lk_vec2 v, int32_t max_q16);

/* v scaled to UNIT length: lk_vec2_set_mag(v, 65536).
 *
 * GUARANTEES: |result| == 65536 within 2 Q16 units; the zero vector stays
 * (0, 0) (there is no unit direction to invent). */
lk_vec2 lk_vec2_normalize(lk_vec2 v);

/* ---- products ----------------------------------------------------------- */

/* a . b, Q16.16 (a length squared, e.g. a projection length).
 *
 * GUARANTEES
 *  - Exact up to lk_q16_mul's rounding: each component product rounds once
 *    (half toward +infinity), so the result is the true dot within 1 Q16 unit,
 *    i.e. it is the same quantity lk_vec2_mag2 holds scaled down by 65536.
 *  - Symmetric: dot(a,b) == dot(b,a) bit for bit (the two products are summed
 *    in a fixed order, and integer addition is commutative).
 *  - dot(v,v) equals mag2(v) / 65536 within 1 Q16 unit.
 *  - ORTHOGONALITY is exact enough to test: dot((1,0),(0,1)) == 0.
 *
 * DOT'S DOMAIN. lk_q16_mul returns int32, so this must hold for the result to be
 * the true dot:
 *
 *     |a| * |b| <= 2^47          (i.e. 181 px * 181 px)
 *
 * because |a.x*b.x| + |a.y*b.y| <= |a|*|b| by Cauchy-Schwarz and each term is a
 * Q16.16 value in int32. Two 181 px vectors — a full centre-to-corner radius on
 * the 240 px panel — is the ceiling. Past it the sum WRAPS, deterministically
 * and per the range rule above (never UB); the wrapped value is meaningless, so
 * a caller that can exceed the ceiling must use lk_vec2_mag2 (int64, exact at
 * every length) for squared lengths, or compare lengths with lk_vec2_dist. */
int32_t lk_vec2_dot(lk_vec2 a, lk_vec2 b);

/* ---- angles ------------------------------------------------------------- */

/* The direction of v in BAM16: lk_atan2_bam(v.y, v.x), in [0, LK_TURN).
 *
 * GUARANTEES: exactly lk_atan2_bam's — [0, 65535], correct in all four
 * quadrants and on both axes, exact on the eight cardinals/diagonals, and
 * (0, 0) == 0 (the +x axis) by that function's definition. The inverse is the
 * sine table's own resolution: atan2 cannot resolve finer than the 256-BAM
 * table step, and its realised worst error over a full sweep is 255 BAM
 * (tests/test_math.c measures it; this kit adds nothing to it).
 * MAGNITUDE IS IGNORED, so heading(scale(v, k)) == heading(v) for any k > 0 up
 * to the last-bit rounding of the scale. */
int32_t lk_vec2_heading(lk_vec2 v);

/* v rotated by `ang_bam` about the origin, through lk_bam_sincos.
 *
 *   x' = x*cos - y*sin        y' = x*sin + y*cos
 *
 * GUARANTEES
 *  - The length is preserved to within the SINE TABLE'S OWN AMPLITUDE: table
 *    index 64 is 32767 and lk_bam_sincos scales it x2 to 65534, so the table's
 *    unit vector is 0.99997 long. A rotation therefore shrinks a vector by
 *    ~3e-5 (2 Q16 units per 65536 of length), and ang == 0 is NOT the
 *    identity bit for bit: it is v * 0.99997. The core's one sine table is the
 *    authority, so this does not renormalise the result — a renormalise would
 *    be a second division and a second rounding nobody asked for. A caller
 *    that composes many rotations should re-set the length once with
 *    lk_vec2_set_mag, or only rely on the DIRECTION (which is what a rotation
 *    is for, and what heading does not degrade).
 *  - Direction: a positive angle turns +x toward +y (clockwise on the y-down
 *    screen). The DIRECTION is exact on the four quarter turns — ang 16384 sends
 *    (1,0) to (0, 65534/65536), which is the table's unit length, not a drift.
 *  - ANGULAR RESOLUTION: lk_bam_sincos quantises the turn into 256 steps of 256
 *    BAM (its index is ang >> 8), so every angle inside one step rotates by the
 *    SAME amount. A rotation's direction error is therefore bounded by half a
 *    step against the requested angle, which is the forward table's resolution
 *    and not an error this function introduces.
 *  - RANGE: full int32 components (the products are int64 and the cosine is at
 *    most 1.0 in magnitude, so nothing is widened by the rotation itself). */
lk_vec2 lk_vec2_rotate(lk_vec2 v, int32_t ang_bam);

/* The unsigned angle between two DIRECTIONS, in BAM: [0, 32768].
 *
 * Derived from the two headings (lk_atan2_bam), NOT from a cross product —
 * `cross` is 3-D and excluded from this kit, and in 2-D the signed area is only
 * needed to know which way round, which this does not answer.
 *
 * GUARANTEES
 *  - Symmetric, in [0, 32768] (half a turn), 0 <=> the same direction.
 *  - Opposite directions give exactly 32768.
 *  - Magnitudes are ignored: angle_between(v, scale(v, 7)) == 0.
 *  - Error is the SUM of two heading errors (each within the table's resolution)
 *    plus the wrap, so a caller's tolerance is 2x atan2's 255 BAM worst case;
 *    the gate measures the realised worst rather than restating that constant.
 *  - SIGN IS NOT RETURNED: "is b clockwise of a" needs the signed area (cross),
 *    so a caller that needs the side keeps using lk_atan2_bam on the difference
 *    of headings. */
int32_t lk_vec2_angle_between(lk_vec2 a, lk_vec2 b);

/* ---- composition -------------------------------------------------------- */

/* Linear interpolation a -> b with Q16.16 weight t_q16 (lk_lerp_q16 per
 * component).
 *
 * GUARANTEES: t = 0 returns `a` and t = 65536 returns `b` EXACTLY, component by
 * component; t outside [0, 65536] clamps, so the result never leaves the
 * segment; the path is the straight segment (no arc), which is what makes it
 * the arithmetic midpoint a layout check can assert. */
lk_vec2 lk_vec2_lerp(lk_vec2 a, lk_vec2 b, int32_t t_q16);

/* v mirrored about the axis whose UNIT normal is n:
 * v - 2*(v . n)*n.
 *
 * GUARANTEES
 *  - REFLECTING TWICE IS THE IDENTITY: exactly for an axis normal, and within a
 *    bound proportional to |v| for a normalised one (see the last bullet).
 *  - The component along n flips sign, the component across n is unchanged, and
 *    the length is preserved (a reflection is an isometry).
 *  - n MUST BE UNIT (lk_vec2_normalize's output, |n| == 65536 within 2 units);
 *    a non-unit n stretches or shrinks the result. The dot's domain above
 *    applies, so keep |v| inside 181 px for a unit normal.
 *  - With an EXACT unit normal (an axis) reflecting twice is the identity to
 *    within 4 Q16 units and |reflect(v,n)| == |v| to within the dot and scale
 *    roundings. With a NORMALISED normal the error is proportional to |v| (about
 *    2 units per 65536 of it, twice): |n| is 1 - 2/65536 by construction, so the
 *    reflection is an isometry only as precisely as n is a unit vector. The gate
 *    asserts both bounds separately rather than hiding the second in the first. */
lk_vec2 lk_vec2_reflect(lk_vec2 v, lk_vec2 n);

#endif /* LEAFOS_VEC2_H */
