/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * miniBLE application event <-> pinned miniBLE engine boundary.
 *
 * The engine owns the connection slots, bond projection and recovery
 * detectors. This header is the *adapter*: it only translates the target
 * stack's POD event into the engine's POD event and translates the engine's
 * bond projection back into the MRAM journal event (which stays in the
 * template because the journal is board storage). No state lives here.
 */
#ifndef AP510_BLE_MINI_ENGINE_ADAPTER_H
#define AP510_BLE_MINI_ENGINE_ADAPTER_H

#include <stdbool.h>
#include <string.h>

#include "bond_store.h"
#include "miniBLE.h"
#include "minible/minible_abi.h"

/* Translate one miniBLE event. `smp_key_mask` and `ltk` are only meaningful
 * for PAIRING_COMPLETE; `bonded` is only meaningful for CONNECT_IND (the host
 * discovers it through mb_bond_lookup before asking the engine to claim a
 * slot). Returns false for events with no engine counterpart. */
static inline bool ble_mini_adapter_map_event(const mini_ble_evt_t *src, uint8_t smp_key_mask,
                                              const uint8_t ltk[MB_LIMIT_LTK_LEN], bool bonded,
                                              mb_event_t *dst) {
    if (src == NULL || dst == NULL) {
        return false;
    }
    memset(dst, 0, sizeof(*dst));
    dst->handle = (int32_t)src->conn_handle;
    dst->status = (int32_t)src->status;
    dst->addr_type = (int32_t)src->peer_addr_type;
    memcpy(dst->addr, src->peer_addr, sizeof(dst->addr));

    switch (src->type) {
    case MINI_BLE_EVT_ADV_STARTED:
        dst->type = MB_EVT_ADV_STARTED;
        break;
    case MINI_BLE_EVT_ADV_STOPPED:
        dst->type = MB_EVT_ADV_STOPPED;
        break;
    case MINI_BLE_EVT_CONNECTED:
        dst->type = MB_EVT_CONNECT_IND;
        dst->value = bonded ? 1 : 0;
        break;
    case MINI_BLE_EVT_DISCONNECTED:
        dst->type = MB_EVT_DISCONNECT_IND;
        break;
    case MINI_BLE_EVT_MTU_UPDATED:
        dst->type = MB_EVT_MTU_UPDATED;
        dst->value = (int32_t)src->value_len;
        break;
    case MINI_BLE_EVT_WRITE:
    case MINI_BLE_EVT_READ:
        dst->type = MB_EVT_LINK_ACTIVITY;
        break;
    case MINI_BLE_EVT_PAIRING_COMPLETE:
        dst->type = MB_EVT_PAIRING_COMPLETE;
        dst->value = (int32_t)smp_key_mask;
        if (ltk != NULL) {
            memcpy(dst->payload, ltk, MB_LIMIT_LTK_LEN);
        }
        break;
    case MINI_BLE_EVT_CCC_CHANGED:
        dst->type = MB_EVT_CCCD_CHANGED;
        /* miniBLE.h: attr_handle + value_len = the new CCCD value. */
        dst->value = (int32_t)src->value_len;
        break;
    case MINI_BLE_EVT_LTK_REQUEST:
        dst->type = MB_EVT_LTK_REQUEST;
        break;
    default:
        return false;
    }
    return true;
}

/* The MRAM journal is a template-owned format; the engine only produces the
 * key mask and CCCD value. These two helpers are the projection seam. */
static inline void ble_mini_adapter_persist_pairing(const mb_event_t *mb,
                                                    const uint8_t irk[MB_LIMIT_LTK_LEN],
                                                    ap510_bond_evt_t *out) {
    memset(out, 0, sizeof(*out));
    out->type = AP510_BOND_EVT_PAIRING_COMPLETE;
    out->conn_handle = (uint16_t)mb->handle;
    out->status = (uint8_t)mb->status;
    out->peer_addr_type = (uint8_t)mb->addr_type;
    memcpy(out->peer_addr, mb->addr, sizeof(out->peer_addr));
    if ((mb->value & MB_LIMIT_SMP_KEY_ENC) != 0) {
        out->keys.key_mask |= AP510_BOND_KEY_PEER_LTK;
        memcpy(out->keys.ltk, mb->payload, sizeof(out->keys.ltk));
    }
    if ((mb->value & MB_LIMIT_SMP_KEY_ID) != 0 && irk != NULL) {
        out->keys.key_mask |= AP510_BOND_KEY_IRK;
        memcpy(out->keys.irk, irk, sizeof(out->keys.irk));
    }
    if ((mb->value & MB_LIMIT_SMP_KEY_CSRK) != 0) {
        out->keys.key_mask |= AP510_BOND_KEY_CSRK;
    }
}

static inline void ble_mini_adapter_persist_ccc(const mb_event_t *mb, ap510_bond_evt_t *out) {
    memset(out, 0, sizeof(*out));
    out->type = AP510_BOND_EVT_CCC_CHANGED;
    out->conn_handle = (uint16_t)mb->handle;
    out->ccc_value = (uint16_t)mb->value;
    out->peer_addr_type = (uint8_t)mb->addr_type;
    memcpy(out->peer_addr, mb->addr, sizeof(out->peer_addr));
}

#endif /* AP510_BLE_MINI_ENGINE_ADAPTER_H */
