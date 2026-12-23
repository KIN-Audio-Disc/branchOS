/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * power_probe.h — exclusive-state power markers for bench current traces.
 *
 * The vocabulary here is LOCKED: 14 values, no sub-states, no measured numbers.
 * A marker says what the firmware was doing in the interval that ends at its
 * STIMER timestamp; the host report joins that interval to a bench CSV. Marker
 * strings follow the src/hil_markers.h convention (plain tokens, no printf),
 * but this header does not edit that file's HIL strings.
 *
 * Firmware (compile with AP510_POWER_PROBE_FIRMWARE=1) adopts the implementation
 * from power_probe.c below. The image source list is owner-gated and outside
 * this lane's contract, so adoption from the header keeps the hook sites
 * link-free. Every emitter is static inline: integer formatting into a small
 * stack buffer, one SEGGER_RTT_Write on the non-blocking up ring, no floats,
 * no printf, no allocation and no waiting. A host build gets no-op stubs.
 *
 * <stimer_us> is a DWT-derived microsecond timestamp from src/as_timing.h
 * (not a claim that a STIMER peripheral has been bound). <dwt_delta> is raw
 * DWT cycles across the measured call. Aligning device time with bench time is
 * calibration metadata in tools/power_report.py, never a hard-coded constant.
 */
#ifndef AP510_POWER_PROBE_H
#define AP510_POWER_PROBE_H

#include <stdbool.h>
#include <stdint.h>

/* Locked, exclusive state vocabulary. Numbers are part of the wire format. */
typedef enum {
    AP510_PWR_UNKNOWN = 0,
    AP510_PWR_SLEEP_WFI = 1,
    AP510_PWR_DECODE_BURST = 2,
    AP510_PWR_I2S_HALF = 3,
    AP510_PWR_I2S_FULL = 4,
    AP510_PWR_EMMC_BURST = 5,
    AP510_PWR_PSRAM_PASR_ENTER = 6,
    AP510_PWR_PSRAM_PASR_EXIT = 7,
    AP510_PWR_PANEL_FRAME = 8,
    AP510_PWR_PANEL_STATIC = 9,
    AP510_PWR_DAC_ON = 10,
    AP510_PWR_DAC_OFF = 11,
    AP510_PWR_ADC = 12,
    AP510_PWR_RADIO = 13
} ap510_power_state_t;

#define AP510_POWER_STATE_COUNT 14U

/* Locked marker and unit vocabulary. Units are tokens, never free text. */
#define AP510_POWER_MARKER "PWRM"
#define AP510_POWER_BEGIN "PWRBEGIN"
#define AP510_POWER_END "PWREND"
#define AP510_POWER_UNIT_NONE "none"
#define AP510_POWER_UNIT_CYCLES "cyc"
#define AP510_POWER_UNIT_FRAMES "frames"
#define AP510_POWER_UNIT_BYTES "bytes"
#define AP510_POWER_UNIT_EVENTS "events"

#if defined(AP510_POWER_PROBE_FIRMWARE)

#include "as_timing.h"
#include "segger_rtt.h"

/* Optional board wiring: implement this hook in board code. Four state bits
 * are state & 0x0F; strobe is asserted then released around the RTT write.
 * No pins are named here — that is a board decision, not a power decision. */
#if defined(AP510_POWER_PROBE_GPIO)
void power_probe_gpio_strobe(uint8_t state_bits, uint8_t asserted);
#endif

#else /* !AP510_POWER_PROBE_FIRMWARE */

/* Host stub: every call consumes its arguments and emits nothing. */
static inline void power_probe_mark(uint8_t state, uint32_t dwt_delta, uint32_t count,
                                    const char *unit) {
    (void)state;
    (void)dwt_delta;
    (void)count;
    (void)unit;
}

static inline void power_probe_begin(const char *scenario_id) {
    (void)scenario_id;
}
static inline void power_probe_end(const char *scenario_id) {
    (void)scenario_id;
}
static inline uint32_t power_probe_cycles_now(void) {
    return 0U;
}
static inline uint32_t power_probe_cycles_delta(uint32_t start, uint32_t end) {
    (void)start;
    (void)end;
    return 0U;
}

#endif /* AP510_POWER_PROBE_FIRMWARE */

/* One spelling for every hook site. On a host build these are all no-ops, so
 * the timing locals at a hook site are consumed rather than left unused. */
#define POWER_PROBE_MARK(state, delta, count, unit)                                                \
    power_probe_mark((uint8_t)(state), (uint32_t)(delta), (uint32_t)(count), (unit))
#define POWER_PROBE_NOW() power_probe_cycles_now()
#define POWER_PROBE_DELTA(start) power_probe_cycles_delta((start), power_probe_cycles_now())

/* MCU sleep hook (state 1 SLEEP_WFI). The shipping image has NO __WFI() site:
 * the old one was retired with the deleted legacy host, so SLEEP_WFI stays a
 * named gap by default. Enabling AP510_POWER_PROBE_WFI_SITE in a firmware
 * build compiles the guarded idle wrapper; placing it in an image is an owner
 * decision (idle point and interrupt wake sources), not a host-test claim.
 * The marker is emitted AFTER wake, because a PWRM names the interval that
 * ENDS at its timestamp. */
#if defined(AP510_POWER_PROBE_FIRMWARE) && defined(AP510_POWER_PROBE_WFI_SITE)
#define POWER_PROBE_WFI()                                                                          \
    do {                                                                                           \
        const uint32_t _pwr_wfi_start = POWER_PROBE_NOW();                                         \
        __WFI();                                                                                   \
        POWER_PROBE_MARK(AP510_PWR_SLEEP_WFI, POWER_PROBE_DELTA(_pwr_wfi_start), 1U,               \
                         AP510_POWER_UNIT_EVENTS);                                                 \
    } while (0)
#else
#define POWER_PROBE_WFI() ((void)0)
#endif

#if defined(AP510_POWER_PROBE_FIRMWARE)
/* Adopted once per translation unit. power_probe.c is not a separate image
 * source; it is guarded so it cannot be compiled twice in one TU. */
#include "power_probe.c"
#endif

#endif /* AP510_POWER_PROBE_H */
