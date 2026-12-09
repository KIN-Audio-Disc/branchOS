/* SPDX-License-Identifier: BSD-3-Clause */
/* Host adapter boundary for miniUWB: an SR1120-side mu_event_t is translated
 * by the driver into a mu_action_t, dispatched through ports/miniuwb into the
 * pinned engine, and the engine's resulting event/range is verified. No SPI,
 * HAL, pin map or state machine lives in the adapter. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "miniuwb_adapter.h"
#include "sr1120.h"

static mu_event_t radio_event(mu_event_type_t type, uint32_t now_ms) {
    mu_event_t event;
    memset(&event, 0, sizeof(event));
    event.type = (uint8_t)type;
    event.now_ms = now_ms;
    return event;
}

/* One radio event -> one driver action -> one engine dispatch. */
static mu_event_t step(mu_engine_t *engine, const mu_event_t *event) {
    mu_action_t action;
    mu_event_t primary;
    memset(&primary, 0, sizeof(primary));
    assert(sr1120_mu_action(event, &action) == SR1120_OK);
    assert(action.now_ms == event->now_ms);
    assert(miniuwb_adapter_step(engine, &action, &primary) == MU_STATUS_OK);
    return primary;
}

int main(void) {
    mu_engine_t engine;
    assert(miniuwb_adapter_init(&engine, MU_DEFAULT_TICK_MM_Q16, MU_DEFAULT_TIMEOUT_MS,
                                MU_DEFAULT_STALE_WINDOW_MS) == MU_STATUS_OK);
    mu_health_t health;
    assert(mu_health(&engine, &health) == MU_STATUS_OK);
    assert(health.state == MU_STATE_UNINIT);

    mu_event_t initial = radio_event(MU_EVT_INIT, 0U);
    mu_event_t out = step(&engine, &initial);
    assert(out.type == MU_EVT_INIT && out.state == MU_STATE_IDLE);

    mu_event_t role = radio_event(MU_EVT_ROLE_CHANGED, 10U);
    role.state = MU_STATE_ANCHOR;
    out = step(&engine, &role);
    assert(out.type == MU_EVT_ROLE_CHANGED && out.state == MU_STATE_ANCHOR);

    mu_event_t start = radio_event(MU_EVT_SESSION_STARTED, 20U);
    start.peer_id = 7U;
    out = step(&engine, &start);
    assert(out.type == MU_EVT_SESSION_STARTED && out.peer_id == 7U);
    const uint16_t session_id = out.session_id;
    assert(session_id != 0U);

    /* Four bounded integer observations converge in the engine, not here. */
    static const uint32_t ticks[4] = {100U, 101U, 102U, 103U};
    for (unsigned i = 0U; i < 4U; ++i) {
        mu_event_t observation = radio_event(MU_EVT_RANGING_DONE, 30U + i);
        observation.session_id = session_id;
        observation.peer_id = 7U;
        observation.ticks = ticks[i];
        out = step(&engine, &observation);
        if (i + 1U == 4U) {
            assert(out.type == MU_EVT_RANGING_DONE);
        }
    }

    mu_range_t range;
    assert(mu_last_range(&engine, session_id, &range) == MU_STATUS_OK);
    assert(range.ticks == 101U);
    /* Host-supplied scale is 262144 Q16 = 4 mm/tick; the engine projects,
     * it makes no PHY or accuracy claim. */
    assert(engine.tick_mm_q16 == 262144U && range.distance_q16_mm == 404U);
    assert(range.peer_id == 7U && range.samples == MU_RANGE_SAMPLE_SLOTS);

    /* Secondary engine events remain engine-owned until explicitly drained. */
    mu_event_t queued;
    assert(miniuwb_adapter_pop(&engine, &queued) == MU_STATUS_OK);
    assert(queued.type == MU_EVT_INIT);

    printf("=== miniUWB adapter PASS ===\n");
    return 0;
}
