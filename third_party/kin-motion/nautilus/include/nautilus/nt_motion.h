/* nt_motion.h — integer motion sampling for smooth effects.
 *
 * Nautilus owns touch and motion models. This is the motion core: a pure Q16
 * sampler plus a bounded, caller-owned tween registry. No float, no heap, no
 * clock: a tick is one integer advance, so identical inputs produce identical
 * samples on every host. Five curves are named here (linear, smoothstep and
 * three cubics); an unknown id falls back to linear, so a consumer that adds
 * a curve id does not break an older sampler or change this API's shape.
 */
#ifndef NT_MOTION_H
#define NT_MOTION_H

#include <stdint.h>

/* Tween slots. A page that needs more composes several registries; the core
 * never allocates and never grows. */
#define NT_MOTION_SLOTS 16U

/* The shipped curves. 0 and 1 are unchanged; 2..4 are additive. */
#define NT_MOTION_LINEAR    0U
#define NT_MOTION_SMOOTH    1U
#define NT_MOTION_CUBIC_IN  2U /* t^3: midpoint 0.125 */
#define NT_MOTION_CUBIC_OUT 3U /* 1-(1-t)^3: midpoint 0.875 */
#define NT_MOTION_CUBIC_IN_OUT 4U /* 4t^3 / 1-(2-2t)^3/2: midpoint 0.5 */

typedef struct {
  int32_t from_q16[NT_MOTION_SLOTS];
  int32_t to_q16[NT_MOTION_SLOTS];
  int32_t value_q16[NT_MOTION_SLOTS];
  uint16_t elapsed[NT_MOTION_SLOTS];
  uint16_t duration[NT_MOTION_SLOTS];
  uint8_t active[NT_MOTION_SLOTS];
  uint8_t curve[NT_MOTION_SLOTS];
} nt_motion_t;

/* Pure sampler: value at `elapsed` of `duration` ticks from `from` to `to`,
 * in Q16. Both endpoints are exact; time clamps at the duration. An unknown
 * curve falls back to linear rather than inventing a value. */
int32_t nt_motion_ease_q16(int32_t from_q16, int32_t to_q16,
                           uint16_t elapsed, uint16_t duration, uint8_t curve);

/* BAM16 sampler: one turn is 65536, so an angle is always in [0, 65535].
 * The straight difference is folded at half a turn into [-32768, 32767]:
 * a forward gap greater than half a turn travels backwards instead, and an
 * exact half turn (-32768) travels backwards. The folded delta is interpolated
 * by the same curve as nt_motion_ease_q16, added to the UNWRAPPED origin and
 * wrapped back into [0, 65535]. Endpoints are exact, time clamps at duration,
 * and an unknown curve falls back to linear. Integer-only, like the Q16 core. */
uint16_t nt_motion_ease_bam16(uint16_t from_bam, uint16_t to_bam,
                              uint16_t elapsed, uint16_t duration, uint8_t curve);

/* A caller-owned registry. init zeroes every slot; to() starts or retargets
 * one (from is the CURRENT value, so an interrupted tween continues from
 * where it stood). tick() advances all active slots by one. */
void nt_motion_init(nt_motion_t *m);
int nt_motion_to(nt_motion_t *m, uint8_t id, int32_t to_q16,
                 uint16_t duration_ticks, uint8_t curve);
void nt_motion_tick(nt_motion_t *m);
int32_t nt_motion_value(const nt_motion_t *m, uint8_t id);
int nt_motion_settled(const nt_motion_t *m, uint8_t id);
int nt_motion_cancel(nt_motion_t *m, uint8_t id);

#endif /* NT_MOTION_H */
