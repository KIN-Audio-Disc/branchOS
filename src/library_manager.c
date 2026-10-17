/* SPDX-License-Identifier: BSD-3-Clause */
#include "library_manager.h"

#include <string.h>

void library_manager_init(library_manager_t *library) {
    if (library != NULL) {
        memset(library, 0, sizeof(*library));
        library->next_id = 1U;
    }
}

/*
 * Text fields arrive from untrusted sources (ID3 frames, CDC input) and may
 * be full-width with no NUL terminator. The struct copy below would then
 * store an unterminated string, so every reader (strcmp, printf, the UI)
 * over-reads. Force-terminate all three fields after each copy.
 */
static void library_copy_metadata(track_metadata_t *dst, const track_metadata_t *src) {
    *dst = *src;
    dst->title[LIBRARY_TEXT_BYTES - 1U] = '\0';
    dst->artist[LIBRARY_TEXT_BYTES - 1U] = '\0';
    dst->album[LIBRARY_TEXT_BYTES - 1U] = '\0';
}

bool library_manager_upsert(library_manager_t *library, track_metadata_t *metadata) {
    if (library == NULL || metadata == NULL) {
        return false;
    }

    if (metadata->id != 0U) {
        for (size_t i = 0; i < library->count; ++i) {
            if (library->tracks[i].id == metadata->id) {
                library_copy_metadata(&library->tracks[i], metadata);
                ++library->generation;
                return true;
            }
        }
    }

    if (library->count >= LIBRARY_MAX_TRACKS) {
        return false;
    }

    metadata->id = library->next_id++;
    library_copy_metadata(&library->tracks[library->count++], metadata);
    ++library->generation;
    return true;
}

const track_metadata_t *library_manager_get(const library_manager_t *library, track_id_t id) {
    if (library == NULL || id == 0U) {
        return NULL;
    }
    for (size_t i = 0; i < library->count; ++i) {
        if (library->tracks[i].id == id) {
            return &library->tracks[i];
        }
    }
    return NULL;
}

bool library_manager_remove(library_manager_t *library, track_id_t id) {
    if (library == NULL || id == 0U) {
        return false;
    }
    for (size_t i = 0; i < library->count; ++i) {
        if (library->tracks[i].id == id) {
            --library->count;
            if (i != library->count) {
                library->tracks[i] = library->tracks[library->count];
            }
            memset(&library->tracks[library->count], 0, sizeof(library->tracks[0]));
            ++library->generation;
            return true;
        }
    }
    return false;
}

size_t library_manager_count(const library_manager_t *library) {
    return library == NULL ? 0U : library->count;
}
