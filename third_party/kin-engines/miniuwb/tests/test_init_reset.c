#include "miniuwb/miniuwb_modules.h"

#include <stdio.h>

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); return 1; } \
} while (0)

static mu_action_t act(uint8_t type, uint32_t now_ms)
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

int main(void)
{
    mu_engine_t engine;
    mu_action_t action;
    mu_event_t event;
    mu_health_t health;
    mu_status_t status;

    mu_engine_zero(&engine);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.state == (uint8_t)MU_STATE_UNINIT);

    action = act((uint8_t)MU_ACT_INIT, 1000u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.type == (uint8_t)MU_EVT_INIT);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.state == (uint8_t)MU_STATE_IDLE);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_STATE);
    CHECK(event.type == (uint8_t)MU_EVT_NONE);

    action = act((uint8_t)MU_ACT_RESET, 1100u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.type == (uint8_t)MU_EVT_RESET_DONE);

    mu_engine_zero(&engine);
    CHECK(mu_dispatch(0, &action, &event) == MU_STATUS_BAD_ARG);
    CHECK(mu_dispatch(&engine, 0, &event) == MU_STATUS_BAD_ARG);
    CHECK(mu_configure(&engine, 0u, 100u, 100u) == MU_STATUS_BAD_ARG);
    action = act((uint8_t)MU_ACT_INIT, 0u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = act((uint8_t)MU_ACT_SET_ROLE, 10u);
    action.role = (uint8_t)MU_STATE_ANCHOR;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = act((uint8_t)MU_ACT_SESSION_START, 20u);
    action.peer_id = 11u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = act((uint8_t)MU_ACT_RESET, 30u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_BUSY);
    action = act((uint8_t)MU_ACT_SESSION_STOP, 40u);
    action.session_id = 1u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);

    action = act((uint8_t)MU_ACT_SHUTDOWN, 50u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.state == (uint8_t)MU_STATE_SHUTDOWN);
    action = act((uint8_t)MU_ACT_SET_ROLE, 60u);
    action.role = (uint8_t)MU_STATE_TAG;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_STATE);
    action = act((uint8_t)MU_ACT_INIT, 70u);
    status = mu_dispatch(&engine, &action, &event);
    CHECK(status == MU_STATUS_OK);
    CHECK(event.type == (uint8_t)MU_EVT_INIT);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.state == (uint8_t)MU_STATE_IDLE);

    puts("test_init_reset: init/reset/shutdown/re-init OK");
    return 0;
}
