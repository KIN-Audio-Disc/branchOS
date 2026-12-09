/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Thin firmware-side adapter for the pinned miniUWB engine.
 *
 * The engine owns state, sessions, ranging convergence, deadlines and event
 * queues. This adapter owns nothing except the call seam: caller-owned engine
 * storage, configuration and a single dispatch per radio action.
 */
#ifndef AP510_MINIUWB_ADAPTER_H
#define AP510_MINIUWB_ADAPTER_H

#include "miniuwb/miniuwb_modules.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Zero caller-owned storage and install the host-supplied projection scale
 * and bounded timers. No clock is read by the engine. */
mu_status_t miniuwb_adapter_init(mu_engine_t *ctx, uint32_t tick_mm_q16, uint32_t timeout_ms,
                                 uint32_t stale_ms);

/* One action -> one engine dispatch. `primary`, when non-NULL, receives the
 * event produced by the engine; queued secondary events stay in the engine
 * until miniuwb_adapter_pop() drains them. */
mu_status_t miniuwb_adapter_step(mu_engine_t *ctx, const mu_action_t *action, mu_event_t *primary);
mu_status_t miniuwb_adapter_pop(mu_engine_t *ctx, mu_event_t *event_out);

#ifdef __cplusplus
}
#endif

#endif /* AP510_MINIUWB_ADAPTER_H */
