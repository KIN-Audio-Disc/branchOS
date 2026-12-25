/* SPDX-License-Identifier: BSD-3-Clause */
/* Host adapter boundary for kin-streetpass/1: the portable codec, encounter
 * state machine and A/B peer store behind the transport-neutral branchOS
 * adapter. BTDM v1.4.0 has NO PAwR, so every PaWr entry returns refusal 2
 * with no radio/HCI call. Pure host C — no hardware, RF or HIL claim. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "streetpass_adapter.h"

static void make_profile(sp_avatar_profile_t *p) {
    memset(p, 0, sizeof(*p));
    p->flags = SP_LIMIT_CONSENT_USERNAME | SP_LIMIT_CONSENT_NOW_PLAYING |
               SP_LIMIT_CONSENT_TOP_GENRES | SP_LIMIT_CONSENT_BIRTHDAY | SP_LIMIT_CONSENT_REGION;
    p->username_len = 3U;
    memcpy(p->username, "KIN", 3U);
    p->release_id = 66051U;
    p->track_no = 7U;
    p->top_genres[0] = 3U;
    p->top_genres[1] = 5U;
    p->top_genres[2] = 8U;
    p->birthday_mm = 7U;
    p->birthday_dd = 19U;
    p->region = 756U;
    const uint8_t digest[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint8_t pk[8] = {0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18};
    memcpy(p->avatar_digest, digest, 8U);
    memcpy(p->pubkey_hash, pk, 8U);
}

static sp_refusal_t submit(streetpass_adapter_t *adapter, const uint8_t *bytes, uint16_t len,
                           uint8_t transport, uint32_t ticks, int8_t rssi) {
    sp_refusal_t refusals[SP_LIMIT_REFUSAL_QUEUE_MAX];
    uint16_t count = 0U;
    const sp_refusal_t r = streetpass_adapter_submit(adapter, bytes, len, transport,
                                                     ticks, rssi, refusals,
                                                     SP_LIMIT_REFUSAL_QUEUE_MAX, &count);
    assert(count >= 1U);
    assert(refusals[0] == r);
    assert(streetpass_adapter_last_refusal(adapter) == r);
    return r;
}

int main(void) {
    streetpass_adapter_t adapter;
    streetpass_adapter_init(&adapter);
    assert(streetpass_adapter_last_refusal(&adapter) == SP_REFUSAL_NONE);
    assert(strcmp(streetpass_adapter_refusal_name(SP_REFUSAL_NO_AUTHORITY),
                  "NO_AUTHORITY") == 0);
    assert(strcmp(streetpass_adapter_transport_name(SP_TRANSPORT_PAW_R),
                  "SP_TRANSPORT_PAW_R") == 0);

    /* Honest no-RF PaWr refusal (2), surfaced on both entry points. */
    assert(streetpass_adapter_pawr_open(&adapter) ==
           SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED);
    assert(strcmp(streetpass_adapter_refusal_name(
                      streetpass_adapter_last_refusal(&adapter)),
                  "PAWR_TRANSPORT_UNSUPPORTED") == 0);
    assert(submit(&adapter, NULL, 0U, SP_TRANSPORT_PAW_R, 1U, -30) ==
           SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED);
    assert(adapter.engine.encounter_count == 0U);

    /* Codec surface: encode/decode and deterministic <=31 B chunks. */
    sp_avatar_profile_t profile;
    make_profile(&profile);
    uint8_t frame[SP_LIMIT_FRAME_MAX];
    uint16_t frame_len = 0U;
    assert(streetpass_adapter_encode_avatar(&profile, frame, sizeof(frame), &frame_len) ==
           SP_REFUSAL_NONE);
    sp_avatar_profile_t decoded;
    assert(streetpass_adapter_decode_avatar(frame, frame_len, &decoded) == SP_REFUSAL_NONE);
    assert(memcmp(&decoded, &profile, sizeof(profile)) == 0);

    sp_chunk_t chunks[SP_LIMIT_CHUNK_COUNT_MAX];
    uint16_t chunk_count = 0U;
    assert(streetpass_adapter_encode_chunks(&profile, chunks, SP_LIMIT_CHUNK_COUNT_MAX,
                                            &chunk_count) == SP_REFUSAL_NONE);
    assert(chunk_count >= 2U && chunk_count <= SP_LIMIT_CHUNK_COUNT_MAX);

    /* Legacy chunk-0-only fallback on transport 2 names PARTIAL_PROFILE (6);
     * full PaWr reassembly is proven in the portable engine's CTest rows
     * (transport 1 is refused here while BTDM v1.4.0 lacks PAwR). */
    uint8_t raw[SP_LIMIT_SUBEVENT_MAX];
    uint8_t len = 0U;
    assert(sp_chunk_serialize(&chunks[0], raw, &len) == SP_REFUSAL_NONE);
    assert(len <= SP_LIMIT_SUBEVENT_MAX);
    assert(submit(&adapter, raw, len, SP_TRANSPORT_PERIODIC_ADV_LITE,
                  100U, -45) == SP_REFUSAL_PARTIAL_PROFILE);
    assert(adapter.engine.encounter_count == 1U);
    assert(adapter.engine.encounters[0].seen_at_ticks == 100U);
    assert(adapter.engine.encounters[0].rssi_i8 == -45);
    assert(adapter.engine.encounters[0].transport == SP_TRANSPORT_PERIODIC_ADV_LITE);
    assert(adapter.engine.encounters[0].flags == 0U);
    assert(adapter.engine.encounters[0].chart_summary[0] == 0U);

    /* A newer full Avatar on the same key raises consent without appending. */
    assert(submit(&adapter, frame, frame_len, SP_TRANSPORT_PERIODIC_ADV_LITE,
                  110U, -50) == SP_REFUSAL_NONE);
    assert(adapter.engine.encounter_count == 1U);
    assert(adapter.engine.encounters[0].seen_at_ticks == 110U);
    assert(adapter.engine.encounters[0].flags == profile.flags);
    assert(adapter.engine.encounters[0].chart_summary[0] == 3U);
    assert(submit(&adapter, frame, frame_len, SP_TRANSPORT_PERIODIC_ADV_LITE,
                  110U, -50) == SP_REFUSAL_REPLAY_REJECTED);
    assert(adapter.engine.encounter_count == 1U);

    /* Bad argument and malformed packet remain named, never swallowed. */
    assert(submit(&adapter, frame, frame_len, SP_TRANSPORT_NONE, 0U, 0) ==
           SP_REFUSAL_BAD_ARGUMENT);
    assert(submit(&adapter, frame, 3U, SP_TRANSPORT_PERIODIC_ADV_LITE, 0U, 0) ==
           SP_REFUSAL_MALFORMED_PACKET);

    /* A/B generation peer store commit + reload + generation replay check. */
    uint32_t generation = 0U;
    assert(streetpass_adapter_commit(&adapter, &generation) == SP_REFUSAL_NONE);
    assert(generation == 1U);
    adapter.seen_generation = 0U; /* stale base generation from an older load */
    assert(streetpass_adapter_commit(&adapter, &generation) == SP_REFUSAL_REPLAY_REJECTED);
    adapter.seen_generation = generation;
    streetpass_adapter_t restored;
    streetpass_adapter_init(&restored);
    assert(streetpass_adapter_load(&restored, &generation) == SP_REFUSAL_NONE);
    assert(generation == 0U); /* independent store; see offline_file row for cross-instance */
    assert(restored.engine.encounter_count == 0U);

    /* A commit straight into restored's store with the loaded generation
     * proves the guarded-commit replay gate on an uninitialised store too. */
    assert(sp_store_commit_guarded(&restored.store, adapter.engine.encounters,
                                   adapter.engine.encounter_count, 0U, &generation) ==
           SP_REFUSAL_NONE);
    assert(generation == 1U);
    assert(sp_store_commit_guarded(&restored.store, adapter.engine.encounters,
                                   adapter.engine.encounter_count, 0U, &generation) ==
           SP_REFUSAL_REPLAY_REJECTED);
    printf("streetpass_adapter: no-RF PaWr refusal, codec, chunks, store OK\n");
    return 0;
}
