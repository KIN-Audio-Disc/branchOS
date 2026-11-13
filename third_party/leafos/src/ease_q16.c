/* ease_q16.c — per-tick integer decay (LEAFOS §2.2).
 *
 * The host precomputes alpha_q16 once at init from its own rate:
 *   alpha = 1 - exp(-rate / TICK_HZ)   (host FP is fine, once)
 * and the tick advances channels with integer math only:
 *   v += ((target - v) * a) >> 16
 * One tick length, one alpha per channel, no dt plumbing, no clamp.
 * Deterministic (D5): the shift is exact on every host. */
#include "leafos_core_registry.h"

void lk_ease_step(int32_t *v, int32_t target, uint32_t alpha_q16) {
  int64_t d;
  if (v == 0)
    return;
  d = (int64_t)target - (int64_t)*v;
  *v += (int32_t)((d * (int64_t)alpha_q16) >> 16);
}
