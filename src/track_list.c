/* SPDX-License-Identifier: BSD-3-Clause */
#include "track_list.h"

#include <string.h>

#include "kin_catalog.h"

/*
 * The one shared instance. Written only by track_list_build_from_catalog()
 * (library task), read by the display task. See the seqlock note in the
 * header: the writer bumps `generation` to odd, writes every entry, sets
 * `count`, then bumps back to even.
 */
track_list_t g_track_list;

void track_list_init(void) {
    memset(&g_track_list, 0, sizeof(g_track_list));
}

uint32_t track_list_count(void) {
    return g_track_list.count;
}

uint32_t track_list_generation(void) {
    return g_track_list.generation;
}

const track_entry_t *track_list_get(uint32_t index) {
    if (index >= g_track_list.count) {
        return NULL;
    }
    return &g_track_list.tracks[index];
}

bool track_list_build_from_catalog(void) {
    const uint32_t total = kin_catalog_count();
    const uint32_t limit = (total > TRACK_LIST_MAX) ? TRACK_LIST_MAX : total;
    uint32_t written = 0;

    /* Odd: readers in flight must not trust the table until it is even. */
    g_track_list.generation++;
    g_track_list.count = 0;

    for (uint32_t i = 0; i < limit; ++i) {
        kin_catalog_record_t rec;
        track_entry_t *entry;

        if (!kin_catalog_get(i, &rec)) {
            /* A missing/corrupt record is skipped, not fatal: the rest of the
             * library still plays. */
            continue;
        }

        entry = &g_track_list.tracks[written];
        memset(entry, 0, sizeof(*entry));
        entry->catalog_index = i;
        entry->duration_ms = rec.duration_ms;
        entry->art_offset = rec.art_offset;
        entry->art_length = rec.art_length;
        entry->art_format = rec.art_format;
        entry->resource_id = 0; /* reserved for future library-task preloading */
        memcpy(entry->title, rec.title, ID3_TEXT_BYTES);
        entry->title[ID3_TEXT_BYTES - 1U] = '\0';
        memcpy(entry->artist, rec.artist, ID3_TEXT_BYTES);
        entry->artist[ID3_TEXT_BYTES - 1U] = '\0';
        memcpy(entry->album, rec.album, ID3_TEXT_BYTES);
        entry->album[ID3_TEXT_BYTES - 1U] = '\0';
        memcpy(entry->path, rec.path, KIN_CATALOG_PATH_BYTES);
        entry->path[KIN_CATALOG_PATH_BYTES - 1U] = '\0';
        ++written;
    }

    g_track_list.count = written;
    /* Even: the table is now consistent for any reader that sees this value. */
    g_track_list.generation++;
    return written > 0U;
}
