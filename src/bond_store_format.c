/* SPDX-License-Identifier: BSD-3-Clause */
#include "bond_store_format.h"

#include <string.h>

#define AP510_BOND_MAGIC 0x424C5041UL /* "APLB" in little-endian storage. */
#define AP510_BOND_FORMAT_VERSION 1U
#define AP510_BOND_COMMITTED 0xC04D17EDUL

static uint16_t read_u16(const uint8_t *source) {
    return (uint16_t)source[0] | ((uint16_t)source[1] << 8U);
}

static uint32_t read_u32(const uint8_t *source) {
    return (uint32_t)source[0] | ((uint32_t)source[1] << 8U) | ((uint32_t)source[2] << 16U) |
           ((uint32_t)source[3] << 24U);
}

static void write_u16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
}

static void write_u32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
    destination[2] = (uint8_t)(value >> 16U);
    destination[3] = (uint8_t)(value >> 24U);
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t length) {
    while (length-- != 0U) {
        crc ^= *data++;
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320UL & mask);
        }
    }
    return crc;
}

static uint32_t slot_crc(const uint8_t *slot, uint16_t payload_length) {
    uint32_t crc = crc32_update(UINT32_MAX, slot, 16U);
    crc = crc32_update(crc, slot + AP510_BOND_HEADER_SIZE, payload_length);
    return ~crc;
}

bool ap510_bond_slot_build(uint8_t slot[AP510_BOND_SLOT_SIZE], uint32_t generation,
                           const void *payload, uint16_t payload_length) {
    if ((slot == NULL) || (payload == NULL) || (payload_length == 0U) ||
        (payload_length > AP510_BOND_PAYLOAD_CAPACITY)) {
        return false;
    }

    memset(slot, 0xFF, AP510_BOND_SLOT_SIZE);
    write_u32(slot, AP510_BOND_MAGIC);
    write_u16(slot + 4U, AP510_BOND_FORMAT_VERSION);
    write_u16(slot + 6U, AP510_BOND_HEADER_SIZE);
    write_u32(slot + 8U, generation);
    write_u32(slot + 12U, payload_length);
    memcpy(slot + AP510_BOND_HEADER_SIZE, payload, payload_length);
    write_u32(slot + 16U, slot_crc(slot, payload_length));
    write_u32(slot + AP510_BOND_COMMIT_OFFSET, AP510_BOND_COMMITTED);
    return true;
}

bool ap510_bond_slot_validate(const uint8_t slot[AP510_BOND_SLOT_SIZE],
                              ap510_bond_slot_info_t *info) {
    if ((slot == NULL) || (read_u32(slot) != AP510_BOND_MAGIC) ||
        (read_u16(slot + 4U) != AP510_BOND_FORMAT_VERSION) ||
        (read_u16(slot + 6U) != AP510_BOND_HEADER_SIZE) ||
        (read_u32(slot + AP510_BOND_COMMIT_OFFSET) != AP510_BOND_COMMITTED)) {
        return false;
    }

    const uint32_t stored_length = read_u32(slot + 12U);
    if ((stored_length == 0U) || (stored_length > AP510_BOND_PAYLOAD_CAPACITY) ||
        (read_u32(slot + 16U) != slot_crc(slot, (uint16_t)stored_length))) {
        return false;
    }

    if (info != NULL) {
        info->payload = slot + AP510_BOND_HEADER_SIZE;
        info->generation = read_u32(slot + 8U);
        info->payload_length = (uint16_t)stored_length;
    }
    return true;
}

int ap510_bond_slot_select(const uint8_t slot0[AP510_BOND_SLOT_SIZE],
                           const uint8_t slot1[AP510_BOND_SLOT_SIZE],
                           ap510_bond_slot_info_t *info) {
    ap510_bond_slot_info_t first;
    ap510_bond_slot_info_t second;
    const bool first_valid = ap510_bond_slot_validate(slot0, &first);
    const bool second_valid = ap510_bond_slot_validate(slot1, &second);

    if (!first_valid && !second_valid) {
        return -1;
    }

    const bool choose_second =
        second_valid && (!first_valid || ((int32_t)(second.generation - first.generation) > 0));
    if (info != NULL) {
        *info = choose_second ? second : first;
    }
    return choose_second ? 1 : 0;
}
