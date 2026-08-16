/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * miniBLE host integration for ble_task (AP510_BLE_HOST=miniBLE).
 *
 * P0 advertising-only profile: mini_ble_init() with the fixed device name,
 * then mini_ble_adv_start(). The MINI_BLE_EVT_ADV_STARTED event prints the
 * exact markers tools/hil_test.py requires — HIL_MARKER_CMSIS_NN_PASS for
 * the application marker and HIL_MARKER_BLE_ADV_STARTED for the bluetooth
 * marker (src/hil_markers.h, single-sourced with tools/hil_markers.py,
 * F-16). Risk #7 in BLE_MIGRATION.md: the marker text is a hard contract of
 * the RTT smoke test and must not drift.
 *
 * P2 bond persistence (docs/BLE_MIGRATION.md §3 P2 item 4): the app feeds
 * the host-neutral bond store (src/bond_store.c) from the miniBLE
 * PAIRING_COMPLETE and CCC_CHANGED events, and answers LE LTK requests from
 * the persisted store so a bonded peer reconnects after reboot without
 * re-pairing (the reboot-reconnect restore path). ble_mini_host_init()
 * restores the latest committed snapshot before advertising — parity with
 * the Cordio boot ordering (docs/BLUETOOTH.md §GATT peripheral).
 *
 * src/display_service.c (unmodified) still calls ap510_ble_connection_count()
 * under AP510_ENABLE_KDP && AP510_ENABLE_BLE; that symbol is mapped here to
 * the miniBLE host so the shared display path keeps working.
 */
#include "ble_mini_host.h"

#include <stdio.h>
#include <string.h>

#include "am_devices_510L_radio.h"
#include "ble_host.h"
#include "ble_mini_kdp.h"
#include "ble_recovery.h"
#include "bond_store.h"
#include "hci_mini.h"
#include "hil_markers.h"
#include "kdp_stream.h"
#include "kdp_uplink.h"
#include "miniBLE.h"
#include "panic_dump.h"
#include "radio_mini.h"
#include "smp_mini.h"

/* Advertising identity + cadence live in ble_mini_host.h (name "KIN Media",
 * matching the Cordio image's s_service.name and tools/ble_gatt_test.py's
 * DEVICE_NAME). The RTT marker text below greps the same name via
 * tools/hil_test.py. */

/* Cordio parity: the working image sets TX power to +4 dBm
 * (the former Cordio host: ns_ble_set_tx_power(TX_POWER_LEVEL_PLUS_4P0_dBm));
 * radio_mini_set_tx_power() maps the dBm value onto the Ambiq vendor HCI
 * (0xFC83) the Cordio compat path uses. */
#define BLE_MINI_HOST_TX_POWER_DBM 4

/* ---- CM4 diagnostic probe ----
 * A host tool (tools/cm4_readmem.py) writes a READ_MEM/READ_REG request into
 * g_ap510_cm4_probe; ble_mini_host_poll() picks it up from the running BLE
 * task and performs the CM4 system-request read exactly like HCI traffic.
 * The reply arrives via the driver's SYS RX callback and is printed as the
 * [CM4RD] / "Read remote mem" RTT lines the tool parses. */
typedef struct {
    uint32_t seq;
    uint32_t op;
    uint32_t addr;
    uint32_t size;
} ap510_cm4_probe_t;

volatile ap510_cm4_probe_t g_ap510_cm4_probe;

void ap510_ble_poll_cm4_probe(void) {
    static uint32_t s_last_seq;

    const uint32_t seq = g_ap510_cm4_probe.seq;
    if ((seq == 0U) || (seq == s_last_seq))
        return;
    s_last_seq = seq;

    const uint32_t op = g_ap510_cm4_probe.op;
    const uint32_t addr = g_ap510_cm4_probe.addr;
    const uint32_t size = g_ap510_cm4_probe.size;
    uint8_t frame[16] = {0};

    if (op == 0U) { /* READ_MEM */
        if (size > 0x80U) {
            printf("[CM4RD] seq=%lu REJECT size>0x80\r\n", (unsigned long)seq);
            g_ap510_cm4_probe.seq = 0U;
            return;
        }
        frame[0] = 0xE0;
        frame[1] = 0x03;
        frame[2] = 0x09;
        frame[3] = 0x00;
        frame[4] = 0xDE;
        frame[5] = 0xAD;
        frame[6] = 0xBE;
        frame[7] = 0xEF;
        frame[8] = (uint8_t)addr;
        frame[9] = (uint8_t)(addr >> 8);
        frame[10] = (uint8_t)(addr >> 16);
        frame[11] = (uint8_t)(addr >> 24);
        frame[12] = (uint8_t)size;
        (void)am_devices_510L_radio_write(frame, 13U);
        printf("[CM4RD] seq=%lu READ_MEM addr=0x%08lx size=%lu\r\n", (unsigned long)seq,
               (unsigned long)addr, (unsigned long)size);
    } else if (op == 1U) { /* READ_REG */
        frame[0] = 0xE0;
        frame[1] = 0x01;
        frame[2] = 0x04;
        frame[3] = 0x00;
        frame[4] = 0xDE;
        frame[5] = 0xAD;
        frame[6] = 0xBE;
        frame[7] = 0xEF;
        frame[8] = (uint8_t)addr;
        frame[9] = (uint8_t)(addr >> 8);
        frame[10] = (uint8_t)(addr >> 16);
        frame[11] = (uint8_t)(addr >> 24);
        (void)am_devices_510L_radio_write(frame, 12U);
        printf("[CM4RD] seq=%lu READ_REG addr=0x%08lx\r\n", (unsigned long)seq,
               (unsigned long)addr);
    } else {
        printf("[CM4RD] seq=%lu UNKNOWN op=%lu\r\n", (unsigned long)seq, (unsigned long)op);
    }
    g_ap510_cm4_probe.seq = 0U;
}

/* ---- Controller recovery (docs/BLE_RADIO_RECOVERY.md) -------------------
 * The detection rules live in the host-neutral src/ble_recovery.c so they are
 * covered by tests/test_ble_recovery.c; this file supplies the events, the
 * clock, and the action.
 *
 * SCOPE OF THE ACTION on miniBLE: a re-arm here restarts advertising. It is
 * NOT yet the full Cordio DmDevReset equivalent (HCI reset + LE bring-up),
 * because on this controller an HCI reset reboots the controller firmware
 * (~7 s, see the hci_reset() note in miniBLE.c mini_ble_init) and miniBLE
 * exposes no re-entrant bring-up path for it. controller_resets therefore
 * counts host-initiated recovery attempts, which is what the health tool
 * reports; the heavier controller reset is a separate, HIL-gated change.
 */
static ap510_ble_recovery_t s_recovery;

static void ble_mini_host_publish_health(void) {
    g_mini_ble_health.unusable_conn_drops = s_recovery.conn_drops;
    g_mini_ble_health.controller_resets = s_recovery.controller_resets;
    g_mini_ble_health.conn_stale_resets = s_recovery.conn_stale_resets;
    g_mini_ble_health.hci_wedges = s_recovery.hci_wedges;
    g_mini_ble_health.conn_drop_streak = s_recovery.conn_drop_streak;
}

/* Perform whatever the detector asked for. Kept in one place so the action
 * has a single seam to widen when the full controller reset lands. */
static void ble_mini_host_apply_recovery(ap510_ble_recovery_action_t action, uint32_t now_ms) {
    const char *cause = ap510_ble_recovery_cause_name(ap510_ble_recovery_last_cause(&s_recovery));

#if AP510_ENABLE_PANIC_DUMP
    /* Soft-panic capture (docs/PANIC_DUMP_SPEC.md §2.2/§3): every real
     * recovery action — re-arm or exhausted — parks a record (reason from
     * the detector's last cause + live health counters + RTT tail) in the
     * SRAM panic page with the pending flag. No reset: the app keeps
     * running and library_task flushes on its next loop iteration. */
    if ((action == AP510_BLE_RECOVERY_REARM || action == AP510_BLE_RECOVERY_EXHAUSTED) &&
        (ap510_ble_recovery_last_cause(&s_recovery) != AP510_BLE_RECOVERY_CAUSE_NONE)) {
        const ap510_ble_recovery_cause_t last_cause = ap510_ble_recovery_last_cause(&s_recovery);
        panic_dump_reason_t reason = PANIC_DUMP_REASON_RECOVERY_CONN_STALE;
        switch (last_cause) {
        case AP510_BLE_RECOVERY_CAUSE_CONN_DROP:
            reason = PANIC_DUMP_REASON_RECOVERY_CONN_DROP;
            break;
        case AP510_BLE_RECOVERY_CAUSE_ADV_VERIFY:
            reason = PANIC_DUMP_REASON_RECOVERY_ADV_VERIFY;
            break;
        case AP510_BLE_RECOVERY_CAUSE_CONN_STALE:
            reason = PANIC_DUMP_REASON_RECOVERY_CONN_STALE;
            break;
        case AP510_BLE_RECOVERY_CAUSE_NONE:
        default:
            reason = PANIC_DUMP_REASON_RECOVERY_CONN_STALE;
            break;
        }
        panic_dump_soft_context_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.reason = reason;
        ctx.uptime_ms = now_ms;
        (void)panic_dump_snapshot_ble_health(&ctx.health, &ctx.last_recovery_cause);
        panic_dump_capture_soft(&ctx);
    }
#endif

    if (action == AP510_BLE_RECOVERY_REARM) {
        printf("[BLE] RECOVERY: %s — re-arming advertising (attempt %u/%u)\r\n", cause,
               (unsigned int)(s_recovery.adv_verify_resets),
               (unsigned int)AP510_BLE_RECOVERY_ADV_VERIFY_MAX_RESETS);
        /* A CONN_STALE re-arm is the half-open-link case: advertising alone
         * leaves the controller's single connection slot occupied by the
         * phantom link, so new connects hang. Tear the slot down first; the
         * DISCONNECT COMPLETE handler frees it and raises
         * MINI_BLE_EVT_DISCONNECTED, which re-advertises again. */
        if (s_recovery.connections > 0U) {
            (void)mini_ble_force_disconnect();
        }
        (void)mini_ble_adv_start(BLE_MINI_HOST_ADV_INTERVAL_MS);
        ap510_ble_recovery_on_rearm_done(&s_recovery, now_ms);
        ble_mini_host_publish_health();
    } else if (action == AP510_BLE_RECOVERY_EXHAUSTED) {
        printf("[BLE] RECOVERY: %s — %u re-arms did not restore advertising; "
               "controller is unresponsive, power cycle required\r\n",
               cause, (unsigned int)AP510_BLE_RECOVERY_ADV_VERIFY_MAX_RESETS);
    }
}

static void ble_mini_host_evt_cb(const mini_ble_evt_t *evt) {
    if (evt == NULL)
        return;

    /* Any event from the controller is proof it is still answering HCI. */
    ap510_ble_recovery_on_hci_activity(&s_recovery, xTaskGetTickCount());

    switch (evt->type) {
    case MINI_BLE_EVT_ADV_STARTED:
        /*
         * Exact marker strings required by tools/hil_test.py
         * (update_pass_markers) — the literals come from src/hil_markers.h
         * (single-sourced with tools/hil_markers.py, F-16):
         *   HIL_MARKER_CMSIS_NN_PASS       -> application marker
         *   HIL_MARKER_BLE_ADV_STARTED     -> bluetooth marker
         * The former Cordio image emitted both in one [HIL] line;
         * the miniBLE image must emit the identical text.
         */
        printf("[HIL] " HIL_MARKER_CMSIS_NN_PASS "; " HIL_MARKER_BLE_ADV_STARTED "\r\n");
        printf("[INFO] " HIL_MARKER_BLE_ADV_STARTED "\r\n");
        /* Advertising is confirmed on air: cancels the verify watchdog and
         * refills its re-arm budget. */
        ap510_ble_recovery_on_adv_started(&s_recovery, xTaskGetTickCount());
        break;
    case MINI_BLE_EVT_ADV_STOPPED:
        ap510_ble_recovery_on_adv_stopped(&s_recovery, xTaskGetTickCount());
        break;
    case MINI_BLE_EVT_CONNECTED:
        /* On connect, size the KDP stream for
         * the current ATT MTU (23 until the peer exchanges) and arm the
         * recovery checkpoint. The later MTU_UPDATED event re-sizes it (the
         * miniBLE MTU callback already calls kdp_stream_set_mtu). */
        kdp_stream_set_mtu(mini_ble_mtu());
        /* Uplink, every connection:
         * starts a fresh input scope — reset the button seq tracking and
         * arm the INPUT_DESC emission so the first KDP frame after connect
         * configures the mirror's virtual controls (KDP_V2.md §3.4/§3.5). */
        kdp_uplink_on_connect();
        ap510_ble_recovery_on_connected(&s_recovery, xTaskGetTickCount());
        break;
    case MINI_BLE_EVT_MTU_UPDATED:
        /* MTU exchanged — the link reached a usable state, so this is not a
         * CONN_DROP. Clears the streak (ble_recovery.h §1). */
        ap510_ble_recovery_on_link_healthy(&s_recovery, xTaskGetTickCount());
        break;
    case MINI_BLE_EVT_WRITE:
    case MINI_BLE_EVT_READ:
        /* Traffic on the link: restarts the stale countdown. */
        ap510_ble_recovery_on_link_activity(&s_recovery, xTaskGetTickCount());
        break;
    case MINI_BLE_EVT_DISCONNECTED:
        /* A consumed advertisement is gone with the link; re-arm it so the
         * device stays discoverable after every connect/disconnect cycle
         * (parity with the Cordio DM, which restarts advertising). Without
         * this the device silently stops advertising after the first peer
         * connection — the recurring "invisible device" failure mode. */
        printf("[INFO] BLE disconnected; re-advertising as %s\r\n", BLE_MINI_HOST_NAME);
        (void)mini_ble_adv_start(BLE_MINI_HOST_ADV_INTERVAL_MS);
        {
            const uint32_t now = xTaskGetTickCount();
            const ap510_ble_recovery_action_t action =
                ap510_ble_recovery_on_disconnected(&s_recovery, now);
            ble_mini_host_publish_health();
            ble_mini_host_apply_recovery(action, now);
        }
        break;
    case MINI_BLE_EVT_PAIRING_COMPLETE:
        /* P2 item 4: a successful pairing snapshots the bond keys into the
         * host-neutral store (MRAM journal) so the peer reconnects after
         * reboot without re-pairing. Failed pairings (status != 0) are not
         * captured — the store's handle_evt also declines them. */
        if (evt->status == 0U) {
            ap510_bond_evt_t bond_evt;
            memset(&bond_evt, 0, sizeof(bond_evt));
            bond_evt.type = AP510_BOND_EVT_PAIRING_COMPLETE;
            bond_evt.conn_handle = evt->conn_handle;
            bond_evt.status = evt->status;
            memcpy(bond_evt.peer_addr, evt->peer_addr, sizeof(bond_evt.peer_addr));
            bond_evt.peer_addr_type = evt->peer_addr_type;

            /* smp_mini_get_keys() reports the keys bonded for this connection
             * with SMP_KEY_DIST_* bits; translate them to the store's
             * host-neutral AP510_BOND_KEY_* encoding (numerically identical
             * today — translate anyway so a drift in either header cannot
             * silently corrupt the journal key mask). */
            uint8_t smp_key_mask = 0U;
            (void)smp_mini_get_keys(evt->conn_handle, bond_evt.keys.ltk, bond_evt.keys.irk,
                                    &smp_key_mask);
            if ((smp_key_mask & SMP_KEY_DIST_ENC_KEY) != 0U)
                bond_evt.keys.key_mask |= AP510_BOND_KEY_PEER_LTK;
            if ((smp_key_mask & SMP_KEY_DIST_ID_KEY) != 0U)
                bond_evt.keys.key_mask |= AP510_BOND_KEY_IRK;

            ap510_bond_store_handle_evt(&bond_evt);
        }
        break;
    case MINI_BLE_EVT_CCC_CHANGED:
        /* CCCD write: refresh the persisted subscription state for the
         * bonded peer. The store only updates an existing record — a CCC
         * write before any pairing leaves the journal untouched (parity
         * with the Cordio path). The event carries the new CCCD value in
         * value_len (miniBLE.h: "attr_handle + value_len = new CCCD
         * value"). */
        {
            ap510_bond_evt_t bond_evt;
            memset(&bond_evt, 0, sizeof(bond_evt));
            bond_evt.type = AP510_BOND_EVT_CCC_CHANGED;
            bond_evt.conn_handle = evt->conn_handle;
            bond_evt.ccc_value = evt->value_len;
            memcpy(bond_evt.peer_addr, evt->peer_addr, sizeof(bond_evt.peer_addr));
            bond_evt.peer_addr_type = evt->peer_addr_type;
            ap510_bond_store_handle_evt(&bond_evt);
        }
        /* A CCC enable is the other "link became usable" signal (the first is
         * MTU exchange): a peer that subscribed is past discovery. */
        ap510_ble_recovery_on_link_healthy(&s_recovery, xTaskGetTickCount());
        break;
    case MINI_BLE_EVT_LTK_REQUEST:
        /* P2 reboot-reconnect restore path: the peer asks for the LTK after
         * reconnect. Serve it from the persisted bond store, or send the
         * negative reply (NULL -> hci_le_ltk_neg_reply) when there is no
         * bond for this peer — encrypting with a garbage key would only
         * fail authentication downstream. */
        {
            uint8_t ltk[16];
            const bool bonded = ap510_bond_store_get_ltk(evt->peer_addr, evt->peer_addr_type, ltk);
            mini_ble_ltk_reply(evt->conn_handle, bonded ? ltk : NULL);
        }
        break;
    default:
        /* MINI_BLE_EVT_MTU_UPDATED and all other events need no action here:
         * the miniBLE MTU callback already calls kdp_stream_set_mtu(). */
        break;
    }
}

int ble_mini_host_init(void) {
    /* P2 item 4 + docs/BLUETOOTH.md §GATT peripheral: boot restores the
     * latest committed bond snapshot before advertising (Cordio parity).
     * Unlike the Cordio path — ap510_ble_init() aborts on a store failure —
     * a broken journal here only logs a diagnostic: BLE must still come up
     * (the peer simply re-pairs, and the next successful pairing persist
     * retries the journal). */
    const ap510_bond_store_status_t bond_status = ap510_bond_store_init();
    if (bond_status != AP510_BOND_STORE_OK) {
        printf("[ERROR] bond store init failed (status=%d); continuing without "
               "restored bonds\r\n",
               (int)bond_status);
    }

    /* Arm the recovery detector before the stack can raise its first event —
     * mini_ble_init() calls back into ble_mini_host_evt_cb(). */
    ap510_ble_recovery_init(&s_recovery, xTaskGetTickCount());

    mini_ble_err_t ret = mini_ble_init(BLE_MINI_HOST_NAME, ble_mini_host_evt_cb);
    if (ret != MINI_BLE_OK)
        return -1;

    radio_mini_set_tx_power(BLE_MINI_HOST_TX_POWER_DBM);

    ret = mini_ble_adv_start(BLE_MINI_HOST_ADV_INTERVAL_MS);
    if (ret != MINI_BLE_OK)
        return -2;

    return 0;
}

/* display_service.c calls this under AP510_ENABLE_KDP && AP510_ENABLE_BLE to
 * pace KDP resource ops on the BLE link state; miniBLE host equivalent. */
uint32_t ap510_ble_connection_count(void) {
    return mini_ble_connection_count();
}

/* Recovery counters — the miniBLE definitions of the ap510_ble_* API declared
 * in ble_host.h. app_runtime.c's frame heartbeat reads these directly
 * now; it used to report hardcoded zeros for the miniBLE image because only
 * the Cordio host defined them. */
uint32_t ap510_ble_conn_drops(void) {
    return s_recovery.conn_drops;
}

uint32_t ap510_ble_controller_resets(void) {
    return s_recovery.controller_resets;
}

uint32_t ap510_ble_conn_drop_streak(void) {
    return s_recovery.conn_drop_streak;
}

uint32_t ap510_ble_conn_stale_resets(void) {
    return s_recovery.conn_stale_resets;
}

uint32_t ap510_ble_hci_wedges(void) {
    return s_recovery.hci_wedges;
}

/* P1 KDP drain: called by ble_task after mini_ble_poll() every iteration.
 * Drains up to BLE_MINI_KDP_MAX_CHUNKS_PER_PASS kdp_stream chunks as KDP
 * chunk notifications; see src/ble_mini_kdp.h for the back-pressure rules. */
/* [BLE-HEALTH] heartbeat cadence (ms). One line per tick, cheap enough for
 * the RTT (matches the frame line cadence); carries the counters the host
 * tools (ble_radio_health.py) read from g_mini_ble_health as well, so a
 * plain rtt_log session surfaces the same state. */
#define BLE_MINI_HOST_HEALTH_PERIOD_MS 2000U

void ble_mini_host_poll(void) {
    ap510_ble_poll_cm4_probe();
    (void)ble_mini_kdp_drain(mini_ble_kdp_chunk_handle());

    uint32_t now = xTaskGetTickCount();

    /* Deadline-driven watchdogs (advertising-verify, connection-stale,
     * HCI-alive). The event-driven detectors run from the event callback. */
    {
        const ap510_ble_recovery_action_t action = ap510_ble_recovery_tick(&s_recovery, now);
        if (action != AP510_BLE_RECOVERY_NONE) {
            ble_mini_host_publish_health();
            ble_mini_host_apply_recovery(action, now);
        }
    }

    /* Heartbeat: host-side view of adv/conn plus the HCI error counters.
     * conn= uses the host connection count (mini_ble_connection_count),
     * not opens-drops, so transient teardown delta is not misreported. */
    static uint32_t s_last_health;
    if (now - s_last_health >= BLE_MINI_HOST_HEALTH_PERIOD_MS) {
        s_last_health = now;
        /* Keep the exported struct current even in a quiet period, so a probe
         * reading g_mini_ble_health never sees stale recovery counters. */
        ble_mini_host_publish_health();
        printf("[BLE-HEALTH] adv=%lu conn=%u evt=%lu cmpl=%lu err=%lu dropped=%lu "
               "ltk=%lu opens=%lu drops=%lu cdrop=%lu streak=%lu reset=%lu stale=%lu "
               "wedge=%lu\r\n",
               (unsigned long)g_mini_ble_health.adv_belief, (unsigned)mini_ble_connection_count(),
               (unsigned long)g_mini_ble_health.hci_events,
               (unsigned long)g_mini_ble_health.hci_cmd_compl,
               (unsigned long)g_mini_ble_health.hci_cmd_status_err,
               (unsigned long)g_mini_ble_health.hci_evt_dropped,
               (unsigned long)g_mini_ble_health.hci_ltk_req,
               (unsigned long)g_mini_ble_health.conn_opens,
               (unsigned long)g_mini_ble_health.conn_drops,
               (unsigned long)g_mini_ble_health.unusable_conn_drops,
               (unsigned long)g_mini_ble_health.conn_drop_streak,
               (unsigned long)g_mini_ble_health.controller_resets,
               (unsigned long)g_mini_ble_health.conn_stale_resets,
               (unsigned long)g_mini_ble_health.hci_wedges);
    }
}

/*
 * The KDP drain module (src/ble_mini_kdp.c) is a separate translation unit
 * added to the app source list (CMakeLists.txt miniBLE branch) — see its
 * header ble_mini_kdp.h for the drain API.
 */
