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

/* Run the P1 KDP drain (batched notify + back-pressure). ble_task calls this
 * after mini_ble_poll() each iteration: the ATT/GATT events polled above may
 * have subscribed the KDP chunk or raised an MTU change, and this pass then
 * pushes up to BLE_MINI_KDP_MAX_CHUNKS_PER_PASS stream chunks out on the KDP
 * chunk characteristic. See src/ble_mini_kdp.h. */
void ble_mini_host_poll(void);

#endif
