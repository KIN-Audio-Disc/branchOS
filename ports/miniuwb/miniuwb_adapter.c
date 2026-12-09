/* SPDX-License-Identifier: BSD-3-Clause */
#include "miniuwb_adapter.h"

mu_status_t miniuwb_adapter_init(mu_engine_t *ctx, uint32_t tick_mm_q16, uint32_t timeout_ms,
                                 uint32_t stale_ms) {
    if (ctx == 0) {
        return MU_STATUS_BAD_ARG;
    }
    mu_engine_zero(ctx);
    return mu_configure(ctx, tick_mm_q16, timeout_ms, stale_ms);
}

mu_status_t miniuwb_adapter_step(mu_engine_t *ctx, const mu_action_t *action, mu_event_t *primary) {
    if (ctx == 0 || action == 0) {
        return MU_STATUS_BAD_ARG;
    }
    return mu_dispatch(ctx, action, primary);
}

mu_status_t miniuwb_adapter_pop(mu_engine_t *ctx, mu_event_t *event_out) {
    return mu_pop_event(ctx, event_out);
}
