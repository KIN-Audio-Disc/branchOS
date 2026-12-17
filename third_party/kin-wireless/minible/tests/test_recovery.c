/* SPDX-License-Identifier: BSD-3-Clause */
/* Recovery detectors: caller-supplied clock, returned actions, no resets. */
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

static int32_t feed(mb_engine_t *engine, int32_t type, uint32_t now_ms,
                    mb_action_t *actions, int32_t capacity) {
    mb_event_t event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    return mb_health_event(engine, &event, now_ms, actions, capacity);
}

static int healthy_link_never_rearms(void) {
    mb_engine_t engine;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    CHECK(mb_init(&engine) == MB_OK);
    CHECK(feed(&engine, MB_EVT_CONNECT_IND, 1000U, actions, 4) == 0);
    CHECK(feed(&engine, MB_EVT_MTU_UPDATED, 1100U, actions, 4) == 0);
    CHECK(engine.recovery.link_healthy == 1);
    CHECK(engine.recovery.conn_stale_deadline == 0U);
    /* No stale re-arm on a usable link, even long after the connect window. */
    CHECK(mb_health_tick(&engine, 31000U, actions, 4) == 0);
    CHECK(feed(&engine, MB_EVT_DISCONNECT_IND, 31000U, actions, 4) == 0);
    CHECK(engine.recovery.conn_drop_streak == 0);
    CHECK(feed(&engine, MB_EVT_ADV_STARTED, 31100U, actions, 4) == 0);
    CHECK(mb_health_tick(&engine, 40000U, actions, 4) == 0);
    return 0;
}

static int two_unusable_connections_rearm(void) {
    mb_engine_t engine;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    CHECK(mb_init(&engine) == MB_OK);
    CHECK(feed(&engine, MB_EVT_CONNECT_IND, 0U, actions, 4) == 0);
    CHECK(feed(&engine, MB_EVT_DISCONNECT_IND, 10U, actions, 4) == 0);
    CHECK(feed(&engine, MB_EVT_CONNECT_IND, 100U, actions, 4) == 0);
    const int32_t emitted = feed(&engine, MB_EVT_DISCONNECT_IND, 110U, actions, 4);
    CHECK(emitted == 1 && actions[0].type == MB_ACT_RESET_REARM);
    CHECK(mb_recovery_cause(&engine.recovery) == MB_CAUSE_CONN_DROP);
    CHECK(strcmp(mb_recovery_cause_name(MB_CAUSE_CONN_DROP), "MB_CAUSE_CONN_DROP") == 0);
    CHECK(engine.recovery.conn_drops == 2 && engine.recovery.conn_drop_streak == 0);
    return 0;
}

static int advertising_verify_budget(void) {
    mb_engine_t engine;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    CHECK(mb_init(&engine) == MB_OK);
    CHECK(feed(&engine, MB_EVT_ADV_STOPPED, 0U, actions, 4) == 0);
    uint32_t now = MB_LIMIT_ADV_VERIFY_MS;
    for (int32_t i = 0; i < MB_LIMIT_ADV_VERIFY_MAX_RESETS; ++i) {
        const int32_t emitted = mb_health_tick(&engine, now, actions, 4);
        CHECK(emitted == 1 && actions[0].type == MB_ACT_RESET_REARM);
        CHECK(mb_recovery_cause(&engine.recovery) == MB_CAUSE_ADV_VERIFY);
        CHECK(mb_health_rearm_done(&engine, now) == MB_OK);
        now += MB_LIMIT_ADV_VERIFY_RETRY_MS;
    }
    CHECK(engine.recovery.controller_resets == MB_LIMIT_ADV_VERIFY_MAX_RESETS);
    /* Exhaust once, then stay quiet until advertising actually returns. */
    CHECK(mb_health_tick(&engine, now, actions, 4) == 1);
    CHECK(actions[0].type == MB_ACT_EXHAUSTED);
    CHECK(mb_health_tick(&engine, now + 1000U, actions, 4) == 0);
    CHECK(feed(&engine, MB_EVT_ADV_STARTED, now + 1001U, actions, 4) == 0);
    CHECK(engine.recovery.adv_verify_resets == 0);
    return 0;
}

static int stale_and_hci_watchdogs(void) {
    mb_engine_t engine;
    mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
    CHECK(mb_init(&engine) == MB_OK);
    CHECK(feed(&engine, MB_EVT_CONNECT_IND, 0U, actions, 4) == 0);
    CHECK(mb_health_tick(&engine, MB_LIMIT_CONN_STALE_MS, actions, 4) == 1);
    CHECK(mb_recovery_cause(&engine.recovery) == MB_CAUSE_CONN_STALE);
    CHECK(mb_health_rearm_done(&engine, MB_LIMIT_CONN_STALE_MS) == MB_OK);
    CHECK(engine.recovery.conn_stale_resets == 1);
    CHECK(mb_health_tick(&engine, MB_LIMIT_HCI_ALIVE_TIMEOUT_MS, actions, 4) == 0);
    CHECK(engine.recovery.hci_wedges == 1);
    /* Latched: silence past the deadline does not count again. */
    CHECK(mb_health_tick(&engine, MB_LIMIT_HCI_ALIVE_TIMEOUT_MS + 5000U,
                         actions, 4) == 0);
    CHECK(engine.recovery.hci_wedges == 1);
    CHECK(feed(&engine, MB_EVT_HCI_ACTIVITY,
               MB_LIMIT_HCI_ALIVE_TIMEOUT_MS + 5001U, actions, 4) == 0);
    CHECK(engine.recovery.hci_wedged == 0);
    return 0;
}

int main(void) {
    if (healthy_link_never_rearms() != 0 || two_unusable_connections_rearm() != 0 ||
        advertising_verify_budget() != 0 || stale_and_hci_watchdogs() != 0) {
        return 1;
    }
    printf("recovery: 4 detector cases OK (clock supplied by caller)\n");
    return 0;
}
