/* SPDX-License-Identifier: BSD-3-Clause */
/* BLE device identity (names + UUID byte arrays), single-sourced from
 * tools/ble_ids.py (docs/AUDIT_ARCH_DRAFT.md findings F-06/F-07). The miniBLE
 * library's include paths stop at ports/miniBLE + the transport, so this is a
 * relative include into src/ — the same reach the desktop decoder uses
 * (desktop/kdp_decoder.h includes ../src/kdp_protocol_table.inc). */
#include "miniBLE.h"
#include "../src/ble_ids.h"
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
/* PAwR / periodic advertising LE Meta subevents (BTDM v1.4.0 / Core 5.4) */
#define HCI_LE_SUBEVT_PER_ADV_SYNC_LOST 0x10
#define HCI_LE_SUBEVT_PER_ADV_SYNC_EST_V2 0x24
#define HCI_LE_SUBEVT_PER_ADV_REPORT_V2 0x25
#define HCI_LE_SUBEVT_PER_ADV_SUBEVT_DATA_REQ 0x27
#define HCI_LE_SUBEVT_PER_ADV_RSP_REPORT 0x28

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

/* Pending PAwR scanner subevent selection, applied when the controller reports
 * the periodic train sync established (subevent 0x24, status=0). */
static struct {
    bool pending;
    uint16_t per_adv_properties;
    uint8_t num_subevents;
    uint8_t subevents[128];
} s_pawr_sync_cfg;

/* All-zero 16-byte LTK sentinel (no bond key). */
static const uint8_t s_zero_ltk[16] = {0};

static const char s_device_name[] = AP510_BLE_DEVICE_NAME;

/* Device name passed to mini_ble_init(), copied so the scan response in
 * mini_ble_adv_start() can advertise exactly what the app configured. */
static char s_adv_name[MINI_BLE_ADV_NAME_MAX];
static uint8_t s_adv_name_len;

/* 128-bit KDP service UUID, in little-endian wire order (BT Core Spec Vol 3
 * Part C §11.1). Advertised in the P0 advertising data so scanners can
 * discover the service by UUID. Generated from tools/ble_ids.py — the bytes
 * are the byte-reverse of the canonical string. */
const uint8_t mini_ble_adv_uuid128[16] = AP510_BLE_UUID_BYTES_KDP_SERVICE;

/* ---- P2 KDP + Device Information service layout (BLE_MIGRATION.md §1.3,
 * full Cordio parity: Status …1001 + Command …1002 + KDP chunk …1003 +
 * Uplink …1004 — audit finding F-03 closed). Handles are
 * service_handle + attr index, deterministic for client-side handle caching
 * (BLE_MIGRATION.md risk 3).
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
 *     0x000A Uplink …1004 characteristic declaration (0x2803)
 *     0x000B Uplink …1004 value (write + write-no-rsp, 20 B variable, ENC)
 *        <- mini_ble_uplink_handle()
 *   Device Information service (0x000C, standard 0x180A):
 *     0x000C primary service declaration
 *     0x000D Manufacturer Name declaration
 *     0x000E Manufacturer Name value (0x2A29)
 *     0x000F Model Number declaration
 *     0x0010 Model Number value (0x2A24)
 *   (DIS dropped Firmware Revision 0x2A26 when the Uplink …1004 pair grew
 *   the KDP service by two handles: DIS must end at 0x0010 to stay clear of
 *   PACS at 0x0011, which le_audio_services.c pins and is out of scope
 *   here. No client reads 0x2A26 — tools/ble_gatt_test.py reads the
 *   manufacturer only.)
 */
#define MINI_BLE_STATUS_HANDLE 0x0003U
#define MINI_BLE_STATUS_CCCD_HANDLE 0x0004U
#define MINI_BLE_COMMAND_HANDLE 0x0006U
#define MINI_BLE_KDP_CHUNK_HANDLE 0x0008U
#define MINI_BLE_KDP_CHUNK_CCCD_HANDLE 0x0009U
#define MINI_BLE_UPLINK_HANDLE 0x000BU
#define MINI_BLE_DIS_BASE 0x000CU
#define MINI_BLE_DIS_MANUFACTURER_HANDLE 0x000EU
#define MINI_BLE_DIS_MODEL_HANDLE 0x0010U

/* KDP characteristic UUIDs, in the same little-endian wire order as
 * mini_ble_adv_uuid128 (the 128-bit byte order gatt_mini.c serialises for
 * Read By Group Type / Find Info). Generated from tools/ble_ids.py. */
static const uint8_t status_uuid128[16] = AP510_BLE_UUID_BYTES_STATUS;
static const uint8_t command_uuid128[16] = AP510_BLE_UUID_BYTES_COMMAND;
static const uint8_t kdp_chunk_uuid128[16] = AP510_BLE_UUID_BYTES_KDP_CHUNK;
static const uint8_t uplink_uuid128[16] = AP510_BLE_UUID_BYTES_UPLINK;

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

/* Device Information values — the identity generated from src/ble_ids.h and
 * serialised in this port, so clients see identical DIS reads across tools.
 * (Firmware Revision was dropped when the …1004 uplink pair
 * grew the KDP service — see the layout comment above; no client reads it.) */
static const char s_dis_manufacturer[] = "Ambiq";
static const char s_dis_model[] = "Apollo510D Lite EVB";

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
    default:
        return -1;
    }
    uint16_t n = (uint16_t)strlen(value);
    /* Characteristic values are length-prefixed byte strings on the wire:
     * the GATT layer transmits exactly `n` bytes via *len, so the trailing
     * NUL must NOT be copied (a terminator would corrupt the piped value
     * and the DIS reads the GATT test checks). The source being a C string
     * trips bugprone-not-null-terminated-result; the explicit length is the
     * terminator here. */
    memcpy(buf, value, n); /* NOLINT(bugprone-not-null-terminated-result) */
    *len = n;
    return 0;
}

/* kdp_stream_set_mtu() lives in the app (src/kdp_stream.c); miniBLE's include
 * paths stop at ports/miniBLE + the transport, so the app header is not
 * reachable here. The signature is forward-declared instead; the definition
 * is linked in with the app (and with the host suite's included kdp sources). */
void kdp_stream_set_mtu(uint16_t att_mtu);

/* The KDP uplink decoder/apply path (src/kdp_uplink.c) lives in the app
 * for the same reason as kdp_stream_set_mtu; the …1004 write handler below
 * is the one uplink write path and reaches the app layer through these two
 * forward-declared entry points. */
size_t kdp_uplink_message_length(uint8_t opcode);
unsigned int kdp_uplink_apply(const uint8_t *data, size_t length);

/* KDP uplink write (…1004, handle 0x000B): mirror clients send encoder
 * position and button events back to the device (KDP.md §3.4) — the
 * exact byte semantics the bridge/desktop tools encode
 * (tools/kdp_ble_bridge.py, desktop/kdp_decoder.h). The ATT write path does
 * not carry the received length, so the exact message length is derived from
 * the first byte (opcode) via kdp_uplink_message_length() and only that many
 * bytes are
 * applied; an unknown or truncated opcode is dropped, never rejected at the
 * ATT layer (a newer client must not be able to make writes start failing).
 * Both write types ride this one handle — Write Command for ENC_STATE
 * (lossy-ok, high-rate) and Write Request for BTN_EVENT / RESYNC_REQUEST
 * (reliable, ATT-ACKed) — matching the Cordio declaration's WRITE +
 * WRITE_NO_RSP properties. */
static int uplink_write(uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len) {
    (void)conn;
    (void)attr;
    if (data == NULL || len == 0U) {
        return 0;
    }
    const size_t length = kdp_uplink_message_length(data[0]);
    if (length != 0U) {
        (void)kdp_uplink_apply(data, length);
    }
    return 0;
}

uint16_t mini_ble_uplink_handle(void) {
    return MINI_BLE_UPLINK_HANDLE;
}

static void mini_ble_on_mtu_changed(uint16_t mtu) {
    /* Keep miniBLE's own MTU in sync with gatt_mini's, surface the change to
     * the application, and resize the KDP stream chunks (the single MTU_UPDATED
     * handling path). */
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
        /* HIL diagnosis print (MINIBLE_CONNECT_AUDIT §6): proves whether the
         * central's ATT traffic actually reaches the host after connect. */
        printf("[ATT] acl-in len=%u op=%02X\r\n", (unsigned int)payload_len,
               payload_len != 0U ? payload[0] : 0U);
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
    } else if (l2cap_cid == 0x0005) {
        /* LE L2CAP signaling (CID 5): Connection Parameter Update Request
         * (0x12). A central that wants different parameters than its own
         * CONNECT_REQ asks here; being silent times it out and it drops the
         * link right after connect (the observed P2-exit failure). Log the
         * request. A well-formed one is applied via the LL update only when
         * the CM4 dispatcher-shift workaround is compiled in (0x2013 reads
         * parameters 2 bytes early on this controller, see
         * conn_mini_on_connected); otherwise it is cleanly REJECTED so the
         * link keeps the CONNECT_REQ parameters — the central's own
         * proposal — rather than pretending to apply values we cannot. */
        if (payload_len >= 4 && payload[0] == 0x12) {
            const uint8_t id = payload[1];
            const uint16_t imin = (uint16_t)payload[3] | ((uint16_t)payload[4] << 8);
            const uint16_t imax = (uint16_t)payload[5] | ((uint16_t)payload[6] << 8);
            const uint16_t lat = (uint16_t)payload[7] | ((uint16_t)payload[8] << 8);
            const uint16_t to = (uint16_t)payload[9] | ((uint16_t)payload[10] << 8);
            const bool valid = (payload_len >= 11U) && (imin >= 6U) && (imax <= 3200U) &&
                               (imin <= imax) && (lat <= 499U) && (to <= 3200U) &&
                               (to >= imax * 2U);
            printf("[L2CAP] conn-param request id=%u min=%u max=%u lat=%u to=%u %s\r\n",
                   (unsigned int)id, (unsigned int)imin, (unsigned int)imax, (unsigned int)lat,
                   (unsigned int)to, valid ? "valid" : "invalid");
            /* L2CAP frame: len=5, cid=5, code 0x13, id, sig-len 2, result u16. */
            uint8_t frame[9] = {0x05, 0x00, 0x05, 0x00, 0x13, id, 0x02, 0x00, 0x00};
            if (valid) {
#if defined(MINI_BLE_SHIFT_WORKAROUND)
                (void)hci_le_conn_update(conn_handle, imin, imax, lat, to, 0x0000, 0xFFFF);
#else
                printf("[L2CAP] conn-param: workaround off — rejecting (link keeps CONNECT_REQ "
                       "params)\r\n");
                frame[8] = 0x01; /* Rejected */
#endif
            } else {
                frame[8] = 0x01; /* Rejected: malformed / out of range */
            }
            (void)radio_mini_acl_send(conn_handle, frame, sizeof(frame));
        }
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

/* Peer ATT activity -> MINI_BLE_EVT_WRITE / MINI_BLE_EVT_READ. These were
 * never emitted (recovery audit F1b) — gatt_mini now reports successful
 * READ_REQ/WRITE_REQ/WRITE_CMD so the host can observe link activity and
 * the health counters stay honest. Connects the recovery layer's
 * on_link_activity (which only re-arms half-open links; healthy links are
 * disarmed — see ble_recovery.c on_link_healthy). */
static void mini_ble_on_att_activity(uint16_t conn, bool is_read) {
    mini_ble_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = is_read ? MINI_BLE_EVT_READ : MINI_BLE_EVT_WRITE;
    evt.conn_handle = conn;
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
    if (len < 2)
        return;
    /* Every HCI event on this controller is [code][plen][payload...].
     * Normalize once here so no switch arm can confuse the plen byte with
     * the first payload field. */
    const uint8_t code = evt[0];
    const uint8_t *payload = evt + 2;
    const uint16_t plen = (uint16_t)(len - 2U);
    mini_ble_evt_t app_evt;
    memset(&app_evt, 0, sizeof(app_evt));

    switch (code) {
    case HCI_EVT_LE_META: {
        /* HCI event framing is [code][plen][payload...] — for LE Meta the
         * subevent is the FIRST PAYLOAD BYTE at evt[2], not evt[1] (evt[1] is
         * the plen). Before the fix every subevent was read as the plen (0x04-
         * 0x34) and NEVER matched — connections were never registered
         * (observed: controller opens a link, emits Data Length Change / Adv
         * Set Terminated, but the host sees nothing and the link dies). */
        if (plen < 1)
            break;
        uint8_t sub = payload[0];
        switch (sub) {
        case HCI_LE_SUBEVT_CONN_COMPLETE:
        case HCI_LE_SUBEVT_ENHANCED_CONN: {
            if (plen < 19)
                break;
            uint16_t ch = payload[2] | (payload[3] << 8);
            /* Peer identity: addr_type at payload[4], peer address at
             * payload[5..10] (identical offsets for legacy and enhanced
             * forms). */
            conn_add(ch, payload[4], payload + 5);
            g_mini_ble_health.conn_opens++;
            app_evt.type = MINI_BLE_EVT_CONNECTED;
            app_evt.conn_handle = ch;
            app_evt.peer_addr_type = payload[4];
            memcpy(app_evt.peer_addr, payload + 5, sizeof(app_evt.peer_addr));
            if (s_app_cb)
                s_app_cb(&app_evt);
            /* Connection-parameter parity (P2): request the preferred
             * interval/latency/timeout, 2M PHY and 251-octet data length
             * right after the connection is established. */
            conn_mini_on_connected(ch);
            break;
        }
        /* Vendor connection-complete: this controller reports a finished
         * connection as LE Meta subevent 0x29, NOT the standard 0x01 —
         * conn_establish @ 0x25acc builds
         * [sub 0x29][00][handle u16][01][addr_type][addr 6][reserved 6]
         * [.if addr_type bit1: u32+u16 @0x12/0x16][interval u16][latency
         * u16][timeout u16][SCA][FF][u16]. Without this case the connection
         * was never registered (opens=0) and the link died under the peer's
         * supervision timeout. */
        case 0x29: {
            if (plen < 19)
                break;
            uint16_t ch = payload[2] | (payload[3] << 8);
            conn_add(ch, payload[5], payload + 6);
            g_mini_ble_health.conn_opens++;
            app_evt.type = MINI_BLE_EVT_CONNECTED;
            app_evt.conn_handle = ch;
            app_evt.peer_addr_type = payload[5];
            memcpy(app_evt.peer_addr, payload + 6, sizeof(app_evt.peer_addr));
            if (s_app_cb)
                s_app_cb(&app_evt);
            conn_mini_on_connected(ch);
            break;
        }
        /* ---- PAwR / periodic advertising (Core 5.4 + BTDM v1.4.0) ---- */
        case HCI_LE_SUBEVT_PER_ADV_SUBEVT_DATA_REQ: {
            if (plen < 4)
                break;
            app_evt.type = MINI_BLE_EVT_PAWR_DATA_REQUEST;
            app_evt.pawr_adv_handle = payload[1];
            app_evt.pawr_subevent_start = payload[2];
            app_evt.pawr_subevent_count = payload[3];
            if (s_app_cb)
                s_app_cb(&app_evt);
            break;
        }
        case HCI_LE_SUBEVT_PER_ADV_RSP_REPORT: {
            if (plen < 5)
                break;
            uint8_t adv_handle = payload[1];
            uint8_t subevent = payload[2];
            uint8_t tx_status = payload[3];
            uint8_t num_responses = payload[4];
            uint16_t pos = 5;
            for (uint8_t i = 0; i < num_responses; i++) {
                if ((uint16_t)pos + 6U > plen)
                    break;
                int8_t tx_power = (int8_t)payload[pos];
                int8_t rssi = (int8_t)payload[pos + 1];
                uint8_t cte_type = payload[pos + 2];
                uint8_t response_slot = payload[pos + 3];
                uint8_t data_status = payload[pos + 4];
                uint8_t data_len = payload[pos + 5];
                pos = (uint16_t)(pos + 6U);
                if ((uint16_t)pos + data_len > plen)
                    break;
                memset(&app_evt, 0, sizeof(app_evt));
                app_evt.type = MINI_BLE_EVT_PAWR_RESPONSE;
                app_evt.pawr_adv_handle = adv_handle;
                app_evt.pawr_subevent = subevent;
                app_evt.pawr_tx_status = tx_status;
                app_evt.pawr_subevent_count = num_responses;
                app_evt.pawr_tx_power = tx_power;
                app_evt.pawr_rssi = rssi;
                app_evt.pawr_cte_type = cte_type;
                app_evt.pawr_response_slot = response_slot;
                app_evt.pawr_data_status = data_status;
                app_evt.value_len = data_len;
                if (data_len > 0U)
                    memcpy(app_evt.value, payload + pos, data_len);
                if (s_app_cb)
                    s_app_cb(&app_evt);
                pos = (uint16_t)(pos + data_len);
            }
            break;
        }
        case HCI_LE_SUBEVT_PER_ADV_SYNC_EST_V2: {
            /* Cordio BLE 5.4 v2 layout:
             * [sub][status][sync_handle u16][adv_sid][adv_addr_type][addr6]
             * [phy][interval u16][clock_acc][num_subevents][subevent_interval]
             * [response_slot_delay][response_slot_spacing] */
            if (plen < 20)
                break;
            uint8_t status = payload[1];
            uint16_t sync_handle = payload[2] | (payload[3] << 8);
            memset(&app_evt, 0, sizeof(app_evt));
            app_evt.type = MINI_BLE_EVT_PAWR_SYNC_ESTABLISHED;
            app_evt.status = status;
            app_evt.pawr_sync_handle = sync_handle;
            app_evt.peer_addr_type = payload[5];
            memcpy(app_evt.peer_addr, payload + 6, sizeof(app_evt.peer_addr));
            app_evt.pawr_num_subevents = payload[16];
            app_evt.pawr_subevent_interval = payload[17];
            app_evt.pawr_response_slot_delay = payload[18];
            app_evt.pawr_response_slot_spacing = payload[19];
            if (status == 0 && s_pawr_sync_cfg.pending && s_pawr_sync_cfg.num_subevents > 0) {
                hci_le_set_per_sync_subevent(sync_handle, s_pawr_sync_cfg.per_adv_properties,
                                             s_pawr_sync_cfg.num_subevents,
                                             s_pawr_sync_cfg.subevents);
                hci_drain_events(HCI_CMD_DRAIN_MS);
            }
            if (s_app_cb)
                s_app_cb(&app_evt);
            break;
        }
        case HCI_LE_SUBEVT_PER_ADV_REPORT_V2: {
            if (plen < 11)
                break;
            uint16_t sync_handle = payload[1] | (payload[2] << 8);
            int8_t tx_power = (int8_t)payload[3];
            int8_t rssi = (int8_t)payload[4];
            uint8_t cte_type = payload[5];
            uint16_t event_counter = payload[6] | (payload[7] << 8);
            uint8_t subevent = payload[8];
            uint8_t data_status = payload[9];
            uint8_t data_len = payload[10];
            if (plen < 11U + data_len)
                break;
            memset(&app_evt, 0, sizeof(app_evt));
            app_evt.type = MINI_BLE_EVT_PAWR_REPORT;
            app_evt.pawr_sync_handle = sync_handle;
            app_evt.pawr_tx_power = tx_power;
            app_evt.pawr_rssi = rssi;
            app_evt.pawr_cte_type = cte_type;
            app_evt.pawr_event_counter = event_counter;
            app_evt.pawr_subevent = subevent;
            app_evt.pawr_data_status = data_status;
            app_evt.value_len = data_len;
            if (data_len > 0U)
                memcpy(app_evt.value, payload + 11, data_len);
            if (s_app_cb)
                s_app_cb(&app_evt);
            break;
        }
        case HCI_LE_SUBEVT_PER_ADV_SYNC_LOST: {
            if (plen < 3)
                break;
            app_evt.type = MINI_BLE_EVT_PAWR_SYNC_LOST;
            app_evt.pawr_sync_handle = payload[1] | (payload[2] << 8);
            s_pawr_sync_cfg.pending = false;
            if (s_app_cb)
                s_app_cb(&app_evt);
            break;
        }
        case 0x06: /* LE PHY Update — the link switched to a negotiated PHY;
                    * no host-side state to configure (2M capable, §2.8). */
        case 0x05: /* LE Data Length Change — informative only. */
            break;
        case HCI_LE_SUBEVT_LTK_REQUEST: {
            if (plen < 13)
                break;
            uint16_t ch = payload[1] | (payload[2] << 8);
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
            smp_mini_handle_le_meta(sub, payload, plen);
            mini_iso_handle_le_meta(sub, payload, plen);
            break;
        }
        break;
    }
    case HCI_EVT_DISCONNECT: {
        /* Plen-framed like every other event on this controller (cf. the
         * cmd-complete and LE-meta handlers): [code][plen][status][handle
         * u16][reason]. The old parse read the handle at the no-plen
         * offsets (status | handle_lo<<8), so conn_remove always missed and
         * the slot stayed in_use forever — the phantom-connection state the
         * recovery loop self-heals around (MINIBLE_CONNECT_AUDIT F2). */
        if (plen < 4)
            break;
        uint16_t ch = payload[1] | (payload[2] << 8);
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
        if (plen < 10)
            break;
        uint8_t status = payload[0];
        uint16_t ch = payload[2] | (payload[3] << 8);
        if (status == 0) {
            conn_add(ch, 0, NULL);
            memcpy(app_evt.bd_addr, payload + 4, 6);
            app_evt.type = MINI_BLE_EVT_BR_EDR_CONNECTED;
            app_evt.conn_handle = ch;
            app_evt.status = status;
            if (s_app_cb)
                s_app_cb(&app_evt);
        }
        break;
    }
    case 0x04: { /* Connection Request */
        if (plen < 6)
            break;
        memcpy(app_evt.bd_addr, payload, 6);
        /* Auto-accept: role=0x00 (become slave), allow all packet types */
        hci_accept_connection_request(payload, 0x00);
        app_evt.type = MINI_BLE_EVT_BR_EDR_ACCEPT_REQ;
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x08: { /* Encryption Change: status(1) + handle(2) + enabled(1) */
        if (plen < 4)
            break;
        uint16_t ch = payload[1] | (payload[2] << 8);
        mini_ble_on_encryption_change(ch, payload[0], payload[3]);
        break;
    }
    case 0x17: { /* Link Key Request */
        if (plen < 6)
            break;
        /* Reply with negative reply (no stored key) — triggers SSP */
        hci_link_key_request_neg_reply(payload);
        app_evt.type = MINI_BLE_EVT_BR_EDR_LINK_KEY_REQ;
        memcpy(app_evt.bd_addr, payload, 6);
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x18: { /* Link Key Notification */
        /* Link key stored by controller */
        break;
    }
    case 0x22: { /* Inquiry Result with RSSI */
        if (plen < 13)
            break;
        /* num_responses, bd_addr(6), page_scan_rep, page_scan_period, page_scan_mode,
         * cod(3), clock_offset(2), rssi */
        app_evt.type = MINI_BLE_EVT_BR_EDR_INQUIRY_RESULT;
        memcpy(app_evt.bd_addr, payload + 1, 6);
        app_evt.value_len = payload[0]; /* num_responses */
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x31: { /* IO Capability Request */
        if (plen < 6)
            break;
        /* Reply with NoInput/NoOutput (Just Works) */
        hci_io_capability_request_reply(payload, 0x03, 0x00, 0x00);
        app_evt.type = MINI_BLE_EVT_BR_EDR_IO_CAP_REQ;
        memcpy(app_evt.bd_addr, payload, 6);
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x33: { /* User Confirmation Request */
        if (plen < 6)
            break;
        /* Auto-confirm (Just Works) */
        hci_user_confirmation_request_reply(payload);
        app_evt.type = MINI_BLE_EVT_BR_EDR_USER_CONFIRM;
        memcpy(app_evt.bd_addr, payload, 6);
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case 0x36: { /* Simple Pairing Complete */
        /* Pairing finished */
        app_evt.type = MINI_BLE_EVT_BR_EDR_PAIRING_COMPLETE;
        if (plen >= 7) {
            app_evt.status = payload[0];
            memcpy(app_evt.bd_addr, payload + 1, 6);
        }
        if (s_app_cb)
            s_app_cb(&app_evt);
        break;
    }
    case HCI_EVT_CMD_COMPLETE:
    case HCI_EVT_CMD_STATUS:
    case 0x13: /* HCI Num Completed Packets: transport-level TX completion
                * report; the SHM ring is the flow control. Expected on any
                * active link — not an error. */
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
    /* Reset connection/health state on every call (a re-init after a
     * previous session must not inherit stale connections). */
    memset((void *)s_conns, 0, sizeof(s_conns));
    memset((void *)&g_mini_ble_health, 0, sizeof(g_mini_ble_health));
    if (s_initialized)
        return MINI_BLE_OK;
    s_app_cb = cb;

    int ret = radio_mini_init(hci_mini_radio_rx, NULL);
    if (ret != 0) {
        printf("[DIAG] miniBLE init radio_mini_init failed ret=%d enum=%d\r\n", ret,
               (int)MINI_BLE_ERR_IPC);
        return MINI_BLE_ERR_IPC;
    }

    hci_mini_init(hci_evt_handler);
    hci_mini_set_acl_cb(process_acl_data);
    gatt_mini_init();
    /* ATT MTU exchange -> miniBLE s_mtu + MINI_BLE_EVT_MTU_UPDATED event +
     * kdp_stream_set_mtu() (P1 MTU plumbing, BLE_MIGRATION.md §2.15). */
    gatt_mini_set_mtu_cb(mini_ble_on_mtu_changed);
    /* CCCD writes -> MINI_BLE_EVT_CCC_CHANGED (P2). */
    gatt_mini_set_cccd_cb(mini_ble_on_cccd_changed);
    /* Peer ATT traffic -> MINI_BLE_EVT_WRITE/READ (recovery F1b closure). */
    gatt_mini_set_activity_cb(mini_ble_on_att_activity);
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

    /* Cordio-parity identity: the working stack (ns_ble/DM) never programs a
     * random address — it advertises its PUBLIC BD address from the NVDS
     * identity (set via the 0xFC80 blob we send at boot). miniBLE previously
     * sent a 0x2005 static-random address here; that divergence left the
     * controller's stored random address garbage. Removed for parity. */

    /* Vendor BD-address set (0xFC81): pins a specific PUBLIC address at the
     * exact source the ADV PDU builder reads (vendor_set_bd_addr_cfg @ 0x49e00
     * → LL env +0x24c). A fresh identity defeats stale per-address connection
     * caches on the peer (CoreBluetooth keys on the BD address); switching it
     * makes the device connectable-clean again after an abort loop. This is
     * the same mechanism the Ambiq stack uses for OTA/identity management. */
    {
        /* LSB rotates per boot so each power-cycle presents a fresh identity
         * to the peer (CoreBluetooth keys on the BD address and, after a
         * failed connect loop, refuses to re-run discovery for a cached
         * identity). Base 00:1A:7D is the Ambiq OUI; entropy comes from the
         * controller's own hci_le_rand (0x2017, no params — immune to the
         * dispatcher issue). Host tests see the mock's deterministic zeros. */
        uint8_t bd_addr[6] = {0x00, 0x1A, 0x7D, 0xDA, 0x71, 0x99};
        uint8_t rnd[8] = {0};
        (void)hci_le_rand(rnd);
        bd_addr[5] ^= rnd[0];
        hci_send_cmd(0xFC81, bd_addr, 6);
        hci_drain_events(HCI_CMD_DRAIN_MS);
    }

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
     * read/write ENC 20 B fixed with echo, KDP chunk …1003 notify, Uplink
     * …1004 write/write-no-rsp — audit finding F-03). ---- */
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
        {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},                                /* 0x000A */
        {0x0000, uplink_uuid128, 0x0000, GATT_PERM_WRITE | GATT_PERM_WRITE_ENC, 20, NULL,
         uplink_write}, /* 0x000B */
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
    };
    static gatt_service_t dis_svc = {
        .service_handle = MINI_BLE_DIS_BASE,
        .num_attrs = sizeof(dis_attrs) / sizeof(dis_attrs[0]),
        .attrs = dis_attrs,
        .service_uuid16 = 0x180A,
    };
    gatt_mini_register_service(&kdp_svc);
    gatt_mini_register_service(&dis_svc);
    /* Register the LE Audio (16-bit) services AFTER the 128-bit KDP service:
     * the Read-By-Group-Type builder emits one element size per response and
     * breaks at a size change — with PACS/ASCS registered first, the 16-bit
     * PACS pinned elem_size and the builder dropped KDP+DIS from discovery. */
    le_audio_services_init();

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

mini_ble_err_t mini_ble_force_disconnect(void) {
    for (int i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].in_use) {
            (void)hci_disconnect(s_conns[i].handle, 0x13U); /* Remote User Terminated */
        }
    }
    return MINI_BLE_OK;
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

    /* Cordio-parity advertising parameters (reference: dm_adv_leg.c dmAdvConfig
     * + dm_adv.c DM_ADDR_PUBLIC default): connectable undirected (type 0),
     * own_addr_type 0 (PUBLIC — the NVDS BD address, like the working stack;
     * miniBLE previously sent own_addr_type=1 RANDOM, which left the controller
     * unable to form a connectable ADV PDU), all channels, no filter. This
     * frame is byte-identical in shape to what the working Cordio image sends. */
    ret = hci_le_set_adv_params(interval, interval, 0, 0, 0, NULL, 0x07, 0);
    if (ret != 0) {
        printf("[DIAG] miniBLE adv_start hci_le_set_adv_params failed ret=%d enum=%d\r\n", ret,
               (int)MINI_BLE_ERR_HCI);
        return MINI_BLE_ERR_HCI;
    }
    hci_drain_events(HCI_CMD_DRAIN_MS);

    /* Pad adv data to exactly 31 bytes with zeros — Cordio parity.
     * Cordio's HciLeSetAdvDataCmd zero-fills to HCI_ADV_DATA_LEN (31)
     * so the HCI param_len is always 32.  1:1 format match. */
    uint8_t padded_adv[31];
    memset(padded_adv, 0, sizeof(padded_adv));
    memcpy(padded_adv, adv_data, adv_len < 31 ? adv_len : 31);
    ret = hci_le_set_adv_data(padded_adv, 31);
    if (ret != 0) {
        printf("[DIAG] miniBLE adv_start hci_le_set_adv_data failed ret=%d enum=%d\r\n", ret,
               (int)MINI_BLE_ERR_HCI);
        return MINI_BLE_ERR_HCI;
    }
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
        if (ret != 0) {
            printf("[DIAG] miniBLE adv_start hci_le_set_scan_rsp_data failed ret=%d enum=%d\r\n",
                   ret, (int)MINI_BLE_ERR_HCI);
            return MINI_BLE_ERR_HCI;
        }
        hci_drain_events(HCI_CMD_DRAIN_MS);
    }

    ret = hci_le_set_adv_enable(true);
    if (ret != 0) {
        printf("[DIAG] miniBLE adv_start hci_le_set_adv_enable failed ret=%d enum=%d\r\n", ret,
               (int)MINI_BLE_ERR_HCI);
        return MINI_BLE_ERR_HCI;
    }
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

/* =====================================================================
 * PAwR host helpers
 * ===================================================================== */

mini_ble_err_t mini_ble_pawr_advertise_start(const mini_ble_pawr_config_t *cfg,
                                             const uint8_t *adv_data, uint8_t adv_len) {
    if (cfg == NULL || cfg->adv_handle > 0xEFU || cfg->adv_sid > 15U || cfg->num_subevents == 0U ||
        cfg->num_subevents > 128U || (adv_len > 0U && adv_data == NULL)) {
        return MINI_BLE_ERR_PARAM;
    }
    if (adv_len > 251U)
        adv_len = 251U;

    hci_le_ext_adv_params_t ext;
    memset(&ext, 0, sizeof(ext));
    ext.adv_handle = cfg->adv_handle;
    ext.adv_event_properties = 0; /* non-connectable, non-scannable, undirected */
    ext.primary_adv_interval_min = cfg->ext_interval_min;
    ext.primary_adv_interval_max = cfg->ext_interval_max;
    ext.primary_adv_channel_map = 0x07;
    ext.own_address_type = cfg->own_address_type;
    ext.adv_tx_power = 127;  /* no preference */
    ext.primary_adv_phy = 1; /* LE 1M */
    ext.secondary_adv_phy = (cfg->secondary_phy == 2U) ? 2U : 1U;
    ext.adv_sid = cfg->adv_sid;
    if (hci_le_set_ext_adv_params(&ext) != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);

    if (adv_len > 0U) {
        if (hci_le_set_ext_adv_data(cfg->adv_handle, 0x03 /* complete */, 0x00, adv_data,
                                    adv_len) != 0)
            return MINI_BLE_ERR_HCI;
        hci_drain_events(HCI_CMD_DRAIN_MS);
    }

    hci_le_pawr_params_t p;
    memset(&p, 0, sizeof(p));
    p.adv_handle = cfg->adv_handle;
    p.interval_min = cfg->periodic_interval_min;
    p.interval_max = cfg->periodic_interval_max;
    p.adv_properties = cfg->periodic_properties;
    p.num_subevents = cfg->num_subevents;
    p.subevent_interval = cfg->subevent_interval;
    p.response_slot_delay = cfg->response_slot_delay;
    p.response_slot_spacing = cfg->response_slot_spacing;
    p.num_response_slots = cfg->num_response_slots;
    if (hci_le_set_per_adv_params_v2(&p) != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);

    if (adv_len > 0U) {
        if (hci_le_set_periodic_adv_data(cfg->adv_handle, 0x03, adv_data, adv_len) != 0)
            return MINI_BLE_ERR_HCI;
        hci_drain_events(HCI_CMD_DRAIN_MS);
    }

    hci_le_ext_adv_set_t set;
    memset(&set, 0, sizeof(set));
    set.adv_handle = cfg->adv_handle;
    if (hci_le_set_ext_adv_enable(1, 1, &set) != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);

    if (hci_le_set_periodic_adv_enable(1, cfg->adv_handle) != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);
    g_mini_ble_health.adv_belief = 1;
    return MINI_BLE_OK;
}

mini_ble_err_t mini_ble_pawr_advertise_stop(uint8_t adv_handle) {
    if (adv_handle > 0xEFU)
        return MINI_BLE_ERR_PARAM;
    if (hci_le_set_periodic_adv_enable(0, adv_handle) != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);
    hci_le_ext_adv_set_t set;
    memset(&set, 0, sizeof(set));
    set.adv_handle = adv_handle;
    if (hci_le_set_ext_adv_enable(0, 1, &set) != 0)
        return MINI_BLE_ERR_HCI;
    hci_drain_events(HCI_CMD_DRAIN_MS);
    g_mini_ble_health.adv_belief = 0;
    return MINI_BLE_OK;
}

mini_ble_err_t mini_ble_pawr_set_subevent_data(uint8_t adv_handle, uint8_t num_subevents,
                                               const mini_ble_pawr_subevent_t *entries) {
    if (num_subevents == 0U || num_subevents > 15U || entries == NULL)
        return MINI_BLE_ERR_PARAM;
    hci_le_pawr_subevent_data_t hci[15];
    memset(hci, 0, sizeof(hci));
    for (uint8_t i = 0; i < num_subevents; i++) {
        hci[i].subevent = entries[i].subevent;
        hci[i].response_slot_start = entries[i].response_slot_start;
        hci[i].response_slot_count = entries[i].response_slot_count;
        hci[i].data_len = entries[i].data_len;
        hci[i].data = entries[i].data;
    }
    if (hci_le_set_per_adv_subevent_data(adv_handle, num_subevents, hci) != 0)
        return MINI_BLE_ERR_HCI;
    return MINI_BLE_OK;
}

mini_ble_err_t mini_ble_pawr_sync_start(uint8_t options, uint8_t adv_sid, uint8_t adv_addr_type,
                                        const uint8_t *adv_addr, uint16_t skip,
                                        uint16_t sync_timeout, uint16_t per_adv_properties,
                                        const uint8_t *subevents, uint8_t num_subevents) {
    if (adv_addr == NULL || adv_sid > 15U || adv_addr_type > 1U || num_subevents > 127U ||
        (num_subevents > 0U && subevents == NULL)) {
        return MINI_BLE_ERR_PARAM;
    }
    memset(&s_pawr_sync_cfg, 0, sizeof(s_pawr_sync_cfg));
    s_pawr_sync_cfg.per_adv_properties = per_adv_properties;
    s_pawr_sync_cfg.num_subevents = num_subevents;
    if (num_subevents > 0U)
        memcpy(s_pawr_sync_cfg.subevents, subevents, num_subevents);
    s_pawr_sync_cfg.pending = true;
    if (hci_le_periodic_adv_create_sync(options, adv_sid, adv_addr_type, adv_addr, skip,
                                        sync_timeout, 0) != 0) {
        s_pawr_sync_cfg.pending = false;
        return MINI_BLE_ERR_HCI;
    }
    return MINI_BLE_OK;
}

mini_ble_err_t mini_ble_pawr_sync_stop(uint16_t sync_handle) {
    if (sync_handle > 0x0EFFU)
        return MINI_BLE_ERR_PARAM;
    if (hci_le_periodic_adv_terminate_sync(sync_handle) != 0)
        return MINI_BLE_ERR_HCI;
    s_pawr_sync_cfg.pending = false;
    return MINI_BLE_OK;
}

mini_ble_err_t mini_ble_pawr_respond(uint16_t sync_handle, uint16_t request_event,
                                     uint8_t request_subevent, uint8_t response_subevent,
                                     uint8_t response_slot, const uint8_t *data, uint8_t data_len) {
    if (hci_le_set_per_adv_response_data(sync_handle, request_event, request_subevent,
                                         response_subevent, response_slot, data, data_len) != 0)
        return MINI_BLE_ERR_HCI;
    return MINI_BLE_OK;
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
