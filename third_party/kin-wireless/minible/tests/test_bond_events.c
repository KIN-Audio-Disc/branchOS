/* SPDX-License-Identifier: BSD-3-Clause */
/* Bond projection: SMP key mask -> fixed record key mask, CCCD projection,
 * LTK lookup and the reconnect reply intent. */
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

static mb_event_t bond_event(int32_t type, const uint8_t *addr, int32_t addr_type,
                             int32_t value) {
    mb_event_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = type;
    evt.addr_type = addr_type;
    evt.value = value;
    memcpy(evt.addr, addr, sizeof(evt.addr));
    return evt;
}

int main(void) {
    mb_engine_t engine;
    CHECK(mb_init(&engine) == MB_OK);
    const uint8_t peer[MB_LIMIT_ADDR_LEN] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    uint8_t ltk[MB_LIMIT_LTK_LEN];
    for (int32_t i = 0; i < MB_LIMIT_LTK_LEN; ++i) {
        ltk[i] = (uint8_t)(i + 1);
    }

    mb_event_t pairing = bond_event(MB_EVT_PAIRING_COMPLETE, peer, 0,
                                    MB_LIMIT_SMP_KEY_ENC | MB_LIMIT_SMP_KEY_ID);
    CHECK(mb_bond_store(&engine, &pairing, ltk, sizeof(ltk)) == MB_OK);
    CHECK(engine.bond.count == 1);
    CHECK(engine.bond.key_mask[0] ==
          (MB_LIMIT_BOND_KEY_PEER_LTK | MB_LIMIT_BOND_KEY_IRK));
    CHECK(strcmp(mb_bond_key_name(MB_LIMIT_BOND_KEY_PEER_LTK), "PEER_LTK") == 0);

    uint8_t found[MB_LIMIT_LTK_LEN];
    CHECK(mb_bond_lookup(&engine, peer, 0, found, sizeof(found)) == MB_OK);
    CHECK(memcmp(found, ltk, sizeof(ltk)) == 0);
    CHECK(mb_bond_lookup(&engine, peer, 1, found, sizeof(found)) == MB_ERR_NOT_FOUND);

    mb_event_t cccd = bond_event(MB_EVT_CCCD_CHANGED, peer, 0, MB_LIMIT_CCCD_NOTIFY);
    CHECK(mb_bond_store(&engine, &cccd, NULL, 0) == MB_OK);
    CHECK(engine.bond.cccd[0] == MB_LIMIT_CCCD_NOTIFY);
    CHECK((engine.bond.key_mask[0] & MB_LIMIT_BOND_KEY_IRK) != 0); /* keys unchanged */

    mb_event_t unknown = bond_event(MB_EVT_CCCD_CHANGED, peer, 1,
                                    MB_LIMIT_CCCD_INDICATE);
    CHECK(mb_bond_store(&engine, &unknown, NULL, 0) == MB_ERR_NOT_FOUND);

    mb_event_t request = bond_event(MB_EVT_LTK_REQUEST, peer, 0, 0);
    request.handle = 0x0400;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    int32_t out_len = 0;
    CHECK(mb_bond_event(&engine, &request, actions, 4, found, sizeof(found), &out_len) == MB_OK);
    CHECK(actions[0].type == MB_ACT_LTK_REPLY && actions[0].handle == 0x0400);
    CHECK(out_len == MB_LIMIT_LTK_LEN && memcmp(found, ltk, sizeof(ltk)) == 0);

    /* An unpaired peer gets a zero-length (negative) reply, not a stale key. */
    const uint8_t stranger[MB_LIMIT_ADDR_LEN] = {0x99, 0x99, 0x99, 0x99, 0x99, 0x99};
    mb_event_t no_bond = bond_event(MB_EVT_LTK_REQUEST, stranger, 0, 0);
    CHECK(mb_bond_event(&engine, &no_bond, actions, 4, found, sizeof(found), &out_len) == MB_OK);
    CHECK(out_len == 0 && actions[0].type == MB_ACT_LTK_REPLY && actions[0].value == 0);

    mb_health_t health;
    CHECK(mb_health_get(&engine, &health) == MB_OK);
    CHECK(health.bond_records == 1 && health.ltk_lookups == 2);
    return 0;
}
