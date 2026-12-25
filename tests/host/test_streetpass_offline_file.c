/* SPDX-License-Identifier: BSD-3-Clause */
/* Host-side offline file transport (transport=3) for .kin / SHARE-BUNDLE
 * user.delta.json bytes. Reads the encoded Avatar from
 * "streetpass_avatar_hex", delivers it through the transport-neutral adapter,
 * and proves encounter dedupe plus A/B generation store recovery. No .kin
 * container claim, no new global ID, no hardware or RF. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "streetpass_adapter.h"

static void make_profile(sp_avatar_profile_t *p, uint8_t pk_seed) {
    memset(p, 0, sizeof(*p));
    p->flags = SP_LIMIT_CONSENT_USERNAME | SP_LIMIT_CONSENT_TOP_GENRES;
    p->username_len = 3U;
    memcpy(p->username, "KIN", 3U);
    p->top_genres[0] = 3U;
    p->top_genres[1] = 5U;
    p->top_genres[2] = 8U;
    memset(p->avatar_digest, 0x42U, 8U);
    memset(p->pubkey_hash, pk_seed, 8U);
}

/* A user.delta.json slice inside a share bundle: noNewGlobalId, no parallel DB. */
static uint16_t build_bundle(const uint8_t *frame, uint16_t frame_len,
                             uint8_t *out, uint16_t cap) {
    static const char kPrefix[] =
        "{\"schema\":\"kin-user-delta/1\",\"base_generation\":1,"
        "\"identity\":{\"noNewGlobalId\":true},"
        "\"ops\":[],\"streetpass_avatar_hex\":\"";
    static const char kSuffix[] = "\"}";
    const size_t prefix_len = sizeof(kPrefix) - 1U;
    const size_t suffix_len = sizeof(kSuffix) - 1U;
    if (prefix_len + (size_t)frame_len * 2U + suffix_len > cap) {
        return 0U;
    }
    memcpy(out, kPrefix, prefix_len);
    size_t at = prefix_len;
    static const char kHex[] = "0123456789abcdef";
    for (uint16_t i = 0U; i < frame_len; ++i) {
        out[at++] = (uint8_t)kHex[frame[i] >> 4U];
        out[at++] = (uint8_t)kHex[frame[i] & 0x0FU];
    }
    memcpy(out + at, kSuffix, suffix_len);
    at += suffix_len;
    return (uint16_t)at;
}

int main(void) {
    sp_avatar_profile_t profile;
    make_profile(&profile, 0x31U);
    uint8_t frame[SP_LIMIT_FRAME_MAX];
    uint16_t frame_len = 0U;
    assert(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) == SP_REFUSAL_NONE);

    uint8_t bundle[512];
    const uint16_t bundle_len = build_bundle(frame, frame_len, bundle, sizeof(bundle));
    assert(bundle_len > 0U);

    uint8_t extracted[SP_LIMIT_FRAME_MAX];
    uint16_t extracted_len = 0U;
    assert(streetpass_adapter_is_offline_frame(bundle, bundle_len, extracted,
                                               sizeof(extracted), &extracted_len));
    assert(extracted_len == frame_len && memcmp(extracted, frame, frame_len) == 0);

    streetpass_adapter_t adapter;
    streetpass_adapter_init(&adapter);
    sp_refusal_t refusals[SP_LIMIT_REFUSAL_QUEUE_MAX];
    uint16_t count = 0U;
    assert(streetpass_adapter_offline_file_deliver(&adapter, bundle, bundle_len,
                                                   100U, -45, refusals,
                                                   SP_LIMIT_REFUSAL_QUEUE_MAX, &count) ==
           SP_REFUSAL_NONE);
    assert(count == 1U && refusals[0] == SP_REFUSAL_NONE);
    assert(adapter.engine.encounter_count == 1U);
    assert(adapter.engine.encounters[0].transport == SP_TRANSPORT_OFFLINE_FILE);
    assert(adapter.engine.encounters[0].seen_at_ticks == 100U);
    assert(adapter.engine.encounters[0].rssi_i8 == -45);
    assert(adapter.engine.encounters[0].flags == profile.flags);
    assert(adapter.engine.encounters[0].chart_summary[0] == 3U &&
           adapter.engine.encounters[0].chart_summary[1] == 5U &&
           adapter.engine.encounters[0].chart_summary[2] == 8U);

    /* Replay of the exact same offline bundle is refused (7), never appended. */
    assert(streetpass_adapter_offline_file_deliver(&adapter, bundle, bundle_len,
                                                   100U, -45, refusals,
                                                   SP_LIMIT_REFUSAL_QUEUE_MAX, &count) ==
           SP_REFUSAL_REPLAY_REJECTED);
    assert(adapter.engine.encounter_count == 1U);

    /* Raw COBS bytes from a second peer work as transport=3 too. */
    make_profile(&profile, 0x32U);
    assert(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) == SP_REFUSAL_NONE);
    assert(streetpass_adapter_offline_file_deliver(&adapter, frame, frame_len,
                                                   120U, -50, refusals,
                                                   SP_LIMIT_REFUSAL_QUEUE_MAX, &count) ==
           SP_REFUSAL_NONE);
    assert(adapter.engine.encounter_count == 2U);

    /* Malformed hex inside user.delta.json is a named refusal (4). */
    static const char kBad[] =
        "{\"streetpass_avatar_hex\":\"deadzz\"}";
    assert(streetpass_adapter_offline_file_deliver(&adapter, (const uint8_t *)kBad,
                                                   (uint16_t)(sizeof(kBad) - 1U),
                                                   130U, -40, refusals,
                                                   SP_LIMIT_REFUSAL_QUEUE_MAX, &count) ==
           SP_REFUSAL_MALFORMED_PACKET);
    assert(refusals[0] == SP_REFUSAL_MALFORMED_PACKET);
    assert(adapter.engine.encounter_count == 2U);

    /* Commit the A/B generation peer store and recover on a fresh adapter. */
    uint32_t generation = 0U;
    assert(streetpass_adapter_commit(&adapter, &generation) == SP_REFUSAL_NONE);
    assert(generation == 1U);
    streetpass_adapter_t recovered;
    streetpass_adapter_init(&recovered);
    recovered.store = adapter.store; /* same persisted two-slot bytes */
    assert(streetpass_adapter_load(&recovered, &generation) == SP_REFUSAL_NONE);
    assert(generation == 1U);
    assert(recovered.engine.encounter_count == 2U);
    assert(recovered.engine.encounters[0].seen_at_ticks == 100U);
    assert(recovered.engine.encounters[1].seen_at_ticks == 120U);
    assert(streetpass_adapter_commit(&recovered, &generation) == SP_REFUSAL_NONE);
    assert(generation == 2U);
    printf("streetpass_offline_file: transport=3 bundle, dedupe and store recovery OK\n");
    return 0;
}
