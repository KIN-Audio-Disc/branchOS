/* spring.c — semi-implicit Euler on a damped spring, integer only.
 *
 *   acc = k * (target - pos) - c * vel
 *   vel += acc
 *   pos += vel
 *
 * k and c are Q16.16 per-tick coefficients. The update is semi-implicit (the
 * velocity is applied after it is updated) because that is the variant that is
 * stable for the stiffness range a UI needs; explicit Euler diverges.
 *
 * Truncation is toward zero at each step, which is what makes the sequence
 * reproducible (I1). The 64-bit intermediates exist because k * distance
 * overflows int32 for a full-panel distance at Q16 — that is a real range, not
 * caution.
 */
#include "leafos_spring.h"

void lk_spring_init(lk_spring *s, int32_t pos_q16) {
  if (s == 0)
    return;
  s->pos_q16 = pos_q16;
  s->vel_q16 = 0;
}

void lk_spring_step(lk_spring *s, int32_t target_q16, int32_t stiffness_q16,
                    int32_t damping_q16) {
  int64_t acc;
  if (s == 0)
    return;
  acc = ((int64_t)stiffness_q16 * ((int64_t)target_q16 - (int64_t)s->pos_q16)) >> 16;
  acc -= ((int64_t)damping_q16 * (int64_t)s->vel_q16) >> 16;
  s->vel_q16 += (int32_t)acc;
  s->pos_q16 += s->vel_q16;
}

int lk_spring_settled(const lk_spring *s, int32_t target_q16) {
  int64_t d;
  int64_t v;
  if (s == 0)
    return 1;
  d = (int64_t)target_q16 - (int64_t)s->pos_q16;
  if (d < 0)
    d = -d;
  v = (int64_t)s->vel_q16;
  if (v < 0)
    v = -v;
  return d <= (int64_t)LK_SPRING_SETTLE_Q16 && v <= (int64_t)LK_SPRING_SETTLE_Q16;
}
