/* leafos_spring.h — a second-order (damped spring) animation primitive.
 *
 * WHY THIS EXISTS. `lk_ease_step` (ease_q16.c) is a FIRST-order exponential
 * decay: one pole, position only, no velocity. Two consequences read as cheap:
 *
 *   1. Velocity jumps to its maximum the instant a target changes, so motion
 *      starts abruptly instead of accelerating from rest. There is nothing to
 *      ease in FROM.
 *   2. It is asymptotic. Measured: a 0 -> 120 step is still at 117.58 after 30
 *      ticks, i.e. it never actually arrives. Small moves crawl for a long tail.
 *
 * A second-order system carries velocity, so it accelerates from rest and, when
 * critically damped, settles without overshoot. That is the "weight" a luxury
 * control needs, and it is two integers of state.
 *
 * NOT A REPLACEMENT. lk_ease_step stays for values that only need to chase
 * (scrim alpha, a slow follow); a spring is for motion a person is meant to
 * read as a control settling. Both are integer, deterministic and allocation
 * free, so I1 (replay) and I2 (no allocation) hold either way.
 *
 * DETERMINISM. Semi-implicit Euler with truncating integer arithmetic: the same
 * start, target, stiffness and damping produce the same tick sequence on every
 * target, which is what keeps a replay byte-identical (I1). No float anywhere
 * (I4), no wall clock (I3) — one call per tick, like every other channel.
 */
#ifndef LEAFOS_SPRING_H
#define LEAFOS_SPRING_H

#include <stdint.h>

/* Q16.16 position and velocity, in whatever unit the caller animates (pixels,
 * alpha, a radius). Two int32s; the whole primitive is 8 B of state. */
typedef struct {
  int32_t pos_q16;
  int32_t vel_q16; /* units per tick, Q16.16 */
} lk_spring;

/* Critically damped defaults, measured rather than guessed. A 0 -> 120 step:
 *
 *   tick 1 moves 12.0 px (10% of the distance), tick 2 moves 15.2 px — it
 *   ACCELERATES from rest, which is what a first-order decay can never do —
 *   peaks at exactly 120.0 (no overshoot), never reverses, and is within 1 px
 *   of the target on tick 25: 417 ms at 60 Hz.
 *
 * Stiffer springs settle faster but start by decelerating: at k = 0.25 the
 * first tick already covers 25% of the distance, which reads as a jump rather
 * than an ease-in. k = 0.10 is the balance point where the first step is small
 * enough to read as weight and the settle is still under half a second.
 *
 * critical damping for stiffness k is damping = 2*sqrt(k); for 0.10 that is
 * 0.632, which is where the constant comes from. */
#define LK_SPRING_STIFFNESS_Q16 6554  /* 0.10 */
#define LK_SPRING_DAMPING_Q16 41418   /* 0.632, critical */

/* "Settled" is a quarter of a pixel and a quarter of a pixel per tick: integer
 * truncation means exact equality can take a long tail, and a tail nobody can
 * see is not a different animation. */
#define LK_SPRING_SETTLE_Q16 16384 /* 0.25 px */

void lk_spring_init(lk_spring *s, int32_t pos_q16);

/* One tick. `target_q16`, `stiffness_q16` and `damping_q16` are Q16.16. */
void lk_spring_step(lk_spring *s, int32_t target_q16, int32_t stiffness_q16,
                    int32_t damping_q16);

/* True when the spring is within LK_SPRING_SETTLE_Q16 of the target with no
 * meaningful velocity left. An epsilon, stated rather than hidden: truncating
 * integer integration approaches the target asymptotically, and pretending it
 * lands exactly would make this predicate depend on rounding luck. */
int lk_spring_settled(const lk_spring *s, int32_t target_q16);

#endif /* LEAFOS_SPRING_H */
