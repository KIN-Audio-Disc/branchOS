/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_runtime.c — the boot entry and the UI task; the UI itself lives
 * behind ui_source.h.
 *
 * WHAT MOVED WHERE, and why the file still exists. Before the layer split this
 * file was all three layers at once: the service inits, the native/library/UI
 * tasks, the WASM sketch runtime and the FreeRTOS heap. Now:
 *
 *   services + `native` + `library` tasks   src/system_tasks.c
 *   the sketch runtime, the frame contents  src/ui_source_legacy.c
 *   the boot entry + the UI task loop       here
 *
 * The UI task loop is here rather than in either UI source because the frame
 * PERIOD and the frame COUNTER are the scheduler's, not a source's: one task,
 * one cadence, one counter, and a source cannot disagree with the scheduler
 * about how often it is asked to produce a frame (ui_source.h states the same
 * rule from the other side). Everything inside one frame is ui_source_tick().
 *
 * creative_runtime_start() is unchanged as a contract: main() calls it once and
 * the default image behaves as it did — same services, same priorities, same
 * [ERROR] lines, same 30 Hz frames, same boot log order.
 */
#include "creative_runtime.h"

#include <stdint.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "display_service.h"
#include "system_tasks.h"
#include "task.h"
#include "ui_source.h"

#define UI_TASK_STACK_WORDS 1536U
#define UI_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)

/* The one task that asks the UI source for frames. `context` is unused: the
 * source is a link-time choice (AP510_UI_SOURCE), not a runtime one, so there
 * is nothing to hand it. */
static void ui_task(void *context) {
    (void)context;
    TickType_t last_wake = xTaskGetTickCount();
    uint32_t frame_number = 0U;

    for (;;) {
        ui_source_tick(frame_number);
        ++frame_number;
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(UI_FRAME_PERIOD_MS));
    }
}

bool creative_runtime_start(void) {
    if (!system_tasks_start()) {
        return false;
    }

    if (!ui_source_init()) {
        return false;
    }

    if (xTaskCreate(ui_task, "ui", UI_TASK_STACK_WORDS, NULL, 3U, NULL) != pdPASS) {
        printf("[ERROR] RTOS task creation failed\r\n");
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
