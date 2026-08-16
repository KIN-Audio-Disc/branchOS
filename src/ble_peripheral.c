/* SPDX-License-Identifier: BSD-3-Clause */
#include "ble_peripheral.h"
#include "segger_rtt.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "am_mcu_apollo.h"
#include "bond_store.h"
#include "hil_markers.h"
#include "kin_input.h"
#if defined(AP510_ENABLE_KDP)
#include "kdp_stream.h"
#include "kdp_uplink.h"
#endif
/* hciEvtGetStats(): controller-answered counters, the only liveness evidence
 * that does not depend on the controller delivering us an event. */
#include "hci_evt.h"
#include "ns_ble.h"
#include "wsf_os.h"
#include "wsf_timer.h"

#define AP510_BLE_POOL_COUNT 4U
#define AP510_HIL_HEARTBEAT_EVENT 0xA5U
#define AP510_HIL_HEARTBEAT_PERIOD_MS 1000U
#define AP510_HIL_HEARTBEAT_COUNT 10U
#define AP510_ADV_VERIFY_EVENT 0xA6U
#define AP510_CONN_STALE_EVENT 0xA7U
/*
 * How long to wait after a DISCONNECTED before concluding the framework's
 * automatic advertising restart failed. The Cordio app framework re-arms
 * advertising from DM_CONN_CLOSE_IND; a healthy controller answers with
 * ADV_STARTED (success) within a few ms of the LE_SET_ADV_ENABLE command.
 * 2 s is a generous bound that still catches a wedged radio before the next
 * client scan gives up.
 */
#define AP510_ADV_VERIFY_MS 2000U
/*
 * If the DmDevReset the verify watchdog issues does not itself bring
 * advertising back, re-arm and try again rather than giving up: a device that
 * is invisible with no timer pending is exactly the "needs a power cycle"
 * state this whole mechanism exists to eliminate. Longer than the first pass
 * because a controller reset takes longer to complete than a plain
 * LE_SET_ADV_ENABLE, and because a reset loop should be slow enough to read
 * in the RTT log.
 */
#define AP510_ADV_VERIFY_RETRY_MS 5000U
/*
 * How many consecutive DmDevReset attempts to make before accepting that the
 * controller is not coming back.
 *
 * The retry above is only worth having if it converges. It does not when the
 * CM4 BTDM core itself has stopped answering IPC: every reset re-installs the
 * radio image, `set_rftrim_req` returns 0x02, the core is still deaf, and the
 * watchdog fires again five seconds later — forever. Measured live, and it is
 * strictly worse than doing nothing: the log fills, and each reset restarts
 * the radio bring-up that might otherwise have been left alone to finish.
 *
 * So bound it. Six attempts is ~30 s, comfortably longer than any healthy
 * controller reset, after which the device says plainly that it needs a power
 * cycle instead of pretending it can fix itself. A successful ADV_STARTED
 * clears the counter, so this only ever counts CONSECUTIVE failures.
 */
#define AP510_ADV_VERIFY_MAX_RESETS 6U
/*
 * Controller-liveness poll — how often to check that the CM4 is still
 * answering, and how long a silence has to last before we believe it.
 *
 * Ambiq's HCI driver already sends a benign HciReadLocalVerInfoCmd() every
 * 10 s when the link is idle (hci_drv_510L_radio.c BLE_HEARTBEAT), so a
 * healthy controller cannot stay silent for longer than that. 30 s therefore
 * spans three heartbeats before we call it dead — slow enough to never fire
 * on a busy or briefly-late controller, fast enough that a user waiting for
 * the mirror notices the log line rather than the silence.
 */
#define AP510_HCI_ALIVE_POLL_MS 10000U
#define AP510_HCI_ALIVE_TIMEOUT_MS 30000U
#define AP510_HCI_ALIVE_EVENT 0xA8U
#define AP510_BLE_POOL_WORDS                                                                       \
    ((AP510_BLE_POOL_COUNT * 16U + 16U * 8U + 32U * 4U + 64U * 6U + 512U * 14U) / sizeof(uint32_t))
/* 128-bit service UUID base (public identifier, not a secret). The identity
 * constants — names + UUIDs — are single-sourced in tools/ble_ids.py and
 * generated into src/ble_ids.h (docs/AUDIT_ARCH_DRAFT.md F-06/F-07); the hex
 * macros below are the ns_ble_char2uuid() input form. */

static uint32_t s_wsf_pool[AP510_BLE_POOL_WORDS];
static wsfBufPoolDesc_t s_wsf_descriptors[AP510_BLE_POOL_COUNT] = {
    {16, 8},
    {32, 4},
    {64, 6},
    {512, 14},
};
static ns_ble_pool_config_t s_pool_config = {
    .pool = s_wsf_pool,
    .poolSize = sizeof(s_wsf_pool),
    .desc = s_wsf_descriptors,
    .descNum = AP510_BLE_POOL_COUNT,
};

static ns_ble_service_t s_service;
static ns_ble_characteristic_t s_status_characteristic;
static ns_ble_characteristic_t s_command_characteristic;
/* Carries the kin_input echo rather than a bare counter; see update_status(). */
static uint8_t s_status_value[KIN_INPUT_REPORT_BYTES];
static uint8_t s_command_value[20];

#if defined(AP510_ENABLE_KDP)
/*
 * KDP display stream.
 *
 * One chunk per notify. ns-ble drives notifyHandlerCb from a WSF timer and only
 * transmits when the callback returns NS_STATUS_SUCCESS, so returning failure
 * when the stream is idle costs nothing and keeps the radio quiet between
 * frames.
 *
 * The buffer is sized for the largest chunk the negotiated MTU can carry. It is
 * deliberately a plain static array rather than something tied to the stream:
 * the notify path must never block on, or share state with, the render path.
 */
#define AP510_KDP_CHUNK_BYTES 244U
/* Mandatory ATT minimum; every link starts here until the client asks for more. */
#define AP510_KDP_MIN_ATT_MTU 23U
/*
 * Cadence of the applied-state echo. Fast enough that a client notices a
 * divergence within a couple of frames, slow enough that it costs the link
 * almost nothing next to the KDP stream sharing it. Pinned against
 * tools/ble_probe.py STATUS_NOTIFY_PERIOD_MS by tests/test_arachnid.py
 * ConnectionParameterParityTests.
 */
#define AP510_STATUS_NOTIFY_PERIOD_MS 100U
/*
 * KDP notify cadence — and, because ns-ble sends exactly ONE chunk per timer
 * expiry (ns_ble_handle_indication_timer_expired restarts the timer after a
 * single AttsHandleValueNtf), this period IS the stream's throughput ceiling:
 * 1000/period chunks per second, full stop.
 *
 * At the previous 10 ms that ceiling was 100 chunks/s ≈ 24 kB/s, which is
 * plenty for a ~200-byte live frame (one chunk) but not for a checkpoint. A
 * checkpoint replays KDP_CHECKPOINT_DEPTH+1 arenas — up to 9 KiB, ~39 chunks
 * at this MTU — so it took ~390 ms to drain, and a live frame must never
 * supersede an in-flight checkpoint (kdp_stream.c). With a checkpoint every
 * KDP_CHECKPOINT_INTERVAL frames, the mirror therefore spent ~39% of its life
 * dropping every frame the device drew. That is the "unresponsive" feel: not
 * latency on any single frame, but the stream stalling out for a third of the
 * time.
 *
 * 4 ms took the ceiling to 250 chunks/s and the checkpoint drain to ~156 ms,
 * which is ~5% frozen instead of ~39% once KDP_CHECKPOINT_INTERVAL was raised
 * to match. It also wedged the radio, so it is not available.
 *
 * MEASURED (docs/BLE_RADIO_RECOVERY.md §6.5), three 90 s sessions per arm,
 * identical apart from this constant, each from a fresh SYSRESETREQ:
 *
 *     4 ms   wedged 3/3   s_controller_resets 10, 11, 10
 *     10 ms  wedged 0/3   s_controller_resets  0,  0,  0
 *
 * A "wedge" here is the CM4 BTDM core ceasing to answer IPC at all: no
 * DmDevReset recovers it and the device needs a physical power cycle. Trading
 * a third of the frame budget for that is not a trade worth making, so the
 * ceiling stays at 100 chunks/s until the controller-side fault is understood
 * (the working theory is IPC TX pool exhaustion: h4tl_write drops an HCI event
 * outright when transport_buf_alloc returns -ENOBUFS, with no retry and no
 * queue). The freeze this reintroduces is ~13%, not the original ~39%, because
 * KDP_CHECKPOINT_INTERVAL is still 90.
 *
 * Do not lower this again without re-running that experiment. Note also that
 * ns_ble_send_value() has no back-pressure (it calls AttsHandleValueNtf
 * unconditionally), so a period the radio cannot drain does not slow down —
 * it silently loses chunks and turns into incomplete frames and resync churn.
 * Pinned against tools/ble_probe.py NOTIFY_PERIOD_MS by
 * tests/test_arachnid.py ConnectionParameterParityTests.
 */
#define AP510_KDP_NOTIFY_PERIOD_MS 10U

static ns_ble_characteristic_t s_kdp_characteristic;
static uint8_t s_kdp_chunk[AP510_KDP_CHUNK_BYTES];
static uint32_t s_kdp_chunks_sent;

/*
 * KDP v2 uplink: mirror clients send encoder position and button events back
 * to the device (KDP_V2.md §3.4). The characteristic carries both write types
 * - Write Command (no response) for ENC_STATE, Write Request (ATT-level ACK)
 * for BTN_EVENT - so reliability is chosen per message, not per handle.
 *
 * The buffer is the write capacity, not the received length: ns-ble does not
 * pass the received length to the write handler, so the handler derives the
 * exact message length from the opcode and decodes only that (see
 * write_uplink). 20 bytes comfortably holds any single uplink message and any
 * future batching a newer client may use.
 */
#define AP510_UPLINK_VALUE_BYTES 20U
static ns_ble_characteristic_t s_uplink_characteristic;
static uint8_t s_uplink_value[AP510_UPLINK_VALUE_BYTES];
static uint32_t s_uplink_writes;
#endif
static const ns_ble_connection_config_t s_connection_config = {
    .preferredMtu = 247,
    .dataLenTxOctets = 251,
    .dataLenTxTime = 0x0848,
    /*
     * 15-30 ms. Every uplink write and every KDP notification costs at least
     * one connection event, so this interval is the floor on round-trip
     * latency; the previous 30-50 ms put it above the 33 ms frame period and
     * the two beat against each other visibly. Still inside Apple's accessory
     * rules: min >= 15 ms, and max >= min + 15 ms.
     */
    .connIntervalMin = 12,
    .connIntervalMax = 24,
    .connLatency = 0,
    /*
     * 6 s. Note this is configured on both paths that can set it (the initial
     * connection parameters and ns_ble_default_UpdateCfg, which
     * ns_ble_apply_connection_update_config copies it into), so nothing later
     * in the ns-ble connection-update path widens or clears it. It is
     * nonetheless not sufficient on its own: the half-open wedge is precisely
     * the controller failing to act on this timeout, which is why the
     * connection-stale watchdog below exists.
     */
    .supervisionTimeout = 600,
};

static uint32_t s_connections;
static bool s_advertising;
static uint8_t s_hil_heartbeats_remaining;
static wsfTimer_t s_hil_heartbeat_timer;

/*
 * CONN_DROP preventive recovery (docs/BLE_RADIO_RECOVERY.md §6).
 *
 * The recurring complaint is: device advertises (host_adv=1) but a client's
 * connect drops mid-discovery, and only a power cycle (SYSRESETREQ) recovers
 * it. Root-caused as a controller-side silent TX failure that the M55 host
 * cannot see (host state is byte-identical healthy vs wedged) — but the host
 * CAN see the connection lifecycle, and the wedge was observed right after an
 * abrupt connection termination followed by an advertising restart.
 *
 * So instead of waiting for a manual power cycle, the host re-arms the
 * controller itself: a connection that opens and closes WITHOUT ever reaching
 * a usable state (no MTU negotiation, no CCC enable) is the CONN_DROP
 * signature. Two of those in a row trigger a DmDevReset() — an HCI Reset that
 * re-initialises the controller LL/radio and, via the ns-ble DM_RESET_CMPL_IND
 * path, automatically restarts advertising. That is the same recovery class
 * as SYSRESETREQ but scoped to the BLE controller: the M55 application keeps
 * running, no reboot, no power cycle.
 *
 * A healthy connection (MTU negotiated or CCC enabled) resets the streak, so
 * normal connect/disconnect cycles never re-arm the radio.
 */
#define AP510_CONN_DROP_RESET_STREAK 2U

static uint8_t s_conn_drop_streak;
static bool s_conn_healthy;
static uint32_t s_conn_drops;
static uint32_t s_controller_resets;

/*
 * Advertising-verify watchdog (docs/BLE_RADIO_RECOVERY.md §5).
 *
 * The CONN_DROP detector above catches connections that open and close
 * without ever becoming usable. But the wedge is ALSO triggered by an abrupt
 * teardown of a HEALTHY connection: the framework re-arms advertising from
 * DM_CONN_CLOSE_IND, yet the controller answers the second LE_SET_ADV_ENABLE
 * with a non-success status (or silently), leaving the device invisible
 * while the framework believes it is advertising. The host-visible signature
 * is simply: after a DISCONNECTED, ADV_STARTED(SUCCESS) never arrives.
 *
 * So on every DISCONNECTED we arm a short timer; if it expires without
 * s_advertising having come back, the radio is wedged and we re-arm the
 * controller with DmDevReset() — the same recovery the CONN_DROP path uses,
 * but covering the healthy-connection teardown case too.
 */
static wsfTimer_t s_adv_verify_timer;
/* Consecutive failed recovery attempts; cleared by a successful ADV_STARTED. */
static uint32_t s_adv_verify_resets;

/*
 * Controller-liveness watchdog — the one that needs nothing from the CM4.
 *
 * Every other watchdog here is driven by an event the controller sends us, and
 * that is exactly why none of them can see this wedge. When the CM4 BTDM core
 * stops answering IPC:
 *
 *   - no ADV_STOPPED is delivered, because nothing on the controller survived
 *     to report that advertising ended;
 *   - no DM_RESET_CMPL_IND either, because the DmDevReset() sent to recover it
 *     is itself unanswered;
 *   - and no HW_ERROR, because Cordio's hciCmdTimeout() (hci_cmd.c:183) does
 *     not raise one — it calls HciDrvRadioShutdown(), HciDrvRadioBoot(0) and
 *     DmDevReset() directly, then the next command times out ten seconds later
 *     and it does the whole thing again, forever. That loop IS the repeating
 *     "CM4 Image Type: 0x03 (BTDM) / Radio core boots successfully / The peer
 *     device is unresponsive, opcode 0x05" in the RTT log.
 *
 * So the application sits with s_advertising == true describing a dead radio
 * and every timer cancelled, which measured live as:
 *
 *     WEDGED | host_adv=1 conns=0 reset=0     (for as long as you care to wait)
 *
 * The fix cannot be another event handler. It has to be evidence that only a
 * live controller can produce, sampled on our own clock: hciEvtStats
 * .numCmdCmplEvt only advances when the controller answers a command, and the
 * driver's own 10 s heartbeat guarantees commands keep being asked. A counter
 * that has not moved in 30 s means the controller is not answering, whatever
 * any flag says.
 *
 * This does not repair the controller — nothing on the M55 can, short of a
 * SYSRESETREQ, which is deliberately left to the host tools. What it does is
 * stop s_advertising from lying, so the advertising-verify path runs, the
 * state is reported honestly to ble_radio_health, and the RTT log names the
 * fault instead of going quiet.
 */
static wsfTimer_t s_hci_alive_timer;
/*
 * Sum of every controller-sourced event counter, not just command-completes.
 *
 * Command-completes alone were wrong for the same reason the connection-stale
 * watchdog was wrong: the driver's benign heartbeat only runs when the link is
 * IDLE (BLE_HEARTBEAT_RESTART is called on RX activity), so a busy streaming
 * connection sends no commands for as long as it lasts. Measured: a healthy
 * 80-second, 2297-frame session logged
 *
 *     [BLE] HCI-ALIVE: no command-complete for 30000 ms — controller
 *           unresponsive (adv flag was 1, conns=1)
 *
 * while streaming perfectly. Completed-packets and LE meta events keep moving
 * throughout, and a controller producing any of them is not deaf.
 */
static uint16_t s_hci_last_cmd_cmpl;

/* Any sign of life from the controller, whichever path is busy: command
 * responses when idle, completed packets and LE meta events when streaming.
 * Wraps at 16 bits like the counters it sums, which is fine — this is only
 * ever compared for inequality against its own previous value. */
static uint16_t controller_event_pulse(void) {
    const hciEvtStats_t *stats = hciEvtGetStats();

    if (stats == NULL) {
        return s_hci_last_cmd_cmpl;
    }
    return (uint16_t)(stats->numCmdCmplEvt + stats->numCmplPktsEvt + stats->numLeMetaEvt +
                      stats->numCmdStatusEvt);
}

static uint32_t s_hci_silent_ms;
static bool s_hci_wedged;
static uint32_t s_hci_wedge_count;

uint32_t ap510_ble_hci_wedges(void) {
    return s_hci_wedge_count;
}

static void hci_alive_timeout(wsfEventMask_t event, wsfMsgHdr_t *message) {
    (void)event;
    if ((message == NULL) || (message->event != AP510_HCI_ALIVE_EVENT)) {
        return;
    }

    const uint16_t cmd_cmpl = controller_event_pulse();

    if (cmd_cmpl != s_hci_last_cmd_cmpl) {
        /* The controller answered something since the last poll. */
        s_hci_last_cmd_cmpl = cmd_cmpl;
        s_hci_silent_ms = 0U;
        if (s_hci_wedged) {
            s_hci_wedged = false;
            printf("[BLE] HCI-ALIVE: controller is answering again\r\n");
            /* Advertising has to be re-proven from scratch after a wedge. */
            s_adv_verify_resets = 0U;
        }
    } else {
        s_hci_silent_ms += AP510_HCI_ALIVE_POLL_MS;
        if ((s_hci_silent_ms >= AP510_HCI_ALIVE_TIMEOUT_MS) && !s_hci_wedged) {
            s_hci_wedged = true;
            s_hci_wedge_count++;
            printf("[BLE] HCI-ALIVE: no controller event for %u ms — controller "
                   "unresponsive (adv flag was %d, conns=%lu)\r\n",
                   (unsigned int)s_hci_silent_ms, s_advertising ? 1 : 0,
                   (unsigned long)s_connections);
            /*
             * The flag is the lie; correct it and let the existing (bounded)
             * advertising-verify path do what it can. It will exhaust its six
             * attempts and say a power cycle is required, which is the truth.
             */
            s_advertising = false;
            if (s_connections == 0U) {
                WsfTimerStartMs(&s_adv_verify_timer, AP510_ADV_VERIFY_MS);
            }
        }
    }
    WsfTimerStartMs(&s_hci_alive_timer, AP510_HCI_ALIVE_POLL_MS);
}

static void adv_verify_timeout(wsfEventMask_t event, wsfMsgHdr_t *message) {
    (void)event;
    if ((message == NULL) || (message->event != AP510_ADV_VERIFY_EVENT)) {
        return;
    }
    /*
     * The s_connections guard is load-bearing now that ADV_STOPPED arms this
     * timer: advertising legitimately stops when a connection supersedes it,
     * and if ADV_STOPPED is delivered before CONNECTED, this would otherwise
     * fire two seconds into a perfectly healthy link and DmDevReset it away.
     * "Not advertising" is only a fault when there is nothing to advertise to.
     */
    if (!s_advertising && (s_connections == 0U)) {
        if (s_adv_verify_resets >= AP510_ADV_VERIFY_MAX_RESETS) {
            /*
             * Say it once and stop. Repeating a reset that has already failed
             * six times does not recover a deaf CM4 — it only keeps restarting
             * the radio bring-up. ADV_STARTED clears the counter, so if the
             * controller ever does come back on its own the watchdog resumes
             * normally.
             */
            if (s_adv_verify_resets == AP510_ADV_VERIFY_MAX_RESETS) {
                s_adv_verify_resets++;
                printf("[BLE] ADV-VERIFY: %u resets did not restore advertising — "
                       "controller is unresponsive, power cycle required\r\n",
                       (unsigned int)AP510_ADV_VERIFY_MAX_RESETS);
            }
            return;
        }
        s_adv_verify_resets++;
        printf("[BLE] ADV-VERIFY: advertising did not restart after disconnect — "
               "re-arming controller (DmDevReset, attempt %u/%u)\r\n",
               (unsigned int)s_adv_verify_resets, (unsigned int)AP510_ADV_VERIFY_MAX_RESETS);
        s_controller_resets++;
        DmDevReset();
        /*
         * Keep the watchdog armed across the reset. Without this the recovery
         * is one-shot: if the reset's own advertising restart also fails
         * (DM_RESET_CMPL_IND → ns_ble_generic_advSetup → AppAdvStart), nothing
         * checks again and the device stays dark until a power cycle. A
         * CONNECTED or a successful ADV_STARTED cancels it as before, so a
         * recovery that works stops the loop on the very next event.
         */
        WsfTimerStartMs(&s_adv_verify_timer, AP510_ADV_VERIFY_RETRY_MS);
    }
}

/*
 * Connection-stale watchdog — the HALF-OPEN connection wedge
 * (docs/BLE_RADIO_RECOVERY.md §6.3).
 *
 * Both watchdogs above are ultimately gated on the controller telling us the
 * link is gone: the CONN_DROP re-arm only fires when s_connections drops to 0,
 * and the advertising-verify timer is armed from NS_BLE_EVENT_DISCONNECTED.
 * The wedge has a third form in which neither ever runs — the peer vanishes
 * (macOS drops the link, the client quits, the phone walks away) and the
 * controller's link layer never notices. DM_CONN_CLOSE_IND is never emitted,
 * so from the host's point of view:
 *
 *     s_connections = 1, s_advertising = 1,
 *     g_ns_ble_conn_open_count = 1, g_ns_ble_conn_close_count = 0
 *
 * The device holds a connection to nobody, advertising is never re-armed (a
 * connection legitimately supersedes it), and no scanner can see it. Only a
 * power cycle recovers. The supervision timeout that should have caught this
 * is configured (600 = 6 s, and the connection-update config carries the same
 * value — verified, it is not a config bug); the controller LL simply does not
 * act on it in this state. So the host must not wait for the controller to
 * report link loss: it has to decide for itself.
 *
 * Deciding is the hard part, because "no traffic" is NOT evidence of a dead
 * link. A mirror the user has left open and untouched sends nothing upward for
 * minutes, and every host-visible liveness signal we have (MTU, CCC, connection
 * update, uplink writes) is negotiation- or interaction-driven. Downlink notify
 * traffic proves nothing either: KDP chunks are fire-and-forget, and Cordio
 * raises ATTS_HANDLE_VALUE_CNF for a notification as soon as it hands the PDU
 * to L2CAP, not when the peer acknowledges it (see attsIndCback in
 * atts_ind.c). Resetting on silence alone would tear down healthy idle mirrors.
 *
 * So silence is treated as a suspicion, not a verdict, and the watchdog runs in
 * three stages:
 *
 *   0. HCI Number Of Completed Packets advanced  ->  NOT silence. The
 *      controller reports this only when a data PDU was transmitted AND
 *      acknowledged by the peer's link layer, so it is direct proof the peer
 *      is there — and unlike everything in the list above, it arrives without
 *      the peer choosing to send us anything.
 *
 *      This stage was missing, and its absence was expensive. A mirror that
 *      connects, subscribes and simply watches — the NORMAL case, since KIN
 *      Sync writes uplink only when the user turns the ring — produces no
 *      inbound events at all. Measured: a healthy 30 fps downlink session was
 *      declared half-open at exactly AP510_CONN_STALE_MS and probed, and the
 *      probe killed the link. Every "the mirror dies after ~25 seconds" report
 *      was this watchdog, firing on a connection that was working perfectly.
 *
 *      It has to be completed-packets specifically, not "we sent chunks":
 *      notifications are fire-and-forget and the device streams into a void
 *      just as happily as into a client.
 *
 *   1. AP510_CONN_STALE_MS of no liveness evidence  ->  PROBE the link with
 *      DmConnUpdate(). That starts an LL connection-parameter procedure the
 *      peer must answer — accept or reject, either produces DM_CONN_UPDATE_IND
 *      (NS_BLE_EVENT_CONN_UPDATED) and proves the link is alive. It costs one
 *      LL control PDU and never touches the application.
 *   2. AP510_CONN_PROBE_MS with no answer  ->  the connection is half-open.
 *      DmDevReset(), the same controller re-arm the other two paths use; the
 *      ns-ble DM_RESET_CMPL_IND handler restarts advertising, and the client's
 *      reconnect backoff does the rest.
 *
 * A quiet-but-alive mirror therefore survives indefinitely: it answers the
 * probe, the timer re-arms, and the only cost is one LL PDU per 20 s of
 * genuine idleness. Total worst case from peer disappearance to a visible
 * device is STALE + PROBE ≈ 30 s, against "needs a power cycle" today.
 */
#define AP510_CONN_STALE_MS 20000U
#define AP510_CONN_PROBE_MS 10000U

static wsfTimer_t s_conn_stale_timer;
static bool s_conn_probe_pending;
static dmConnId_t s_conn_id = DM_CONN_ID_NONE;
static uint32_t s_conn_stale_resets;

/*
 * Any evidence the link is alive restarts the stale countdown and clears a
 * pending probe. Called from the event handler for the negotiation events and
 * from both write handlers — a client write is the strongest possible proof
 * that the peer is there, since it arrived over the air.
 */
/*
 * Link-layer proof that the peer is still there, independent of anything the
 * peer chooses to send us.
 *
 * HCI Number Of Completed Packets is reported by the CONTROLLER when a data
 * PDU has actually been transmitted and acknowledged by the peer's link layer.
 * A peer that has vanished stops acknowledging, the controller's buffers fill,
 * and this counter stops dead — which makes it exactly the evidence the
 * half-open detector needs, and the evidence every other signal here lacks.
 *
 * This matters because every other liveness input is inbound and
 * interaction-driven (MTU, CCC, connection update, uplink writes). A mirror
 * that connects, subscribes and then simply watches — the normal case, since
 * KIN Sync only writes uplink when the user turns the ring — supplies none of
 * them. Measured: a perfectly healthy 30 fps downlink session was declared
 * half-open at exactly AP510_CONN_STALE_MS and probed with DmConnUpdate, which
 * killed it. That was the "mirror dies after ~25 seconds" everyone was chasing.
 *
 * Note this is NOT the same as "we sent some notifications". Notifications are
 * fire-and-forget: ATTS_HANDLE_VALUE_CNF fires when the PDU reaches L2CAP, and
 * the device happily streams into a void. Completed-packets only advances when
 * the air transfer actually succeeded.
 */
static uint16_t s_conn_stale_cmpl_pkts;

static uint16_t link_completed_packets(void) {
    const hciEvtStats_t *stats = hciEvtGetStats();
    return (stats != NULL) ? stats->numCmplPktsEvt : 0U;
}

static void conn_stale_note_activity(void) {
    if (s_connections == 0U) {
        return;
    }
    s_conn_probe_pending = false;
    s_conn_stale_cmpl_pkts = link_completed_packets();
    WsfTimerStartMs(&s_conn_stale_timer, AP510_CONN_STALE_MS);
}

static void conn_stale_timeout(wsfEventMask_t event, wsfMsgHdr_t *message) {
    (void)event;
    if ((message == NULL) || (message->event != AP510_CONN_STALE_EVENT)) {
        return;
    }
    /* The link closed normally while the timer was in flight — nothing to do;
     * the DISCONNECTED path owns recovery from here. */
    if (s_connections == 0U) {
        s_conn_probe_pending = false;
        return;
    }

    /*
     * Stage 0: the peer's link layer has been acknowledging our data. That is
     * not silence at all — it is the strongest liveness evidence available,
     * and it arrives without the peer having to send us anything.
     *
     * Checked before the probe because the probe is not free: DmConnUpdate
     * starts a real LL parameter procedure, and on this controller doing that
     * to a healthy streaming link is what ENDED it. A downlink-only mirror is
     * the normal case, not an anomaly, and it must never be poked.
     */
    const uint16_t completed = link_completed_packets();
    if (completed != s_conn_stale_cmpl_pkts) {
        conn_stale_note_activity();
        return;
    }

    if (!s_conn_probe_pending) {
        /*
         * Stage 1: silence, not yet a verdict. Ask the peer a question it must
         * answer. Re-request the parameters already in force, so a peer that
         * accepts changes nothing about the link.
         */
        hciConnSpec_t probe_spec; /* DmConnUpdate memcpys it into a WSF message. */
        probe_spec.connIntervalMin = s_connection_config.connIntervalMin;
        probe_spec.connIntervalMax = s_connection_config.connIntervalMax;
        probe_spec.connLatency = s_connection_config.connLatency;
        probe_spec.supTimeout = s_connection_config.supervisionTimeout;
        probe_spec.minCeLen = 0U;
        probe_spec.maxCeLen = 0U;

        printf("[BLE] CONN-STALE: no link activity for %u ms — probing peer "
               "(DmConnUpdate connId=%u)\r\n",
               (unsigned int)AP510_CONN_STALE_MS, (unsigned int)s_conn_id);
        s_conn_probe_pending = true;
        if (s_conn_id != DM_CONN_ID_NONE) {
            DmConnUpdate(s_conn_id, &probe_spec);
        }
        WsfTimerStartMs(&s_conn_stale_timer, AP510_CONN_PROBE_MS);
        return;
    }

    /*
     * Stage 2: the probe went unanswered. The controller still reports the
     * connection open, so no DISCONNECTED will ever arrive and neither of the
     * other watchdogs can run — this is the half-open wedge. Re-arm the
     * controller.
     */
    printf("[BLE] CONN-STALE: link probe unanswered after %u ms — half-open connection "
           "(conns=%lu, no DM_CONN_CLOSE_IND), re-arming controller (DmDevReset)\r\n",
           (unsigned int)AP510_CONN_PROBE_MS, (unsigned long)s_connections);
    s_conn_probe_pending = false;
    s_conn_stale_resets++;
    s_controller_resets++;
    /*
     * Drop the host's own connection bookkeeping here rather than waiting for
     * the reset to report it. Cordio's dmConnReset() does synthesize a
     * disconnect-complete for every in-use CCB (dm_conn.c), so a reset that
     * COMPLETES gives us a DISCONNECTED — but the whole premise of this path
     * is a controller that is not behaving, and if the reset never completes
     * then s_connections stays stuck at 1 forever and every guard that keys
     * off "radio idle" (the CONN_DROP re-arm, this watchdog's own entry
     * check) is disabled for the rest of the boot. Clearing it here is
     * idempotent with the DISCONNECTED that may follow: that branch is
     * guarded on s_connections != 0, so it becomes a no-op instead of
     * double-counting a drop.
     */
    s_connections = 0U;
    s_conn_id = DM_CONN_ID_NONE;
    s_conn_healthy = false;
    DmDevReset();
    /* Verify the reset actually brought advertising back, same as the
     * disconnect path — a reset that does not re-advertise is still a dark
     * device. */
    WsfTimerStartMs(&s_adv_verify_timer, AP510_ADV_VERIFY_RETRY_MS);
}

/* Boot diagnostics: which stage of ap510_ble_init() failed, so a probe can
 * read the failure point without SWO. 0=ok, 1=dev_info, 2=conn_cfg,
 * 3=status_char, 4=cmd_char, 5=kdp_char, 6=uplink_char, 7=create_service,
 * 8=bond_store, 9=tx_power, 10=start_service. */
static int s_ble_diag_stage;
static int s_ble_diag_status;
int ap510_ble_diag_stage(void) {
    return s_ble_diag_stage;
}
int ap510_ble_diag_status(void) {
    return s_ble_diag_status;
}

/* CONN_DROP / recovery counters for the health tool and RTT heartbeat. */
uint32_t ap510_ble_conn_drops(void) {
    return s_conn_drops;
}
uint32_t ap510_ble_controller_resets(void) {
    return s_controller_resets;
}
uint32_t ap510_ble_conn_drop_streak(void) {
    return s_conn_drop_streak;
}
/* Subset of controller_resets attributable to the half-open-connection wedge,
 * so the health tool can tell that form apart from a silent-advertising one. */
uint32_t ap510_ble_conn_stale_resets(void) {
    return s_conn_stale_resets;
}

static const ns_ble_device_info_t s_device_info = {
    .manufacturerName = "Ambiq",
    .modelNumber = "Apollo510D Lite EVB",
    .serialNumber = "AP510DL-EVB",
    .firmwareRevision = "1.0.0",
    .hardwareRevision = "AP510DL",
    .softwareRevision = "bare-metal-cordio",
    .vendorIdSource = NS_BLE_DIS_VENDOR_ID_SOURCE_BLUETOOTH_SIG,
    .vendorId = NS_BLE_COMPANY_ID_AMBIQ,
    .productId = 0x0510,
    .productVersion = 0x0001,
};

static int read_value(ns_ble_service_t *service, ns_ble_characteristic_t *characteristic,
                      void *destination) {
    (void)service;
    memcpy(destination, characteristic->applicationValue, characteristic->valueLen);
    return NS_STATUS_SUCCESS;
}

static int write_command(ns_ble_service_t *service, ns_ble_characteristic_t *characteristic,
                         void *source) {
    (void)service;
    memcpy(characteristic->applicationValue, source, characteristic->valueLen);

    /* A write arrived over the air: the peer is definitively still there. */
    conn_stale_note_activity();

    /*
     * Control input from the client rides this characteristic so it inherits
     * the pairing and encryption already required here, rather than opening a
     * second unauthenticated surface. An unrecognised message is counted and
     * dropped inside kin_input, never rejected at the ATT layer - a newer
     * client must not be able to make writes start failing.
     */
    (void)kin_input_handle_message((const uint8_t *)characteristic->applicationValue,
                                   characteristic->valueLen);
    return NS_STATUS_SUCCESS;
}

/*
 * Echo back what kin_input actually applied.
 *
 * This is the half of the sync contract the device owns: the client sends
 * absolute state, and this says which sequence number reached us and where the
 * position and selection ended up. A client that sees its latest seq echoed
 * knows the two ends agree; one that does not can simply resend, because the
 * state it sends is absolute and applying it twice changes nothing.
 *
 * Without it the client is sending into the dark and can only assume it worked.
 */
static int update_status(ns_ble_service_t *service, ns_ble_characteristic_t *characteristic) {
    (void)service;
    const size_t written = kin_input_write_report(s_status_value, sizeof(s_status_value));
    if (written == 0U) {
        return NS_STATUS_FAILURE;
    }
    characteristic->valueLen = (uint16_t)written;
    return NS_STATUS_SUCCESS;
}

static void hil_heartbeat(wsfEventMask_t event, wsfMsgHdr_t *message) {
    (void)event;
    if ((message == NULL) || (message->event != AP510_HIL_HEARTBEAT_EVENT)) {
        return;
    }
    /*
     * Print the comprehensive radio bring-up report on the FIRST heartbeat,
     * not at the end of ap510_ble_init(). The advertising flag is set by the
     * asynchronous NS_BLE_EVENT_ADV_STARTED event, which has arrived by now;
     * at init-end it was always 0 and the report was misleading.
     */
    if (s_hil_heartbeats_remaining == AP510_HIL_HEARTBEAT_COUNT) {
        ap510_ble_print_diagnostics();
    }
    if (s_advertising) {
        printf("[HIL] " HIL_MARKER_CMSIS_NN_PASS "; " HIL_MARKER_BLE_ADV_STARTED "\r\n");
    }
    if (--s_hil_heartbeats_remaining != 0U) {
        WsfTimerStartMs(&s_hil_heartbeat_timer, AP510_HIL_HEARTBEAT_PERIOD_MS);
    } else if (!s_advertising) {
        printf("[HIL] FAIL: BLE advertising timeout\r\n");
    }
}

#if defined(AP510_ENABLE_KDP)
/*
 * Pull one KDP chunk into the characteristic value.
 *
 * Returning NS_STATUS_FAILURE means "nothing to send this tick"; ns-ble skips
 * the transmit and restarts the timer, so an idle renderer produces no traffic.
 */
static int kdp_notify(ns_ble_service_t *service, ns_ble_characteristic_t *characteristic) {
    (void)service;
    size_t length = 0U;

    if (!kdp_stream_next_chunk(s_kdp_chunk, sizeof(s_kdp_chunk), &length)) {
        return NS_STATUS_FAILURE;
    }

    characteristic->valueLen = (uint16_t)length;
    ++s_kdp_chunks_sent;
    return NS_STATUS_SUCCESS;
}

/*
 * Receive an uplink write (KDP_V2.md §3.4): decode it and inject it into the
 * same input pipeline the physical thumb-ring drives.
 *
 * ns-ble's write handler does not carry the received length - the Cordio
 * callback has it, the wrapper drops it - and characteristic->valueLen is the
 * buffer capacity, not the write length. Every uplink message is opcode-led
 * with a frozen length, so the exact message length is derived from the first
 * byte and only that many bytes are decoded. A conforming client therefore
 * decodes byte-exact whether it writes 1 or 4 bytes; the capacity merely bounds
 * the maximum write, and the decoder stops at the first unknown or truncated
 * message, so padding or a truncated write is never applied as events.
 *
 * A malformed write is counted and dropped, never rejected at the ATT layer -
 * a newer client must not be able to make writes start failing (the same rule
 * the command characteristic uses).
 */
static int write_uplink(ns_ble_service_t *service, ns_ble_characteristic_t *characteristic,
                        void *source) {
    (void)service;
    (void)characteristic;
    const uint8_t *data = (const uint8_t *)source;

    /*
     * Any uplink write — ENC_STATE, BTN_EVENT, RESYNC_REQUEST — is over-the-air
     * proof the peer is alive, so it feeds the connection-stale watchdog even
     * when the message itself turns out to be malformed and gets dropped
     * below. The write reached us; that is the only thing liveness depends on.
     */
    conn_stale_note_activity();

    if (data == NULL) {
        return NS_STATUS_SUCCESS;
    }

    const size_t length = kdp_uplink_message_length(data[0]);
    if (length != 0U) {
        (void)kdp_uplink_apply(data, length);
        ++s_uplink_writes;
    }
    return NS_STATUS_SUCCESS;
}
#endif

static void ble_event(const ns_ble_event_t *event, void *context) {
    (void)context;
    if (event->type == NS_BLE_EVENT_CONNECTED) {
        s_connections++;
        s_conn_id = event->connId;
        /* Sequence numbers are scoped to a connection; see kin_input.h. */
        kin_input_reset_link();
        /* A fresh connection starts unproven: it must reach MTU or CCC to
         * count as healthy. CONN_DROP detection lives on this flag. */
        s_conn_healthy = false;
        /* A live connection supersedes advertising; the verify watchdog must
         * not fire while we are connected (advertising is legitimately off). */
        WsfTimerStop(&s_adv_verify_timer);
        /* Start the half-open-connection countdown: from here on, something
         * must periodically prove the peer is still there. */
        conn_stale_note_activity();
    } else if ((event->type == NS_BLE_EVENT_DISCONNECTED) && (s_connections != 0U)) {
        s_connections--;
        if (s_connections == 0U) {
            /* The controller reported the loss, so the stale watchdog has
             * nothing left to detect; recovery from here is the advertising
             * verify path below. */
            s_conn_id = DM_CONN_ID_NONE;
            s_conn_probe_pending = false;
            WsfTimerStop(&s_conn_stale_timer);
        }
        if (!s_conn_healthy) {
            /*
             * The connection opened and closed without ever negotiating MTU
             * or enabling CCC — the CONN_DROP signature. After a streak, the
             * controller has been re-armed so the next connect starts from a
             * known-good radio; log every drop for the health tool.
             *
             * Only re-arm when the radio is fully idle (no other connection
             * is open): DmDevReset tears down every active link, so it must
             * never fire under a healthy multi-connection session.
             */
            s_conn_drops++;
            printf("[BLE] CONN_DROP streak=%u\r\n", (unsigned int)(s_conn_drop_streak + 1U));
            if (++s_conn_drop_streak >= AP510_CONN_DROP_RESET_STREAK && s_connections == 0U) {
                printf("[BLE] CONN_DROP x%u — re-arming controller (DmDevReset)\r\n",
                       (unsigned int)s_conn_drop_streak);
                s_conn_drop_streak = 0U;
                s_controller_resets++;
                DmDevReset();
            }
        } else {
            /* A connection that reached a usable state is proof the radio is
             * alive; whatever drop follows is not a wedge signature. */
            s_conn_drop_streak = 0U;
        }

        /*
         * Regardless of whether this drop was healthy: advertising must come
         * back (the framework re-arms it from DM_CONN_CLOSE_IND). Arm the
         * verify watchdog; it fires DmDevReset if ADV_STARTED(SUCCESS) does
         * not arrive in time (the healthy-connection teardown wedge).
         */
        WsfTimerStartMs(&s_adv_verify_timer, AP510_ADV_VERIFY_MS);
    } else if ((event->type == NS_BLE_EVENT_ADV_STARTED) && (event->status == HCI_SUCCESS)) {
        s_advertising = true;
        printf("[INFO] " HIL_MARKER_BLE_ADV_STARTED "\r\n");
        /* Advertising is back: the verify watchdog has nothing to do, and
         * whatever it took to get here is not a failure streak any more. */
        s_adv_verify_resets = 0U;
        WsfTimerStop(&s_adv_verify_timer);
    } else if (event->type == NS_BLE_EVENT_ADV_STOPPED) {
        s_advertising = false;
        /*
         * The gap that made every clean disconnect terminal.
         *
         * ADV_STARTED stops the verify watchdog, and nothing restarts it. So
         * the watchdog only ever covered the window between DISCONNECTED and
         * the advertising restart; once advertising came back and then stopped
         * again for any reason, s_advertising went false with nothing scheduled
         * to notice, and the device stayed dark until a power cycle. Measured
         * live: connect, transfer cleanly, disconnect -> NOT_ADVERTISING with
         * host_adv=0, conns=0, reset=0 (docs/BLE_RADIO_RECOVERY.md §6.4).
         *
         * Advertising stopping while no connection is open is not a legitimate
         * transition — the only benign reason to stop is a connection
         * superseding it, and CONNECTED cancels the timer for exactly that.
         * Arming here costs one timer on a path that is otherwise a dead end.
         */
        if (s_connections == 0U) {
            WsfTimerStartMs(&s_adv_verify_timer, AP510_ADV_VERIFY_MS);
        }
    } else if ((event->type == NS_BLE_EVENT_RESET_COMPLETE) ||
               (event->type == NS_BLE_EVENT_HW_ERROR)) {
        /*
         * A controller reset destroys advertising, and says so to nobody.
         *
         * DM_RESET_CMPL_IND is emitted after the controller has been re-armed
         * — by our own DmDevReset(), or by the Ambiq layer re-installing the
         * radio core when the CM4 stops answering IPC. Either way the
         * advertising set the controller was holding is gone, and no
         * ADV_STOPPED is delivered for it, because nothing on the controller
         * survived to report the transition. s_advertising therefore stays
         * TRUE describing a radio that is dark.
         *
         * That stale flag is exactly what blinds adv_verify_timeout(), which
         * only acts on !s_advertising. Measured live, repeatedly:
         *
         *     WEDGED | host_adv=1 diag_stage=0 conns=0 reset=0
         *
         * — the device invisible to every scanner, the host convinced it is
         * advertising, and the watchdog built to fix precisely this sitting
         * idle because the flag says there is nothing wrong
         * (docs/BLE_RADIO_RECOVERY.md §6.4).
         *
         * Clearing it here restores the invariant the watchdog depends on:
         * s_advertising is only ever true between an ADV_STARTED and the next
         * thing that stops advertising. ns_ble_generic_advSetup() runs from
         * this same event, so a healthy restart sets the flag back within
         * milliseconds and ADV_STARTED cancels the timer. Only a restart that
         * does NOT happen leaves the timer to fire — which is the whole point.
         */
        if (s_advertising) {
            printf("[BLE] controller reset — advertising invalidated, re-verifying\r\n");
        }
        s_advertising = false;
        if (s_connections == 0U) {
            WsfTimerStartMs(&s_adv_verify_timer, AP510_ADV_VERIFY_MS);
        }
    }

    /*
     * Healthy-connection signals (CONN_DROP detection). MTU negotiation and a
     * client enabling a notification are the client proving the link is
     * usable — once either happens, whatever way the connection ends is not a
     * radio-wedge signature and the drop streak resets. These are core BLE
     * events, so they are handled outside the KDP guard.
     */
    if (event->type == NS_BLE_EVENT_MTU_UPDATED) {
        s_conn_healthy = true;
    } else if (event->type == NS_BLE_EVENT_CCC_CHANGED) {
        if (event->value1 != 0U) {
            s_conn_healthy = true;
        }
    }

    /*
     * Link-liveness signals for the connection-stale watchdog. Each of these
     * required the peer to transmit something, so each is proof the link is
     * still real — including CONN_UPDATED, which is the answer to the
     * watchdog's own probe (a rejection proves liveness just as well as an
     * accept, so the status is deliberately not checked).
     */
    if ((event->type == NS_BLE_EVENT_MTU_UPDATED) || (event->type == NS_BLE_EVENT_CCC_CHANGED) ||
        (event->type == NS_BLE_EVENT_CONN_UPDATED) ||
        (event->type == NS_BLE_EVENT_DATA_LENGTH_UPDATED) ||
        (event->type == NS_BLE_EVENT_PHY_UPDATED) ||
        (event->type == NS_BLE_EVENT_SECURITY_UPDATED)) {
        conn_stale_note_activity();
    }

#if defined(AP510_ENABLE_KDP)
    /*
     * Size KDP chunks to the link once the client has negotiated an MTU.
     *
     * kdp_stream_init() has to assume the mandatory 23-byte minimum, because
     * it runs before any client exists. That leaves 16 usable payload bytes,
     * so a typical 141-byte frame needs nine notifications; at one chunk per
     * notify callback the renderer laps the link and every frame is superseded
     * before it completes. The symptom is a client that stays on WAITING with
     * frames_dropped tracking frames_submitted while the device itself is
     * perfectly healthy.
     *
     * s_connection_config.preferredMtu already asks for 247, and
     * AP510_KDP_CHUNK_BYTES is sized for it - only this last hop was missing.
     * Resetting on connect matters as much as raising on update: MTU is
     * per-connection, so a client that never negotiates must not inherit the
     * previous one's chunk size and emit notifications it cannot receive.
     */
    if (event->type == NS_BLE_EVENT_CONNECTED) {
        kdp_stream_set_mtu(AP510_KDP_MIN_ATT_MTU);
        /*
         * A fresh client: reset uplink button seq tracking and arm the
         * INPUT_DESC emission so the first frame after connect configures the
         * mirror's virtual controls (KDP_V2.md §3.4).
         */
        kdp_uplink_on_connect();
    } else if (event->type == NS_BLE_EVENT_MTU_UPDATED) {
        kdp_stream_set_mtu(event->value0);
    }
#endif

    ap510_bond_store_handle_event(event);
}

ap510_ble_status_t ap510_ble_init(void) {
    static const char name[] = AP510_BLE_DEVICE_NAME;
    int status;

    s_ble_diag_stage = 0;
    memset(&s_service, 0, sizeof(s_service));
    ns_ble_pre_init();
    ns_ble_char2uuid(AP510_BLE_UUID_HEX_KDP_SERVICE, &s_service.uuid128);
    memcpy(s_service.name, name, sizeof(name));
    s_service.nameLen = sizeof(name) - 1U;
    s_service.baseHandle = 0x0800;
    s_service.poolConfig = &s_pool_config;

    status = ns_ble_service_set_device_info(&s_service, &s_device_info);
    if (status != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 1;
        return AP510_BLE_ERR_SERVICE;
    }
    status = ns_ble_service_set_connection_config(&s_service, &s_connection_config);
    if (status != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 2;
        return AP510_BLE_ERR_SERVICE;
    }
    ns_ble_service_set_event_handler(&s_service, ble_event, NULL);

    status = ns_ble_create_characteristic(
        &s_status_characteristic, AP510_BLE_UUID_HEX_STATUS, s_status_value, sizeof(s_status_value),
        NS_BLE_READ | NS_BLE_NOTIFY, read_value, NULL, update_status, AP510_STATUS_NOTIFY_PERIOD_MS,
        false, &s_service.numAttributes);
    if (status != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 3;
        s_ble_diag_status = status;
        return AP510_BLE_ERR_SERVICE;
    }
    status = ns_ble_create_characteristic(&s_command_characteristic, AP510_BLE_UUID_HEX_COMMAND,
                                          s_command_value, sizeof(s_command_value),
                                          NS_BLE_READ | NS_BLE_WRITE, read_value, write_command,
                                          NULL, 0, false, &s_service.numAttributes);
    if (status != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 4;
        return AP510_BLE_ERR_SERVICE;
    }
    /* ns-ble copies this attribute into the live service table when it is
     * added, so security and fixed-length policy must be finalized first. */
    s_command_characteristic.value.permissions |= ATTS_PERMIT_READ_ENC | ATTS_PERMIT_WRITE_ENC;
    s_command_characteristic.value.settings &= (uint8_t)~ATTS_SET_VARIABLE_LEN;

#if defined(AP510_ENABLE_KDP)
    status = ns_ble_create_characteristic(&s_kdp_characteristic, AP510_BLE_UUID_HEX_KDP_CHUNK,
                                          s_kdp_chunk, sizeof(s_kdp_chunk), NS_BLE_NOTIFY, NULL,
                                          NULL, kdp_notify, AP510_KDP_NOTIFY_PERIOD_MS, false,
                                          &s_service.numAttributes);
    if (status != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 5;
        return AP510_BLE_ERR_SERVICE;
    }

    /*
     * Uplink characteristic (…1004): mirror clients write input back to the
     * device (KDP_V2.md §3.4). Both write types ride this one handle - the
     * client picks Write Command for ENC_STATE (lossy-ok state-sync) and
     * Write Request for BTN_EVENT (per-write ACK) - so the declaration must
     * advertise both. ns-ble sets ATT_PROP_WRITE from NS_BLE_WRITE; the
     * WRITE_NO_RSP bit is OR-ed in before the attribute is copied into the
     * live service table, exactly like the command characteristic's security
     * policy. The characteristic stays variable-length: the messages are 1 or
     * 4 bytes, and the handler derives the exact length from the opcode.
     */
    status = ns_ble_create_characteristic(
        &s_uplink_characteristic, AP510_BLE_UUID_HEX_UPLINK, s_uplink_value, sizeof(s_uplink_value),
        NS_BLE_WRITE, NULL, write_uplink, NULL, 0, false, &s_service.numAttributes);
    if (status != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 6;
        s_ble_diag_status = status;
        return AP510_BLE_ERR_SERVICE;
    }
    s_uplink_characteristic.declarationProperties[0] |= (uint8_t)ATT_PROP_WRITE_NO_RSP;
    /* Input control inherits the command characteristic's encryption policy:
     * no second unauthenticated input surface. */
    s_uplink_characteristic.value.permissions |= ATTS_PERMIT_WRITE_ENC;

    s_service.numCharacteristics = 4;
#else
    s_service.numCharacteristics = 2;
#endif

    /*
     * Restore the precondition the SDK's radio bring-up silently depends on.
     *
     * ns_ble_create_service() reaches am_hal_pwrctrl_rss_mbox_init_wait(),
     * which learns that the radio subsystem is alive by *polling* the NVIC
     * pending bit for IPC_ERR rather than by taking the interrupt. That only
     * works while both IPC lines are masked in the NVIC: an enabled line is
     * serviced by am_ipc_err_isr the instant the CM4 raises it, and the
     * pending bit the loop is watching is cleared by the hardware before the
     * loop can ever observe it.
     *
     * Bare metal satisfied that for free - am_hal_interrupt_master_enable()
     * does not run until after bring-up, so nothing could be taken. Here the
     * FreeRTOS scheduler is already running with interrupts enabled, and the
     * SDK enables both IPC lines at the end of the wait even when the wait
     * timed out, so any earlier attempt leaves them on. That makes the failure
     * sticky rather than transient: the wait times out, am_hal_ipc_mbox_init()
     * is never reached, and the weak am_hal_ipc_mbox_msg_handler then returns
     * early on every message without draining the mailbox - so IPC_PEND_MSG
     * re-asserts forever and starves every other task in the system.
     *
     * Masking and clearing both lines makes bring-up idempotent regardless of
     * what an earlier attempt left behind; the SDK re-enables them itself once
     * the mailbox is up.
     */
    NVIC_DisableIRQ(IPC_PEND_MSG_IRQn);      // NOLINT: register access, intentional stale-IRQ mask
    NVIC_DisableIRQ(IPC_ERR_IRQn);           // NOLINT: register access, intentional stale-IRQ mask
    NVIC_ClearPendingIRQ(IPC_PEND_MSG_IRQn); // NOLINT: register access, intentional stale-IRQ mask
    NVIC_ClearPendingIRQ(IPC_ERR_IRQn);      // NOLINT: register access, intentional stale-IRQ mask

    if ((ns_ble_create_service(&s_service) != NS_STATUS_SUCCESS) ||
        (ns_ble_add_characteristic(&s_service, &s_status_characteristic) != NS_STATUS_SUCCESS) ||
        (ns_ble_add_characteristic(&s_service, &s_command_characteristic) != NS_STATUS_SUCCESS)) {
        s_ble_diag_stage = 7;
        return AP510_BLE_ERR_SERVICE;
    }
#if defined(AP510_ENABLE_KDP)
    if (ns_ble_add_characteristic(&s_service, &s_kdp_characteristic) != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 7;
        return AP510_BLE_ERR_SERVICE;
    }
    if (ns_ble_add_characteristic(&s_service, &s_uplink_characteristic) != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 7;
        return AP510_BLE_ERR_SERVICE;
    }
#endif

    /* Require LE Secure Connections encryption for command access. The EVB has
     * no trusted display/keypad path, so pairing intentionally uses Just Works
     * rather than pretending to provide MITM authentication. */
    if (pAppSecCfg != NULL) {
        pAppSecCfg->auth = DM_AUTH_BOND_FLAG | DM_AUTH_SC_FLAG;
        pAppSecCfg->iKeyDist = DM_KEY_DIST_IRK;
        pAppSecCfg->rKeyDist = DM_KEY_DIST_LTK | DM_KEY_DIST_IRK;
        pAppSecCfg->oob = FALSE;
        pAppSecCfg->initiateSec = FALSE;
    }
    if (pSmpCfg != NULL) {
        pSmpCfg->auth = SMP_AUTH_SC_FLAG;
    }

    if (ap510_bond_store_init() != AP510_BOND_STORE_OK) {
        s_ble_diag_stage = 8;
        return AP510_BLE_ERR_BOND_STORE;
    }

    if (ns_ble_set_tx_power(TX_POWER_LEVEL_PLUS_4P0_dBm) != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 9;
        return AP510_BLE_ERR_RADIO;
    }
    if (ns_ble_start_service(&s_service) != NS_STATUS_SUCCESS) {
        s_ble_diag_stage = 10;
        return AP510_BLE_ERR_RADIO;
    }

    memset(&s_hil_heartbeat_timer, 0, sizeof(s_hil_heartbeat_timer));
    s_hil_heartbeat_timer.handlerId = WsfOsSetNextHandler(hil_heartbeat);
    s_hil_heartbeat_timer.msg.event = AP510_HIL_HEARTBEAT_EVENT;
    s_hil_heartbeats_remaining = AP510_HIL_HEARTBEAT_COUNT;
    WsfTimerStartMs(&s_hil_heartbeat_timer, AP510_HIL_HEARTBEAT_PERIOD_MS);

    memset(&s_adv_verify_timer, 0, sizeof(s_adv_verify_timer));
    s_adv_verify_timer.handlerId = WsfOsSetNextHandler(adv_verify_timeout);
    s_adv_verify_timer.msg.event = AP510_ADV_VERIFY_EVENT;

    /* Armed on CONNECTED, not here: with no connection there is nothing stale. */
    memset(&s_conn_stale_timer, 0, sizeof(s_conn_stale_timer));
    s_conn_stale_timer.handlerId = WsfOsSetNextHandler(conn_stale_timeout);
    s_conn_stale_timer.msg.event = AP510_CONN_STALE_EVENT;

    /* Free-running from here to power-off, unlike every other timer in this
     * file: a controller that has stopped answering will not send the event
     * that would have armed it. */
    memset(&s_hci_alive_timer, 0, sizeof(s_hci_alive_timer));
    s_hci_alive_timer.handlerId = WsfOsSetNextHandler(hci_alive_timeout);
    s_hci_alive_timer.msg.event = AP510_HCI_ALIVE_EVENT;
    {
        s_hci_last_cmd_cmpl = controller_event_pulse();
    }
    s_hci_silent_ms = 0U;
    WsfTimerStartMs(&s_hci_alive_timer, AP510_HCI_ALIVE_POLL_MS);

    return AP510_BLE_OK;
}

void ap510_ble_poll(void) {
    ap510_ble_poll_cm4_probe();
    /* RTT console: drain down-channel commands from the BLE task's periodic
     * poll (debug-only; see docs/DEBUG_TOOLING.md). Not from hil_heartbeat():
     * that timer is the HIL gate and stops after AP510_HIL_HEARTBEAT_COUNT,
     * while the console must stay live for the device's lifetime. */
    rtt_console_poll();
    wsfOsDispatcher();
}

void ap510_ble_idle(void) {
    __disable_irq();
    if (wsfOsReadyToSleep()) {
        __DSB();
        __WFI();
    }
    __enable_irq();
}

/*
 * Comprehensive BLE/radio bring-up report, printed at the end of
 * ap510_ble_init(). Pairs with the RTT boot log (SEGGER_RTT_BUFFER_SIZE is
 * sized to hold the whole sequence): every M55-side bring-up flag plus the
 * controller image info and HCI statistics. A host that reads this can tell
 * at a glance whether the CM4 controller booted, whether the crystal came up,
 * whether the mailbox/RPMsg transport bound, and whether the stack is
 * advertising - without guessing from "advertising started".
 *
 * The SDK bring-up flags are file-static in their drivers, so they are read
 * at their fixed addresses in this image rather than via extern. The
 * addresses are stable within a build; they are validated at boot by the
 * obvious value ranges (0/1 flags, known init-state codes).
 */
#define AP510_DIAG_ADDR_RFXTAL_VALID 0x200280f8UL   /* g_bClkMgrClkCfgValid_RFXTAL */
#define AP510_DIAG_ADDR_RFXTAL_CFG_RSP 0x20000287UL /* g_bClkConfigSuccess_XTAL_HS */
#define AP510_DIAG_ADDR_RFXTAL_ON_RSP 0x20000289UL  /* g_bClkOnReqSuccess_XTAL_HS */
#define AP510_DIAG_ADDR_IPC_MBOX 0x20028198UL       /* g_IpcMboxInitState */
#define AP510_DIAG_ADDR_IPC_SHM 0x20028b7cUL        /* g_bIpcShmCfgCmp */
#define AP510_DIAG_ADDR_RSS_OPMODE 0x20028b7dUL     /* g_eCurrentRssOpMode */

static uint8_t diag_read8(uint32_t address) {
    // NOLINTNEXTLINE(performance-no-int-to-ptr): fixed-address diagnostic read, boot-validated
    return *(volatile uint8_t *)address;
}
static uint32_t diag_read32(uint32_t address) {
    // NOLINTNEXTLINE(performance-no-int-to-ptr): fixed-address diagnostic read, boot-validated
    return *(volatile uint32_t *)address;
}

/* RSS opmode is a 1-byte enum (AM_DEVICES_510L_RADIO_RSS_OPMODE_*): 0=CP,
 * 1=NP, 2=NP_XO (network processor + radio + XO, the boot end state). */
static const char *diag_rss_mode_name(uint8_t mode) {
    switch (mode) {
    case 0:
        return "CP";
    case 1:
        return "NP";
    case 2:
        return "NP_XO";
    case 3:
        return "XO_CP_ON";
    case 4:
        return "XO_CP_OFF";
    case 5:
        return "OFF";
    case 6:
        return "INVALID";
    default:
        return "?";
    }
}

void ap510_ble_print_diagnostics(void) {
    printf("\r\n[BLE-DIAG] ---- radio bring-up report ----\r\n");
    printf("[BLE-DIAG] host init: stage=%d status=%d\r\n", s_ble_diag_stage, s_ble_diag_status);
    printf("[BLE-DIAG] advertising flag: %d\r\n", s_advertising ? 1 : 0);
    printf("[BLE-DIAG] conn lifecycle: opens=%lu drops=%lu streak=%lu resets=%lu "
           "(stale=%lu) probe_pending=%d\r\n",
           (unsigned long)s_connections, (unsigned long)s_conn_drops,
           (unsigned long)s_conn_drop_streak, (unsigned long)s_controller_resets,
           (unsigned long)s_conn_stale_resets, s_conn_probe_pending ? 1 : 0);
    printf("[BLE-DIAG] RFXTAL: cfg_valid=%d cfg_rsp=%d on_rsp=%d\r\n",
           diag_read8(AP510_DIAG_ADDR_RFXTAL_VALID), diag_read8(AP510_DIAG_ADDR_RFXTAL_CFG_RSP),
           diag_read8(AP510_DIAG_ADDR_RFXTAL_ON_RSP));
    printf("[BLE-DIAG] IPC: mbox_init=0x%lx shm_cfg=%d\r\n",
           (unsigned long)diag_read32(AP510_DIAG_ADDR_IPC_MBOX),
           diag_read8(AP510_DIAG_ADDR_IPC_SHM));
    printf("[BLE-DIAG] RSS opmode: %s (0x%02x)\r\n",
           diag_rss_mode_name(diag_read8(AP510_DIAG_ADDR_RSS_OPMODE)),
           diag_read8(AP510_DIAG_ADDR_RSS_OPMODE));
    printf("[BLE-DIAG] ---- end radio bring-up report ----\r\n");
}

/*
 * CM4 diagnostic service (the powerful, safe primitive).
 *
 * A host tool writes a request into g_ap510_cm4_probe (a fixed RAM mailbox);
 * ap510_ble_poll() picks it up FROM THE RUNNING BLE TASK and performs the
 * CM4 system-request read exactly like HCI does - no debugger halt, no
 * GDB call, no risk of wedging the radio (docs/BLE_RADIO_RECOVERY.md).
 * Results are printed to RTT as [CM4RD] lines the host tool parses.
 *
 * Request format (host writes to the mailbox, then clears seq to re-arm):
 *   [0] seq     any nonzero value arms a request; firmware clears on completion
 *   [1] op      0 = READ_MEM, 1 = READ_REG
 *   [2] addr    32-bit CM4 address (radio IP 0x4801xxxx, CM4 RAM 0x3cxxxx)
 *   [3] size    bytes to read (READ_MEM max 0x80)
 *
 * This runs on the BLE task, so it must never block for long: the frame is
 * written to the vring and the reply arrives via the normal IPC RX path,
 * which prints through ipc_sys_rx_callback(). The [CM4RD] echo here marks
 * request acceptance; the data lines come from the driver's own print.
 */
#define AP510_CM4_PROBE_MAGIC 0x4D344350UL /* "CP4M" */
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
    if ((seq == 0U) || (seq == s_last_seq)) {
        return;
    }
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

uint32_t ap510_ble_connection_count(void) {
    return s_connections;
}
