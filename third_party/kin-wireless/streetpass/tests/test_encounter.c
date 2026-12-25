/* SPDX-License-Identifier: BSD-3-Clause */
/* Encounter state machine: dedupe by (pubkey_hash, avatar_digest, transport),
 * latest seen_at_ticks, highest-consent version, consent revocation, replay,
 * store capacity and named refusals 0..8. No global ID is invented. */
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

static void profile_with_flags(sp_avatar_profile_t *p, uint8_t flags, uint8_t pk_lead) {
    memset(p, 0, sizeof(*p));
    p->flags = flags;
    p->username_len = 3U;
    memcpy(p->username, "KIN", 3U);
    p->release_id = 66051U;
    p->track_no = 7U;
    p->top_genres[0] = 3U;
    p->top_genres[1] = 5U;
    p->top_genres[2] = 8U;
    p->birthday_mm = 7U;
    p->birthday_dd = 19U;
    p->region = 165U;
    memset(p->avatar_digest, 0x21U, 8U);
    memset(p->pubkey_hash, pk_lead, 8U);
}

static sp_event_t make_event(uint8_t type, uint8_t transport, uint32_t ticks,
                             int8_t rssi, const uint8_t *payload, uint16_t len) {
    sp_event_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = type;
    evt.transport = transport;
    evt.seen_at_ticks = ticks;
    evt.rssi_i8 = rssi;
    evt.payload_len = len;
    if (payload != NULL && len <= sizeof(evt.payload)) {
        memcpy(evt.payload, payload, len);
    }
    return evt;
}

static sp_refusal_t step(sp_engine_t *engine, const sp_event_t *evt) {
    sp_refusal_t refusals[SP_LIMIT_REFUSAL_QUEUE_MAX];
    uint16_t count = 0U;
    const sp_refusal_t primary = sp_engine_step(engine, evt, refusals,
                                                SP_LIMIT_REFUSAL_QUEUE_MAX, &count);
    CHECK(count >= 1U);
    CHECK(refusals[0] == primary);
    CHECK(sp_engine_last_refusal(engine) == primary);
    return primary;
}

int main(void) {
    sp_engine_t engine;
    sp_engine_init(&engine);
    CHECK(engine.state == SP_STATE_IDLE);

    sp_avatar_profile_t profile;
    profile_with_flags(&profile, SP_LIMIT_CONSENT_DEFAULT, 0x11U);
    uint8_t minimal[SP_LIMIT_FRAME_MAX], full[SP_LIMIT_FRAME_MAX];
    uint16_t minimal_len = 0U, full_len = 0U;
    CHECK(sp_avatar_encode(&profile, minimal, sizeof(minimal), &minimal_len) ==
          SP_REFUSAL_NONE);
    profile_with_flags(&profile, SP_LIMIT_CONSENT_ALL, 0x11U);
    CHECK(sp_avatar_encode(&profile, full, sizeof(full), &full_len) == SP_REFUSAL_NONE);

    /* Named refusal 2: PaWr transport unsupported on this hardware. */
    sp_event_t pawr = make_event(SP_EVT_PAWR_REQUEST, SP_TRANSPORT_PAW_R, 1U, -30, NULL, 0U);
    CHECK(step(&engine, &pawr) == SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED);
    CHECK(engine.state == SP_STATE_REFUSED && engine.encounter_count == 0U);

    /* First encounter (offline file transport 3). */
    sp_event_t evt = make_event(SP_EVT_OFFLINE_BUNDLE_RX, SP_TRANSPORT_OFFLINE_FILE,
                                100U, -45, full, full_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_NONE);
    CHECK(engine.encounter_count == 1U);
    CHECK(engine.encounters[0].seen_at_ticks == 100U);
    CHECK(engine.encounters[0].rssi_i8 == -45);
    CHECK(engine.encounters[0].transport == SP_TRANSPORT_OFFLINE_FILE);
    CHECK(engine.encounters[0].flags == SP_LIMIT_CONSENT_ALL);
    CHECK(engine.encounters[0].chart_summary[0] == 3U &&
          engine.encounters[0].chart_summary[1] == 5U &&
          engine.encounters[0].chart_summary[2] == 8U);
    CHECK(memcmp(engine.encounters[0].peer_pubkey_hash, profile.pubkey_hash, 8U) == 0);

    /* Duplicate at the same tick + consent is a replay. */
    CHECK(step(&engine, &evt) == SP_REFUSAL_REPLAY_REJECTED);
    CHECK(engine.encounter_count == 1U);

    /* Same tick, lower consent is a replay (no revocation at the same tick). */
    evt = make_event(SP_EVT_OFFLINE_BUNDLE_RX, SP_TRANSPORT_OFFLINE_FILE,
                     100U, -42, minimal, minimal_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_REPLAY_REJECTED);
    CHECK(engine.encounter_count == 1U && engine.encounters[0].flags == SP_LIMIT_CONSENT_ALL);

    /* Same tick, strictly higher consent (minimal -> full) wins without append. */
    sp_engine_init(&engine);
    evt = make_event(SP_EVT_OFFLINE_BUNDLE_RX, SP_TRANSPORT_OFFLINE_FILE,
                     100U, -42, minimal, minimal_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_NONE);
    CHECK(engine.encounter_count == 1U && engine.encounters[0].flags == 0U);
    CHECK(engine.encounters[0].chart_summary[0] == 0U);
    evt = make_event(SP_EVT_OFFLINE_BUNDLE_RX, SP_TRANSPORT_OFFLINE_FILE,
                     100U, -41, full, full_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_NONE);
    CHECK(engine.encounter_count == 1U && engine.encounters[0].flags == SP_LIMIT_CONSENT_ALL);

    /* Older seen_at_ticks is refused. */
    evt = make_event(SP_EVT_OFFLINE_BUNDLE_RX, SP_TRANSPORT_OFFLINE_FILE,
                     90U, -40, full, full_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_REPLAY_REJECTED);
    CHECK(engine.encounters[0].seen_at_ticks == 100U);

    /* Newer observation honours consent revocation and clears chart summary. */
    evt = make_event(SP_EVT_OFFLINE_BUNDLE_RX, SP_TRANSPORT_OFFLINE_FILE,
                     120U, -50, minimal, minimal_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_NONE);
    CHECK(engine.encounters[0].seen_at_ticks == 120U);
    CHECK(engine.encounters[0].flags == 0U && engine.encounters[0].chart_summary[0] == 0U);

    /* Different avatar_digest with the same pubkey_hash is a distinct encounter. */
    profile.avatar_digest[0] ^= 0x01U;
    uint8_t other[SP_LIMIT_FRAME_MAX];
    uint16_t other_len = 0U;
    CHECK(sp_avatar_encode(&profile, other, sizeof(other), &other_len) == SP_REFUSAL_NONE);
    evt = make_event(SP_EVT_AVATAR_RX, SP_TRANSPORT_PERIODIC_ADV_LITE,
                     130U, -60, other, other_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_NONE);
    CHECK(engine.encounter_count == 2U);

    /* Chunk reassembly through the state machine (portable transport 1) and
     * dedupe against the full avatar on the same transport. */
    sp_chunk_t chunks[SP_LIMIT_CHUNK_COUNT_MAX];
    uint16_t chunk_count = 0U;
    CHECK(sp_fragment_avatar(other, other_len, profile.pubkey_hash, profile.avatar_digest,
                             chunks, SP_LIMIT_CHUNK_COUNT_MAX, &chunk_count) ==
          SP_REFUSAL_NONE);
    for (uint16_t i = 0U; i < chunk_count; ++i) {
        uint8_t raw[SP_LIMIT_SUBEVENT_MAX];
        uint8_t len = 0U;
        CHECK(sp_chunk_serialize(&chunks[i], raw, &len) == SP_REFUSAL_NONE);
        evt = make_event(SP_EVT_CHUNK_RX, SP_TRANSPORT_PAW_R, 150U, -55, raw, len);
        CHECK(step(&engine, &evt) == SP_REFUSAL_NONE);
        CHECK(engine.state == (i + 1U == chunk_count ? SP_STATE_ENCOUNTERED
                                                     : SP_STATE_ASSEMBLING));
    }
    CHECK(engine.encounter_count == 3U);
    evt = make_event(SP_EVT_AVATAR_RX, SP_TRANSPORT_PAW_R, 150U, -55, other, other_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_REPLAY_REJECTED);
    CHECK(engine.encounter_count == 3U);

    /* Legacy chunk-0-only on transport 2 surfaces PARTIAL_PROFILE. */
    uint8_t raw[SP_LIMIT_SUBEVENT_MAX];
    uint8_t len = 0U;
    CHECK(sp_chunk_serialize(&chunks[0], raw, &len) == SP_REFUSAL_NONE);
    evt = make_event(SP_EVT_CHUNK_RX, SP_TRANSPORT_PERIODIC_ADV_LITE,
                     160U, -70, raw, len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_PARTIAL_PROFILE);
    /* Same (pk, digest, transport=2) as the earlier encounter: dedupe updates
     * it to an identity-only partial record instead of appending. */
    CHECK(engine.encounter_count == 3U);
    CHECK(engine.encounters[1].seen_at_ticks == 160U);
    CHECK(engine.encounters[1].flags == 0U && engine.encounters[1].chart_summary[0] == 0U);

    /* Fill to capacity (8), then the 9th distinct encounter is STORE_FULL. */
    while (engine.encounter_count < SP_LIMIT_ENCOUNTER_CAPACITY) {
        profile.pubkey_hash[0] = (uint8_t)(0x30U + engine.encounter_count);
        CHECK(sp_avatar_encode(&profile, other, sizeof(other), &other_len) ==
              SP_REFUSAL_NONE);
        evt = make_event(SP_EVT_AVATAR_RX, SP_TRANSPORT_OFFLINE_FILE,
                         200U + engine.encounter_count, -40, other, other_len);
        CHECK(step(&engine, &evt) == SP_REFUSAL_NONE);
    }
    profile.pubkey_hash[0] = 0x7FU;
    CHECK(sp_avatar_encode(&profile, other, sizeof(other), &other_len) == SP_REFUSAL_NONE);
    evt = make_event(SP_EVT_AVATAR_RX, SP_TRANSPORT_OFFLINE_FILE,
                     300U, -40, other, other_len);
    CHECK(step(&engine, &evt) == SP_REFUSAL_STORE_FULL);
    CHECK(engine.encounter_count == SP_LIMIT_ENCOUNTER_CAPACITY);

    /* Malformed input and reset. */
    evt = make_event(SP_EVT_AVATAR_RX, SP_TRANSPORT_OFFLINE_FILE, 400U, -40, other, 3U);
    CHECK(step(&engine, &evt) == SP_REFUSAL_MALFORMED_PACKET);
    evt = make_event(SP_EVT_RESET, SP_TRANSPORT_NONE, 0U, 0, NULL, 0U);
    CHECK(step(&engine, &evt) == SP_REFUSAL_NONE);
    CHECK(engine.encounter_count == 0U && engine.state == SP_STATE_IDLE);
    return 0;
}
