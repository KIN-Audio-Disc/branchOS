/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdint.h>
#include <stdio.h>

#include "am_bsp.h"
#include "am_mcu_apollo.h"
#include "arm_nn_types.h"
#include "catalog_mount.h"
#include "cmsis_nn_smoke.h"
#include "creative_runtime.h"
#include "nsx_core.h"
#include "storage_emmc.h"

#if defined(AP510_ENABLE_BLE)
#include "ble_peripheral.h"
#define HIL_FAILURE_REPORT_COUNT 30U
#define HIL_FAILURE_REPORT_PERIOD_US 1000000U

extern volatile uint32_t g_ns_ble_radio_boot_status;
extern volatile uint32_t g_ui32IpcNotifyCalls;
extern volatile uint32_t g_ui32IpcNotifyRetries;
extern volatile uint32_t g_ui32IpcNotifyFailures;
extern volatile uint32_t g_ui32IpcNotifyLastStatus;
extern volatile uint32_t g_ui32IpcMboxIrqCalls;
extern volatile uint32_t g_ui32IpcRxPackets;
extern volatile uint32_t g_ui32IpcSyncResponses;
extern volatile uint32_t g_ui32RssOpmodeReqStatus;
#endif

#if !defined(NS_CMSIS_NN)
#error "This template requires AmbiqAI/ns-cmsis-nn (heliaCORE)"
#endif

#if NS_CMSIS_NN_VERSION < 7026000
#error "This template requires ns-cmsis-nn 7.26.0 or newer"
#endif

#if !defined(AP510_ENABLE_BLE)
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
#endif /* !AP510_ENABLE_BLE */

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

    nsx_core_config_t cfg = {
        .api = &nsx_core_V1_0_0,
    };
    const uint32_t init_status = nsx_core_init(&cfg);
    if (init_status != NSX_STATUS_SUCCESS) {
        nsx_itm_printf_enable();
        printf("\r\n[ERROR] nsx_core_init failed: %lu\r\n", (unsigned long)init_status);
        nsx_core_fail_loop();
    }

    nsx_itm_printf_enable();

    printf("\r\n[INFO] Apollo510D Lite creative firmware platform\r\n");
    printf("[INFO] heliaCORE/ns-cmsis-nn %u.%u.%u\r\n", (unsigned int)NS_CMSIS_NN_VERSION_MAJOR,
           (unsigned int)NS_CMSIS_NN_VERSION_MINOR, (unsigned int)NS_CMSIS_NN_VERSION_PATCH);

    if (!cmsis_nn_smoke_test()) {
        printf("[ERROR] CMSIS-NN smoke test: FAIL\r\n");
        while (1) {
            nsx_delay_us(1000000);
        }
    }

    printf("[INFO] CMSIS-NN smoke test: PASS\r\n");

#if defined(AP510_ENABLE_BLE)
    const ap510_ble_status_t ble_status = ap510_ble_init();
    if (ble_status != AP510_BLE_OK) {
        printf("[ERROR] BLE initialization failed: %u\r\n", (unsigned int)ble_status);
        for (uint32_t report = 0; report < HIL_FAILURE_REPORT_COUNT; ++report) {
            printf("[HIL] FAIL: BLE initialization status=%u radio_boot_status=%lu "
                   "ipc_notify_calls=%lu retries=%lu failures=%lu last_status=%lu "
                   "ipc_mbox_irqs=%lu ipc_rx_packets=%lu ipc_sync_responses=%lu "
                   "rss_opmode_req_status=%lu\r\n",
                   (unsigned int)ble_status, (unsigned long)g_ns_ble_radio_boot_status,
                   (unsigned long)g_ui32IpcNotifyCalls, (unsigned long)g_ui32IpcNotifyRetries,
                   (unsigned long)g_ui32IpcNotifyFailures, (unsigned long)g_ui32IpcNotifyLastStatus,
                   (unsigned long)g_ui32IpcMboxIrqCalls, (unsigned long)g_ui32IpcRxPackets,
                   (unsigned long)g_ui32IpcSyncResponses, (unsigned long)g_ui32RssOpmodeReqStatus);
            nsx_delay_us(HIL_FAILURE_REPORT_PERIOD_US);
        }
        nsx_core_fail_loop();
    }
    printf("[INFO] BLE stack initialized (bare metal)\r\n");

    while (1) {
        ap510_ble_poll();
        ap510_ble_idle();
    }
#else
    printf("[INFO] BLE excluded from this build (preserved behind AP510_ENABLE_BLE)\r\n");
    /*
     * Storage comes up before the runtime: the catalog the UI draws from is on
     * the eMMC, and bringing it up here keeps the sequence in one place instead
     * of hiding it inside a service. The BLE compatibility image keeps its own
     * boot order and does not touch SDIO (docs/BOOT.md §2).
     */
    storage_boot();
    if (!creative_runtime_start()) {
        printf("[FATAL] creative runtime stopped\r\n");
        nsx_core_fail_loop();
    }
#endif
}
