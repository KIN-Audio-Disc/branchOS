/* SPDX-License-Identifier: BSD-3-Clause */
#include "kin_runtime.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "ble_peripheral.h"
#include "default_sketch.h"
#include "display_service.h"
#include "kdp_stream.h"
#include "nsx_mem.h"
#include "task.h"
#include "wasm_engine.h"

/* Cordio headers are not self-contained; wsf_types.h must come first. */
/* clang-format off */
#include "wsf_types.h"
#include "wsf_os.h"
#include "wsf_timer.h"
/* clang-format on */

/*
 * FreeRTOS is linked but its scheduler is never started.
 *
 * NemaGFX's HAL and WAMR's platform port both allocate through pvPortMalloc and
 * create FreeRTOS mutexes, so heap_4 and the kernel objects have to exist. They
 * work fine without a running scheduler: heap_4 is scheduler-independent, and a
 * mutex is only ever taken from this single superloop, so it can never be
 * contended and never blocks.
 *
 * The two hooks below satisfy heap_4 and tasks.c at link time. If either is
 * ever reached, something has gone badly wrong and stopping is the only honest
 * response - silently continuing after a failed allocation would corrupt the
 * renderer's state.
 *
 * Do not call vTaskStartScheduler() from this runtime. The whole reason KIN is
 * a superloop is to avoid running two schedulers against Cordio's cooperative
 * WSF port.
 */
NSX_MEM_SRAM_BSS uint8_t ucHeap[configTOTAL_HEAP_SIZE];

void vApplicationMallocFailedHook(void);
void vApplicationStackOverflowHook(TaskHandle_t task, char *name);

void vApplicationMallocFailedHook(void) {
    printf("[FATAL] FreeRTOS heap exhausted\r\n");
    for (;;) {
    }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name) {
    (void)task;
    printf("[FATAL] stack overflow in %s\r\n", (name != NULL) ? name : "?");
    for (;;) {
    }
}

#define KIN_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)
#define KIN_FRAME_EVENT 0x51U

/* Background colour used only when no sketch is loaded. */
#define KIN_FALLBACK_BACKGROUND 0x10141CFFU

static wsfTimer_t s_frame_timer;
static uint32_t s_frame_count;
static bool s_have_sketch;

/*
 * Drawn when no WASM module is loaded. Deliberately uses circle and rect so a
 * bring-up frame exercises both the panel raster and the KDP encoder: if this
 * appears on a connected client, the whole chain from draw call to wire is
 * working and any remaining problem is in the sketch.
 */
static void draw_fallback(uint32_t frame_number) {
    const int32_t sweep = (int32_t)(frame_number % 240U);

    display_service_circle(120, 120, 64, 0x36D6FFFFU);
    display_service_fill_rect(sweep - 12, 200, 24, 8, 0xFF4F8BFFU);
}

static void render_frame(void) {
    display_service_begin_frame(KIN_FALLBACK_BACKGROUND);

    if (s_have_sketch) {
        const wasm_engine_status_t status = wasm_engine_tick(KIN_FRAME_PERIOD_MS);
        if (status != WASM_ENGINE_OK) {
            /*
             * Stop calling a module that traps rather than reporting the same
             * failure 30 times a second. The fallback keeps the mirror alive so
             * the link stays observable while the sketch is fixed.
             */
            printf("[ERROR] WASM draw failed: %s; falling back\r\n", wasm_engine_last_error());
            s_have_sketch = false;
        }
    } else {
        draw_fallback(s_frame_count);
    }

    display_service_present();
    ++s_frame_count;
}

static void frame_timer_handler(wsfEventMask_t event, wsfMsgHdr_t *message) {
    (void)event;
    if ((message == NULL) || (message->event != KIN_FRAME_EVENT)) {
        return;
    }

    render_frame();
    WsfTimerStartMs(&s_frame_timer, KIN_FRAME_PERIOD_MS);
}

kin_runtime_status_t kin_runtime_init(void) {
    s_frame_count = 0U;
    s_have_sketch = false;

    if (!display_service_init()) {
        return KIN_RUNTIME_ERR_DISPLAY;
    }

    /*
     * Size chunks for the minimum ATT MTU up front. ap510_ble_init() may
     * negotiate larger later, at which point kdp_stream_set_mtu() should be
     * called; starting small is always safe, starting large is not.
     */
    kdp_stream_init(23U);

    if (wasm_engine_init()) {
        if (wasm_engine_load(g_default_sketch_wasm, g_default_sketch_wasm_size) == WASM_ENGINE_OK) {
            s_have_sketch = wasm_engine_has_module();
        } else {
            printf("[WARN] default sketch failed to load: %s\r\n", wasm_engine_last_error());
        }
    } else {
        printf("[WARN] WASM engine unavailable; using fallback frame\r\n");
    }

    if (ap510_ble_init() != AP510_BLE_OK) {
        return KIN_RUNTIME_ERR_BLE;
    }

    memset(&s_frame_timer, 0, sizeof(s_frame_timer));
    s_frame_timer.handlerId = WsfOsSetNextHandler(frame_timer_handler);
    s_frame_timer.msg.event = KIN_FRAME_EVENT;
    WsfTimerStartMs(&s_frame_timer, KIN_FRAME_PERIOD_MS);

    return KIN_RUNTIME_OK;
}

void kin_runtime_run(void) {
    for (;;) {
        ap510_ble_poll();
        ap510_ble_idle();
    }
}

uint32_t kin_runtime_frame_count(void) {
    return s_frame_count;
}
