/* SPDX-License-Identifier: BSD-3-Clause */
#include "miniBLE.h"
#include "avdtp.h"
#include "avrcp_target.h"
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
#define MAX_ATTR_VALUE 64

static mini_ble_evt_cb_t s_app_cb;
static bool s_initialized;

static struct {
    uint16_t handle;
    bool in_use;
} s_conns[MAX_CONN];

static uint16_t s_mtu = 23;

static uint8_t s_status_value[64];
static uint8_t s_command_value[20];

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
static const smp_config_t s_smp_config = {
    .io_caps = SMP_IO_CAP_NO_INPUT_NO_OUTPUT,
    .oob_flag = 0,
    .auth_req = SMP_AUTH_BOND,
    .max_key_size = 16,
    .init_key_dist = 0x02,
    .resp_key_dist = 0x01 | 0x02,
};

static int read_status(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    memcpy(buf, s_status_value, sizeof(s_status_value));
    *len = sizeof(s_status_value);
    return 0;
}

static int write_command(uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len) {
    (void)conn;
    (void)attr;
    if (len > sizeof(s_command_value))
        len = sizeof(s_command_value);
    memcpy(s_command_value, data, len);
    return 0;
}

static uint16_t conn_add(uint16_t handle) {
    for (int i = 0; i < MAX_CONN; i++) {
        if (!s_conns[i].in_use) {
            s_conns[i].handle = handle;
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
            if (len < 24)
                break;
            uint16_t ch = evt[4] | (evt[5] << 8);
            conn_add(ch);
            app_evt.type = MINI_BLE_EVT_CONNECTED;
            app_evt.conn_handle = ch;
            if (s_app_cb)
                s_app_cb(&app_evt);
            break;
        }
        case HCI_LE_SUBEVT_LTK_REQUEST: {
            if (len < 15)
                break;
            uint16_t ch = evt[3] | (evt[4] << 8);
            uint8_t ltk[16];
            memset(ltk, 0, 16);
            smp_mini_set_ltk(ch, ltk);
            hci_le_ltk_reply(ch, ltk);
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
            conn_add(ch);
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
    case 0x08: { /* Encryption Change */
        if (len < 5)
            break;
        /* status, connection_handle(2), encryption_enabled */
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
    default:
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
    le_audio_services_init();
    mini_cig_init();
    mini_iso_init();
    l2cap_classic_init();
    avdtp_init();
    avrcp_target_init();
    smp_mini_init(&s_smp_config);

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
    /* Skip the HCI reset (0x0C03): the controller is already reset after RSS
     * boot + IPC bind, and a raw reset re-boots it (~7 s — measured on the
     * BTDM v1.4.0 controller), which blows any sane sync timeout. The async
     * setup commands below are enough for a freshly booted controller. */
    uint8_t evt_mask[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F};
    hci_le_set_event_mask(evt_mask);

    hci_le_read_buffer_size(NULL, NULL);
#endif

    uint8_t random_addr[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB};
    hci_le_set_random_addr(random_addr);

    /* ---- BR/EDR: enable page scan so device is discoverable ---- */
    /* Class of Device: Major Service=Audio, Major Class=Audio/HiFi (0x200428) */
    hci_write_class_of_device(0x200428);
    /* Page scan: interval=0x0800 (1.28s), window=0x0012 (11.25ms) */
    hci_write_page_scan_activity(0x0800, 0x0012);
    /* Enable page scan (bit 1) */
    hci_write_scan_enable(HCI_SCAN_PAGE);

    static const gatt_attr_def_t attrs[] = {
        {0x2800, NULL, 0x0001, 0, 0, NULL, NULL},
        {0x2803, NULL, 0x0002, 0, 0, NULL, NULL},
        {0x1001, NULL, 0x0003, GATT_PERM_READ | GATT_PERM_NOTIFY, MAX_ATTR_VALUE, read_status,
         NULL},
        {0x2902, NULL, 0x0004, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL},
        {0x2803, NULL, 0x0005, 0, 0, NULL, NULL},
        {0x1002, NULL, 0x0006, GATT_PERM_READ | GATT_PERM_WRITE, sizeof(s_command_value), NULL,
         write_command},
    };
    static gatt_service_t svc = {
        .service_handle = 0x0001,
        .num_attrs = 6,
        .attrs = attrs,
    };
    gatt_mini_register_service(&svc);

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

    /* Advertising data: flags (LE General Discoverable | BR/EDR Not
     * Supported) + the 128-bit KDP service UUID so the advertisement is
     * discoverable by name and by service (gap 2.1 in BLE_MIGRATION.md). */
    uint8_t adv_data[31];
    uint8_t adv_len = 0;
    adv_data[adv_len++] = 0x02; /* AD length */
    adv_data[adv_len++] = 0x01; /* AD type: Flags */
    adv_data[adv_len++] = 0x06; /* LE General Discoverable | BR/EDR Not Supported */
    adv_data[adv_len++] = 0x11; /* AD length (1 + 16) */
    adv_data[adv_len++] = 0x07; /* AD type: Complete List of 128-bit Service UUIDs */
    memcpy(&adv_data[adv_len], mini_ble_adv_uuid128, sizeof(mini_ble_adv_uuid128));
    adv_len += (uint8_t)sizeof(mini_ble_adv_uuid128);

    int ret = hci_le_set_adv_data(adv_data, adv_len);
    if (ret != 0)
        return MINI_BLE_ERR_HCI;

    /* Scan response: complete local name (the name stored by
     * mini_ble_init()). */
    if (s_adv_name_len > 0) {
        uint8_t scan_rsp[MINI_BLE_ADV_NAME_MAX + 2];
        scan_rsp[0] = (uint8_t)(s_adv_name_len + 1); /* AD length */
        scan_rsp[1] = 0x09;                          /* AD type: Complete Local Name */
        memcpy(&scan_rsp[2], s_adv_name, s_adv_name_len);
        ret = hci_le_set_scan_rsp_data(scan_rsp, (uint8_t)(s_adv_name_len + 2));
        if (ret != 0)
            return MINI_BLE_ERR_HCI;
    }

    ret = hci_le_set_adv_params(interval, interval, 0, 0, 0, NULL, 0x07, 0);
    if (ret != 0)
        return MINI_BLE_ERR_HCI;
    ret = hci_le_set_adv_enable(true);
    if (ret != 0)
        return MINI_BLE_ERR_HCI;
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
