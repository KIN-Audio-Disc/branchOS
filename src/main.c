/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdint.h>
#include <stdio.h>

#include "am_bsp.h"
#include "am_mcu_apollo.h"
#include "app_runtime.h"
#include "arm_nn_types.h"
#include "cmsis_nn_smoke.h"
#include "nsx_core.h"
#include "mz_bridge.h"
#include "phase0.h"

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

#if defined(MZ_RUN_PHASE0)
    //
    // Phase 0 takes ~13 minutes (a 10-minute turboSPOT endurance run plus the
    // kernel sweep at both perf modes), so it is opt-in: the results are
    // recorded in microzip/reports/ and only need re-measuring when the clock
    // configuration, the toolchain flags or the kernel revision change.
    //
    printf("[INFO] Starting Phase 0 feasibility measurements...\r\n");
    phase0_run_all();
    printf("\r\n[INFO] Phase 0 complete.\r\n");
#endif

#if defined(MZ_ASR_BRIDGE)
    //
    // ASR bridge build: the microphone test owns the device. app_runtime_start()
    // is deliberately not called, which lets --gc-sections drop the display,
    // WASM and BLE statics -- without that the model state does not fit in SRAM.
    //
    printf("[INFO] MicroZip ASR bridge build; creative runtime not started\r\n");
    mz_bridge_run();
    nsx_core_fail_loop();
#endif

    if (!app_runtime_start()) {
        printf("[FATAL] application runtime stopped\r\n");
        nsx_core_fail_loop();
    }
}
