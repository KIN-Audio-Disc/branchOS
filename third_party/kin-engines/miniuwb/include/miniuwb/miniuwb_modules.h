#ifndef MINIUWB_MODULES_H
#define MINIUWB_MODULES_H

/* miniuwb public module API. All storage is caller-owned; now_ms is carried
 * in every action. There is no init callback, HAL, allocator or clock read. */
#include "miniuwb_internal.h"
#include "miniuwb_version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ABI name tables and parsers. Names are the full MU_* constants. */
const char *mu_event_name(mu_event_type_t event);
const char *mu_action_name(mu_action_type_t action);
const char *mu_state_name(mu_state_t state);
const char *mu_status_name(mu_status_t status);
const char *mu_version_string(void);
mu_status_t mu_event_from_name(const char *name, mu_event_type_t *out);
mu_status_t mu_action_from_name(const char *name, mu_action_type_t *out);
mu_status_t mu_state_from_name(const char *name, mu_state_t *out);
mu_status_t mu_status_from_name(const char *name, mu_status_t *out);

/* Caller clears its engine storage once; defaults are installed here. */
void mu_engine_zero(mu_engine_t *ctx);

/* Host-owned projection scale and bounded timers. Zero is refused. */
mu_status_t mu_configure(mu_engine_t *ctx, uint32_t tick_mm_q16,
                         uint32_t timeout_ms, uint32_t stale_ms);

/* The single state-machine entry point. event_out may be NULL; it receives
 * the primary event produced by this action. */
mu_status_t mu_dispatch(mu_engine_t *ctx, const mu_action_t *action,
                        mu_event_t *event_out);

/* Drain queued secondary events. MU_STATUS_STATE means none pending. */
mu_status_t mu_pop_event(mu_engine_t *ctx, mu_event_t *event_out);
mu_status_t mu_health(const mu_engine_t *ctx, mu_health_t *out);
mu_status_t mu_last_range(const mu_engine_t *ctx, uint16_t session_id,
                          mu_range_t *out);

/* Pure command framing: little-endian fields, XOR checksum, no struct cast. */
size_t mu_frame_encode(uint8_t *buf, size_t capacity, const mu_action_t *action);
mu_status_t mu_frame_decode(const uint8_t *buf, size_t length,
                            mu_action_t *action);

#ifdef __cplusplus
}
#endif

#endif /* MINIUWB_MODULES_H */
