/* SPDX-License-Identifier: BSD-3-Clause */
/* Connection lifecycle regression suite. The first case is the Lite defect:
 * after the first disconnect the image never re-armed or freed its slot, so a
 * second CONNECT_IND was refused. */
#include "minible/minible_abi.h"
#include "minible/minible_modules.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            return 1;                                                                  \
        }                                                                              \
    } while (0)

static mb_event_t event(int32_t type, int32_t handle, const uint8_t *addr,
                        int32_t addr_type, int32_t value) {
    mb_event_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = type;
    evt.handle = handle;
    evt.addr_type = addr_type;
    evt.value = value;
    if (addr != NULL) {
        memcpy(evt.addr, addr, sizeof(evt.addr));
    }
    return evt;
}

static int second_connection_after_disconnect(void) {
    mb_engine_t engine;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    CHECK(mb_init(&engine) == MB_OK);
    const uint8_t peer[MB_LIMIT_ADDR_LEN] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};

    mb_event_t adv = event(MB_EVT_ADV_STARTED, 0, NULL, 0, 0);
    CHECK(mb_lifecycle_step(&engine, &adv, actions, 4) == 0);
    int32_t state = 0;
    int32_t slot = -1;
    CHECK(mb_lifecycle_state(&engine, 0, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_ADVERTISING);

    mb_event_t connect = event(MB_EVT_CONNECT_IND, 0x0800, peer, 0, 0);
    CHECK(mb_lifecycle_step(&engine, &connect, actions, 4) == 0);
    CHECK(mb_lifecycle_state(&engine, 0x0800, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_CONNECTED && slot == 0);
    CHECK(mb_lifecycle_accept(&engine, 0x0800) == 1);

    mb_event_t disconnect = event(MB_EVT_DISCONNECT_IND, 0x0800, peer, 0, 0);
    CHECK(mb_lifecycle_step(&engine, &disconnect, actions, 4) == 1);
    CHECK(actions[0].type == MB_ACT_ADV_RESTART);
    CHECK(mb_lifecycle_state(&engine, 0x0800, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_IDLE && slot == -1); /* slot released, not leaked */
    CHECK(mb_lifecycle_accept(&engine, 0x0800) == 0);

    mb_action_t intent;
    CHECK(mb_lifecycle_take_intent(&engine, &intent) == 1);
    CHECK(intent.type == MB_ACT_ADV_RESTART);
    CHECK(mb_lifecycle_step(&engine, &adv, actions, 4) == 0);
    CHECK(mb_lifecycle_state(&engine, 0, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_ADVERTISING);

    /* The regression: a different handle for the same peer is accepted and
     * lands in the SAME slot, because the disconnect cleared it. */
    mb_event_t second = event(MB_EVT_CONNECT_IND, 0x0801, peer, 0, 0);
    CHECK(mb_lifecycle_step(&engine, &second, actions, 4) == 0);
    CHECK(mb_lifecycle_state(&engine, 0x0801, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_CONNECTED && slot == 0);
    mb_health_t health;
    CHECK(mb_health_get(&engine, &health) == MB_OK);
    CHECK(health.connect_inds == 2 && health.connect_accepts == 2);
    CHECK(health.disconnects == 1 && health.connect_refusals == 0);
    CHECK(mb_shutdown(&engine) == MB_OK);
    return 0;
}

static int disconnect_full_action_queue_is_atomic(void) {
    mb_engine_t engine;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    CHECK(mb_init(&engine) == MB_OK);
    const uint8_t peer[MB_LIMIT_ADDR_LEN] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};

    mb_event_t adv = event(MB_EVT_ADV_STARTED, 0, NULL, 0, 0);
    CHECK(mb_lifecycle_step(&engine, &adv, actions, 4) == 0);
    mb_event_t connect = event(MB_EVT_CONNECT_IND, 0x0800, peer, 0, 0);
    CHECK(mb_lifecycle_step(&engine, &connect, actions, 4) == 0);
    int32_t state = 0;
    int32_t slot = -1;
    CHECK(mb_lifecycle_state(&engine, 0x0800, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_CONNECTED && slot == 0);

    mb_health_t before, after;
    CHECK(mb_health_get(&engine, &before) == MB_OK);
    mb_event_t disconnect = event(MB_EVT_DISCONNECT_IND, 0x0800, peer, 0, 0);
    /* Capacity zero is the exact exhausted state: no room for the mandatory
     * ADV_RESTART. The refusal must not clear the live connection. */
    CHECK(mb_lifecycle_step(&engine, &disconnect, actions, 0) == MB_ERR_FULL);
    CHECK(mb_lifecycle_state(&engine, 0x0800, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_CONNECTED && slot == 0);
    CHECK(engine.lifecycle.slot[0] == MB_SLOT_ACTIVE);
    CHECK(engine.lifecycle.handle[0] == 0x0800);
    CHECK(engine.lifecycle.connections == 1 && engine.lifecycle.adv_intent == 0);
    CHECK(mb_health_get(&engine, &after) == MB_OK);
    CHECK(after.disconnects == before.disconnects);
    CHECK(after.recovery_actions == before.recovery_actions);
    CHECK(after.adv_restarts == before.adv_restarts);

    /* Free the action capacity and retry the same event: it must commit once,
     * emit ADV_RESTART, and leave the slot reusable for the second link. */
    CHECK(mb_lifecycle_step(&engine, &disconnect, actions,
                            MB_LIMIT_ACTION_QUEUE_MAX) == 1);
    CHECK(actions[0].type == MB_ACT_ADV_RESTART);
    CHECK(mb_lifecycle_state(&engine, 0x0800, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_IDLE && slot == -1);
    mb_action_t intent;
    CHECK(mb_lifecycle_take_intent(&engine, &intent) == 1);
    CHECK(intent.type == MB_ACT_ADV_RESTART);
    CHECK(mb_health_get(&engine, &after) == MB_OK);
    CHECK(after.adv_restarts == before.adv_restarts + 1);
    CHECK(mb_lifecycle_step(&engine, &adv, actions, 4) == 0);

    mb_event_t second = event(MB_EVT_CONNECT_IND, 0x0801, peer, 0, 0);
    CHECK(mb_lifecycle_step(&engine, &second, actions, 4) == 0);
    CHECK(mb_lifecycle_state(&engine, 0x0801, &state, &slot) == MB_OK);
    CHECK(state == MB_STATE_CONNECTED && slot == 0);
    CHECK(mb_health_get(&engine, &after) == MB_OK);
    CHECK(after.connect_accepts == 2 && after.connect_refusals == 0);
    CHECK(after.disconnects == before.disconnects + 1);
    CHECK(mb_shutdown(&engine) == MB_OK);
    return 0;
}

static int stale_slot_reclaimed(void) {
    mb_engine_t engine;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    CHECK(mb_init(&engine) == MB_OK);
    const uint8_t peer[MB_LIMIT_ADDR_LEN] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    mb_event_t connect = event(MB_EVT_CONNECT_IND, 0x0100, peer, 1, 0);
    CHECK(mb_lifecycle_step(&engine, &connect, actions, 4) == 0);

    mb_event_t stale = event(MB_EVT_CONNECTION_STALE, 0x0100, peer, 1, 0);
    CHECK(mb_lifecycle_step(&engine, &stale, actions, 4) == 1);
    CHECK(engine.lifecycle.slot[0] == MB_SLOT_STALE);
    CHECK(engine.lifecycle.connections == 0 && engine.lifecycle.stale == 1);

    /* Same peer: the stale slot is reclaimed before any free slot is used. */
    mb_event_t again = event(MB_EVT_CONNECT_IND, 0x0101, peer, 1, 0);
    CHECK(mb_lifecycle_step(&engine, &again, actions, 4) == 0);
    CHECK(engine.lifecycle.slot[0] == MB_SLOT_ACTIVE);
    CHECK(engine.lifecycle.handle[0] == 0x0101);
    CHECK(engine.lifecycle.stale == 0);
    mb_health_t health;
    CHECK(mb_health_get(&engine, &health) == MB_OK);
    CHECK(health.slot_reuses == 1);

    /* A duplicate handle is refused without consuming another slot. */
    CHECK(mb_lifecycle_step(&engine, &again, actions, 4) == MB_ERR_STATE);
    CHECK(mb_health_get(&engine, &health) == MB_OK);
    CHECK(health.connect_refusals == 1);
    return 0;
}

static int bond_restore_intent(void) {
    mb_engine_t engine;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    CHECK(mb_init(&engine) == MB_OK);
    const uint8_t peer[MB_LIMIT_ADDR_LEN] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    mb_event_t connect = event(MB_EVT_CONNECT_IND, 0x0300, peer, 0, 1 /* bonded */);
    CHECK(mb_lifecycle_step(&engine, &connect, actions, 4) == 1);
    CHECK(actions[0].type == MB_ACT_LTK_LOOKUP);
    CHECK(actions[0].handle == 0x0300 && actions[0].value == 0);

    mb_event_t pairing = event(MB_EVT_PAIRING_COMPLETE, 0x0300, peer, 0,
                               MB_LIMIT_SMP_KEY_ENC | MB_LIMIT_SMP_KEY_ID);
    for (int32_t i = 0; i < MB_LIMIT_LTK_LEN; ++i) {
        pairing.payload[i] = (uint8_t)(0xA0 + i);
    }
    CHECK(mb_bond_store(&engine, &pairing, pairing.payload, MB_LIMIT_LTK_LEN) == MB_OK);

    mb_event_t request = event(MB_EVT_LTK_REQUEST, 0x0300, peer, 0, 0);
    uint8_t ltk[MB_LIMIT_LTK_LEN];
    int32_t ltk_len = 0;
    CHECK(mb_bond_event(&engine, &request, actions, 4, ltk, sizeof(ltk), &ltk_len) == MB_OK);
    CHECK(ltk_len == MB_LIMIT_LTK_LEN && ltk[0] == 0xA0 && ltk[15] == 0xAF);
    CHECK(actions[0].type == MB_ACT_LTK_REPLY);
    return 0;
}

int main(void) {
    if (second_connection_after_disconnect() != 0 ||
        disconnect_full_action_queue_is_atomic() != 0 ||
        stale_slot_reclaimed() != 0 || bond_restore_intent() != 0) {
        return 1;
    }
    printf("connection-lifecycle: 4 cases OK (second_connection_after_disconnect)\n");
    return 0;
}
