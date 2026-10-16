/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <string.h>

#include "library_manager.h"

int main(void) {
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

    /* A producer may fill all 48 tag bytes with no NUL. Ingest must force
     * termination on the stored copy so later %s/strcmp cannot over-read. */
    {
        track_metadata_t hostile;
        const track_metadata_t *stored;
        memset(&hostile, 'A', sizeof hostile);
        hostile.id = 0U;
        assert(library_manager_upsert(&library, &hostile));
        stored = library_manager_get(&library, hostile.id);
        assert(stored != NULL);
        assert(stored->title[LIBRARY_TEXT_BYTES - 1U] == '\0');
        assert(stored->artist[LIBRARY_TEXT_BYTES - 1U] == '\0');
        assert(stored->album[LIBRARY_TEXT_BYTES - 1U] == '\0');
        assert(strlen(stored->title) == LIBRARY_TEXT_BYTES - 1U);
        assert(strcmp(stored->title, stored->artist) == 0);

        /* Same guarantee on the update path. */
        memset(&hostile, 'B', sizeof hostile);
        hostile.id = stored->id;
        assert(library_manager_upsert(&library, &hostile));
        stored = library_manager_get(&library, hostile.id);
        assert(stored != NULL);
        assert(stored->title[LIBRARY_TEXT_BYTES - 1U] == '\0');
        assert(strlen(stored->title) == LIBRARY_TEXT_BYTES - 1U);
        assert(stored->title[0] == 'B');
    }
    return 0;
}
