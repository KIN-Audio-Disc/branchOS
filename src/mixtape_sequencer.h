/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN mixtape sequencer — plays a mixtape from the store.
 *
 * Sits between player_state and the transition engine (HEAVEN.md §6.2):
 *
 *   player_state (BROWSE/LOADING/PLAYING/BACK)
 *        │
 *        ▼
 *   mixtape_sequencer  ←→  mixtape_store (entries) + transition_engine
 *        │
 *        ▼
 *   audio_player (via the transition engine's audio-ops vtable)
 *
 * The sequencer reads a mixtape's entries from the store, turns each entry
 * into a transition_entry_t (path from the catalog, start/end from the
 * trim), and feeds them to the transition engine in order. It tracks the
 * mixtape-relative position (side + entry), reports side boundaries and
 * end-of-mixtape, and drives the transition engine's pump at the audio rate.
 *
 * Pure logic, no I/O beyond the store's in-RAM arrays; host-testable with a
 * fake audio-ops vtable. No malloc, freestanding C11.
 */
#ifndef AP510_MIXTAPE_SEQUENCER_H
#define AP510_MIXTAPE_SEQUENCER_H

#include <stdbool.h>
#include <stdint.h>

#include "transition_engine.h"

typedef enum {
    MIXTAPE_SEQ_IDLE,       /* no mixtape loaded */
    MIXTAPE_SEQ_PLAYING,    /* inside a side, producing audio */
    MIXTAPE_SEQ_SIDE_END,   /* halted at a side boundary; next side ready */
    MIXTAPE_SEQ_FINISHED,   /* mixtape complete; stop */
    MIXTAPE_SEQ_ERROR,      /* store / vtable failure */
} mixtape_seq_state_t;

/*
 * Path resolver: the sequencer needs the catalog path for each entry's
 * track_id. On device this is kin_catalog_id_for_path's inverse (a lookup
 * through track_list); the host test provides a fake. May be NULL when the
 * mixtape contains no real tracks (e.g. a recording-only test).
 */
typedef const char *(*mixtape_seq_path_fn)(uint32_t track_id);

typedef struct {
    uint32_t mixtape_id;
    uint32_t entry_count;   /* total entries in the mixtape */
    uint32_t current_side;  /* 0-based side index */
    uint32_t side_count;
    uint32_t current_entry; /* 0-based entry index within the mixtape */
} mixtape_seq_info_t;

typedef struct {
    /* Set by mixtape_sequencer_init; the transition engine drives these. */
    const transition_audio_ops_t *audio_ops;
    transition_config_t config;
    mixtape_seq_path_fn path_fn;
} mixtape_seq_config_t;

/*
 * Initialize the sequencer. `config` may be NULL for defaults (gap 1500 ms,
 * equal-power crossfade). Binds the audio ops used by the transition engine.
 */
void mixtape_sequencer_init(const mixtape_seq_config_t *config);

/*
 * Start playing mixtape `mixtape_id` from its first side.
 * Returns AP510_MIXTAPE_OK on success; the store's status otherwise.
 */
int mixtape_sequencer_start(uint32_t mixtape_id);

/* Start the next side after MIXTAPE_SEQ_SIDE_END. */
void mixtape_sequencer_next_side(void);

/*
 * Pump the sequencer at the audio buffer rate. Call once per audio tick.
 * Returns true while audio is being produced (playing, gap, or crossfade);
 * false when halted (side end / finished / error — check state()).
 */
bool mixtape_sequencer_pump(uint32_t frames);

/* Current sequencer state. */
mixtape_seq_state_t mixtape_sequencer_state(void);

/* Progress info for the UI / mirror. Returns true when a mixtape is loaded. */
bool mixtape_sequencer_info(mixtape_seq_info_t *info);

/* Stop playback and return to IDLE. */
void mixtape_sequencer_stop(void);

/* The underlying transition engine (for introspection / tests). */
const transition_engine_t *mixtape_sequencer_engine(void);

#endif
