/* test_motion.c — CTest gate for nt_motion: exact endpoints, monotonic Q16
 * samples, smoothstep midpoint, retarget continuity and bounds. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_motion.h"

int main(void) {
  nt_motion_t m;
  int32_t v;
  uint16_t i;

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
  v = nt_motion_ease_q16(0, 1000, 0, 5, NT_MOTION_SMOOTH);
  for (i = 1; i <= 5; i++) {
    int32_t next = nt_motion_ease_q16(0, 1000, i, 5, NT_MOTION_SMOOTH);
    assert(next >= v);
    v = next;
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

  /* Same inputs, same sample: no clock, no state, no drift. */
  assert(nt_motion_ease_bam16(65500, 100, 3, 7, NT_MOTION_SMOOTH) ==
         nt_motion_ease_bam16(65500, 100, 3, 7, NT_MOTION_SMOOTH));
  assert(nt_motion_ease_bam16(9, 40000, 5, 11, NT_MOTION_LINEAR) ==
         nt_motion_ease_bam16(9, 40000, 5, 11, NT_MOTION_LINEAR));

  /* Registry: init, one tween, exact settle, bounds. */
  nt_motion_init(&m);
  assert(nt_motion_value(&m, 0) == 0);
  assert(nt_motion_settled(&m, 0) == 1);
  assert(nt_motion_to(&m, 0, 4096, 4, NT_MOTION_SMOOTH) == 0);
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
