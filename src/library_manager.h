/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_LIBRARY_MANAGER_H
#define AP510_LIBRARY_MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LIBRARY_MAX_TRACKS 128U
#define LIBRARY_TEXT_BYTES 48U

typedef uint32_t track_id_t;

typedef struct {
    track_id_t id;
    uint32_t duration_ms;
    uint32_t sample_rate_hz;
    uint32_t content_hash;
    char title[LIBRARY_TEXT_BYTES];
    char artist[LIBRARY_TEXT_BYTES];
    char album[LIBRARY_TEXT_BYTES];
} track_metadata_t;

typedef struct {
    track_metadata_t tracks[LIBRARY_MAX_TRACKS];
    size_t count;
    track_id_t next_id;
    uint32_t generation;
} library_manager_t;

void library_manager_init(library_manager_t *library);
bool library_manager_upsert(library_manager_t *library, track_metadata_t *metadata);
const track_metadata_t *library_manager_get(const library_manager_t *library, track_id_t id);
bool library_manager_remove(library_manager_t *library, track_id_t id);
size_t library_manager_count(const library_manager_t *library);

#endif
