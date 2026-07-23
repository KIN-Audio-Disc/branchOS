/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "bond_store_format.h"

static void test_round_trip(void) {
    uint8_t slot[AP510_BOND_SLOT_SIZE];
    const uint8_t payload[] = {0x10, 0x20, 0x30, 0x40, 0x50};
    ap510_bond_slot_info_t info;

    assert(ap510_bond_slot_build(slot, 42U, payload, sizeof(payload)));
    assert(ap510_bond_slot_validate(slot, &info));
    assert(info.generation == 42U);
    assert(info.payload_length == sizeof(payload));
    assert(memcmp(info.payload, payload, sizeof(payload)) == 0);
}

static void test_invalid_build_arguments(void) {
    uint8_t slot[AP510_BOND_SLOT_SIZE];
    uint8_t payload[AP510_BOND_PAYLOAD_CAPACITY + 1U] = {0};

    assert(!ap510_bond_slot_build(NULL, 1U, payload, 1U));
    assert(!ap510_bond_slot_build(slot, 1U, NULL, 1U));
    assert(!ap510_bond_slot_build(slot, 1U, payload, 0U));
    assert(!ap510_bond_slot_build(slot, 1U, payload, sizeof(payload)));
}

static void test_torn_and_corrupt_slots(void) {
    uint8_t slot[AP510_BOND_SLOT_SIZE];
    uint8_t payload[] = {1, 2, 3, 4};

    memset(slot, 0xFF, sizeof(slot));
    assert(!ap510_bond_slot_validate(slot, NULL));

    assert(ap510_bond_slot_build(slot, 1U, payload, sizeof(payload)));
    slot[AP510_BOND_COMMIT_OFFSET] ^= 1U;
    assert(!ap510_bond_slot_validate(slot, NULL));

    assert(ap510_bond_slot_build(slot, 1U, payload, sizeof(payload)));
    slot[AP510_BOND_HEADER_SIZE + 2U] ^= 1U;
    assert(!ap510_bond_slot_validate(slot, NULL));

    assert(ap510_bond_slot_build(slot, 1U, payload, sizeof(payload)));
    slot[12] = 0U;
    slot[13] = 0U;
    slot[14] = 0U;
    slot[15] = 0U;
    assert(!ap510_bond_slot_validate(slot, NULL));
}

static void test_slot_selection(void) {
    uint8_t first[AP510_BOND_SLOT_SIZE];
    uint8_t second[AP510_BOND_SLOT_SIZE];
    const uint8_t payload0[] = {0xA0};
    const uint8_t payload1[] = {0xB0};
    ap510_bond_slot_info_t info;

    memset(first, 0xFF, sizeof(first));
    memset(second, 0xFF, sizeof(second));
    assert(ap510_bond_slot_select(first, second, &info) == -1);

    assert(ap510_bond_slot_build(first, 7U, payload0, sizeof(payload0)));
    assert(ap510_bond_slot_select(first, second, &info) == 0);
    assert(info.payload[0] == payload0[0]);

    assert(ap510_bond_slot_build(second, 8U, payload1, sizeof(payload1)));
    assert(ap510_bond_slot_select(first, second, &info) == 1);
    assert(info.payload[0] == payload1[0]);

    assert(ap510_bond_slot_build(first, UINT32_MAX, payload0, sizeof(payload0)));
    assert(ap510_bond_slot_build(second, 0U, payload1, sizeof(payload1)));
    assert(ap510_bond_slot_select(first, second, NULL) == 1);
}

int main(void) {
    test_round_trip();
    test_invalid_build_arguments();
    test_torn_and_corrupt_slots();
    test_slot_selection();
    return 0;
}
