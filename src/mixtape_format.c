/* SPDX-License-Identifier: BSD-3-Clause */
#include "mixtape_format.h"

#include <string.h>

static uint16_t read_u16(const uint8_t *source) {
    return (uint16_t)source[0] | ((uint16_t)source[1] << 8U);
}

static uint32_t read_u32(const uint8_t *source) {
    return (uint32_t)source[0] | ((uint32_t)source[1] << 8U) | ((uint32_t)source[2] << 16U) |
           ((uint32_t)source[3] << 24U);
}

static void write_u16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
}

static void write_u32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
    destination[2] = (uint8_t)(value >> 16U);
    destination[3] = (uint8_t)(value >> 24U);
}

/* True when every byte in [start, start+len) is zero. */
static bool all_zero(const uint8_t *start, size_t len) {
    for (size_t i = 0U; i < len; i++) {
        if (start[i] != 0U) {
            return false;
        }
    }
    return true;
}

void mixtape_encode_file_header(const mixtape_file_header_t *header,
                                uint8_t out[MIXTAPE_FILE_HEADER_BYTES]) {
    memset(out, 0, MIXTAPE_FILE_HEADER_BYTES);
    /* out was just zeroed by the memset above, so the magic copy is
     * null-terminated. */
    // NOLINTNEXTLINE(bugprone-not-null-terminated-result)
    memcpy(out, MIXTAPE_MAGIC, MIXTAPE_MAGIC_BYTES);
    write_u16(out + 6U, MIXTAPE_FORMAT_VERSION);
    write_u16(out + 8U, header->record_bytes);
    write_u32(out + 10U, header->record_count);
    write_u32(out + 14U, header->generation);
    write_u32(out + 18U, header->next_id);
    /* out[22..31] reserved, zero */
}

bool mixtape_decode_file_header(const uint8_t in[MIXTAPE_FILE_HEADER_BYTES],
                                mixtape_file_header_t *out) {
    if (in == NULL || memcmp(in, MIXTAPE_MAGIC, MIXTAPE_MAGIC_BYTES) != 0 ||
        read_u16(in + 6U) != MIXTAPE_FORMAT_VERSION || !all_zero(in + 22U, 10U)) {
        return false;
    }
    if (out != NULL) {
        out->version = MIXTAPE_FORMAT_VERSION;
        out->record_bytes = read_u16(in + 8U);
        out->record_count = read_u32(in + 10U);
        out->generation = read_u32(in + 14U);
        out->next_id = read_u32(in + 18U);
    }
    return true;
}

void mixtape_encode_header(const mixtape_header_t *header, uint8_t out[MIXTAPE_HEADER_BYTES]) {
    memset(out, 0, MIXTAPE_HEADER_BYTES);
    write_u32(out + 0U, header->id);
    write_u32(out + 4U, header->entry_count);
    write_u32(out + 8U, header->entry_offset);
    write_u32(out + 12U, header->total_duration_ms);
    write_u32(out + 16U, header->side_duration_ms);
    write_u32(out + 20U, header->side_count);
    write_u32(out + 24U, header->note_offset);
    write_u16(out + 28U, header->note_length);
    write_u16(out + 30U, header->flags);
    memcpy(out + 32U, header->name, AP510_MIXTAPE_NAME_BYTES);
    /* out[96..127] reserved, zero */
}

bool mixtape_decode_header(const uint8_t in[MIXTAPE_HEADER_BYTES], mixtape_header_t *out) {
    if (in == NULL || !all_zero(in + 96U, 32U)) {
        return false;
    }
    if (out != NULL) {
        out->id = read_u32(in + 0U);
        out->entry_count = read_u32(in + 4U);
        out->entry_offset = read_u32(in + 8U);
        out->total_duration_ms = read_u32(in + 12U);
        out->side_duration_ms = read_u32(in + 16U);
        out->side_count = read_u32(in + 20U);
        out->note_offset = read_u32(in + 24U);
        out->note_length = read_u16(in + 28U);
        out->flags = read_u16(in + 30U);
        memcpy(out->name, in + 32U, AP510_MIXTAPE_NAME_BYTES);
        /* name is NUL-terminated by convention; decode trusts the writer. */
        out->name[AP510_MIXTAPE_NAME_BYTES - 1U] = '\0';
        memset(out->pad, 0, sizeof(out->pad));
    }
    return true;
}

void mixtape_encode_entry(const mixtape_entry_t *entry, uint8_t out[MIXTAPE_ENTRY_BYTES]) {
    memset(out, 0, MIXTAPE_ENTRY_BYTES);
    write_u32(out + 0U, entry->track_id);
    write_u32(out + 4U, entry->start_ms);
    write_u32(out + 8U, entry->end_ms);
    write_u32(out + 12U, entry->flags);
}

bool mixtape_decode_entry(const uint8_t in[MIXTAPE_ENTRY_BYTES], mixtape_entry_t *out) {
    if (in == NULL) {
        return false;
    }
    if (out != NULL) {
        out->track_id = read_u32(in + 0U);
        out->start_ms = read_u32(in + 4U);
        out->end_ms = read_u32(in + 8U);
        out->flags = read_u32(in + 12U);
    }
    return true;
}
