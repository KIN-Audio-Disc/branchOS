#ifndef MINIUWB_INTERNAL_H
#define MINIUWB_INTERNAL_H

/* Internal layout is public only so the caller can own the storage. The
 * engine never allocates, never reads a clock and never retains host pointers.
 * All fields are POD; no HAL, ISR, callback or float appears here. */
#include "miniuwb_abi.h"

#define MU_RANGE_SAMPLE_SLOTS MU_CONVERGENCE_SAMPLES

typedef struct mu_internal_session {
    uint16_t id;
    uint16_t peer_id;
    uint32_t deadline_ms;
    uint8_t active;
    uint8_t reserved[3];
} mu_internal_session_t;

typedef struct mu_internal_range {
    uint16_t id;
    uint16_t peer_id;
    uint32_t last_obs_ms;   /* only meaningful when have_obs is set */
    uint32_t ticks[MU_RANGE_SAMPLE_SLOTS];
    uint8_t count;
    uint8_t converged;
    uint8_t have_obs;       /* timestamp zero is a real observation */
    uint8_t reserved[1];
} mu_internal_range_t;

typedef struct mu_engine {
    uint8_t state;                 /* mu_state_t value */
    uint8_t role;                  /* MU_STATE_ANCHOR or MU_STATE_TAG when active */
    uint8_t flags;                 /* bit 0: event queue overflow */
    uint8_t last_status;           /* mu_status_t value */
    uint16_t next_session_id;
    uint16_t reserved0;
    uint32_t now_ms;               /* last caller-supplied now_ms */
    uint32_t tick_mm_q16;          /* host projection scale, never a PHY claim */
    uint32_t timeout_ms;
    uint32_t stale_ms;
    mu_internal_session_t sessions[MU_MAX_SESSIONS];
    mu_internal_range_t ranges[MU_MAX_SESSIONS];
    uint16_t peers[MU_MAX_PEERS];
    uint8_t peer_count;
    uint8_t reserved1;
    mu_event_t events[MU_EVENT_QUEUE_DEPTH];
    uint8_t event_head;
    uint8_t event_count;
    mu_range_t last_range;
} mu_engine_t;

/* Wrap-safe millisecond arithmetic (all deadlines are uint32_t). */
uint32_t mu_ms_add(uint32_t now_ms, uint32_t delta_ms);
int32_t mu_ms_delta(uint32_t now_ms, uint32_t earlier_ms);
int mu_ms_expired(uint32_t now_ms, uint32_t deadline_ms);

/* Shared engine internals (bounded, POD, no host pointers). */
mu_internal_session_t *mu_session_find(mu_engine_t *ctx, uint16_t session_id);
mu_internal_range_t *mu_range_for(mu_engine_t *ctx, uint16_t session_id);
void mu_session_clear(mu_engine_t *ctx, mu_internal_session_t *session);
void mu_emit(mu_engine_t *ctx, mu_event_type_t type, uint16_t session_id,
             uint16_t peer_id, uint32_t ticks, mu_event_t *primary);

/* Recovery helpers: expiry and stale refusals. */
int mu_recovery_expired(mu_engine_t *ctx, mu_internal_session_t *session,
                        mu_event_t *primary);
mu_status_t mu_recovery_tick(mu_engine_t *ctx, mu_event_t *primary);
mu_status_t mu_recovery_stale(mu_engine_t *ctx, mu_internal_range_t *range,
                              mu_event_t *primary);

/* Integer-tick convergence and host-projected range. */
mu_status_t mu_range_observe(mu_engine_t *ctx, const mu_action_t *action,
                             mu_event_t *primary);

#endif /* MINIUWB_INTERNAL_H */
