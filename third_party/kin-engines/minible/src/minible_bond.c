/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Bond projection. No MRAM, no vendor bond database and no stack call: the
 * caller hands in SMP key bits and the resulting LTK, and gets back a fixed
 * record table plus an LTK-lookup/reply intent. This is the host-neutral half
 * of the template's ble_mini_bond_events.h + bond_store_core.c path.
 */
#include "minible/minible_modules.h"
#include "minible/minible_internal.h"

#include <string.h>

void mb_bond_init_state(mb_bond_t *bond) {
    if (bond == NULL) {
        return;
    }
    memset(bond, 0, sizeof(*bond));
}

static int32_t find_record(const mb_bond_t *bond, const mb_event_t *event) {
    if (bond == NULL || event == NULL) {
        return -1;
    }
    for (int32_t i = 0; i < bond->count; ++i) {
        if (bond->addr_type[i] == event->addr_type &&
            mb_same_addr(bond->addr[i], event->addr)) {
            return i;
        }
    }
    return -1;
}

int32_t mb_bond_find_ltk(const mb_bond_t *bond, const uint8_t addr[MB_LIMIT_ADDR_LEN],
                         int32_t addr_type, uint8_t *out_ltk, int32_t out_cap) {
    if (bond == NULL || addr == NULL || out_ltk == NULL || out_cap < MB_LIMIT_LTK_LEN) {
        return MB_ERR_BAD_ARG;
    }
    for (int32_t i = 0; i < bond->count; ++i) {
        if (bond->addr_type[i] == addr_type && mb_same_addr(bond->addr[i], addr) &&
            (bond->key_mask[i] & MB_LIMIT_BOND_KEY_PEER_LTK) != 0) {
            memcpy(out_ltk, bond->ltk[i], MB_LIMIT_LTK_LEN);
            return MB_OK;
        }
    }
    return MB_ERR_NOT_FOUND;
}

int32_t mb_bond_store_event(mb_bond_t *bond, const mb_event_t *event,
                            const uint8_t *ltk, int32_t ltk_len, mb_health_t *health) {
    if (bond == NULL || event == NULL) {
        return MB_ERR_BAD_ARG;
    }
    if (event->type == MB_EVT_CCCD_CHANGED) {
        const int32_t slot = find_record(bond, event);
        if (slot < 0) {
            return MB_ERR_NOT_FOUND;
        }
        bond->cccd[slot] = event->value; /* CCCD projection, keys untouched. */
        return MB_OK;
    }
    if (event->type != MB_EVT_PAIRING_COMPLETE || event->status != 0) {
        return MB_ERR_UNSUPPORTED;
    }

    int32_t key_mask = 0;
    if ((event->value & MB_LIMIT_SMP_KEY_ENC) != 0) {
        key_mask |= MB_LIMIT_BOND_KEY_PEER_LTK;
    }
    if ((event->value & MB_LIMIT_SMP_KEY_ID) != 0) {
        key_mask |= MB_LIMIT_BOND_KEY_IRK;
    }
    if ((event->value & MB_LIMIT_SMP_KEY_CSRK) != 0) {
        key_mask |= MB_LIMIT_BOND_KEY_CSRK;
    }
    if (key_mask == 0) {
        return MB_ERR_BAD_ARG;
    }

    int32_t slot = find_record(bond, event);
    if (slot < 0) {
        if (bond->count >= MB_LIMIT_BOND_RECORDS) {
            return MB_ERR_FULL;
        }
        slot = bond->count++;
        for (int32_t i = 0; i < MB_LIMIT_ADDR_LEN; ++i) {
            bond->addr[slot][i] = event->addr[i];
        }
        bond->addr_type[slot] = event->addr_type;
        if (health != NULL) {
            ++health->bond_records;
        }
    }
    bond->key_mask[slot] = key_mask;
    bond->cccd[slot] = 0;
    memset(bond->ltk[slot], 0, sizeof(bond->ltk[slot]));
    if ((key_mask & MB_LIMIT_BOND_KEY_PEER_LTK) != 0 && ltk != NULL && ltk_len > 0) {
        const int32_t copy = ltk_len < MB_LIMIT_LTK_LEN ? ltk_len : MB_LIMIT_LTK_LEN;
        memcpy(bond->ltk[slot], ltk, (size_t)copy);
    }
    return MB_OK;
}

int32_t mb_bond_process_event(mb_bond_t *bond, const mb_event_t *event,
                              mb_action_t *actions, int32_t capacity,
                              uint8_t *ltk_out, int32_t ltk_cap, int32_t *ltk_len,
                              mb_health_t *health) {
    if (event == NULL || ltk_len == NULL) {
        return MB_ERR_BAD_ARG;
    }
    *ltk_len = 0;
    if (bond == NULL) {
        return MB_ERR_BAD_ARG;
    }

    if (event->type == MB_EVT_PAIRING_COMPLETE || event->type == MB_EVT_CCCD_CHANGED) {
        return mb_bond_store_event(bond, event, event->payload, MB_LIMIT_LTK_LEN, health);
    }
    if (event->type != MB_EVT_LTK_REQUEST) {
        return MB_ERR_UNSUPPORTED;
    }
    if (health != NULL) {
        ++health->ltk_lookups;
    }
    int32_t found_len = 0;
    if (ltk_out != NULL && ltk_cap >= MB_LIMIT_LTK_LEN &&
        mb_bond_find_ltk(bond, event->addr, event->addr_type, ltk_out, ltk_cap) == MB_OK) {
        found_len = MB_LIMIT_LTK_LEN;
    }
    *ltk_len = found_len;
    const int32_t emitted = mb_action_push(actions, capacity, 0, MB_ACT_LTK_REPLY,
                                           event->handle, found_len,
                                           health != NULL ? &health->recovery_actions : NULL);
    return emitted == MB_ERR_FULL ? MB_ERR_FULL : MB_OK;
}

const char *mb_bond_key_name(int32_t bit) {
    switch (bit) {
    case MB_LIMIT_BOND_KEY_PEER_LTK: return "PEER_LTK";
    case MB_LIMIT_BOND_KEY_IRK: return "IRK";
    case MB_LIMIT_BOND_KEY_CSRK: return "CSRK";
    default: return "NONE";
    }
}
