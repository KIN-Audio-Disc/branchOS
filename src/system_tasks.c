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
#include "rtic_bridge.h"
#include "task.h"
#include "usb_medium.h"

#if defined(AP510_ENABLE_USB_MSC)
#include "usb_msc.h"
#endif

#define NATIVE_TASK_STACK_WORDS 1024U
#define LIBRARY_TASK_STACK_WORDS 768U

#if defined(AP510_ENABLE_USB_MSC)
/* TinyUSB is built with CFG_TUSB_OS = OPT_OS_NONE (src/usb/tusb_config.h), so
 * nothing services the stack unless a task calls tud_task(). It gets its own
 * task rather than riding the library tick because a host enumerating and
 * streaming blocks is latency-sensitive in a way a 250 ms storage scan is not.
 * 512 words is the stack the dead app_runtime.c usb_task had room for; the task
 * only ever calls tud_task(), which copies through the class callbacks in
 * src/usb_msc.c. */
#define USB_TASK_STACK_WORDS 512U
#define USB_TASK_PRIORITY 4U
#endif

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
         * THE MEDIUM-OWNERSHIP HANDSHAKE, in the live path.
         *
         * This is the policy that used to live in the remount loop of
         * src/app_runtime.c — code no target compiles, so it was correct and
         * unreachable. Stated once in src/usb_medium.h and enforced there:
         * while a host owns the medium the filesystem is unmounted and nothing
         * writes to it; when the host lets go of a volume it wrote to, the
         * volume is mounted again once, from the boot state, and the dirty flag
         * is cleared in the same step. The medium binding itself is never
         * released — re-initialising the card is a boot action.
         *
         * It is a no-op in an image without mass storage and until boot has
         * registered a medium, so it costs a function call per tick.
         */
        usb_medium_service();

        /*
         * Storage scanning and tag parsing belong here. The in-memory index is
         * already usable; a filesystem adapter will feed it without blocking
         * audio or UI tasks.
         */
        vTaskDelay(pdMS_TO_TICKS(250U));
    }
}

#if defined(AP510_ENABLE_USB_MSC)
static void usb_task(void *context) {
    (void)context;
    for (;;) {
        usb_msc_task();
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
}
#endif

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

    /*
     * Mass storage comes up here, which is after storage_boot() and
     * assets_boot() in main() and therefore after the medium is known good: a
     * host must never be offered a drive the firmware has not finished
     * examining. `usb_medium_start()` prints the geometry it is exporting — the
     * same one the filesystem is mounted with — and whether that capacity is a
     * measurement of the card or the build option (src/usb_medium.h: on this
     * board nsx-emmc reports no capacity, and the report says so rather than
     * presenting the option as a measurement).
     */
    (void)usb_medium_start();

    if (xTaskCreate(native_service_task, "native", NATIVE_TASK_STACK_WORDS, &g_native_mailbox, 6U,
                    NULL) != pdPASS ||
        xTaskCreate(library_task, "library", LIBRARY_TASK_STACK_WORDS, NULL, 1U, NULL) != pdPASS) {
        printf("[ERROR] RTOS task creation failed\r\n");
        return false;
    }

#if defined(AP510_ENABLE_USB_MSC)
    if (xTaskCreate(usb_task, "usb", USB_TASK_STACK_WORDS, NULL, USB_TASK_PRIORITY, NULL) !=
        pdPASS) {
        printf("[ERROR] RTOS task creation failed (usb)\r\n");
        return false;
    }
#endif

    /* RTIC pilot, step 3 (docs/RTIC_PILOT_ADR.md): install the bridge after
     * the C services exist. No FreeRTOS task is removed and the mailbox still
     * has one producer and one consumer; boot and scheduling stay in C. */
    if (!ap510_rtic_start()) {
        printf("[ERROR] RTIC pilot bridge start failed\r\n");
        return false;
    }

    return true;
}

native_mailbox_t *system_tasks_native_mailbox(void) {
    return &g_native_mailbox;
}

/* The existing audio service instance, for the Rust hardware task. The
 * service's algorithm stays in src/audio_service.c; this only exposes its
 * already-constructed state through the bridge header. */
audio_service_t *system_tasks_audio_service(void) {
    return &g_audio;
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
