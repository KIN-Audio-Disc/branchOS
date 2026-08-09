/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN shared track list.
 *
 * The in-RAM snapshot of the on-disk catalog that the UI draws from. The
 * catalog (src/kin_catalog.c) lives on the card as 320-byte records; the UI
 * must not seek a FatFs file 30 times a second, so the library task rebuilds
 * this fixed-size table at boot and after every medium rescan, and the display
 * task reads it per frame.
 *
 * Concurrency: single-writer / single-reader, no locks.
 *
 *   writer  library_task (or the caller of track_list_build_from_catalog)
 *   reader  display_task
 *
 * `generation` is a seqlock counter, not just a version. The writer bumps it
 * to ODD before touching any entry, writes the table, then bumps it to EVEN.
 * A reader that observes an odd generation, or a generation that changed
 * between its first and last read, knows the table was mid-rebuild and retries
 * next frame instead of drawing torn entries. See coverflow_ui.c.
 *
 * No malloc; all state is the single extern struct. Freestanding C11,
 * host-testable.
 */
#ifndef AP510_TRACK_LIST_H
#define AP510_TRACK_LIST_H

#include <stdbool.h>
#include <stdint.h>

#include "kin_catalog_format.h"

#define TRACK_LIST_MAX 64U

/* One track, copied out of the catalog record the UI actually needs. */
typedef struct {
    uint32_t catalog_index; /* index into catalog.bin */
    uint32_t duration_ms;
    uint32_t art_offset;  /* offset into the MP3 file */
    uint32_t art_length;  /* bytes of art inside the MP3 */
    uint8_t art_format;   /* id3_art_format_t */
    uint16_t resource_id; /* KDP resource id for cover art (0 = not loaded) */
    char title[ID3_TEXT_BYTES];
    char artist[ID3_TEXT_BYTES];
    char album[ID3_TEXT_BYTES];
    char path[KIN_CATALOG_PATH_BYTES];
} track_entry_t;

typedef struct {
    track_entry_t tracks[TRACK_LIST_MAX];
    uint32_t count;
    /* Seqlock: odd while the writer is mid-rebuild, even when clean. */
    volatile uint32_t generation;
} track_list_t;

extern track_list_t g_track_list;

/* Zero the table and reset the generation counter. Call once at boot. */
void track_list_init(void);

/*
 * Rebuild the table from the on-disk catalog. Runs on the library task only;
 * every entry is overwritten. Returns true when at least one track was
 * written, false for an empty catalog or no storage. On return `generation`
 * is even (clean) and `count` is consistent with the entries.
 */
bool track_list_build_from_catalog(void);

/* Entry at `index`, or NULL when out of range. Reader side. */
const track_entry_t *track_list_get(uint32_t index);

/* Number of tracks currently published. Reader side. */
uint32_t track_list_count(void);

/* Current generation. Reader side; see the seqlock note in the header. */
uint32_t track_list_generation(void);

#endif
