/* SPDX-License-Identifier: BSD-3-Clause */
#include "kin_catalog_format.h"

#include <string.h>

/* The catalog text fields are ID3_TEXT_BYTES on the wire and in the struct;
 * the generated layout constant must track it exactly or every 64-byte field
 * seeks to the wrong place. */
#if KIN_CATALOG_TEXT_BYTES != ID3_TEXT_BYTES
#error "KIN_CATALOG_TEXT_BYTES must equal ID3_TEXT_BYTES (tools/catalog_format.py)"
#endif

/* ---- little-endian primitives ------------------------------------------- */

static void put_u16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)((value >> 8) & 0xFFU);
}

static void put_u32(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)((value >> 8) & 0xFFU);
    out[2] = (uint8_t)((value >> 16) & 0xFFU);
    out[3] = (uint8_t)((value >> 24) & 0xFFU);
}

static uint16_t get_u16(const uint8_t *in) {
    return (uint16_t)((uint16_t)in[0] | ((uint16_t)in[1] << 8));
}

static uint32_t get_u32(const uint8_t *in) {
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
           ((uint32_t)in[3] << 24);
}

/*
 * Copy a string into a fixed field, NUL-padded.
 *
 * Padding rather than leaving the tail undefined keeps records byte-identical
 * for identical input, which is what lets a rebuild be compared against the
 * previous catalog to decide whether anything actually changed.
 */
static void put_text(uint8_t *out, size_t capacity, const char *text) {
    memset(out, 0, capacity);
    for (size_t i = 0U; (i + 1U) < capacity; ++i) {
        if (text[i] == '\0') {
            break;
        }
        out[i] = (uint8_t)text[i];
    }
}

/* Copy out, forcing termination even if the stored field was not terminated. */
static void get_text(char *out, size_t capacity, const uint8_t *in) {
    memcpy(out, in, capacity);
    out[capacity - 1U] = '\0';
}

/* ---- header ------------------------------------------------------------- */

void kin_catalog_encode_header(const kin_catalog_header_t *header,
                               uint8_t out[KIN_CATALOG_HEADER_BYTES]) {
    memset(out, 0, KIN_CATALOG_HEADER_BYTES);
    /* Binary magic in a zero-padded fixed-width field, not a C string. */
    memcpy(out, KIN_CATALOG_MAGIC, KIN_CATALOG_MAGIC_BYTES); // NOLINT
    put_u16(&out[KIN_CATALOG_HDR_VERSION_OFFSET], header->version);
    put_u16(&out[KIN_CATALOG_HDR_RECORD_BYTES_OFFSET], header->record_bytes);
    put_u32(&out[KIN_CATALOG_HDR_RECORD_COUNT_OFFSET], header->record_count);
    put_u32(&out[KIN_CATALOG_HDR_GENERATION_OFFSET], header->generation);
    /* 20..31 reserved, already zeroed. */
}

bool kin_catalog_decode_header(const uint8_t in[KIN_CATALOG_HEADER_BYTES],
                               kin_catalog_header_t *out) {
    memset(out, 0, sizeof(*out));

    if (memcmp(in, KIN_CATALOG_MAGIC, KIN_CATALOG_MAGIC_BYTES) != 0) {
        return false;
    }

    out->version = get_u16(&in[KIN_CATALOG_HDR_VERSION_OFFSET]);
    out->record_bytes = get_u16(&in[KIN_CATALOG_HDR_RECORD_BYTES_OFFSET]);
    out->record_count = get_u32(&in[KIN_CATALOG_HDR_RECORD_COUNT_OFFSET]);
    out->generation = get_u32(&in[KIN_CATALOG_HDR_GENERATION_OFFSET]);

    /*
     * Reject a catalog this build cannot read rather than reading it wrongly.
     * Both checks matter: a version bump means the meaning changed, and a
     * record size mismatch means every seek would land mid-record.
     */
    if ((out->version != KIN_CATALOG_VERSION) || (out->record_bytes != KIN_CATALOG_RECORD_BYTES)) {
        return false;
    }
    return true;
}

/* ---- record ------------------------------------------------------------- */

void kin_catalog_encode_record(const kin_catalog_record_t *record,
                               uint8_t out[KIN_CATALOG_RECORD_BYTES]) {
    memset(out, 0, KIN_CATALOG_RECORD_BYTES);

    put_u32(&out[KIN_CATALOG_REC_ID_OFFSET], record->id);
    put_u32(&out[KIN_CATALOG_REC_DURATION_MS_OFFSET], record->duration_ms);
    put_u32(&out[KIN_CATALOG_REC_AUDIO_OFFSET_OFFSET], record->audio_offset);
    put_u32(&out[KIN_CATALOG_REC_ART_OFFSET_OFFSET], record->art_offset);
    put_u32(&out[KIN_CATALOG_REC_ART_LENGTH_OFFSET], record->art_length);
    put_u16(&out[KIN_CATALOG_REC_YEAR_OFFSET], record->year);
    put_u16(&out[KIN_CATALOG_REC_TRACK_NUMBER_OFFSET], record->track_number);
    out[KIN_CATALOG_REC_ART_FORMAT_OFFSET] = record->art_format;
    out[KIN_CATALOG_REC_FLAGS_OFFSET] = record->flags;
    /* 26..27 reserved. */

    put_text(&out[KIN_CATALOG_REC_PATH_OFFSET], KIN_CATALOG_PATH_BYTES, record->path);
    put_text(&out[KIN_CATALOG_REC_TITLE_OFFSET], KIN_CATALOG_TEXT_BYTES, record->title);
    put_text(&out[KIN_CATALOG_REC_ARTIST_OFFSET], KIN_CATALOG_TEXT_BYTES, record->artist);
    put_text(&out[KIN_CATALOG_REC_ALBUM_OFFSET], KIN_CATALOG_TEXT_BYTES, record->album);
}

bool kin_catalog_decode_record(const uint8_t in[KIN_CATALOG_RECORD_BYTES],
                               kin_catalog_record_t *out) {
    memset(out, 0, sizeof(*out));

    out->id = get_u32(&in[KIN_CATALOG_REC_ID_OFFSET]);
    out->duration_ms = get_u32(&in[KIN_CATALOG_REC_DURATION_MS_OFFSET]);
    out->audio_offset = get_u32(&in[KIN_CATALOG_REC_AUDIO_OFFSET_OFFSET]);
    out->art_offset = get_u32(&in[KIN_CATALOG_REC_ART_OFFSET_OFFSET]);
    out->art_length = get_u32(&in[KIN_CATALOG_REC_ART_LENGTH_OFFSET]);
    out->year = get_u16(&in[KIN_CATALOG_REC_YEAR_OFFSET]);
    out->track_number = get_u16(&in[KIN_CATALOG_REC_TRACK_NUMBER_OFFSET]);
    out->art_format = in[KIN_CATALOG_REC_ART_FORMAT_OFFSET];
    out->flags = in[KIN_CATALOG_REC_FLAGS_OFFSET];

    get_text(out->path, KIN_CATALOG_PATH_BYTES, &in[KIN_CATALOG_REC_PATH_OFFSET]);
    get_text(out->title, KIN_CATALOG_TEXT_BYTES, &in[KIN_CATALOG_REC_TITLE_OFFSET]);
    get_text(out->artist, KIN_CATALOG_TEXT_BYTES, &in[KIN_CATALOG_REC_ARTIST_OFFSET]);
    get_text(out->album, KIN_CATALOG_TEXT_BYTES, &in[KIN_CATALOG_REC_ALBUM_OFFSET]);

    /*
     * A record with no path cannot be played, so it is not a record. This is
     * the check that catches a catalog truncated by a host yanking the cable
     * mid-write: the tail decodes as zeros and stops the read cleanly.
     */
    return out->path[0] != '\0';
}

/* ---- identity ----------------------------------------------------------- */

uint32_t kin_catalog_id_for_path(const char *path) {
    /*
     * FNV-1a. Chosen for being four lines and having good avalanche on short
     * ASCII strings, which is all that is asked of it - this identifies a track
     * within one device's catalog, it is not a security or dedup hash.
     */
    uint32_t hash = 2166136261U;

    for (size_t i = 0U; path[i] != '\0'; ++i) {
        hash ^= (uint32_t)(uint8_t)path[i];
        hash *= 16777619U;
    }

    /* Zero is reserved for "no track", so fold it away. */
    return (hash == 0U) ? 1U : hash;
}
