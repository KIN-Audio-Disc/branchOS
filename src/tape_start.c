/* SPDX-License-Identifier: BSD-3-Clause */
#include "tape_start.h"

#include <stddef.h>

/*
 * Linear NCO divider ramp from 5x to 1x over TAPE_START_RAMP_MS.
 *
 *   nco_divider[i] = full * (5 * (STEPS - 1) - i * 4) / (STEPS - 1)
 *
 * The multiply happens before the integer division, so every step advances
 * and the early steps are not flattened: step 0 is the slowest (5x), step 15
 * is nominal (1x), and the table is deterministic and monotonic throughout.
 * Multipliers above 5x for a large `full_divider` saturate at UINT16_MAX
 * instead of wrapping.
 */

static uint16_t ramp_value(uint16_t full_divider, uint8_t step) {
    const uint32_t numerator =
        (uint32_t)full_divider *
        (TAPE_START_SLOW_MULT * (TAPE_START_STEPS - 1u) - (uint32_t)step * 4u);
    uint32_t value = numerator / (TAPE_START_STEPS - 1u);

    if (value > UINT16_MAX) {
        value = UINT16_MAX;
    }
    return (uint16_t)value;
}

void tape_start_init(tape_start_t *ts, uint16_t full_divider) {
    if (ts == NULL) {
        return;
    }

    ts->state = TAPE_START_IDLE;
    ts->step = 0u;
    ts->nco_divider_full = full_divider;
    ts->last_tick_ms = 0u;

    for (uint8_t i = 0u; i < TAPE_START_STEPS; i++) {
        ts->nco_divider[i] = ramp_value(full_divider, i);
    }
}

void tape_start_begin(tape_start_t *ts) {
    if (ts == NULL) {
        return;
    }

    ts->state = TAPE_START_RAMPING;
    ts->step = 0u;
    ts->last_tick_ms = 0u;
}

uint16_t tape_start_tick(tape_start_t *ts, uint32_t now_ms) {
    if (ts == NULL) {
        return 0u;
    }

    if (ts->state == TAPE_START_RAMPING) {
        if (ts->last_tick_ms == 0u) {
            /* First tick arms the base time without advancing the ramp. */
            ts->last_tick_ms = now_ms;
        } else if (now_ms > ts->last_tick_ms) {
            const uint32_t elapsed = now_ms - ts->last_tick_ms;
            const uint32_t steps = elapsed / TAPE_START_STEP_MS;

            if (steps > 0u) {
                ts->last_tick_ms = now_ms;
                if ((uint32_t)ts->step + steps >= TAPE_START_STEPS) {
                    ts->state = TAPE_START_COMPLETE;
                } else {
                    ts->step = (uint8_t)((uint32_t)ts->step + steps);
                }
            }
        }
    }

    if (ts->state == TAPE_START_RAMPING) {
        return ts->nco_divider[ts->step];
    }
    return ts->nco_divider_full;
}

bool tape_start_active(const tape_start_t *ts) {
    return (ts != NULL) && (ts->state == TAPE_START_RAMPING);
}
