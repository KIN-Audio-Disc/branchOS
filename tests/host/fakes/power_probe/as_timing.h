/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * as_timing.h — host shim for src/power_probe.h's firmware-mode timing path.
 *
 * src/as_timing.h reads the Cortex-M55 DWT when
 * AP510_AS_UI_FIRMWARE / AP510_AS_TIMING_FIRMWARE is set. A host test that
 * compiles AP510_POWER_PROBE_FIRMWARE puts this directory FIRST on its include
 * path, so power_probe.c's `ap510_as_timing_*` calls resolve to a deterministic
 * test-owned cycle counter instead of DWT registers. The guard matches the real
 * header: `#include "as_timing.h"` from src/power_probe.h searches src/ first,
 * so the shim must claim AP510_AS_TIMING_H before that include runs. No board
 * or clock claim.
 */
#ifndef AP510_AS_TIMING_H
#define AP510_AS_TIMING_H

#include <stdint.h>

/* Owned by the test TU. Advancing it between POWER_PROBE_NOW() and
 * POWER_PROBE_MARK() produces an exact, predictable <stimer_us> and dwt_delta. */
extern uint32_t g_power_probe_fake_cycles;
extern uint32_t g_power_probe_fake_wfi;

/* Simulated WFI dwell: the host has no Cortex-M55, so the guarded
 * POWER_PROBE_WFI() hook advances the fake cycle counter in the fake wait
 * instead of executing an actual wait-for-interrupt instruction. */
#ifndef __WFI
#define __WFI()                                                                                    \
    do {                                                                                           \
        g_power_probe_fake_wfi++;                                                                  \
        g_power_probe_fake_cycles += 12U;                                                          \
    } while (0)
#endif

static inline uint32_t ap510_as_timing_now_cycles(void) {
    return g_power_probe_fake_cycles;
}

static inline uint32_t ap510_as_timing_elapsed_cycles(uint32_t start, uint32_t end) {
    return (uint32_t)(end - start);
}

/* 1 MHz: one cycle is one microsecond on this host fake. */
static inline uint32_t ap510_as_timing_freq_hz(void) {
    return 1000000U;
}

#endif /* AP510_AS_TIMING_H */
