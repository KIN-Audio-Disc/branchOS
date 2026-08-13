/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef BLE_MINI_HOST_H
#define BLE_MINI_HOST_H

/* Advertising identity + cadence for the miniBLE host (AP510_BLE_HOST=miniBLE).
 * The advertised local name (scan response) is what BLE scanners discover:
 * tools/ble_gatt_test.py discovers "KIN Media" (DEVICE_NAME), matching the
 * Cordio image's s_service.name (src/ble_peripheral.c). The RTT marker text in
 * ble_mini_host.c greps the identical name via tools/hil_test.py, so the name
 * contract is consistent end to end. */
#define BLE_MINI_HOST_NAME "KIN Media"
#define BLE_MINI_HOST_ADV_INTERVAL_MS 100U

/* Initialize the miniBLE host and start the P0 advertising-only profile:
 * mini_ble_init(BLE_MINI_HOST_NAME, cb) then mini_ble_adv_start().
 * Returns 0 on success, non-zero on failure. */
int ble_mini_host_init(void);

#endif
