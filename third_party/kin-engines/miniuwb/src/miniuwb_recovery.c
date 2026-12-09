#include "miniuwb/miniuwb_modules.h"

/* All deadlines are uint32_t milliseconds. Unsigned subtraction wraps by
 * definition; the signed difference is only used for a 31-bit window, which
 * is the documented wrap-safe deadline policy in abi/abi.json. */
uint32_t mu_ms_add(uint32_t now_ms, uint32_t delta_ms)
{
    return now_ms + delta_ms;
}

int32_t mu_ms_delta(uint32_t now_ms, uint32_t earlier_ms)
{
    return (int32_t)(now_ms - earlier_ms);
}

int mu_ms_expired(uint32_t now_ms, uint32_t deadline_ms)
{
    return mu_ms_delta(now_ms, deadline_ms) >= 0;
}

int mu_recovery_expired(mu_engine_t *ctx, mu_internal_session_t *session,
                        mu_event_t *primary)
{
    uint16_t id;
    uint16_t peer;
    if (ctx == 0 || session == 0 || !session->active
        || !mu_ms_expired(ctx->now_ms, session->deadline_ms)) {
        return 0;
    }
    id = session->id;
    peer = session->peer_id;
    mu_session_clear(ctx, session);
    mu_emit(ctx, MU_EVT_TIMEOUT, id, peer, 0u, primary);
    return 1;
}

mu_status_t mu_recovery_tick(mu_engine_t *ctx, mu_event_t *primary)
{
    size_t i;
    int expired = 0;
    if (ctx == 0) {
        return MU_STATUS_BAD_ARG;
    }
    for (i = 0; i < MU_MAX_SESSIONS; ++i) {
        expired |= mu_recovery_expired(ctx, &ctx->sessions[i], primary);
    }
    return expired ? MU_STATUS_TIMEOUT : MU_STATUS_OK;
}

mu_status_t mu_recovery_stale(mu_engine_t *ctx, mu_internal_range_t *range,
                              mu_event_t *primary)
{
    int32_t delta;
    if (ctx == 0 || range == 0) {
        return MU_STATUS_BAD_ARG;
    }
    if (range->last_obs_ms == 0u) {
        return MU_STATUS_OK;
    }
    delta = mu_ms_delta(ctx->now_ms, range->last_obs_ms);
    if (delta < 0 || (uint32_t)delta > ctx->stale_ms) {
        mu_emit(ctx, MU_EVT_STALE, range->id, range->peer_id, 0u, primary);
        return MU_STATUS_STALE;
    }
    return MU_STATUS_OK;
}
