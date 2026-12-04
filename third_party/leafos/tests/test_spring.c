/* test_spring.c — the spring primitive's contract, and the defect it replaces.
 *
 * What this proves, in the order that matters:
 *   1. it accelerates from rest — the first tick moves LESS than the second, which
 *      is the whole difference from lk_ease_step (whose first tick is its fastest)
 *   2. it never overshoots at critical damping (a control must not bounce)
 *   3. it actually ARRIVES — lk_ease_step is still 2% short after 30 ticks
 *   4. it is deterministic: same start/target/constants => same sequence
 *   5. it works at small deltas, where an asymptote crawls
 */
#include <stdio.h>
#include <string.h>

#include "leafos_spring.h"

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

static int32_t ease_step(int32_t v, int32_t target, uint32_t alpha_q16) {
  int64_t d = (int64_t)target - (int64_t)v;
  return v + (int32_t)((d * (int64_t)alpha_q16) >> 16);
}

int main(void) {
  const int32_t target = 120 * Q;
  lk_spring s;
  int i;
  int32_t prev;
  int32_t first_delta = 0;
  int32_t second_delta = 0;
  int arrived = -1;
  int within_1px = -1;
  int overshot = 0;

  /* ---- 1. accelerates from rest, and 2. never overshoots ---- */
  lk_spring_init(&s, 0);
  prev = 0;
  for (i = 1; i <= 60; i++) {
    lk_spring_step(&s, target, LK_SPRING_STIFFNESS_Q16, LK_SPRING_DAMPING_Q16);
    if (i == 1)
      first_delta = s.pos_q16 - prev;
    if (i == 2)
      second_delta = s.pos_q16 - prev;
    if (s.pos_q16 > target)
      overshot++;
    if (arrived < 0 && lk_spring_settled(&s, target))
      arrived = i;
    if (within_1px < 0 && s.pos_q16 >= target - Q)
      within_1px = i;
    prev = s.pos_q16;
  }
  CHECK(second_delta > first_delta,
        "tick 2 must move more than tick 1 (accelerating from rest): got %d then %d",
        (int)first_delta, (int)second_delta);
  CHECK(overshot == 0, "critically damped must not overshoot; overshot on %d tick(s)", overshot);
  CHECK(arrived > 0, "the spring must settle within 60 ticks");
  /* Two numbers, because they are two different claims: what the eye sees
   * (within 1 px) and what the predicate reports (within LK_SPRING_SETTLE_Q16,
   * a quarter pixel). Measured: 1 px on tick 25 (417 ms), quarter pixel on 32. */
  CHECK(within_1px > 0 && within_1px <= 30,
        "within 1 px must take under half a second at 60 Hz; took tick %d", within_1px);
  CHECK(arrived <= 40, "fully settled must be under 700 ms; took tick %d", arrived);

  /* ---- 3. the old primitive never arrives ---- */
  {
    int32_t v = 0;
    for (i = 0; i < 30; i++)
      v = ease_step(v, target, 8000u);
    CHECK(v != target, "lk_ease_step is asymptotic — this check documents that it does NOT land");
    CHECK(v > target - (target / 10),
          "and it is close but short: %d of %d after 30 ticks", (int)(v / Q), (int)(target / Q));
  }

  /* ---- 4. determinism ---- */
  {
    lk_spring a;
    lk_spring b;
    int same = 1;
    lk_spring_init(&a, 0);
    lk_spring_init(&b, 0);
    for (i = 0; i < 40; i++) {
      lk_spring_step(&a, target, LK_SPRING_STIFFNESS_Q16, LK_SPRING_DAMPING_Q16);
      lk_spring_step(&b, target, LK_SPRING_STIFFNESS_Q16, LK_SPRING_DAMPING_Q16);
      if (a.pos_q16 != b.pos_q16 || a.vel_q16 != b.vel_q16)
        same = 0;
    }
    CHECK(same, "the same start, target and constants must produce the same sequence");
  }

  /* ---- 5. small deltas arrive ---- */
  {
    const int32_t tiny = 5 * Q;
    int landed = -1;
    lk_spring_init(&s, 0);
    for (i = 1; i <= 60; i++) {
      lk_spring_step(&s, tiny, LK_SPRING_STIFFNESS_Q16, LK_SPRING_DAMPING_Q16);
      if (landed < 0 && lk_spring_settled(&s, tiny))
        landed = i;
    }
    CHECK(landed > 0, "a 5 px move must land, not crawl forever");
  }

  /* ---- monotonic at critical damping (no reversal) ---- */
  {
    int32_t last = 0;
    int reversed = 0;
    lk_spring_init(&s, 0);
    for (i = 0; i < 60; i++) {
      lk_spring_step(&s, target, LK_SPRING_STIFFNESS_Q16, LK_SPRING_DAMPING_Q16);
      if (s.pos_q16 < last)
        reversed++;
      last = s.pos_q16;
    }
    CHECK(reversed == 0, "critically damped motion must never reverse; reversed %d time(s)", reversed);
  }

  if (failures == 0) {
    printf("spring gate: OK — accelerates from rest, no overshoot, within 1 px on tick %d "
           "(%.0f ms), settled on tick %d (%.0f ms), deterministic, small deltas arrive\n",
           within_1px, within_1px * 1000.0 / 60.0, arrived, arrived * 1000.0 / 60.0);
    return 0;
  }
  printf("spring gate: %d failure(s)\n", failures);
  return 1;
}
