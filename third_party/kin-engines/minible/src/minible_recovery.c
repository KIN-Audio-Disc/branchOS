/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Watchdog DETECTORS ported from the template's ble_recovery.c. The engine
 * never reads a clock, starts a timer, resets a controller or touches HCI:
 * the caller supplies now_ms and performs the returned action. Wrap-safe
 * deadlines keep a 32-bit tick rollover from disarming a watchdog.
 */
#include "minible/minible_modules.h"
#include "minible/minible_internal.h"

#include <string.h>

void mb_recovery_init_state(mb_recovery_t *rec, uint32_t now_ms) {
    if (rec == NULL) {
        return;
    }
    memset(rec, 0, sizeof(*rec));
    rec->hci_alive_deadline = mb_deadline_arm(now_ms, MB_LIMIT_HCI_ALIVE_TIMEOUT_MS);
}

static int32_t action(mb_recovery_t *rec, mb_action_t *actions, int32_t capacity,
                      int32_t count, int32_t type, int32_t cause, mb_health_t *health) {
    rec->last_cause = cause;
    return mb_action_push(actions, capacity, count, type, 0, cause,
                          health != NULL ? &health->recovery_actions : NULL);
}

int32_t mb_recovery_on_event(mb_recovery_t *rec, const mb_event_t *event, uint32_t now_ms,
                             mb_action_t *actions, int32_t capacity, mb_health_t *health) {
    if (rec == NULL || event == NULL) {
        return MB_ERR_BAD_ARG;
    }
    int32_t emitted = 0;
    switch (event->type) {
    case MB_EVT_HCI_ACTIVITY:
        rec->hci_wedged = 0;
        rec->hci_alive_deadline = mb_deadline_arm(now_ms, MB_LIMIT_HCI_ALIVE_TIMEOUT_MS);
        break;
    case MB_EVT_ADV_STARTED:
        rec->advertising = 1;
        rec->adv_verify_deadline = 0U;
        /* Coming back on air on its own restores the full retry budget. */
        rec->adv_verify_resets = 0;
        break;
    case MB_EVT_ADV_STOPPED:
        rec->advertising = 0;
        /* ADV_STOPPED before CONNECT_IND is legitimate: only a fault when
         * there is no link to advertise to. */
        if (rec->connections == 0) {
            rec->adv_verify_deadline = mb_deadline_arm(now_ms, MB_LIMIT_ADV_VERIFY_MS);
        }
        break;
    case MB_EVT_CONNECT_IND:
        if (rec->connections < INT32_MAX) {
            ++rec->connections;
        }
        rec->link_healthy = 0;
        rec->adv_verify_deadline = 0U;
        rec->conn_stale_deadline = mb_deadline_arm(now_ms, MB_LIMIT_CONN_STALE_MS);
        break;
    case MB_EVT_MTU_UPDATED:
    case MB_EVT_CCCD_CHANGED:
        /* A usable link clears the CONN_DROP streak and stands the stale
         * killer down: re-arming it here once killed every healthy link. */
        rec->link_healthy = 1;
        rec->conn_drop_streak = 0;
        rec->conn_stale_deadline = 0U;
        break;
    case MB_EVT_LINK_ACTIVITY:
        if (rec->connections > 0 && !rec->link_healthy) {
            rec->conn_stale_deadline = mb_deadline_arm(now_ms, MB_LIMIT_CONN_STALE_MS);
        }
        break;
    case MB_EVT_DISCONNECT_IND:
        if (rec->connections > 0) {
            --rec->connections;
        }
        if (!rec->link_healthy) {
            ++rec->conn_drops;
            if (rec->conn_drop_streak < INT32_MAX) {
                ++rec->conn_drop_streak;
            }
        }
        rec->link_healthy = 0;
        if (rec->connections == 0) {
            rec->conn_stale_deadline = 0U;
            rec->adv_verify_deadline = mb_deadline_arm(now_ms, MB_LIMIT_ADV_VERIFY_MS);
        }
        if (rec->conn_drop_streak >= MB_LIMIT_CONN_DROP_STREAK) {
            rec->conn_drop_streak = 0;
            emitted = action(rec, actions, capacity, emitted, MB_ACT_RESET_REARM,
                             MB_CAUSE_CONN_DROP, health);
            if (emitted == MB_ERR_FULL) {
                return MB_ERR_FULL;
            }
        }
        break;
    default:
        break;
    }
    return emitted;
}

int32_t mb_recovery_on_tick(mb_recovery_t *rec, uint32_t now_ms,
                            mb_action_t *actions, int32_t capacity, mb_health_t *health) {
    if (rec == NULL) {
        return MB_ERR_BAD_ARG;
    }
    int32_t emitted = 0;
    /* Observation only: a deaf controller cannot be revived by a host reset,
     * but a climbing counter is the signal to power cycle. */
    if (mb_deadline_passed(now_ms, rec->hci_alive_deadline) && !rec->hci_wedged) {
        rec->hci_wedged = 1;
        ++rec->hci_wedges;
    }
    if (rec->connections > 0 && mb_deadline_passed(now_ms, rec->conn_stale_deadline)) {
        rec->conn_stale_deadline = 0U;
        emitted = action(rec, actions, capacity, emitted, MB_ACT_RESET_REARM,
                         MB_CAUSE_CONN_STALE, health);
        if (emitted == MB_ERR_FULL) {
            return MB_ERR_FULL;
        }
    }
    if (mb_deadline_passed(now_ms, rec->adv_verify_deadline) && !rec->advertising &&
        rec->connections == 0) {
        if (rec->adv_verify_resets >= MB_LIMIT_ADV_VERIFY_MAX_RESETS) {
            rec->adv_verify_deadline = 0U;
            if (rec->adv_verify_resets == MB_LIMIT_ADV_VERIFY_MAX_RESETS) {
                ++rec->adv_verify_resets; /* latch: exhaust once, not every tick */
                emitted = action(rec, actions, capacity, emitted, MB_ACT_EXHAUSTED,
                                 MB_CAUSE_ADV_VERIFY, health);
                if (emitted == MB_ERR_FULL) {
                    return MB_ERR_FULL;
                }
            }
        } else {
            ++rec->adv_verify_resets;
            emitted = action(rec, actions, capacity, emitted, MB_ACT_RESET_REARM,
                             MB_CAUSE_ADV_VERIFY, health);
            if (emitted == MB_ERR_FULL) {
                return MB_ERR_FULL;
            }
        }
    }
    return emitted;
}

void mb_recovery_on_rearm_done(mb_recovery_t *rec, uint32_t now_ms, mb_health_t *health) {
    if (rec == NULL) {
        return;
    }
    ++rec->controller_resets;
    if (rec->last_cause == MB_CAUSE_CONN_STALE) {
        ++rec->conn_stale_resets;
    }
    rec->advertising = 0;
    /* Re-arm the verify watchdog: a failed re-arm's own advertising restart
     * must not leave the device dark until a power cycle. */
    rec->adv_verify_deadline = mb_deadline_arm(now_ms, MB_LIMIT_ADV_VERIFY_RETRY_MS);
    if (health != NULL) {
        ++health->resets;
    }
}

int32_t mb_recovery_cause(const mb_recovery_t *rec) {
    return rec == NULL ? MB_CAUSE_NONE : rec->last_cause;
}

const char *mb_recovery_cause_name(int32_t cause) {
    switch (cause) {
    case MB_CAUSE_CONN_DROP: return "MB_CAUSE_CONN_DROP";
    case MB_CAUSE_ADV_VERIFY: return "MB_CAUSE_ADV_VERIFY";
    case MB_CAUSE_CONN_STALE: return "MB_CAUSE_CONN_STALE";
    case MB_CAUSE_NONE:
    default: return "MB_CAUSE_NONE";
    }
}
