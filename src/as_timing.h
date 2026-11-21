/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * as_timing.h — header-only timestamps for the AS/WAMR presentation path.
 *
 * Firmware (AP510_AS_BRIDGE_FIRMWARE, or an explicit
 * AP510_AS_TIMING_FIRMWARE): use the Cortex-M55 DWT cycle counter. Trace and
 * CYCCNT are enabled here and probed by reading twice around a short spin; if
 * the counter does not advance, now() returns 0 and freq_hz() reports 0.
 *
 * Host: use CLOCK_MONOTONIC with a 1 MHz "cycle" scale, so one cycle is one
 * microsecond and elapsed_us() stays meaningful without a device clock.
 *
 * The core clock is never guessed. AP510_CORE_CLOCK_HZ from the build wins;
 * otherwise CMSIS SystemCoreClock is used when the device header is present;
 * otherwise the frequency is unknown (0). Microseconds are computed only when
 * both a running counter and a non-zero frequency are available.
 */
#ifndef AP510_AS_TIMING_H
#define AP510_AS_TIMING_H

#include <stdbool.h>
#include <stdint.h>

#if defined(AP510_AS_BRIDGE_FIRMWARE) ||                                                           \
    (defined(AP510_AS_TIMING_FIRMWARE) && AP510_AS_TIMING_FIRMWARE)
#define AP510_AS_TIMING_IS_FIRMWARE 1
/* This target header supplies DWT/CoreDebug and SystemCoreClock. */
#include "apollo510L.h"
#else
#define AP510_AS_TIMING_IS_FIRMWARE 0
#include <time.h>
#endif

static inline void ap510_as_timing_spin(void) {
    volatile uint32_t i;

    for (i = 0U; i < 64U; ++i) {
#if defined(__NOP)
        __NOP();
#endif
    }
}

static inline bool ap510_as_timing_counter_ready(void) {
#if AP510_AS_TIMING_IS_FIRMWARE && defined(DWT) && defined(CoreDebug) &&                           \
    defined(DWT_CTRL_CYCCNTENA_Msk) && defined(CoreDebug_DEMCR_TRCENA_Msk)
    static int8_t ready = -1; /* -1 untested, 0 unavailable, 1 running */

    if (ready < 0) {
        uint32_t first;
        uint32_t second;

        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CYCCNT = 0U;
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        first = DWT->CYCCNT;
        ap510_as_timing_spin();
        second = DWT->CYCCNT;
        ready = ((DWT->CTRL & DWT_CTRL_CYCCNTENA_Msk) != 0U && second != first) ? 1 : 0;
    }
    return ready == 1;
#else
    return true;
#endif
}

static inline uint32_t ap510_as_timing_now_cycles(void) {
#if AP510_AS_TIMING_IS_FIRMWARE
    if (!ap510_as_timing_counter_ready()) {
        return 0U;
    }
#if defined(DWT) && defined(DWT_CTRL_CYCCNTENA_Msk)
    return DWT->CYCCNT;
#else
    return 0U;
#endif
#else
    struct timespec ts;

#if defined(CLOCK_MONOTONIC)
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0U;
    }
#else
    if (timespec_get(&ts, TIME_UTC) != TIME_UTC) {
        return 0U;
    }
#endif
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL);
#endif
}

static inline uint32_t ap510_as_timing_freq_hz(void) {
    if (!ap510_as_timing_counter_ready()) {
        return 0U;
    }
#if defined(AP510_CORE_CLOCK_HZ)
    return (uint32_t)(AP510_CORE_CLOCK_HZ);
#elif AP510_AS_TIMING_IS_FIRMWARE && defined(SYSTEM_APOLLO510L_H)
    return SystemCoreClock;
#elif !AP510_AS_TIMING_IS_FIRMWARE
    return 1000000U;
#else
    return 0U;
#endif
}

/* 32-bit counter wrap is intentional and handled by unsigned subtraction. */
static inline uint32_t ap510_as_timing_elapsed_cycles(uint32_t start, uint32_t end) {
    return (uint32_t)(end - start);
}

static inline uint32_t ap510_as_timing_elapsed_us(uint32_t start, uint32_t end) {
    const uint32_t hz = ap510_as_timing_freq_hz();

    if (hz == 0U) {
        return 0U;
    }
    return (uint32_t)(((uint64_t)ap510_as_timing_elapsed_cycles(start, end) * 1000000ULL) /
                      (uint64_t)hz);
}

#endif /* AP510_AS_TIMING_H */
