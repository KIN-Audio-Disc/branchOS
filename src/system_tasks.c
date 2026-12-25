/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * system_tasks.c — the services, with no opinion about pixels.
 *
 * Everything here was creative_runtime_start()'s before the layer split
 * (ui_source.h states the seam). The four inits and their order are unchanged.
 * Step 5b hands UI, library and USB to RTIC hardware tasks: SysTick in
 * src/creative_runtime.c, Ambiq STimer compare0 here, and the USB completion
 * ISR wrapper in src/usb_msc.c. Step 7 removes the idle scheduler archive,
 * its heap and its application hooks: no task is created and no scheduler is
 * started in this image. There is no tick hook (docs/RTIC_ADR.md).
 */
#include "system_tasks.h"

#include <stdint.h>
#include <stdio.h>

#include "audio_board_bindings.h"
#include "audio_player.h"
#include "audio_service.h"
#if defined(AP510_AUDIO_PLAYER_IMAGE)
#include "asset_store.h"
#endif
#include "ble_mini_host.h"
#include "cdc_firmware_adapter.h"
#include "display_service.h"
#include "library_manager.h"
#include "miniBLE.h"
#include "nsx_mem.h"
#include "psram_pasr.h"
#include "rtic_bridge.h"
#include "segger_rtt.h"
#include "usb_cdc.h"
#include "usb_medium.h"

#define LIBRARY_PERIOD_MS 250U

static native_mailbox_t g_native_mailbox;
static NSX_MEM_SRAM_BSS library_manager_t g_library;
static audio_service_t g_audio;
/* Integration 3: the codec view bound to the player. The vtable is filled by
 * audio_board_bindings_player_codec(); src/audio_player.c remains the sole
 * owner of the audio_player_* API. */
static aic3204_backend_t g_player_codec;

/* Step 5b: the only library cadence authority. The C boot entry configures
 * STimer compare0 from this accessor (see src/creative_runtime.c), and the
 * Rust task reads the same value when it re-arms the compare. The service call
 * itself is still src/usb_medium.c's usb_medium_service(); nothing is copied. */
uint32_t system_tasks_library_period_ms(void) {
    return LIBRARY_PERIOD_MS;
}

/* Integration 1: the two bounded transport poll accessors. No timer, pend or
 * C loop is added here. The STimer compare0 task calls the BLE accessor once
 * per 250 ms; the USB completion task calls the CDC accessor once per pend.
 *
 * BOUNDED: one `mini_ble_poll()` (the driver drains a fixed 10-entry IPC RX
 * ring, ports/miniBLE/.../am_devices_510L_radio.c:173), one
 * `ble_mini_host_poll()` (at most 8 recovery actions and 4 KDP chunks per
 * pass, src/ble_mini_host.c:121 and src/ble_mini_kdp.h:22) and one CDC FIFO
 * drain (CFG_TUD_CDC_RX_BUFSIZE=512, src/usb/tusb_config.h:72). No unbounded
 * loop, blocking wait or vendored-byte change is added here. */
void system_tasks_ble_housekeeping(void) {
    mini_ble_poll();
    ble_mini_host_poll();
    /* Drain the RTT down channel so Speak queries (?s ?a ?c ?r ?h) answer
     * from the running image without adding a task or a timer. Bounded: the
     * console reads only bytes already present in the down ring. */
    rtt_console_poll();
}

void system_tasks_usb_poll(void) {
    usb_cdc_task();
}

/* Integration 3: the native (I2S hand-off) RTIC task's one bounded decode.
 * audio_player_task() decodes at most AUDIO_PLAYER_BUFFER_FRAMES frames and
 * makes at most one non-blocking write to the installed I2S ring; this
 * accessor adds no loop, timer, pend or second call site. */
void system_tasks_audio_decode(void) {
    /* Power pipeline edges (KIN-AGENTS/docs/POWER_PIPELINE.md §2): the decode
     * burst needs PSRAM out of PASR, and between bursts PSRAM is put back into
     * partial-array self-refresh before the MCU sleeps. Both calls are state
     * edges only and BOTH refuse with ERR_UNBOUND until the owner binds an
     * MSPI MR4 backend: no hardware transaction and no emitted marker today.
     * The retention interval between ENTER and EXIT stays UNKNOWN/blocked. */
    (void)psram_pasr_global_exit();
    audio_player_task();
    (void)psram_pasr_global_enter();
}

bool system_tasks_start(void) {
    native_mailbox_init(&g_native_mailbox);
    library_manager_init(&g_library);
    audio_service_init(&g_audio);
    psram_pasr_global_init();

    /* Integration 2: install the one Apollo510L I2S/DMA and codec-I2C vtable
     * pair in the normal service-init order. This runs the codec cold start
     * and starts the I2S0 ring; it adds no task, timer or pend. A failed HAL
     * step is a named warning, not a silent fake-ready service: the hardware
     * leg remains the owner's only unrun gate. */
    if (!audio_board_bindings_boot(&g_audio)) {
        printf("[WARN] audio: AIC3204/I2S binding did not come up\r\n");
    }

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

    /* Integration 4: hand the boot-validated manifest to the one decoder
     * before cdc_firmware_adapter_init() initialises the player owner. main.c
     * has already mounted littlefs and bound /audio.index; the accessor is the
     * first successful bind, not a second mount or a second filesystem. A
     * missing store is named here and load() still refuses by name. */
#if defined(AP510_AUDIO_PLAYER_IMAGE)
    const kin_asset_store_t *audio_store = kin_asset_store_boot();
    if (audio_store == NULL) {
        printf("[WARN] audio: no boot-bound manifest; loads are refused\r\n");
    } else {
        audio_player_bind_asset_store(audio_store);
    }
#endif

    /* The CDC line transport is part of the one image: register the protocol
     * rx callback on the TinyUSB CDC class before a host can enumerate ACM.
     * cdc_firmware_adapter_init() calls cdc_protocol_init(), which calls
     * usb_cdc_set_rx_callback(); usb_cdc_init() stays inside the transport. */
    cdc_firmware_adapter_init();

    /* Bind after cdc_firmware_adapter_init(): that call initialises the
     * player owner, which clears any previous codec binding. The vtable is a
     * typed view over the vtable boot just started; a failed readiness check
     * is a named warning, never a fake-ready audio path. */
    if (!audio_board_bindings_player_codec(&g_audio, &g_player_codec)) {
        printf("[WARN] audio: player codec backend not bound\r\n");
    } else {
        audio_player_bind_codec(&g_player_codec);
    }

    /* RTIC runtime, steps 5b-7 (docs/RTIC_ADR.md): install the bridge
     * after the C services and the STimer exist. All four RTIC hardware tasks
     * are driven by NVIC/exception sources; no scheduler exists in the image.
     * Boot remains in C. */
    if (!ap510_rtic_start()) {
        printf("[ERROR] RTIC bridge start failed\r\n");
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
