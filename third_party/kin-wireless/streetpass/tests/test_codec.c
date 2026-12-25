/* SPDX-License-Identifier: BSD-3-Clause */
/* Unit tests for CRC-32, COBS, TLV consent gating, UTF-8, malformed packets,
 * deterministic fragmentation and out-of-order reassembly. */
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

static void full_profile(sp_avatar_profile_t *p) {
    memset(p, 0, sizeof(*p));
    p->flags = SP_LIMIT_CONSENT_ALL;
    p->username_len = 5U;
    memcpy(p->username, "KIN\xC3\xA9", 5U); /* "KINé", valid UTF-8 */
    p->release_id = 0x01020304UL;
    p->track_no = 9U;
    p->top_genres[0] = 3U;
    p->top_genres[1] = 5U;
    p->top_genres[2] = 8U;
    p->birthday_mm = 2U;
    p->birthday_dd = 29U;
    p->region = 756U;
    const uint8_t digest[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint8_t pk[8] = {0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18};
    memcpy(p->avatar_digest, digest, 8U);
    memcpy(p->pubkey_hash, pk, 8U);
}

static int test_crc_and_cobs(void) {
    static const uint8_t check[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(sp_crc32(check, sizeof(check)) == 0xCBF43926UL);
    static const uint8_t raw[] = {0x00, 0x81, 0x00, 0x00, 0xFF, 0x00, 0x42};
    uint8_t frame[32];
    uint16_t frame_len = 0U;
    CHECK(sp_cobs_encode(raw, sizeof(raw), frame, sizeof(frame), &frame_len) ==
          SP_REFUSAL_NONE);
    CHECK(frame[frame_len - 1U] == 0U);
    uint8_t out[32];
    uint16_t out_len = 0U;
    CHECK(sp_cobs_decode(frame, frame_len, out, sizeof(out), &out_len) == SP_REFUSAL_NONE);
    CHECK(out_len == sizeof(raw) && memcmp(out, raw, out_len) == 0);
    /* Missing delimiter, empty frame and corrupt interior zero all refused. */
    CHECK(sp_cobs_decode(frame, (uint16_t)(frame_len - 1U), out, sizeof(out), &out_len) ==
          SP_REFUSAL_MALFORMED_PACKET);
    CHECK(sp_cobs_decode(frame, 1U, out, sizeof(out), &out_len) ==
          SP_REFUSAL_MALFORMED_PACKET);
    CHECK(sp_cobs_encode(NULL, 0U, frame, sizeof(frame), &frame_len) ==
          SP_REFUSAL_BAD_ARGUMENT);
    return 0;
}

static int test_consent_and_validation(void) {
    sp_avatar_profile_t profile;
    full_profile(&profile);
    uint8_t frame[SP_LIMIT_FRAME_MAX];
    uint16_t frame_len = 0U;
    CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) == SP_REFUSAL_NONE);
    sp_avatar_profile_t decoded;
    CHECK(sp_avatar_decode(frame, frame_len, &decoded) == SP_REFUSAL_NONE);
    CHECK(memcmp(&decoded, &profile, sizeof(profile)) == 0);

    /* Birthday and region default OFF: profile values exist but are withheld. */
    profile.flags = SP_LIMIT_CONSENT_DEFAULT;
    CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) == SP_REFUSAL_NONE);
    CHECK(sp_avatar_decode(frame, frame_len, &decoded) == SP_REFUSAL_NONE);
    CHECK(decoded.flags == 0U && decoded.username_len == 0U && decoded.release_id == 0U);
    CHECK(decoded.track_no == 0U && decoded.birthday_mm == 0U && decoded.birthday_dd == 0U);
    CHECK(decoded.region == 0U);
    CHECK(memcmp(decoded.avatar_digest, profile.avatar_digest, 8U) == 0);
    CHECK(memcmp(decoded.pubkey_hash, profile.pubkey_hash, 8U) == 0);

    /* Invalid UTF-8, overlong username, invalid birthday, reserved consent. */
    full_profile(&profile);
    profile.username[0] = 0xC0U;
    profile.username[1] = 0xAFU;
    CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) ==
          SP_REFUSAL_BAD_ARGUMENT);
    full_profile(&profile);
    profile.username_len = 25U;
    CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) ==
          SP_REFUSAL_BAD_ARGUMENT);
    full_profile(&profile);
    profile.birthday_mm = 2U;
    profile.birthday_dd = 30U;
    CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) ==
          SP_REFUSAL_BAD_ARGUMENT);
    full_profile(&profile);
    profile.flags |= 0x80U;
    CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) ==
          SP_REFUSAL_BAD_ARGUMENT);
    CHECK(sp_utf8_valid((const uint8_t *)"\xED\xA0\x80", 3U) == false);
    CHECK(sp_utf8_valid((const uint8_t *)"\xF0\x9F\x8E\xB5", 4U) == true);
    return 0;
}

static int tlv_reframe(const uint8_t *tlv, uint16_t len,
                       uint8_t *frame, uint16_t *frame_len) {
    uint8_t body[SP_LIMIT_FRAME_MAX];
    const uint32_t crc = sp_crc32(tlv, len);
    uint8_t crc_bytes[4U];
    sp_u32_le_write(crc_bytes, crc);
    memcpy(body, tlv, len);
    body[len] = (uint8_t)(SP_LIMIT_TLV_CRITICAL | SP_LIMIT_TLV_CRC32);
    body[len + 1U] = SP_LIMIT_CRC32_LEN;
    memcpy(body + len + 2U, crc_bytes, 4U);
    return sp_cobs_encode(body, (uint16_t)(len + 6U), frame, SP_LIMIT_FRAME_MAX, frame_len);
}

static int test_tlv_rejections(void) {
    sp_avatar_profile_t profile;
    full_profile(&profile);
    uint8_t tlv[SP_LIMIT_FRAME_MAX], frame[SP_LIMIT_FRAME_MAX];
    uint16_t tlv_len = 0U, frame_len = 0U;
    uint32_t crc = 0U;
    CHECK(sp_tlv_encode(&profile, tlv, sizeof(tlv), &tlv_len, &crc) == SP_REFUSAL_NONE);
    CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) == SP_REFUSAL_NONE);
    sp_avatar_profile_t decoded;

    /* CRC bit flip -> MALFORMED_PACKET. */
    uint8_t bad[SP_LIMIT_FRAME_MAX];
    memcpy(bad, frame, frame_len);
    bad[frame_len - 2U] ^= 0x01U;
    CHECK(sp_avatar_decode(bad, frame_len, &decoded) == SP_REFUSAL_MALFORMED_PACKET);

    /* Unknown optional TLV (critical bit clear) is skipped by its length. */
    uint8_t optional[SP_LIMIT_FRAME_MAX];
    memcpy(optional, tlv, tlv_len - 6U); /* strip CRC TLV */
    optional[tlv_len - 6U] = 0x0FU;
    optional[tlv_len - 5U] = 2U;
    optional[tlv_len - 4U] = 0xAAU;
    optional[tlv_len - 3U] = 0xBBU;
    CHECK(tlv_reframe(optional, (uint16_t)(tlv_len - 2U), frame, &frame_len) ==
          SP_REFUSAL_NONE);
    CHECK(sp_avatar_decode(frame, frame_len, &decoded) == SP_REFUSAL_NONE);
    CHECK(decoded.flags == profile.flags);

    /* Unknown critical TLV -> MALFORMED_PACKET. */
    optional[tlv_len - 6U] = 0x8FU;
    CHECK(tlv_reframe(optional, (uint16_t)(tlv_len - 2U), frame, &frame_len) ==
          SP_REFUSAL_NONE);
    CHECK(sp_avatar_decode(frame, frame_len, &decoded) == SP_REFUSAL_MALFORMED_PACKET);

    /* Declared consent without field, and field without declared consent. */
    uint8_t minimal_tlv[SP_LIMIT_FRAME_MAX];
    uint16_t minimal_len = 0U;
    profile.flags = SP_LIMIT_CONSENT_DEFAULT;
    CHECK(sp_tlv_encode(&profile, minimal_tlv, sizeof(minimal_tlv), &minimal_len, &crc) ==
          SP_REFUSAL_NONE);
    minimal_tlv[5U] = SP_LIMIT_CONSENT_BIRTHDAY; /* flags TLV value at offset 5 */
    CHECK(tlv_reframe(minimal_tlv, (uint16_t)(minimal_len - 6U), frame, &frame_len) ==
          SP_REFUSAL_NONE);
    CHECK(sp_avatar_decode(frame, frame_len, &decoded) == SP_REFUSAL_CONSENT_REQUIRED);

    full_profile(&profile);
    CHECK(sp_tlv_encode(&profile, tlv, sizeof(tlv), &tlv_len, &crc) == SP_REFUSAL_NONE);
    tlv[5U] &= (uint8_t)~SP_LIMIT_CONSENT_BIRTHDAY; /* birthday present, bit off */
    CHECK(tlv_reframe(tlv, (uint16_t)(tlv_len - 6U), frame, &frame_len) ==
          SP_REFUSAL_NONE);
    CHECK(sp_avatar_decode(frame, frame_len, &decoded) == SP_REFUSAL_CONSENT_REQUIRED);

    /* Bad version -> MALFORMED_PACKET. */
    full_profile(&profile);
    CHECK(sp_tlv_encode(&profile, tlv, sizeof(tlv), &tlv_len, &crc) == SP_REFUSAL_NONE);
    tlv[2U] = 2U;
    CHECK(tlv_reframe(tlv, (uint16_t)(tlv_len - 6U), frame, &frame_len) ==
          SP_REFUSAL_NONE);
    CHECK(sp_avatar_decode(frame, frame_len, &decoded) == SP_REFUSAL_MALFORMED_PACKET);
    return 0;
}

static int test_fragmentation(void) {
    sp_avatar_profile_t profile;
    full_profile(&profile);
    uint8_t frame[SP_LIMIT_FRAME_MAX];
    uint16_t frame_len = 0U;
    CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) == SP_REFUSAL_NONE);
    sp_chunk_t chunks[SP_LIMIT_CHUNK_COUNT_MAX];
    uint16_t count = 0U;
    CHECK(sp_fragment_avatar(frame, frame_len, profile.pubkey_hash, profile.avatar_digest,
                             chunks, SP_LIMIT_CHUNK_COUNT_MAX, &count) == SP_REFUSAL_NONE);
    CHECK(count >= 2U && count <= SP_LIMIT_CHUNK_COUNT_MAX);
    for (uint16_t i = 0U; i < count; ++i) {
        uint8_t raw[SP_LIMIT_SUBEVENT_MAX];
        uint8_t len = 0U;
        CHECK(sp_chunk_serialize(&chunks[i], raw, &len) == SP_REFUSAL_NONE);
        CHECK(len <= SP_LIMIT_SUBEVENT_MAX);
        sp_chunk_t parsed;
        CHECK(sp_chunk_parse(raw, len, &parsed) == SP_REFUSAL_NONE);
        CHECK(memcmp(&parsed, &chunks[i], sizeof(parsed)) == 0);
    }
    /* Reverse-order reassembly (deterministic index order, not arrival order). */
    sp_reassembler_t rx;
    sp_reassembler_init(&rx);
    sp_avatar_profile_t decoded;
    for (int i = (int)count - 1; i >= 0; --i) {
        uint8_t completed = 0U;
        const sp_refusal_t r = sp_reassembler_feed(&rx, &chunks[i], SP_TRANSPORT_PAW_R,
                                                   &decoded, &completed);
        CHECK(r == SP_REFUSAL_NONE);
        CHECK(completed == (i == 0 ? 1U : 0U));
    }
    CHECK(sp_reassembler_complete(&rx) == false); /* rx reset on completion */
    CHECK(memcmp(&decoded, &profile, sizeof(profile)) == 0);

    /* Duplicate chunk -> REPLAY_REJECTED. */
    sp_reassembler_init(&rx);
    uint8_t completed = 0U;
    CHECK(sp_reassembler_feed(&rx, &chunks[0], SP_TRANSPORT_PAW_R, &decoded, &completed) ==
          SP_REFUSAL_NONE);
    CHECK(sp_reassembler_feed(&rx, &chunks[0], SP_TRANSPORT_PAW_R, &decoded, &completed) ==
          SP_REFUSAL_REPLAY_REJECTED);

    /* Identity mismatch and inconsistent chunk_count -> MALFORMED_PACKET. */
    sp_chunk_t bad = chunks[1];
    bad.avatar_digest[0] ^= 0xFFU;
    CHECK(sp_reassembler_feed(&rx, &bad, SP_TRANSPORT_PAW_R, &decoded, &completed) ==
          SP_REFUSAL_MALFORMED_PACKET);
    bad = chunks[1];
    bad.chunk_count = (uint8_t)(count + 1U);
    CHECK(sp_reassembler_feed(&rx, &bad, SP_TRANSPORT_PAW_R, &decoded, &completed) ==
          SP_REFUSAL_MALFORMED_PACKET);

    /* Legacy / BLE 5.0 chunk-0-only fallback -> PARTIAL_PROFILE. */
    sp_reassembler_init(&rx);
    CHECK(sp_reassembler_feed(&rx, &chunks[0], SP_TRANSPORT_PERIODIC_ADV_LITE,
                              &decoded, &completed) == SP_REFUSAL_PARTIAL_PROFILE);
    CHECK(completed == 0U && decoded.flags == 0U && decoded.username_len == 0U);
    CHECK(memcmp(decoded.pubkey_hash, profile.pubkey_hash, 8U) == 0);
    CHECK(sp_reassembler_partial_profile(&rx, &decoded) == SP_REFUSAL_BAD_ARGUMENT);
    return 0;
}

int main(void) {
    if (test_crc_and_cobs() != 0 || test_consent_and_validation() != 0 ||
        test_tlv_rejections() != 0 || test_fragmentation() != 0) {
        return 1;
    }
    printf("codec: CRC-32, COBS, TLV consent, UTF-8, fragmentation/reassembly OK\n");
    return 0;
}
