/* SPDX-License-Identifier: BSD-3-Clause */
/* A/B generation + CRC-32 peer store modelled on
 * branchOS/src/bond_store_format.c: one monotonic generation counter, two
 * slots, CRC-32 over slot header[0..16) + payload, commit barrier, select the
 * valid highest generation; a corrupt slot falls back to the other. */
#include "streetpass/streetpass_abi.h"
#include "streetpass/streetpass_modules.h"

#include <string.h>

void sp_store_write_u16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
}

void sp_store_write_u32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
    destination[2] = (uint8_t)(value >> 16U);
    destination[3] = (uint8_t)(value >> 24U);
}

uint32_t sp_store_crc32_update(uint32_t crc, const uint8_t *data, uint16_t length) {
    for (uint16_t i = 0U; i < length; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320UL & mask);
        }
    }
    return crc;
}

static uint32_t slot_crc(const uint8_t *slot, uint16_t payload_length) {
    uint32_t crc = sp_store_crc32_update(0xFFFFFFFFUL, slot, SP_LIMIT_STORE_CRC_OFFSET);
    crc = sp_store_crc32_update(crc, slot + SP_LIMIT_STORE_HEADER_SIZE, payload_length);
    return ~crc;
}

bool sp_store_slot_build(uint8_t slot[SP_LIMIT_STORE_SLOT_SIZE], uint32_t generation,
                         const uint8_t *payload, uint16_t payload_len) {
    if (slot == NULL || payload == NULL || payload_len == 0U ||
        payload_len > SP_LIMIT_STORE_PAYLOAD_CAPACITY) {
        return false;
    }
    memset(slot, 0xFF, SP_LIMIT_STORE_SLOT_SIZE);
    sp_store_write_u32(slot, SP_LIMIT_STORE_MAGIC);
    sp_store_write_u16(slot + 4U, SP_LIMIT_STORE_FORMAT_VERSION);
    sp_store_write_u16(slot + 6U, SP_LIMIT_STORE_HEADER_SIZE);
    sp_store_write_u32(slot + 8U, generation);
    sp_store_write_u32(slot + 12U, payload_len);
    memcpy(slot + SP_LIMIT_STORE_HEADER_SIZE, payload, payload_len);
    sp_store_write_u32(slot + SP_LIMIT_STORE_CRC_OFFSET, slot_crc(slot, payload_len));
    sp_store_write_u32(slot + SP_LIMIT_STORE_COMMIT_OFFSET, SP_LIMIT_STORE_COMMITTED);
    return true;
}

bool sp_store_slot_validate(const uint8_t slot[SP_LIMIT_STORE_SLOT_SIZE],
                            uint32_t *generation, const uint8_t **payload,
                            uint16_t *payload_len) {
    if (slot == NULL) {
        return false;
    }
    const uint32_t magic = sp_u32_le(slot);
    const uint32_t committed = sp_u32_le(slot + SP_LIMIT_STORE_COMMIT_OFFSET);
    const uint32_t stored_len = sp_u32_le(slot + 12U);
    if (magic != SP_LIMIT_STORE_MAGIC ||
        sp_u16_le(slot + 4U) != SP_LIMIT_STORE_FORMAT_VERSION ||
        sp_u16_le(slot + 6U) != SP_LIMIT_STORE_HEADER_SIZE ||
        committed != SP_LIMIT_STORE_COMMITTED || stored_len == 0U ||
        stored_len > SP_LIMIT_STORE_PAYLOAD_CAPACITY ||
        sp_u32_le(slot + SP_LIMIT_STORE_CRC_OFFSET) != slot_crc(slot, (uint16_t)stored_len)) {
        return false;
    }
    if (generation != NULL) {
        *generation = sp_u32_le(slot + 8U);
    }
    if (payload != NULL) {
        *payload = slot + SP_LIMIT_STORE_HEADER_SIZE;
    }
    if (payload_len != NULL) {
        *payload_len = (uint16_t)stored_len;
    }
    return true;
}

int sp_store_slot_select(const uint8_t slot0[SP_LIMIT_STORE_SLOT_SIZE],
                         const uint8_t slot1[SP_LIMIT_STORE_SLOT_SIZE],
                         uint32_t *generation, const uint8_t **payload,
                         uint16_t *payload_len) {
    uint32_t gen0 = 0U;
    uint32_t gen1 = 0U;
    const uint8_t *payload0 = NULL;
    const uint8_t *payload1 = NULL;
    uint16_t len0 = 0U;
    uint16_t len1 = 0U;
    const bool valid0 = sp_store_slot_validate(slot0, &gen0, &payload0, &len0);
    const bool valid1 = sp_store_slot_validate(slot1, &gen1, &payload1, &len1);
    if (!valid0 && !valid1) {
        return -1;
    }
    const bool choose_second = valid1 && (!valid0 || (int32_t)(gen1 - gen0) > 0);
    if (generation != NULL) {
        *generation = choose_second ? gen1 : gen0;
    }
    if (payload != NULL) {
        *payload = choose_second ? payload1 : payload0;
    }
    if (payload_len != NULL) {
        *payload_len = choose_second ? len1 : len0;
    }
    return choose_second ? 1 : 0;
}

sp_refusal_t sp_store_encode_records(const sp_encounter_t *records, uint16_t count,
                                     uint8_t *payload, uint16_t cap, uint16_t *len) {
    if (records == NULL || payload == NULL || len == NULL || cap < 1U) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    if (count > SP_LIMIT_ENCOUNTER_CAPACITY) {
        return SP_REFUSAL_STORE_FULL;
    }
    const uint16_t needed = (uint16_t)(1U + count * SP_LIMIT_ENCOUNTER_WIRE_BYTES);
    if (needed > cap) {
        return SP_REFUSAL_STORE_FULL;
    }
    payload[0] = (uint8_t)count;
    for (uint16_t i = 0U; i < count; ++i) {
        const sp_encounter_t *enc = &records[i];
        uint8_t *out = payload + 1U + i * SP_LIMIT_ENCOUNTER_WIRE_BYTES;
        memcpy(out, enc->peer_pubkey_hash, SP_LIMIT_DIGEST_LEN);
        memcpy(out + 8U, enc->avatar_digest, SP_LIMIT_DIGEST_LEN);
        sp_store_write_u32(out + 16U, enc->seen_at_ticks);
        out[20] = (uint8_t)enc->rssi_i8;
        out[21] = enc->transport;
        out[22] = enc->flags;
        memcpy(out + 23U, enc->chart_summary, SP_LIMIT_TOP_GENRES);
    }
    *len = needed;
    return SP_REFUSAL_NONE;
}

sp_refusal_t sp_store_decode_records(const uint8_t *payload, uint16_t len,
                                     sp_encounter_t *out, uint16_t cap, uint16_t *count) {
    if (payload == NULL || out == NULL || count == NULL || len < 1U) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    const uint16_t records = payload[0];
    const uint16_t needed = (uint16_t)(1U + records * SP_LIMIT_ENCOUNTER_WIRE_BYTES);
    if (records > SP_LIMIT_ENCOUNTER_CAPACITY || needed != len) {
        return SP_REFUSAL_MALFORMED_PACKET;
    }
    if (cap < records) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    memset(out, 0, (size_t)records * sizeof(*out));
    for (uint16_t i = 0U; i < records; ++i) {
        const uint8_t *in = payload + 1U + i * SP_LIMIT_ENCOUNTER_WIRE_BYTES;
        sp_encounter_t *enc = &out[i];
        memcpy(enc->peer_pubkey_hash, in, SP_LIMIT_DIGEST_LEN);
        memcpy(enc->avatar_digest, in + 8U, SP_LIMIT_DIGEST_LEN);
        enc->seen_at_ticks = sp_u32_le(in + 16U);
        enc->rssi_i8 = (int8_t)in[20];
        enc->transport = in[21];
        enc->flags = in[22];
        if (enc->transport == SP_TRANSPORT_NONE ||
            enc->transport > SP_TRANSPORT_OFFLINE_FILE) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        memcpy(enc->chart_summary, in + 23U, SP_LIMIT_TOP_GENRES);
    }
    *count = records;
    return SP_REFUSAL_NONE;
}

void sp_store_init(sp_peer_store_t *store) {
    if (store != NULL) {
        memset(store, 0, sizeof(*store));
    }
}

sp_refusal_t sp_store_load(const sp_peer_store_t *store, sp_encounter_t *out,
                           uint16_t cap, uint16_t *count, uint32_t *generation) {
    if (store == NULL || out == NULL || count == NULL || generation == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    uint32_t gen = 0U;
    const uint8_t *payload = NULL;
    uint16_t payload_len = 0U;
    const int selected = sp_store_slot_select(store->slots[0], store->slots[1],
                                              &gen, &payload, &payload_len);
    if (selected < 0) {
        if (store->generation != 0U) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        *count = 0U;
        *generation = 0U;
        return SP_REFUSAL_NONE;
    }
    uint16_t records = 0U;
    const sp_refusal_t refusal = sp_store_decode_records(payload, payload_len,
                                                         out, cap, &records);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    *count = records;
    *generation = gen;
    return SP_REFUSAL_NONE;
}

sp_refusal_t sp_store_commit(sp_peer_store_t *store, const sp_encounter_t *records,
                             uint16_t count, uint32_t *generation_out) {
    if (store == NULL || generation_out == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    uint8_t payload[SP_LIMIT_STORE_PAYLOAD_CAPACITY];
    uint16_t payload_len = 0U;
    sp_refusal_t refusal = sp_store_encode_records(records, count, payload,
                                                   sizeof(payload), &payload_len);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    uint32_t active_generation = 0U;
    const int selected = sp_store_slot_select(store->slots[0], store->slots[1],
                                              &active_generation, NULL, NULL);
    if (active_generation == 0xFFFFFFFFUL) {
        return SP_REFUSAL_REPLAY_REJECTED;
    }
    const uint32_t next_generation = active_generation + 1U;
    const int target = selected == 0 ? 1 : 0;
    if (!sp_store_slot_build(store->slots[target], next_generation, payload, payload_len)) {
        return SP_REFUSAL_STORE_FULL;
    }
    store->generation = next_generation;
    *generation_out = next_generation;
    return SP_REFUSAL_NONE;
}

sp_refusal_t sp_store_commit_guarded(sp_peer_store_t *store,
                                     const sp_encounter_t *records, uint16_t count,
                                     uint32_t expected_generation, uint32_t *generation_out) {
    if (store == NULL || generation_out == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    uint32_t active_generation = 0U;
    (void)sp_store_slot_select(store->slots[0], store->slots[1], &active_generation,
                               NULL, NULL);
    /* expected_generation is the base generation the caller last loaded;
     * any stale or future base is a replay, never a silent overwrite. */
    if (expected_generation != active_generation) {
        return SP_REFUSAL_REPLAY_REJECTED;
    }
    return sp_store_commit(store, records, count, generation_out);
}
