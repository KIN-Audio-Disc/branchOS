/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_runtime.c — the boot entry and the UI cadence accessor.
 *
 * WHAT MOVED WHERE. Before the layer split this file was all three layers at
 * once: the service inits, the native/library/UI tasks, the WASM sketch runtime
 * and the FreeRTOS heap. Now:
 *
 *   services + the remaining USB task   src/system_tasks.c
 *   the sketch runtime, the frame       src/ui_source_*.c
 *   boot + the 30 Hz period accessor    here
 *   the frame counter and dispatch      rust/rtic-pilot (step 5a)
 *
 * The frame PERIOD stays in C (DISPLAY_TARGET_FPS) and is read by the Rust UI
 * divider through creative_runtime_ui_frame_period_ms(): one cadence authority,
 * not a second hardcoded divider. The frame COUNTER is Rust static state.
 *
 * creative_runtime_start() is unchanged as a contract: main() calls it once
 * and boots with the same services, [ERROR] lines and boot log order. The
 * scheduler still starts because the USB task remains FreeRTOS in step 5a.
 */
#include "creative_runtime.h"

#include <stdint.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "display_service.h"
#include "system_tasks.h"
#include "task.h"
#include "ui_source.h"

#define UI_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)

/* Step 5a: the only UI cadence authority. The Rust hardware task reads this
 * instead of hardcoding a divider; the tick source itself is TEMPORARY and is
 * recorded in docs/RTIC_PILOT_ADR.md. */
uint32_t creative_runtime_ui_frame_period_ms(void) {
    return UI_FRAME_PERIOD_MS;
}

bool creative_runtime_start(void) {
    if (!system_tasks_start()) {
        return false;
    }

    if (!ui_source_init()) {
        return false;
    }

    printf("[INFO] creative runtime starting\r\n");
    vTaskStartScheduler();
    return false;
}

native_mailbox_t *creative_runtime_native_mailbox(void) {
    /* Kept because creative_runtime.h declares it and callers outside this file
     * may hold it; the mailbox itself is the service layer's now. */
    return system_tasks_native_mailbox();
}
