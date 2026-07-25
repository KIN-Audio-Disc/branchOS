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
    return 0;
}
