/* SPDX-License-Identifier: BSD-3-Clause */
#include "bond_store_core.h"

#include <stddef.h>
#include <string.h>

/*
 * Layout pins.
 *
 * These values were measured from the actual Cordio headers with a probe
 * build (bdAddr_t/dmSecLtk_t/dmSecIrk_t/dmSecCsrk_t as compiled by
 * vendor/cordio/cordio/ble-host/include/dm_api.h), so the host-neutral
 * mirror produces byte-identical records and databases. The implicit padding
 * (one byte after peer_csrk so ccc lands at an even offset, trailing
 * alignment to 4) is mandated by the standard ABI rules for the uint16_t and
 * uint32_t members and reproduces identically on the ARM Cortex-M55 and the
 * host test compilers.
 */
_Static_assert(sizeof(ap510_bond_ltk_t) == 26U, "bond LTK mirror drifted from dmSecLtk_t");
_Static_assert(offsetof(ap510_bond_ltk_t, key) == 0U, "bond LTK key offset drifted");
_Static_assert(offsetof(ap510_bond_ltk_t, rand) == 16U, "bond LTK rand offset drifted");
_Static_assert(offsetof(ap510_bond_ltk_t, ediv) == 24U, "bond LTK ediv offset drifted");
_Static_assert(sizeof(ap510_bond_irk_t) == 23U, "bond IRK mirror drifted from dmSecIrk_t");
_Static_assert(offsetof(ap510_bond_irk_t, key) == 0U, "bond IRK key offset drifted");
_Static_assert(offsetof(ap510_bond_irk_t, bd_addr) == 16U, "bond IRK bd_addr offset drifted");
_Static_assert(offsetof(ap510_bond_irk_t, addr_type) == 22U, "bond IRK addr_type offset drifted");
_Static_assert(sizeof(ap510_bond_csrk_t) == 16U, "bond CSRK mirror drifted from dmSecCsrk_t");

_Static_assert(sizeof(ap510_bond_record_t) == 132U, "bond record size drifted from Cordio layout");
_Static_assert(offsetof(ap510_bond_record_t, valid) == 0U, "record valid offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, addr_type) == 1U, "record addr_type offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, key_mask) == 2U, "record key_mask offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, local_ltk_sec_level) == 3U,
               "record local_ltk_sec_level offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, peer_ltk_sec_level) == 4U,
               "record peer_ltk_sec_level offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, peer_addr_res) == 5U,
               "record peer_addr_res offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, reserved) == 6U, "record reserved offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, peer_addr) == 8U, "record peer_addr offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, address_padding) == 14U,
               "record address_padding offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, local_ltk) == 16U, "record local_ltk offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, peer_ltk) == 42U, "record peer_ltk offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, peer_irk) == 68U, "record peer_irk offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, peer_csrk) == 91U, "record peer_csrk offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, ccc) == 108U, "record ccc offset drifted");
_Static_assert(offsetof(ap510_bond_record_t, peer_sign_counter) == 128U,
               "record peer_sign_counter offset drifted");

_Static_assert(sizeof(ap510_bond_database_t) == 436U,
               "bond database size drifted from Cordio layout");
_Static_assert(offsetof(ap510_bond_database_t, magic) == 0U, "database magic offset drifted");
_Static_assert(offsetof(ap510_bond_database_t, version) == 4U, "database version offset drifted");
_Static_assert(offsetof(ap510_bond_database_t, next_record) == 6U,
               "database next_record offset drifted");
_Static_assert(offsetof(ap510_bond_database_t, local_irk) == 8U,
               "database local_irk offset drifted");
_Static_assert(offsetof(ap510_bond_database_t, local_csrk) == 24U,
               "database local_csrk offset drifted");
_Static_assert(offsetof(ap510_bond_database_t, records) == 40U, "database records offset drifted");

void ap510_bond_core_init(ap510_bond_database_t *db) {
    if (db == NULL) {
        return;
    }
    memset(db, 0, sizeof(*db));
    db->magic = AP510_BOND_DB_MAGIC;
    db->version = AP510_BOND_DB_VERSION;
}

bool ap510_bond_core_database_valid(const ap510_bond_database_t *db) {
    return (db != NULL) && (db->magic == AP510_BOND_DB_MAGIC) &&
           (db->version == AP510_BOND_DB_VERSION) && (db->next_record < AP510_BOND_NUM_RECS);
}

int ap510_bond_core_find_record(const ap510_bond_database_t *db, const uint8_t peer_addr[6],
                                uint8_t peer_addr_type) {
    if (db == NULL) {
        return -1;
    }
    for (size_t index = 0U; index < AP510_BOND_NUM_RECS; ++index) {
        const ap510_bond_record_t *record = &db->records[index];
        if ((record->valid != 0U) && (record->addr_type == peer_addr_type) &&
            (memcmp(record->peer_addr, peer_addr, 6U) == 0)) {
            return (int)index;
        }
    }
    return -1;
}

bool ap510_bond_core_get_ltk(const ap510_bond_database_t *db, const uint8_t peer_addr[6],
                             uint8_t peer_addr_type, uint8_t out_ltk[16]) {
    if ((db == NULL) || (peer_addr == NULL) || (out_ltk == NULL)) {
        return false;
    }
    const int index = ap510_bond_core_find_record(db, peer_addr, peer_addr_type);
    if (index < 0) {
        return false;
    }
    const ap510_bond_record_t *record = &db->records[index];
    if ((record->key_mask & AP510_BOND_DISK_KEY_PEER_LTK) == 0U) {
        return false;
    }
    memcpy(out_ltk, record->peer_ltk.key, AP510_BOND_KEY_LEN);
    return true;
}

bool capture_record_evt(ap510_bond_database_t *db, const ap510_bond_evt_t *evt) {
    if ((db == NULL) || (evt == NULL)) {
        return false;
    }

    size_t record_index = AP510_BOND_NUM_RECS;
    size_t free_index = AP510_BOND_NUM_RECS;
    for (size_t index = 0U; index < AP510_BOND_NUM_RECS; ++index) {
        const ap510_bond_record_t *record = &db->records[index];
        if (record->valid == 0U) {
            if (free_index == AP510_BOND_NUM_RECS) {
                free_index = index;
            }
        } else if ((record->addr_type == evt->peer_addr_type) &&
                   (memcmp(record->peer_addr, evt->peer_addr, 6U) == 0)) {
            record_index = index;
            break;
        }
    }

    if (evt->type == AP510_BOND_EVT_CCC_CHANGED) {
        /* CCC changes only refresh an existing bond; with no record there is
         * nothing to update and nothing to persist (same as the Cordio path
         * declining CCC-before-pairing). */
        if (record_index == AP510_BOND_NUM_RECS) {
            return false;
        }
        db->records[record_index].ccc[0] = evt->ccc_value;
        return true;
    }

    /* The event key bits (AP510_BOND_KEY_*) are the host-neutral encoding;
     * the journal stores the Cordio DM_KEY_* values (AP510_BOND_DISK_KEY_*),
     * so translate. */
    uint8_t disk_key_mask = 0U;
    if ((evt->keys.key_mask & AP510_BOND_KEY_PEER_LTK) != 0U) {
        disk_key_mask |= AP510_BOND_DISK_KEY_PEER_LTK;
    }
    if ((evt->keys.key_mask & AP510_BOND_KEY_IRK) != 0U) {
        disk_key_mask |= AP510_BOND_DISK_KEY_IRK;
    }
    if ((evt->keys.key_mask & AP510_BOND_KEY_CSRK) != 0U) {
        disk_key_mask |= AP510_BOND_DISK_KEY_CSRK;
    }
    if (disk_key_mask == 0U) {
        return false;
    }

    if (record_index == AP510_BOND_NUM_RECS) {
        record_index = (free_index != AP510_BOND_NUM_RECS) ? free_index : db->next_record;
        db->next_record = (uint8_t)((record_index + 1U) % AP510_BOND_NUM_RECS);
    }

    ap510_bond_record_t *record = &db->records[record_index];
    memset(record, 0, sizeof(*record));
    record->valid = 1U;
    record->addr_type = evt->peer_addr_type;
    record->key_mask = disk_key_mask;
    memcpy(record->peer_addr, evt->peer_addr, 6U);
    if ((evt->keys.key_mask & AP510_BOND_KEY_PEER_LTK) != 0U) {
        memcpy(record->peer_ltk.key, evt->keys.ltk, AP510_BOND_KEY_LEN);
    }
    if ((evt->keys.key_mask & AP510_BOND_KEY_IRK) != 0U) {
        memcpy(record->peer_irk.key, evt->keys.irk, AP510_BOND_KEY_LEN);
        memcpy(record->peer_irk.bd_addr, evt->peer_addr, 6U);
        record->peer_irk.addr_type = evt->peer_addr_type;
    }
    if ((evt->keys.key_mask & AP510_BOND_KEY_CSRK) != 0U) {
        memcpy(record->peer_csrk.key, evt->keys.csrk, AP510_BOND_KEY_LEN);
    }
    record->ccc[0] = evt->ccc_value;
    return true;
}
