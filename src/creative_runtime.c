/* SPDX-License-Identifier: BSD-3-Clause */
#include "creative_runtime.h"

#include <stdint.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "audio_service.h"
#include "default_sketch.h"
#include "display_service.h"
#include "library_manager.h"
#include "nsx_mem.h"
#include "task.h"
#include "wasm_engine.h"

#define NATIVE_TASK_STACK_WORDS 1024U
#define UI_TASK_STACK_WORDS 1536U
#define LIBRARY_TASK_STACK_WORDS 768U
#define UI_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)

NSX_MEM_SRAM_BSS uint8_t ucHeap[configTOTAL_HEAP_SIZE];

static native_mailbox_t g_native_mailbox;
static NSX_MEM_SRAM_BSS library_manager_t g_library;
static audio_service_t g_audio;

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

static void ui_task(void *context) {
    (void)context;
    TickType_t last_wake = xTaskGetTickCount();
    uint32_t frame_number = 0U;

    for (;;) {
        wasm_engine_poll_debug_mailbox();
        display_service_begin_frame(0x10141CFFU);
        if (wasm_engine_has_module()) {
            const wasm_engine_status_t status = wasm_engine_tick(UI_FRAME_PERIOD_MS);
            if (status != WASM_ENGINE_OK) {
                printf("[ERROR] WASM draw failed: %s\r\n", wasm_engine_last_error());
            }
        } else {
            draw_fallback(frame_number);
        }
        display_service_present();
        ++frame_number;
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(UI_FRAME_PERIOD_MS));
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

bool creative_runtime_start(void) {
    native_mailbox_init(&g_native_mailbox);
    library_manager_init(&g_library);
    audio_service_init(&g_audio);

    if (!display_service_init()) {
        printf("[ERROR] display/GPU initialization failed\r\n");
        return false;
    }
    if (!wasm_engine_init()) {
        printf("[ERROR] WAMR initialization failed: %s\r\n", wasm_engine_last_error());
        return false;
    }
    const wasm_engine_status_t default_status =
        wasm_engine_load(g_default_sketch_wasm, g_default_sketch_wasm_size);
    if (default_status != WASM_ENGINE_OK) {
        printf("[ERROR] default WASM sketch failed: %s\r\n", wasm_engine_last_error());
        return false;
    }

    printf("[INFO] graphics: %s, %ux%u @ %u Hz\r\n",
           display_service_gpu_enabled() ? "NemaGFX" : "software", (unsigned int)DISPLAY_WIDTH,
           (unsigned int)DISPLAY_HEIGHT, (unsigned int)DISPLAY_TARGET_FPS);
    printf("[INFO] WASM hot reload ready (two %u KiB module slots)\r\n",
           (unsigned int)(WASM_MODULE_MAX_BYTES / 1024U));

    if (xTaskCreate(native_service_task, "native", NATIVE_TASK_STACK_WORDS, &g_native_mailbox, 6U,
                    NULL) != pdPASS ||
        xTaskCreate(ui_task, "ui", UI_TASK_STACK_WORDS, NULL, 3U, NULL) != pdPASS ||
        xTaskCreate(library_task, "library", LIBRARY_TASK_STACK_WORDS, NULL, 1U, NULL) != pdPASS) {
        printf("[ERROR] RTOS task creation failed\r\n");
        return false;
    }

    printf("[INFO] creative runtime starting\r\n");
    vTaskStartScheduler();
    return false;
}

native_mailbox_t *creative_runtime_native_mailbox(void) {
    return &g_native_mailbox;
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
