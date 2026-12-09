/* SPDX-License-Identifier: BSD-3-Clause */
/* Pure bond-event translation (P2): pairing key-mask mapping and CCCD value
 * projection, tested directly without the target BLE task or bond store. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ble_mini_bond_events.h"

int main(void) {
    mini_ble_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = MINI_BLE_EVT_PAIRING_COMPLETE;
    evt.conn_handle = 0x0123U;
    evt.status = 0U;
    evt.peer_addr_type = 1U;
    static const uint8_t peer[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};
    memcpy(evt.peer_addr, peer, sizeof(peer));

    ap510_bond_evt_t bond = ble_mini_pairing_bond_evt(
        &evt, (uint8_t)(SMP_KEY_DIST_ENC_KEY | SMP_KEY_DIST_ID_KEY | SMP_KEY_DIST_SIGN));
    assert(bond.type == AP510_BOND_EVT_PAIRING_COMPLETE);
    assert(bond.conn_handle == 0x0123U);
    assert(bond.status == 0U);
    assert(bond.peer_addr_type == 1U);
    assert(memcmp(bond.peer_addr, peer, sizeof(peer)) == 0);
    assert((bond.keys.key_mask & AP510_BOND_KEY_PEER_LTK) != 0U);
    assert((bond.keys.key_mask & AP510_BOND_KEY_IRK) != 0U);
    /* SIGN has no host-neutral bit and must not leak into the journal. */
    assert((bond.keys.key_mask & AP510_BOND_KEY_CSRK) == 0U);

    bond = ble_mini_pairing_bond_evt(&evt, 0U);
    assert(bond.keys.key_mask == 0U);

    evt.type = MINI_BLE_EVT_CCC_CHANGED;
    evt.attr_handle = 0x0004U;
    evt.value_len = 0x0002U;
    ap510_bond_evt_t ccc = ble_mini_ccc_bond_evt(&evt);
    assert(ccc.type == AP510_BOND_EVT_CCC_CHANGED);
    assert(ccc.conn_handle == 0x0123U);
    assert(ccc.ccc_value == 0x0002U);
    assert(memcmp(ccc.peer_addr, peer, sizeof(peer)) == 0);

    /* Translation is pure: neither source event nor caller state is mutated. */
    assert(evt.type == MINI_BLE_EVT_CCC_CHANGED);
    assert(evt.value_len == 0x0002U);
    printf("=== ble_mini_bond_events PASS ===\n");
    return 0;
}
