/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * system_tasks.c — the services and their tasks, with no opinion about pixels.
 *
 * Everything here was creative_runtime_start()'s before the layer split
 * (ui_source.h states the seam). The four inits, their order, the two task
 * priorities, two stack sizes and every [ERROR] line are the ones that ran
 * before; the UI task and the WASM scratch runtime are the only things that
 * left, and they left for src/creative_runtime.c + src/ui_source_*.c.
 *
 * The FreeRTOS heap (ucHeap) and the two FreeRTOS application hooks live here
 * for the same reason: they are the scheduler's, not a UI's. The hooks have to
 * be defined exactly once per image and nothing about them is legacy-UI
 * specific.
 */
#include "system_tasks.h"

#include <stdint.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "audio_service.h"
#include "display_service.h"
#include "library_manager.h"
#include "nsx_mem.h"
#include "task.h"

#define NATIVE_TASK_STACK_WORDS 1024U
#define LIBRARY_TASK_STACK_WORDS 768U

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

bool system_tasks_start(void) {
    native_mailbox_init(&g_native_mailbox);
    library_manager_init(&g_library);
    audio_service_init(&g_audio);

    if (!display_service_init()) {
        printf("[ERROR] display/GPU initialization failed\r\n");
        return false;
    }

    printf("[INFO] graphics: %s, %ux%u @ %u Hz\r\n",
           display_service_gpu_enabled() ? "NemaGFX" : "software", (unsigned int)DISPLAY_WIDTH,
           (unsigned int)DISPLAY_HEIGHT, (unsigned int)DISPLAY_TARGET_FPS);

    if (xTaskCreate(native_service_task, "native", NATIVE_TASK_STACK_WORDS, &g_native_mailbox, 6U,
                    NULL) != pdPASS ||
        xTaskCreate(library_task, "library", LIBRARY_TASK_STACK_WORDS, NULL, 1U, NULL) != pdPASS) {
        printf("[ERROR] RTOS task creation failed\r\n");
        return false;
    }

    return true;
}

native_mailbox_t *system_tasks_native_mailbox(void) {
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
