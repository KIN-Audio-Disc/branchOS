/* SPDX-License-Identifier: BSD-3-Clause */
/* Adapter-boundary proof: miniBLE application events become engine events,
 * and the engine — not the host — accepts a second connection after the
 * first disconnect. Bond projection and MRAM journal translation are checked
 * at the same seam. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ble_mini_engine_adapter.h"
#include "minible/minible_abi.h"
#include "smp_mini.h"

static mini_ble_evt_t base_evt(mini_ble_evt_type_t type, uint16_t handle) {
    mini_ble_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = type;
    evt.conn_handle = handle;
    evt.peer_addr_type = 1U;
    static const uint8_t peer[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};
    memcpy(evt.peer_addr, peer, sizeof(peer));
    return evt;
}

int main(void) {
    static const uint8_t ltk[MB_LIMIT_LTK_LEN] = {
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
        0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10,
    };

    /* Pure translation, including the two values the engine owns. */
    mini_ble_evt_t pairing = base_evt(MINI_BLE_EVT_PAIRING_COMPLETE, 0x0123U);
    pairing.status = 0U;
    mb_event_t mb;
    assert(ble_mini_adapter_map_event(
        &pairing, (uint8_t)(SMP_KEY_DIST_ENC_KEY | SMP_KEY_DIST_ID_KEY), ltk, false, &mb));
    assert(mb.type == MB_EVT_PAIRING_COMPLETE);
    assert(mb.handle == 0x0123 && mb.status == 0 &&
           mb.value == (SMP_KEY_DIST_ENC_KEY | SMP_KEY_DIST_ID_KEY));
    assert(memcmp(mb.addr, pairing.peer_addr, sizeof(mb.addr)) == 0);
    assert(memcmp(mb.payload, ltk, sizeof(ltk)) == 0);
    assert(pairing.status == 0U); /* source event untouched */

    /* Engine bond projection + bounded LTK reply action. */
    mb_engine_t engine;
    assert(mb_init(&engine) == MB_OK);
    int32_t ignored_len = 0;
    assert(mb_bond_event(&engine, &mb, NULL, 0, NULL, 0, &ignored_len) == MB_OK);
    mb_health_t health;
    assert(mb_health_get(&engine, &health) == MB_OK);
    assert(health.bond_records == 1);

    mini_ble_evt_t request = base_evt(MINI_BLE_EVT_LTK_REQUEST, 0x0124U);
    memcpy(request.peer_addr, pairing.peer_addr, sizeof(request.peer_addr));
    mb_event_t req_mb;
    assert(ble_mini_adapter_map_event(&request, 0U, NULL, false, &req_mb));
    mb_action_t bond_actions[4];
    uint8_t reply_ltk[MB_LIMIT_LTK_LEN] = {0};
    int32_t reply_len = 0;
    /* mb_bond_event returns MB_OK (not an action count) and writes the
     * LTK_REPLY action into the caller's queue. */
    assert(mb_bond_event(&engine, &req_mb, bond_actions, 4, reply_ltk, sizeof(reply_ltk),
                         &reply_len) == MB_OK);
    assert(bond_actions[0].type == MB_ACT_LTK_REPLY && reply_len == MB_LIMIT_LTK_LEN);
    assert(memcmp(reply_ltk, ltk, sizeof(ltk)) == 0);

    /* MRAM journal projection stays in the adapter, with the engine's key
     * mask (not a second key-mask table) driving the journal bits. */
    static const uint8_t irk[MB_LIMIT_LTK_LEN] = {0xA5};
    ap510_bond_evt_t persist;
    ble_mini_adapter_persist_pairing(&mb, irk, &persist);
    assert(persist.type == AP510_BOND_EVT_PAIRING_COMPLETE);
    assert((persist.keys.key_mask & AP510_BOND_KEY_PEER_LTK) != 0U);
    assert((persist.keys.key_mask & AP510_BOND_KEY_IRK) != 0U);
    assert((persist.keys.key_mask & AP510_BOND_KEY_CSRK) == 0U);
    assert(memcmp(persist.keys.ltk, ltk, sizeof(ltk)) == 0);
    mb_event_t ccc = mb;
    ccc.type = MB_EVT_CCCD_CHANGED;
    ccc.value = 0x0002;
    ble_mini_adapter_persist_ccc(&ccc, &persist);
    assert(persist.type == AP510_BOND_EVT_CCC_CHANGED && persist.ccc_value == 2U);

    /* The board defect: engine lifecycle must free the slot and re-advertise
     * after DISCONNECT_IND, then accept a second CONNECT_IND. */
    mb_engine_t lc;
    assert(mb_init(&lc) == MB_OK);
    mb_action_t actions[8];
    mini_ble_evt_t adv = base_evt(MINI_BLE_EVT_ADV_STARTED, 0U);
    mb_event_t adv_mb;
    assert(ble_mini_adapter_map_event(&adv, 0U, NULL, false, &adv_mb));
    assert(mb_lifecycle_step(&lc, &adv_mb, actions, 8) == 0);

    mini_ble_evt_t connected = base_evt(MINI_BLE_EVT_CONNECTED, 1U);
    mb_event_t connect_mb;
    assert(ble_mini_adapter_map_event(&connected, 0U, NULL, false, &connect_mb));
    assert(mb_lifecycle_step(&lc, &connect_mb, actions, 8) == 0);
    assert(mb_lifecycle_accept(&lc, 1) == 1);

    mini_ble_evt_t disconnected = base_evt(MINI_BLE_EVT_DISCONNECTED, 1U);
    mb_event_t disc_mb;
    assert(ble_mini_adapter_map_event(&disconnected, 0U, NULL, false, &disc_mb));
    assert(mb_lifecycle_step(&lc, &disc_mb, actions, 8) == 1);
    assert(actions[0].type == MB_ACT_ADV_RESTART);
    mb_action_t intent;
    assert(mb_lifecycle_take_intent(&lc, &intent) == 1);
    assert(intent.type == MB_ACT_ADV_RESTART);
    assert(mb_lifecycle_accept(&lc, 1) == 0);

    assert(mb_lifecycle_step(&lc, &adv_mb, actions, 8) == 0);
    connected.conn_handle = 2U;
    assert(ble_mini_adapter_map_event(&connected, 0U, NULL, false, &connect_mb));
    assert(mb_lifecycle_step(&lc, &connect_mb, actions, 8) == 0);
    assert(mb_lifecycle_accept(&lc, 2) == 1);
    assert(mb_health_get(&lc, &health) == MB_OK);
    assert(health.connect_accepts == 2 && health.disconnects == 1 && health.adv_restarts == 1);
    assert(lc.lifecycle.slot[0] == MB_SLOT_ACTIVE && lc.lifecycle.handle[0] == 2);

    printf("=== ble_mini_engine_adapter PASS ===\n");
    return 0;
}
