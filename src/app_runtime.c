/* SPDX-License-Identifier: BSD-3-Clause */
#include "app_runtime.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "audio_service.h"
#include "ble_peripheral.h"
#include "default_sketch.h"
#include "display_service.h"
#include "kdp_stream.h"
#include "library_manager.h"
#include "nsx_mem.h"
#include "task.h"
#include "wasm_engine.h"

/* Cordio headers are not self-contained; wsf_types.h must come first. */
/* clang-format off */
#include "wsf_types.h"
#include "wsf_os.h"
#include "wsf_timer.h"
/* clang-format on */

#define NATIVE_TASK_STACK_WORDS 1024U
#define BLE_TASK_STACK_WORDS 2048U
#define LIBRARY_TASK_STACK_WORDS 768U
#define UI_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)

/* WSF event id for the frame tick. Distinct from ble_peripheral's heartbeat. */
#define APP_FRAME_EVENT 0x51U

/* Start at the minimum ATT MTU; growing later is safe, assuming large is not. */
#define APP_INITIAL_ATT_MTU 23U

NSX_MEM_SRAM_BSS uint8_t ucHeap[configTOTAL_HEAP_SIZE];

static native_mailbox_t g_native_mailbox;
static NSX_MEM_SRAM_BSS library_manager_t g_library;
static audio_service_t g_audio;
static wsfTimer_t g_frame_timer;
static uint32_t g_frame_count;
static bool g_have_sketch;

static void native_service_task(void *context) {
    native_mailbox_t *mailbox = context;
    native_event_t event;

    for (;;) {
        bool handled_event = false;
        while (native_mailbox_pop(mailbox, &event)) {
            handled_event = true;
            /*
             * This is the native hand-off point for AUDA1777 I2S DMA, PDM DMA,
             * and USB isochronous completions. IRQ handlers only enqueue fixed
             * records; codec/DSP work runs here at high task priority.
             */
            audio_service_process_native_event(&g_audio, &event);
        }
        if (!handled_event) {
            vTaskDelay(pdMS_TO_TICKS(1U));
        }
    }
}

static void draw_fallback(uint32_t frame_number) {
    const int32_t x = (int32_t)(frame_number % (DISPLAY_WIDTH - 48U));
    const int32_t y = (int32_t)((frame_number * 2U) % (DISPLAY_HEIGHT - 48U));
    display_service_fill_rect(x, y, 48, 48, 0x36D6FFFFU);
    display_service_fill_rect((int32_t)DISPLAY_WIDTH - x - 24, (int32_t)DISPLAY_HEIGHT - y - 24, 24,
                              24, 0xFF4F8BFFU);
}

/*
 * Render one frame.
 *
 * Runs on the BLE task from a WSF timer, so display_service's KDP recording
 * and the notify callback that drains it are on the same task and the stream
 * stays single-threaded.
 */
static void render_frame(void) {
    wasm_engine_poll_debug_mailbox();
    display_service_begin_frame(0x10141CFFU);

    if (g_have_sketch) {
        const wasm_engine_status_t status = wasm_engine_tick(UI_FRAME_PERIOD_MS);
        if (status != WASM_ENGINE_OK) {
            /*
             * Stop calling a module that traps, rather than repeating the same
             * failure 30 times a second. The fallback keeps the panel and the
             * mirror alive, which keeps "is the link up?" separable from "is my
             * sketch broken?".
             */
            printf("[ERROR] WASM draw failed: %s; using fallback\r\n", wasm_engine_last_error());
            g_have_sketch = false;
        }
    } else {
        draw_fallback(g_frame_count);
    }

    display_service_present();
    ++g_frame_count;
}

static void frame_timer_handler(wsfEventMask_t event, wsfMsgHdr_t *message) {
    (void)event;
    if ((message == NULL) || (message->event != APP_FRAME_EVENT)) {
        return;
    }
    render_frame();
    WsfTimerStartMs(&g_frame_timer, UI_FRAME_PERIOD_MS);
}

/*
 * Cordio dispatch plus the frame tick.
 *
 * BLE is initialised here rather than before vTaskStartScheduler() because
 * WsfTimerInit() anchors to the FreeRTOS tick, and the radio bring-up sleeps;
 * both want a running kernel. A BLE failure is reported and the task then
 * keeps ticking frames, so the display and sketch still work on a device whose
 * radio did not come up.
 */
static void ble_task(void *context) {
    (void)context;

    kdp_stream_init(APP_INITIAL_ATT_MTU);

    const ap510_ble_status_t status = ap510_ble_init();
    if (status != AP510_BLE_OK) {
        printf("[ERROR] BLE init failed: %u; continuing without the mirror\r\n",
               (unsigned int)status);
    } else {
        printf("[INFO] BLE up; KDP mirror advertising\r\n");
    }

    memset(&g_frame_timer, 0, sizeof(g_frame_timer));
    g_frame_timer.handlerId = WsfOsSetNextHandler(frame_timer_handler);
    g_frame_timer.msg.event = APP_FRAME_EVENT;
    WsfTimerStartMs(&g_frame_timer, UI_FRAME_PERIOD_MS);

    for (;;) {
        ap510_ble_poll();
        /*
         * One tick of slack. WSF timers have millisecond resolution and the
         * frame period is 33 ms, so this paces the loop without adding
         * meaningful latency, and yields to the higher-priority native task.
         */
        vTaskDelay(1U);
    }
}

static void library_task(void *context) {
    (void)context;
    for (;;) {
        /*
         * Storage scanning and tag parsing belong here. The in-memory index is
         * already usable; a filesystem adapter will feed it without blocking
         * audio or UI tasks.
         */
        vTaskDelay(pdMS_TO_TICKS(250U));
    }
}

bool app_runtime_start(void) {
    native_mailbox_init(&g_native_mailbox);
    library_manager_init(&g_library);
    audio_service_init(&g_audio);

    if (!display_service_init()) {
        printf("[ERROR] display/GPU initialization failed\r\n");
        return false;
    }

    /*
     * A missing or broken sketch is not fatal: the fallback frame still drives
     * the panel and the KDP mirror, so the device is debuggable either way.
     */
    if (!wasm_engine_init()) {
        printf("[WARN] WAMR init failed: %s; using fallback frame\r\n", wasm_engine_last_error());
    } else if (wasm_engine_load(g_default_sketch_wasm, g_default_sketch_wasm_size) !=
               WASM_ENGINE_OK) {
        printf("[WARN] default sketch failed: %s; using fallback frame\r\n",
               wasm_engine_last_error());
    } else {
        g_have_sketch = wasm_engine_has_module();
    }

    printf("[INFO] graphics: %s, %ux%u @ %u Hz\r\n",
           display_service_gpu_enabled() ? "NemaGFX" : "software", (unsigned int)DISPLAY_WIDTH,
           (unsigned int)DISPLAY_HEIGHT, (unsigned int)DISPLAY_TARGET_FPS);
    printf("[INFO] WASM hot reload ready (two %u KiB module slots)\r\n",
           (unsigned int)(WASM_MODULE_MAX_BYTES / 1024U));

    if (xTaskCreate(native_service_task, "native", NATIVE_TASK_STACK_WORDS, &g_native_mailbox, 6U,
                    NULL) != pdPASS ||
        xTaskCreate(ble_task, "ble", BLE_TASK_STACK_WORDS, NULL, 4U, NULL) != pdPASS ||
        xTaskCreate(library_task, "library", LIBRARY_TASK_STACK_WORDS, NULL, 1U, NULL) != pdPASS) {
        printf("[ERROR] RTOS task creation failed\r\n");
        return false;
    }

    printf("[INFO] application runtime starting\r\n");
    vTaskStartScheduler();
    return false;
}

native_mailbox_t *app_runtime_native_mailbox(void) {
    return &g_native_mailbox;
}

uint32_t app_runtime_frame_count(void) {
    return g_frame_count;
}

void vApplicationMallocFailedHook(void) {
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name) {
    (void)task;
    printf("[FATAL] stack overflow: %s\r\n", name == NULL ? "<unknown>" : name);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}
