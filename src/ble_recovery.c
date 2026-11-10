/* SPDX-License-Identifier: BSD-3-Clause */
/* Host-neutral BLE controller recovery detection — see ble_recovery.h. */
#include "ble_recovery.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Wrap-safe deadline test. The caller's clock is a free-running 32-bit
 * millisecond counter (FreeRTOS ticks on the target), so a plain
 * `now >= deadline` breaks for ~49 days once per rollover and would leave a
 * watchdog permanently unarmed. Comparing the signed difference is correct
 * for any pair less than 2^31 ms apart, which every deadline here is. */
static bool deadline_passed(uint32_t now_ms, uint32_t deadline_ms) {
    return deadline_ms != 0U && (int32_t)(now_ms - deadline_ms) >= 0;
}

/* A deadline of 0 means disarmed; nudge a real deadline that lands on 0 to 1
 * so an armed watchdog is never mistaken for a disarmed one. */
static uint32_t arm(uint32_t now_ms, uint32_t delay_ms) {
    const uint32_t deadline = now_ms + delay_ms;
    return (deadline == 0U) ? 1U : deadline;
}

void ap510_ble_recovery_init(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    if (rec == NULL)
        return;
    memset(rec, 0, sizeof(*rec));
    rec->hci_alive_deadline = arm(now_ms, AP510_BLE_RECOVERY_HCI_ALIVE_TIMEOUT_MS);
}

void ap510_ble_recovery_on_connected(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    if (rec == NULL)
        return;
    if (rec->connections < UINT8_MAX)
        rec->connections++;
    rec->link_healthy = false;
    /* A connection supersedes advertising, so the verify watchdog must stand
     * down: "not advertising" is only a fault when there is nothing to
     * advertise to. */
    rec->adv_verify_deadline = 0U;
    rec->conn_stale_deadline = arm(now_ms, AP510_BLE_RECOVERY_CONN_STALE_MS);
}

void ap510_ble_recovery_on_link_healthy(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    (void)now_ms;
    if (rec == NULL)
        return;
    rec->link_healthy = true;
    /* Reaching a usable state clears the streak: this is what keeps ordinary
     * connect/disconnect cycles from ever re-arming the radio. */
    rec->conn_drop_streak = 0U;
    /* A link that completed the ATT MTU exchange is by definition NOT
     * half-open, so the CONN_STALE killer stands down. Re-arming it to
     * +CONN_STALE_MS here was the P2 link killer: the MTU exchange was the
     * only re-arm source (WRITE/READ were never emitted), so EVERY usable
     * link was torn down ~20 s after its one-shot exchange — observed live:
     * [ATT] acl-in at T, RECOVERY: CONN_STALE at exactly T+20.000 s while
     * MTU 247 and full discovery were answered. A deadline of 0 disarms. */
    rec->conn_stale_deadline = 0U;
}

void ap510_ble_recovery_on_link_activity(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    if (rec == NULL || rec->connections == 0U)
        return;
    /* Activity on a HEALTHY link is observation only: re-arming the stale
     * killer here would resurrect the 20 s teardown for idle-but-usable
     * links (the P2 failure). Only a half-open link (no MTU yet) keeps its
     * connect-time window. The peer's supervision owns dead-link cleanup
     * once the link is usable. */
    if (rec->link_healthy)
        return;
    rec->conn_stale_deadline = arm(now_ms, AP510_BLE_RECOVERY_CONN_STALE_MS);
}

ap510_ble_recovery_action_t ap510_ble_recovery_on_disconnected(ap510_ble_recovery_t *rec,
                                                               uint32_t now_ms) {
    if (rec == NULL)
        return AP510_BLE_RECOVERY_NONE;
    if (rec->connections > 0U)
        rec->connections--;

    if (!rec->link_healthy) {
        /* Opened and closed without ever becoming usable — the CONN_DROP
         * signature. */
        rec->conn_drops++;
        if (rec->conn_drop_streak < UINT8_MAX)
            rec->conn_drop_streak++;
    }
    rec->link_healthy = false;

    if (rec->connections == 0U) {
        rec->conn_stale_deadline = 0U;
        /* The host restarts advertising from here; the verify watchdog checks
         * that the controller actually came back on air. */
        rec->adv_verify_deadline = arm(now_ms, AP510_BLE_RECOVERY_ADV_VERIFY_MS);
    }

    if (rec->conn_drop_streak >= AP510_BLE_RECOVERY_CONN_DROP_STREAK) {
        rec->conn_drop_streak = 0U;
        rec->last_cause = AP510_BLE_RECOVERY_CAUSE_CONN_DROP;
        return AP510_BLE_RECOVERY_REARM;
    }
    return AP510_BLE_RECOVERY_NONE;
}

void ap510_ble_recovery_on_adv_started(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    (void)now_ms;
    if (rec == NULL)
        return;
    rec->advertising = true;
    rec->adv_verify_deadline = 0U;
    /* The controller came back on air on its own: restore the full re-arm
     * budget so a later wedge gets the same number of attempts. */
    rec->adv_verify_resets = 0U;
}

void ap510_ble_recovery_on_adv_stopped(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    if (rec == NULL)
        return;
    rec->advertising = false;
    /* Only a fault when there is nothing to advertise to — see the guard note
     * in the header. ADV_STOPPED can legitimately arrive before CONNECTED. */
    if (rec->connections == 0U)
        rec->adv_verify_deadline = arm(now_ms, AP510_BLE_RECOVERY_ADV_VERIFY_MS);
}

void ap510_ble_recovery_on_hci_activity(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    if (rec == NULL)
        return;
    rec->hci_wedged = false;
    rec->hci_alive_deadline = arm(now_ms, AP510_BLE_RECOVERY_HCI_ALIVE_TIMEOUT_MS);
}

ap510_ble_recovery_action_t ap510_ble_recovery_tick(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    if (rec == NULL)
        return AP510_BLE_RECOVERY_NONE;

    /* HCI-alive first: it is observation only and never returns an action,
     * so it cannot mask one of the recoverable faults below. */
    if (deadline_passed(now_ms, rec->hci_alive_deadline) && !rec->hci_wedged) {
        /* Latched until HCI activity resumes, so one silence spell counts
         * once however long it lasts (Cordio parity). The counter answers
         * "how many times did the radio go deaf", which is the question that
         * decides whether to power cycle; "for how long" is already visible
         * in the heartbeat timestamps. */
        rec->hci_wedged = true;
        rec->hci_wedges++;
    }

    /* Connection-stale: a half-open link the controller never closed. */
    if (rec->connections > 0U && deadline_passed(now_ms, rec->conn_stale_deadline)) {
        rec->conn_stale_deadline = 0U;
        rec->last_cause = AP510_BLE_RECOVERY_CAUSE_CONN_STALE;
        return AP510_BLE_RECOVERY_REARM;
    }

    /* Advertising-verify. */
    if (deadline_passed(now_ms, rec->adv_verify_deadline) && !rec->advertising &&
        rec->connections == 0U) {
        if (rec->adv_verify_resets >= AP510_BLE_RECOVERY_ADV_VERIFY_MAX_RESETS) {
            /* Say it once and stop. Bumping past the cap latches the message
             * so it is not repeated every retry window; ADV_STARTED clears
             * the counter, so if the controller ever does come back the
             * watchdog resumes normally. */
            rec->adv_verify_deadline = 0U;
            if (rec->adv_verify_resets == AP510_BLE_RECOVERY_ADV_VERIFY_MAX_RESETS) {
                rec->adv_verify_resets++;
                rec->last_cause = AP510_BLE_RECOVERY_CAUSE_ADV_VERIFY;
                return AP510_BLE_RECOVERY_EXHAUSTED;
            }
            return AP510_BLE_RECOVERY_NONE;
        }
        rec->adv_verify_resets++;
        rec->last_cause = AP510_BLE_RECOVERY_CAUSE_ADV_VERIFY;
        return AP510_BLE_RECOVERY_REARM;
    }

    return AP510_BLE_RECOVERY_NONE;
}

void ap510_ble_recovery_on_rearm_done(ap510_ble_recovery_t *rec, uint32_t now_ms) {
    if (rec == NULL)
        return;
    rec->controller_resets++;
    if (rec->last_cause == AP510_BLE_RECOVERY_CAUSE_CONN_STALE)
        rec->conn_stale_resets++;
    /* Keep the verify watchdog armed across the reset: if the re-arm's own
     * advertising restart also fails, this is what checks again. A successful
     * ADV_STARTED or a CONNECTED cancels it. */
    rec->advertising = false;
    rec->adv_verify_deadline = arm(now_ms, AP510_BLE_RECOVERY_ADV_VERIFY_RETRY_MS);
}

ap510_ble_recovery_cause_t ap510_ble_recovery_last_cause(const ap510_ble_recovery_t *rec) {
    return (rec == NULL) ? AP510_BLE_RECOVERY_CAUSE_NONE : rec->last_cause;
}

const char *ap510_ble_recovery_cause_name(ap510_ble_recovery_cause_t cause) {
    switch (cause) {
    case AP510_BLE_RECOVERY_CAUSE_CONN_DROP:
        return "CONN_DROP";
    case AP510_BLE_RECOVERY_CAUSE_ADV_VERIFY:
        return "ADV_VERIFY";
    case AP510_BLE_RECOVERY_CAUSE_CONN_STALE:
        return "CONN_STALE";
    case AP510_BLE_RECOVERY_CAUSE_NONE:
    default:
        return "NONE";
    }
}
