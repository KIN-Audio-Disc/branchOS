/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Shared track list tests.
 *
 * The list is single-writer (library task) / single-reader (display task); the
 * writer contract tested here is that a rebuild leaves count + entries
 * consistent with an EVEN generation (the reader's seqlock check), that the
 * list truncates at TRACK_LIST_MAX, and that reads stay in bounds.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kin_catalog_fake.h"
#include "track_list.h"

static void make_record(kin_catalog_record_t *rec, uint32_t id, const char *title,
                        const char *path) {
    memset(rec, 0, sizeof(*rec));
    rec->id = id;
    rec->duration_ms = 1000U + id * 7U;
    rec->audio_offset = 4096U;
    rec->art_offset = 512U;
    rec->art_length = 16384U;
    rec->art_format = (uint8_t)ID3_ART_JPEG;
    rec->year = 2000U + (uint16_t)(id % 25U);
    rec->track_number = (uint16_t)(id + 1U);
    snprintf(rec->title, sizeof(rec->title), "%s", title);
    snprintf(rec->path, sizeof(rec->path), "%s", path);
    snprintf(rec->artist, sizeof(rec->artist), "Artist %u", (unsigned int)id);
    snprintf(rec->album, sizeof(rec->album), "Album %u", (unsigned int)id);
}

static void test_build_populates_entries(void) {
    kin_catalog_record_t records[3];
    uint32_t i;

    for (i = 0; i < 3U; ++i) {
        make_record(&records[i], i, i == 0U ? "First" : "Later", "/MUSIC/track.mp3");
    }
    test_kin_catalog_fake_set(records, 3U);
    track_list_init();

    assert(track_list_build_from_catalog());
    assert(track_list_count() == 3U);
    assert((track_list_generation() & 1U) == 0U); /* even = clean to read */

    const track_entry_t *entry = track_list_get(0);
    assert(entry != NULL);
    assert(entry->catalog_index == 0U);
    assert(entry->duration_ms == records[0].duration_ms);
    assert(entry->art_offset == records[0].art_offset);
    assert(entry->art_length == records[0].art_length);
    assert(entry->art_format == (uint8_t)ID3_ART_JPEG);
    assert(entry->resource_id == 0U); /* reserved; the UI assigns its own */
    assert(strcmp(entry->title, "First") == 0);
    assert(strcmp(entry->path, "/MUSIC/track.mp3") == 0);

    assert(strcmp(track_list_get(2)->artist, "Artist 2") == 0);
}

static void test_empty_catalog_builds_nothing(void) {
    test_kin_catalog_fake_set(NULL, 0U);
    track_list_init();

    assert(!track_list_build_from_catalog());
    assert(track_list_count() == 0U);
    assert((track_list_generation() & 1U) == 0U);
    assert(track_list_get(0) == NULL);
}

static void test_build_truncates_at_max(void) {
    kin_catalog_record_t records[TRACK_LIST_MAX + 16U];
    uint32_t i;

    for (i = 0; i < TRACK_LIST_MAX + 16U; ++i) {
        make_record(&records[i], i, "Track", "/MUSIC/track.mp3");
    }
    test_kin_catalog_fake_set(records, TRACK_LIST_MAX + 16U);
    track_list_init();

    assert(track_list_build_from_catalog());
    assert(track_list_count() == TRACK_LIST_MAX);
    assert(track_list_get(TRACK_LIST_MAX - 1U) != NULL);
    assert(track_list_get(TRACK_LIST_MAX) == NULL);
}

static void test_rebuild_is_consistent_and_increments_generation(void) {
    kin_catalog_record_t records[2];
    uint32_t gen_after_first;

    make_record(&records[0], 0, "A", "/MUSIC/a.mp3");
    make_record(&records[1], 1, "B", "/MUSIC/b.mp3");
    test_kin_catalog_fake_set(records, 2U);
    track_list_init();

    assert(track_list_build_from_catalog());
    gen_after_first = track_list_generation();
    assert((gen_after_first & 1U) == 0U);

    /* Rebuild with a different library; every entry must be replaced, not
     * appended, and the generation must move so a reader can notice. */
    test_kin_catalog_fake_set(&records[1], 1U);
    assert(track_list_build_from_catalog());
    assert(track_list_count() == 1U);
    assert(track_list_generation() > gen_after_first);
    assert((track_list_generation() & 1U) == 0U);
    assert(strcmp(track_list_get(0)->title, "B") == 0);
    assert(track_list_get(1) == NULL);
}

static void test_get_bounds(void) {
    kin_catalog_record_t records[1];

    make_record(&records[0], 0, "Solo", "/MUSIC/solo.mp3");
    test_kin_catalog_fake_set(records, 1U);
    track_list_init();
    assert(track_list_build_from_catalog());

    assert(track_list_get(0) != NULL);
    assert(track_list_get(1) == NULL);
    assert(track_list_get(1000U) == NULL);
}

int main(void) {
    test_build_populates_entries();
    test_empty_catalog_builds_nothing();
    test_build_truncates_at_max();
    test_rebuild_is_consistent_and_increments_generation();
    test_get_bounds();
    printf("track_list: all tests passed\n");
    return 0;
}
