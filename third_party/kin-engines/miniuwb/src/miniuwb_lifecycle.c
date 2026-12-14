#include "miniuwb/miniuwb_modules.h"

static void mu_zero_bytes(void *ptr, size_t count)
{
    unsigned char *bytes = (unsigned char *)ptr;
    size_t i;
    for (i = 0; i < count; ++i) {
        bytes[i] = 0u;
    }
}

static void mu_zero_range(mu_internal_range_t *range)
{
    mu_zero_bytes(range, sizeof *range);
}

static void mu_zero_runtime(mu_engine_t *ctx)
{
    size_t i;
    for (i = 0; i < MU_MAX_SESSIONS; ++i) {
        mu_zero_bytes(&ctx->sessions[i], sizeof ctx->sessions[i]);
        mu_zero_range(&ctx->ranges[i]);
    }
    for (i = 0; i < MU_MAX_PEERS; ++i) {
        ctx->peers[i] = 0u;
    }
    for (i = 0; i < MU_EVENT_QUEUE_DEPTH; ++i) {
        mu_zero_bytes(&ctx->events[i], sizeof ctx->events[i]);
    }
    mu_zero_bytes(&ctx->last_range, sizeof ctx->last_range);
    ctx->peer_count = 0u;
    ctx->event_head = 0u;
    ctx->event_count = 0u;
    ctx->flags = 0u;
    ctx->last_status = (uint8_t)MU_STATUS_OK;
    ctx->next_session_id = 1u;
}

void mu_engine_zero(mu_engine_t *ctx)
{
    if (ctx == 0) {
        return;
    }
    mu_zero_bytes(ctx, sizeof *ctx);
    ctx->tick_mm_q16 = MU_DEFAULT_TICK_MM_Q16;
    ctx->timeout_ms = MU_DEFAULT_TIMEOUT_MS;
    ctx->stale_ms = MU_DEFAULT_STALE_WINDOW_MS;
    ctx->state = (uint8_t)MU_STATE_UNINIT;
    ctx->last_status = (uint8_t)MU_STATUS_OK;
    ctx->next_session_id = 1u;
}

mu_status_t mu_configure(mu_engine_t *ctx, uint32_t tick_mm_q16,
                         uint32_t timeout_ms, uint32_t stale_ms)
{
    if (ctx == 0) {
        return MU_STATUS_BAD_ARG;
    }
    if (ctx->state == (uint8_t)MU_STATE_SHUTDOWN) {
        ctx->last_status = (uint8_t)MU_STATUS_STATE;
        return MU_STATUS_STATE;
    }
    if (tick_mm_q16 == 0u || timeout_ms == 0u || stale_ms == 0u) {
        ctx->last_status = (uint8_t)MU_STATUS_BAD_ARG;
        return MU_STATUS_BAD_ARG;
    }
    if (timeout_ms > (uint32_t)INT32_MAX) {
        /* Deadlines use a signed 31-bit window; a larger timeout would
         * expire immediately. Refuse it by name instead of silently
         * arming a deadline in the past. */
        ctx->last_status = (uint8_t)MU_STATUS_BAD_ARG;
        return MU_STATUS_BAD_ARG;
    }
    ctx->tick_mm_q16 = tick_mm_q16;
    ctx->timeout_ms = timeout_ms;
    ctx->stale_ms = stale_ms;
    ctx->last_status = (uint8_t)MU_STATUS_OK;
    return MU_STATUS_OK;
}

mu_internal_session_t *mu_session_find(mu_engine_t *ctx, uint16_t session_id)
{
    size_t i;
    if (ctx == 0 || session_id == 0u) {
        return 0;
    }
    for (i = 0; i < MU_MAX_SESSIONS; ++i) {
        if (ctx->sessions[i].active && ctx->sessions[i].id == session_id) {
            return &ctx->sessions[i];
        }
    }
    return 0;
}

mu_internal_range_t *mu_range_for(mu_engine_t *ctx, uint16_t session_id)
{
    size_t i;
    if (ctx == 0 || session_id == 0u) {
        return 0;
    }
    for (i = 0; i < MU_MAX_SESSIONS; ++i) {
        if (ctx->ranges[i].id == session_id) {
            return &ctx->ranges[i];
        }
    }
    for (i = 0; i < MU_MAX_SESSIONS; ++i) {
        if (ctx->ranges[i].id == 0u) {
            return &ctx->ranges[i];
        }
    }
    return 0;
}

void mu_session_clear(mu_engine_t *ctx, mu_internal_session_t *session)
{
    if (ctx == 0 || session == 0) {
        return;
    }
    if (session->id != 0u) {
        mu_internal_range_t *range = mu_range_for(ctx, session->id);
        if (range != 0 && range->id == session->id) {
            mu_zero_range(range);
        }
    }
    /* Peer slots are retained for the engine lifetime: releasing one would
     * let a stale peer id silently re-enter the bounded table. */
    mu_zero_bytes(session, sizeof *session);
}

void mu_emit(mu_engine_t *ctx, mu_event_type_t type, uint16_t session_id,
             uint16_t peer_id, uint32_t ticks, mu_event_t *primary)
{
    mu_event_t event;
    mu_zero_bytes(&event, sizeof event);
    event.type = (uint8_t)type;
    event.state = ctx->state;
    event.session_id = session_id;
    event.peer_id = peer_id;
    event.now_ms = ctx->now_ms;
    event.ticks = ticks;
    if (primary != 0) {
        *primary = event;
    }
    if (ctx->event_count < MU_EVENT_QUEUE_DEPTH) {
        uint8_t tail = (uint8_t)((ctx->event_head + ctx->event_count)
                                 % MU_EVENT_QUEUE_DEPTH);
        ctx->events[tail] = event;
        ++ctx->event_count;
    } else {
        ctx->flags |= 1u; /* Bounded queue: overflow is reported, never hidden. */
    }
}

mu_status_t mu_pop_event(mu_engine_t *ctx, mu_event_t *event_out)
{
    if (ctx == 0 || event_out == 0) {
        return MU_STATUS_BAD_ARG;
    }
    if (ctx->event_count == 0u) {
        return MU_STATUS_STATE;
    }
    *event_out = ctx->events[ctx->event_head];
    ctx->event_head = (uint8_t)((ctx->event_head + 1u) % MU_EVENT_QUEUE_DEPTH);
    --ctx->event_count;
    return MU_STATUS_OK;
}

mu_status_t mu_health(const mu_engine_t *ctx, mu_health_t *out)
{
    size_t i;
    uint8_t sessions = 0u;
    if (ctx == 0 || out == 0) {
        return MU_STATUS_BAD_ARG;
    }
    for (i = 0; i < MU_MAX_SESSIONS; ++i) {
        if (ctx->sessions[i].active) {
            ++sessions;
        }
    }
    mu_zero_bytes(out, sizeof *out);
    out->state = ctx->state;
    out->role = ctx->role;
    out->sessions = sessions;
    out->pending_events = ctx->event_count;
    out->last_status = ctx->last_status;
    out->flags = ctx->flags;
    out->now_ms = ctx->now_ms;
    return MU_STATUS_OK;
}

mu_status_t mu_last_range(const mu_engine_t *ctx, uint16_t session_id,
                          mu_range_t *out)
{
    if (ctx == 0 || out == 0 || session_id == 0u) {
        return MU_STATUS_BAD_ARG;
    }
    if (ctx->last_range.session_id != session_id) {
        return MU_STATUS_STATE;
    }
    *out = ctx->last_range;
    return MU_STATUS_OK;
}

static mu_status_t mu_result(mu_engine_t *ctx, mu_status_t status)
{
    ctx->last_status = (uint8_t)status;
    return status;
}

static mu_status_t mu_start_session(mu_engine_t *ctx, const mu_action_t *action,
                                    mu_event_t *primary)
{
    size_t i;
    uint16_t id;
    mu_internal_session_t *session = 0;
    mu_internal_range_t *range;
    int known_peer = 0;
    uint8_t active = 0u;

    if (ctx->state != (uint8_t)MU_STATE_ANCHOR
        && ctx->state != (uint8_t)MU_STATE_TAG) {
        return mu_result(ctx, MU_STATUS_STATE);
    }
    if (action->peer_id == 0u) {
        return mu_result(ctx, MU_STATUS_BAD_ARG);
    }
    for (i = 0; i < MU_MAX_SESSIONS; ++i) {
        if (ctx->sessions[i].active) {
            ++active;
        } else if (session == 0) {
            session = &ctx->sessions[i];
        }
    }
    for (i = 0; i < MU_MAX_PEERS; ++i) {
        if (ctx->peers[i] == action->peer_id) {
            known_peer = 1;
        }
    }
    if (active >= MU_MAX_SESSIONS || session == 0) {
        return mu_result(ctx, MU_STATUS_FULL);
    }
    if (!known_peer) {
        if (ctx->peer_count >= MU_MAX_PEERS) {
            return mu_result(ctx, MU_STATUS_FULL);
        }
        for (i = 0; i < MU_MAX_PEERS; ++i) {
            if (ctx->peers[i] == 0u) {
                ctx->peers[i] = action->peer_id;
                ++ctx->peer_count;
                break;
            }
        }
    }
    id = ctx->next_session_id;
    if (id == 0u) {
        id = 1u;
    }
    ctx->next_session_id = (uint16_t)(id == 0xFFFFu ? 1u : id + 1u);
    session->id = id;
    session->peer_id = action->peer_id;
    session->deadline_ms = mu_ms_add(ctx->now_ms, ctx->timeout_ms);
    session->active = 1u;
    range = mu_range_for(ctx, id);
    if (range != 0) {
        mu_zero_range(range);
        range->id = id;
        range->peer_id = action->peer_id;
    }
    mu_emit(ctx, MU_EVT_SESSION_STARTED, id, action->peer_id, 0u, primary);
    return mu_result(ctx, MU_STATUS_OK);
}

static mu_status_t mu_stop_session(mu_engine_t *ctx, const mu_action_t *action,
                                   mu_event_t *primary)
{
    mu_internal_session_t *session;
    uint16_t id;
    uint16_t peer;
    if (ctx->state != (uint8_t)MU_STATE_ANCHOR
        && ctx->state != (uint8_t)MU_STATE_TAG) {
        return mu_result(ctx, MU_STATUS_STATE);
    }
    session = mu_session_find(ctx, action->session_id);
    if (session == 0) {
        return mu_result(ctx, MU_STATUS_BAD_ARG);
    }
    id = session->id;
    peer = session->peer_id;
    mu_session_clear(ctx, session);
    mu_emit(ctx, MU_EVT_SESSION_STOPPED, id, peer, 0u, primary);
    return mu_result(ctx, MU_STATUS_OK);
}

static mu_status_t mu_set_role(mu_engine_t *ctx, const mu_action_t *action,
                               mu_event_t *primary)
{
    size_t i;
    if (ctx->state != (uint8_t)MU_STATE_IDLE
        && ctx->state != (uint8_t)MU_STATE_ANCHOR
        && ctx->state != (uint8_t)MU_STATE_TAG) {
        return mu_result(ctx, MU_STATUS_STATE);
    }
    if (action->role > (uint8_t)MU_STATE_SHUTDOWN) {
        return mu_result(ctx, MU_STATUS_UNSUPPORTED);
    }
    if (action->role != (uint8_t)MU_STATE_ANCHOR
        && action->role != (uint8_t)MU_STATE_TAG) {
        return mu_result(ctx, MU_STATUS_BAD_ARG);
    }
    for (i = 0; i < MU_MAX_SESSIONS; ++i) {
        if (ctx->sessions[i].active) {
            return mu_result(ctx, MU_STATUS_BUSY);
        }
    }
    ctx->state = action->role;
    ctx->role = action->role;
    mu_emit(ctx, MU_EVT_ROLE_CHANGED, 0u, 0u, 0u, primary);
    return mu_result(ctx, MU_STATUS_OK);
}

mu_status_t mu_dispatch(mu_engine_t *ctx, const mu_action_t *action,
                        mu_event_t *event_out)
{
    if (ctx == 0 || action == 0) {
        return MU_STATUS_BAD_ARG;
    }
    if (event_out != 0) {
        mu_zero_bytes(event_out, sizeof *event_out);
    }
    ctx->now_ms = action->now_ms;

    switch (action->type) {
    case MU_ACT_INIT:
        if (ctx->state != (uint8_t)MU_STATE_UNINIT
            && ctx->state != (uint8_t)MU_STATE_SHUTDOWN) {
            return mu_result(ctx, MU_STATUS_STATE);
        }
        mu_zero_runtime(ctx);
        ctx->state = (uint8_t)MU_STATE_IDLE;
        ctx->role = 0u;
        mu_emit(ctx, MU_EVT_INIT, 0u, 0u, 0u, event_out);
        return mu_result(ctx, MU_STATUS_OK);

    case MU_ACT_RESET:
        if (ctx->state == (uint8_t)MU_STATE_UNINIT) {
            return mu_result(ctx, MU_STATUS_STATE);
        }
        {
            size_t i;
            for (i = 0; i < MU_MAX_SESSIONS; ++i) {
                if (ctx->sessions[i].active) {
                    return mu_result(ctx, MU_STATUS_BUSY);
                }
            }
        }
        mu_zero_runtime(ctx);
        ctx->state = (uint8_t)MU_STATE_IDLE;
        ctx->role = 0u;
        mu_emit(ctx, MU_EVT_RESET_DONE, 0u, 0u, 0u, event_out);
        return mu_result(ctx, MU_STATUS_OK);

    case MU_ACT_SHUTDOWN:
        if (ctx->state == (uint8_t)MU_STATE_UNINIT) {
            return mu_result(ctx, MU_STATUS_STATE);
        }
        mu_zero_runtime(ctx);
        ctx->state = (uint8_t)MU_STATE_SHUTDOWN;
        ctx->role = 0u;
        return mu_result(ctx, MU_STATUS_OK);

    case MU_ACT_SET_ROLE:
        return mu_set_role(ctx, action, event_out);

    case MU_ACT_SESSION_START:
        return mu_start_session(ctx, action, event_out);

    case MU_ACT_SESSION_STOP:
        return mu_stop_session(ctx, action, event_out);

    case MU_ACT_OBSERVE:
        return mu_range_observe(ctx, action, event_out);

    case MU_ACT_TICK:
        if (ctx->state != (uint8_t)MU_STATE_ANCHOR
            && ctx->state != (uint8_t)MU_STATE_TAG) {
            return mu_result(ctx, MU_STATUS_STATE);
        }
        return mu_result(ctx, mu_recovery_tick(ctx, event_out));

    case MU_ACT_NONE:
    default:
        return mu_result(ctx, MU_STATUS_UNSUPPORTED);
    }
}
