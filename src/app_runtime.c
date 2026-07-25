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
#include "kin_input.h"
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

/*
 * The KIN scene: a cover-flow strip and a ring position indicator, driven by
 * the encoder the client sends over kin_input.
 *
 * This is drawn by the device, not the client. The client only receives KDP
 * primitives and renders them, so what you see on the phone is genuinely the
 * device's UI - which is the whole point of the mirror, and makes the round
 * trip obvious: turn the ring, and the strip you see moved because the device
 * moved it.
 *
 * Deliberately built from rects and circles only. Those are the primitives that
 * rasterise both on the panel and on a client, so the two always agree.
 */
static void draw_kin_scene(void) {
    const uint16_t count = kin_input_item_count();
    const uint16_t selection = kin_input_selection();
    const bool pressed = kin_input_pressed();

    const int32_t centre_x = (int32_t)DISPLAY_WIDTH / 2;
    const int32_t strip_y = 96;
    const int32_t tile = 44;
    const int32_t gap = 12;

    /* Cover-flow strip: the selected tile is centred and larger, neighbours
     * fall away either side. Three each way is all that fits at 240 px. */
    for (int32_t offset = -3; offset <= 3; ++offset) {
        const int32_t distance = (offset < 0) ? -offset : offset;
        const int32_t size = tile - (distance * 8);
        if (size <= 0) {
            continue;
        }

        const int32_t x = centre_x + offset * (tile + gap) - size / 2;
        const int32_t y = strip_y - size / 2;

        /* Neighbours dim with distance so the selection reads at a glance. */
        static const uint32_t shades[4] = {
            0xF5F7FAFFU, 0x9AA6B2FFU, 0x5A6672FFU, 0x333C45FFU};
        display_service_fill_rect(x, y, size, size, shades[distance]);
    }

    /* Selection underline, fixed at the centre because the strip moves, not it. */
    display_service_fill_rect(centre_x - tile / 2, strip_y + tile, tile, 3, 0x36D6FFFFU);

    /*
     * Ring position. The dot orbits with the raw encoder position rather than
     * the selection, so it keeps turning smoothly through a wrap instead of
     * snapping back to the start.
     */
    const int32_t ring_y = 176;
    const int32_t ring_radius = 34;
    display_service_circle(centre_x, ring_y, ring_radius, 0x1B2027FFU);
    display_service_circle(centre_x, ring_y, ring_radius - 6, 0x10141CFFU);

    /*
     * Integer sine/cosine by quadrant lookup. A float sinf() here would pull in
     * libm and cost more than this whole scene; 16 positions round the ring is
     * finer than the display can show at r=28.
     */
    static const int32_t kSin16[16] = {0,   98,  181, 236, 256, 236, 181, 98,
                                       0,   -98, -181, -236, -256, -236, -181, -98};
    const int32_t steps = 16;
    const int32_t position = kin_input_encoder_position();
    int32_t index = position % steps;
    if (index < 0) {
        index += steps;
    }
    const int32_t sin_q8 = kSin16[index];
    const int32_t cos_q8 = kSin16[(index + 4) % steps];
    const int32_t orbit = ring_radius - 3;
    const int32_t dot_x = centre_x + (cos_q8 * orbit) / 256;
    const int32_t dot_y = ring_y + (sin_q8 * orbit) / 256;

    display_service_circle(dot_x, dot_y, pressed ? 8 : 5, pressed ? 0xFFFFFFFFU : 0x36D6FFFFU);

    /* Progress bar: how far through the list the selection sits. */
    const int32_t bar_width = 160;
    const int32_t bar_x = centre_x - bar_width / 2;
    display_service_fill_rect(bar_x, 220, bar_width, 2, 0x2A313AFFU);
    if (count > 1U) {
        const int32_t filled = (bar_width * (int32_t)selection) / (int32_t)(count - 1U);
        display_service_fill_rect(bar_x, 220, filled, 2, 0x36D6FFFFU);
    }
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
        draw_kin_scene();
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
    kin_input_init();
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
    /*
     * The KIN scene is the product UI and is drawn natively. WAMR still comes
     * up so a sketch can be hot-reloaded over the debug mailbox and take over
     * rendering, but nothing is auto-loaded - otherwise the demo sketch would
     * mask the real interface on every boot.
     *
     * Native or WASM makes no difference to the mirror: both go through
     * display_service, so both are recorded into KDP identically.
     */
    if (!wasm_engine_init()) {
        printf("[WARN] WAMR init failed: %s; sketches unavailable\r\n", wasm_engine_last_error());
    }
    g_have_sketch = false;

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
