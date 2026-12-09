/* SPDX-License-Identifier: BSD-3-Clause */
#include "gatt_mini.h"
#include "radio_mini.h"

#include <stdio.h>
#include <string.h>

#define ATT_OP_ERROR_RSP 0x01
#define ATT_OP_MTU_REQ 0x02
#define ATT_OP_MTU_RSP 0x03
#define ATT_OP_READ_REQ 0x0A
#define ATT_OP_READ_RSP 0x0B
#define ATT_OP_READ_BLOB_REQ 0x0C
#define ATT_OP_READ_BLOB_RSP 0x0D
#define ATT_OP_READ_BY_TYPE_REQ 0x08
#define ATT_OP_READ_BY_TYPE_RSP 0x09
#define ATT_OP_READ_BY_GRP_REQ 0x10
#define ATT_OP_READ_BY_GRP_RSP 0x11
#define ATT_OP_FIND_INFO_REQ 0x04
#define ATT_OP_FIND_INFO_RSP 0x05
#define ATT_OP_FIND_BY_TYPE_REQ 0x06
#define ATT_OP_FIND_BY_TYPE_RSP 0x07
#define ATT_OP_WRITE_REQ 0x12
#define ATT_OP_WRITE_RSP 0x13
#define ATT_OP_WRITE_CMD 0x52
#define ATT_OP_PREP_WRITE_REQ 0x16
#define ATT_OP_PREP_WRITE_RSP 0x17
#define ATT_OP_EXEC_WRITE_REQ 0x18
#define ATT_OP_EXEC_WRITE_RSP 0x19
#define ATT_OP_HANDLE_VAL_NTF 0x1B
#define ATT_OP_HANDLE_VAL_IND 0x1D
#define ATT_OP_HANDLE_VAL_CFM 0x1E

#define ATT_ERR_INVALID_HANDLE 0x01
#define ATT_ERR_READ_NOT_PERM 0x02
#define ATT_ERR_WRITE_NOT_PERM 0x03
#define ATT_ERR_INVALID_PDU 0x04
#define ATT_ERR_INSUFFICIENT_AUTH 0x05
#define ATT_ERR_INSUFFICIENT_ENC 0x06
#define ATT_ERR_INSUFFICIENT_KEY 0x07
#define ATT_ERR_INVALID_OFFSET 0x07
#define ATT_ERR_ATTR_NOT_FOUND 0x0A
#define ATT_ERR_UNSUPPORTED_GRP 0x10
#define ATT_ERR_INSUFFICIENT_RES 0x11

#define MAX_GATTS 4
/* Attr handles are global (service_handle + attr_index). The service table
 * spans handles 1..40 (KDP 0x0001, DIS 0x0005, PACS 0x0010, ASCS 0x0020 +
 * 9 attrs each), so the pools must cover the whole range, not per-service. */
#define MAX_ATTRS 48
#define MAX_PREP_LEN 247
/* Link-encryption tracking (GATT_PERM_READ_ENC/WRITE_ENC gate): one entry
 * per connection, driven by the HCI Encryption Change event. */
#define MAX_LINK_ENC 6

static gatt_service_t *s_services[MAX_GATTS];
static uint8_t s_num_services;
static char s_device_name[32];
static uint8_t s_device_name_len;
static uint16_t s_mtu = 23;
static void (*s_mtu_cb)(uint16_t mtu);
static void (*s_cccd_cb)(uint16_t conn_handle, uint16_t cccd_handle, uint16_t value);
/* Peer ATT activity (successful READ_REQ / WRITE_REQ / WRITE_CMD): the host
 * recovery layer re-arms from this (ble_mini_host MINI_BLE_EVT_WRITE/READ).
 * Emitted only for requests that succeed past the permission/encryption
 * gates — errors are not link-health signals. */
static void (*s_activity_cb)(uint16_t conn_handle, bool is_read);

static struct {
    uint16_t handle;
    bool in_use;
    bool encrypted;
} s_link_enc[MAX_LINK_ENC];

static uint8_t s_attr_pool[MAX_ATTRS][16];
static uint16_t s_attr_len[MAX_ATTRS];
static uint16_t s_attr_cccd[MAX_ATTRS];

/* Long-write (prepare/execute) staging: one buffer per attribute. */
static uint8_t s_prep_pool[MAX_ATTRS][MAX_PREP_LEN];
static uint16_t s_prep_len[MAX_ATTRS];
static uint16_t s_prep_offset[MAX_ATTRS];
static bool s_prep_active[MAX_ATTRS];

static const gatt_attr_def_t *find_attr_def(uint16_t handle, uint8_t *svc_out) {
    for (uint8_t i = 0; i < s_num_services; i++) {
        gatt_service_t *svc = s_services[i];
        for (uint16_t j = 0; j < svc->num_attrs; j++) {
            uint16_t h = svc->service_handle + j;
            if (h == handle) {
                if (svc_out)
                    *svc_out = i;
                return &svc->attrs[j];
            }
        }
    }
    return NULL;
}

/* Every per-handle array (value/CCCD/long-write staging) is indexed by the
 * GLOBAL attribute handle, not by a service-local attribute number. Two
 * services with overlapping local indices must never alias each other's
 * storage. 0xFF = handle not registered / pool out of range. */
static uint8_t attr_index(uint16_t handle) {
    if (handle == 0U || handle > MAX_ATTRS || find_attr_def(handle, NULL) == NULL)
        return 0xFF;
    return (uint8_t)(handle - 1U);
}

/* Append `len` bytes to a bounded ATT response. Returns false (without
 * writing anything) when the element does not fit; callers stop building the
 * response and send what fits. Used by every 256/512-byte response builder
 * and by the long-write echo buffer. */
static bool rsp_append(uint8_t *rsp, uint16_t cap, uint16_t *idx, const uint8_t *src,
                       uint16_t len) {
    if ((uint32_t)*idx + (uint32_t)len > (uint32_t)cap)
        return false;
    memcpy(rsp + *idx, src, len);
    *idx = (uint16_t)(*idx + len);
    return true;
}

#define RSP_PUT8(rsp, cap, idx, value)                                                             \
    rsp_append((rsp), (cap), (idx), (const uint8_t[]){(uint8_t)(value)}, 1U)

static uint8_t *attr_value_buf(uint16_t handle) {
    uint8_t idx = attr_index(handle);
    return idx != 0xFF ? s_attr_pool[idx] : NULL;
}

static uint16_t *attr_value_len(uint16_t handle) {
    uint8_t idx = attr_index(handle);
    return idx != 0xFF ? &s_attr_len[idx] : NULL;
}

/* True when the attribute carries a 128-bit UUID. */
static bool attr_is_uuid128(const gatt_attr_def_t *def) {
    return def->uuid128 != NULL;
}

/* Compare an attribute UUID against a discovery type (16- or 128-bit). */
static bool attr_uuid_matches(const gatt_attr_def_t *def, uint16_t type16, const uint8_t *type128) {
    if (attr_is_uuid128(def)) {
        return type128 != NULL && memcmp(def->uuid128, type128, 16) == 0;
    }
    return type128 == NULL && def->uuid == type16;
}

/* Serialize an attribute UUID at *idx with a capacity check; advances *idx
 * only when the whole UUID fits. */
static bool attr_uuid_put(uint8_t *rsp, uint16_t cap, uint16_t *idx, const gatt_attr_def_t *def) {
    if (attr_is_uuid128(def))
        return rsp_append(rsp, cap, idx, def->uuid128, 16U);
    uint8_t uuid16[2] = {(uint8_t)(def->uuid & 0xFF), (uint8_t)((def->uuid >> 8) & 0xFF)};
    return rsp_append(rsp, cap, idx, uuid16, sizeof(uuid16));
}

void gatt_mini_init(void) {
    s_num_services = 0;
    s_mtu = 23;
    s_mtu_cb = NULL;
    s_cccd_cb = NULL;
    s_activity_cb = NULL;
    memset(s_attr_pool, 0, sizeof(s_attr_pool));
    memset(s_attr_len, 0, sizeof(s_attr_len));
    memset(s_attr_cccd, 0, sizeof(s_attr_cccd));
    memset(s_prep_active, 0, sizeof(s_prep_active));
    memset(s_prep_len, 0, sizeof(s_prep_len));
    memset(s_prep_offset, 0, sizeof(s_prep_offset));
    memset(s_link_enc, 0, sizeof(s_link_enc));
}

void gatt_mini_set_device_name(const char *name) {
    s_device_name_len =
        (uint8_t)(strlen(name) < sizeof(s_device_name) ? strlen(name) : sizeof(s_device_name) - 1);
    memcpy(s_device_name, name, s_device_name_len);
}

void gatt_mini_register_service(gatt_service_t *svc) {
    if (s_num_services < MAX_GATTS) {
        s_services[s_num_services++] = svc;
    }
}

void gatt_mini_set_mtu_cb(void (*cb)(uint16_t mtu)) {
    s_mtu_cb = cb;
}

void gatt_mini_set_cccd_cb(void (*cb)(uint16_t conn_handle, uint16_t cccd_handle, uint16_t value)) {
    s_cccd_cb = cb;
}

void gatt_mini_set_activity_cb(void (*cb)(uint16_t conn_handle, bool is_read)) {
    s_activity_cb = cb;
}

void gatt_mini_set_link_encrypted(uint16_t conn_handle, bool encrypted) {
    for (int i = 0; i < MAX_LINK_ENC; i++) {
        if (s_link_enc[i].in_use && s_link_enc[i].handle == conn_handle) {
            s_link_enc[i].encrypted = encrypted;
            return;
        }
    }
    for (int i = 0; i < MAX_LINK_ENC; i++) {
        if (!s_link_enc[i].in_use) {
            s_link_enc[i].handle = conn_handle;
            s_link_enc[i].in_use = true;
            s_link_enc[i].encrypted = encrypted;
            return;
        }
    }
}

/* True when the link for `conn_handle` is currently encrypted. Links not
 * tracked (never reported by an Encryption Change event) count as
 * unencrypted — the fail-closed direction for ENC-permission gates. */
static bool gatt_link_encrypted(uint16_t conn_handle) {
    for (int i = 0; i < MAX_LINK_ENC; i++) {
        if (s_link_enc[i].in_use && s_link_enc[i].handle == conn_handle)
            return s_link_enc[i].encrypted;
    }
    return false;
}

bool gatt_mini_cccd_enabled(uint16_t value_handle, uint16_t bit) {
    const gatt_attr_def_t *next = find_attr_def((uint16_t)(value_handle + 1), NULL);
    if (next == NULL || next->uuid != GATT_UUID_CLIENT_CHAR_CFG) {
        /* No 0x2902 CCCD follows this value: nothing to gate on (legacy
         * tables send unconditionally). */
        return true;
    }
    const uint8_t idx = attr_index((uint16_t)(value_handle + 1U));
    if (idx == 0xFF)
        return true;
    return (s_attr_cccd[idx] & bit) != 0;
}

static int send_att_pkt(uint16_t conn, const uint8_t *pkt, uint16_t len) {
    uint8_t buf[4 + len];
    buf[0] = len & 0xFF;
    buf[1] = (len >> 8) & 0xFF;
    buf[2] = 0x04;
    buf[3] = 0x00;
    memcpy(buf + 4, pkt, len);
    return radio_mini_acl_send(conn, buf, 4 + len);
}

static void att_error_rsp(uint16_t conn, uint8_t req_op, uint16_t handle, uint8_t err) {
    uint8_t rsp[5] = {ATT_OP_ERROR_RSP, req_op, handle & 0xFF, (handle >> 8) & 0xFF, err};
    send_att_pkt(conn, rsp, 5);
}

void gatt_mini_process_acl(uint16_t conn_handle, const uint8_t *data, uint16_t len) {
    if (len < 1)
        return;
    uint8_t op = data[0];

    switch (op) {
    case ATT_OP_MTU_REQ: {
        if (len < 3) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint16_t mtu = data[1] | (data[2] << 8);
        if (mtu > 247)
            mtu = 247;
        s_mtu = mtu;
        if (s_mtu_cb)
            s_mtu_cb(mtu);
        uint8_t rsp[3] = {ATT_OP_MTU_RSP, mtu & 0xFF, (mtu >> 8) & 0xFF};
        send_att_pkt(conn_handle, rsp, 3);
        break;
    }
    case ATT_OP_READ_BY_GRP_REQ: {
        if (len < 7) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint16_t start = data[1] | (data[2] << 8);
        uint16_t end = data[3] | (data[4] << 8);
        uint16_t grp_type = data[5] | (data[6] << 8);
        uint8_t rsp[256];
        uint16_t rsp_len = 0;
        const uint16_t cap = sizeof(rsp);

        if (grp_type != GATT_UUID_PRIMARY_SERVICE && grp_type != GATT_UUID_SECONDARY_SERVICE) {
            att_error_rsp(conn_handle, op, start, ATT_ERR_UNSUPPORTED_GRP);
            break;
        }

        (void)RSP_PUT8(rsp, cap, &rsp_len, ATT_OP_READ_BY_GRP_RSP);
        uint8_t elem_size = 4 + 2;
        (void)RSP_PUT8(rsp, cap, &rsp_len, elem_size);

        for (uint8_t i = 0; i < s_num_services; i++) {
            uint16_t h = s_services[i]->service_handle;
            if (h >= start && h <= end) {
                const gatt_attr_def_t *svc_attr = &s_services[i]->attrs[0];
                /* Service UUID = uuid128 on the declaration attr when
                 * present, else service_uuid16 when set, else the legacy
                 * 16-bit stand-in 0x0018. */
                uint8_t uuid_len = attr_is_uuid128(svc_attr) ? 16 : 2;
                if (rsp_len == 2) {
                    elem_size = 4 + uuid_len;
                    rsp[1] = elem_size;
                } else if (uuid_len != elem_size - 4) {
                    /* Mixed UUID sizes: stop; client resumes from last+1. */
                    break;
                }
                bool fits = RSP_PUT8(rsp, cap, &rsp_len, h & 0xFF) &&
                            RSP_PUT8(rsp, cap, &rsp_len, (h >> 8) & 0xFF);
                uint16_t end_grp = h + s_services[i]->num_attrs - 1;
                fits = fits && RSP_PUT8(rsp, cap, &rsp_len, end_grp & 0xFF) &&
                       RSP_PUT8(rsp, cap, &rsp_len, (end_grp >> 8) & 0xFF);
                if (!fits)
                    break;
                if (attr_is_uuid128(svc_attr)) {
                    if (!rsp_append(rsp, cap, &rsp_len, svc_attr->uuid128, 16U))
                        break;
                } else if (s_services[i]->service_uuid16 != 0) {
                    fits =
                        RSP_PUT8(rsp, cap, &rsp_len, s_services[i]->service_uuid16 & 0xFF) &&
                        RSP_PUT8(rsp, cap, &rsp_len, (s_services[i]->service_uuid16 >> 8) & 0xFF);
                } else {
                    fits = RSP_PUT8(rsp, cap, &rsp_len, 0x00) && RSP_PUT8(rsp, cap, &rsp_len, 0x18);
                }
                if (!fits)
                    break;
            }
        }
        if (rsp_len == 2) {
            att_error_rsp(conn_handle, op, start, ATT_ERR_ATTR_NOT_FOUND);
            break;
        }
        send_att_pkt(conn_handle, rsp, rsp_len);
        break;
    }
    case ATT_OP_READ_REQ: {
        if (len < 3) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint16_t handle = data[1] | (data[2] << 8);
        const gatt_attr_def_t *def = find_attr_def(handle, NULL);
        if (!def) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_ATTR_NOT_FOUND);
            break;
        }
        if (!(def->permissions & GATT_PERM_READ)) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_READ_NOT_PERM);
            break;
        }
        if ((def->permissions & GATT_PERM_READ_ENC) && !gatt_link_encrypted(conn_handle)) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_INSUFFICIENT_ENC);
            break;
        }

        uint8_t rsp_buf[256];
        uint16_t out_len = 0;
        int status = 0;

        if (def->read_cb) {
            status = def->read_cb(conn_handle, handle, rsp_buf + 1, &out_len);
        } else {
            uint8_t *vbuf = attr_value_buf(handle);
            uint16_t *vlen = attr_value_len(handle);
            if (vbuf && vlen) {
                out_len = *vlen < sizeof(rsp_buf) - 1 ? *vlen : sizeof(rsp_buf) - 1;
                memcpy(rsp_buf + 1, vbuf, out_len);
            }
        }
        if (status != 0) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_READ_NOT_PERM);
            break;
        }
        /* A read callback reporting an oversize length must not enlarge the
         * packet beyond the response buffer. */
        if (out_len > sizeof(rsp_buf) - 1U)
            out_len = sizeof(rsp_buf) - 1U;
        rsp_buf[0] = ATT_OP_READ_RSP;
        send_att_pkt(conn_handle, rsp_buf, (uint16_t)(1U + out_len));
        if (s_activity_cb)
            s_activity_cb(conn_handle, true);
        break;
    }
    case ATT_OP_READ_BLOB_REQ: {
        if (len < 5) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint16_t handle = data[1] | (data[2] << 8);
        uint16_t offset = data[3] | (data[4] << 8);
        const gatt_attr_def_t *def = find_attr_def(handle, NULL);
        if (!def) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_ATTR_NOT_FOUND);
            break;
        }
        if (!(def->permissions & GATT_PERM_READ)) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_READ_NOT_PERM);
            break;
        }
        if ((def->permissions & GATT_PERM_READ_ENC) && !gatt_link_encrypted(conn_handle)) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_INSUFFICIENT_ENC);
            break;
        }

        uint8_t rsp_buf[256];
        uint16_t out_len = 0;
        int status = 0;

        if (def->read_cb) {
            status = def->read_cb(conn_handle, handle, rsp_buf + 1, &out_len);
        } else {
            uint8_t *vbuf = attr_value_buf(handle);
            uint16_t *vlen = attr_value_len(handle);
            if (vbuf && vlen) {
                out_len = *vlen < sizeof(rsp_buf) - 1 ? *vlen : sizeof(rsp_buf) - 1;
                memcpy(rsp_buf + 1, vbuf, out_len);
            }
        }
        if (status != 0) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_READ_NOT_PERM);
            break;
        }
        if (out_len > sizeof(rsp_buf) - 1U)
            out_len = sizeof(rsp_buf) - 1U;
        if (offset >= out_len) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_INVALID_OFFSET);
            break;
        }
        out_len -= offset;
        memmove(rsp_buf + 1, rsp_buf + 1 + offset, out_len);
        rsp_buf[0] = ATT_OP_READ_BLOB_RSP;
        send_att_pkt(conn_handle, rsp_buf, (uint16_t)(1U + out_len));
        break;
    }
    case ATT_OP_READ_BY_TYPE_REQ: {
        if (len < 7) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint16_t start = data[1] | (data[2] << 8);
        uint16_t end = data[3] | (data[4] << 8);
        /* 16-bit type (2 bytes) or 128-bit type (16 bytes) after the range. */
        bool type128 = (len >= 21);
        uint16_t type16 = 0;
        const uint8_t *type128buf = NULL;
        if (type128) {
            type128buf = data + 5;
        } else {
            type16 = data[5] | (data[6] << 8);
        }
        uint8_t rsp[256];
        const uint16_t cap = sizeof(rsp);
        rsp[0] = ATT_OP_READ_BY_TYPE_RSP;
        uint16_t idx = 2;
        bool full = false;

        for (uint8_t s = 0; s < s_num_services && !full; s++) {
            gatt_service_t *svc = s_services[s];
            for (uint16_t a = 0; a < svc->num_attrs; a++) {
                uint16_t h = svc->service_handle + a;
                if (h < start || h > end)
                    continue;
                const gatt_attr_def_t *def = &svc->attrs[a];
                if (!attr_uuid_matches(def, type16, type128buf))
                    continue;

                if (idx == 2)
                    rsp[1] = 0;

                /* An element is the handle plus its UUID/value. Establish
                 * its whole size before writing any of it: stopping after a
                 * partial append would send a handle with no value and break
                 * the element-size contract in rsp[1]. */
                uint8_t *vbuf = NULL;
                uint16_t v = 0;
                uint16_t elem_len;
                bool decl_attr =
                    def->uuid == GATT_UUID_PRIMARY_SERVICE ||
                    def->uuid == GATT_UUID_SECONDARY_SERVICE || def->uuid == GATT_UUID_INCLUDE ||
                    def->uuid == GATT_UUID_CHAR_DECL || def->uuid == GATT_UUID_CHAR_AGG_FORMAT ||
                    def->uuid == GATT_UUID_CLIENT_CHAR_CFG;
                if (decl_attr) {
                    /* Declaration-type attributes carry a UUID value. */
                    elem_len = (uint16_t)(2U + (attr_is_uuid128(def) ? 16U : 2U));
                } else {
                    /* Data attribute: include its stored value. */
                    vbuf = attr_value_buf(h);
                    uint16_t *vlen = attr_value_len(h);
                    v = (vbuf && vlen) ? *vlen : 0;
                    elem_len = (uint16_t)(2U + v);
                }
                if ((uint32_t)idx + elem_len > cap) {
                    full = true;
                    break;
                }
                if (rsp[1] == 0)
                    rsp[1] = (uint8_t)elem_len;

                if (!RSP_PUT8(rsp, cap, &idx, h & 0xFF) ||
                    !RSP_PUT8(rsp, cap, &idx, (h >> 8) & 0xFF)) {
                    full = true;
                    break;
                }
                if (decl_attr) {
                    if (!attr_uuid_put(rsp, cap, &idx, def)) {
                        full = true;
                        break;
                    }
                } else if (v > 0 && !rsp_append(rsp, cap, &idx, vbuf, v)) {
                    full = true;
                    break;
                }
            }
        }
        if (idx == 2) {
            att_error_rsp(conn_handle, op, start, ATT_ERR_ATTR_NOT_FOUND);
            break;
        }
        send_att_pkt(conn_handle, rsp, idx);
        break;
    }
    case ATT_OP_FIND_INFO_REQ: {
        if (len < 5) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint16_t start = data[1] | (data[2] << 8);
        uint16_t end = data[3] | (data[4] << 8);
        uint8_t rsp[512];
        const uint16_t cap = sizeof(rsp);
        rsp[0] = ATT_OP_FIND_INFO_RSP;
        rsp[1] = 0x01;
        uint16_t idx = 2;
        bool full = false;
        /* Pick the format from the first matching attribute; only include
         * attributes of that format (the client resumes from the last+1). */
        uint8_t format = 0;
        for (uint8_t s = 0; s < s_num_services && !full; s++) {
            gatt_service_t *svc = s_services[s];
            for (uint16_t a = 0; a < svc->num_attrs; a++) {
                uint16_t h = svc->service_handle + a;
                if (h >= start && h <= end) {
                    const gatt_attr_def_t *def = &svc->attrs[a];
                    uint8_t f = attr_is_uuid128(def) ? 0x02 : 0x01;
                    if (format == 0) {
                        format = f;
                        rsp[1] = format;
                    } else if (f != format) {
                        break;
                    }
                    /* Never leave a half element (handle without UUID) at
                     * the end of a bounded response. */
                    const uint16_t need = attr_is_uuid128(def) ? 18U : 4U;
                    if ((uint32_t)idx + need > cap) {
                        full = true;
                        break;
                    }
                    if (!RSP_PUT8(rsp, cap, &idx, h & 0xFF) ||
                        !RSP_PUT8(rsp, cap, &idx, (h >> 8) & 0xFF) ||
                        !attr_uuid_put(rsp, cap, &idx, def)) {
                        full = true;
                        break;
                    }
                }
            }
        }
        if (idx == 2) {
            att_error_rsp(conn_handle, op, start, ATT_ERR_ATTR_NOT_FOUND);
            break;
        }
        send_att_pkt(conn_handle, rsp, idx);
        break;
    }
    case ATT_OP_WRITE_REQ: {
        if (len < 3) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint16_t handle = data[1] | (data[2] << 8);
        uint16_t val_len = len - 3;
        const uint8_t *val = data + 3;

        const gatt_attr_def_t *def = find_attr_def(handle, NULL);
        if (!def) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_ATTR_NOT_FOUND);
            break;
        }

        if (def->uuid == GATT_UUID_CLIENT_CHAR_CFG) {
            const uint8_t idx = attr_index(handle);
            if (idx != 0xFF && val_len >= 2)
                s_attr_cccd[idx] = (uint16_t)(val[0] | (val[1] << 8));
            if (s_cccd_cb)
                s_cccd_cb(conn_handle, handle, idx != 0xFF ? s_attr_cccd[idx] : 0U);
            uint8_t rsp[1] = {ATT_OP_WRITE_RSP};
            send_att_pkt(conn_handle, rsp, 1);
            if (s_activity_cb)
                s_activity_cb(conn_handle, false);
            break;
        }

        if (!(def->permissions & GATT_PERM_WRITE)) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_WRITE_NOT_PERM);
            break;
        }
        if ((def->permissions & GATT_PERM_WRITE_ENC) && !gatt_link_encrypted(conn_handle)) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_INSUFFICIENT_ENC);
            break;
        }

        if (def->write_cb) {
            def->write_cb(conn_handle, handle, val, val_len);
        } else {
            uint8_t *vbuf = attr_value_buf(handle);
            uint16_t *vlen = attr_value_len(handle);
            if (vbuf && vlen) {
                uint16_t copy = val_len < def->value_alloc ? val_len : def->value_alloc;
                memcpy(vbuf, val, copy);
                *vlen = copy;
            }
        }
        uint8_t rsp[1] = {ATT_OP_WRITE_RSP};
        send_att_pkt(conn_handle, rsp, 1);
        if (s_activity_cb)
            s_activity_cb(conn_handle, false);
        break;
    }
    case ATT_OP_WRITE_CMD: {
        if (len < 3)
            break;
        uint16_t handle = data[1] | (data[2] << 8);
        uint16_t val_len = len - 3;
        const uint8_t *val = data + 3;
        const gatt_attr_def_t *def = find_attr_def(handle, NULL);
        if (def && def->write_cb) {
            def->write_cb(conn_handle, handle, val, val_len);
            if (s_activity_cb)
                s_activity_cb(conn_handle, false);
        }
        break;
    }
    case ATT_OP_PREP_WRITE_REQ: {
        if (len < 5) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint16_t handle = data[1] | (data[2] << 8);
        uint16_t offset = data[3] | (data[4] << 8);
        uint16_t val_len = len - 5;
        const uint8_t *val = data + 5;

        const gatt_attr_def_t *def = find_attr_def(handle, NULL);
        if (!def) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_ATTR_NOT_FOUND);
            break;
        }
        if (!(def->permissions & GATT_PERM_WRITE)) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_WRITE_NOT_PERM);
            break;
        }
        if ((def->permissions & GATT_PERM_WRITE_ENC) && !gatt_link_encrypted(conn_handle)) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_INSUFFICIENT_ENC);
            break;
        }

        uint8_t idx = attr_index(handle);
        if (idx == 0xFF) {
            att_error_rsp(conn_handle, op, handle, ATT_ERR_ATTR_NOT_FOUND);
            break;
        }

        if (!s_prep_active[idx]) {
            s_prep_active[idx] = true;
            s_prep_len[idx] = 0;
            s_prep_offset[idx] = 0;
        }
        if (offset != s_prep_len[idx] || s_prep_len[idx] + val_len > MAX_PREP_LEN) {
            s_prep_active[idx] = false;
            att_error_rsp(conn_handle, op, handle, ATT_ERR_INVALID_OFFSET);
            break;
        }
        memcpy(s_prep_pool[idx] + s_prep_len[idx], val, val_len);
        s_prep_len[idx] += val_len;

        uint8_t rsp[MAX_PREP_LEN + 5];
        uint16_t rsp_len = 0;
        const uint16_t cap = sizeof(rsp);
        const bool fits = RSP_PUT8(rsp, cap, &rsp_len, ATT_OP_PREP_WRITE_RSP) &&
                          RSP_PUT8(rsp, cap, &rsp_len, handle & 0xFF) &&
                          RSP_PUT8(rsp, cap, &rsp_len, (handle >> 8) & 0xFF) &&
                          RSP_PUT8(rsp, cap, &rsp_len, offset & 0xFF) &&
                          RSP_PUT8(rsp, cap, &rsp_len, (offset >> 8) & 0xFF) &&
                          rsp_append(rsp, cap, &rsp_len, val, val_len);
        if (fits)
            send_att_pkt(conn_handle, rsp, rsp_len);
        break;
    }
    case ATT_OP_EXEC_WRITE_REQ: {
        if (len < 2) {
            att_error_rsp(conn_handle, op, 0, ATT_ERR_INVALID_PDU);
            break;
        }
        uint8_t flags = data[1];
        for (uint8_t idx = 0; idx < MAX_ATTRS; idx++) {
            if (!s_prep_active[idx])
                continue;
            /* idx is a GLOBAL attribute slot (handle - 1), not a
             * service-local attribute number: reconstruct the handle from
             * the slot and resolve its definition by handle. */
            uint16_t handle = (uint16_t)(idx + 1U);
            const gatt_attr_def_t *def = find_attr_def(handle, NULL);
            if (flags == 0x01 && def) {
                if (def->write_cb) {
                    def->write_cb(conn_handle, handle, s_prep_pool[idx], s_prep_len[idx]);
                } else {
                    uint8_t *vbuf = attr_value_buf(handle);
                    uint16_t *vlen = attr_value_len(handle);
                    if (vbuf && vlen) {
                        uint16_t copy =
                            s_prep_len[idx] < def->value_alloc ? s_prep_len[idx] : def->value_alloc;
                        memcpy(vbuf, s_prep_pool[idx], copy);
                        *vlen = copy;
                    }
                }
            }
            s_prep_active[idx] = false;
            s_prep_len[idx] = 0;
            s_prep_offset[idx] = 0;
        }
        uint8_t rsp[1] = {ATT_OP_EXEC_WRITE_RSP};
        send_att_pkt(conn_handle, rsp, 1);
        break;
    }
    case ATT_OP_HANDLE_VAL_CFM:
        break;
    default:
        break;
    }
}

int gatt_mini_send_notify(uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len) {
    /* CCCD gate: only notify when the client subscribed (notify bit 0x0001).
     * Not subscribed is a successful no-op (nothing sent, nothing dropped by
     * the caller). */
    if (!gatt_mini_cccd_enabled(attr, GATT_CCCD_NOTIFY))
        return 0;

    uint8_t att_pdu[3 + len];
    att_pdu[0] = ATT_OP_HANDLE_VAL_NTF;
    att_pdu[1] = attr & 0xFF;
    att_pdu[2] = (attr >> 8) & 0xFF;
    memcpy(att_pdu + 3, data, len);

    uint16_t l2cap_len = len + 3;
    uint8_t pkt[4 + l2cap_len];
    pkt[0] = l2cap_len & 0xFF;
    pkt[1] = (l2cap_len >> 8) & 0xFF;
    pkt[2] = 0x04;
    pkt[3] = 0x00;
    memcpy(pkt + 4, att_pdu, l2cap_len);
    /* The frame ALREADY carries its L2CAP header — send it directly.
     * (Previously routed through send_att_pkt, which wrapped a second
     * L2CAP header and mangled every notification on the wire.) */
    return radio_mini_acl_send(conn, pkt, 4 + l2cap_len);
}

int gatt_mini_send_indicate(uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len) {
    /* CCCD gate: only indicate when the client subscribed (indicate bit
     * 0x0002). Not subscribed is a successful no-op. */
    if (!gatt_mini_cccd_enabled(attr, GATT_CCCD_INDICATE))
        return 0;

    uint8_t att_pdu[3 + len];
    att_pdu[0] = ATT_OP_HANDLE_VAL_IND;
    att_pdu[1] = attr & 0xFF;
    att_pdu[2] = (attr >> 8) & 0xFF;
    memcpy(att_pdu + 3, data, len);

    uint16_t l2cap_len = len + 3;
    uint8_t pkt[4 + l2cap_len];
    pkt[0] = l2cap_len & 0xFF;
    pkt[1] = (l2cap_len >> 8) & 0xFF;
    pkt[2] = 0x04;
    pkt[3] = 0x00;
    memcpy(pkt + 4, att_pdu, l2cap_len);
    /* Same single-L2CAP-frame send as send_notify (no double-wrap). */
    return radio_mini_acl_send(conn, pkt, 4 + l2cap_len);
}
