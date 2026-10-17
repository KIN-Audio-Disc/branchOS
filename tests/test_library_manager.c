/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <string.h>

#include "library_manager.h"

/*
 * Full-width non-terminated fields must come back NUL-terminated. A 48-byte
 * field with no NUL would otherwise be stored verbatim and every reader
 * (strcmp, printf, the UI) over-reads past the array. Exercised on both the
 * insert and the update path: without the fix the stored last byte stays
 * 'A' on both.
 */
static void test_full_width_fields_are_nul_terminated(void) {
    library_manager_t library;
    track_metadata_t track;
    const track_metadata_t *stored;

    library_manager_init(&library);
    memset(&track, 'A', sizeof track);
    track.id = 0U;
    track.duration_ms = 1U;
    assert(library_manager_upsert(&library, &track));
    stored = library_manager_get(&library, track.id);
    assert(stored != NULL);
    assert(stored->title[LIBRARY_TEXT_BYTES - 1U] == '\0');
    assert(stored->artist[LIBRARY_TEXT_BYTES - 1U] == '\0');
    assert(stored->album[LIBRARY_TEXT_BYTES - 1U] == '\0');
    assert(strlen(stored->title) == LIBRARY_TEXT_BYTES - 1U);
    assert(strlen(stored->artist) == LIBRARY_TEXT_BYTES - 1U);
    assert(strlen(stored->album) == LIBRARY_TEXT_BYTES - 1U);

    /* Update path: refill without terminators and upsert under the same id. */
    memset(&track, 'B', sizeof track);
    track.id = stored->id;
    track.duration_ms = 2U;
    assert(library_manager_upsert(&library, &track));
    assert(library_manager_count(&library) == 1U);
    stored = library_manager_get(&library, track.id);
    assert(stored != NULL);
    assert(stored->title[LIBRARY_TEXT_BYTES - 1U] == '\0');
    assert(stored->artist[LIBRARY_TEXT_BYTES - 1U] == '\0');
    assert(stored->album[LIBRARY_TEXT_BYTES - 1U] == '\0');
    assert(stored->title[0] == 'B');
    assert(strlen(stored->title) == LIBRARY_TEXT_BYTES - 1U);
}

int main(void) {
    test_full_width_fields_are_nul_terminated();
    library_manager_t library;
    library_manager_init(&library);
    assert(library_manager_count(&library) == 0U);

    track_metadata_t track = {
        .duration_ms = 183000U,
        .sample_rate_hz = 48000U,
        .content_hash = 0x12345678U,
        .title = "First",
        .artist = "Artist",
        .album = "Album",
    };
    assert(library_manager_upsert(&library, &track));
    assert(track.id != 0U);
    assert(library_manager_count(&library) == 1U);
    assert(strcmp(library_manager_get(&library, track.id)->title, "First") == 0);

    strcpy(track.title, "Updated");
    assert(library_manager_upsert(&library, &track));
    assert(library_manager_count(&library) == 1U);
    assert(strcmp(library_manager_get(&library, track.id)->title, "Updated") == 0);

    assert(library_manager_remove(&library, track.id));
    assert(library_manager_count(&library) == 0U);
    assert(library_manager_get(&library, track.id) == NULL);
    assert(!library_manager_remove(&library, track.id));
    return 0;
}
