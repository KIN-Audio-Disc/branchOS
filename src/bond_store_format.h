/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_BOND_STORE_FORMAT_H
#define AP510_BOND_STORE_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AP510_BOND_SLOT_SIZE 1024U
#define AP510_BOND_HEADER_SIZE 32U
#define AP510_BOND_CRC_OFFSET 16U
#define AP510_BOND_COMMIT_OFFSET 28U
#define AP510_BOND_PAYLOAD_CAPACITY (AP510_BOND_SLOT_SIZE - AP510_BOND_HEADER_SIZE)

typedef struct {
    const uint8_t *payload;
    uint32_t generation;
    uint16_t payload_length;
} ap510_bond_slot_info_t;

bool ap510_bond_slot_build(uint8_t slot[AP510_BOND_SLOT_SIZE], uint32_t generation,
                           const void *payload, uint16_t payload_length);
bool ap510_bond_slot_validate(const uint8_t slot[AP510_BOND_SLOT_SIZE],
                              ap510_bond_slot_info_t *info);
int ap510_bond_slot_select(const uint8_t slot0[AP510_BOND_SLOT_SIZE],
                           const uint8_t slot1[AP510_BOND_SLOT_SIZE], ap510_bond_slot_info_t *info);

#endif
