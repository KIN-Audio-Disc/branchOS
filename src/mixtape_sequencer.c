/* SPDX-License-Identifier: BSD-3-Clause */
#include "mixtape_sequencer.h"

#include <string.h>

#include "mixtape_store.h"

/* Singleton state: the device plays one mixtape at a time. */
static struct {
    mixtape_seq_state_t state;
    transition_engine_t engine;
    mixtape_seq_path_fn path_fn;
    uint32_t mixtape_id;
    uint32_t entry_count;
    uint32_t current_side;
    uint32_t side_count;
    uint32_t current_entry; /* index into the mixtape's entry list */
    uint32_t side_duration_ms;
} s_seq;

void mixtape_sequencer_init(const mixtape_seq_config_t *config) {
    memset(&s_seq, 0, sizeof(s_seq));
    s_seq.state = MIXTAPE_SEQ_IDLE;
    s_seq.path_fn = (config != NULL) ? config->path_fn : NULL;
    transition_engine_init(&s_seq.engine,
                           (config != NULL) ? config->audio_ops : NULL,
                           (config != NULL) ? &config->config : NULL);
}

/*
 * Build the transition entry for mixtape entry `index` (0-based within the
 * mixtape). Resolves the track path via path_fn; carries the trim bounds.
 */
static void build_entry(uint32_t index, transition_entry_t *out) {
    const mixtape_entry_t *entry = mixtape_entry_get(s_seq.mixtape_id, index);
    memset(out, 0, sizeof(*out));
    if (entry == NULL) {
        return;
    }
    out->path = (s_seq.path_fn != NULL) ? s_seq.path_fn(entry->track_id) : NULL;
    out->start_ms = entry->start_ms;
    out->end_ms = entry->end_ms;
}

/*
 * Side-boundary check per HEAVEN.md §3: the last entry of a side is never
 * split. `index` is the entry about to start; returns true when it would
 * begin a new side given the running total of all earlier entries.
 */
static bool entry_starts_new_side(uint32_t index) {
    if (s_seq.side_duration_ms == 0U || index == 0U) {
        return false;
    }
    uint64_t total = 0U;
    for (uint32_t i = 0U; i < index; i++) {
        total += mixtape_entry_duration_ms(s_seq.mixtape_id, i);
    }
    if (total == 0U) {
        return false;
    }
    /* Count sides covered by the running total; the current side's used time
     * is total % side_duration, and a new side starts when adding this entry
     * would cross a boundary. We reproduce the store's rounding: a side that
     * is exactly full (total % side == 0) means the previous entry ended it,
     * so this entry starts a fresh side. */
    const uint64_t used = total % s_seq.side_duration_ms;
    if (used == 0U) {
        return true; /* previous entry filled a side exactly */
    }
    const uint32_t dur = mixtape_entry_duration_ms(s_seq.mixtape_id, index);
    return used + dur > s_seq.side_duration_ms;
}

int mixtape_sequencer_start(uint32_t mixtape_id) {
    const mixtape_header_t *header = mixtape_get(mixtape_id);
    if (header == NULL) {
        s_seq.state = MIXTAPE_SEQ_ERROR;
        return -1;
    }
    if (header->entry_count == 0U) {
        s_seq.state = MIXTAPE_SEQ_FINISHED;
        return 0;
    }

    s_seq.mixtape_id = mixtape_id;
    s_seq.entry_count = header->entry_count;
    s_seq.side_count = header->side_count;
    s_seq.side_duration_ms = header->side_duration_ms;
    s_seq.current_side = 0U;
    s_seq.current_entry = 0U;

    transition_entry_t first;
    build_entry(0U, &first);
    if (first.path == NULL) {
        s_seq.state = MIXTAPE_SEQ_ERROR;
        return -1;
    }
    transition_engine_start_side(&s_seq.engine, &first, s_seq.side_duration_ms);
    s_seq.state = (transition_engine_state(&s_seq.engine) == TRANSITION_STATE_PLAYING)
                      ? MIXTAPE_SEQ_PLAYING
                      : MIXTAPE_SEQ_ERROR;
    return (s_seq.state == MIXTAPE_SEQ_PLAYING) ? 0 : -1;
}

void mixtape_sequencer_next_side(void) {
    if (s_seq.state != MIXTAPE_SEQ_SIDE_END) {
        return;
    }
    s_seq.current_side++;
    /* current_entry is the last entry of the finished side; the next entry
     * starts the new side (guarded by the same boundary check the store
     * used, so current_entry + 1 is exactly the first entry of the side). */
    const uint32_t next = s_seq.current_entry + 1U;
    if (next >= s_seq.entry_count) {
        s_seq.state = MIXTAPE_SEQ_FINISHED;
        return;
    }
    transition_entry_t entry;
    build_entry(next, &entry);
    if (entry.path == NULL) {
        s_seq.state = MIXTAPE_SEQ_ERROR;
        return;
    }
    transition_engine_start_side(&s_seq.engine, &entry, s_seq.side_duration_ms);
    s_seq.current_entry = next;
    s_seq.state = MIXTAPE_SEQ_PLAYING;
}

bool mixtape_sequencer_pump(uint32_t frames) {
    switch (s_seq.state) {
    case MIXTAPE_SEQ_PLAYING:
        break;
    case MIXTAPE_SEQ_IDLE:
    case MIXTAPE_SEQ_SIDE_END:
    case MIXTAPE_SEQ_FINISHED:
    case MIXTAPE_SEQ_ERROR:
    default:
        return false;
    }

    /* Delegate to the transition engine; it returns false at EOF of the
     * current entry. */
    if (transition_engine_pump(&s_seq.engine, frames)) {
        return true;
    }

    const transition_stop_reason_t reason =
        transition_engine_stopped_reason(&s_seq.engine);
    if (reason == TRANSITION_STOP_ERROR) {
        s_seq.state = MIXTAPE_SEQ_ERROR;
        return false;
    }

    /* The current entry reached EOF. Decide what is next. */
    const uint32_t next = s_seq.current_entry + 1U;
    if (next >= s_seq.entry_count) {
        /* Mixtape finished: stop. */
        s_seq.state = MIXTAPE_SEQ_FINISHED;
        return false;
    }
    if (entry_starts_new_side(next)) {
        /* Side boundary: halt here; the user starts the next side. */
        s_seq.state = MIXTAPE_SEQ_SIDE_END;
        return false;
    }

    transition_entry_t entry;
    build_entry(next, &entry);
    if (entry.path == NULL) {
        s_seq.state = MIXTAPE_SEQ_ERROR;
        return false;
    }
    transition_engine_advance(&s_seq.engine, &entry, s_seq.side_duration_ms);
    s_seq.current_entry = next;
    /* After advance the engine is playing, in a gap, or crossfading — all
     * still producing audio. */
    return transition_engine_state(&s_seq.engine) != TRANSITION_STATE_IDLE;
}

mixtape_seq_state_t mixtape_sequencer_state(void) {
    return s_seq.state;
}

bool mixtape_sequencer_info(mixtape_seq_info_t *info) {
    if (info == NULL || s_seq.mixtape_id == 0U) {
        return false;
    }
    info->mixtape_id = s_seq.mixtape_id;
    info->entry_count = s_seq.entry_count;
    info->current_side = s_seq.current_side;
    info->side_count = s_seq.side_count;
    info->current_entry = s_seq.current_entry;
    return true;
}

void mixtape_sequencer_stop(void) {
    if (s_seq.engine.ops != NULL && s_seq.engine.ops->stop != NULL) {
        s_seq.engine.ops->stop();
    }
    s_seq.state = MIXTAPE_SEQ_IDLE;
    s_seq.mixtape_id = 0U;
    transition_engine_init(&s_seq.engine, s_seq.engine.ops, &s_seq.engine.config);
}

const transition_engine_t *mixtape_sequencer_engine(void) {
    return &s_seq.engine;
}
