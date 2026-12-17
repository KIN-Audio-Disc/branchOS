#include "miniuwb/miniuwb_modules.h"

#include <stdio.h>

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); return 1; } \
} while (0)

static mu_action_t make(uint8_t type, uint8_t role, uint32_t now_ms)
{
    mu_action_t action;
    action.type = type;
    action.role = role;
    action.flags = 0u;
    action.reserved0 = 0u;
    action.session_id = 0u;
    action.peer_id = 0u;
    action.now_ms = now_ms;
    action.value = 0u;
    return action;
}

int main(void)
{
    mu_engine_t engine;
    mu_event_t event;
    mu_health_t health;
    mu_action_t action;

    mu_engine_zero(&engine);
    action = make((uint8_t)MU_ACT_SET_ROLE, (uint8_t)MU_STATE_ANCHOR, 1u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_STATE);

    action = make((uint8_t)MU_ACT_INIT, (uint8_t)MU_STATE_UNINIT, 10u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SET_ROLE, (uint8_t)MU_STATE_ANCHOR, 20u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.type == (uint8_t)MU_EVT_ROLE_CHANGED);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.state == (uint8_t)MU_STATE_ANCHOR && health.role == (uint8_t)MU_STATE_ANCHOR);

    action = make((uint8_t)MU_ACT_SET_ROLE, (uint8_t)MU_STATE_TAG, 30u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.state == (uint8_t)MU_STATE_TAG && health.role == (uint8_t)MU_STATE_TAG);

    action = make((uint8_t)MU_ACT_SET_ROLE, 99u, 40u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_UNSUPPORTED);
    action = make((uint8_t)MU_ACT_SET_ROLE, (uint8_t)MU_STATE_IDLE, 41u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_BAD_ARG);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.state == (uint8_t)MU_STATE_TAG);

    action = make((uint8_t)MU_ACT_SESSION_START, (uint8_t)MU_STATE_UNINIT, 50u);
    action.peer_id = 3u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.session_id == 1u);
    action = make((uint8_t)MU_ACT_SET_ROLE, (uint8_t)MU_STATE_ANCHOR, 60u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_BUSY);

    action = make((uint8_t)MU_ACT_SESSION_STOP, (uint8_t)MU_STATE_UNINIT, 70u);
    action.session_id = 1u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SET_ROLE, (uint8_t)MU_STATE_ANCHOR, 80u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.state == (uint8_t)MU_STATE_ANCHOR);

    puts("test_role_switch: anchor/tag switch, BUSY and refusals OK");
    return 0;
}
