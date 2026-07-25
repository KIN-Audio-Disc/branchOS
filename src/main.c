/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdint.h>
#include <stdio.h>

#include "am_bsp.h"
#include "am_mcu_apollo.h"
#if defined(AP510_ENABLE_KIN)
#include "kin_runtime.h"
#endif
#include "arm_nn_types.h"
#include "cmsis_nn_smoke.h"
#include "creative_runtime.h"
#include "nsx_core.h"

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

#if defined(AP510_ENABLE_KIN)
    /*
     * Unified profile: kin_runtime brings up display, KDP and WASM before BLE,
     * so the first frame a client sees is already real content. It owns the
     * superloop from here.
     */
    const kin_runtime_status_t kin_status = kin_runtime_init();
    if (kin_status != KIN_RUNTIME_OK) {
        printf("[ERROR] KIN runtime init failed: %u\r\n", (unsigned int)kin_status);
        for (uint32_t report = 0; report < HIL_FAILURE_REPORT_COUNT; ++report) {
            printf("[HIL] FAIL: KIN runtime status=%u radio_boot_status=%lu "
                   "ipc_rx_packets=%lu rss_opmode_req_status=%lu\r\n",
                   (unsigned int)kin_status, (unsigned long)g_ns_ble_radio_boot_status,
                   (unsigned long)g_ui32IpcRxPackets, (unsigned long)g_ui32RssOpmodeReqStatus);
            nsx_delay_us(HIL_FAILURE_REPORT_PERIOD_US);
        }
        nsx_core_fail_loop();
    }
    printf("[INFO] KIN runtime initialized (BLE + WASM + KDP)\r\n");
    kin_runtime_run();
#elif defined(AP510_ENABLE_BLE)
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
                   (unsigned long)g_ui32IpcSyncResponses,
                   (unsigned long)g_ui32RssOpmodeReqStatus);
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
    if (!creative_runtime_start()) {
        printf("[FATAL] creative runtime stopped\r\n");
        nsx_core_fail_loop();
    }
#endif
}
