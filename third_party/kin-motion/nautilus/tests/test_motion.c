/* test_motion.c — CTest gate for nt_motion: exact endpoints, monotonic Q16
 * samples, smoothstep midpoint, retarget continuity and bounds. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_motion.h"

/* One row per shipped curve: LINEAR, SMOOTH, CUBIC_IN, CUBIC_OUT,
 * CUBIC_IN_OUT. The midpoint is the exact Q16 value at t=0.5. */
typedef struct {
  uint8_t curve;
  int32_t midpoint;
} curve_row;

static const curve_row g_curves[] = {
  {NT_MOTION_LINEAR, 32768},
  {NT_MOTION_SMOOTH, 32768},
  {NT_MOTION_CUBIC_IN, 8192},     /* 0.125 = 8192/65536 */
  {NT_MOTION_CUBIC_OUT, 57344},   /* 0.875 = 57344/65536 */
  {NT_MOTION_CUBIC_IN_OUT, 32768} /* 0.5 */
};

#define CURVE_COUNT (sizeof(g_curves) / sizeof(g_curves[0]))

int main(void) {
  nt_motion_t m;
  int32_t v;
  uint16_t i;
  size_t c;

  /* Pure sampler: exact ends, monotone in between, smooth midpoint. */
  assert(nt_motion_ease_q16(0, 65536, 0, 10, NT_MOTION_LINEAR) == 0);
  assert(nt_motion_ease_q16(0, 65536, 10, 10, NT_MOTION_LINEAR) == 65536);
  assert(nt_motion_ease_q16(0, 65536, 11, 10, NT_MOTION_LINEAR) == 65536);
  assert(nt_motion_ease_q16(100, -100, 0, 8, NT_MOTION_SMOOTH) == 100);
  assert(nt_motion_ease_q16(100, -100, 8, 8, NT_MOTION_SMOOTH) == -100);
  assert(nt_motion_ease_q16(0, 65536, 32768, 65535, NT_MOTION_SMOOTH) > 30000);
  assert(nt_motion_ease_q16(0, 65536, 32768, 65535, NT_MOTION_SMOOTH) < 36000);
  v = nt_motion_ease_q16(0, 1000, 0, 5, NT_MOTION_LINEAR);
  for (i = 1; i <= 5; i++) {
    int32_t next = nt_motion_ease_q16(0, 1000, i, 5, NT_MOTION_LINEAR);
    assert(next >= v);
    v = next;
  }
  /* Every curve: exact ends, time clamp, monotone interiors, exact midpoint.
   * This is the whole five-curve contract in one table-driven loop. */
  for (c = 0; c < CURVE_COUNT; c++) {
    uint8_t curve = g_curves[c].curve;
    assert(nt_motion_ease_q16(100, 900, 0, 10, curve) == 100);
    assert(nt_motion_ease_q16(100, 900, 10, 10, curve) == 900);
    assert(nt_motion_ease_q16(100, 900, 11, 10, curve) == 900);
    assert(nt_motion_ease_q16(0, 65536, 32768, 65535, curve) ==
           g_curves[c].midpoint);
    v = nt_motion_ease_q16(0, 1000, 0, 12, curve);
    for (i = 1; i <= 12; i++) {
      int32_t next = nt_motion_ease_q16(0, 1000, i, 12, curve);
      assert(next >= v);
      v = next;
    }
    /* A descending tween is monotone the other way, with the same endpoints. */
    v = nt_motion_ease_q16(1000, 0, 0, 12, curve);
    for (i = 1; i <= 12; i++) {
      int32_t next = nt_motion_ease_q16(1000, 0, i, 12, curve);
      assert(next <= v);
      v = next;
    }
  }

  /* Unknown ids fall back to LINEAR, not to a fourth shape or a refusal. */
  for (i = 0; i <= 8; i++) {
    assert(nt_motion_ease_q16(-1000, 3000, i, 8, 77U) ==
           nt_motion_ease_q16(-1000, 3000, i, 8, NT_MOTION_LINEAR));
    assert(nt_motion_ease_q16(-1000, 3000, i, 8, 5U) ==
           nt_motion_ease_q16(-1000, 3000, i, 8, NT_MOTION_LINEAR));
  }

  /* BAM16: the 65500 -> 100 gap is +136 across zero, never -65400. */
  assert(nt_motion_ease_bam16(65500, 100, 0, 4, NT_MOTION_LINEAR) == 65500);
  assert(nt_motion_ease_bam16(65500, 100, 1, 4, NT_MOTION_LINEAR) == 65534);
  assert(nt_motion_ease_bam16(65500, 100, 2, 4, NT_MOTION_LINEAR) == 32);
  assert(nt_motion_ease_bam16(65500, 100, 3, 4, NT_MOTION_LINEAR) == 66);
  assert(nt_motion_ease_bam16(65500, 100, 4, 4, NT_MOTION_LINEAR) == 100);
  assert(nt_motion_ease_bam16(65500, 100, 9, 4, NT_MOTION_LINEAR) == 100);
  assert(nt_motion_ease_bam16(65500, 65500, 2, 4, NT_MOTION_SMOOTH) == 65500);

  /* The reverse trip takes the other short path: -136, midpoint 32 again. */
  assert(nt_motion_ease_bam16(100, 65500, 1, 4, NT_MOTION_LINEAR) == 66);
  assert(nt_motion_ease_bam16(100, 65500, 2, 4, NT_MOTION_LINEAR) == 32);
  assert(nt_motion_ease_bam16(100, 65500, 4, 4, NT_MOTION_LINEAR) == 65500);
  assert(nt_motion_ease_bam16(100, 65500, 2, 4, NT_MOTION_SMOOTH) == 32);
  assert(nt_motion_ease_bam16(100, 65500, 1, 4, NT_MOTION_SMOOTH) == 78);

  /* Exact half a turn folds backwards; zero duration clamps to the target. */
  assert(nt_motion_ease_bam16(0, 32768, 2, 2, NT_MOTION_LINEAR) == 32768);
  assert(nt_motion_ease_bam16(0, 32768, 1, 2, NT_MOTION_LINEAR) == 49152);
  assert(nt_motion_ease_bam16(100, 65500, 0, 0, NT_MOTION_LINEAR) == 65500);
  assert(nt_motion_ease_bam16(65500, 100, 2, 5, 77) ==
         nt_motion_ease_bam16(65500, 100, 2, 5, NT_MOTION_LINEAR));

  /* The shortest path is curve-independent: BAM16 still crosses zero at the
   * midpoint for all five curves, and still lands exactly on both ends. */
  for (c = 0; c < CURVE_COUNT; c++) {
    uint8_t curve = g_curves[c].curve;
    int32_t mid = nt_motion_ease_bam16(65500, 100, 2, 4, curve);
    /* The unwrapped trip is 65500 -> 65636 (+136). A nonlinear curve need
     * not land on the linear midpoint 32, but it must be a point on that
     * short trip, never the 65400-step long way around. */
    assert(nt_motion_ease_bam16(65500, 100, 0, 4, curve) == 65500);
    assert(mid == (uint16_t)nt_motion_ease_q16(65500, 65636, 2, 4, curve));
    assert(mid >= 65500 || mid <= 100);
    assert(nt_motion_ease_bam16(65500, 100, 4, 4, curve) == 100);
    assert(nt_motion_ease_bam16(65500, 100, 9, 4, curve) == 100);
    assert(nt_motion_ease_bam16(100, 65500, 2, 4, curve) ==
           (uint16_t)nt_motion_ease_q16(100, -36, 2, 4, curve));
    assert(NT_MOTION_CUBIC_IN == 2U && NT_MOTION_CUBIC_OUT == 3U &&
           NT_MOTION_CUBIC_IN_OUT == 4U);
  }

  /* Same inputs, same sample: no clock, no state, no drift. */
  assert(nt_motion_ease_bam16(65500, 100, 3, 7, NT_MOTION_SMOOTH) ==
         nt_motion_ease_bam16(65500, 100, 3, 7, NT_MOTION_SMOOTH));
  assert(nt_motion_ease_bam16(9, 40000, 5, 11, NT_MOTION_LINEAR) ==
         nt_motion_ease_bam16(9, 40000, 5, 11, NT_MOTION_LINEAR));

  /* Registry: init, one tween, exact settle, bounds. */
  nt_motion_init(&m);
  assert(nt_motion_value(&m, 0) == 0);
  assert(nt_motion_settled(&m, 0) == 1);
  assert(nt_motion_to(&m, 0, 4096, 4, NT_MOTION_CUBIC_IN_OUT) == 0);
  assert(nt_motion_settled(&m, 0) == 0);
  assert(nt_motion_to(&m, NT_MOTION_SLOTS, 1, 1, NT_MOTION_LINEAR) == -1);
  assert(nt_motion_to(&m, 0, 1, 0, NT_MOTION_LINEAR) == -1);
  for (i = 0; i < 4; i++) nt_motion_tick(&m);
  assert(nt_motion_value(&m, 0) == 4096);
  assert(nt_motion_settled(&m, 0) == 1);
  nt_motion_tick(&m);
  assert(nt_motion_value(&m, 0) == 4096); /* stays put */

  /* Retarget continues from the current value, never from the old origin. */
  assert(nt_motion_to(&m, 1, 1024, 4, NT_MOTION_LINEAR) == 0);
  nt_motion_tick(&m);
  v = nt_motion_value(&m, 1);
  assert(v > 0 && v < 1024);
  assert(nt_motion_to(&m, 1, -1024, 4, NT_MOTION_LINEAR) == 0);
  assert(nt_motion_value(&m, 1) == v);
  for (i = 0; i < 4; i++) nt_motion_tick(&m);
  assert(nt_motion_value(&m, 1) == -1024);
  assert(nt_motion_cancel(&m, 1) == 0);
  assert(nt_motion_cancel(&m, NT_MOTION_SLOTS) == -1);

  printf("NT_MOTION ok\n");
  return 0;
}
