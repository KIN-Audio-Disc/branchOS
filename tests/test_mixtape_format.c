/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host tests for the mixtape on-disk format (no I/O).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mixtape_format.h"

static void test_file_header_round_trip(void) {
    uint8_t bytes[MIXTAPE_FILE_HEADER_BYTES];
    mixtape_file_header_t fh;
    mixtape_file_header_t out;

    fh.version = MIXTAPE_FORMAT_VERSION;
    fh.record_bytes = MIXTAPE_HEADER_BYTES;
    fh.record_count = 3U;
    fh.generation = 42U;
    fh.next_id = 7U;

    mixtape_encode_file_header(&fh, bytes);
    assert(mixtape_decode_file_header(bytes, &out));
    assert(out.version == MIXTAPE_FORMAT_VERSION);
    assert(out.record_bytes == MIXTAPE_HEADER_BYTES);
    assert(out.record_count == 3U);
    assert(out.generation == 42U);
    assert(out.next_id == 7U);
}

static void test_file_header_rejects_corruption(void) {
    uint8_t bytes[MIXTAPE_FILE_HEADER_BYTES];
    mixtape_file_header_t fh;

    memset(&fh, 0, sizeof(fh));
    fh.record_bytes = MIXTAPE_ENTRY_BYTES;

    /* Bad magic. */
    memset(bytes, 0xAB, sizeof(bytes));
    assert(!mixtape_decode_file_header(bytes, NULL));

    mixtape_encode_file_header(&fh, bytes);
    /* Flip a reserved byte — must be rejected. */
    bytes[22] = 1U;
    assert(!mixtape_decode_file_header(bytes, NULL));

    /* Truncated (all zeros) must be rejected. */
    memset(bytes, 0, sizeof(bytes));
    assert(!mixtape_decode_file_header(bytes, NULL));
}

static void test_mixtape_header_round_trip(void) {
    uint8_t bytes[MIXTAPE_HEADER_BYTES];
    mixtape_header_t h;
    mixtape_header_t out;

    memset(&h, 0, sizeof(h));
    h.id = 123U;
    h.entry_count = 4U;
    h.entry_offset = 10U;
    h.total_duration_ms = 2700000U;
    h.side_duration_ms = 1800000U;
    h.side_count = 2U;
    h.note_offset = 256U;
    h.note_length = 12U;
    h.flags = AP510_MIXTAPE_FLAG_HAS_NOTE;
    strcpy(h.name, "Summer Mix");

    mixtape_encode_header(&h, bytes);
    assert(mixtape_decode_header(bytes, &out));
    assert(out.id == 123U);
    assert(out.entry_count == 4U);
    assert(out.entry_offset == 10U);
    assert(out.total_duration_ms == 2700000U);
    assert(out.side_duration_ms == 1800000U);
    assert(out.side_count == 2U);
    assert(out.note_offset == 256U);
    assert(out.note_length == 12U);
    assert(out.flags == AP510_MIXTAPE_FLAG_HAS_NOTE);
    assert(strcmp(out.name, "Summer Mix") == 0);
}

static void test_mixtape_header_rejects_nonzero_padding(void) {
    uint8_t bytes[MIXTAPE_HEADER_BYTES];
    mixtape_header_t h;

    memset(&h, 0, sizeof(h));
    h.id = 1U;

    mixtape_encode_header(&h, bytes);
    /* Reserved bytes live at 96..127 (name is 32..95). Flip one. */
    bytes[100] = 1U;
    assert(!mixtape_decode_header(bytes, NULL));
}

static void test_mixtape_entry_round_trip(void) {
    uint8_t bytes[MIXTAPE_ENTRY_BYTES];
    mixtape_entry_t e;
    mixtape_entry_t out;

    memset(&e, 0, sizeof(e));
    e.track_id = 0xDEADBEEFU;
    e.start_ms = 15000U;
    e.end_ms = 90000U;
    e.flags = 1U;

    mixtape_encode_entry(&e, bytes);
    assert(mixtape_decode_entry(bytes, &out));
    assert(out.track_id == 0xDEADBEEFU);
    assert(out.start_ms == 15000U);
    assert(out.end_ms == 90000U);
    assert(out.flags == 1U);
}

static void test_struct_sizes(void) {
    /* The frozen sizes from HEAVEN.md §4 must hold exactly. */
    assert(sizeof(mixtape_header_t) == MIXTAPE_HEADER_BYTES);
    assert(sizeof(mixtape_entry_t) == MIXTAPE_ENTRY_BYTES);
    assert(MIXTAPE_FILE_HEADER_BYTES == 32U);
}

int main(void) {
    test_file_header_round_trip();
    test_file_header_rejects_corruption();
    test_mixtape_header_round_trip();
    test_mixtape_header_rejects_nonzero_padding();
    test_mixtape_entry_round_trip();
    test_struct_sizes();
    printf("=== mixtape_format PASS ===\n");
    return 0;
}
