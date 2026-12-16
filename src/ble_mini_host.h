/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef BLE_MINI_HOST_H
#define BLE_MINI_HOST_H

#include <stdint.h>

/* BLE device identity (names + UUIDs), single-sourced from tools/ble_ids.py
 * (docs/AUDIT_ARCH_DRAFT.md findings F-06/F-07) via src/ble_ids.h. */
#include "ble_ids.h"

/* Advertising identity + cadence for the miniBLE host (AP510_BLE_HOST=miniBLE).
 * The advertised local name (scan response) is what BLE scanners discover:
 * tools/ble_gatt_test.py discovers "KIN Media" (DEVICE_NAME), matching the
 * identity generated from src/ble_ids.h and used by ports/miniBLE. The RTT
 * marker text in ble_mini_host.c greps the identical name via tools/hil_test.py,
 * so the name contract is consistent end to end. */
#define BLE_MINI_HOST_NAME AP510_BLE_DEVICE_NAME
#define BLE_MINI_HOST_ADV_INTERVAL_MS 100U

/* CMSIS/DWT millisecond tick — not a scheduler call; owned by ports/miniBLE. */
uint32_t ap510_baremetal_tick_ms(void);

/* Initialize the miniBLE host and start the P0 advertising-only profile:
 * ap510_bond_store_init() restores the latest committed bond snapshot first
 * (parity with the Cordio boot ordering, docs/BLUETOOTH.md §GATT peripheral
 * — a store failure logs a diagnostic but does not abort the boot), then
 * mini_ble_init(BLE_MINI_HOST_NAME, cb) and mini_ble_adv_start().
 * Returns 0 on success, non-zero on failure.
 *
 * P2 bond persistence (docs/BLE_MIGRATION.md §3 P2 item 4): the event
 * callback feeds the host-neutral bond store (src/bond_store.c) from the
 * miniBLE PAIRING_COMPLETE and CCC_CHANGED events and answers LE LTK
 * requests from the store, so a bonded peer reconnects after reboot
 * without re-pairing. */
int ble_mini_host_init(void);

/* Run the P1 KDP drain (batched notify + back-pressure). ble_task calls this
 * after mini_ble_poll() each iteration: the ATT/GATT events polled above may
 * have subscribed the KDP chunk or raised an MTU change, and this pass then
 * pushes up to BLE_MINI_KDP_MAX_CHUNKS_PER_PASS stream chunks out on the KDP
 * chunk characteristic. See src/ble_mini_kdp.h. */
void ble_mini_host_poll(void);

#endif
