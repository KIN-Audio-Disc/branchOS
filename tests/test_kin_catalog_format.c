/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The catalog is read back after power cycles and after a host has had write
 * access to the card, so "the bytes are what we wrote" is an assumption worth
 * testing rather than trusting.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kin_catalog_format.h"

static void test_header_round_trips(void) {
    const kin_catalog_header_t written = {
        .version = KIN_CATALOG_VERSION,
        .record_bytes = KIN_CATALOG_RECORD_BYTES,
        .record_count = 1234U,
        .generation = 7U,
    };
    uint8_t bytes[KIN_CATALOG_HEADER_BYTES];
    kin_catalog_header_t read;

    kin_catalog_encode_header(&written, bytes);
    assert(kin_catalog_decode_header(bytes, &read));
    assert(read.version == written.version);
    assert(read.record_bytes == written.record_bytes);
    assert(read.record_count == written.record_count);
    assert(read.generation == written.generation);
}

static void test_header_rejects_foreign_data(void) {
    uint8_t bytes[KIN_CATALOG_HEADER_BYTES];
    kin_catalog_header_t read;

    /* All zeros is what a freshly allocated but unwritten block looks like. */
    memset(bytes, 0, sizeof(bytes));
    assert(!kin_catalog_decode_header(bytes, &read));

    /* Right magic, wrong version: the meaning changed, so refuse it. */
    const kin_catalog_header_t written = {
        .version = KIN_CATALOG_VERSION + 1U,
        .record_bytes = KIN_CATALOG_RECORD_BYTES,
        .record_count = 1U,
        .generation = 1U,
    };
    kin_catalog_encode_header(&written, bytes);
    assert(!kin_catalog_decode_header(bytes, &read));

    /*
     * Right magic and version, wrong record size. This one matters most: every
     * seek would land mid-record and decode plausible nonsense.
     */
    const kin_catalog_header_t wrong_size = {
        .version = KIN_CATALOG_VERSION,
        .record_bytes = KIN_CATALOG_RECORD_BYTES / 2U,
        .record_count = 1U,
        .generation = 1U,
    };
    kin_catalog_encode_header(&wrong_size, bytes);
    assert(!kin_catalog_decode_header(bytes, &read));
}

static void test_record_round_trips(void) {
    kin_catalog_record_t written;
    memset(&written, 0, sizeof(written));

    strcpy(written.path, "/MUSIC/Collision Data.mp3");
    strcpy(written.title, "Collision Data");
    strcpy(written.artist, "Iglooghost");
    strcpy(written.album, "Lei Line Eon");
    written.id = kin_catalog_id_for_path(written.path);
    written.duration_ms = 213000U;
    written.audio_offset = 4096U;
    written.art_offset = 512U;
    written.art_length = 98304U;
    written.year = 2021U;
    written.track_number = 3U;
    written.art_format = 1U;

    uint8_t bytes[KIN_CATALOG_RECORD_BYTES];
    kin_catalog_record_t read;

    kin_catalog_encode_record(&written, bytes);
    assert(kin_catalog_decode_record(bytes, &read));

    assert(strcmp(read.path, written.path) == 0);
    assert(strcmp(read.title, written.title) == 0);
    assert(strcmp(read.artist, written.artist) == 0);
    assert(strcmp(read.album, written.album) == 0);
    assert(read.id == written.id);
    assert(read.duration_ms == written.duration_ms);
    assert(read.audio_offset == written.audio_offset);
    assert(read.art_offset == written.art_offset);
    assert(read.art_length == written.art_length);
    assert(read.year == written.year);
    assert(read.track_number == written.track_number);
    assert(read.art_format == written.art_format);
}

/* A truncated catalog decodes as zeros; that must end the read, not continue. */
static void test_empty_record_is_rejected(void) {
    uint8_t bytes[KIN_CATALOG_RECORD_BYTES];
    kin_catalog_record_t read;

    memset(bytes, 0, sizeof(bytes));
    assert(!kin_catalog_decode_record(bytes, &read));
}

/* An unterminated stored field must not run past its own bounds on read. */
static void test_unterminated_fields_are_contained(void) {
    uint8_t bytes[KIN_CATALOG_RECORD_BYTES];
    kin_catalog_record_t read;

    memset(bytes, 'A', sizeof(bytes));
    assert(kin_catalog_decode_record(bytes, &read));
    assert(strlen(read.path) == (KIN_CATALOG_PATH_BYTES - 1U));
    assert(strlen(read.title) == (ID3_TEXT_BYTES - 1U));
    assert(strlen(read.artist) == (ID3_TEXT_BYTES - 1U));
    assert(strlen(read.album) == (ID3_TEXT_BYTES - 1U));
}

/*
 * Ids are derived from the path so they survive a rebuild: adding one file must
 * not renumber the others, or a client's selection would silently move.
 */
static void test_ids_are_stable_and_distinct(void) {
    const uint32_t a = kin_catalog_id_for_path("/MUSIC/one.mp3");
    const uint32_t b = kin_catalog_id_for_path("/MUSIC/two.mp3");

    assert(a == kin_catalog_id_for_path("/MUSIC/one.mp3"));
    assert(a != b);
    assert(a != 0U);
    assert(b != 0U);
    /* Never zero, which is reserved for "no track". */
    assert(kin_catalog_id_for_path("") != 0U);
}

/* Encoding is deterministic, so an unchanged library produces an identical file. */
static void test_encoding_is_deterministic(void) {
    kin_catalog_record_t record;
    memset(&record, 0xAB, sizeof(record));
    strcpy(record.path, "/MUSIC/x.mp3");
    strcpy(record.title, "x");
    strcpy(record.artist, "y");
    strcpy(record.album, "z");

    uint8_t first[KIN_CATALOG_RECORD_BYTES];
    uint8_t second[KIN_CATALOG_RECORD_BYTES];
    kin_catalog_encode_record(&record, first);
    kin_catalog_encode_record(&record, second);

    assert(memcmp(first, second, sizeof(first)) == 0);
}

int main(void) {
    test_header_round_trips();
    test_header_rejects_foreign_data();
    test_record_round_trips();
    test_empty_record_is_rejected();
    test_unterminated_fields_are_contained();
    test_ids_are_stable_and_distinct();
    test_encoding_is_deterministic();
    printf("kin_catalog_format: all tests passed\n");
    return 0;
}
