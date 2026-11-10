/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host-neutral BLE controller recovery state machine
 * (docs/BLE_RADIO_RECOVERY.md).
 *
 * The Cordio host (src/ble_peripheral.c) grew four watchdogs against the
 * "device advertises but is unreachable, only a power cycle recovers it"
 * wedge. That logic was welded to WSF timers and DmDevReset(), so the miniBLE
 * image inherited none of it and reported hardcoded zeros for every recovery
 * counter (src/app_runtime.c, AP510_BLE_HOST_MINI branch).
 *
 * This module is the detection half, lifted out of both hosts: pure state
 * plus a caller-supplied monotonic millisecond clock, no WSF, no FreeRTOS, no
 * printf, no HCI. Feeding it link events returns an action for the caller to
 * perform. That split is deliberate — the detection rules are the part with
 * the subtle guards, and they are the part a host test can actually cover
 * (tests/test_ble_recovery.c), while performing a controller re-arm is
 * inherently target-only.
 *
 * The four detectors, all preserved from the Cordio implementation:
 *
 *   1. CONN_DROP streak (§6.1) — a connection that opens and closes without
 *      ever becoming usable (no MTU exchange, no CCC enable) is the wedge
 *      signature. Two consecutively trigger a re-arm. A healthy connection
 *      clears the streak, so ordinary connect/disconnect cycles never re-arm.
 *
 *   2. Advertising-verify (§5) — after a disconnect the host restarts
 *      advertising; if the controller does not actually come back on air, the
 *      device is invisible while the host believes otherwise. Not-advertising
 *      with zero connections for ADV_VERIFY_MS is the fault. The
 *      zero-connections guard is load-bearing: advertising legitimately stops
 *      when a connection supersedes it, and without the guard this fires two
 *      seconds into a perfectly healthy link and resets it away.
 *
 *   3. Connection-stale (§6.3) — a half-open link the controller never
 *      reported as closed. The CONN_DROP path cannot see it, because that
 *      only fires once the connection count reaches zero.
 *
 *   4. HCI-alive (§6.4) — the controller stopped answering HCI entirely.
 *      Counted, never acted on: no host-side reset recovers this one, so a
 *      climbing count is the signal to power cycle rather than to keep
 *      retrying.
 */
#ifndef AP510_BLE_RECOVERY_H
#define AP510_BLE_RECOVERY_H

#include <stdbool.h>
#include <stdint.h>

/* Timings and caps mirror the Cordio constants exactly (ble_peripheral.c)
 * so behaviour does not change with the host stack. */
#define AP510_BLE_RECOVERY_CONN_DROP_STREAK 2U
#define AP510_BLE_RECOVERY_ADV_VERIFY_MS 2000U
#define AP510_BLE_RECOVERY_ADV_VERIFY_RETRY_MS 5000U
#define AP510_BLE_RECOVERY_ADV_VERIFY_MAX_RESETS 6U
#define AP510_BLE_RECOVERY_CONN_STALE_MS 20000U
#define AP510_BLE_RECOVERY_HCI_ALIVE_TIMEOUT_MS 30000U

typedef enum {
    AP510_BLE_RECOVERY_NONE = 0,
    /* Re-arm the controller: HCI reset + LE bring-up + restart advertising.
     * The caller performs it and reports back via _on_rearm_done(). */
    AP510_BLE_RECOVERY_REARM = 1,
    /* The re-arm budget is spent and advertising still has not returned.
     * Emitted exactly once per exhaustion so the caller can say so and stop;
     * repeating a reset that already failed six times does not recover a deaf
     * controller, it only keeps restarting radio bring-up. */
    AP510_BLE_RECOVERY_EXHAUSTED = 2,
} ap510_ble_recovery_action_t;

typedef enum {
    AP510_BLE_RECOVERY_CAUSE_NONE = 0,
    AP510_BLE_RECOVERY_CAUSE_CONN_DROP = 1,
    AP510_BLE_RECOVERY_CAUSE_ADV_VERIFY = 2,
    AP510_BLE_RECOVERY_CAUSE_CONN_STALE = 3,
} ap510_ble_recovery_cause_t;

typedef struct {
    /* Counters — the public telemetry, mirrored into mini_ble_health_t and
     * read by tools/ble_radio_health.py. */
    uint32_t conn_drops;        /* connections closed without becoming usable */
    uint32_t controller_resets; /* re-arms performed, all causes             */
    uint32_t conn_stale_resets; /* the subset caused by the stale watchdog   */
    uint32_t hci_wedges;        /* controller stopped answering HCI entirely */
    uint8_t conn_drop_streak;   /* consecutive unusable connections          */

    /* Detector state. */
    bool link_healthy;   /* current link reached MTU/CCC                     */
    bool advertising;    /* host belief, from ADV_STARTED / ADV_STOPPED      */
    bool hci_wedged;     /* latched so one silence spell counts once         */
    uint8_t connections; /* open connections, host side                      */
    uint8_t adv_verify_resets;
    ap510_ble_recovery_cause_t last_cause;

    /* Deadlines, in the caller's monotonic ms. 0 == disarmed. Compared with
     * wrap-safe signed differences, so a 32-bit tick rollover cannot make a
     * deadline unreachable. */
    uint32_t adv_verify_deadline;
    uint32_t conn_stale_deadline;
    uint32_t hci_alive_deadline;
} ap510_ble_recovery_t;

/* Zero the state and arm the HCI-alive watchdog from `now_ms`. */
void ap510_ble_recovery_init(ap510_ble_recovery_t *rec, uint32_t now_ms);

/* Link lifecycle. */
void ap510_ble_recovery_on_connected(ap510_ble_recovery_t *rec, uint32_t now_ms);
/* The link reached a usable state — ATT MTU exchanged or a CCC enabled.
 * Clears the CONN_DROP streak. */
void ap510_ble_recovery_on_link_healthy(ap510_ble_recovery_t *rec, uint32_t now_ms);
/* Any evidence the link is alive (ACL in/out, ATT traffic): restarts the
 * stale countdown. */
void ap510_ble_recovery_on_link_activity(ap510_ble_recovery_t *rec, uint32_t now_ms);
ap510_ble_recovery_action_t ap510_ble_recovery_on_disconnected(ap510_ble_recovery_t *rec,
                                                               uint32_t now_ms);

/* Advertising belief. */
void ap510_ble_recovery_on_adv_started(ap510_ble_recovery_t *rec, uint32_t now_ms);
void ap510_ble_recovery_on_adv_stopped(ap510_ble_recovery_t *rec, uint32_t now_ms);

/* Any HCI event from the controller — proof it is still answering. */
void ap510_ble_recovery_on_hci_activity(ap510_ble_recovery_t *rec, uint32_t now_ms);

/* Deadline check; call periodically. Returns the action to perform. */
ap510_ble_recovery_action_t ap510_ble_recovery_tick(ap510_ble_recovery_t *rec, uint32_t now_ms);

/* The caller performed the re-arm returned by _on_disconnected()/_tick().
 * Bumps controller_resets (and conn_stale_resets when the stale watchdog was
 * the cause) and re-arms the verify watchdog across the reset — without that
 * the recovery is one-shot: if the re-arm's own advertising restart also
 * fails, nothing checks again and the device stays dark until a power cycle. */
void ap510_ble_recovery_on_rearm_done(ap510_ble_recovery_t *rec, uint32_t now_ms);

/* Which detector produced the most recent action (for the log line). */
ap510_ble_recovery_cause_t ap510_ble_recovery_last_cause(const ap510_ble_recovery_t *rec);
const char *ap510_ble_recovery_cause_name(ap510_ble_recovery_cause_t cause);

#endif /* AP510_BLE_RECOVERY_H */
