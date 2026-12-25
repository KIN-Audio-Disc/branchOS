/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * miniBLE host integration for ble_task. miniBLE is the sole BLE host;
 * the retired AP510_BLE_HOST selection knob and Cordio/WSF ports are gone.
 *
 * Target-owned: AMBIQ radio/HCI, the installed CM4 controller, the RTT
 * markers, the CM4 READ_MEM/READ_REG probe, the soft panic dump, MRAM bond
 * journal and the KDP drain. Host-neutral connection slots, bond projection
 * and recovery detectors live in the pinned miniBLE engine; this file feeds
 * it mb_event_t records and performs the mb_action_t records it returns.
 *
 * The second-CONNECT_IND fix is now structural: engine lifecycle clears the
 * slot on MB_EVT_DISCONNECT_IND and returns MB_ACT_ADV_RESTART, so the next
 * CONNECT_IND is accepted instead of hitting a stale local connection record.
 */
#include "ble_mini_host.h"

#include <stdio.h>
#include <string.h>

#include "am_devices_510L_radio.h"
#include "arachnid_speak.h"
#include "ble_host.h"
#include "ble_mini_engine_adapter.h"
#include "ble_mini_kdp.h"
#include "bond_store.h"
#include "hci_mini.h"
#include "hil_markers.h"
#include "kdp_stream.h"
#include "kdp_uplink.h"
#include "miniBLE.h"
#include "minible/minible_abi.h"
#include "minible/minible_modules.h"
#include "panic_dump.h"
#include "power_probe.h"
#include "radio_mini.h"
#include "smp_mini.h"

/* Weak StreetPass PAwR event sink; src/streetpass_pawr_console.c provides the
 * strong definition in the image. Host builds that do not link it keep the
 * callback inert. */
void streetpass_pawr_console_event(const mini_ble_evt_t *evt) __attribute__((weak));

/* Advertising identity + cadence live in ble_mini_host.h (name "KIN Media",
 * matching the Cordio image's s_service.name and tools/ble_gatt_test.py's
 * DEVICE_NAME). The RTT marker text is a hard contract of the RTT smoke test. */

/* Cordio parity: the working image sets TX power to +4 dBm through the Ambiq
 * vendor HCI (0xFC83) mapped by radio_mini_set_tx_power(). */
#define BLE_MINI_HOST_TX_POWER_DBM 4

/* ---- Boot init diagnostics ---------------------------------------------
 * SRAM-resident stage/status record for `arachnid diag` and the [HIL] FAIL
 * report. Stage codes are shared with tools/arachnid.py and the playbook:
 * 0 pre-init, 1 bond-store init, 2 mb_init, 3 mini_ble_init, 4 TX power,
 * 5 adv start, 6 ready. `used` keeps every field through --gc-sections even
 * when a failed boot never reaches a reader in the application.
 */
#define BLE_MINI_DIAG_USED __attribute__((used))
volatile uint32_t g_ble_mini_diag_stage BLE_MINI_DIAG_USED;
volatile uint32_t g_ble_mini_diag_status BLE_MINI_DIAG_USED;
volatile uint32_t g_ble_mini_diag_radio_status BLE_MINI_DIAG_USED;
volatile uint32_t g_ble_mini_diag_opmode_status BLE_MINI_DIAG_USED;

/* The driver defines this only in images that include the Ambiq radio
 * transport; a weak reference keeps diagnostics safe on images without it. */
extern volatile uint32_t g_ui32RssOpmodeReqStatus __attribute__((weak));

static const char *const s_ble_mini_diag_stage_names[] = {
    "pre-init",        /* 0 */
    "bond-store-init", /* 1 */
    "mb_init",         /* 2 */
    "mini_ble_init",   /* 3 */
    "tx-power",        /* 4 */
    "adv_start",       /* 5 */
    "ready",           /* 6 */
};

static const char *ble_mini_diag_stage_name(uint32_t stage) {
    const uint32_t count =
        (uint32_t)(sizeof(s_ble_mini_diag_stage_names) / sizeof(s_ble_mini_diag_stage_names[0]));
    return stage < count ? s_ble_mini_diag_stage_names[stage] : "unknown";
}

static void ble_mini_diag_fail(uint32_t stage, long status) {
    printf("[DIAG] ble_mini_init stage=%lu name=%s status=%ld\r\n", (unsigned long)stage,
           ble_mini_diag_stage_name(stage), status);
}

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

/* ---- Engine ownership --------------------------------------------------- */
static mb_engine_t s_mb;

#define BLE_MINI_HOST_ACTION_CAP 8

static void ble_mini_host_publish_health(void) {
    /* The engine's recovery state — not a second host-owned detector — is
     * the source of these five health counters. */
    g_mini_ble_health.unusable_conn_drops = (uint32_t)s_mb.recovery.conn_drops;
    g_mini_ble_health.controller_resets = (uint32_t)s_mb.recovery.controller_resets;
    g_mini_ble_health.conn_stale_resets = (uint32_t)s_mb.recovery.conn_stale_resets;
    g_mini_ble_health.hci_wedges = (uint32_t)s_mb.recovery.hci_wedges;
    g_mini_ble_health.conn_drop_streak = (uint32_t)s_mb.recovery.conn_drop_streak;
}

static void ble_mini_host_apply_action(const mb_action_t *action, const mb_event_t *event,
                                       const uint8_t *ltk, int32_t ltk_len, uint32_t now_ms) {
    if (action == NULL)
        return;

    switch (action->type) {
    case MB_ACT_ADV_RESTART:
        printf("[INFO] BLE disconnected; re-advertising as %s\r\n", BLE_MINI_HOST_NAME);
        (void)mini_ble_adv_start(BLE_MINI_HOST_ADV_INTERVAL_MS);
        break;
    case MB_ACT_LTK_LOOKUP: {
        /* The engine claims a bonded slot and asks for the LTK. Its bond
         * table is authoritative; MRAM is only the reboot restore source. */
        uint8_t found[MB_LIMIT_LTK_LEN];
        if (event != NULL &&
            mb_bond_lookup(&s_mb, event->addr, event->addr_type, found, sizeof(found)) == MB_OK) {
            printf("[INFO] BLE bonded reconnect: LTK restored for slot %ld\r\n",
                   (long)action->value);
        }
        break;
    }
    case MB_ACT_LTK_REPLY:
        /* mb_bond_event() supplies the key; NULL is the negative reply. */
        (void)mini_ble_ltk_reply((uint16_t)action->handle,
                                 ltk_len == MB_LIMIT_LTK_LEN ? ltk : NULL);
        break;
    case MB_ACT_RESET_REARM:
    case MB_ACT_EXHAUSTED: {
        const int32_t cause = action->value;
        const char *cause_name = mb_recovery_cause_name(cause);
#if AP510_ENABLE_PANIC_DUMP
        /* A real recovery action parks a soft-panic record in SRAM; the
         * library task flushes it, without resetting the application. */
        if (cause != MB_CAUSE_NONE) {
            panic_dump_reason_t reason = PANIC_DUMP_REASON_RECOVERY_CONN_STALE;
            if (cause == MB_CAUSE_CONN_DROP) {
                reason = PANIC_DUMP_REASON_RECOVERY_CONN_DROP;
            } else if (cause == MB_CAUSE_ADV_VERIFY) {
                reason = PANIC_DUMP_REASON_RECOVERY_ADV_VERIFY;
            }
            panic_dump_soft_context_t ctx;
            memset(&ctx, 0, sizeof(ctx));
            ctx.reason = reason;
            ctx.uptime_ms = now_ms;
            (void)panic_dump_snapshot_ble_health(&ctx.health, &ctx.last_recovery_cause);
            panic_dump_capture_soft(&ctx);
        }
#endif
        if (action->type == MB_ACT_RESET_REARM) {
            printf("[BLE] RECOVERY: %s — re-arming advertising\r\n", cause_name);
            /* A stale link keeps the controller's single slot occupied: tear
             * it down before re-advertising. DISCONNECT_COMPLETE raises the
             * engine's disconnect event, which frees the slot. */
            if (s_mb.lifecycle.connections > 0) {
                (void)mini_ble_force_disconnect();
            }
            (void)mini_ble_adv_start(BLE_MINI_HOST_ADV_INTERVAL_MS);
            (void)mb_health_rearm_done(&s_mb, now_ms);
        } else {
            printf("[BLE] RECOVERY: %s — %u re-arms did not restore advertising; "
                   "controller is unresponsive, power cycle required\r\n",
                   cause_name, (unsigned int)MB_LIMIT_ADV_VERIFY_MAX_RESETS);
        }
        ble_mini_host_publish_health();
        break;
    }
    default:
        break;
    }
}

static void ble_mini_host_evt_cb(const mini_ble_evt_t *evt) {
    if (evt == NULL)
        return;

    if (streetpass_pawr_console_event != NULL)
        streetpass_pawr_console_event(evt);

    const uint32_t now = ap510_baremetal_tick_ms();
    mb_action_t actions[BLE_MINI_HOST_ACTION_CAP];
    mb_action_t ignored[2];

    /* Any event from the controller proves it still answers HCI. */
    mb_event_t activity;
    memset(&activity, 0, sizeof(activity));
    activity.type = MB_EVT_HCI_ACTIVITY;
    (void)mb_health_event(&s_mb, &activity, now, ignored, 2);

    uint8_t smp_key_mask = 0U;
    uint8_t ltk[MB_LIMIT_LTK_LEN] = {0};
    uint8_t irk[MB_LIMIT_LTK_LEN] = {0};
    bool bonded = false;

    if (evt->type == MINI_BLE_EVT_PAIRING_COMPLETE && evt->status == 0U) {
        (void)smp_mini_get_keys(evt->conn_handle, ltk, irk, &smp_key_mask);
    } else if (evt->type == MINI_BLE_EVT_CONNECTED) {
        /* Reboot-reconnect restore: the MRAM journal survives a boot the
         * engine's in-memory bond table does not. Seed one engine record from
         * the persisted LTK before the slot claim. */
        uint8_t restored[MB_LIMIT_LTK_LEN];
        if (ap510_bond_store_get_ltk(evt->peer_addr, evt->peer_addr_type, restored)) {
            mb_event_t restored_pairing;
            memset(&restored_pairing, 0, sizeof(restored_pairing));
            restored_pairing.type = MB_EVT_PAIRING_COMPLETE;
            restored_pairing.addr_type = (int32_t)evt->peer_addr_type;
            restored_pairing.value = MB_LIMIT_SMP_KEY_ENC;
            memcpy(restored_pairing.addr, evt->peer_addr, sizeof(restored_pairing.addr));
            (void)mb_bond_store(&s_mb, &restored_pairing, restored, sizeof(restored));
        }
        bonded = mb_bond_lookup(&s_mb, evt->peer_addr, (int32_t)evt->peer_addr_type, ltk,
                                sizeof(ltk)) == MB_OK;
    }

    mb_event_t mb;
    if (!ble_mini_adapter_map_event(evt, smp_key_mask, ltk, bonded, &mb))
        return; /* BR/EDR and other non-engine events */

    int32_t action_count = mb_lifecycle_step(&s_mb, &mb, actions, BLE_MINI_HOST_ACTION_CAP);
    if (action_count < 0) {
        action_count = 0;
    }
    const int32_t health_actions = mb_health_event(&s_mb, &mb, now, &actions[action_count],
                                                   BLE_MINI_HOST_ACTION_CAP - action_count);
    if (health_actions > 0 && health_actions <= BLE_MINI_HOST_ACTION_CAP - action_count) {
        action_count += health_actions;
    }

    uint8_t reply_ltk[MB_LIMIT_LTK_LEN] = {0};
    int32_t reply_len = 0;
    const int32_t bond_actions =
        mb_bond_event(&s_mb, &mb, &actions[action_count], BLE_MINI_HOST_ACTION_CAP - action_count,
                      reply_ltk, sizeof(reply_ltk), &reply_len);
    /* mb_bond_event returns MB_OK (not an action count) and writes its one
     * LTK_REPLY action into the queue; a non-OK status writes no action. */
    if (mb.type == MB_EVT_LTK_REQUEST && bond_actions == MB_OK) {
        action_count += 1;
    }

    ble_mini_host_publish_health();
    for (int32_t i = 0; i < action_count; ++i) {
        ble_mini_host_apply_action(&actions[i], &mb, reply_ltk, reply_len, now);
    }

    /* Target-only effects; never moved into the engine. */
    switch (evt->type) {
    case MINI_BLE_EVT_ADV_STARTED:
        /* Exact marker strings required by tools/hil_test.py. */
        printf("[HIL] " HIL_MARKER_CMSIS_NN_PASS "; " HIL_MARKER_BLE_ADV_STARTED "\r\n");
        printf("[INFO] " HIL_MARKER_BLE_ADV_STARTED "\r\n");
        break;
    case MINI_BLE_EVT_CONNECTED:
        kdp_stream_set_mtu(mini_ble_mtu());
        kdp_uplink_on_connect();
        break;
    case MINI_BLE_EVT_PAIRING_COMPLETE:
        if (evt->status == 0U) {
            ap510_bond_evt_t persist;
            ble_mini_adapter_persist_pairing(&mb, irk, &persist);
            ap510_bond_store_handle_evt(&persist);
        }
        break;
    case MINI_BLE_EVT_CCC_CHANGED: {
        ap510_bond_evt_t persist;
        ble_mini_adapter_persist_ccc(&mb, &persist);
        ap510_bond_store_handle_evt(&persist);
        break;
    }
    default:
        break;
    }
}

int ble_mini_host_init(void) {
    uint32_t cause = arachnid_speak_emit(ARACHNID_SPEAK_BOOT, ARACHNID_SPEAK_BLE, 0,
                                         ap510_baremetal_tick_ms(), 0u);

    /* Stage 0: every diagnostic field is valid before any driver runs. */
    g_ble_mini_diag_stage = 0U;
    g_ble_mini_diag_status = 0U;
    g_ble_mini_diag_radio_status = 0xFFFFFFFFU;
    g_ble_mini_diag_opmode_status = 0xFFFFFFFFU;

    /* Stage 1: MRAM restore; a broken journal only logs, BLE still comes up. */
    g_ble_mini_diag_stage = 1U;
    cause = arachnid_speak_emit(ARACHNID_SPEAK_TRY, ARACHNID_SPEAK_BLE, 1,
                                ap510_baremetal_tick_ms(), cause);
    const ap510_bond_store_status_t bond_status = ap510_bond_store_init();
    g_ble_mini_diag_status = (uint32_t)(int32_t)bond_status;
    if (bond_status != AP510_BOND_STORE_OK) {
        cause = arachnid_speak_emit(ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_STATUS,
                                    (int32_t)bond_status, ap510_baremetal_tick_ms(), cause);
        ble_mini_diag_fail(1U, (long)(int)bond_status);
        printf("[ERROR] bond store init failed (status=%d); continuing without "
               "restored bonds\r\n",
               (int)bond_status);
    }

    /* Stage 2: arm the engine before the stack can raise its first event:
     * mini_ble_init() calls back into ble_mini_host_evt_cb(). */
    g_ble_mini_diag_stage = 2U;
    cause = arachnid_speak_emit(ARACHNID_SPEAK_TRY, ARACHNID_SPEAK_BLE, 2,
                                ap510_baremetal_tick_ms(), cause);
    const int32_t mb_ret = mb_init(&s_mb);
    g_ble_mini_diag_status = (uint32_t)mb_ret;
    if (mb_ret != MB_OK) {
        (void)arachnid_speak_emit(ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_STATUS, mb_ret,
                                  ap510_baremetal_tick_ms(), cause);
        ble_mini_diag_fail(2U, (long)mb_ret);
        return -2; /* distinct: identifies stage 2 in [HIL] FAIL status= */
    }

    /* Stage 3: the miniBLE stack (radio + HCI + GATT bring-up). */
    g_ble_mini_diag_stage = 3U;
    const uint32_t init_try = arachnid_speak_emit(ARACHNID_SPEAK_TRY, ARACHNID_SPEAK_BLE, 3,
                                                  ap510_baremetal_tick_ms(), cause);
    cause = init_try;
    mini_ble_err_t ret = mini_ble_init(BLE_MINI_HOST_NAME, ble_mini_host_evt_cb);
    g_ble_mini_diag_status = (uint32_t)(int32_t)ret;
    if (&g_ui32RssOpmodeReqStatus != NULL)
        g_ble_mini_diag_opmode_status = g_ui32RssOpmodeReqStatus;
    if (ret != MINI_BLE_OK) {
        const int32_t opmode = (int32_t)g_ble_mini_diag_opmode_status;
        if (opmode != 0) {
            cause = arachnid_speak_emit(ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_OPMODE, opmode,
                                        ap510_baremetal_tick_ms(), cause);
        }
        (void)arachnid_speak_emit(ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_STATUS, (int32_t)ret,
                                  ap510_baremetal_tick_ms(), cause);
        ble_mini_diag_fail(3U, (long)(int)ret);
        return -3; /* distinct: identifies stage 3 in [HIL] FAIL status= */
    }
    const int32_t opmode_state = (int32_t)g_ble_mini_diag_opmode_status;
    cause =
        arachnid_speak_emit(opmode_state == 0 ? ARACHNID_SPEAK_OK : ARACHNID_SPEAK_FAIL,
                            ARACHNID_SPEAK_OPMODE, opmode_state, ap510_baremetal_tick_ms(), cause);
    cause = arachnid_speak_emit(ARACHNID_SPEAK_OK, ARACHNID_SPEAK_STATUS, 0,
                                ap510_baremetal_tick_ms(), cause);

    /* Stage 4: Cordio-parity TX power (driver call, no status return). */
    g_ble_mini_diag_stage = 4U;
    cause = arachnid_speak_emit(ARACHNID_SPEAK_OK, ARACHNID_SPEAK_BLE, 4, ap510_baremetal_tick_ms(),
                                cause);
    radio_mini_set_tx_power(BLE_MINI_HOST_TX_POWER_DBM);
    g_ble_mini_diag_status = 0U;

    /* Stage 5: make the device discoverable. */
    g_ble_mini_diag_stage = 5U;
    const uint32_t adv_try = arachnid_speak_emit(ARACHNID_SPEAK_TRY, ARACHNID_SPEAK_BLE, 5,
                                                 ap510_baremetal_tick_ms(), cause);
    ret = mini_ble_adv_start(BLE_MINI_HOST_ADV_INTERVAL_MS);
    g_ble_mini_diag_status = (uint32_t)(int32_t)ret;
    if (ret != MINI_BLE_OK) {
        (void)arachnid_speak_emit(ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_STATUS, (int32_t)ret,
                                  ap510_baremetal_tick_ms(), adv_try);
        ble_mini_diag_fail(5U, (long)(int)ret);
        return -5; /* distinct: identifies stage 5 in [HIL] FAIL status= */
    }
    cause = arachnid_speak_emit(ARACHNID_SPEAK_START, ARACHNID_SPEAK_ADV, 1,
                                ap510_baremetal_tick_ms(), adv_try);

    g_ble_mini_diag_stage = 6U; /* ready */
    g_ble_mini_diag_status = 0U;
    (void)arachnid_speak_emit(ARACHNID_SPEAK_OK, ARACHNID_SPEAK_BLE, 6, ap510_baremetal_tick_ms(),
                              cause);
    return 0;
}

/* display_service.c calls this under AP510_ENABLE_KDP && AP510_ENABLE_BLE. */
uint32_t ap510_ble_connection_count(void) {
    return mini_ble_connection_count();
}

/* Recovery counters from the engine, in the ap510_ble_* API shape used by
 * app_runtime.c and tools/ble_radio_health.py. */
uint32_t ap510_ble_conn_drops(void) {
    return (uint32_t)s_mb.recovery.conn_drops;
}

uint32_t ap510_ble_controller_resets(void) {
    return (uint32_t)s_mb.recovery.controller_resets;
}

uint32_t ap510_ble_conn_drop_streak(void) {
    return (uint32_t)s_mb.recovery.conn_drop_streak;
}

uint32_t ap510_ble_conn_stale_resets(void) {
    return (uint32_t)s_mb.recovery.conn_stale_resets;
}

uint32_t ap510_ble_hci_wedges(void) {
    return (uint32_t)s_mb.recovery.hci_wedges;
}

/* [BLE-HEALTH] heartbeat cadence (ms), consumed by ble_radio_health.py. */
#define BLE_MINI_HOST_HEALTH_PERIOD_MS 2000U

void ble_mini_host_poll(void) {
    /* RADIO hook (state 13): one exclusive marker per bounded radio IPC drain.
     * A hook is not a linked-image or bench claim; the RADIO row stays null
     * until a real capture proves it (docs/POWER.md, POWER_PIPELINE.md §3). */
    const uint32_t pwr_start = POWER_PROBE_NOW();

    ap510_ble_poll_cm4_probe();
    (void)ble_mini_kdp_drain(mini_ble_kdp_chunk_handle());
    POWER_PROBE_MARK(AP510_PWR_RADIO, POWER_PROBE_DELTA(pwr_start), 1U, AP510_POWER_UNIT_EVENTS);

    const uint32_t now = ap510_baremetal_tick_ms();
    mb_action_t actions[BLE_MINI_HOST_ACTION_CAP];
    const int32_t action_count = mb_health_tick(&s_mb, now, actions, BLE_MINI_HOST_ACTION_CAP);
    if (action_count > 0) {
        ble_mini_host_publish_health();
        for (int32_t i = 0; i < action_count; ++i) {
            ble_mini_host_apply_action(&actions[i], NULL, NULL, 0, now);
        }
    }

    static uint32_t s_last_health;
    if (now - s_last_health >= BLE_MINI_HOST_HEALTH_PERIOD_MS) {
        s_last_health = now;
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
