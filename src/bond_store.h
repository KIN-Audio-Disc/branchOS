/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_BOND_STORE_H
#define AP510_BOND_STORE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Host-neutral bond store interface (docs/BLE_MIGRATION.md §3 P2 item 4).
 *
 * The store is fed by ap510_bond_store_handle_evt() with host events that
 * carry the bond keys directly, so neither the miniBLE host nor the Cordio
 * shim needs a stack-specific event type here. The MRAM dual-slot journal
 * format is frozen (docs/BLUETOOTH.md §"bond-store reserve") and owned by
 * bond_store_core.h / bond_store_format.h.
 */

typedef enum {
    AP510_BOND_STORE_OK = 0,
    AP510_BOND_STORE_ERR_ENTROPY,
    AP510_BOND_STORE_ERR_MRAM,
    AP510_BOND_STORE_ERR_FORMAT,
} ap510_bond_store_status_t;

typedef enum {
    AP510_BOND_EVT_PAIRING_COMPLETE,
    AP510_BOND_EVT_CCC_CHANGED,
} ap510_bond_evt_type_t;

/* Host-neutral key bits carried in ap510_bond_keys_t.key_mask. These are the
 * event encoding; the journal stores the Cordio DM_KEY_* values and the core
 * translates between the two (bond_store_core.c). */
#define AP510_BOND_KEY_PEER_LTK 0x01
#define AP510_BOND_KEY_IRK 0x02
#define AP510_BOND_KEY_CSRK 0x04

typedef struct {
    uint8_t key_mask;
    uint8_t ltk[16];
    uint8_t irk[16];
    uint8_t csrk[16];
} ap510_bond_keys_t;

typedef struct {
    ap510_bond_evt_type_t type;
    uint16_t conn_handle;
    uint8_t status; /* 0 = success */
    uint16_t ccc_value;
    uint8_t peer_addr[6];
    uint8_t peer_addr_type;
    ap510_bond_keys_t keys;
} ap510_bond_evt_t;

ap510_bond_store_status_t ap510_bond_store_init(void);
void ap510_bond_store_handle_evt(const ap510_bond_evt_t *evt);
ap510_bond_store_status_t ap510_bond_store_last_status(void);
bool ap510_bond_store_get_ltk(const uint8_t peer_addr[6], uint8_t peer_addr_type,
                              uint8_t out_ltk[16]);

/*
 * Cordio compat shim (docs/BLE_MIGRATION.md §3 P2 item 4).
 *
 * The Cordio image (ble_peripheral.c) still feeds the store through
 * ap510_bond_store_handle_event(), which maps ns-ble security/CCC events to
 * ap510_bond_evt_t. The declaration needs the ns-ble event type, which is an
 * anonymous typedef (not forward-declarable), so it — and its ns_ble.h
 * include — live behind the same AP510_BLE_HOST_MINI guard that compiles the
 * shim itself out of the miniBLE image. The miniBLE host and the host test
 * suite define AP510_BLE_HOST_MINI and never see ns_ble.h: the four
 * host-neutral functions above are the only interface they consume.
 */
#if !defined(AP510_BLE_HOST_MINI)
#include "ns_ble.h"
void ap510_bond_store_handle_event(const ns_ble_event_t *event);
#endif

#endif
