/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef GATT_MINI_H
#define GATT_MINI_H

#include <stdbool.h>
#include <stdint.h>

#define GATT_PERM_READ 0x01
#define GATT_PERM_WRITE 0x02
#define GATT_PERM_NOTIFY 0x04
#define GATT_PERM_READ_ENC 0x08
#define GATT_PERM_WRITE_ENC 0x10

/* Client Characteristic Configuration Descriptor (0x2902) value bits. */
#define GATT_CCCD_NOTIFY 0x0001
#define GATT_CCCD_INDICATE 0x0002

#define GATT_UUID_PRIMARY_SERVICE 0x2800
#define GATT_UUID_SECONDARY_SERVICE 0x2801
#define GATT_UUID_INCLUDE 0x2802
#define GATT_UUID_CHAR_DECL 0x2803
#define GATT_UUID_CLIENT_CHAR_CFG 0x2902
#define GATT_UUID_DEVICE_NAME 0x2A00
#define GATT_UUID_APPEARANCE 0x2A01
#define GATT_UUID_CHAR_AGG_FORMAT 0x2905

typedef int (*gatt_read_cb_t)(uint16_t conn_handle, uint16_t attr_handle, uint8_t *buf,
                              uint16_t *len);
typedef int (*gatt_write_cb_t)(uint16_t conn_handle, uint16_t attr_handle, const uint8_t *data,
                               uint16_t len);

typedef struct {
    uint16_t uuid;
    const uint8_t *uuid128; /* 128-bit UUID (little-endian GATT order) when set; overrides uuid */
    uint16_t handle;
    uint8_t permissions;
    uint16_t value_alloc;
    gatt_read_cb_t read_cb;
    gatt_write_cb_t write_cb;
} gatt_attr_def_t;

typedef struct {
    uint16_t service_handle;
    uint16_t num_attrs;
    const gatt_attr_def_t *attrs;
    bool advertising;
    uint16_t adv_interval_ms;
    /* 16-bit service UUID for discovery (Read By Group Type). When 0 and
     * the declaration attr carries no uuid128, the legacy generic UUID
     * (0x0018) is reported — set this to advertise standard services
     * such as PACS (0x1850) / ASCS (0x184E). */
    uint16_t service_uuid16;
} gatt_service_t;

void gatt_mini_init(void);
void gatt_mini_register_service(gatt_service_t *svc);
void gatt_mini_set_device_name(const char *name);

/* Track whether the link for `conn_handle` is encrypted (driven by the HCI
 * Encryption Change event). The ATT permission gate consults this for
 * GATT_PERM_READ_ENC / GATT_PERM_WRITE_ENC attributes. */
void gatt_mini_set_link_encrypted(uint16_t conn_handle, bool encrypted);

/* Register a callback invoked after a client writes a CCCD (0x2902)
 * attribute: cb(conn_handle, cccd_handle, new_value). A NULL callback is a
 * no-op. */
void gatt_mini_set_cccd_cb(void (*cb)(uint16_t conn_handle, uint16_t cccd_handle, uint16_t value));

/* Register a callback invoked after an ATT MTU exchange updates the local
 * ATT MTU. The callback receives the new (capped) MTU; a NULL callback is a
 * no-op. */
void gatt_mini_set_mtu_cb(void (*cb)(uint16_t mtu));

/* Peer ATT activity on a link: called for successful READ_REQ / WRITE_REQ /
 * WRITE_CMD after the permission/encryption gates pass (errors excluded).
 * is_read=true for reads. The host uses this to re-arm link-health
 * observation (MINI_BLE_EVT_WRITE/READ -> ble_recovery on_link_activity). */
void gatt_mini_set_activity_cb(void (*cb)(uint16_t conn_handle, bool is_read));

/* True when the client has set the given CCCD bit for the characteristic
 * whose 0x2902 CCCD attribute sits at value_handle + 1. When no CCCD
 * attribute follows the value (legacy tables), returns true — there is
 * nothing to gate on. */
bool gatt_mini_cccd_enabled(uint16_t value_handle, uint16_t bit);

void gatt_mini_process_acl(uint16_t conn_handle, const uint8_t *data, uint16_t len);

int gatt_mini_send_notify(uint16_t conn_handle, uint16_t attr_handle, const uint8_t *data,
                          uint16_t len);
int gatt_mini_send_indicate(uint16_t conn_handle, uint16_t attr_handle, const uint8_t *data,
                            uint16_t len);

#endif
