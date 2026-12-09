/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_BLE_MINI_BOND_EVENTS_H
#define AP510_BLE_MINI_BOND_EVENTS_H

/*
 * Pure translation from a miniBLE application event to the host-neutral
 * bond-store event. No stack calls, no globals: the caller obtains the SMP
 * key mask and the functions only build a value. Kept in a header so the
 * translation can be tested directly without linking the target BLE task.
 */
#include <string.h>

#include "bond_store.h"
#include "miniBLE.h"
#include "smp_mini.h"

static inline ap510_bond_evt_t ble_mini_pairing_bond_evt(const mini_ble_evt_t *evt,
                                                         uint8_t smp_key_mask) {
    ap510_bond_evt_t bond_evt;
    memset(&bond_evt, 0, sizeof(bond_evt));
    bond_evt.type = AP510_BOND_EVT_PAIRING_COMPLETE;
    bond_evt.conn_handle = evt->conn_handle;
    bond_evt.status = evt->status;
    memcpy(bond_evt.peer_addr, evt->peer_addr, sizeof(bond_evt.peer_addr));
    bond_evt.peer_addr_type = evt->peer_addr_type;

    /* Numerically identical today, but translate explicitly so a drift in
     * either header cannot silently corrupt the journal key mask. */
    if ((smp_key_mask & SMP_KEY_DIST_ENC_KEY) != 0U)
        bond_evt.keys.key_mask |= AP510_BOND_KEY_PEER_LTK;
    if ((smp_key_mask & SMP_KEY_DIST_ID_KEY) != 0U)
        bond_evt.keys.key_mask |= AP510_BOND_KEY_IRK;
    return bond_evt;
}

static inline ap510_bond_evt_t ble_mini_ccc_bond_evt(const mini_ble_evt_t *evt) {
    ap510_bond_evt_t bond_evt;
    memset(&bond_evt, 0, sizeof(bond_evt));
    bond_evt.type = AP510_BOND_EVT_CCC_CHANGED;
    bond_evt.conn_handle = evt->conn_handle;
    /* miniBLE.h: attr_handle + value_len = new CCCD value. */
    bond_evt.ccc_value = evt->value_len;
    memcpy(bond_evt.peer_addr, evt->peer_addr, sizeof(bond_evt.peer_addr));
    bond_evt.peer_addr_type = evt->peer_addr_type;
    return bond_evt;
}

#endif /* AP510_BLE_MINI_BOND_EVENTS_H */
