/* SPDX-License-Identifier: BSD-3-Clause */
/* A/B generation + CRC-32 peer store: slot build/validate/select, recovery
 * from one corrupt slot, STORE_FULL capacity refusal and replay protection. */
#include "streetpass/streetpass_abi.h"
#include "streetpass/streetpass_modules.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            return 1;                                                                  \
        }                                                                              \
    } while (0)

static sp_encounter_t make_encounter(uint8_t seed, uint32_t ticks) {
    sp_encounter_t enc;
    memset(&enc, 0, sizeof(enc));
    memset(enc.peer_pubkey_hash, seed, 8U);
    memset(enc.avatar_digest, (uint8_t)(seed ^ 0x55U), 8U);
    enc.seen_at_ticks = ticks;
    enc.rssi_i8 = (int8_t)(-30 - seed);
    enc.transport = SP_TRANSPORT_OFFLINE_FILE;
    enc.flags = SP_LIMIT_CONSENT_ALL;
    enc.chart_summary[0] = 3U;
    enc.chart_summary[1] = 5U;
    enc.chart_summary[2] = 8U;
    return enc;
}

int main(void) {
    sp_peer_store_t store;
    sp_store_init(&store);
    sp_encounter_t loaded[SP_LIMIT_ENCOUNTER_CAPACITY];
    uint16_t count = 0U;
    uint32_t generation = 0U;
    CHECK(sp_store_load(&store, loaded, SP_LIMIT_ENCOUNTER_CAPACITY, &count,
                        &generation) == SP_REFUSAL_NONE);
    CHECK(count == 0U && generation == 0U);
    CHECK(sp_store_slot_select(store.slots[0], store.slots[1], NULL, NULL, NULL) == -1);

    /* Commit generation 1 -> slot 0, then generation 2 -> slot 1. */
    sp_encounter_t records[SP_LIMIT_ENCOUNTER_CAPACITY];
    records[0] = make_encounter(0x11U, 100U);
    uint32_t gen = 0U;
    CHECK(sp_store_commit_guarded(&store, records, 1U, 0U, &gen) == SP_REFUSAL_NONE);
    CHECK(gen == 1U && store.generation == 1U);
    CHECK(sp_store_slot_select(store.slots[0], store.slots[1], NULL, NULL, NULL) == 0);
    records[1] = make_encounter(0x22U, 120U);
    CHECK(sp_store_commit_guarded(&store, records, 2U, 1U, &gen) == SP_REFUSAL_NONE);
    CHECK(gen == 2U && store.generation == 2U);
    CHECK(sp_store_slot_select(store.slots[0], store.slots[1], NULL, NULL, NULL) == 1);
    CHECK(sp_store_load(&store, loaded, SP_LIMIT_ENCOUNTER_CAPACITY, &count,
                        &generation) == SP_REFUSAL_NONE);
    CHECK(generation == 2U && count == 2U);
    CHECK(memcmp(&loaded[0], &records[0], sizeof(records[0])) == 0);
    CHECK(memcmp(&loaded[1], &records[1], sizeof(records[1])) == 0);

    /* Replay protection: stale expected generation is refused. */
    CHECK(sp_store_commit_guarded(&store, records, 1U, 1U, &gen) == SP_REFUSAL_REPLAY_REJECTED);
    CHECK(sp_store_commit_guarded(&store, records, 1U, 3U, &gen) == SP_REFUSAL_REPLAY_REJECTED);

    CHECK(sp_store_slot_select(store.slots[0], store.slots[1], NULL, NULL, NULL) == 1);

    /* Corrupt the active slot (B): falls back to A (generation 1). */
    store.slots[1][SP_LIMIT_STORE_CRC_OFFSET] ^= 0x01U;
    CHECK(sp_store_slot_validate(store.slots[1], NULL, NULL, NULL) == false);
    CHECK(sp_store_slot_select(store.slots[0], store.slots[1], NULL, NULL, NULL) == 0);
    CHECK(sp_store_load(&store, loaded, SP_LIMIT_ENCOUNTER_CAPACITY, &count,
                        &generation) == SP_REFUSAL_NONE);
    CHECK(generation == 1U && count == 1U);
    CHECK(memcmp(&loaded[0], &records[0], sizeof(records[0])) == 0);

    /* Commit generation 2 again into the inactive (corrupt) slot B. */
    CHECK(sp_store_commit(&store, records, 2U, &gen) == SP_REFUSAL_NONE);
    CHECK(gen == 2U && sp_store_slot_select(store.slots[0], store.slots[1], NULL, NULL, NULL) == 1);

    /* Corrupt slot A: B still recovers. */
    store.slots[0][SP_LIMIT_STORE_COMMIT_OFFSET] = 0U;
    CHECK(sp_store_load(&store, loaded, SP_LIMIT_ENCOUNTER_CAPACITY, &count,
                        &generation) == SP_REFUSAL_NONE);
    CHECK(generation == 2U && count == 2U);

    /* Both slots corrupt -> MALFORMED_PACKET (never a silent empty store). */
    store.slots[1][SP_LIMIT_STORE_CRC_OFFSET] ^= 0x01U;
    CHECK(sp_store_slot_select(store.slots[0], store.slots[1], NULL, NULL, NULL) == -1);
    CHECK(sp_store_load(&store, loaded, SP_LIMIT_ENCOUNTER_CAPACITY, &count,
                        &generation) == SP_REFUSAL_MALFORMED_PACKET);

    /* Capacity refusal STORE_FULL, never a silent overwrite or drop. */
    sp_store_init(&store);
    for (uint8_t i = 0U; i < SP_LIMIT_ENCOUNTER_CAPACITY; ++i) {
        records[i] = make_encounter((uint8_t)(0x40U + i), 200U + i);
    }
    CHECK(sp_store_commit(&store, records, SP_LIMIT_ENCOUNTER_CAPACITY, &gen) ==
          SP_REFUSAL_NONE);
    CHECK(sp_store_commit(&store, records, (uint16_t)(SP_LIMIT_ENCOUNTER_CAPACITY + 1U),
                          &gen) == SP_REFUSAL_STORE_FULL);
    CHECK(store.generation == 1U);

    /* Malformed payload / bad CRC / bad transport in decoded records. */
    uint8_t payload[SP_LIMIT_STORE_PAYLOAD_CAPACITY];
    uint16_t payload_len = 0U;
    CHECK(sp_store_encode_records(records, 2U, payload, sizeof(payload), &payload_len) ==
          SP_REFUSAL_NONE);
    CHECK(sp_store_decode_records(payload, payload_len, loaded,
                                  SP_LIMIT_ENCOUNTER_CAPACITY, &count) == SP_REFUSAL_NONE);
    CHECK(count == 2U);
    payload[1U + 21U] = SP_TRANSPORT_NONE; /* transport of record 0 */
    CHECK(sp_store_decode_records(payload, payload_len, loaded,
                                  SP_LIMIT_ENCOUNTER_CAPACITY, &count) ==
          SP_REFUSAL_MALFORMED_PACKET);
    CHECK(sp_store_slot_build(store.slots[0], 3U, payload, 0U) == false);
    printf("store: A/B generation, CRC-32 recovery, STORE_FULL and replay OK\n");
    return 0;
}
