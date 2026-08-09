/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN mixtape store — public types and API.
 *
 * A mixtape is a fixed-order sequence of entries (tracks or trims) with a
 * name, an optional handwritten note, and a selectable side length. The
 * storage layer is split exactly like the catalog: mixtape_format holds the
 * on-disk byte layout with no I/O (host-testable), mixtape_store holds the
 * RAM-backed state plus the persistence path over a tiny I/O vtable.
 *
 * No malloc: the whole store is one file-static region bounded at compile
 * time (AP510_MIXTAPE_MAX mixtapes x AP510_MIXTAPE_MAX_ENTRIES entries and a
 * fixed note blob). Deterministic, freestanding C11, host-testable.
 */
#ifndef AP510_MIXTAPE_H
#define AP510_MIXTAPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AP510_MIXTAPE_MAX 32U
#define AP510_MIXTAPE_MAX_ENTRIES 256U
#define AP510_MIXTAPE_NOTE_MAX 256U
#define AP510_MIXTAPE_NAME_BYTES 64U

/* Transition mode for the engine, stored in header.flags bits 2-3. */
#define AP510_MIXTAPE_TRANSITION_GAP 0U
#define AP510_MIXTAPE_TRANSITION_SEAMLESS 1U
#define AP510_MIXTAPE_TRANSITION_CROSSFADE 2U

#define AP510_MIXTAPE_FLAG_HAS_COVER 0x0001U
#define AP510_MIXTAPE_FLAG_HAS_NOTE 0x0002U

typedef struct {
    uint32_t track_id; /* fnv1a(path), references the catalog record */
    uint32_t start_ms; /* 0 = beginning of track */
    uint32_t end_ms;   /* 0 = end of track (full song) */
    uint32_t flags;    /* bit 0: is_recording (mic-captured) */
} mixtape_entry_t;

typedef struct {
    uint32_t id;
    uint32_t entry_count;
    uint32_t entry_offset;     /* index into the store's entries region */
    uint32_t total_duration_ms;
    uint32_t side_duration_ms; /* 15/30/45/60/90 min presets */
    uint32_t side_count;
    uint32_t note_offset;
    uint16_t note_length;
    uint16_t flags; /* AP510_MIXTAPE_FLAG_*, transition mode in bits 2-3 */
    char name[AP510_MIXTAPE_NAME_BYTES];
    uint8_t pad[32];
} mixtape_header_t;

typedef enum {
    AP510_MIXTAPE_OK = 0,
    AP510_MIXTAPE_ERR_FORMAT,     /* bad magic / record_bytes / padding */
    AP510_MIXTAPE_ERR_FULL,       /* no free mixtape or entry slot */
    AP510_MIXTAPE_ERR_NOT_FOUND,  /* id or index out of range */
    AP510_MIXTAPE_ERR_IO,         /* backend read/write/rename failed */
    AP510_MIXTAPE_ERR_ARG,        /* NULL argument or invalid value */
} ap510_mixtape_status_t;

/*
 * Minimal filesystem backend so the store is host-testable without FatFs.
 * Modes: 0 = read, 1 = write (truncate). Rename must be atomic.
 */
typedef struct {
    bool (*open)(const char *path, uint8_t mode);
    bool (*read)(void *dst, uint32_t size);
    bool (*write)(const void *src, uint32_t size);
    bool (*seek)(uint32_t offset);
    bool (*rename)(const char *from, const char *to);
    bool (*close)(void);
    bool (*remove)(const char *path);
} mixtape_io_t;

/* Resolves a track's full duration (used when end_ms == 0). NULL = unknown. */
typedef uint32_t (*mixtape_duration_fn)(uint32_t track_id);

void mixtape_store_init(const mixtape_io_t *io, mixtape_duration_fn duration);

/* Load from disk (validates). Returns false on any I/O or format error. */
bool mixtape_store_load(void);

/* Persist: stage then atomic rename each store file, bumping generation. */
ap510_mixtape_status_t mixtape_store_commit(void);

/* Create a mixtape; returns its id via *id_out (0 is never a valid id). */
ap510_mixtape_status_t mixtape_create(const char *name, uint32_t side_duration_ms,
                                      uint32_t *id_out);
ap510_mixtape_status_t mixtape_delete(uint32_t id);
ap510_mixtape_status_t mixtape_rename(uint32_t id, const char *name);
ap510_mixtape_status_t mixtape_set_side_duration(uint32_t id, uint32_t side_duration_ms);
ap510_mixtape_status_t mixtape_set_transition(uint32_t id, uint8_t mode);

ap510_mixtape_status_t mixtape_set_note(uint32_t id, const char *text, uint16_t len);
ap510_mixtape_status_t mixtape_get_note(uint32_t id, char *buf, uint16_t cap,
                                        uint16_t *len_out);

/* Append an entry; returns its index via *index_out. */
ap510_mixtape_status_t mixtape_entry_add(uint32_t id, uint32_t track_id,
                                         uint32_t start_ms, uint32_t end_ms,
                                         uint32_t flags, uint32_t *index_out);
ap510_mixtape_status_t mixtape_entry_remove(uint32_t id, uint32_t index);
ap510_mixtape_status_t mixtape_entry_move(uint32_t id, uint32_t from, uint32_t to);
ap510_mixtape_status_t mixtape_entry_trim(uint32_t id, uint32_t index,
                                          uint32_t start_ms, uint32_t end_ms);

/* Read-only access for the UI / sequencer. */
const mixtape_header_t *mixtape_get(uint32_t id);
const mixtape_entry_t *mixtape_entry_get(uint32_t id, uint32_t index);
uint32_t mixtape_count(void);
uint32_t mixtape_next_id(void);

/*
 * Id of the header at table index `index` (0-based, in creation order).
 * Needed to enumerate mixtapes (mixtape_get is keyed by id). Returns 0 when
 * out of range (0 is never a valid id).
 */
uint32_t mixtape_id_at(uint32_t index);

/* Recompute total_duration_ms + side_count for one mixtape from its entries. */
void mixtape_recompute_durations(uint32_t id);

/*
 * Effective duration of one entry: end_ms - start_ms when end_ms != 0, else
 * (resolved full track duration) - start_ms. Uses the store's duration
 * resolver; 0 when unknown. Needed by the sequencer for side boundaries.
 */
uint32_t mixtape_entry_duration_ms(uint32_t id, uint32_t index);

#endif
