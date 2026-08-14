/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_BOND_STORE_CORE_H
#define AP510_BOND_STORE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bond_store.h"

/*
 * Host-neutral bond-record core.
 *
 * Everything here is pure C with no HAL or BLE-stack dependency, so it runs
 * in the host test suite (tests/test_bond_store_host.c) and in both firmware
 * images (Cordio and miniBLE). The on-disk MRAM journal format is frozen
 * (docs/BLUETOOTH.md §"bond-store reserve"): the two 1 KiB slots, the
 * 32-byte header (magic/version/header size/generation/length/CRC32/commit),
 * and the payload below. `ap510_bond_database_t` is that payload, so its byte
 * layout must never drift. The mirror types below replicate the Cordio types
 * the original layout was built from, field for field:
 *
 *   bdAddr_t    -> ap510_bond_addr_t (vendor/cordio/cordio/wsf/sources/util/bda.h:62)
 *   dmSecLtk_t  -> ap510_bond_ltk_t  (vendor/cordio/cordio/ble-host/include/dm_api.h:632)
 *   dmSecIrk_t  -> ap510_bond_irk_t  (vendor/cordio/cordio/ble-host/include/dm_api.h:639)
 *   dmSecCsrk_t -> ap510_bond_csrk_t (vendor/cordio/cordio/ble-host/include/dm_api.h:646)
 *
 * bond_store_core.c pins every field offset and struct size with
 * _Static_assert against the values measured from those Cordio headers
 * (record 132 bytes, database 436 bytes, ccc at offset 108, ...), and
 * tests/test_bond_store_host.c pins the serialized bytes of a captured
 * record against a golden fixture. Any layout drift breaks one of those.
 */

#define AP510_BOND_KEY_LEN 16U  /* == SMP_KEY_LEN (vendor/cordio/.../smp_defs.h:183). */
#define AP510_BOND_NUM_RECS 3U  /* == APP_DB_NUM_RECS (app_cfg.h:46). */
#define AP510_BOND_NUM_CCCD 10U /* == APP_DB_NUM_CCCD (app_cfg.h:51). */

/* On-disk database header. These values were previously local to the Cordio
 * bond_store.c and are part of the frozen journal format. */
#define AP510_BOND_DB_MAGIC 0x31444241UL
#define AP510_BOND_DB_VERSION 1U

/*
 * On-disk key_mask bit values — identical to Cordio's DM_KEY_* constants
 * (vendor/cordio/cordio/ble-host/include/dm_api.h:350-353). They differ from
 * the host-neutral AP510_BOND_KEY_* event bits (bond_store.h), so the core
 * translates between the two on capture.
 */
#define AP510_BOND_DISK_KEY_LOCAL_LTK 0x01U
#define AP510_BOND_DISK_KEY_PEER_LTK 0x02U
#define AP510_BOND_DISK_KEY_IRK 0x04U
#define AP510_BOND_DISK_KEY_CSRK 0x08U
#define AP510_BOND_DISK_KEY_MASK 0x0FU

/* Mirror of Cordio bdAddr_t (uint8_t[6]). */
typedef uint8_t ap510_bond_addr_t[6];

/* Mirror of Cordio dmSecLtk_t: key[16] rand[8] ediv, 26 bytes. */
typedef struct {
    uint8_t key[AP510_BOND_KEY_LEN];
    uint8_t rand[8];
    uint16_t ediv;
} ap510_bond_ltk_t;

/* Mirror of Cordio dmSecIrk_t: key[16] bdAddr[6] addrType, 23 bytes. */
typedef struct {
    uint8_t key[AP510_BOND_KEY_LEN];
    uint8_t bd_addr[6];
    uint8_t addr_type;
} ap510_bond_irk_t;

/* Mirror of Cordio dmSecCsrk_t: key[16], 16 bytes. */
typedef struct {
    uint8_t key[AP510_BOND_KEY_LEN];
} ap510_bond_csrk_t;

/* One bonded peer, byte-for-byte the record the Cordio stack persisted. */
typedef struct {
    uint8_t valid;
    uint8_t addr_type;
    uint8_t key_mask;
    uint8_t local_ltk_sec_level;
    uint8_t peer_ltk_sec_level;
    uint8_t peer_addr_res;
    uint8_t reserved[2];
    ap510_bond_addr_t peer_addr;
    uint8_t address_padding[2];
    ap510_bond_ltk_t local_ltk;
    ap510_bond_ltk_t peer_ltk;
    ap510_bond_irk_t peer_irk;
    ap510_bond_csrk_t peer_csrk;
    uint16_t ccc[AP510_BOND_NUM_CCCD];
    uint32_t peer_sign_counter;
} ap510_bond_record_t;

/* The journal payload: header, local identity keys, and peer records. */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint8_t next_record;
    uint8_t reserved;
    uint8_t local_irk[AP510_BOND_KEY_LEN];
    uint8_t local_csrk[AP510_BOND_KEY_LEN];
    ap510_bond_record_t records[AP510_BOND_NUM_RECS];
} ap510_bond_database_t;

/* Returns the index of the record matching (peer_addr, peer_addr_type), or -1. */
int ap510_bond_core_find_record(const ap510_bond_database_t *db, const uint8_t peer_addr[6],
                                uint8_t peer_addr_type);

/*
 * Capture a host event into the database.
 *
 * PAIRING_COMPLETE (status 0): create or refresh the peer's record from the
 * event keys. A CCC_CHANGED event only updates ccc[0] of the peer's existing
 * record and leaves the keys alone; with no existing record it returns false
 * (nothing to update), matching the Cordio behavior of not persisting CCC
 * changes before pairing.
 *
 * Returns false when the event is unusable (no keys for a fresh pairing, no
 * existing record for a CCC change, NULL arguments).
 */
bool capture_record_evt(ap510_bond_database_t *db, const ap510_bond_evt_t *evt);

/* LTK lookup for the reconnect path: exact match on addr + addr_type, only
 * for records that actually carry a peer LTK. */
bool ap510_bond_core_get_ltk(const ap510_bond_database_t *db, const uint8_t peer_addr[6],
                             uint8_t peer_addr_type, uint8_t out_ltk[16]);

/* Sanity-check the in-RAM database header (magic/version/next_record). */
bool ap510_bond_core_database_valid(const ap510_bond_database_t *db);

/* Fresh database with the header stamped and every record erased. */
void ap510_bond_core_init(ap510_bond_database_t *db);

#endif
