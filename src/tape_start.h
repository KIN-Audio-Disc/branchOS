/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef TAPE_START_H
#define TAPE_START_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Tape-start effect.
 *
 * Playback begins at 5x speed (pitch and speed together, via the I2S master
 * clock NCO divider) and ramps linearly down to 1x over 800 ms, like a
 * turntable coming up to speed. The effect is driven by a precomputed table
 * of 16 divider values, one 50 ms step each, so the whole ramp is integer-only
 * and deterministic.
 */

#define TAPE_START_STEPS 16u
#define TAPE_START_STEP_MS 50u
#define TAPE_START_RAMP_MS (TAPE_START_STEPS * TAPE_START_STEP_MS)

/* Slowest step: 5x nominal. Ramp covers [5x, 1x] over TAPE_START_RAMP_MS. */
#define TAPE_START_SLOW_MULT 5u

typedef enum {
    TAPE_START_IDLE = 0,
    TAPE_START_RAMPING,
    TAPE_START_COMPLETE,
} tape_start_state_t;

typedef struct {
    tape_start_state_t state;
    uint8_t step;                           /* current table index while ramping */
    uint16_t nco_divider_full;              /* nominal (1x) NCO divider */
    uint16_t nco_divider[TAPE_START_STEPS]; /* precomputed ramp, slow -> fast */
    uint32_t last_tick_ms;                  /* base time for the current step */
} tape_start_t;

/* Builds the ramp table for `full_divider` and parks the state in IDLE. */
void tape_start_init(tape_start_t *ts, uint16_t full_divider);

/* Restarts the ramp from the slowest step. Safe while IDLE or COMPLETE. */
void tape_start_begin(tape_start_t *ts);

/*
 * Advances the ramp and returns the NCO divider to use now.
 *
 * IDLE / COMPLETE return the full (1x) divider. The first RAMPING tick only
 * arms the base time; subsequent ticks advance one step per 50 ms elapsed.
 */
uint16_t tape_start_tick(tape_start_t *ts, uint32_t now_ms);

/* True while the ramp is in progress. */
bool tape_start_active(const tape_start_t *ts);

#ifdef __cplusplus
}
#endif

#endif /* TAPE_START_H */
