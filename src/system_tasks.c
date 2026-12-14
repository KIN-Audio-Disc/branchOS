/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * system_tasks.c — the services, with no opinion about pixels.
 *
 * Everything here was creative_runtime_start()'s before the layer split
 * (ui_source.h states the seam). The four inits and their order are unchanged.
 * Step 5b hands UI, library and USB to RTIC hardware tasks: SysTick in
 * src/creative_runtime.c, Ambiq STimer compare0 here, and the USB completion
 * ISR wrapper in src/usb_isr_bridge.c. No FreeRTOS task is created any more;
 * the heap and application hooks stay until step 7 removes FreeRTOS by the
 * link. There is no tick hook (docs/RTIC_PILOT_ADR.md).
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

#define LIBRARY_PERIOD_MS 250U

NSX_MEM_SRAM_BSS uint8_t ucHeap[configTOTAL_HEAP_SIZE];

static native_mailbox_t g_native_mailbox;
static NSX_MEM_SRAM_BSS library_manager_t g_library;
static audio_service_t g_audio;

/* Step 5b: the only library cadence authority. The C boot entry configures
 * STimer compare0 from this accessor (see src/creative_runtime.c), and the
 * Rust task reads the same value when it re-arms the compare. The service call
 * itself is still src/usb_medium.c's usb_medium_service(); nothing is copied. */
uint32_t system_tasks_library_period_ms(void) {
    return LIBRARY_PERIOD_MS;
}

#if !defined(AP510_ENABLE_USB_MSC)
/* The RTIC USB task is compiled for every scheduled image, but TinyUSB is not
 * linked when the host-drive option is off. Nothing pends IRQ 95 in that
 * configuration; this keeps the task's single C call resolvable without
 * pulling a second USB stack. With AP510_ENABLE_USB_MSC=ON, src/usb_msc.c's
 * real `usb_msc_task()` (tud_task) is the only definition. */
void usb_msc_task(void) {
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

    /* RTIC pilot, step 5b (docs/RTIC_PILOT_ADR.md): install the bridge after
     * the C services and the STimer exist. All four RTIC hardware tasks are
     * now driven by NVIC/exception sources; no FreeRTOS task is created and
     * no scheduler is started. Boot remains in C. */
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
