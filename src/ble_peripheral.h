/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_BLE_PERIPHERAL_H
#define AP510_BLE_PERIPHERAL_H

#include <stdint.h>

typedef enum {
    AP510_BLE_OK = 0,
    AP510_BLE_ERR_SERVICE = 1,
    AP510_BLE_ERR_RADIO = 2,
    AP510_BLE_ERR_BOND_STORE = 3,
} ap510_ble_status_t;

ap510_ble_status_t ap510_ble_init(void);
void ap510_ble_poll(void);
void ap510_ble_idle(void);
uint32_t ap510_ble_connection_count(void);

#endif
