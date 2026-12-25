/* SPDX-License-Identifier: BSD-3-Clause */
/* kin-streetpass/1 codec: reflected CRC-32, COBS framing, versioned TLV with
 * consent gating, and deterministic <=31 B subevent fragmentation/reassembly.
 * Portable C11, no allocation, no HAL, no logging of PII. */
#include "streetpass/streetpass_abi.h"
#include "streetpass/streetpass_modules.h"

#include <string.h>

static const struct {
    sp_refusal_t value;
    const char *name;
} kRefusals[] = {
#include "abi/generated/streetpass_refusals.inc"
};

static const struct {
    int32_t value;
    const char *name;
} kNames[] = {
#include "abi/generated/streetpass_events.inc"
};

static const char *name_of(int32_t value, const char *prefix) {
    const size_t prefix_len = strlen(prefix);
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        if (kNames[i].value == value && strncmp(kNames[i].name, prefix, prefix_len) == 0) {
            return kNames[i].name;
        }
    }
    return "UNKNOWN";
}

const char *sp_refusal_name(sp_refusal_t refusal) {
    for (size_t i = 0; i < sizeof(kRefusals) / sizeof(kRefusals[0]); ++i) {
        if (kRefusals[i].value == refusal) {
            return kRefusals[i].name;
        }
    }
    return "UNKNOWN";
}

const char *sp_event_name(sp_event_code_t event) {
    return name_of((int32_t)event, "SP_EVT_");
}

const char *sp_state_name(sp_state_code_t state) {
    return name_of((int32_t)state, "SP_STATE_");
}

const char *sp_transport_name(sp_transport_t transport) {
    return name_of((int32_t)transport, "SP_TRANSPORT_");
}

int sp_abi_version(void) {
    return (SP_ABI_VERSION_MAJOR << 16) | (SP_ABI_VERSION_MINOR << 8) | SP_ABI_VERSION_PATCH;
}

uint16_t sp_u16_le(const uint8_t *source) {
    return (uint16_t)source[0] | ((uint16_t)source[1] << 8U);
}

uint32_t sp_u32_le(const uint8_t *source) {
    return (uint32_t)source[0] | ((uint32_t)source[1] << 8U) |
           ((uint32_t)source[2] << 16U) | ((uint32_t)source[3] << 24U);
}

void sp_u16_le_write(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
}

void sp_u32_le_write(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
    destination[2] = (uint8_t)(value >> 16U);
    destination[3] = (uint8_t)(value >> 24U);
}

/* Reflected CRC-32 (poly 0xEDB88320, init/final 0xFFFFFFFF). */
uint32_t sp_crc32(const uint8_t *data, uint16_t len) {
    uint32_t crc = 0xFFFFFFFFUL;
    for (uint16_t i = 0U; i < len; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320UL & mask);
        }
    }
    return ~crc;
}

/* COBS frame: encoded bytes plus one trailing 0x00 delimiter. */
sp_refusal_t sp_cobs_encode(const uint8_t *raw, uint16_t raw_len,
                            uint8_t *frame, uint16_t frame_cap, uint16_t *frame_len) {
    if (raw == NULL || frame == NULL || frame_len == NULL || raw_len == 0U ||
        frame_cap < 3U) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    uint16_t code_index = 0U;
    uint16_t out_len = 1U;
    frame[0] = 0U;
    uint8_t code = 1U;
    for (uint16_t i = 0U; i < raw_len; ++i) {
        if (out_len >= frame_cap) {
            return SP_REFUSAL_BAD_ARGUMENT;
        }
        if (raw[i] == 0U) {
            frame[code_index] = code;
            code_index = out_len;
            frame[out_len++] = 0U;
            code = 1U;
        } else {
            frame[out_len++] = raw[i];
            ++code;
            if (code == 0xFFU) {
                frame[code_index] = code;
                code_index = out_len;
                if (out_len >= frame_cap) {
                    return SP_REFUSAL_BAD_ARGUMENT;
                }
                frame[out_len++] = 0U;
                code = 1U;
            }
        }
    }
    frame[code_index] = code;
    if (out_len >= frame_cap) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    frame[out_len++] = 0U;
    *frame_len = out_len;
    return SP_REFUSAL_NONE;
}

sp_refusal_t sp_cobs_decode(const uint8_t *frame, uint16_t frame_len,
                            uint8_t *raw, uint16_t raw_cap, uint16_t *raw_len) {
    if (frame == NULL || raw == NULL || raw_len == NULL || frame_len < 2U ||
        frame[frame_len - 1U] != 0U) {
        return SP_REFUSAL_MALFORMED_PACKET;
    }
    uint16_t out_len = 0U;
    const uint16_t body_end = (uint16_t)(frame_len - 1U);
    uint16_t i = 0U;
    while (i < body_end) {
        const uint8_t code = frame[i];
        if (code == 0U || (uint16_t)(i + code) > body_end) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        for (uint8_t j = 1U; j < code; ++j) {
            const uint8_t byte = frame[i + j];
            if (byte == 0U || out_len >= raw_cap) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            raw[out_len++] = byte;
        }
        const uint16_t next = (uint16_t)(i + code);
        if (code < 0xFFU && next < body_end) {
            if (out_len >= raw_cap) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            raw[out_len++] = 0U;
        } else if (next != body_end) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        i = next;
    }
    *raw_len = out_len;
    return SP_REFUSAL_NONE;
}

/* Strict UTF-8: no overlong forms, surrogates or > U+10FFFF. */
bool sp_utf8_valid(const uint8_t *data, uint16_t len) {
    uint16_t i = 0U;
    while (i < len) {
        const uint8_t lead = data[i];
        if (lead < 0x80U) {
            ++i;
            continue;
        }
        uint8_t extra;
        uint32_t cp;
        uint32_t min_cp;
        if ((lead & 0xE0U) == 0xC0U) {
            extra = 1U;
            cp = (uint32_t)(lead & 0x1FU);
            min_cp = 0x80U;
        } else if ((lead & 0xF0U) == 0xE0U) {
            extra = 2U;
            cp = (uint32_t)(lead & 0x0FU);
            min_cp = 0x800U;
        } else if ((lead & 0xF8U) == 0xF0U) {
            extra = 3U;
            cp = (uint32_t)(lead & 0x07U);
            min_cp = 0x10000U;
        } else {
            return false;
        }
        if ((uint16_t)(len - i) <= extra) {
            return false;
        }
        for (uint8_t k = 1U; k <= extra; ++k) {
            const uint8_t cont = data[i + k];
            if ((cont & 0xC0U) != 0x80U) {
                return false;
            }
            cp = (cp << 6U) | (uint32_t)(cont & 0x3FU);
        }
        if (cp < min_cp || cp > 0x10FFFFUL || (cp >= 0xD800UL && cp <= 0xDFFFUL)) {
            return false;
        }
        i = (uint16_t)(i + extra + 1U);
    }
    return true;
}

static uint8_t days_in_month(uint8_t mm) {
    static const uint8_t kDays[12] = {31U, 29U, 31U, 30U, 31U, 30U,
                                      31U, 31U, 30U, 31U, 30U, 31U};
    if (mm == 0U || mm > 12U) {
        return 0U;
    }
    return kDays[mm - 1U];
}

static bool birthday_valid(uint8_t mm, uint8_t dd) {
    if (mm == 0U && dd == 0U) {
        return true;
    }
    return mm >= 1U && mm <= 12U && dd >= 1U && dd <= days_in_month(mm);
}

static sp_refusal_t tlv_append(uint8_t *tlv, uint16_t cap, uint16_t *len,
                               uint8_t tag, const uint8_t *value, uint8_t value_len) {
    const uint16_t needed = (uint16_t)(*len + 2U + value_len);
    if (needed > cap) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    tlv[*len] = (uint8_t)(SP_LIMIT_TLV_CRITICAL | tag);
    tlv[*len + 1U] = value_len;
    if (value_len > 0U) {
        memcpy(tlv + *len + 2U, value, value_len);
    }
    *len = needed;
    return SP_REFUSAL_NONE;
}

/* Canonical TLV order of the fixed logical layout in ADR 0010 §4.
 * Every known TLV carries the critical bit; CRC covers all preceding bytes. */
sp_refusal_t sp_tlv_encode(const sp_avatar_profile_t *profile,
                           uint8_t *tlv, uint16_t cap, uint16_t *len, uint32_t *crc_out) {
    if (profile == NULL || tlv == NULL || len == NULL || crc_out == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    if ((profile->flags & ~SP_LIMIT_CONSENT_ALL) != 0U ||
        profile->username_len > SP_LIMIT_USERNAME_MAX) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    if ((profile->flags & SP_LIMIT_CONSENT_USERNAME) != 0U &&
        !sp_utf8_valid(profile->username, profile->username_len)) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    if ((profile->flags & SP_LIMIT_CONSENT_BIRTHDAY) != 0U &&
        !birthday_valid(profile->birthday_mm, profile->birthday_dd)) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    *len = 0U;
    const uint8_t version = SP_LIMIT_PACKET_VERSION;
    sp_refusal_t refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_VERSION, &version, 1U);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_FLAGS, &profile->flags, 1U);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    if ((profile->flags & SP_LIMIT_CONSENT_USERNAME) != 0U) {
        refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_USERNAME,
                             profile->username, profile->username_len);
        if (refusal != SP_REFUSAL_NONE) {
            return refusal;
        }
    }
    if ((profile->flags & SP_LIMIT_CONSENT_NOW_PLAYING) != 0U) {
        uint8_t now_playing[6U];
        sp_u32_le_write(now_playing, profile->release_id);
        sp_u16_le_write(now_playing + 4U, profile->track_no);
        refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_NOW_PLAYING, now_playing, 6U);
        if (refusal != SP_REFUSAL_NONE) {
            return refusal;
        }
    }
    if ((profile->flags & SP_LIMIT_CONSENT_TOP_GENRES) != 0U) {
        refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_TOP_GENRES,
                             profile->top_genres, SP_LIMIT_TOP_GENRES);
        if (refusal != SP_REFUSAL_NONE) {
            return refusal;
        }
    }
    if ((profile->flags & SP_LIMIT_CONSENT_BIRTHDAY) != 0U) {
        const uint8_t birthday[2U] = {profile->birthday_mm, profile->birthday_dd};
        refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_BIRTHDAY, birthday, 2U);
        if (refusal != SP_REFUSAL_NONE) {
            return refusal;
        }
    }
    if ((profile->flags & SP_LIMIT_CONSENT_REGION) != 0U) {
        uint8_t region[2U];
        sp_u16_le_write(region, profile->region);
        refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_REGION, region, 2U);
        if (refusal != SP_REFUSAL_NONE) {
            return refusal;
        }
    }
    refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_AVATAR_DIGEST,
                         profile->avatar_digest, SP_LIMIT_DIGEST_LEN);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_PUBKEY_HASH,
                         profile->pubkey_hash, SP_LIMIT_DIGEST_LEN);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    const uint32_t crc = sp_crc32(tlv, *len);
    uint8_t crc_bytes[4U];
    sp_u32_le_write(crc_bytes, crc);
    refusal = tlv_append(tlv, cap, len, SP_LIMIT_TLV_CRC32, crc_bytes, SP_LIMIT_CRC32_LEN);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    *crc_out = crc;
    return SP_REFUSAL_NONE;
}

sp_refusal_t sp_avatar_encode(const sp_avatar_profile_t *profile,
                              uint8_t *frame, uint16_t frame_cap, uint16_t *frame_len) {
    if (frame == NULL || frame_len == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    uint8_t tlv[SP_LIMIT_FRAME_MAX];
    uint16_t tlv_len = 0U;
    uint32_t crc = 0U;
    const sp_refusal_t refusal = sp_tlv_encode(profile, tlv, sizeof(tlv), &tlv_len, &crc);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    (void)crc;
    return sp_cobs_encode(tlv, tlv_len, frame, frame_cap, frame_len);
}

sp_refusal_t sp_avatar_from_tlv(const uint8_t *tlv, uint16_t len, sp_avatar_profile_t *out) {
    if (tlv == NULL || out == NULL || len == 0U) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    uint16_t seen = 0U;
    uint8_t last_tag = 0U;
    uint16_t i = 0U;
    while (i < len) {
        if ((uint16_t)(len - i) < 2U) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        const uint8_t tag = tlv[i] & (uint8_t)~SP_LIMIT_TLV_CRITICAL;
        const bool critical = (tlv[i] & SP_LIMIT_TLV_CRITICAL) != 0U;
        const uint8_t value_len = tlv[i + 1U];
        if ((uint16_t)(len - i - 2U) < value_len) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        /* Known tags must appear in canonical order; unknown optional tags
         * are skipped by their declared length without disturbing it. */
        if (tag >= SP_LIMIT_TLV_VERSION && tag <= SP_LIMIT_TLV_CRC32) {
            if (tag <= last_tag) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            last_tag = tag;
        }
        const uint8_t *value = tlv + i + 2U;
        if ((tag == SP_LIMIT_TLV_CRC32 && (!critical || value_len != SP_LIMIT_CRC32_LEN ||
                                           (uint16_t)(i + 2U + value_len) != len)) ||
            (tag >= SP_LIMIT_TLV_VERSION && tag <= SP_LIMIT_TLV_CRC32 && !critical)) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        switch (tag) {
        case SP_LIMIT_TLV_VERSION:
            if (value_len != 1U || value[0] != SP_LIMIT_PACKET_VERSION) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            break;
        case SP_LIMIT_TLV_FLAGS:
            if (value_len != 1U || (value[0] & ~SP_LIMIT_CONSENT_ALL) != 0U) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            out->flags = value[0];
            break;
        case SP_LIMIT_TLV_USERNAME:
            if ((out->flags & SP_LIMIT_CONSENT_USERNAME) == 0U) {
                return SP_REFUSAL_CONSENT_REQUIRED;
            }
            if (value_len > SP_LIMIT_USERNAME_MAX || !sp_utf8_valid(value, value_len)) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            out->username_len = value_len;
            memcpy(out->username, value, value_len);
            break;
        case SP_LIMIT_TLV_NOW_PLAYING:
            if ((out->flags & SP_LIMIT_CONSENT_NOW_PLAYING) == 0U) {
                return SP_REFUSAL_CONSENT_REQUIRED;
            }
            if (value_len != 6U) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            out->release_id = sp_u32_le(value);
            out->track_no = sp_u16_le(value + 4U);
            break;
        case SP_LIMIT_TLV_TOP_GENRES:
            if ((out->flags & SP_LIMIT_CONSENT_TOP_GENRES) == 0U) {
                return SP_REFUSAL_CONSENT_REQUIRED;
            }
            if (value_len != SP_LIMIT_TOP_GENRES) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            memcpy(out->top_genres, value, SP_LIMIT_TOP_GENRES);
            break;
        case SP_LIMIT_TLV_BIRTHDAY:
            if ((out->flags & SP_LIMIT_CONSENT_BIRTHDAY) == 0U) {
                return SP_REFUSAL_CONSENT_REQUIRED;
            }
            if (value_len != 2U || !birthday_valid(value[0], value[1])) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            out->birthday_mm = value[0];
            out->birthday_dd = value[1];
            break;
        case SP_LIMIT_TLV_REGION:
            if ((out->flags & SP_LIMIT_CONSENT_REGION) == 0U) {
                return SP_REFUSAL_CONSENT_REQUIRED;
            }
            if (value_len != 2U) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            out->region = sp_u16_le(value);
            break;
        case SP_LIMIT_TLV_AVATAR_DIGEST:
            if (value_len != SP_LIMIT_DIGEST_LEN) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            memcpy(out->avatar_digest, value, SP_LIMIT_DIGEST_LEN);
            break;
        case SP_LIMIT_TLV_PUBKEY_HASH:
            if (value_len != SP_LIMIT_DIGEST_LEN) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            memcpy(out->pubkey_hash, value, SP_LIMIT_DIGEST_LEN);
            break;
        case SP_LIMIT_TLV_CRC32:
            if (sp_crc32(tlv, i) != sp_u32_le(value)) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            break;
        default:
            /* Unknown optional TLV: skipped by its declared length. */
            if (critical) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            break;
        }
        seen |= (uint16_t)(1U << tag);
        i = (uint16_t)(i + 2U + value_len);
    }
    const uint16_t required =
        (uint16_t)((1U << SP_LIMIT_TLV_VERSION) | (1U << SP_LIMIT_TLV_FLAGS) |
                   (1U << SP_LIMIT_TLV_AVATAR_DIGEST) | (1U << SP_LIMIT_TLV_PUBKEY_HASH) |
                   (1U << SP_LIMIT_TLV_CRC32));
    if ((seen & required) != required) {
        return SP_REFUSAL_MALFORMED_PACKET;
    }
    static const struct {
        uint8_t consent;
        uint8_t tag;
    } kConsentTags[] = {
        {SP_LIMIT_CONSENT_USERNAME, SP_LIMIT_TLV_USERNAME},
        {SP_LIMIT_CONSENT_NOW_PLAYING, SP_LIMIT_TLV_NOW_PLAYING},
        {SP_LIMIT_CONSENT_TOP_GENRES, SP_LIMIT_TLV_TOP_GENRES},
        {SP_LIMIT_CONSENT_BIRTHDAY, SP_LIMIT_TLV_BIRTHDAY},
        {SP_LIMIT_CONSENT_REGION, SP_LIMIT_TLV_REGION},
    };
    for (size_t k = 0U; k < sizeof(kConsentTags) / sizeof(kConsentTags[0]); ++k) {
        if ((out->flags & kConsentTags[k].consent) != 0U &&
            (seen & (1U << kConsentTags[k].tag)) == 0U) {
            return SP_REFUSAL_CONSENT_REQUIRED;
        }
    }
    return SP_REFUSAL_NONE;
}

sp_refusal_t sp_avatar_decode(const uint8_t *frame, uint16_t frame_len,
                              sp_avatar_profile_t *out) {
    if (frame == NULL || out == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    uint8_t tlv[SP_LIMIT_FRAME_MAX];
    uint16_t tlv_len = 0U;
    const sp_refusal_t refusal = sp_cobs_decode(frame, frame_len, tlv, sizeof(tlv), &tlv_len);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    return sp_avatar_from_tlv(tlv, tlv_len, out);
}

sp_refusal_t sp_fragment_avatar(const uint8_t *frame, uint16_t frame_len,
                                const uint8_t pubkey_hash[SP_LIMIT_DIGEST_LEN],
                                const uint8_t avatar_digest[SP_LIMIT_DIGEST_LEN],
                                sp_chunk_t *chunks, uint16_t cap, uint16_t *count) {
    if (frame == NULL || pubkey_hash == NULL || avatar_digest == NULL ||
        chunks == NULL || count == NULL || frame_len == 0U ||
        frame_len > SP_LIMIT_FRAME_MAX || cap > SP_LIMIT_CHUNK_COUNT_MAX) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    const uint16_t needed = (uint16_t)((frame_len + SP_LIMIT_CHUNK_PAYLOAD - 1U) /
                                       SP_LIMIT_CHUNK_PAYLOAD);
    if (needed == 0U || needed > SP_LIMIT_CHUNK_COUNT_MAX || cap < needed) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    for (uint16_t index = 0U; index < needed; ++index) {
        sp_chunk_t *chunk = &chunks[index];
        memset(chunk, 0, sizeof(*chunk));
        chunk->kind = SP_LIMIT_CHUNK_KIND_AVATAR;
        chunk->chunk_index = (uint8_t)index;
        chunk->chunk_count = (uint8_t)needed;
        memcpy(chunk->pubkey_hash, pubkey_hash, SP_LIMIT_DIGEST_LEN);
        memcpy(chunk->avatar_digest, avatar_digest, SP_LIMIT_DIGEST_LEN);
        const uint16_t offset = (uint16_t)(index * SP_LIMIT_CHUNK_PAYLOAD);
        const uint16_t remaining = (uint16_t)(frame_len - offset);
        chunk->payload_len = (uint8_t)(remaining < SP_LIMIT_CHUNK_PAYLOAD
                                           ? remaining : SP_LIMIT_CHUNK_PAYLOAD);
        memcpy(chunk->payload, frame + offset, chunk->payload_len);
    }
    *count = needed;
    return SP_REFUSAL_NONE;
}

static sp_refusal_t chunk_validate(const sp_chunk_t *chunk) {
    if (chunk == NULL || chunk->kind != SP_LIMIT_CHUNK_KIND_AVATAR ||
        chunk->chunk_count == 0U || chunk->chunk_count > SP_LIMIT_CHUNK_COUNT_MAX ||
        chunk->chunk_index >= chunk->chunk_count ||
        chunk->payload_len > SP_LIMIT_CHUNK_PAYLOAD) {
        return SP_REFUSAL_MALFORMED_PACKET;
    }
    return SP_REFUSAL_NONE;
}

sp_refusal_t sp_chunk_serialize(const sp_chunk_t *chunk,
                                uint8_t out[SP_LIMIT_SUBEVENT_MAX], uint8_t *len) {
    if (out == NULL || len == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    const sp_refusal_t refusal = chunk_validate(chunk);
    if (refusal != SP_REFUSAL_NONE) {
        return refusal;
    }
    out[0] = chunk->kind;
    out[1] = chunk->chunk_index;
    out[2] = chunk->chunk_count;
    memcpy(out + 3U, chunk->pubkey_hash, SP_LIMIT_DIGEST_LEN);
    memcpy(out + 11U, chunk->avatar_digest, SP_LIMIT_DIGEST_LEN);
    memcpy(out + SP_LIMIT_CHUNK_HEADER, chunk->payload, chunk->payload_len);
    *len = (uint8_t)(SP_LIMIT_CHUNK_HEADER + chunk->payload_len);
    return SP_REFUSAL_NONE;
}

sp_refusal_t sp_chunk_parse(const uint8_t *raw, uint8_t len, sp_chunk_t *out) {
    if (raw == NULL || out == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    if (len < SP_LIMIT_CHUNK_HEADER || len > SP_LIMIT_SUBEVENT_MAX) {
        return SP_REFUSAL_MALFORMED_PACKET;
    }
    memset(out, 0, sizeof(*out));
    out->kind = raw[0];
    out->chunk_index = raw[1];
    out->chunk_count = raw[2];
    memcpy(out->pubkey_hash, raw + 3U, SP_LIMIT_DIGEST_LEN);
    memcpy(out->avatar_digest, raw + 11U, SP_LIMIT_DIGEST_LEN);
    out->payload_len = (uint8_t)(len - SP_LIMIT_CHUNK_HEADER);
    memcpy(out->payload, raw + SP_LIMIT_CHUNK_HEADER, out->payload_len);
    return chunk_validate(out);
}

void sp_reassembler_init(sp_reassembler_t *rx) {
    if (rx != NULL) {
        memset(rx, 0, sizeof(*rx));
    }
}

bool sp_reassembler_complete(const sp_reassembler_t *rx) {
    return rx != NULL && rx->active == 0U && rx->chunk_count > 0U &&
           rx->received_mask == ((1U << rx->chunk_count) - 1U);
}

sp_refusal_t sp_reassembler_partial_profile(const sp_reassembler_t *rx,
                                            sp_avatar_profile_t *out) {
    if (rx == NULL || out == NULL || rx->active == 0U || rx->chunk_count <= 1U ||
        (rx->received_mask & 1U) == 0U) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    memcpy(out->pubkey_hash, rx->pubkey_hash, SP_LIMIT_DIGEST_LEN);
    memcpy(out->avatar_digest, rx->avatar_digest, SP_LIMIT_DIGEST_LEN);
    return SP_REFUSAL_PARTIAL_PROFILE;
}

sp_refusal_t sp_reassembler_feed(sp_reassembler_t *rx, const sp_chunk_t *chunk,
                                 uint8_t transport, sp_avatar_profile_t *out,
                                 uint8_t *completed) {
    if (rx == NULL || completed == NULL || transport == SP_TRANSPORT_NONE ||
        transport > SP_TRANSPORT_OFFLINE_FILE) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    *completed = 0U;
    const sp_refusal_t valid = chunk_validate(chunk);
    if (valid != SP_REFUSAL_NONE) {
        return valid;
    }
    /* Legacy / BLE 5.0 periodic-adv fallback: chunk 0 only, named
     * PARTIAL_PROFILE. Never silently promote it to a complete Avatar. */
    if (transport == SP_TRANSPORT_PERIODIC_ADV_LITE && chunk->chunk_count > 1U &&
        chunk->chunk_index == 0U) {
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
            memcpy(out->pubkey_hash, chunk->pubkey_hash, SP_LIMIT_DIGEST_LEN);
            memcpy(out->avatar_digest, chunk->avatar_digest, SP_LIMIT_DIGEST_LEN);
        }
        return SP_REFUSAL_PARTIAL_PROFILE;
    }
    if (rx->active == 0U) {
        rx->active = 1U;
        rx->transport = transport;
        rx->chunk_count = chunk->chunk_count;
        rx->received_mask = 0U;
        rx->frame_len = 0U;
        memcpy(rx->pubkey_hash, chunk->pubkey_hash, SP_LIMIT_DIGEST_LEN);
        memcpy(rx->avatar_digest, chunk->avatar_digest, SP_LIMIT_DIGEST_LEN);
    } else {
        if (rx->transport != transport || rx->chunk_count != chunk->chunk_count ||
            memcmp(rx->pubkey_hash, chunk->pubkey_hash, SP_LIMIT_DIGEST_LEN) != 0 ||
            memcmp(rx->avatar_digest, chunk->avatar_digest, SP_LIMIT_DIGEST_LEN) != 0) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        const uint8_t bit = (uint8_t)(1U << chunk->chunk_index);
        if ((rx->received_mask & bit) != 0U) {
            return SP_REFUSAL_REPLAY_REJECTED;
        }
    }
    const uint16_t offset = (uint16_t)(chunk->chunk_index * SP_LIMIT_CHUNK_PAYLOAD);
    const uint16_t end = (uint16_t)(offset + chunk->payload_len);
    if (end > SP_LIMIT_FRAME_MAX) {
        return SP_REFUSAL_MALFORMED_PACKET;
    }
    memcpy(rx->frame + offset, chunk->payload, chunk->payload_len);
    if (end > rx->frame_len) {
        rx->frame_len = end;
    }
    rx->received_mask |= (uint8_t)(1U << chunk->chunk_index);
    const uint8_t expected_mask = (uint8_t)((1U << rx->chunk_count) - 1U);
    if (rx->received_mask == expected_mask) {
        const uint16_t frame_len = rx->frame_len;
        const sp_refusal_t decoded = sp_avatar_decode(rx->frame, frame_len, out);
        sp_reassembler_init(rx);
        rx->chunk_count = 0U;
        if (decoded == SP_REFUSAL_NONE) {
            *completed = 1U;
        }
        return decoded;
    }
    return SP_REFUSAL_NONE;
}
