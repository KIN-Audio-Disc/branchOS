/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host tests for the BLE controller recovery detector (src/ble_recovery.c).
 *
 * The rules these lock down are the ones that were expensive to get right in
 * the Cordio implementation and easy to break in a port: a healthy link must
 * never trigger a re-arm, the advertising-verify watchdog must not fire while
 * a connection is up, and the re-arm budget must be capped and refilled only
 * by advertising actually coming back.
 */
#include "ble_recovery.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* A connection that opens, negotiates, and closes cleanly. */
static void healthy_cycle(ap510_ble_recovery_t *rec, uint32_t at_ms) {
    ap510_ble_recovery_on_connected(rec, at_ms);
    ap510_ble_recovery_on_link_healthy(rec, at_ms + 50U);
    (void)ap510_ble_recovery_on_disconnected(rec, at_ms + 100U);
    ap510_ble_recovery_on_adv_started(rec, at_ms + 110U);
}

/* A connection that opens and closes without ever becoming usable. */
static ap510_ble_recovery_action_t drop_cycle(ap510_ble_recovery_t *rec, uint32_t at_ms) {
    ap510_ble_recovery_on_connected(rec, at_ms);
    return ap510_ble_recovery_on_disconnected(rec, at_ms + 100U);
}

static void test_healthy_cycles_never_rearm(void) {
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, 0U);
    ap510_ble_recovery_on_adv_started(&rec, 0U);

    /* Twenty ordinary connect/disconnect cycles. Advertising comes back each
     * time, so nothing here is a fault. */
    for (uint32_t i = 0U; i < 20U; i++) {
        healthy_cycle(&rec, 1000U + i * 1000U);
        assert(ap510_ble_recovery_tick(&rec, 1000U + i * 1000U + 500U) == AP510_BLE_RECOVERY_NONE);
    }
    assert(rec.conn_drops == 0U);
    assert(rec.controller_resets == 0U);
    assert(rec.conn_drop_streak == 0U);
    printf("  healthy cycles never re-arm: OK\n");
}

static void test_two_conn_drops_rearm(void) {
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, 0U);
    ap510_ble_recovery_on_adv_started(&rec, 0U);

    assert(drop_cycle(&rec, 1000U) == AP510_BLE_RECOVERY_NONE);
    assert(rec.conn_drops == 1U);
    assert(rec.conn_drop_streak == 1U);

    /* Second consecutive unusable connection: this is the trigger. */
    assert(drop_cycle(&rec, 2000U) == AP510_BLE_RECOVERY_REARM);
    assert(rec.conn_drops == 2U);
    assert(ap510_ble_recovery_last_cause(&rec) == AP510_BLE_RECOVERY_CAUSE_CONN_DROP);
    /* The streak resets on trigger so the next re-arm needs two fresh drops. */
    assert(rec.conn_drop_streak == 0U);

    ap510_ble_recovery_on_rearm_done(&rec, 2100U);
    assert(rec.controller_resets == 1U);
    /* CONN_DROP is not the stale watchdog, so that subset must stay at zero. */
    assert(rec.conn_stale_resets == 0U);
    printf("  two conn drops re-arm: OK\n");
}

static void test_healthy_link_breaks_the_streak(void) {
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, 0U);
    ap510_ble_recovery_on_adv_started(&rec, 0U);

    assert(drop_cycle(&rec, 1000U) == AP510_BLE_RECOVERY_NONE);
    assert(rec.conn_drop_streak == 1U);
    /* One good connection in between must clear the streak... */
    healthy_cycle(&rec, 2000U);
    assert(rec.conn_drop_streak == 0U);
    /* ...so the next drop is a first drop, not a trigger. */
    assert(drop_cycle(&rec, 3000U) == AP510_BLE_RECOVERY_NONE);
    assert(rec.controller_resets == 0U);
    printf("  healthy link breaks the streak: OK\n");
}

static void test_adv_verify_fires_only_with_no_connection(void) {
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, 0U);

    /* ADV_STOPPED delivered before CONNECTED — the ordering that made the
     * zero-connections guard load-bearing. A connection then comes up, and
     * the watchdog must NOT reset a perfectly healthy link. */
    ap510_ble_recovery_on_adv_stopped(&rec, 1000U);
    ap510_ble_recovery_on_connected(&rec, 1010U);
    ap510_ble_recovery_on_link_healthy(&rec, 1020U);
    for (uint32_t t = 1000U; t <= 10000U; t += 250U) {
        ap510_ble_recovery_on_link_activity(&rec, t);
        assert(ap510_ble_recovery_tick(&rec, t) == AP510_BLE_RECOVERY_NONE);
    }
    assert(rec.controller_resets == 0U);
    printf("  adv-verify holds off while connected: OK\n");
}

static void test_adv_verify_rearms_when_advertising_never_returns(void) {
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, 0U);
    ap510_ble_recovery_on_adv_started(&rec, 0U);

    /* Disconnect, and the controller never comes back on air. */
    ap510_ble_recovery_on_connected(&rec, 1000U);
    ap510_ble_recovery_on_link_healthy(&rec, 1050U);
    (void)ap510_ble_recovery_on_disconnected(&rec, 1100U);
    ap510_ble_recovery_on_adv_stopped(&rec, 1110U);

    /* Before the verify window elapses: nothing. */
    assert(ap510_ble_recovery_tick(&rec, 1200U) == AP510_BLE_RECOVERY_NONE);

    uint32_t now = 1110U + AP510_BLE_RECOVERY_ADV_VERIFY_MS;
    unsigned int rearms = 0U;
    /* Drive well past the cap; every re-arm fails to restore advertising. */
    for (unsigned int i = 0U; i < 20U; i++) {
        ap510_ble_recovery_action_t action = ap510_ble_recovery_tick(&rec, now);
        if (action == AP510_BLE_RECOVERY_REARM) {
            rearms++;
            ap510_ble_recovery_on_rearm_done(&rec, now);
        } else if (action == AP510_BLE_RECOVERY_EXHAUSTED) {
            break;
        }
        now += AP510_BLE_RECOVERY_ADV_VERIFY_RETRY_MS;
    }
    assert(rearms == AP510_BLE_RECOVERY_ADV_VERIFY_MAX_RESETS);
    assert(rec.controller_resets == AP510_BLE_RECOVERY_ADV_VERIFY_MAX_RESETS);
    assert(ap510_ble_recovery_last_cause(&rec) == AP510_BLE_RECOVERY_CAUSE_ADV_VERIFY);

    /* Exhausted is emitted once, then the detector goes quiet. */
    for (unsigned int i = 0U; i < 5U; i++) {
        now += AP510_BLE_RECOVERY_ADV_VERIFY_RETRY_MS;
        assert(ap510_ble_recovery_tick(&rec, now) == AP510_BLE_RECOVERY_NONE);
    }
    assert(rec.controller_resets == AP510_BLE_RECOVERY_ADV_VERIFY_MAX_RESETS);

    /* If the controller does come back on its own, the budget refills. */
    ap510_ble_recovery_on_adv_started(&rec, now);
    assert(rec.adv_verify_resets == 0U);
    printf("  adv-verify caps and refills its budget: OK\n");
}

static void test_conn_stale_rearms_and_is_counted_separately(void) {
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, 0U);
    ap510_ble_recovery_on_adv_started(&rec, 0U);
    ap510_ble_recovery_on_connected(&rec, 1000U);
    /* NOTE: this link NEVER reaches MTU (no on_link_healthy) — it is the
     * half-open case the stale killer exists for. A healthy link is covered
     * by test_link_healthy_disarms_stale (the old version of this test
     * called on_link_healthy at 1050 and then expected the link to die when
     * traffic stopped — it encoded the P2 zombie-kill bug as spec). */

    /* Traffic keeps the half-open link alive well past the stale window. */
    for (uint32_t t = 1000U; t < 1000U + AP510_BLE_RECOVERY_CONN_STALE_MS * 3U; t += 1000U) {
        ap510_ble_recovery_on_link_activity(&rec, t);
        assert(ap510_ble_recovery_tick(&rec, t) == AP510_BLE_RECOVERY_NONE);
    }

    /* Then it goes quiet: half-open link the controller never closed. */
    const uint32_t last = 1000U + AP510_BLE_RECOVERY_CONN_STALE_MS * 3U;
    assert(ap510_ble_recovery_tick(&rec, last + AP510_BLE_RECOVERY_CONN_STALE_MS + 1U) ==
           AP510_BLE_RECOVERY_REARM);
    assert(ap510_ble_recovery_last_cause(&rec) == AP510_BLE_RECOVERY_CAUSE_CONN_STALE);

    ap510_ble_recovery_on_rearm_done(&rec, last + AP510_BLE_RECOVERY_CONN_STALE_MS + 2U);
    assert(rec.controller_resets == 1U);
    /* The stale subset is what proves this wedge form is self-healing. */
    assert(rec.conn_stale_resets == 1U);
    printf("  conn-stale re-arms and counts separately: OK\n");
}

/* P2 regression: a link that completed the ATT MTU exchange is healthy and
 * must NEVER be killed by CONN_STALE, however long it sits idle. Under the
 * old semantics on_link_healthy re-armed the +20 s killer and traffic
 * re-armed it by another +20 s, so an idle-but-usable link died ~20 s after
 * its last activity — observed live: [ATT] acl-in at T, RECOVERY: CONN_STALE
 * at exactly T+20.000 s while MTU 247 + full discovery were answered. */
static void test_link_healthy_disarms_stale(void) {
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, 0U);

    ap510_ble_recovery_on_connected(&rec, 1000U);
    /* Traffic while still half-open keeps the connect-time window armed. */
    ap510_ble_recovery_on_link_activity(&rec, 1500U);

    /* MTU exchange completes: healthy -> the stale killer disarms. */
    ap510_ble_recovery_on_link_healthy(&rec, 2000U);
    assert(rec.link_healthy);

    /* Idle far past every old kill point: no teardown, no re-arm, no reset. */
    for (uint32_t t = 2000U; t <= 700000U; t += 5000U) {
        assert(ap510_ble_recovery_tick(&rec, t) == AP510_BLE_RECOVERY_NONE);
    }
    assert(rec.controller_resets == 0U);
    assert(rec.conn_stale_resets == 0U);

    /* Even activity on the healthy link must not resurrect the killer. */
    ap510_ble_recovery_on_link_activity(&rec, 705000U);
    for (uint32_t t = 705000U; t <= 730000U; t += 1000U) {
        assert(ap510_ble_recovery_tick(&rec, t) == AP510_BLE_RECOVERY_NONE);
    }

    /* The healthy link still closes normally: connections drain, and the
     * healthy state means it never counts as a CONN_DROP or re-arms. (The
     * adv-verify watchdog legitimately re-arms after the disconnect once
     * advertising restarts — assert inside its window only.) */
    ap510_ble_recovery_on_disconnected(&rec, 731000U);
    assert(rec.connections == 0U);
    assert(ap510_ble_recovery_tick(&rec, 731001U) == AP510_BLE_RECOVERY_NONE);
    assert(rec.controller_resets == 0U);
    assert(rec.conn_drops == 0U);
    assert(rec.conn_stale_resets == 0U);
    printf("  link-healthy disarms the stale killer: OK\n");
}

static void test_hci_wedge_counts_once_per_silence_spell(void) {
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, 0U);

    /* Controller answering: never a wedge. */
    for (uint32_t t = 0U; t < AP510_BLE_RECOVERY_HCI_ALIVE_TIMEOUT_MS * 3U; t += 1000U) {
        ap510_ble_recovery_on_hci_activity(&rec, t);
        (void)ap510_ble_recovery_tick(&rec, t);
    }
    assert(rec.hci_wedges == 0U);

    /* Goes silent for two-plus timeout windows. The count is latched: one
     * spell is one wedge however long it lasts, not one per window and
     * certainly not one per tick. */
    uint32_t now = AP510_BLE_RECOVERY_HCI_ALIVE_TIMEOUT_MS * 3U;
    const uint32_t silent_until = now + AP510_BLE_RECOVERY_HCI_ALIVE_TIMEOUT_MS * 2U + 100U;
    for (; now <= silent_until; now += 500U) {
        /* It also never returns an action — nothing on the host recovers a
         * deaf controller, so this must not trigger a re-arm loop. */
        assert(ap510_ble_recovery_tick(&rec, now) == AP510_BLE_RECOVERY_NONE);
    }
    assert(rec.hci_wedges == 1U);

    /* Activity resumes: the latch clears... */
    ap510_ble_recovery_on_hci_activity(&rec, now);
    assert(rec.hci_wedged == false);
    assert(rec.hci_wedges == 1U);

    /* ...so a second, distinct spell is counted again. */
    now += AP510_BLE_RECOVERY_HCI_ALIVE_TIMEOUT_MS + 1U;
    assert(ap510_ble_recovery_tick(&rec, now) == AP510_BLE_RECOVERY_NONE);
    assert(rec.hci_wedges == 2U);
    printf("  hci wedge counts once per silence spell: OK\n");
}

static void test_deadlines_survive_tick_rollover(void) {
    /* Start just before the 32-bit millisecond wrap. A naive `now >= deadline`
     * comparison leaves every watchdog unarmed across the boundary. */
    const uint32_t base = 0xFFFFFF00U;
    ap510_ble_recovery_t rec;
    ap510_ble_recovery_init(&rec, base);
    ap510_ble_recovery_on_adv_started(&rec, base);

    ap510_ble_recovery_on_connected(&rec, base + 100U);
    ap510_ble_recovery_on_link_healthy(&rec, base + 150U);
    (void)ap510_ble_recovery_on_disconnected(&rec, base + 200U);
    ap510_ble_recovery_on_adv_stopped(&rec, base + 210U);

    /* This time is past the wrap: base + 210 + 2000 overflows. */
    const uint32_t after = base + 210U + AP510_BLE_RECOVERY_ADV_VERIFY_MS + 1U;
    assert(after < base); /* confirm the test really crossed the boundary */
    assert(ap510_ble_recovery_tick(&rec, after) == AP510_BLE_RECOVERY_REARM);
    printf("  deadlines survive tick rollover: OK\n");
}

static void test_null_state_is_inert(void) {
    assert(ap510_ble_recovery_on_disconnected(NULL, 0U) == AP510_BLE_RECOVERY_NONE);
    assert(ap510_ble_recovery_tick(NULL, 0U) == AP510_BLE_RECOVERY_NONE);
    assert(ap510_ble_recovery_last_cause(NULL) == AP510_BLE_RECOVERY_CAUSE_NONE);
    ap510_ble_recovery_init(NULL, 0U);
    ap510_ble_recovery_on_connected(NULL, 0U);
    ap510_ble_recovery_on_link_healthy(NULL, 0U);
    ap510_ble_recovery_on_link_activity(NULL, 0U);
    ap510_ble_recovery_on_adv_started(NULL, 0U);
    ap510_ble_recovery_on_adv_stopped(NULL, 0U);
    ap510_ble_recovery_on_hci_activity(NULL, 0U);
    ap510_ble_recovery_on_rearm_done(NULL, 0U);
    printf("  null state is inert: OK\n");
}

int main(void) {
    printf("ble_recovery:\n");
    test_healthy_cycles_never_rearm();
    test_two_conn_drops_rearm();
    test_healthy_link_breaks_the_streak();
    test_adv_verify_fires_only_with_no_connection();
    test_adv_verify_rearms_when_advertising_never_returns();
    test_conn_stale_rearms_and_is_counted_separately();
    test_link_healthy_disarms_stale();
    test_hci_wedge_counts_once_per_silence_spell();
    test_deadlines_survive_tick_rollover();
    test_null_state_is_inert();
    printf("ble_recovery: all tests passed\n");
    return 0;
}
