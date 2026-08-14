/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host-neutral bond-store core tests (docs/BLE_MIGRATION.md §3 P2 item 4).
 *
 * Round-trips a PAIRING_COMPLETE event into the journal database and back out
 * through get_ltk, exercises CCC_CHANGED updates, and pins the serialized
 * record bytes against a golden fixture. The golden fixture is the on-disk
 * contract: the MRAM dual-slot format (bond_store_format.c) is unchanged, so
 * the record bytes a captured event produces must never drift. Any change to
 * the ap510_bond_record_t layout trips either the _Static_asserts in
 * bond_store_core.c or this memcmp.
 */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "bond_store_core.h"
#include "bond_store_format.h"

static const uint8_t kPeerAddr[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
static const uint8_t kPeerAddrType = 1U;

static const uint8_t kLtk[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F};
static const uint8_t kIrk[16] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                                 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F};
static const uint8_t kCsrk[16] = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
                                  0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F};

/*
 * Golden fixture: the serialized first record after capturing the pairing
 * event below. Pins the frozen on-disk record layout (offsets, sizes, and
 * implicit padding — the one byte before ccc and the trailing alignment) as
 * produced by the Cordio-typed ap510_bond_record_t; see the _Static_asserts
 * in bond_store_core.c for the offset-level pins.
 */
static const uint8_t kGoldenRecord[132] = {
    0x01, 0x01, 0x0E, 0x00, 0x00, 0x00, 0x00, 0x00, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02,
    0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
    0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
    0x01, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D,
    0x2E, 0x2F, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static ap510_bond_evt_t make_pairing_event(void) {
    ap510_bond_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = AP510_BOND_EVT_PAIRING_COMPLETE;
    evt.conn_handle = 1U;
    evt.status = 0U;
    evt.ccc_value = 0x0003U;
    memcpy(evt.peer_addr, kPeerAddr, sizeof(evt.peer_addr));
    evt.peer_addr_type = kPeerAddrType;
    evt.keys.key_mask = AP510_BOND_KEY_PEER_LTK | AP510_BOND_KEY_IRK | AP510_BOND_KEY_CSRK;
    memcpy(evt.keys.ltk, kLtk, sizeof(evt.keys.ltk));
    memcpy(evt.keys.irk, kIrk, sizeof(evt.keys.irk));
    memcpy(evt.keys.csrk, kCsrk, sizeof(evt.keys.csrk));
    return evt;
}

/* (1) Round-trip: a PAIRING_COMPLETE event lands the LTK so get_ltk returns
 * the exact key, and the journal payload still passes slot build/validate. */
static void test_round_trip(void) {
    ap510_bond_database_t db;
    ap510_bond_core_init(&db);
    assert(ap510_bond_core_database_valid(&db));

    const ap510_bond_evt_t evt = make_pairing_event();
    assert(capture_record_evt(&db, &evt));
    assert(ap510_bond_core_database_valid(&db));

    uint8_t out_ltk[16];
    assert(ap510_bond_core_get_ltk(&db, kPeerAddr, kPeerAddrType, out_ltk));
    assert(memcmp(out_ltk, kLtk, sizeof(kLtk)) == 0);

    /* The captured database survives the journal round-trip intact: build a
     * slot and read the payload back (the on-disk framing contract). */
    uint8_t slot[AP510_BOND_SLOT_SIZE];
    ap510_bond_slot_info_t info;
    assert(ap510_bond_slot_build(slot, 1U, &db, sizeof(db)));
    assert(ap510_bond_slot_validate(slot, &info));
    assert(info.payload_length == sizeof(db));
    /* This test verifies the on-disk framing contract: the deserialized payload
     * must be byte-identical to the in-memory database that was serialized.
     * Padding bytes are part of that contract (the slot holds a flat copy). */
    // NOLINTNEXTLINE(bugprone-suspicious-memory-comparison)
    assert(memcmp(info.payload, &db, sizeof(db)) == 0);
}

/* (2) get_ltk miss: an unknown peer (and an unknown address type for a known
 * peer) must not return a key. */
static void test_get_ltk_miss(void) {
    ap510_bond_database_t db;
    ap510_bond_core_init(&db);

    const ap510_bond_evt_t evt = make_pairing_event();
    assert(capture_record_evt(&db, &evt));

    uint8_t out_ltk[16];
    const uint8_t unknown[6] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    assert(!ap510_bond_core_get_ltk(&db, unknown, kPeerAddrType, out_ltk));
    assert(!ap510_bond_core_get_ltk(&db, kPeerAddr, (uint8_t)(kPeerAddrType ^ 1U), out_ltk));
    assert(!ap510_bond_core_get_ltk(&db, kPeerAddr, kPeerAddrType, NULL));
}

/* (3) CCC_CHANGED updates the stored client configuration without touching
 * the keys, and the pairing-complete trigger set still round-trips. */
static void test_ccc_update(void) {
    ap510_bond_database_t db;
    ap510_bond_core_init(&db);

    const ap510_bond_evt_t pairing = make_pairing_event();
    assert(capture_record_evt(&db, &pairing));
    assert(db.records[0].ccc[0] == 0x0003U);

    ap510_bond_evt_t ccc;
    memset(&ccc, 0, sizeof(ccc));
    ccc.type = AP510_BOND_EVT_CCC_CHANGED;
    ccc.conn_handle = 1U;
    ccc.ccc_value = 0x0000U;
    memcpy(ccc.peer_addr, kPeerAddr, sizeof(ccc.peer_addr));
    ccc.peer_addr_type = kPeerAddrType;

    assert(capture_record_evt(&db, &ccc));
    assert(db.records[0].ccc[0] == 0x0000U);

    uint8_t out_ltk[16];
    assert(ap510_bond_core_get_ltk(&db, kPeerAddr, kPeerAddrType, out_ltk));
    assert(memcmp(out_ltk, kLtk, sizeof(kLtk)) == 0);

    /* A CCC change for a peer that was never paired must not create a record
     * or persist anything. */
    ap510_bond_database_t fresh;
    ap510_bond_core_init(&fresh);
    assert(!capture_record_evt(&fresh, &ccc));
    assert(fresh.records[0].valid == 0U);
    assert(fresh.records[0].ccc[0] == 0U);
}

/* (4) Byte-compat golden: the serialized record after a fixture pairing event
 * matches the pinned on-disk bytes exactly. */
static void test_byte_golden(void) {
    ap510_bond_database_t db;
    ap510_bond_core_init(&db);

    const ap510_bond_evt_t evt = make_pairing_event();
    assert(capture_record_evt(&db, &evt));
    /* This test pins the on-disk record layout against a golden byte fixture.
     * Padding bytes are explicit zeros in the golden and are part of the frozen
     * contract — any layout change must update the golden, not just the fields. */
    // NOLINTNEXTLINE(bugprone-suspicious-memory-comparison)
    assert(memcmp(&db.records[0], kGoldenRecord, sizeof(kGoldenRecord)) == 0);
}

/* A pairing event with no keys, or with unknown key bits only, must be
 * declined exactly like the Cordio capture path declining keyless records. */
static void test_keyless_pairing_declined(void) {
    ap510_bond_database_t db;
    ap510_bond_core_init(&db);

    ap510_bond_evt_t evt = make_pairing_event();
    evt.keys.key_mask = 0U;
    assert(!capture_record_evt(&db, &evt));
    assert(db.records[0].valid == 0U);

    evt.keys.key_mask = 0x80U; /* unknown bit only */
    assert(!capture_record_evt(&db, &evt));

    assert(!capture_record_evt(&db, NULL));
    assert(!capture_record_evt(NULL, &evt));
}

int main(void) {
    test_round_trip();
    test_get_ltk_miss();
    test_ccc_update();
    test_byte_golden();
    test_keyless_pairing_declined();
    return 0;
}
