/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef MINI_BLE_H
#define MINI_BLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* TEMP (P2, CMS dispatcher shift @0x1f52e): when defined, conn_mini_on_connected
 * skips the parameter-bearing 0x2013/0x2032/0x2022 drive — their fields are
 * read 2 bytes early by the controller. Advertising was moved to Cordio-parity
 * framing (own_addr PUBLIC, no random-addr command) and is no longer gated on
 * this. FIXME: remove once the conn-param framing matches the working stack. */
#define MINI_BLE_SHIFT_WORKAROUND 1

#define MINI_BLE_ADV_NAME_MAX 32
#define MINI_BLE_MTU_DEFAULT 23
#define MINI_BLE_MTU_MAX 247
#define MINI_BLE_CONN_MAX 6

/* 128-bit KDP service UUID advertised in the P0 advertising data
 * (19b10000-0000-537e-4f6c-d104768a1214), little-endian wire order. */
extern const uint8_t mini_ble_adv_uuid128[16];

typedef enum {
    MINI_BLE_OK = 0,
    MINI_BLE_ERR_HCI = -1,
    MINI_BLE_ERR_IPC = -2,
    MINI_BLE_ERR_PARAM = -3,
    MINI_BLE_ERR_TIMEOUT = -4,
    MINI_BLE_ERR_NOMEM = -5,
    MINI_BLE_ERR_STATE = -6,
} mini_ble_err_t;

typedef enum {
    MINI_BLE_EVT_CONNECTED,
    MINI_BLE_EVT_DISCONNECTED,
    MINI_BLE_EVT_ADV_STARTED,
    MINI_BLE_EVT_ADV_STOPPED,
    MINI_BLE_EVT_MTU_UPDATED,
    MINI_BLE_EVT_WRITE,
    MINI_BLE_EVT_READ,
    /* P2 security/pairing events */
    MINI_BLE_EVT_PAIRING_COMPLETE,   /* status = 0 on success, SMP_ERR_* on failure */
    MINI_BLE_EVT_ENCRYPTION_CHANGED, /* value_len = 1 when the link is now encrypted */
    MINI_BLE_EVT_LTK_REQUEST,        /* app answers via mini_ble_ltk_reply() */
    MINI_BLE_EVT_CCC_CHANGED,        /* attr_handle + value_len = new CCCD value */
    /* BR/EDR events */
    MINI_BLE_EVT_BR_EDR_CONNECTED,
    MINI_BLE_EVT_BR_EDR_ACCEPT_REQ,
    MINI_BLE_EVT_BR_EDR_LINK_KEY_REQ,
    MINI_BLE_EVT_BR_EDR_IO_CAP_REQ,
    MINI_BLE_EVT_BR_EDR_USER_CONFIRM,
    MINI_BLE_EVT_BR_EDR_PAIRING_COMPLETE,
    MINI_BLE_EVT_BR_EDR_INQUIRY_RESULT,
    /* PAwR (BLE 5.4 Periodic Advertising with Responses) */
    MINI_BLE_EVT_PAWR_DATA_REQUEST,
    MINI_BLE_EVT_PAWR_RESPONSE,
    MINI_BLE_EVT_PAWR_SYNC_ESTABLISHED,
    MINI_BLE_EVT_PAWR_REPORT,
    MINI_BLE_EVT_PAWR_SYNC_LOST,
} mini_ble_evt_type_t;

typedef struct {
    mini_ble_evt_type_t type;
    uint16_t conn_handle;
    uint16_t attr_handle;
    uint16_t value_len;
    uint8_t value[MINI_BLE_MTU_MAX];
    uint8_t status;
    uint8_t bd_addr[6];     /* BR/EDR peer address */
    uint8_t peer_addr[6];   /* LE peer identity address (LE events) */
    uint8_t peer_addr_type; /* LE peer address type (0 = public, 1 = random) */
    /* PAwR fields (appended; existing offsets unchanged) */
    uint16_t pawr_sync_handle;
    uint16_t pawr_event_counter;
    uint8_t pawr_adv_handle;
    uint8_t pawr_subevent;
    uint8_t pawr_subevent_start;
    uint8_t pawr_subevent_count;
    uint8_t pawr_tx_status;
    uint8_t pawr_response_slot;
    uint8_t pawr_data_status;
    uint8_t pawr_cte_type;
    uint8_t pawr_num_responses;
    uint8_t pawr_num_subevents;
    uint8_t pawr_subevent_interval;
    uint8_t pawr_response_slot_delay;
    uint8_t pawr_response_slot_spacing;
    int8_t pawr_tx_power;
    int8_t pawr_rssi;
} mini_ble_evt_t;

/* For MINI_BLE_EVT_MTU_UPDATED, value_len carries the negotiated ATT MTU. */

typedef void (*mini_ble_evt_cb_t)(const mini_ble_evt_t *evt);

mini_ble_err_t mini_ble_init(const char *device_name, mini_ble_evt_cb_t cb);
void mini_ble_poll(void);
void mini_ble_idle(void);
bool mini_ble_connected(void);
uint32_t mini_ble_connection_count(void);

mini_ble_err_t mini_ble_adv_start(uint16_t interval_ms);
mini_ble_err_t mini_ble_adv_stop(void);

uint16_t mini_ble_mtu(void);
mini_ble_err_t mini_ble_notify(uint16_t attr_handle, const uint8_t *data, uint16_t len);
mini_ble_err_t mini_ble_write_rsp(uint16_t conn_handle, uint16_t attr_handle, uint8_t status);

/* Answer an HCI LE LTK Request surfaced as MINI_BLE_EVT_LTK_REQUEST: pass
 * the stored bond LTK (16 bytes) to encrypt with it, or NULL to send the
 * negative reply (no key available). */
int mini_ble_ltk_reply(uint16_t conn_handle, const uint8_t *ltk_or_null);

/* The attribute handle of the KDP chunk characteristic value (the
 * notification target for kdp_stream chunks). Stable per the P1 service
 * layout: KDP service at 0x0001, value at service_handle + 2. */
uint16_t mini_ble_kdp_chunk_handle(void);

/* Force-teardown every open link (HCI Disconnect on each tracked handle).
 * The recovery path (src/ble_recovery.c CONN_STALE watchdog) re-arms
 * advertising around a half-open connection that the controller never
 * reported closed; advertising alone leaves the single connection slot
 * occupied, so new connects hang until a power cycle. This frees the slot
 * (the DISCONNECT COMPLETE handler runs conn_remove + raises
 * MINI_BLE_EVT_DISCONNECTED, which the app host already handles). Returns
 * MINI_BLE_OK always; the controller's disconnect is asynchronous. */
mini_ble_err_t mini_ble_force_disconnect(void);

/* The attribute handle of the KDP uplink …1004 characteristic value (the
 * write target for mirror-client input: ENC_STATE / BTN_EVENT /
 * RESYNC_REQUEST, docs/KDP.md §3.4). Stable per the P1 service layout:
 * KDP service at 0x0001, uplink declaration at 0x000A, value at 0x000B.
 * Needed by host tests and any future write-path tooling to pin the handle. */
uint16_t mini_ble_uplink_handle(void);

/* True when the peer has enabled notifications (CCCD notify bit 0x0001) on
 * the characteristic at `attr_handle`. The KDP drain gate: do not consume
 * stream chunks nobody subscribed for. */
bool mini_ble_notify_enabled(uint16_t attr_handle);

/* =====================================================================
 * PAwR — BLE 5.4 Periodic Advertising with Responses.
 *
 * Installed BTDM v1.4.0 supports both roles: feature bits 43 (advertiser)
 * and 44 (scanner) are set (raw feature byte 5 = 0x19) and opcodes
 * 0x2082-0x2086 dispatch to the PAwR handlers. A device can run a
 * periodic train carrying subevent data and receive responses, or sync
 * to a peer's train and answer in a response slot.
 * ===================================================================== */

typedef struct {
    uint8_t adv_handle;        /* 0x00..0xEF */
    uint8_t adv_sid;           /* 0..15 */
    uint16_t ext_interval_min; /* extended adv interval, 0.625 ms units */
    uint16_t ext_interval_max;
    uint16_t periodic_interval_min; /* periodic adv interval, 1.25 ms units */
    uint16_t periodic_interval_max;
    uint16_t periodic_properties;  /* bit6 = include TxPower; 0 for KIN */
    uint8_t num_subevents;         /* 1..128 */
    uint8_t subevent_interval;     /* 1.25 ms units, min 6 */
    uint8_t response_slot_delay;   /* 1.25 ms units, min 1 */
    uint8_t response_slot_spacing; /* 0.125 ms units, min 2 */
    uint8_t num_response_slots;    /* 1..255 */
    uint8_t own_address_type;      /* 0 public, 1 random */
    uint8_t secondary_phy;         /* 1 = LE 1M, 2 = LE 2M */
} mini_ble_pawr_config_t;

typedef struct {
    uint8_t subevent;
    uint8_t response_slot_start;
    uint8_t response_slot_count;
    uint8_t data_len; /* <= 31 for kin-streetpass/1; <= 251 protocol */
    const uint8_t *data;
} mini_ble_pawr_subevent_t;

/* Configure an extended advertising set + PAwR periodic train and start it.
 * The periodic data mirrors adv_data; subevent data is supplied in answer to
 * MINI_BLE_EVT_PAWR_DATA_REQUEST (or proactively via set_subevent_data). */
mini_ble_err_t mini_ble_pawr_advertise_start(const mini_ble_pawr_config_t *cfg,
                                             const uint8_t *adv_data, uint8_t adv_len);
mini_ble_err_t mini_ble_pawr_advertise_stop(uint8_t adv_handle);
mini_ble_err_t mini_ble_pawr_set_subevent_data(uint8_t adv_handle, uint8_t num_subevents,
                                               const mini_ble_pawr_subevent_t *entries);

/* Scanner role: create periodic sync and select subevents. The subevent list
 * is remembered and sent with HCI LE Set Periodic Sync Subevent when the
 * controller reports MINI_BLE_EVT_PAWR_SYNC_ESTABLISHED(status=0). */
mini_ble_err_t mini_ble_pawr_sync_start(uint8_t options, uint8_t adv_sid, uint8_t adv_addr_type,
                                        const uint8_t *adv_addr, uint16_t skip,
                                        uint16_t sync_timeout, uint16_t per_adv_properties,
                                        const uint8_t *subevents, uint8_t num_subevents);
mini_ble_err_t mini_ble_pawr_sync_stop(uint16_t sync_handle);
mini_ble_err_t mini_ble_pawr_respond(uint16_t sync_handle, uint16_t request_event,
                                     uint8_t request_subevent, uint8_t response_subevent,
                                     uint8_t response_slot, const uint8_t *data, uint8_t data_len);

#endif
