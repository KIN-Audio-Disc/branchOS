/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_runtime.c — the boot entry and the UI cadence accessor.
 *
 * WHAT MOVED WHERE. Before the layer split this file was all three layers at
 * once: the service inits, the native/library/UI tasks, the WASM sketch runtime
 * and the FreeRTOS heap. Now:
 *
 *   services + the 250 ms accessor     src/system_tasks.c
 *   the sketch runtime, the frame       src/ui_source_*.c
 *   boot + both timer setups            here
 *   the frame counter and dispatch      rust/rtic-pilot (step 5b)
 *
 * The frame PERIOD stays in C (DISPLAY_TARGET_FPS) and configures SysTick
 * through creative_runtime_ui_frame_period_ms(): one cadence authority, not a
 * second hardcoded divider. The frame COUNTER is Rust static state, advanced
 * by the RTIC task bound to the SysTick exception.
 *
 * creative_runtime_start() is unchanged as a contract: main() calls it once
 * and boots with the same services, [ERROR] lines and boot log order. Step 5b
 * no longer starts the FreeRTOS scheduler; no C task remains to run it.
 */
#include "creative_runtime.h"

#include <stdint.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "am_mcu_apollo.h"
#include "display_service.h"
#include "system_tasks.h"
#include "ui_source.h"

/* Declared in rust/rtic-pilot/include/rtic_bridge.h, which cannot be included
 * here: that header pulls audio_service.h -> i2s_out.h, whose register macros
 * collide with the Apollo510L device header under -Werror. The definition and
 * the cadence authority stay in src/system_tasks.c. */
extern uint32_t system_tasks_library_period_ms(void);

#define UI_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)
#define STIMER_TICKS_PER_SECOND 32768U

/* Step 5b: the only UI cadence authority. SysTick is configured from this
 * value below; the Rust task bound to the SysTick exception advances the frame
 * counter and calls ui_source_tick(). No tick hook or divider remains. */
uint32_t creative_runtime_ui_frame_period_ms(void) {
    return UI_FRAME_PERIOD_MS;
}

/* SysTick is a core exception, so it has no Ambiq HAL: CMSIS SysTick_Config
 * is the vendor-supported API. The vector (vendor/startup/startup_gcc.c:230)
 * is redirected to RTIC's generated SysTick handler by the link-time wrap in
 * CMakeLists.txt; this wrapper is the C side of that redirect. CMSIS defines
 * `SysTick` as a struct-pointer macro, so the Rust symbol is named with an
 * assembler label rather than a C identifier. */
extern void ap510_rtic_systick_task(void) __asm__("SysTick");

// NOLINTNEXTLINE(bugprone-reserved-identifier) -- GNU ld --wrap ABI
void __wrap_SysTick_Handler(void) {
    ap510_rtic_systick_task();
}

/* Priority 5 matches the RTIC ui hardware task's static priority. SysTick_Config
 * programs the lowest priority; override it so the BASEPRI ceiling is honest. */
#define UI_RTIC_PRIORITY 5U

/* STimer compare0: the ~4 Hz library/housekeeping cadence. The vendored
 * am_hal_stimer.h (5.2.0 in vendor/) is the API; am_hal_ctimer exists only in
 * older Apollo2/3 trees and is not part of this SDK. No raw STimer register is
 * written and no HAL source is edited. */
static bool library_timer_start(void) {
    const uint32_t period_ms = system_tasks_library_period_ms();
    uint32_t delta = (period_ms * STIMER_TICKS_PER_SECOND) / 1000U;

    if (period_ms == 0U) {
        return false;
    }
    if (delta < AM_HAL_STIMER_MIN_DELTA) {
        delta = AM_HAL_STIMER_MIN_DELTA;
    }

    (void)am_hal_stimer_config(AM_HAL_STIMER_XTAL_32KHZ | AM_HAL_STIMER_CFG_COMPARE_A_ENABLE |
                               AM_HAL_STIMER_CFG_RUN);
    am_hal_stimer_int_clear(AM_HAL_STIMER_INT_COMPAREA);
    if (am_hal_stimer_compare_delta_set(0U, delta) != AM_HAL_STATUS_SUCCESS) {
        return false;
    }
    am_hal_stimer_int_enable(AM_HAL_STIMER_INT_COMPAREA);

    /* IRQ 100 is vector 100 in vendor/startup/startup_gcc.c:335; the strong
     * Rust am_stimer_cmpr0_isr becomes its target at link time. */
    NVIC_ClearPendingIRQ(STIMER_CMPR0_IRQn);
    NVIC_SetPriority(STIMER_CMPR0_IRQn, 2U); /* RTIC library priority 2 */
    NVIC_EnableIRQ(STIMER_CMPR0_IRQn);
    return true;
}

static bool ui_timer_start(void) {
    const uint32_t period_ms = creative_runtime_ui_frame_period_ms();

    if (period_ms == 0U || SystemCoreClock == 0U) {
        return false;
    }
    if (SysTick_Config((SystemCoreClock / 1000U) * period_ms) != 0U) {
        return false;
    }
    NVIC_SetPriority(SysTick_IRQn, UI_RTIC_PRIORITY);
    return true;
}

bool creative_runtime_start(void) {
    if (!system_tasks_start()) {
        return false;
    }

    if (!library_timer_start()) {
        printf("[ERROR] RTIC pilot STimer compare0 setup failed\r\n");
        return false;
    }

    if (!ui_source_init()) {
        return false;
    }

    if (!ui_timer_start()) {
        printf("[ERROR] RTIC pilot SysTick setup failed\r\n");
        return false;
    }

    printf("[INFO] creative runtime starting\r\n");
    return true;
}

native_mailbox_t *creative_runtime_native_mailbox(void) {
    /* Kept because creative_runtime.h declares it and callers outside this file
     * may hold it; the mailbox itself is the service layer's now. */
    return system_tasks_native_mailbox();
}
