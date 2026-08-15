/* SPDX-License-Identifier: BSD-3-Clause */
#include "miniBLE.h"
#include "avdtp.h"
#include "avrcp_target.h"
#include "conn_mini.h"
#include "gatt_mini.h"
#include "hci_mini.h"
#include "l2cap_classic.h"
#include "le_audio_services.h"
#include "mini_cig.h"
#include "mini_iso.h"
#include "radio_mini.h"
#include "smp_mini.h"

/* HCI event code constants used by the event handler */
#define HCI_EVT_CMD_COMPLETE 0x0E
#define HCI_EVT_CMD_STATUS 0x0F
#define HCI_EVT_LE_META 0x3E
#define HCI_EVT_DISCONNECT 0x05
#define HCI_LE_SUBEVT_CONN_COMPLETE 0x01
#define HCI_LE_SUBEVT_ENHANCED_CONN 0x0A
#define HCI_LE_SUBEVT_LTK_REQUEST 0x09

/* Flow-control drain between HCI commands (BLE_MIGRATION.md §3, root cause
 * #2): the BTDM v1.4.0 controller holds only 1-3 HCI commands in its buffer,
 * so each init/advertising command is followed by a bounded drain that lets
 * ipc_rx_task (pri 4) deliver the command-complete before the next command
 * is sent — parity with Cordio, which waits for every command-complete.
 * hci_drain_events() is a no-op under MINI_BLE_HOST_TEST, so the host suite
 * keeps its async mock path. */
#define HCI_CMD_DRAIN_MS 25

#include <stdio.h>
#include <string.h>

/* Minimal CMSIS intrinsics — no am_mcu_apollo.h dependency */
#if defined(MINI_BLE_HOST_TEST)
/* Host test stubs — no real hardware */
__attribute__((always_inline)) static inline void irq_disable(void) {
}
__attribute__((always_inline)) static inline void irq_enable(void) {
}
__attribute__((always_inline)) static inline void dsb(void) {
}
__attribute__((always_inline)) static inline void wfi(void) {
}
#else
__attribute__((always_inline)) static inline void irq_disable(void) {
    __asm volatile("cpsid i" ::: "memory");
}
__attribute__((always_inline)) static inline void irq_enable(void) {
    __asm volatile("cpsie i" ::: "memory");
}
__attribute__((always_inline)) static inline void dsb(void) {
    __asm volatile("dsb sy" ::: "memory");
}
__attribute__((always_inline)) static inline void wfi(void) {
    __asm volatile("wfi");
}
#endif

#define MAX_CONN 6

static mini_ble_evt_cb_t s_app_cb;
static bool s_initialized;

static struct {
    uint16_t handle;
    uint8_t addr_type;
    uint8_t addr[6];
    bool in_use;
} s_conns[MAX_CONN];

static uint16_t s_mtu = 23;

/* All-zero 16-byte LTK sentinel (no bond key). */
static const uint8_t s_zero_ltk[16] = {0};

static const char s_device_name[] = "KIN Media";

/* Device name passed to mini_ble_init(), copied so the scan response in
 * mini_ble_adv_start() can advertise exactly what the app configured. */
static char s_adv_name[MINI_BLE_ADV_NAME_MAX];
static uint8_t s_adv_name_len;

/* 128-bit KDP service UUID 19b10000-0000-537e-4f6c-d104768a1214, in
 * little-endian wire order (BT Core Spec Vol 3 Part C §11.1). Advertised in
 * the P0 advertising data so scanners can discover the service by UUID. */
const uint8_t mini_ble_adv_uuid128[16] = {
    0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x00, 0x00, 0x00, 0x00, 0xB1, 0x19,
};

/* ---- P2 KDP + Device Information service layout (BLE_MIGRATION.md §1.3,
 * full Cordio parity: Status …1001 + Command …1002 restored per the
 * 2026-08-14 decision reversal). Handles are service_handle + attr index,
 * deterministic for client-side handle caching (BLE_MIGRATION.md risk 3).
 *
 *   KDP service (0x0001, 128-bit 19b10000-0000-537e-4f6c-d104768a1214):
 *     0x0001 primary service declaration
 *     0x0002 Status …1001 characteristic declaration (0x2803)
 *     0x0003 Status …1001 value (read + notify, 4-byte kin_input report)
 *     0x0004 Status …1001 CCCD (0x2902)
 *     0x0005 Command …1002 characteristic declaration (0x2803)
 *     0x0006 Command …1002 value (read + write, 20 B fixed, ENC)
 *     0x0007 KDP chunk …1003 characteristic declaration (0x2803)
 *     0x0008 KDP chunk …1003 value (notify only)   <- mini_ble_kdp_chunk_handle()
 *     0x0009 KDP chunk …1003 CCCD (0x2902)
 *   Device Information service (0x000A, standard 0x180A):
 *     0x000A primary service declaration
 *     0x000B Manufacturer Name declaration
 *     0x000C Manufacturer Name value (0x2A29)
 *     0x000D Model Number declaration
 *     0x000E Model Number value (0x2A24)
 *     0x000F Firmware Revision declaration
 *     0x0010 Firmware Revision value (0x2A26)
 */
#define MINI_BLE_STATUS_HANDLE 0x0003U
#define MINI_BLE_STATUS_CCCD_HANDLE 0x0004U
#define MINI_BLE_COMMAND_HANDLE 0x0006U
#define MINI_BLE_KDP_CHUNK_HANDLE 0x0008U
#define MINI_BLE_KDP_CHUNK_CCCD_HANDLE 0x0009U
#define MINI_BLE_DIS_BASE 0x000AU
#define MINI_BLE_DIS_MANUFACTURER_HANDLE 0x000CU
#define MINI_BLE_DIS_MODEL_HANDLE 0x000EU
#define MINI_BLE_DIS_FIRMWARE_HANDLE 0x0010U

/* KDP characteristic UUIDs 19b10000-1001/-1002/-1003-537e-4f6c-d104768a1214,
 * in the same little-endian wire order as mini_ble_adv_uuid128 (the 128-bit
 * byte order gatt_mini.c serialises for Read By Group Type / Find Info). */
static const uint8_t status_uuid128[16] = {
    0x00, 0x00, 0xB1, 0x19, 0x01, 0x10, 0x7E, 0x53, 0x6C, 0x4F, 0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1,
};
static const uint8_t command_uuid128[16] = {
    0x00, 0x00, 0xB1, 0x19, 0x02, 0x10, 0x7E, 0x53, 0x6C, 0x4F, 0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1,
};
static const uint8_t kdp_chunk_uuid128[16] = {
    0x00, 0x00, 0xB1, 0x19, 0x03, 0x10, 0x7E, 0x53, 0x6C, 0x4F, 0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1,
};

/* The 4-byte kin_input report carried by the Status …1001 characteristic
 * (read side; the app pushes fresh reports via mini_ble_notify). */
static uint8_t s_status_report[4];

static int read_status_report(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    memcpy(buf, s_status_report, sizeof(s_status_report));
    *len = (uint16_t)sizeof(s_status_report);
    return 0;
}

/* Device Information values — same strings as the Cordio image
 * (src/ble_peripheral.c s_device_info) so clients see identical DIS reads
 * across hosts. */
static const char s_dis_manufacturer[] = "Ambiq";
static const char s_dis_model[] = "Apollo510D Lite EVB";
static const char s_dis_firmware[] = "1.0.0";

static int read_dis_value(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    const char *value;
    switch (attr) {
    case MINI_BLE_DIS_MANUFACTURER_HANDLE: /* 0x2A29 */
        value = s_dis_manufacturer;
        break;
    case MINI_BLE_DIS_MODEL_HANDLE: /* 0x2A24 */
        value = s_dis_model;
        break;
    case MINI_BLE_DIS_FIRMWARE_HANDLE: /* 0x2A26 */
        value = s_dis_firmware;
        break;
    default:
        return -1;
    }
    uint16_t n = (uint16_t)strlen(value);
    memcpy(buf, value, n);
    *len = n;
    return 0;
}

/* kdp_stream_set_mtu() lives in the app (src/kdp_stream.c); miniBLE's include
 * paths stop at ports/miniBLE + the transport, so the app header is not
 * reachable here. The signature is forward-declared instead; the definition
 * is linked in with the app (and with the host suite's included kdp sources). */
void kdp_stream_set_mtu(uint16_t att_mtu);

static void mini_ble_on_mtu_changed(uint16_t mtu) {
    /* Keep miniBLE's own MTU in sync with gatt_mini's, surface the change to
     * the application, and resize the KDP stream chunks (parity with
     * src/ble_peripheral.c MTU_UPDATED handling). */
    s_mtu = mtu;
    if (s_app_cb) {
        mini_ble_evt_t evt;
        memset(&evt, 0, sizeof(evt));
        evt.type = MINI_BLE_EVT_MTU_UPDATED;
        evt.value_len = mtu;
        s_app_cb(&evt);
    }
    kdp_stream_set_mtu(mtu);
}
static const smp_config_t s_smp_config = {
    .io_caps = SMP_IO_CAP_NO_INPUT_NO_OUTPUT,
    .oob_flag = 0,
    .auth_req = SMP_AUTH_BOND,
    .max_key_size = 16,
    .init_key_dist = 0x02,
    .resp_key_dist = 0x01 | 0x02,
};

static uint16_t conn_add(uint16_t handle, uint8_t addr_type, const uint8_t *addr) {
    for (int i = 0; i < MAX_CONN; i++) {
        if (!s_conns[i].in_use) {
            s_conns[i].handle = handle;
            s_conns[i].addr_type = addr_type;
            if (addr)
                memcpy(s_conns[i].addr, addr, 6);
            else
                memset(s_conns[i].addr, 0, 6);
            s_conns[i].in_use = true;
            return handle;
        }
    }
    return 0;
}

static void conn_remove(uint16_t handle) {
    for (int i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].in_use && s_conns[i].handle == handle) {
            s_conns[i].in_use = false;
            s_conns[i].addr_type = 0;
            memset(s_conns[i].addr, 0, 6);
            return;
        }
    }
}

/* Fill an app event's peer identity from the connection table. Leaves the
 * event's peer fields zeroed when the handle is unknown (no record to copy). */
static void conn_fill_peer(uint16_t handle, mini_ble_evt_t *evt) {
    for (int i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].in_use && s_conns[i].handle == handle) {
            memcpy(evt->peer_addr, s_conns[i].addr, sizeof(evt->peer_addr));
            evt->peer_addr_type = s_conns[i].addr_type;
            return;
        }
    }
}

static void process_acl_data(uint16_t conn_handle, const uint8_t *data, uint16_t len) {
    if (len < 4)
        return;
    uint16_t l2cap_len = data[0] | (data[1] << 8);
    uint16_t l2cap_cid = data[2] | (data[3] << 8);
    uint16_t payload_len = len - 4;
    if (payload_len > l2cap_len)
        payload_len = l2cap_len;
    const uint8_t *payload = data + 4;

    if (l2cap_cid == 0x0004) {
        gatt_mini_process_acl(conn_handle, payload, payload_len);
    } else if (l2cap_cid == 0x0006) {
        smp_mini_process_pdu(conn_handle, payload, payload_len);
    } else if (l2cap_cid == 0x0001) {
        /* BR/EDR L2CAP signaling */
        l2cap_classic_process_acl(conn_handle, data, len);
    } else if (l2cap_cid == 0x0019) {
        /* AVDTP */
        avdtp_process_data(conn_handle, payload, payload_len);
    } else if (l2cap_cid == 0x0017) {
        /* AVCTP */
        avrcp_target_process_data(conn_handle, payload, payload_len);
    }
}

/* SMP pairing callback -> MINI_BLE_EVT_PAIRING_COMPLETE (status 0 = success). */
static void mini_ble_on_pairing_complete(uint16_t conn, uint8_t status) {
    mini_ble_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = MINI_BLE_EVT_PAIRING_COMPLETE;
    evt.conn_handle = conn;
    evt.status = status;
    conn_fill_peer(conn, &evt);
    if (s_app_cb)
        s_app_cb(&evt);
}

/* CCCD write -> MINI_BLE_EVT_CCC_CHANGED (attr_handle + value_len = value). */
static void mini_ble_on_cccd_changed(uint16_t conn, uint16_t cccd_handle, uint16_t value) {
    mini_ble_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = MINI_BLE_EVT_CCC_CHANGED;
    evt.conn_handle = conn;
    evt.attr_handle = cccd_handle;
    evt.value_len = value;
    conn_fill_peer(conn, &evt);
    if (s_app_cb)
        s_app_cb(&evt);
}

/* HCI Encryption Change 0x08: status(1) + handle(2) + enc_enabled(1).
 * Updates the GATT encryption gate and raises MINI_BLE_EVT_ENCRYPTION_CHANGED
 * (value_len = enabled 0/1, status = the HCI status). */
static void mini_ble_on_encryption_change(uint16_t conn, uint8_t status, uint8_t enabled) {
    bool encrypted = (status == 0 && enabled != 0);
    gatt_mini_set_link_encrypted(conn, encrypted);
    mini_ble_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = MINI_BLE_EVT_ENCRYPTION_CHANGED;
    evt.conn_handle = conn;
    evt.status = status;
    evt.value_len = encrypted ? 1 : 0;
    conn_fill_peer(conn, &evt);
    if (s_app_cb)
        s_app_cb(&evt);
}

static void hci_evt_handler(const uint8_t *evt, uint16_t len) {
    if (len < 1)
        return;
    uint8_t code = evt[0];
    mini_ble_evt_t app_evt;
    memset(&app_evt, 0, sizeof(app_evt));

    switch (code) {
    case HCI_EVT_LE_META: {
        if (len < 2)
            break;
        uint8_t sub = evt[1];
        switch (sub) {
        case HCI_LE_SUBEVT_CONN_COMPLETE:
        case HCI_LE_SUBEVT_ENHANCED_CONN: {
            if (len < 21)
                break;
            uint16_t ch = evt[4] | (evt[5] << 8);
            /* Peer identity: addr_type at evt[6], peer address at
             * evt[7..12] (identical offsets for legacy and enhanced forms). */
            conn_add(ch, evt[6], evt + 7);
            g_mini_ble_health.conn_opens++;
            app_evt.type = MINI_BLE_EVT_CONNECTED;
            app_evt.conn_handle = ch;
            app_evt.peer_addr_type = evt[6];
            memcpy(app_evt.peer_addr, evt + 7, sizeof(app_evt.peer_addr));
            if (s_app_cb)
                s_app_cb(&app_evt);
            /* Connection-parameter parity (P2): request the preferred
             * interval/latency/timeout, 2M PHY and 251-octet data length
             * right after the connection is established. */
            conn_mini_on_connected(ch);
            break;
        }
        case HCI_LE_SUBEVT_LTK_REQUEST: {
            if (len < 15)
                break;
            uint16_t ch = evt[3] | (evt[4] << 8);
            uint8_t ltk[16];
            memset(ltk, 0, sizeof(ltk));
            smp_mini_get_ltk(ch, ltk);
            if (memcmp(ltk, s_zero_ltk, 16) != 0) {
                /* A fresh just-paired LTK (or a key the app already provided
                 * for this connection): answer immediately. */
                hci_le_ltk_reply(ch, ltk);
            } else {
                /* No bond key locally: surface the request; the app answers
                 * via mini_ble_ltk_reply(). */
                app_evt.type = MINI_BLE_EVT_LTK_REQUEST;
                g_mini_ble_health.hci_ltk_req++;
                app_evt.conn_handle = ch;
                conn_fill_peer(ch, &app_evt);
                if (s_app_cb)
                    s_app_cb(&app_evt);
            }
            break;
        }
        default:
            /* Forward unhandled subevents to the SMP and ISO hooks */
            smp_mini_handle_le_meta(sub, evt + 2, len - 2);
            mini_iso_handle_le_meta(sub, evt + 2, len - 2);
            break;
        }
        break;
    }
    case HCI_EVT_DISCONNECT: {
        if (len < 5)
            break;
        uint16_t ch = evt[2] | (evt[3] << 8);
        conn_remove(ch);
        g_mini_ble_health.conn_drops++;
        /* A torn-down link is no longer encrypted: reopen the ENC gates. */
        gatt_mini_set_link_encrypted(ch, false);
        app_evt.type = MINI_BLE_EVT_DISCONNECTED;
        app_evt.conn_handle = ch;
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    /* ---- BR/EDR events ---- */
    case 0x03: { /* Connection Complete */
        if (len < 12)
            break;
        uint8_t status = evt[1];
        uint16_t ch = evt[3] | (evt[4] << 8);
        if (status == 0) {
            conn_add(ch, 0, NULL);
            memcpy(app_evt.bd_addr, evt + 5, 6);
            app_evt.type = MINI_BLE_EVT_BR_EDR_CONNECTED;
            app_evt.conn_handle = ch;
            app_evt.status = status;
            if (s_app_cb)
                s_app_cb(&app_evt);
        }
        break;
    }
    case 0x04: { /* Connection Request */
        if (len < 11)
            break;
        memcpy(app_evt.bd_addr, evt + 1, 6);
        /* Auto-accept: role=0x00 (become slave), allow all packet types */
        hci_accept_connection_request(evt + 1, 0x00);
        app_evt.type = MINI_BLE_EVT_BR_EDR_ACCEPT_REQ;
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x08: { /* Encryption Change: status(1) + handle(2) + enabled(1) */
        if (len < 5)
            break;
        uint16_t ch = evt[2] | (evt[3] << 8);
        mini_ble_on_encryption_change(ch, evt[1], evt[4]);
        break;
    }
    case 0x17: { /* Link Key Request */
        if (len < 7)
            break;
        /* Reply with negative reply (no stored key) — triggers SSP */
        hci_link_key_request_neg_reply(evt + 1);
        app_evt.type = MINI_BLE_EVT_BR_EDR_LINK_KEY_REQ;
        memcpy(app_evt.bd_addr, evt + 1, 6);
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x18: { /* Link Key Notification */
        /* Link key stored by controller */
        break;
    }
    case 0x22: { /* Inquiry Result with RSSI */
        if (len < 15)
            break;
        /* num_responses, bd_addr(6), page_scan_rep, page_scan_period, page_scan_mode,
         * cod(3), clock_offset(2), rssi */
        app_evt.type = MINI_BLE_EVT_BR_EDR_INQUIRY_RESULT;
        memcpy(app_evt.bd_addr, evt + 2, 6);
        app_evt.value_len = evt[1]; /* num_responses */
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x31: { /* IO Capability Request */
        if (len < 7)
            break;
        /* Reply with NoInput/NoOutput (Just Works) */
        hci_io_capability_request_reply(evt + 1, 0x03, 0x00, 0x00);
        app_evt.type = MINI_BLE_EVT_BR_EDR_IO_CAP_REQ;
        memcpy(app_evt.bd_addr, evt + 1, 6);
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x33: { /* User Confirmation Request */
        if (len < 10)
            break;
        /* Auto-confirm (Just Works) */
        hci_user_confirmation_request_reply(evt + 1);
        app_evt.type = MINI_BLE_EVT_BR_EDR_USER_CONFIRM;
        memcpy(app_evt.bd_addr, evt + 1, 6);
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x36: { /* Simple Pairing Complete */
        /* Pairing finished */
        app_evt.type = MINI_BLE_EVT_BR_EDR_PAIRING_COMPLETE;
        if (len >= 8) {
            app_evt.status = evt[1];
            memcpy(app_evt.bd_addr, evt + 2, 6);
        }
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case HCI_EVT_CMD_COMPLETE:
    case HCI_EVT_CMD_STATUS:
        break;
    default:
        /* Anything the demux does not recognize (adv reports, conn/PHY/data
         * updates, num-completed-packets...) is silently dropped here. Count
         * it so the dip can be seen in [BLE-HEALTH] instead of vanishing. */
        g_mini_ble_health.hci_evt_dropped++;
        break;
    }
}

mini_ble_err_t mini_ble_init(const char *device_name, mini_ble_evt_cb_t cb) {
    if (s_initialized)
        return MINI_BLE_OK;
    s_app_cb = cb;

    int ret = radio_mini_init(hci_mini_radio_rx, NULL);
    if (ret != 0)
        return MINI_BLE_ERR_IPC;

    hci_mini_init(hci_evt_handler);
    hci_mini_set_acl_cb(process_acl_data);
    gatt_mini_init();
    /* ATT MTU exchange -> miniBLE s_mtu + MINI_BLE_EVT_MTU_UPDATED event +
     * kdp_stream_set_mtu() (P1 MTU plumbing, BLE_MIGRATION.md §2.15). */
    gatt_mini_set_mtu_cb(mini_ble_on_mtu_changed);
    /* CCCD writes -> MINI_BLE_EVT_CCC_CHANGED (P2). */
    gatt_mini_set_cccd_cb(mini_ble_on_cccd_changed);
    le_audio_services_init();
    mini_cig_init();
    mini_iso_init();
    l2cap_classic_init();
    avdtp_init();
    avrcp_target_init();
    smp_mini_init(&s_smp_config);
    /* Pairing completion/failure -> MINI_BLE_EVT_PAIRING_COMPLETE (P2). */
    smp_mini_set_pairing_cb(mini_ble_on_pairing_complete);

    if (device_name) {
        gatt_mini_set_device_name(device_name);
    } else {
        gatt_mini_set_device_name(s_device_name);
    }
    /* Remember the name for the scan response (mini_ble_adv_start). */
    {
        const char *name = device_name ? device_name : s_device_name;
        s_adv_name_len =
            (uint8_t)(strlen(name) < sizeof(s_adv_name) ? strlen(name) : sizeof(s_adv_name) - 1);
        memcpy(s_adv_name, name, s_adv_name_len);
    }

#if defined(MINI_BLE_HOST_TEST)
    /* Host test: the mock radio cannot answer synchronous command-completes
     * (radio_mini_init resets its injection queue), so the controller
     * bring-up reset/buffer-size handshakes would stall on their timeouts.
     * The mock has no controller state to reset; skip the sync round-trips
     * and keep the async setup commands below. */
#else
    /* Full HCI reset before LE setup: a freshly RSS-booted controller needs
     * the explicit reset to reach a known HCI state before advertising is
     * accepted (parity with the Cordio DM bring-up, which resets first). The
     * reset re-boots the controller firmware (~7 s), hence the 9 s timeout. */
    (void)hci_reset();

    /* After reset, send the Ambiq NVDS vendor command (0xFC80) to persist
     * the controller BD address, LPCLK drift, wakeup times, and sleep
     * configuration.  240-byte payload extracted from the Cordio
     * nvds_data[] static (hci_drv_510L_radio.c).
     *
     * Must run AFTER hci_reset(): the reset clears the controller RAM, and
     * NVDS written before reset would be discarded.  In Cordio's
     * hciCoreResetSequence the equivalent commands (NVDS → LL Feature →
     * TX Power → Reset + BD Address) are sequenced with the BD-address
     * update following the reset, so the controller boots with a valid
     * identity from the start.
     *
     * Without this the controller rejects LE Set Advertising Data (0x2008)
     * and LE Set Scan Response Data (0x2009) with HCI status 0x12 because
     * the HCI dispatcher passes node+0xa (the msg size field, opcode_hi=0x20
     * for LE commands) as the handler payload pointer — the handler reads
     * 0x20 > 0x1f and returns Invalid HCI Command Parameters.  The NVDS
     * handler (vendor opcode) does not run through that dispatch path and
     * succeeds regardless.  After NVDS is stored, the controller uses cached
     * defaults and advertises without needing 0x2008/0x2009. */
    {
        static const uint8_t nvds[240] = {
            0x53, 0x44, 0x56, 0x4e, 0x22, 0x06, 0x06, 0x01, 0x48, 0x88, 0x66, 0x44, 0x02, 0x06,
            0x07, 0x59, 0x06, 0x0d, 0x01, 0xf4, 0x0e, 0x03, 0x20, 0x02, 0x03, 0x20, 0x02, 0x06,
            0x20, 0x02, 0x06, 0x0f, 0x01, 0x06, 0x11, 0x03, 0x01, 0x06, 0x51, 0x01, 0x04, 0x06,
            0x2f, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x01, 0x06, 0x10, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00,
        };
        hci_send_cmd_sync(0xFC80, nvds, sizeof(nvds), NULL, 5000);
        hci_drain_events(HCI_CMD_DRAIN_MS);
    }

    uint8_t evt_mask[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F};
    hci_le_set_event_mask(evt_mask);
    /* Flow control: let the controller drain its command buffer before the
     * next command (see HCI_CMD_DRAIN_MS). */
    hci_drain_events(HCI_CMD_DRAIN_MS);

    hci_le_read_buffer_size(NULL, NULL);
#endif

    /* TEMP workaround (BLE_MIGRATION P2, CM4 dispatcher shift at 0x1f52e):
     * hci_le_set_random_addr (0x2005) is parameter-bearing; the CM4 reads its
     * fields 2 bytes early and the controller never stores our static address
     * (on-air address != CD-prefixed). Skip for now — the controller falls
     * back to its NVDS BD address (set via 0xFC80/0x0C24 at boot).
     * FIXME: remove when the dispatcher fix lands. */
#if !defined(MINI_BLE_SHIFT_WORKAROUND)
    uint8_t random_addr[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xCD};
    hci_le_set_random_addr(random_addr);
    hci_drain_events(HCI_CMD_DRAIN_MS);
#endif

    /* ---- BR/EDR: enable page scan so device is discoverable ---- */
    /* Class of Device: Major Service=Audio, Major Class=Audio/HiFi (0x200428) */
    hci_write_class_of_device(0x200428);
    hci_drain_events(HCI_CMD_DRAIN_MS);
    /* Page scan: interval=0x0800 (1.28s), window=0x0012 (11.25ms) */
    hci_write_page_scan_activity(0x0800, 0x0012);
    hci_drain_events(HCI_CMD_DRAIN_MS);
    /* Enable page scan (bit 1) */
    hci_write_scan_enable(HCI_SCAN_PAGE);
    hci_drain_events(HCI_CMD_DRAIN_MS);

    /* ---- P2 KDP mirror + Device Information services (BLE_MIGRATION.md
     * §1.3, full Cordio parity: Status …1001 read+notify, Command …1002
     * read/write ENC 20 B fixed with echo, KDP chunk …1003 notify). ---- */
    static const gatt_attr_def_t kdp_attrs[] = {
        {0x2800, mini_ble_adv_uuid128, 0x0000, 0, 0, NULL, NULL}, /* 0x0001 */
        {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},                 /* 0x0002 */
        {0x0000, status_uuid128, 0x0000, GATT_PERM_READ | GATT_PERM_NOTIFY, 0, read_status_report,
         NULL},                                                                  /* 0x0003 */
        {0x2902, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL}, /* 0x0004 */
        {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},                                /* 0x0005 */
        {0x0000, command_uuid128, 0x0000,
         GATT_PERM_READ | GATT_PERM_WRITE | GATT_PERM_READ_ENC | GATT_PERM_WRITE_ENC, 20, NULL,
         NULL},                                                                  /* 0x0006 */
        {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},                                /* 0x0007 */
        {0x0000, kdp_chunk_uuid128, 0x0000, GATT_PERM_NOTIFY, 0, NULL, NULL},    /* 0x0008 */
        {0x2902, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL}, /* 0x0009 */
    };
    static gatt_service_t kdp_svc = {
        .service_handle = 0x0001,
        .num_attrs = sizeof(kdp_attrs) / sizeof(kdp_attrs[0]),
        .attrs = kdp_attrs,
    };
    static const gatt_attr_def_t dis_attrs[] = {
        {0x2800, NULL, 0x0000, 0, 0, NULL, NULL},
        {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
        {0x2A29, NULL, 0x0000, GATT_PERM_READ, 0, read_dis_value, NULL},
        {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
        {0x2A24, NULL, 0x0000, GATT_PERM_READ, 0, read_dis_value, NULL},
        {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
        {0x2A26, NULL, 0x0000, GATT_PERM_READ, 0, read_dis_value, NULL},
    };
    static gatt_service_t dis_svc = {
        .service_handle = MINI_BLE_DIS_BASE,
        .num_attrs = sizeof(dis_attrs) / sizeof(dis_attrs[0]),
        .attrs = dis_attrs,
        .service_uuid16 = 0x180A,
    };
    gatt_mini_register_service(&kdp_svc);
    gatt_mini_register_service(&dis_svc);

    s_initialized = true;
    return MINI_BLE_OK;
}

void mini_ble_poll(void) {
    radio_mini_poll();
}

void mini_ble_idle(void) {
    irq_disable();
    if (!radio_mini_work_pending()) {
        dsb();
        wfi();
    }
    irq_enable();
}

bool mini_ble_connected(void) {
    for (int i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].in_use)
            return true;
    }
    return false;
}

uint32_t mini_ble_connection_count(void) {
    uint32_t count = 0;
    for (int i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].in_use)
            count++;
    }
    return count;
}

mini_ble_err_t mini_ble_adv_start(uint16_t interval_ms) {
    uint16_t interval = (interval_ms * 1000) / 625;
    if (interval < 32)
        interval = 32;
    int ret = 0;

    /* Advertising data: flags (LE General Discoverable) + the 128-bit KDP
     * service UUID so the advertisement is discoverable by name and by
     * service.  Cordio parity: zero-padded to 31 bytes (HCI_ADV_DATA_LEN). */
    uint8_t adv_data[31];
    uint8_t adv_len = 0;
    adv_data[adv_len++] = 0x02; /* AD length */
    adv_data[adv_len++] = 0x01; /* AD type: Flags */
    adv_data[adv_len++] = 0x04; /* LE General Discoverable */
    adv_data[adv_len++] = 0x11; /* AD length (1 + 16) */
    adv_data[adv_len++] = 0x07; /* AD type: Complete List of 128-bit Service UUIDs */
    memcpy(&adv_data[adv_len], mini_ble_adv_uuid128, sizeof(mini_ble_adv_uuid128));
    adv_len += (uint8_t)sizeof(mini_ble_adv_uuid128);

    /* TEMP workaround (CM4 dispatcher shift at 0x1f52e): hci_le_set_adv_params
     * (0x2006) is parameter-bearing; the CM4 reads adv_type/channel_map 2 bytes
     * early, so the controller advertises with a garbage (non-connectable) type
     * and host connect attempts time out. Skip it and rely on the controller's
     * default connectable ADV_IND params. FIXME: remove when the dispatcher
     * fix lands. */
#if !defined(MINI_BLE_SHIFT_WORKAROUND)
    ret = hci_le_set_adv_params(interval, interval, 0, 1, 0, NULL, 0x07, 0);
    if (ret != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);
#endif

    /* Pad adv data to exactly 31 bytes with zeros — Cordio parity.
     * Cordio's HciLeSetAdvDataCmd zero-fills to HCI_ADV_DATA_LEN (31)
     * so the HCI param_len is always 32.  1:1 format match. */
    uint8_t padded_adv[31];
    memset(padded_adv, 0, sizeof(padded_adv));
    memcpy(padded_adv, adv_data, adv_len < 31 ? adv_len : 31);
    ret = hci_le_set_adv_data(padded_adv, 31);
    if (ret != 0)
        return MINI_BLE_ERR_HCI;
    /* Flow control between the advertising commands (see HCI_CMD_DRAIN_MS):
     * each one must be acknowledged by the controller before the next is
     * sent, or the burst overflows the controller's HCI command buffer and
     * the trailing commands are dropped (root cause #2). */
    hci_drain_events(HCI_CMD_DRAIN_MS);

    /* Scan response: complete local name, padded to 31 bytes (Cordio parity). */
    if (s_adv_name_len > 0) {
        uint8_t scan_rsp[31];
        memset(scan_rsp, 0, sizeof(scan_rsp));
        scan_rsp[0] = (uint8_t)(s_adv_name_len + 1); /* AD length */
        scan_rsp[1] = 0x09;                          /* AD type: Complete Local Name */
        memcpy(&scan_rsp[2], s_adv_name, s_adv_name_len);
        ret = hci_le_set_scan_rsp_data(scan_rsp, 31);
        if (ret != 0)
            return MINI_BLE_ERR_HCI;
        hci_drain_events(HCI_CMD_DRAIN_MS);
    }

    ret = hci_le_set_adv_enable(true);
    if (ret != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);
    g_mini_ble_health.adv_belief = 1;
    if (s_app_cb) {
        mini_ble_evt_t evt;
        memset(&evt, 0, sizeof(evt));
        evt.type = MINI_BLE_EVT_ADV_STARTED;
        s_app_cb(&evt);
    }
    return MINI_BLE_OK;
}

mini_ble_err_t mini_ble_adv_stop(void) {
    int ret = hci_le_set_adv_enable(false);
    if (ret != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);
    g_mini_ble_health.adv_belief = 0;
    if (s_app_cb) {
        mini_ble_evt_t evt;
        memset(&evt, 0, sizeof(evt));
        evt.type = MINI_BLE_EVT_ADV_STOPPED;
        s_app_cb(&evt);
    }
    return MINI_BLE_OK;
}

uint16_t mini_ble_mtu(void) {
    return s_mtu;
}

mini_ble_err_t mini_ble_notify(uint16_t attr_handle, const uint8_t *data, uint16_t len) {
    for (int i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].in_use) {
            int ret = gatt_mini_send_notify(s_conns[i].handle, attr_handle, data, len);
            if (ret != 0)
                return MINI_BLE_ERR_HCI;
        }
    }
    return (mini_ble_connection_count() > 0) ? MINI_BLE_OK : MINI_BLE_ERR_STATE;
}

mini_ble_err_t mini_ble_write_rsp(uint16_t conn_handle, uint16_t attr_handle, uint8_t status) {
    (void)conn_handle;
    (void)attr_handle;
    (void)status;
    return MINI_BLE_OK;
}

uint16_t mini_ble_kdp_chunk_handle(void) {
    return MINI_BLE_KDP_CHUNK_HANDLE;
}

bool mini_ble_notify_enabled(uint16_t attr_handle) {
    return gatt_mini_cccd_enabled(attr_handle, GATT_CCCD_NOTIFY);
}

int mini_ble_ltk_reply(uint16_t conn_handle, const uint8_t *ltk_or_null) {
    if (ltk_or_null) {
        /* Remember the app-supplied bond LTK so a repeated LTK request on
         * the same connection is answered without the app. */
        smp_mini_set_ltk(conn_handle, ltk_or_null);
        return hci_le_ltk_reply(conn_handle, ltk_or_null);
    }
    return hci_le_ltk_neg_reply(conn_handle);
}
