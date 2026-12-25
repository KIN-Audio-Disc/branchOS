/* SPDX-License-Identifier: BSD-3-Clause */
/* Replay the generated CRC-32, TLV/COBS Avatar, <=31 B chunk and encounter
 * fixtures from abi.json through the C engine. A fixture that drifted from
 * abi.json fails here. */
#include "streetpass/streetpass_abi.h"
#include "streetpass/streetpass_modules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            return 1;                                                                  \
        }                                                                              \
    } while (0)

#define MAX_AVATARS 8
#define MAX_CHUNKS 64
#define MAX_STEPS 16
#define LINE_MAX 512

typedef struct {
    char name[32];
    uint8_t flags;
    uint8_t tlv[SP_LIMIT_FRAME_MAX];
    uint16_t tlv_len;
    uint32_t crc;
    uint8_t frame[SP_LIMIT_FRAME_MAX];
    uint16_t frame_len;
} golden_avatar_t;

typedef struct {
    char avatar[32];
    uint8_t index;
    uint8_t count;
    uint8_t pk[8];
    uint8_t ad[8];
    uint8_t chunk[SP_LIMIT_SUBEVENT_MAX];
    uint8_t chunk_len;
} golden_chunk_t;

typedef struct {
    uint8_t n;
    char event[40];
    char avatar[32];
    uint8_t transport;
    uint32_t ticks;
    int8_t rssi;
    char refusal[40];
    char state[40];
    uint16_t count;
} golden_step_t;

static int hex_bytes(const char *hex, uint8_t *out, uint16_t cap, uint16_t *len) {
    const size_t n = strlen(hex);
    if ((n & 1U) != 0U || n / 2U > cap) {
        return -1;
    }
    for (size_t i = 0U; i < n / 2U; ++i) {
        char pair[3] = {hex[2 * i], hex[2 * i + 1], '\0'};
        out[i] = (uint8_t)strtoul(pair, NULL, 16);
    }
    *len = (uint16_t)(n / 2U);
    return 0;
}

static char *field(char **cursor) {
    char *start = *cursor;
    if (start == NULL) {
        return NULL;
    }
    char *sep = strchr(start, '|');
    if (sep != NULL) {
        *sep = '\0';
        *cursor = sep + 1;
    } else {
        *cursor = NULL;
    }
    return start;
}

static void strip_newline(char *s) {
    s[strcspn(s, "\r\n")] = '\0';
}

static int avatar_by_name(const golden_avatar_t *avatars, size_t count,
                          const char *name, const golden_avatar_t **out) {
    for (size_t i = 0U; i < count; ++i) {
        if (strcmp(avatars[i].name, name) == 0) {
            *out = &avatars[i];
            return 0;
        }
    }
    return -1;
}

/* Golden input profiles — the field values from abi.json golden.avatars. */
static void golden_profile(const char *name, sp_avatar_profile_t *out) {
    memset(out, 0, sizeof(*out));
    const uint8_t digest[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint8_t pk[8] = {0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18};
    memcpy(out->avatar_digest, digest, 8U);
    memcpy(out->pubkey_hash, pk, 8U);
    if (strcmp(name, "minimal") == 0) {
        out->flags = SP_LIMIT_CONSENT_DEFAULT;
    } else if (strcmp(name, "full-consent") == 0) {
        out->flags = SP_LIMIT_CONSENT_ALL;
        out->username_len = 3U;
        memcpy(out->username, "KIN", 3U);
        out->release_id = 66051U;
        out->track_no = 7U;
        out->top_genres[0] = 3U;
        out->top_genres[1] = 5U;
        out->top_genres[2] = 8U;
        out->birthday_mm = 7U;
        out->birthday_dd = 19U;
        out->region = 165U;
    } else if (strcmp(name, "consent-gated") == 0) {
        out->flags = SP_LIMIT_CONSENT_USERNAME | SP_LIMIT_CONSENT_NOW_PLAYING |
                     SP_LIMIT_CONSENT_TOP_GENRES;
        out->username_len = 3U;
        memcpy(out->username, "KIN", 3U);
        out->release_id = 66051U;
        out->track_no = 7U;
        out->top_genres[0] = 3U;
        out->top_genres[1] = 5U;
        out->top_genres[2] = 8U;
        if ((out->flags & SP_LIMIT_CONSENT_BIRTHDAY) != 0U) {
            out->birthday_mm = 7U;
            out->birthday_dd = 19U;
        }
        if ((out->flags & SP_LIMIT_CONSENT_REGION) != 0U) {
            out->region = 165U;
        }
    } else {
        fprintf(stderr, "unknown golden avatar %s\n", name);
        return;
    }
}

static int check_crc(const char *path) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return 2;
    }
    char line[LINE_MAX];
    int rows = 0;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '#' || strncmp(line, "input|", 6) == 0) {
            continue;
        }
        char *cursor = line;
        char *input = field(&cursor);
        char *expected = field(&cursor);
        CHECK(input != NULL && expected != NULL);
        strip_newline(expected);
        uint8_t bytes[32];
        uint16_t len = 0U;
        CHECK(hex_bytes(input, bytes, sizeof(bytes), &len) == 0);
        CHECK(sp_crc32(bytes, len) == (uint32_t)strtoul(expected, NULL, 16));
        ++rows;
    }
    fclose(file);
    CHECK(rows == 1);
    return 0;
}

static int check_avatars(const char *path, golden_avatar_t *out, size_t *rows) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return 2;
    }
    char line[LINE_MAX];
    size_t count = 0U;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '#' || strncmp(line, "name|", 5) == 0) {
            continue;
        }
        CHECK(count < MAX_AVATARS);
        golden_avatar_t *row = &out[count];
        char *cursor = line;
        char *name = field(&cursor);
        char *flags_s = field(&cursor);
        char *tlv_s = field(&cursor);
        char *crc_s = field(&cursor);
        char *frame_s = field(&cursor);
        CHECK(name != NULL && frame_s != NULL);
        strip_newline(frame_s);
        snprintf(row->name, sizeof(row->name), "%s", name);
        row->flags = (uint8_t)atoi(flags_s);
        uint16_t len = 0U;
        CHECK(hex_bytes(tlv_s, row->tlv, sizeof(row->tlv), &len) == 0);
        row->tlv_len = len;
        row->crc = (uint32_t)strtoul(crc_s, NULL, 16);
        CHECK(hex_bytes(frame_s, row->frame, sizeof(row->frame), &len) == 0);
        row->frame_len = len;

        sp_avatar_profile_t profile;
        golden_profile(row->name, &profile);
        CHECK(profile.flags == row->flags);
        uint8_t tlv[SP_LIMIT_FRAME_MAX];
        uint8_t frame[SP_LIMIT_FRAME_MAX];
        uint16_t tlv_len = 0U, frame_len = 0U;
        uint32_t crc = 0U;
        CHECK(sp_tlv_encode(&profile, tlv, sizeof(tlv), &tlv_len, &crc) == SP_REFUSAL_NONE);
        CHECK(tlv_len == row->tlv_len && memcmp(tlv, row->tlv, tlv_len) == 0);
        CHECK(crc == row->crc);
        CHECK(sp_avatar_encode(&profile, frame, sizeof(frame), &frame_len) ==
              SP_REFUSAL_NONE);
        CHECK(frame_len == row->frame_len && memcmp(frame, row->frame, frame_len) == 0);

        sp_avatar_profile_t decoded;
        CHECK(sp_avatar_decode(row->frame, row->frame_len, &decoded) == SP_REFUSAL_NONE);
        CHECK(memcmp(&decoded, &profile, sizeof(profile)) == 0);
        ++count;
    }
    fclose(file);
    CHECK(count >= 3);
    *rows = count;
    return 0;
}

static int check_chunks(const char *path, const golden_avatar_t *avatars,
                        size_t avatar_rows) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return 2;
    }
    char line[LINE_MAX];
    size_t rows = 0U;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '#' || strncmp(line, "avatar|", 7) == 0) {
            continue;
        }
        CHECK(rows < MAX_CHUNKS);
        golden_chunk_t row;
        memset(&row, 0, sizeof(row));
        char *cursor = line;
        char *avatar = field(&cursor);
        char *index_s = field(&cursor);
        char *count_s = field(&cursor);
        char *pk_s = field(&cursor);
        char *ad_s = field(&cursor);
        char *hex = field(&cursor);
        CHECK(avatar != NULL && hex != NULL);
        strip_newline(hex);
        snprintf(row.avatar, sizeof(row.avatar), "%s", avatar);
        row.index = (uint8_t)atoi(index_s);
        row.count = (uint8_t)atoi(count_s);
        uint16_t len = 0U;
        CHECK(hex_bytes(pk_s, row.pk, sizeof(row.pk), &len) == 0 && len == 8U);
        CHECK(hex_bytes(ad_s, row.ad, sizeof(row.ad), &len) == 0 && len == 8U);
        CHECK(hex_bytes(hex, row.chunk, sizeof(row.chunk), &len) == 0);
        row.chunk_len = (uint8_t)len;

        const golden_avatar_t *golden = NULL;
        CHECK(avatar_by_name(avatars, avatar_rows, row.avatar, &golden) == 0);
        sp_chunk_t chunks[SP_LIMIT_CHUNK_COUNT_MAX];
        uint16_t chunk_count = 0U;
        CHECK(sp_fragment_avatar(golden->frame, golden->frame_len, row.pk, row.ad,
                                 chunks, SP_LIMIT_CHUNK_COUNT_MAX, &chunk_count) ==
              SP_REFUSAL_NONE);
        CHECK(chunk_count == row.count && row.index < chunk_count);
        uint8_t bytes[SP_LIMIT_SUBEVENT_MAX];
        uint8_t bytes_len = 0U;
        CHECK(sp_chunk_serialize(&chunks[row.index], bytes, &bytes_len) == SP_REFUSAL_NONE);
        CHECK(bytes_len == row.chunk_len &&
              memcmp(bytes, row.chunk, bytes_len) == 0);
        sp_chunk_t parsed;
        CHECK(sp_chunk_parse(row.chunk, row.chunk_len, &parsed) == SP_REFUSAL_NONE);
        CHECK(memcmp(&parsed, &chunks[row.index], sizeof(parsed)) == 0);
        ++rows;
    }
    fclose(file);
    CHECK(rows > 0);
    return 0;
}

static int check_encounters(const char *path, const golden_avatar_t *avatars,
                            size_t avatar_rows) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return 2;
    }
    sp_engine_t engine;
    sp_engine_init(&engine);
    char line[LINE_MAX];
    size_t rows = 0U;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '#' || strncmp(line, "n|", 2) == 0) {
            continue;
        }
        golden_step_t step;
        memset(&step, 0, sizeof(step));
        char *cursor = line;
        char *n_s = field(&cursor);
        char *event = field(&cursor);
        char *avatar = field(&cursor);
        char *transport_s = field(&cursor);
        char *ticks_s = field(&cursor);
        char *rssi_s = field(&cursor);
        char *refusal = field(&cursor);
        char *state = field(&cursor);
        char *count_s = field(&cursor);
        CHECK(n_s != NULL && count_s != NULL);
        strip_newline(count_s);
        step.n = (uint8_t)atoi(n_s);
        snprintf(step.event, sizeof(step.event), "%s", event);
        snprintf(step.avatar, sizeof(step.avatar), "%s", avatar);
        step.transport = (uint8_t)atoi(transport_s);
        step.ticks = (uint32_t)strtoul(ticks_s, NULL, 10);
        step.rssi = (int8_t)atoi(rssi_s);
        snprintf(step.refusal, sizeof(step.refusal), "%s", refusal);
        snprintf(step.state, sizeof(step.state), "%s", state);
        step.count = (uint16_t)atoi(count_s);

        sp_event_t evt;
        memset(&evt, 0, sizeof(evt));
        CHECK(strncmp(step.event, "SP_EVT_", 7) == 0);
        CHECK(strcmp(step.event, sp_event_name((sp_event_code_t)0)) != 0);
        /* Resolve the numeric event code through the generated name table. */
        static const struct {
            int32_t value;
            const char *name;
        } kEventNames[] = {
#include "abi/generated/streetpass_events.inc"
        };
        int32_t code = -1;
        for (size_t i = 0U; i < sizeof(kEventNames) / sizeof(kEventNames[0]); ++i) {
            if (strncmp(kEventNames[i].name, "SP_EVT_", 7) == 0 &&
                strcmp(kEventNames[i].name, step.event) == 0) {
                code = kEventNames[i].value;
                break;
            }
        }
        CHECK(code >= 0);
        evt.type = (uint8_t)code;
        evt.transport = step.transport;
        evt.seen_at_ticks = step.ticks;
        evt.rssi_i8 = step.rssi;
        if (strcmp(step.avatar, "-") != 0) {
            const golden_avatar_t *golden = NULL;
            CHECK(avatar_by_name(avatars, avatar_rows, step.avatar, &golden) == 0);
            evt.payload_len = golden->frame_len;
            memcpy(evt.payload, golden->frame, golden->frame_len);
        }
        sp_refusal_t refusals[SP_LIMIT_REFUSAL_QUEUE_MAX];
        uint16_t refusal_count = 0U;
        const sp_refusal_t primary = sp_engine_step(&engine, &evt, refusals,
                                                    SP_LIMIT_REFUSAL_QUEUE_MAX,
                                                    &refusal_count);
        CHECK(refusal_count == 1U);
        CHECK(strcmp(sp_refusal_name(primary), step.refusal) == 0);
        CHECK(strcmp(sp_state_name((sp_state_code_t)engine.state), step.state) == 0);
        CHECK(engine.encounter_count == step.count);
        ++rows;
    }
    fclose(file);
    CHECK(rows == 6);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: test_golden <fixtures-dir>\n");
        return 2;
    }
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/crc-check.golden.txt", argv[1]);
    if (check_crc(path) != 0) {
        return 1;
    }
    (void)snprintf(path, sizeof(path), "%s/avatar.golden.txt", argv[1]);
    golden_avatar_t avatars[MAX_AVATARS];
    size_t avatar_rows = 0U;
    if (check_avatars(path, avatars, &avatar_rows) != 0) {
        return 1;
    }
    (void)snprintf(path, sizeof(path), "%s/chunks.golden.txt", argv[1]);
    if (check_chunks(path, avatars, avatar_rows) != 0) {
        return 1;
    }
    (void)snprintf(path, sizeof(path), "%s/encounters.golden.txt", argv[1]);
    if (check_encounters(path, avatars, avatar_rows) != 0) {
        return 1;
    }
    printf("golden: CRC-32 check, TLV/COBS, chunks and encounters replayed from abi.json\n");
    return 0;
}
