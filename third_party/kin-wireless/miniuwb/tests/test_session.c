#include "miniuwb/miniuwb_modules.h"

#include <stdio.h>

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); return 1; } \
} while (0)

static mu_action_t make(uint8_t type, uint32_t now_ms)
{
    mu_action_t action;
    action.type = type;
    action.role = (uint8_t)MU_STATE_UNINIT;
    action.flags = 0u;
    action.reserved0 = 0u;
    action.session_id = 0u;
    action.peer_id = 0u;
    action.now_ms = now_ms;
    action.value = 0u;
    return action;
}

static mu_status_t start(mu_engine_t *engine, uint16_t peer, uint32_t now_ms,
                         mu_event_t *event)
{
    mu_action_t action = make((uint8_t)MU_ACT_SESSION_START, now_ms);
    action.peer_id = peer;
    return mu_dispatch(engine, &action, event);
}

static mu_status_t stop(mu_engine_t *engine, uint16_t session_id, uint32_t now_ms,
                        mu_event_t *event)
{
    mu_action_t action = make((uint8_t)MU_ACT_SESSION_STOP, now_ms);
    action.session_id = session_id;
    return mu_dispatch(engine, &action, event);
}

int main(void)
{
    mu_engine_t engine;
    mu_event_t event;
    mu_health_t health;
    mu_action_t role;
    uint16_t peer;
    uint32_t now_ms = 1000u;

    mu_engine_zero(&engine);
    {
        mu_action_t action = make((uint8_t)MU_ACT_INIT, 1000u);
        CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    }
    CHECK(start(&engine, 2u, now_ms++, &event) == MU_STATUS_STATE);

    role = make((uint8_t)MU_ACT_SET_ROLE, now_ms++);
    role.role = (uint8_t)MU_STATE_ANCHOR;
    CHECK(mu_dispatch(&engine, &role, &event) == MU_STATUS_OK);
    CHECK(start(&engine, 0u, now_ms, &event) == MU_STATUS_BAD_ARG);

    for (peer = 2u; peer <= 5u; ++peer) {
        CHECK(start(&engine, peer, now_ms++, &event) == MU_STATUS_OK);
        CHECK(event.type == (uint8_t)MU_EVT_SESSION_STARTED);
        CHECK(event.session_id == (uint16_t)(peer - 1u));
        CHECK(event.peer_id == peer);
    }
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.sessions == 4u);
    CHECK(start(&engine, 6u, now_ms++, &event) == MU_STATUS_FULL);

    CHECK(stop(&engine, 2u, now_ms++, &event) == MU_STATUS_OK);
    CHECK(event.type == (uint8_t)MU_EVT_SESSION_STOPPED);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.sessions == 3u);
    CHECK(stop(&engine, 2u, now_ms++, &event) == MU_STATUS_BAD_ARG);
    CHECK(start(&engine, 6u, now_ms++, &event) == MU_STATUS_OK);

    /* Peer slots are bounded independently of live sessions and retained. */
    CHECK(stop(&engine, 1u, now_ms++, &event) == MU_STATUS_OK);
    CHECK(stop(&engine, 3u, now_ms++, &event) == MU_STATUS_OK);
    CHECK(stop(&engine, 4u, now_ms++, &event) == MU_STATUS_OK);
    CHECK(stop(&engine, 5u, now_ms++, &event) == MU_STATUS_OK);
    for (peer = 7u; peer <= 9u; ++peer) {
        CHECK(start(&engine, peer, now_ms++, &event) == MU_STATUS_OK);
        CHECK(stop(&engine, event.session_id, now_ms++, &event) == MU_STATUS_OK);
    }
    CHECK(start(&engine, 10u, now_ms++, &event) == MU_STATUS_FULL);

    puts("test_session: bounded sessions, peers and start/stop OK");
    return 0;
}
