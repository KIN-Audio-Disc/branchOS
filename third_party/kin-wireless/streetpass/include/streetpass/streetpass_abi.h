/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * kin-streetpass/1 — portable Avatar codec, encounter state machine and A/B
 * generation peer store. Host-neutral, allocation-free, integer/POD only.
 * No radio, clock, allocator, float or callback is issued by this engine:
 * every input and refusal is a fixed POD record supplied or returned by the
 * caller. Hardware reality: Apollo510L BTDM v1.4.0 has NO PAwR; Phase 1 makes
 * no on-device RF, HIL, flash or power claim.
 *
 * Enum values, limits and struct widths come from abi/abi.json via the
 * generated header; this file adds the C surface built on them.
 */
#ifndef STREETPASS_PUBLIC_ABI_H
#define STREETPASS_PUBLIC_ABI_H

#include <stdbool.h>
#include <stdint.h>

/* The generated authority lives in this engine's abi/generated directory.
 * The relative include keeps the public header usable with only `include/`
 * on the consumer's include path. */
#include "../../abi/generated/streetpass_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t flags;                     /* SP_LIMIT_CONSENT_* bitmask; birthday/region OFF by default */
    uint8_t username_len;              /* <= SP_LIMIT_USERNAME_MAX, UTF-8 byte length */
    uint8_t username[SP_LIMIT_USERNAME_MAX];
    uint32_t release_id;               /* now_playing (0 when withheld/unknown) */
    uint16_t track_no;                 /* now_playing (0 when withheld/unknown) */
    uint8_t top_genres[SP_LIMIT_TOP_GENRES];
    uint8_t birthday_mm;               /* 0 when withheld; no year is collected */
    uint8_t birthday_dd;               /* 0 when withheld */
    uint16_t region;                   /* 0 when withheld */
    uint8_t avatar_digest[SP_LIMIT_DIGEST_LEN];
    uint8_t pubkey_hash[SP_LIMIT_DIGEST_LEN];
} sp_avatar_profile_t;

/* Receiver-side encounter record; dedupe key is (peer_pubkey_hash,
 * avatar_digest, transport). No global account ID is ever invented. */
typedef struct {
    uint8_t peer_pubkey_hash[SP_LIMIT_DIGEST_LEN];
    uint8_t avatar_digest[SP_LIMIT_DIGEST_LEN];
    uint32_t seen_at_ticks;
    int8_t rssi_i8;
    uint8_t transport;                 /* SP_TRANSPORT_* */
    uint8_t flags;                     /* received consent bitmask */
    uint8_t chart_summary[SP_LIMIT_TOP_GENRES]; /* top_genres gated by consent, never history */
} sp_encounter_t;

/* One deterministic <=31 B PaWr subevent chunk. */
typedef struct {
    uint8_t kind;                      /* SP_LIMIT_CHUNK_KIND_AVATAR */
    uint8_t chunk_index;               /* 0-based */
    uint8_t chunk_count;               /* 1..SP_LIMIT_CHUNK_COUNT_MAX */
    uint8_t pubkey_hash[SP_LIMIT_DIGEST_LEN];
    uint8_t avatar_digest[SP_LIMIT_DIGEST_LEN];
    uint8_t payload[SP_LIMIT_CHUNK_PAYLOAD];
    uint8_t payload_len;
} sp_chunk_t;

/* mb_event_t-style input for the pure state machine. */
typedef struct {
    uint8_t type;                      /* SP_EVT_* */
    uint8_t transport;                 /* SP_TRANSPORT_* */
    uint8_t flags;                     /* input flags (reserved, 0) */
    int8_t rssi_i8;                    /* receiver-side observation */
    uint32_t seen_at_ticks;            /* receiver-side clock, supplied by caller */
    uint16_t payload_len;
    uint8_t payload[SP_LIMIT_FRAME_MAX];
} sp_event_t;

typedef struct {
    uint8_t active;
    uint8_t transport;
    uint8_t chunk_count;
    uint8_t received_mask;             /* bit i set when chunk i accepted */
    uint8_t pubkey_hash[SP_LIMIT_DIGEST_LEN];
    uint8_t avatar_digest[SP_LIMIT_DIGEST_LEN];
    uint16_t frame_len;
    uint8_t frame[SP_LIMIT_FRAME_MAX];
} sp_reassembler_t;

typedef struct {
    uint8_t state;                     /* SP_STATE_* */
    uint8_t refusal_count;             /* refusals surfaced by the last step */
    uint8_t last_refusal;              /* primary refusal of the last step */
    uint8_t reserved;
    uint16_t encounter_count;
    sp_reassembler_t rx;
    sp_encounter_t encounters[SP_LIMIT_ENCOUNTER_CAPACITY];
} sp_engine_t;

/* A/B generation + CRC-32 slot store modelled on branchOS/src/bond_store_format.c. */
typedef struct {
    uint32_t generation;
    uint8_t slots[2][SP_LIMIT_STORE_SLOT_SIZE];
} sp_peer_store_t;

/* Refusal vocabulary (abi.json) and generated names. */
const char *sp_refusal_name(sp_refusal_t refusal);
const char *sp_event_name(sp_event_code_t event);
const char *sp_state_name(sp_state_code_t state);
const char *sp_transport_name(sp_transport_t transport);
int sp_abi_version(void);

/* Codec: CRC-32, COBS, versioned TLV, consent gating. */
uint32_t sp_crc32(const uint8_t *data, uint16_t len);
sp_refusal_t sp_cobs_encode(const uint8_t *raw, uint16_t raw_len,
                            uint8_t *frame, uint16_t frame_cap, uint16_t *frame_len);
sp_refusal_t sp_cobs_decode(const uint8_t *frame, uint16_t frame_len,
                            uint8_t *raw, uint16_t raw_cap, uint16_t *raw_len);
sp_refusal_t sp_tlv_encode(const sp_avatar_profile_t *profile,
                           uint8_t *tlv, uint16_t cap, uint16_t *len, uint32_t *crc_out);
sp_refusal_t sp_avatar_encode(const sp_avatar_profile_t *profile,
                              uint8_t *frame, uint16_t frame_cap, uint16_t *frame_len);
sp_refusal_t sp_avatar_decode(const uint8_t *frame, uint16_t frame_len,
                              sp_avatar_profile_t *out);

/* Deterministic PaWr subevent fragmentation / reassembly. */
sp_refusal_t sp_fragment_avatar(const uint8_t *frame, uint16_t frame_len,
                                const uint8_t pubkey_hash[SP_LIMIT_DIGEST_LEN],
                                const uint8_t avatar_digest[SP_LIMIT_DIGEST_LEN],
                                sp_chunk_t *chunks, uint16_t cap, uint16_t *count);
sp_refusal_t sp_chunk_serialize(const sp_chunk_t *chunk,
                                uint8_t out[SP_LIMIT_SUBEVENT_MAX], uint8_t *len);
sp_refusal_t sp_chunk_parse(const uint8_t *raw, uint8_t len, sp_chunk_t *out);
void sp_reassembler_init(sp_reassembler_t *rx);
bool sp_reassembler_complete(const sp_reassembler_t *rx);
sp_refusal_t sp_reassembler_feed(sp_reassembler_t *rx, const sp_chunk_t *chunk,
                                 uint8_t transport, sp_avatar_profile_t *out,
                                 uint8_t *completed);
sp_refusal_t sp_reassembler_partial_profile(const sp_reassembler_t *rx,
                                            sp_avatar_profile_t *out);

/* Pure encounter state machine. */
void sp_engine_init(sp_engine_t *engine);
sp_refusal_t sp_engine_merge(sp_engine_t *engine, const sp_encounter_t *incoming);
sp_refusal_t sp_engine_step(sp_engine_t *engine, const sp_event_t *event,
                            sp_refusal_t *refusals, uint16_t cap, uint16_t *count);
sp_refusal_t sp_engine_last_refusal(const sp_engine_t *engine);

/* A/B generation + CRC-32 peer store. */
void sp_store_init(sp_peer_store_t *store);
bool sp_store_slot_build(uint8_t slot[SP_LIMIT_STORE_SLOT_SIZE], uint32_t generation,
                         const uint8_t *payload, uint16_t payload_len);
bool sp_store_slot_validate(const uint8_t slot[SP_LIMIT_STORE_SLOT_SIZE],
                            uint32_t *generation, const uint8_t **payload,
                            uint16_t *payload_len);
int sp_store_slot_select(const uint8_t slot0[SP_LIMIT_STORE_SLOT_SIZE],
                         const uint8_t slot1[SP_LIMIT_STORE_SLOT_SIZE],
                         uint32_t *generation, const uint8_t **payload,
                         uint16_t *payload_len);
sp_refusal_t sp_store_encode_records(const sp_encounter_t *records, uint16_t count,
                                     uint8_t *payload, uint16_t cap, uint16_t *len);
sp_refusal_t sp_store_decode_records(const uint8_t *payload, uint16_t len,
                                     sp_encounter_t *out, uint16_t cap, uint16_t *count);
sp_refusal_t sp_store_load(const sp_peer_store_t *store, sp_encounter_t *out,
                           uint16_t cap, uint16_t *count, uint32_t *generation);
sp_refusal_t sp_store_commit(sp_peer_store_t *store, const sp_encounter_t *records,
                             uint16_t count, uint32_t *generation_out);
sp_refusal_t sp_store_commit_guarded(sp_peer_store_t *store,
                                     const sp_encounter_t *records, uint16_t count,
                                     uint32_t expected_generation, uint32_t *generation_out);

#ifdef __cplusplus
}
#endif

#endif /* STREETPASS_PUBLIC_ABI_H */
