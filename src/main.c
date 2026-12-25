/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdint.h>
#include <stdio.h>

#include "am_bsp.h"
#include "am_mcu_apollo.h"
#include "arachnid_sink.h"
#include "arachnid_speak.h"
#include "arm_nn_types.h"
#include "asset_store.h"
#include "catalog_mount.h"
#include "cmsis_nn_smoke.h"
#include "creative_runtime.h"
#include "debug.h"
#include "nsx_core.h"
#include "storage_emmc.h"

#include "ble_mini_host.h"
#define HIL_FAILURE_REPORT_COUNT 30U
#define HIL_FAILURE_REPORT_PERIOD_US 1000000U

extern volatile uint32_t g_ui32IpcNotifyCalls;
extern volatile uint32_t g_ui32IpcNotifyRetries;
extern volatile uint32_t g_ui32IpcNotifyFailures;
extern volatile uint32_t g_ui32IpcNotifyLastStatus;
extern volatile uint32_t g_ui32IpcMboxIrqCalls;
extern volatile uint32_t g_ui32IpcRxPackets;
extern volatile uint32_t g_ui32IpcSyncResponses;
extern volatile uint32_t g_ui32RssOpmodeReqStatus;
/* Boot-init diagnostics from ble_mini_host.c (safe SRAM reads; no probe halt). */
extern volatile uint32_t g_ble_mini_diag_stage;
extern volatile uint32_t g_ble_mini_diag_radio_status;
extern volatile uint32_t g_ble_mini_diag_opmode_status;

#if !defined(NS_CMSIS_NN)
#error "This template requires AmbiqAI/ns-cmsis-nn (heliaCORE)"
#endif

#if NS_CMSIS_NN_VERSION < 7026000
#error "This template requires ns-cmsis-nn 7.26.0 or newer"
#endif

/*
 * Boot-time storage, in one call: bind the board's eMMC, mount the littlefs
 * image on it, and mount the pica catalog if /catalog.pica is there
 * (docs/BOOT.md).
 *
 * Static, not automatic: the littlefs handle and its configuration are ~336 B
 * and the boot stack is 4 KiB for the whole call chain, so the boot state is a
 * singleton in .bss rather than a frame in main().
 *
 * Every outcome is printed and none of them stops the boot. No medium, no
 * image, no catalog, a corrupt catalog — the runtime still starts, with the
 * catalog absent and a status that names why. What must not happen is a mount
 * of something half-valid, and that is kin_catalog_mount's guarantee: it zeroes
 * the mount on any refusal, so no reader can reach a record through it.
 */
static kin_storage_boot_t g_boot;

/* Arachnid logging: the ring is filled by producers; the sink drains it to
 * RTT channel 0 beside the printf boot lines. Host tests use the same sink
 * with an injected write callback. */
static arachnid_ring_t g_arachnid_ring;
static arachnid_sink_t g_arachnid_sink;
static arachnid_speak_t g_arachnid_speak;

static void storage_boot(void) {
    const char *medium = "none";

    (void)kin_storage_boot(&g_boot);
    if (g_boot.dev.api != NULL && g_boot.dev.api->name != NULL) {
        medium = g_boot.dev.api->name;
    }

    printf("[INFO] storage: medium=%s bind=%s fs=%s catalog=%s (%lu B, %lu B littlefs "
           "capacity)\r\n",
           medium, kin_emmc_status_name(g_boot.bind_status), kin_lfs_status_name(g_boot.fs_status),
           kin_catalog_status_name(g_boot.catalog_status), (unsigned long)g_boot.catalog_bytes,
           (unsigned long)g_boot.dev.geom.capacity);

    if (g_boot.catalog_mounted != 0) {
        /* Read the first row, not just the counts: mount succeeding and a record
         * being reachable are two different claims, and this is the one the UI
         * depends on. It also keeps kin_catalog_first_row in the image instead
         * of letting --gc-sections drop it (docs/BOOT.md §4). */
        uint8_t title[48];
        uint8_t line[48];
        kin_catalog_row_t row = {0};
        row.title = title;
        row.title_cap = (uint32_t)sizeof(title);
        row.line = line;
        row.line_cap = (uint32_t)sizeof(line);
        printf("[INFO] catalog: %lu records, %u vocab, %u roles, mounted from eMMC\r\n",
               (unsigned long)g_boot.catalog.record_count, (unsigned int)g_boot.catalog.vocab_count,
               (unsigned int)g_boot.catalog.role_count);
        if (kin_catalog_first_row(&g_boot.catalog, &row) == KIN_CATALOG_OK) {
            printf("[INFO] catalog: row 0 id=%lu track=%u duration=%lu s title=\"%.*s\"\r\n",
                   (unsigned long)row.id, (unsigned int)row.track_no, (unsigned long)row.duration_s,
                   (int)row.title_len, (const char *)title);
        } else {
            printf("[WARN] catalog: row 0 is not readable; the mount stands\r\n");
        }
    } else {
        printf("[WARN] catalog: absent (%s); the runtime starts without it\r\n",
               kin_catalog_status_name(g_boot.catalog_status));
    }
}
/* The audio side of boot: the asset store and the one buffer it borrows.
 *
 * `g_asset_buffer` is the file cache of whichever file the store has open, and
 * littlefs zeroes `cache_size` bytes of it on open, so it must be at least one
 * device page. It is sized by KIN_LFS_MAX_PAGE_SIZE — the largest page this
 * build can serve — rather than by the eMMC's 512 B page, because the mount
 * already refuses a device whose page is bigger than that: one rule about what
 * a page can be, not two. 4 KiB of .bss for a 512-byte need is the cost of
 * having it that way (docs/ASSETS.md §5).
 *
 * `g_asset_reader` is static for the same reason `g_boot` is: it is 136 B of
 * state and the boot stack is 4 KiB for the whole call chain. */
static kin_asset_store_t g_assets;
static kin_asset_reader_t g_asset_reader;
static uint8_t g_asset_buffer[KIN_LFS_MAX_PAGE_SIZE];

/* What the card actually holds, said out loud.
 *
 * The catalog tells the UI what may be drawn; the manifest tells it what may be
 * HEARD, and those are two different claims: a card can carry a pack whose
 * records name assets that were never provisioned (docs/ASSETS.md §3). So boot
 * resolves every entry of `/audio.index` and then reads the first page of the
 * lowest id, which is the difference between "the directory entry is there" and
 * "the bytes come back".
 *
 * Nothing here halts and nothing here is silent: an unprovisioned card, a
 * missing manifest, a manifest that is not the pinned format, an asset whose
 * file is gone or is not the length the manifest declared — each is a NAMED
 * status on the console, and `kin_asset_lookup` is what a playback caller gets
 * above this. A record whose id does not resolve is refused playback by that
 * status, never played as silence (docs/ASSETS.md §4).
 *
 * The probe is deliberately bounded: 64 bytes, not the file. Verifying 56.7 MB
 * of MP3 on the device is not something this build can do (no sha256) and not
 * something it should do at boot; the provisioner proved the bytes before they
 * were written (docs/ASSETS.md §3).
 */
static void assets_boot(void) {
    kin_asset_check_t report;
    kin_asset_t asset;
    uint8_t probe[64];
    uint32_t want;
    int rc;

    if (g_boot.fs_mounted == 0) {
        printf("[WARN] assets: no filesystem (%s); playback of every record is refused\r\n",
               kin_lfs_status_name(g_boot.fs_status));
        return;
    }

    rc = kin_asset_store_bind(&g_assets, &g_boot.fs, g_asset_buffer, sizeof(g_asset_buffer));
    if (rc != KIN_ASSET_OK) {
        printf("[WARN] assets: manifest unavailable (%s); playback of every record is refused\r\n",
               kin_asset_status_name(rc));
        return;
    }

    rc = kin_asset_verify(&g_assets, &report);
    if (rc != KIN_ASSET_OK) {
        printf("[WARN] assets: manifest unreadable (%s)\r\n", kin_asset_status_name(rc));
        return;
    }
    printf(
        "[INFO] assets: %lu of %lu resolve, %lu B stream buffer, %lu B manifest\r\n",
        (unsigned long)report.resolved, (unsigned long)report.checked,
        (unsigned long)kin_asset_stream_buffer_bytes(&g_boot.fs),
        (unsigned long)(KIN_ASSET_INDEX_HEADER_SIZE + KIN_ASSET_INDEX_ENTRY_SIZE * report.checked));
    if (report.first_bad_status != KIN_ASSET_OK) {
        printf("[WARN] assets: id %lu is %s; playback of that record is refused\r\n",
               (unsigned long)report.first_bad_id, kin_asset_status_name(report.first_bad_status));
    }
    if (report.first_id == 0u) {
        return;
    }

    /* Resolve the lowest id and read its first 64 bytes: the manifest's answer
     * and the media's, in that order. `kin_asset_lookup` is the call a playback
     * path makes, so this is the same gate the device would use, exercised once
     * at boot instead of on the first track (docs/BOOT.md §4.2). */
    rc = kin_asset_lookup(&g_assets, report.first_id, &asset);
    if (rc != KIN_ASSET_OK) {
        printf("[WARN] assets: id %lu does not resolve (%s)\r\n", (unsigned long)report.first_id,
               kin_asset_status_name(rc));
        return;
    }
    rc = kin_asset_read_begin(&g_assets, &asset, &g_asset_reader);
    if (rc == KIN_ASSET_OK) {
        want = (asset.size < (uint32_t)sizeof(probe)) ? asset.size : (uint32_t)sizeof(probe);
        rc = kin_asset_read(&g_assets, &g_asset_reader, probe, want);
        kin_asset_read_end(&g_assets, &g_asset_reader);
    }
    if (rc != KIN_ASSET_OK) {
        printf("[WARN] assets: id %lu is not readable (%s)\r\n", (unsigned long)asset.id,
               kin_asset_status_name(rc));
        return;
    }
    printf("[INFO] assets: id %lu %lu B \"%s\", first %lu B read\r\n", (unsigned long)asset.id,
           (unsigned long)asset.size, asset.path, (unsigned long)want);
}

int main(void) {
    //
    // Board power/clock bring-up. This must run before anything touches the
    // radio subsystem: am_bsp_low_power_init() is what calls
    // am_hal_pwrctrl_low_power_init() -> am_hal_clkmgr_initialize(), which
    // registers the RFXTAL mailbox response handlers (0xA86B/0xA86D/0xA86F),
    // and am_hal_clkmgr_control(AM_HAL_CLKMGR_CONFIGURE_RFXTAL, &g_sRfxtalCfg),
    // which loads this board's 48 MHz crystal trims and sets the validity flag
    // that am_hal_pwrctrl_rss_bootup() checks before sending RFXTAL_CONFIG_REQ.
    // Without it the RF crystal never starts. See docs/BLE_BRINGUP_INVESTIGATION.md.
    //
    am_bsp_low_power_init();

    //
    // Console: SEGGER RTT channel 0, which the J-Link reads straight out of
    // SRAM (no SWO pin, no TPIU, no ITM, no debug power domain).
    //
    // debug_init() registers debug_stdio_callback with
    // am_util_stdio_printf_init(), and that single global callback is the whole
    // printf backend in this link: stdio_itm.c's printf() override calls
    // am_util_stdio_vprintf(), which formats and hands the bytes to whichever
    // callback is registered (modules/nsx-ambiq-sdk/modules/nsx-ambiqsuite/sdk/
    // src/am_util_stdio.c:am_util_stdio_vprintf). It replaces
    // nsx_itm_printf_enable(), which registered am_hal_itm_print for the same
    // slot (nsx_core_portable.c:nsx_itm_printf_enable -> nsx_debug_init ->
    // am_util_stdio_printf_init(am_hal_itm_print)). Called first, so anything
    // the core brings up below prints to RTT too. Idempotent.
    //
    debug_init();

    arachnid_sink_init_rtt(&g_arachnid_sink, &g_arachnid_ring);
    arachnid_speak_init_rtt(&g_arachnid_speak);
    arachnid_speak_default = &g_arachnid_speak;
    arachnid_speak_boot(&g_arachnid_speak, 0u);

    nsx_core_config_t cfg = {
        .api = &nsx_core_V1_0_0,
    };
    const uint32_t init_status = nsx_core_init(&cfg);
    if (init_status != NSX_STATUS_SUCCESS) {
        printf("\r\n[ERROR] nsx_core_init failed: %lu\r\n", (unsigned long)init_status);
        nsx_core_fail_loop();
    }

    printf("\r\n[INFO] Apollo510D Lite creative firmware platform\r\n");
    printf("[INFO] heliaCORE/ns-cmsis-nn %u.%u.%u\r\n", (unsigned int)NS_CMSIS_NN_VERSION_MAJOR,
           (unsigned int)NS_CMSIS_NN_VERSION_MINOR, (unsigned int)NS_CMSIS_NN_VERSION_PATCH);
    arachnid_sink_boot(&g_arachnid_sink);

    if (!cmsis_nn_smoke_test()) {
        printf("[ERROR] CMSIS-NN smoke test: FAIL\r\n");
        while (1) {
            nsx_delay_us(1000000);
        }
    }

    printf("[INFO] CMSIS-NN smoke test: PASS\r\n");

    /*
     * miniBLE comes up inside the normal boot, before the RTIC bridge is
     * installed by creative_runtime_start(). A failure therefore still owns
     * the boot: the [HIL] FAIL report and the fail loop below are unchanged
     * from the old bare-metal image and no hardware task has started yet.
     * Once boot succeeds, the STimer housekeeping task and the native/USB
     * hardware tasks are the only pollers (docs/RTIC_ADR.md).
     */
    const int ble_status = ble_mini_host_init();
    arachnid_speak_emit(ARACHNID_SPEAK_SET, ARACHNID_SPEAK_IPC, (int32_t)g_ui32IpcNotifyCalls,
                        ap510_baremetal_tick_ms(), 0u);
    arachnid_speak_emit(ARACHNID_SPEAK_SET, ARACHNID_SPEAK_SYNC, (int32_t)g_ui32IpcSyncResponses,
                        ap510_baremetal_tick_ms(), 0u);
    if (ble_status != 0) {
        arachnid_speak_emit(ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_UI, 0, ap510_baremetal_tick_ms(),
                            0u);
        printf("[ERROR] miniBLE initialization failed: %d\r\n", ble_status);
        for (uint32_t report = 0; report < HIL_FAILURE_REPORT_COUNT; ++report) {
            printf("[HIL] FAIL: miniBLE init status=%d "
                   "ipc_notify_calls=%lu retries=%lu failures=%lu last_status=%lu "
                   "ipc_mbox_irqs=%lu ipc_rx_packets=%lu ipc_sync_responses=%lu "
                   "rss_opmode_req_status=%lu "
                   "init_stage=%u radio_status=%u opmode_status=%u\r\n",
                   ble_status, (unsigned long)g_ui32IpcNotifyCalls,
                   (unsigned long)g_ui32IpcNotifyRetries, (unsigned long)g_ui32IpcNotifyFailures,
                   (unsigned long)g_ui32IpcNotifyLastStatus, (unsigned long)g_ui32IpcMboxIrqCalls,
                   (unsigned long)g_ui32IpcRxPackets, (unsigned long)g_ui32IpcSyncResponses,
                   (unsigned long)g_ui32RssOpmodeReqStatus, (unsigned int)g_ble_mini_diag_stage,
                   (unsigned int)g_ble_mini_diag_radio_status,
                   (unsigned int)g_ble_mini_diag_opmode_status);
            nsx_delay_us(HIL_FAILURE_REPORT_PERIOD_US);
        }
        nsx_core_fail_loop();
    }
    printf("[INFO] miniBLE stack initialized (scheduled image)\r\n");

    /*
     * Storage comes up before the runtime: the catalog the UI draws from is on
     * the eMMC, and bringing it up here keeps the sequence in one place instead
     * of hiding it inside a service (docs/BOOT.md §2).
     */
    storage_boot();
    assets_boot();
    /* RTIC foundation (docs/RTIC_ADR.md): the bridge is installed inside
     * system_tasks_start(); C main remains the boot entry. */
    if (!creative_runtime_start()) {
        arachnid_speak_emit(ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_UI, 0, ap510_baremetal_tick_ms(),
                            0u);
        printf("[FATAL] creative runtime stopped\r\n");
        nsx_core_fail_loop();
    }
    arachnid_speak_emit(ARACHNID_SPEAK_START, ARACHNID_SPEAK_UI, 1, ap510_baremetal_tick_ms(), 0u);
}
