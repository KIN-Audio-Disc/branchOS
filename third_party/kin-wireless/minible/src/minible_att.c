/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ATT/GATT numeric core ported from the template's gatt_mini.c. The three
 * rules that matter when the stack is lifted out of the firmware are kept:
 * every response append is capacity-checked before it writes, the per-handle
 * arrays are indexed by GLOBAL attribute handle (handle - 1), and MTU/CCCD
 * changes are reported as POD events rather than stack callbacks.
 */
#include "minible/minible_modules.h"
#include "minible/minible_internal.h"

#include <string.h>

void mb_att_init_state(mb_att_t *att) {
    if (att == NULL) {
        return;
    }
    memset(att, 0, sizeof(*att));
    att->mtu = MB_LIMIT_DEFAULT_MTU;
}

int32_t mb_att_slot(int32_t handle) {
    if (handle <= 0 || handle > MB_LIMIT_ATTR_COUNT) {
        return -1;
    }
    return handle - 1;
}

int32_t mb_att_register_handle(mb_att_t *att, int32_t handle,
                               const uint8_t *value, int32_t len) {
    const int32_t slot = mb_att_slot(handle);
    if (att == NULL || slot < 0 || len < 0 || len > MB_LIMIT_ATTR_VALUE_LEN ||
        (len > 0 && value == NULL)) {
        return MB_ERR_BAD_ARG;
    }
    /* A zero-length registration is a CCCD declaration (no stored value):
     * writes to it carry the 16-bit subscription value instead. */
    att->registered[slot] = 1;
    att->is_cccd[slot] = (len == 0) ? 1 : 0;
    att->value_len[slot] = len;
    if (len > 0) {
        memcpy(att->value[slot], value, (size_t)len);
    }
    att->prep_active[slot] = 0;
    att->prep_len[slot] = 0;
    return MB_OK;
}

int32_t mb_att_cccd_bit(const mb_att_t *att, int32_t handle, int32_t bit) {
    const int32_t slot = mb_att_slot(handle);
    if (att == NULL || slot < 0 || !att->registered[slot] || !att->is_cccd[slot]) {
        return 0;
    }
    return (att->cccd[slot] & bit) != 0 ? 1 : 0;
}

static int32_t emit_event(mb_event_t *events, int32_t cap, int32_t count,
                          int32_t type, int32_t handle, int32_t value) {
    if (type == MB_EVT_NONE) {
        return count;
    }
    if (events == NULL || count < 0 || count >= cap) {
        return MB_ERR_FULL;
    }
    memset(&events[count], 0, sizeof(events[count]));
    events[count].type = type;
    events[count].handle = handle;
    events[count].value = value;
    return count + 1;
}

static int32_t error_rsp(uint8_t *rsp, int32_t cap, int32_t *rsp_len,
                         int32_t op, int32_t handle, int32_t err) {
    if (rsp == NULL || cap < 5) {
        return MB_ERR_FULL;
    }
    int32_t index = 0;
    (void)mb_append_u8(rsp, cap, &index, 0x01);
    (void)mb_append_u8(rsp, cap, &index, op);
    (void)mb_append_u16(rsp, cap, &index, handle);
    (void)mb_append_u8(rsp, cap, &index, err);
    *rsp_len = index;
    return MB_OK;
}

int32_t mb_att_process_pdu(mb_att_t *att, int32_t handle,
                           const uint8_t *pdu, int32_t len,
                           uint8_t *rsp, int32_t cap, int32_t *rsp_len,
                           mb_event_t *events, int32_t event_cap, int32_t *event_count,
                           mb_health_t *health) {
    if (rsp_len == NULL || event_count == NULL) {
        return MB_ERR_BAD_ARG;
    }
    *rsp_len = 0;
    *event_count = 0;
    if (att == NULL || pdu == NULL || len < 1 || rsp == NULL || cap <= 0) {
        return MB_ERR_BAD_ARG;
    }
    if (health != NULL) {
        ++health->att_pdus;
    }
    const int32_t slot = mb_att_slot(handle);
    const int32_t op = pdu[0];
    int32_t emitted = 0;

    switch (op) {
    case MB_LIMIT_ATT_OP_MTU_REQ: {
        if (len < 3) {
            return error_rsp(rsp, cap, rsp_len, op, handle, MB_LIMIT_ATT_ERR_INVALID_PDU);
        }
        int32_t mtu = pdu[1] | (pdu[2] << 8);
        if (mtu < MB_LIMIT_DEFAULT_MTU) {
            mtu = MB_LIMIT_DEFAULT_MTU;
        }
        if (mtu > MB_LIMIT_MAX_MTU) {
            mtu = MB_LIMIT_MAX_MTU;
        }
        att->mtu = mtu;
        int32_t index = 0;
        if (mb_append_u8(rsp, cap, &index, (uint8_t)(op + 1)) != MB_OK ||
            mb_append_u16(rsp, cap, &index, mtu) != MB_OK) {
            return MB_ERR_FULL;
        }
        *rsp_len = index;
        emitted = emit_event(events, event_cap, emitted, MB_EVT_MTU_UPDATED, handle, mtu);
        if (emitted == MB_ERR_FULL) {
            return MB_ERR_FULL;
        }
        break;
    }

    case MB_LIMIT_ATT_OP_READ_REQ: {
        if (len < 3 || slot < 0 || !att->registered[slot]) {
            return error_rsp(rsp, cap, rsp_len, op, handle, MB_LIMIT_ATT_ERR_INVALID_PDU);
        }
        int32_t index = 0;
        if (mb_append_u8(rsp, cap, &index, (uint8_t)(op + 1)) != MB_OK) {
            return MB_ERR_FULL;
        }
        if (att->is_cccd[slot]) {
            if (mb_append_u16(rsp, cap, &index, att->cccd[slot]) != MB_OK) {
                return MB_ERR_FULL;
            }
        } else if (mb_append(rsp, cap, &index, att->value[slot], att->value_len[slot]) != MB_OK) {
            return MB_ERR_FULL;
        }
        *rsp_len = index;
        break;
    }

    case MB_LIMIT_ATT_OP_WRITE_REQ: {
        if (len < 3 || slot < 0 || !att->registered[slot]) {
            return error_rsp(rsp, cap, rsp_len, op, handle, MB_LIMIT_ATT_ERR_INVALID_PDU);
        }
        if (att->is_cccd[slot]) {
            if (len < 5) {
                return error_rsp(rsp, cap, rsp_len, op, handle, MB_LIMIT_ATT_ERR_INVALID_PDU);
            }
            att->cccd[slot] = pdu[3] | (pdu[4] << 8);
            if (cap < 1) {
                return MB_ERR_FULL;
            }
            rsp[0] = (uint8_t)(op + 1);
            *rsp_len = 1;
            emitted = emit_event(events, event_cap, emitted, MB_EVT_CCCD_CHANGED,
                                 handle, att->cccd[slot]);
            if (emitted == MB_ERR_FULL) {
                return MB_ERR_FULL;
            }
            break;
        }
        const int32_t value_len = len - 3;
        const int32_t copy = value_len < MB_LIMIT_ATTR_VALUE_LEN ? value_len
                                                                 : MB_LIMIT_ATTR_VALUE_LEN;
        memcpy(att->value[slot], pdu + 3, (size_t)copy);
        att->value_len[slot] = copy;
        if (cap < 1) {
            return MB_ERR_FULL;
        }
        rsp[0] = (uint8_t)(op + 1);
        *rsp_len = 1;
        break;
    }

    case MB_LIMIT_ATT_OP_PREP_WRITE_REQ: {
        if (len < 5 || slot < 0 || !att->registered[slot]) {
            return error_rsp(rsp, cap, rsp_len, op, handle, MB_LIMIT_ATT_ERR_INVALID_PDU);
        }
        const int32_t offset = pdu[3] | (pdu[4] << 8);
        const int32_t value_len = len - 5;
        if (!att->prep_active[slot]) {
            att->prep_active[slot] = 1;
            att->prep_len[slot] = 0;
            att->prep_offset[slot] = 0;
        }
        if (offset != att->prep_len[slot] ||
            value_len > MB_LIMIT_PREP_LEN - att->prep_len[slot]) {
            att->prep_active[slot] = 0;
            return error_rsp(rsp, cap, rsp_len, op, handle, MB_LIMIT_ATT_ERR_INVALID_OFFSET);
        }
        /* All-or-nothing echo: check the full 5-byte header plus value before
         * appending, so an undersized response buffer stays empty. */
        if (5 + value_len > cap) {
            return MB_ERR_FULL;
        }
        for (int32_t i = 0; i < value_len; ++i) {
            att->prep[slot][att->prep_len[slot] + i] = pdu[5 + i];
        }
        att->prep_len[slot] += value_len;
        int32_t index = 0;
        (void)mb_append_u8(rsp, cap, &index, (uint8_t)op);
        (void)mb_append_u16(rsp, cap, &index, handle);
        (void)mb_append_u16(rsp, cap, &index, offset);
        (void)mb_append(rsp, cap, &index, pdu + 5, value_len);
        *rsp_len = index;
        break;
    }

    case MB_LIMIT_ATT_OP_EXEC_WRITE_REQ: {
        if (len < 2) {
            return error_rsp(rsp, cap, rsp_len, op, handle, MB_LIMIT_ATT_ERR_INVALID_PDU);
        }
        for (int32_t i = 0; i < MB_LIMIT_ATTR_COUNT; ++i) {
            att->prep_active[i] = 0;
            att->prep_len[i] = 0;
            att->prep_offset[i] = 0;
        }
        if (cap < 1) {
            return MB_ERR_FULL;
        }
        rsp[0] = (uint8_t)(op + 1);
        *rsp_len = 1;
        break;
    }

    default:
        return error_rsp(rsp, cap, rsp_len, op, handle, MB_LIMIT_ATT_ERR_UNSUPPORTED);
    }
    *event_count = emitted;
    return MB_OK;
}
