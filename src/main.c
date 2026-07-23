/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdint.h>
#include <stdio.h>

#include "am_mcu_apollo.h"
#include "arm_nn_types.h"
#include "ble_peripheral.h"
#include "cmsis_nn_smoke.h"
#include "nsx_core.h"

#if !defined(NS_CMSIS_NN)
#error "This template requires AmbiqAI/ns-cmsis-nn (heliaCORE)"
#endif

#if NS_CMSIS_NN_VERSION < 7026000
#error "This template requires ns-cmsis-nn 7.26.0 or newer"
#endif

int main(void) {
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

    printf("\r\n[INFO] AP510D Lite development template\r\n");
    printf("[INFO] heliaCORE/ns-cmsis-nn %u.%u.%u\r\n", (unsigned int)NS_CMSIS_NN_VERSION_MAJOR,
           (unsigned int)NS_CMSIS_NN_VERSION_MINOR, (unsigned int)NS_CMSIS_NN_VERSION_PATCH);

    if (!cmsis_nn_smoke_test()) {
        printf("[ERROR] CMSIS-NN smoke test: FAIL\r\n");
        while (1) {
            nsx_delay_us(1000000);
        }
    }

    printf("[INFO] CMSIS-NN smoke test: PASS\r\n");

    const ap510_ble_status_t ble_status = ap510_ble_init();
    if (ble_status != AP510_BLE_OK) {
        printf("[ERROR] BLE initialization failed: %u\r\n", (unsigned int)ble_status);
        nsx_core_fail_loop();
    }
    printf("[INFO] BLE stack initialized (bare metal)\r\n");

    while (1) {
        ap510_ble_poll();
        ap510_ble_idle();
    }
}
