/* leafos_math.h — the integer math kit (clamp / lerp / map / sqrt / atan2 /
 * noise) the core's call sites previously hand-rolled.
 *
 * WHY THIS EXISTS. The core's only math vocabulary was `lk_q16` (an int32
 * typedef) plus whatever each site wrote inline. Clamp, lerp and "map this
 * range onto that one" were re-derived per call site with slightly different
 * half-range rounding and slightly different degenerate-range behaviour, which
 * is exactly where off-by-one bugs live (a cursor one cell out, an alpha that
 * lands on 256 and wraps, a gradient that starts one step in). One
 * implementation, one documented rounding, one place to test.
 *
 * INTEGER ONLY (D2). No libm, no float in any form: every function here is
 * exact integer arithmetic with 64-bit intermediates where a plain int32
 * would overflow. `-Werror=float-conversion` turns a stray `1.0` into a build
 * failure, and this file would fail it.
 *
 * DETERMINISTIC (D5). No state, no clock, no lookup that depends on the host:
 * the same arguments give the same answer on every target, so a replay stays
 * byte-identical (I1).
 *
 * ANGLE UNIT. BAM16: a full turn is LK_TURN (65536), so a quarter turn is
 * 16384, an octant 8192. 0 is +x (3 o'clock) and +16384 is +y (6 o'clock on
 * the y-down screen) — the renderer's own convention (gyrfalcon.h).
 *
 * TRIG AUTHORITY. `lk_atan2_bam` is implemented by binary search against
 * `lk_bam_sincos` (gyrfalcon_color.h), the core's one sine table. There is no
 * second sine here and no polynomial approximation: atan2 and sincos therefore
 * cannot disagree, and the inverse's resolution is the table's resolution
 * rather than a second, differently-rounded answer.
 *
 * Comments state the GUARANTEE (endpoints, range, rounding direction, the
 * degenerate case), not the mechanism.
 */
#ifndef LEAFOS_MATH_H
#define LEAFOS_MATH_H

#include <stdint.h>

#include "gyrfalcon.h"       /* LK_TURN */
#include "gyrfalcon_color.h" /* lk_rgba */

/* Clamp `v` into [lo, hi], both ends INCLUDED.
 *
 * DEGENERATE RANGE: if lo > hi the interval is empty and this returns `lo`,
 * checked before the two bounds. That is a stated answer rather than an
 * artefact of the order the comparisons happen to be written in (the usual
 * "raise to lo, then lower to hi" pair answers `hi`), so a caller that hands
 * over an inverted range gets a deterministic, documented value. */
int32_t lk_clamp(int32_t v, int32_t lo, int32_t hi);

/* The 64-bit clamp: [lo, hi], both ends INCLUDED, and the same DEGENERATE
 * RANGE answer as lk_clamp (lo > hi is empty and returns `lo`). A SYMMETRIC
 * clamp is just this with lo = -hi: it is a range, not a saturation verb, so
 * the caller keeps its own limit and sign convention. */
int64_t lk_clamp_i64(int64_t v, int64_t lo, int64_t hi);

/* Saturating narrowings: an out-of-range value lands on the FIELD's own
 * endpoint (never wraps), and an in-range value passes through unchanged.
 * These are the ABI-seam rule for a wide caller value stored in a narrow
 * wire/panel field: (int16_t)70000 == 4464 would silently become a different
 * value, while saturation keeps the magnitude's sign and limit. */
int16_t lk_sat_i16(int64_t v);  /* [INT16_MIN, INT16_MAX] */
uint16_t lk_sat_u16(int64_t v); /* [0, UINT16_MAX] */
uint8_t lk_sat_u8(int64_t v);   /* [0, 255], the colour/byte field */

/* Q16.16 multiply, rounded half toward +infinity. The one rounding rule: it was
 * hand-written in six other places before this existed. */
int32_t lk_q16_mul(int32_t a, int32_t b);

/* Linear interpolation a -> b with Q16.16 weight `t_q16`.
 *
 * GUARANTEES
 *  - t = 0 returns `a` EXACTLY and t = 65536 returns `b` EXACTLY (bit for bit,
 *    so a "settled" animation lands on its target rather than near it).
 *  - t outside [0, 65536] is clamped: the result never leaves [a, b]
 *    (or [b, a] when b < a — the direction is free).
 *  - 64-bit intermediates, so a full int32 span does not overflow.
 *  - ROUNDING: half toward +infinity. The int64 product is biased by +32768
 *    before an arithmetic shift, i.e. the result is floor((a*65536 +
 *    (b-a)*t + 32768) / 65536). For a NEGATIVE delta (b < a) that means a
 *    value exactly halfway rounds TOWARD b's side of zero — up, not away from
 *    zero — which is the documented direction, not an accident. */
int32_t lk_lerp_q16(int32_t a, int32_t b, int32_t t_q16);

/* Normalise `v` from [lo, hi] to [0, 65536], both ends INCLUDED.
 *
 * GUARANTEES
 *  - v == lo gives 0 EXACTLY and v == hi gives 65536 EXACTLY.
 *  - v outside [lo, hi] is clamped to 0 / 65536 (no overshoot, never negative).
 *  - DEGENERATE RANGE: if hi <= lo there is no interior to normalise against
 *    and this returns 0 without dividing (so a zero-width input range is a
 *    defined answer, never a division by zero). The inverted case (hi < lo)
 *    takes the same branch and also returns 0.
 *  - Interior values truncate toward zero (floor here, the numerator is
 *    non-negative): the result is the exact quotient's integer part. */
int32_t lk_norm_q16(int32_t v, int32_t lo, int32_t hi);

/* Map `v` from the input range [in_lo, in_hi] onto [out_lo, out_hi]:
 * lk_norm_q16 then lk_lerp_q16.
 *
 * GUARANTEES
 *  - v == in_lo gives out_lo EXACTLY, v == in_hi gives out_hi EXACTLY.
 *  - The result is CLAMPED to the output range, so an out-of-range input
 *    cannot leave [out_lo, out_hi] (or [out_hi, out_lo] when the output range
 *    is inverted — mapping onto a descending axis is allowed).
 *  - DEGENERATE INPUT RANGE: if in_hi <= in_lo both helpers take their
 *    documented zero/empty-range branch, so the result is out_lo. */
int32_t lk_map_q16(int32_t v, int32_t in_lo, int32_t in_hi, int32_t out_lo, int32_t out_hi);

/* Squared Euclidean distance: dx*dx + dy*dy, in int64.
 *
 * GUARANTEES
 *  - NO square root, so the result is EXACT for every int32 pair whose sum fits
 *    in int64 — which is every pair except |dx| == |dy| == 2^31, whose true
 *    value is 2^63 (one more than INT64_MAX). That single corner is OUT OF
 *    DOMAIN: it is a 3-billion-unit radius, no caller has one, and the
 *    implementation computes in unsigned 64-bit so it WRAPS deterministically
 *    rather than being undefined.
 *  - Never UB: the squares and the sum are unsigned, then cast once.
 *  - Comparing lk_dist2(...) against r*r is the cheap circle test; take
 *    lk_isqrt of it when a radius is actually needed. */
int64_t lk_dist2(int32_t dx, int32_t dy);

/* Floor integer square root: bit-by-bit, no libm, no division, no float.
 *
 * GUARANTEES
 *  - r = floor(sqrt(v)): r*r <= v and v < (r+1)*(r+1), for EVERY v it is
 *    handed in its supported domain.
 *  - DOMAIN: the whole uint64 range. The root of any uint64 fits in uint32
 *    (floor(sqrt(2^64-1)) == 4294967295), which is what this returns. The
 *    upper bound of the property above is only REPRESENTABLE in uint64 while
 *    r <= 4294967294, i.e. for v <= 0xFFFFFFFE00000000; above that the root is
 *    4294967295 and (r+1)*(r+1) is 2^64 exactly, so only r*r <= v is checkable
 *    in 64-bit arithmetic — with 2^64 in the exact arithmetic it is still
 *    floor(sqrt(v)). Callers that need a signed or int32 radius should either
 *    stay under that bound or reject r == UINT32_MAX. */
uint32_t lk_isqrt(uint64_t v);

/* The fractional part of a Q16.16 value, SIGN-PRESERVING: the result carries
 * the SIGN OF `v` (truncating remainder, not a non-negative floor fraction).
 *
 * GUARANTEES
 *  - v - lk_fract_q16(v) is an exact multiple of 65536.
 *  - -65536 < lk_fract_q16(v) < 65536, and 0 maps to 0.
 *  - v >= 0 gives a result in [0, 65535]; v < 0 gives one in (-65536, 0], so
 *    "fract(-1.25) == -0.25" while lk_norm_q16-style floor fractions would say
 *    0.75. Documented here because both conventions are defensible and a
 *    caller must not have to guess which one this is. */
int32_t lk_fract_q16(int32_t v);

/* atan2 in BAM16: the direction of the vector (x, y), in [0, LK_TURN).
 *
 * GUARANTEES
 *  - Result is always in [0, 65535] — never LK_TURN, never negative — i.e. the
 *    half-open turn the renderer expects (masked with LK_TURN-1 at the end).
 *  - Correct in all four quadrants and on both axes, with the pair written
 *    (y, x): (0,1) -> 0, (1,0) -> 16384, (0,-1) -> 32768, (-1,0) -> 49152, and
 *    the four diagonals at 8192 / 24576 / 40960 / 57344.
 *  - OPPOSITE of lk_bam_sincos: lk_atan2_bam(sin(a), cos(a)) recovers `a` to
 *    within ONE TABLE STEP (256 BAM, 1.4 degrees). That is the forward table's
 *    own resolution, not a second error: lk_bam_sincos quantises the turn into
 *    256 steps, so every angle inside one step produces the SAME (sin, cos)
 *    pair and no inverse can tell them apart. The search in src/math.c therefore
 *    works in table steps and interpolates the crossing between them, so the
 *    answer lands inside the span the forward transform cannot resolve.
 *    tests/test_math.c measures the realised worst case (255 BAM) and prints it.
 *  - Exact on the eight cardinal/diagonal directions and on both axes.
 *  - (0, 0) has no direction and returns 0 by definition (the +x axis).
 *  - INTEGER ONLY, and implemented by searching against `lk_bam_sincos` in the
 *    first octant then folded out through the octants, so the inverse and the
 *    forward table are the same authority — no second sine exists to drift
 *    from it. */
int32_t lk_atan2_bam(int32_t y, int32_t x);

/* Component-wise colour interpolation a -> b with Q16.16 weight `t_q16`.
 *
 * GUARANTEES
 *  - t = 0 returns `a` EXACTLY and t = 65536 returns `b` EXACTLY, per channel
 *    (r, g, b AND a — alpha is interpolated like any other byte).
 *  - t outside [0, 65536] is clamped, so no channel ever wraps past 0 or 255.
 *  - A half-weight mix lands within 1 of the exact arithmetic midpoint on every
 *    channel (the per-channel rounding is lk_lerp_q16's, so at most one unit of
 *    the truncation is visible). */
lk_rgba lk_lerp_color(lk_rgba a, lk_rgba b, int32_t t_q16);

/* 1-D VALUE NOISE, pure and stateless: Q16 in [0, 65536].
 *
 * THE HASH. The lattice value at cell `k` is a 32-bit avalanche mix of
 * (seed, k) — multiply xorshift-multiply (the Murmur/xxHash finaliser shape):
 *
 *   h  = seed * 0x9E3779B1 + k * 0x85EBCA6B
 *   h ^= h >> 15;  h *= 0xC2B2AE35;
 *   h ^= h >> 13;  h *= 0x27D4EB2F;
 *   h ^= h >> 16;
 *
 * and the returned lattice value is h >> 16 (so [0, 65535]). It is 1-D: the
 * only coordinates are `seed` and the integer `index`, so there is no second
 * axis to get wrong and the same pair always hashes to the same value.
 *
 * THE LATTICE AND THE INTERPOLATION. Cells are LK_NOISE_SPAN = 16 indices
 * wide; `index` picks a cell and its position inside it, and the two lattice
 * values are blended with smoothstep (3u^2 - 2u^3 in Q16), so the field is
 * continuous and has zero slope at each lattice point. `index` is an INTEGER,
 * so the fractional position comes from its low bits — that is what makes the
 * function meaningful for the integer-only callers this kit serves.
 *
 * GUARANTEES
 *  - PURE: same (seed, index) always gives the same value — no state, no
 *    clock, no host dependency, so a replay reproduces noise exactly (I1/D5).
 *  - In [0, 65536], endpoints included.
 *  - NOT constant: adjacent indices differ wherever the smoothstep is not flat,
 *    and different seeds give different fields. The only place two adjacent
 *    indices may agree is a lattice point to within one unit of rounding, which
 *    is what a zero-derivative smoothstep MEANS, not a defect. */
#define LK_NOISE_SPAN 16

int32_t lk_noise_q16(uint32_t seed, int32_t index);

/* The p5 modeAdjust numbers, resolved into a caller-owned box. Modes 0..3 are
 * CORNER, CORNERS, RADIUS, CENTER (the names live in leafos_sketch.h); any
 * other mode takes the CENTER branch, exactly as the reference's else does.
 * Widths and heights are absolute in every branch, CENTER's odd dimension is
 * truncated toward zero by integer division, and no intermediate leaves
 * int32. The box must be non-NULL; all four fields are always written. */
typedef struct {
  int32_t x;
  int32_t y;
  int32_t w;
  int32_t h;
} lk_mode_box;

void lk_mode_adjust(int32_t a, int32_t b, int32_t c, int32_t d, uint8_t mode,
                    lk_mode_box *box);

#endif /* LEAFOS_MATH_H */
