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

int main(void)
{
    mu_engine_t engine;
    mu_event_t event;
    mu_health_t health;
    mu_action_t action;

    /* Unsigned millisecond arithmetic wraps by definition. */
    CHECK(mu_ms_add(0xFFFFFFF0u, 64u) == 48u);
    CHECK(mu_ms_delta(48u, 0xFFFFFFF0u) == 64);
    CHECK(mu_ms_delta(0xFFFFFFF0u, 48u) == -64);
    CHECK(mu_ms_expired(48u, 48u) == 1);
    CHECK(mu_ms_expired(47u, 48u) == 0);
    CHECK(mu_ms_expired(0u, 0xFFFFFFF0u) == 1);
    CHECK(mu_ms_expired(0xFFFFFFF0u, 0u) == 0);

    mu_engine_zero(&engine);
    action = make((uint8_t)MU_ACT_INIT, 0xFFFFFFF0u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(mu_configure(&engine, 262144u, 64u, 20u) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SET_ROLE, 0xFFFFFFF4u);
    action.role = (uint8_t)MU_STATE_ANCHOR;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SESSION_START, 0xFFFFFFF0u);
    action.peer_id = 4u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.session_id == 1u);

    action = make((uint8_t)MU_ACT_TICK, 47u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.type == (uint8_t)MU_EVT_NONE);
    action = make((uint8_t)MU_ACT_TICK, 48u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_TIMEOUT);
    CHECK(event.type == (uint8_t)MU_EVT_TIMEOUT);
    CHECK(event.session_id == 1u);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.sessions == 0u);

    /* An observation at or after the wrapped deadline is refused too. */
    action = make((uint8_t)MU_ACT_SESSION_START, 0xFFFFFFF0u);
    action.peer_id = 5u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_OBSERVE, 48u);
    action.session_id = 2u;
    action.value = 120u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_TIMEOUT);
    CHECK(event.type == (uint8_t)MU_EVT_TIMEOUT);

    /* Refusals are STALE: backwards time and an over-long gap. */
    action = make((uint8_t)MU_ACT_SESSION_START, 1000u);
    action.peer_id = 6u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_OBSERVE, 1010u);
    action.session_id = 3u;
    action.value = 100u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action.now_ms = 1005u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_STALE);
    CHECK(event.type == (uint8_t)MU_EVT_STALE);
    action.now_ms = 1040u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_STALE);

    /* Timestamp zero is a real observation, not a never-observed sentinel. */
    mu_engine_zero(&engine);
    CHECK(mu_configure(&engine, 262144u, 10000u, 250u) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_INIT, 0u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SET_ROLE, 0u);
    action.role = (uint8_t)MU_STATE_TAG;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    action = make((uint8_t)MU_ACT_SESSION_START, 0u);
    action.peer_id = 7u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.session_id == 1u);
    action = make((uint8_t)MU_ACT_OBSERVE, 0u);
    action.session_id = 1u;
    action.value = 100u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    CHECK(event.type == (uint8_t)MU_EVT_NONE);
    action.now_ms = 5000u;
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_STALE);
    CHECK(event.type == (uint8_t)MU_EVT_STALE);

    /* A deadline beyond the signed 31-bit window must be refused by name,
     * not silently expire in the caller's first tick. */
    mu_engine_zero(&engine);
    CHECK(mu_configure(&engine, 262144u, 0xC0000000u, 250u) == MU_STATUS_BAD_ARG);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.last_status == (uint8_t)MU_STATUS_BAD_ARG);
    CHECK(engine.timeout_ms == MU_DEFAULT_TIMEOUT_MS);
    CHECK(mu_configure(&engine, 262144u, 0x80000000u, 250u) == MU_STATUS_BAD_ARG);
    CHECK(mu_configure(&engine, 262144u, 0x7FFFFFFFu, 250u) == MU_STATUS_OK);
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.last_status == (uint8_t)MU_STATUS_OK);

    /* The event queue is bounded: overflow is flagged, never silently lost. */
    mu_engine_zero(&engine);
    action = make((uint8_t)MU_ACT_INIT, 0u);
    CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
    for (action.now_ms = 1u; action.now_ms <= 12u; ++action.now_ms) {
        action.type = (uint8_t)MU_ACT_SET_ROLE;
        action.role = (uint8_t)((action.now_ms & 1u) ? MU_STATE_TAG : MU_STATE_ANCHOR);
        CHECK(mu_dispatch(&engine, &action, &event) == MU_STATUS_OK);
        CHECK(event.type == (uint8_t)MU_EVT_ROLE_CHANGED);
    }
    CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
    CHECK(health.pending_events == MU_EVENT_QUEUE_DEPTH);
    CHECK((health.flags & 1u) != 0u);
    for (action.now_ms = 0u; action.now_ms < MU_EVENT_QUEUE_DEPTH; ++action.now_ms) {
        CHECK(mu_pop_event(&engine, &event) == MU_STATUS_OK);
    }
    CHECK(mu_pop_event(&engine, &event) == MU_STATUS_STATE);
    CHECK(mu_pop_event(0, &event) == MU_STATUS_BAD_ARG);

    puts("test_recovery: wrap-safe deadlines, STALE/TIMEOUT refusals and bounded queue OK");
    return 0;
}
