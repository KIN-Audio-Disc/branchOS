#include "miniuwb/miniuwb_modules.h"

#include <stdio.h>

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); return 1; } \
} while (0)

static mu_action_t make(uint8_t type, uint32_t now_ms, uint16_t session_id,
                        uint32_t ticks)
{
    mu_action_t action;
    action.type = type;
    action.role = (uint8_t)MU_STATE_UNINIT;
    action.flags = 0u;
    action.reserved0 = 0u;
    action.session_id = session_id;
    action.peer_id = 3u;
    action.now_ms = now_ms;
    action.value = ticks;
    return action;
}

static int setup(mu_engine_t *engine)
{
    mu_event_t event;
    mu_action_t action = make((uint8_t)MU_ACT_INIT, 10u, 0u, 0u);
    CHECK(mu_dispatch(engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SET_ROLE, 20u, 0u, 0u);
    action.role = (uint8_t)MU_STATE_TAG;
    CHECK(mu_dispatch(engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SESSION_START, 30u, 0u, 0u);
    CHECK(mu_dispatch(engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.session_id == 1u);
    return 0;
}

static mu_status_t observe(mu_engine_t *engine, uint32_t now_ms,
                           uint16_t session_id, uint32_t ticks, mu_event_t *event)
{
    mu_action_t action = make((uint8_t)MU_ACT_OBSERVE, now_ms, session_id, ticks);
    return mu_dispatch(engine, &action, event);
}

int main(void)
{
    mu_engine_t engine;
    mu_event_t event;
    mu_range_t range;
    mu_action_t action;
    uint32_t i;
    const uint32_t ticks[4] = { 100u, 102u, 98u, 101u };

    mu_engine_zero(&engine);
    CHECK(setup(&engine) == 0);
    CHECK(mu_last_range(&engine, 1u, &range) == MU_STATUS_STATE);
    for (i = 0u; i < 4u; ++i) {
        mu_status_t status = observe(&engine, 40u + i * 10u, 1u, ticks[i], &event);
        CHECK(status == MU_STATUS_OK);
        if (i < 3u) {
            CHECK(event.type == (uint8_t)MU_EVT_NONE);
        } else {
            CHECK(event.type == (uint8_t)MU_EVT_RANGING_DONE);
            CHECK(event.ticks == 100u);
        }
    }
    CHECK(mu_last_range(&engine, 1u, &range) == MU_STATUS_OK);
    CHECK(range.session_id == 1u && range.peer_id == 3u);
    CHECK(range.ticks == 100u);
    CHECK(range.distance_q16_mm == 400u); /* 100 * 262144 >> 16, projection only */
    CHECK(range.samples == 4u && range.observed_ms == 70u);
    CHECK(observe(&engine, 80u, 1u, 110u, &event) == MU_STATUS_OK);
    CHECK(event.type == (uint8_t)MU_EVT_NONE); /* one RANGING_DONE per session */
    CHECK(mu_last_range(&engine, 1u, &range) == MU_STATUS_OK);
    CHECK(range.ticks == 100u);

    /* A divergent window does not converge. */
    action = make((uint8_t)MU_ACT_SESSION_START, 100u, 0u, 0u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.session_id == 2u);
    for (i = 0u; i < 4u; ++i) {
        uint32_t value = (i % 2u) ? 200u : 100u;
        CHECK(observe(&engine, 110u + i * 10u, 2u, value, &event) == MU_STATUS_OK);
        CHECK(event.type == (uint8_t)MU_EVT_NONE);
    }
    CHECK(mu_last_range(&engine, 2u, &range) == MU_STATUS_STATE);

    /* Host-supplied Q16 scale changes projection without any PHY claim. */
    CHECK(mu_configure(&engine, 131072u, 1000u, 250u) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SESSION_START, 200u, 0u, 0u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.session_id == 3u);
    for (i = 0u; i < 4u; ++i) {
        CHECK(observe(&engine, 210u + i * 10u, 3u, 100u, &event) == MU_STATUS_OK);
    }
    CHECK(event.type == (uint8_t)MU_EVT_RANGING_DONE);
    CHECK(mu_last_range(&engine, 3u, &range) == MU_STATUS_OK);
    CHECK(range.distance_q16_mm == 200u);

    CHECK(observe(&engine, 300u, 999u, 100u, &event) == MU_STATUS_BAD_ARG);
    CHECK(mu_last_range(&engine, 0u, &range) == MU_STATUS_BAD_ARG);
    CHECK(mu_last_range(0, 1u, &range) == MU_STATUS_BAD_ARG);

    puts("test_ranging: integer-tick convergence and host projection OK");
    return 0;
}
