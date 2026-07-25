/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_BOND_STORE_H
#define AP510_BOND_STORE_H

#include "ns_ble.h"

typedef enum {
    AP510_BOND_STORE_OK = 0,
    AP510_BOND_STORE_ERR_ENTROPY,
    AP510_BOND_STORE_ERR_MRAM,
    AP510_BOND_STORE_ERR_FORMAT,
} ap510_bond_store_status_t;

ap510_bond_store_status_t ap510_bond_store_init(void);
void ap510_bond_store_handle_event(const ns_ble_event_t *event);
ap510_bond_store_status_t ap510_bond_store_last_status(void);

#endif
