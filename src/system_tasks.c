/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * system_tasks.c — the services and their tasks, with no opinion about pixels.
 *
 * Everything here was creative_runtime_start()'s before the layer split
 * (ui_source.h states the seam). The four inits and their order are unchanged.
 * Step 5a moved the UI task to an RTIC hardware task (src/creative_runtime.c
 * keeps the cadence accessor) and the library task to another RTIC hardware
 * task; the USB task stays FreeRTOS while its completion ISR hand-over is
 * still pending.
 *
 * The FreeRTOS heap (ucHeap) and the FreeRTOS application hooks live here for
 * the same reason: they are the scheduler's, not a UI's. The tick hook is a
 * TEMPORARY step 5a cadence bridge, not the final timer source (ADR).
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

#define LIBRARY_PERIOD_MS 250U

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

/* Step 5a: the only library cadence authority. The Rust hardware task reads
 * this rather than hardcoding a second divider. The service call itself is
 * still src/usb_medium.c's usb_medium_service(); nothing is reimplemented. */
uint32_t system_tasks_library_period_ms(void) {
    return LIBRARY_PERIOD_MS;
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

#if defined(AP510_ENABLE_USB_MSC)
    if (xTaskCreate(usb_task, "usb", USB_TASK_STACK_WORDS, NULL, USB_TASK_PRIORITY, NULL) !=
        pdPASS) {
        printf("[ERROR] RTOS task creation failed (usb)\r\n");
        return false;
    }
#endif

    /* RTIC pilot, step 5a (docs/RTIC_PILOT_ADR.md): install the bridge after
     * the C services exist. The RTIC hardware tasks have replaced the polling
     * `native`, `ui` and `library` tasks; only the USB task still needs the
     * FreeRTOS scheduler. Boot remains in C. */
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

/* TEMPORARY step 5a cadence bridge — NOT the final timer design.
 * The final authority in docs/RTIC_PILOT_ADR.md is SysTick for the 30 Hz UI,
 * Ambiq CTimer for the ~4 Hz library cadence, and an event-driven USB
 * completion ISR. Step 5b deletes this hook (and configUSE_TICK_HOOK) when it
 * installs those sources and removes FreeRTOS. Until then one 1 ms tick is
 * folded into the Rust dividers here. */
void vApplicationTickHook(void) {
    ap510_rtic_tick_1ms(1U);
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
