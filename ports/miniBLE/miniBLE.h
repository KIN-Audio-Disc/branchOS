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
 * RESYNC_REQUEST, docs/KDP_V2.md §3.4). Stable per the P1 service layout:
 * KDP service at 0x0001, uplink declaration at 0x000A, value at 0x000B.
 * Needed by host tests and any future write-path tooling to pin the handle. */
uint16_t mini_ble_uplink_handle(void);

/* True when the peer has enabled notifications (CCCD notify bit 0x0001) on
 * the characteristic at `attr_handle`. The KDP drain gate: do not consume
 * stream chunks nobody subscribed for. */
bool mini_ble_notify_enabled(uint16_t attr_handle);

#endif
