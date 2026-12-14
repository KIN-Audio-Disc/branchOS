#include "miniuwb/miniuwb_modules.h"

static void mu_sort_u32(uint32_t *values, size_t count)
{
    size_t i;
    size_t j;
    for (i = 1u; i < count; ++i) {
        uint32_t value = values[i];
        j = i;
        while (j > 0u && values[j - 1u] > value) {
            values[j] = values[j - 1u];
            --j;
        }
        values[j] = value;
    }
}

static void mu_push_tick(mu_internal_range_t *range, uint32_t tick)
{
    if (range->count < MU_RANGE_SAMPLE_SLOTS) {
        range->ticks[range->count] = tick;
        ++range->count;
        return;
    }
    {
        size_t i;
        for (i = 0u; i + 1u < MU_RANGE_SAMPLE_SLOTS; ++i) {
            range->ticks[i] = range->ticks[i + 1u];
        }
        range->ticks[MU_RANGE_SAMPLE_SLOTS - 1u] = tick;
    }
}

mu_status_t mu_range_observe(mu_engine_t *ctx, const mu_action_t *action,
                             mu_event_t *primary)
{
    mu_internal_session_t *session;
    mu_internal_range_t *range;
    uint32_t sorted[MU_RANGE_SAMPLE_SLOTS];
    uint32_t median;
    uint32_t spread;
    uint32_t projected;
    size_t i;
    mu_status_t status;

    if (ctx == 0 || action == 0) {
        return MU_STATUS_BAD_ARG;
    }
    if (ctx->state != (uint8_t)MU_STATE_ANCHOR
        && ctx->state != (uint8_t)MU_STATE_TAG) {
        ctx->last_status = (uint8_t)MU_STATUS_STATE;
        return MU_STATUS_STATE;
    }
    session = mu_session_find(ctx, action->session_id);
    if (session == 0) {
        ctx->last_status = (uint8_t)MU_STATUS_BAD_ARG;
        return MU_STATUS_BAD_ARG;
    }
    if (mu_recovery_expired(ctx, session, primary)) {
        ctx->last_status = (uint8_t)MU_STATUS_TIMEOUT;
        return MU_STATUS_TIMEOUT;
    }
    range = mu_range_for(ctx, session->id);
    if (range == 0 || range->id != session->id) {
        ctx->last_status = (uint8_t)MU_STATUS_FULL;
        return MU_STATUS_FULL;
    }
    status = mu_recovery_stale(ctx, range, primary);
    if (status != MU_STATUS_OK) {
        ctx->last_status = (uint8_t)status;
        return status;
    }
    range->last_obs_ms = ctx->now_ms;
    range->have_obs = 1u;
    if (range->converged) {
        /* One RANGING_DONE per session: later ticks cannot re-open a result. */
        ctx->last_status = (uint8_t)MU_STATUS_OK;
        return MU_STATUS_OK;
    }

    mu_push_tick(range, action->value);
    if (range->count < MU_RANGE_SAMPLE_SLOTS) {
        ctx->last_status = (uint8_t)MU_STATUS_OK;
        return MU_STATUS_OK;
    }
    for (i = 0u; i < MU_RANGE_SAMPLE_SLOTS; ++i) {
        sorted[i] = range->ticks[i];
    }
    mu_sort_u32(sorted, MU_RANGE_SAMPLE_SLOTS);
    spread = sorted[MU_RANGE_SAMPLE_SLOTS - 1u] - sorted[0];
    if (spread > MU_CONVERGENCE_TOLERANCE_TICKS) {
        ctx->last_status = (uint8_t)MU_STATUS_OK;
        return MU_STATUS_OK;
    }
    median = sorted[1] + (sorted[2] - sorted[1]) / 2u;
    /* The engine projects integer ticks with the host-supplied Q16 scale.
     * This is arithmetic on caller data, not a measured distance or PHY claim. */
    projected = (uint32_t)(((uint64_t)median * (uint64_t)ctx->tick_mm_q16) >> 16);

    ctx->last_range.session_id = session->id;
    ctx->last_range.peer_id = session->peer_id;
    ctx->last_range.ticks = median;
    ctx->last_range.distance_q16_mm = projected;
    ctx->last_range.observed_ms = ctx->now_ms;
    ctx->last_range.samples = (uint8_t)range->count;
    range->converged = 1u;
    mu_emit(ctx, MU_EVT_RANGING_DONE, session->id, session->peer_id, median, primary);
    ctx->last_status = (uint8_t)MU_STATUS_OK;
    return MU_STATUS_OK;
}
