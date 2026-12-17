/* test_spring.c — CTest gate for the analytical integer spring.
 *
 * This is the executable proof of the four claims nt_spring.h makes:
 *   1. three closed-form damping branches (under / critical / over);
 *   2. exact settle at the duration, with zero terminal velocity;
 *   3. retarget captures the CURRENT value AND velocity;
 *   4. no heap, no clock, no hidden state: same inputs, same samples.
 *
 * The allocation half uses the same counting allocator as the wheel and
 * polar-i gates: a deliberate malloc is the positive control, then a full
 * spring script must allocate zero times. Nothing prints inside that window.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "nautilus/nt_spring.h"

#include "nt_alloc_hook.h"

#define DURATION 60U
#define FROM 0
#define TO 65536

static void check_branches(void) {
  nt_spring_t s;

  nt_spring_init(&s);
  assert(nt_spring_to(&s, FROM, TO, 0, DURATION, 32768) == 0); /* b=+0.5 */
  assert(nt_spring_branch(&s) == NT_SPRING_UNDERDAMPED);
  assert(nt_spring_to(&s, FROM, TO, 0, DURATION, 0) == 0);
  assert(nt_spring_branch(&s) == NT_SPRING_CRITICAL);
  assert(nt_spring_to(&s, FROM, TO, 0, DURATION, -32768) == 0); /* b=-0.5 */
  assert(nt_spring_branch(&s) == NT_SPRING_OVERDAMPED);
  assert(nt_spring_to(&s, FROM, TO, 0, 0U, 0) == -1);
}

static void check_shapes(void) {
  nt_spring_t under, critical, over;
  int32_t previous;
  uint16_t i;

  assert(nt_spring_to(&under, FROM, TO, 0, DURATION, 32768) == 0);
  assert(nt_spring_to(&critical, FROM, TO, 0, DURATION, 0) == 0);
  assert(nt_spring_to(&over, FROM, TO, 0, DURATION, -32768) == 0);

  /* Underdamped crosses the target somewhere before the duration (bounce is
   * real), while both non-oscillating branches stay on their side of it. */
  {
    int overshot = 0;
    for (i = 0U; i <= DURATION; i++) {
      if (nt_spring_sample(&under, i) > TO) overshot = 1;
    }
    assert(overshot);
  }
  previous = FROM;
  for (i = 0U; i <= DURATION; i++) {
    int32_t c = nt_spring_sample(&critical, i);
    assert(c >= previous && c <= TO);
    previous = c;
  }
  previous = FROM;
  for (i = 0U; i <= DURATION; i++) {
    int32_t o = nt_spring_sample(&over, i);
    assert(o >= previous && o <= TO);
    previous = o;
  }
  /* The overdamped branch is slower than critical at the same tick; the
   * underdamped one is distinguished by its overshoot (checked above), not
   * by being ahead early. */
  assert(nt_spring_sample(&over, 15U) < nt_spring_sample(&critical, 15U));
}

static void check_settle(void) {
  static const int32_t bounces[] = {32768, 0, -32768};
  size_t b;

  for (b = 0; b < sizeof(bounces) / sizeof(bounces[0]); b++) {
    nt_spring_t s;
    uint16_t i;

    assert(nt_spring_to(&s, FROM, TO, 0, DURATION, bounces[b]) == 0);
    assert(nt_spring_settled(&s) == 0);
    assert(nt_spring_sample(&s, DURATION) == TO);
    assert(nt_spring_velocity(&s, DURATION) == 0);
    assert(nt_spring_sample(&s, DURATION + 5U) == TO);
    for (i = 0U; i < DURATION; i++) nt_spring_tick(&s);
    assert(s.value_q16 == TO);
    assert(s.velocity_q16 == 0);
    assert(nt_spring_settled(&s) == 1);
    nt_spring_tick(&s);
    assert(s.value_q16 == TO && s.velocity_q16 == 0);
  }
}

static void check_retarget(void) {
  nt_spring_t s;
  int32_t v, vel, sampled;
  uint16_t i;

  assert(nt_spring_to(&s, FROM, TO, 0, DURATION, 32768) == 0);
  for (i = 0U; i < 10U; i++) nt_spring_tick(&s);
  v = s.value_q16;
  vel = s.velocity_q16;
  assert(v > FROM && v < TO && vel > 0);

  assert(nt_spring_retarget(&s, -16384, DURATION, 0) == 0);
  /* Position AND velocity survive the handover, at t=0 and in the struct. */
  assert(s.value_q16 == v);
  assert(s.velocity_q16 == vel);
  assert(nt_spring_sample(&s, 0U) == v);
  assert(nt_spring_velocity(&s, 0U) == vel);
  assert(s.elapsed == 0U && s.to_q16 == -16384);
  assert(nt_spring_settled(&s) == 0);

  sampled = nt_spring_sample(&s, 1U);
  nt_spring_tick(&s);
  assert(s.value_q16 == sampled);
  for (i = 1U; i < DURATION; i++) nt_spring_tick(&s);
  assert(s.value_q16 == -16384 && s.velocity_q16 == 0);
  assert(nt_spring_settled(&s) == 1);
  assert(nt_spring_cancel(&s) == 0);
}

static void check_determinism(void) {
  nt_spring_t a, b;
  uint16_t i;

  assert(nt_spring_to(&a, -5000, 40000, 1234, 37U, 16384) == 0);
  assert(nt_spring_to(&b, -5000, 40000, 1234, 37U, 16384) == 0);
  for (i = 0U; i <= 37U; i++) {
    assert(nt_spring_sample(&a, i) == nt_spring_sample(&b, i));
    assert(nt_spring_velocity(&a, i) == nt_spring_velocity(&b, i));
  }
  for (i = 0U; i < 9U; i++) {
    nt_spring_tick(&a);
    nt_spring_tick(&b);
  }
  assert(nt_spring_retarget(&a, -20000, 44U, -16384) == 0);
  assert(nt_spring_retarget(&b, -20000, 44U, -16384) == 0);
  for (i = 0U; i <= 44U; i++) {
    assert(nt_spring_sample(&a, i) == nt_spring_sample(&b, i));
    assert(nt_spring_velocity(&a, i) == nt_spring_velocity(&b, i));
  }
}

/* The gated script: every branch, a retarget, a cancel and a second run.
 * Return the allocation count; nothing here writes to stdout. */
static size_t gated_script(void) {
  nt_spring_t s;
  size_t sum = 0U;
  uint16_t i;

  nt_spring_to(&s, FROM, TO, 0, DURATION, 32768);
  for (i = 0U; i < DURATION; i++) {
    nt_spring_tick(&s);
    sum += (size_t)(nt_spring_sample(&s, i) & 0x7F);
  }
  nt_spring_to(&s, -1000, 10000, 77, 24U, 0);
  for (i = 0U; i < 12U; i++) nt_spring_tick(&s);
  nt_spring_retarget(&s, 5000, 30U, -32768);
  for (i = 0U; i < 30U; i++) nt_spring_tick(&s);
  nt_spring_cancel(&s);
  nt_spring_to(&s, 0, 0, 0, 8U, 0);
  for (i = 0U; i < 8U; i++) nt_spring_tick(&s);
  return sum + (size_t)s.value_q16;
}

int main(void) {
  size_t probe_allocs, allocs;
  size_t script_sum;

  printf("test_spring:\n");
  if (!nta_alloc_hook_available()) {
    printf("NAUTILUS_ALLOC_GATE_SKIPPED: %s\n", nta_alloc_hook_mechanism());
    return 77;
  }
  nta_alloc_hook_install();
  printf("  allocator hook: %s\n", nta_alloc_hook_mechanism());

  nta_alloc_hook_enable(1);
  nta_alloc_hook_reset();
  {
    void *probe = malloc(16);
    static void *volatile sink;
    sink = probe;
    if (sink) ((volatile unsigned char *)sink)[0] = 0xA5;
    free(probe);
  }
  probe_allocs = nta_alloc_hook_allocs();
  nta_alloc_hook_enable(0);
  if (probe_allocs != 1U) {
    printf("  FAILED: malloc(16) positive control counted %zu\n", probe_allocs);
    return 1;
  }
  printf("  positive control: malloc(16) counted %zu allocation\n", probe_allocs);

  nta_alloc_hook_enable(1);
  nta_alloc_hook_reset();
  script_sum = gated_script();
  allocs = nta_alloc_hook_allocs();
  nta_alloc_hook_enable(0);
  if (allocs != 0U) {
    printf("  FAILED: spring script allocated %zu time(s)\n", allocs);
    return 1;
  }
  printf("  spring script: %zu allocation(s), checksum %zu\n", allocs, script_sum);

  check_branches();
  check_shapes();
  check_settle();
  check_retarget();
  check_determinism();

  printf("NAUTILUS_ALLOC_GATE_OK mechanism=\"%s\" spring_allocs=0\n",
         nta_alloc_hook_mechanism());
  printf("NT_SPRING ok\n");
  return 0;
}
