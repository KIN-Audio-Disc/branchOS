/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "tape_start.h"

int main(void) {
    /* Test 1: Init produces a monotonically decreasing divider table */
    tape_start_t ts;
    tape_start_init(&ts, 1000);
    assert(ts.state == TAPE_START_IDLE);
    assert(ts.nco_divider_full == 1000);
    /* Divider[0] should be 5x (slow = 5000), Divider[15] should be full (1000) */
    assert(ts.nco_divider[0] == 5000);
    assert(ts.nco_divider[TAPE_START_STEPS - 1] == 1000);
    /* Monotonic decrease */
    for (uint32_t i = 1; i < TAPE_START_STEPS; i++) {
        assert(ts.nco_divider[i] <= ts.nco_divider[i - 1]);
    }

    /* Test 2: begin() starts the ramp */
    tape_start_begin(&ts);
    assert(ts.state == TAPE_START_RAMPING);
    assert(ts.step == 0);

    /* Test 3: First tick returns slow divider, arms base time */
    uint16_t div = tape_start_tick(&ts, 1000);
    assert(div == 5000); /* slowest speed */
    assert(ts.last_tick_ms == 1000);

    /* Test 4: Ramp advances with time (50 ms per step) */
    div = tape_start_tick(&ts, 1050); /* +50 ms = 1 step */
    assert(ts.step == 1);
    assert(div == ts.nco_divider[1]);
    assert(div < 5000); /* getting faster */

    /* Test 5: After all steps, state is COMPLETE */
    div = tape_start_tick(&ts, 1000 + TAPE_START_STEPS * 50); /* past end */
    assert(ts.state == TAPE_START_COMPLETE);
    assert(div == 1000); /* full speed */

    /* Test 6: Active returns true during ramp, false otherwise */
    tape_start_init(&ts, 1000);
    assert(!tape_start_active(&ts));
    tape_start_begin(&ts);
    assert(tape_start_active(&ts));
    (void)tape_start_tick(&ts, 1000);                         /* arm the base time */
    (void)tape_start_tick(&ts, 1000 + TAPE_START_STEPS * 50); /* force completion */
    assert(!tape_start_active(&ts));

    /* Test 7: Idle tick returns full divider */
    tape_start_init(&ts, 2000);
    div = tape_start_tick(&ts, 5000);
    assert(div == 2000);

    /* Test 8: NULL safety */
    tape_start_init(NULL, 1000);
    tape_start_begin(NULL);
    div = tape_start_tick(NULL, 0);
    assert(div == 0);
    assert(!tape_start_active(NULL));

    /* Test 9: Small divider edge case */
    tape_start_init(&ts, 100);
    assert(ts.nco_divider[0] == 500); /* 100 * 5 */
    assert(ts.nco_divider[TAPE_START_STEPS - 1] == 100);

    printf("test_tape_start: PASS\n");
    return 0;
}
