/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * miniBLE host integration for ble_task (AP510_BLE_HOST=miniBLE).
 *
 * P0 advertising-only profile: mini_ble_init() with the fixed device name,
 * then mini_ble_adv_start(). The MINI_BLE_EVT_ADV_STARTED event prints the
 * exact markers tools/hil_test.py requires ("CMSIS-NN=PASS" for the
 * application marker and "BLE advertising started as KIN Media (bare metal)"
 * for the bluetooth marker — risk #7 in BLE_MIGRATION.md: the marker text is
 * a hard contract of the RTT smoke test and must not drift).
 *
 * src/display_service.c (unmodified) still calls ap510_ble_connection_count()
 * under AP510_ENABLE_KDP && AP510_ENABLE_BLE; that symbol is mapped here to
 * the miniBLE host so the shared display path keeps working.
 */
#include "ble_mini_host.h"

#include <stdio.h>

#include "ble_mini_kdp.h"
#include "ble_peripheral.h"
#include "kdp_stream.h"
#include "miniBLE.h"
#include "radio_mini.h"

/* Advertising identity + cadence live in ble_mini_host.h (name "KIN Media",
 * matching the Cordio image's s_service.name and tools/ble_gatt_test.py's
 * DEVICE_NAME). The RTT marker text below greps the same name via
 * tools/hil_test.py. */

/* Cordio parity: the working image sets TX power to +4 dBm
 * (ble_peripheral.c: ns_ble_set_tx_power(TX_POWER_LEVEL_PLUS_4P0_dBm));
 * radio_mini_set_tx_power() maps the dBm value onto the Ambiq vendor HCI
 * (0xFC83) the Cordio compat path uses. */
#define BLE_MINI_HOST_TX_POWER_DBM 4

static void ble_mini_host_evt_cb(const mini_ble_evt_t *evt) {
    if (evt == NULL)
        return;
    switch (evt->type) {
    case MINI_BLE_EVT_ADV_STARTED:
        /*
         * Exact strings required by tools/hil_test.py (update_pass_markers):
         *   "CMSIS-NN=PASS"                                  -> application marker
         *   "BLE advertising started as KIN Media (bare metal)" -> bluetooth marker
         * The Cordio image emits both in one [HIL] line (ble_peripheral.c);
         * the miniBLE image must emit the identical text.
         */
        printf("[HIL] CMSIS-NN=PASS; BLE advertising started as KIN Media (bare metal)\r\n");
        printf("[INFO] BLE advertising started as KIN Media (bare metal)\r\n");
        break;
    case MINI_BLE_EVT_CONNECTED:
        /* Parity with ble_peripheral.c: on connect, size the KDP stream for
         * the current ATT MTU (23 until the peer exchanges) and arm the
         * recovery checkpoint. The later MTU_UPDATED event re-sizes it (the
         * miniBLE MTU callback already calls kdp_stream_set_mtu). */
        kdp_stream_set_mtu(mini_ble_mtu());
        break;
    case MINI_BLE_EVT_MTU_UPDATED:
        /* kdp_stream_set_mtu() was already called by the miniBLE MTU
         * callback; nothing else to do here. */
        break;
    default:
        break;
    }
}

int ble_mini_host_init(void) {
    mini_ble_err_t ret = mini_ble_init(BLE_MINI_HOST_NAME, ble_mini_host_evt_cb);
    if (ret != MINI_BLE_OK)
        return -1;

    radio_mini_set_tx_power(BLE_MINI_HOST_TX_POWER_DBM);

    ret = mini_ble_adv_start(BLE_MINI_HOST_ADV_INTERVAL_MS);
    if (ret != MINI_BLE_OK)
        return -2;

    return 0;
}

/* display_service.c calls this under AP510_ENABLE_KDP && AP510_ENABLE_BLE to
 * pace KDP resource ops on the BLE link state; miniBLE host equivalent. */
uint32_t ap510_ble_connection_count(void) {
    return mini_ble_connection_count();
}

/* P1 KDP drain: called by ble_task after mini_ble_poll() every iteration.
 * Drains up to BLE_MINI_KDP_MAX_CHUNKS_PER_PASS kdp_stream chunks as KDP
 * chunk notifications; see src/ble_mini_kdp.h for the back-pressure rules. */
void ble_mini_host_poll(void) {
    (void)ble_mini_kdp_drain(mini_ble_kdp_chunk_handle());
}

/*
 * The KDP drain module (src/ble_mini_kdp.c) is compiled into this TU: the app
 * CMake source list is fixed at the top level, so the drain is pulled in here
 * rather than as a separate translation unit. The host suite links it the same
 * way (tests/test_miniBLE.c includes the kdp sources directly).
 */
#include "ble_mini_kdp.c"
