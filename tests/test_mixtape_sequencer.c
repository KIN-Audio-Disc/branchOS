/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host tests for the mixtape sequencer (HEAVEN.md §6).
 *
 * Builds a mixtape through the store's fake backend, binds fake audio ops,
 * and drives a full playback: entries play in order, side boundaries halt,
 * next_side resumes, and the mixtape finishes at the last entry.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mixtape_sequencer.h"
#include "mixtape_store.h"

/* ---- store fake backend (same pattern as test_mixtape_store.c) ---- */

#define FAKE_FILES 16
#define FAKE_MAX_BYTES (64U * 1024U)

typedef struct {
    char path[64];
    uint8_t bytes[FAKE_MAX_BYTES];
    uint32_t length;
    bool in_use;
    uint32_t cursor;
} fake_file_t;

static fake_file_t s_files[FAKE_FILES];
static fake_file_t *s_current;
static bool s_fail_rename;

static fake_file_t *fake_find(const char *path) {
    for (uint32_t i = 0U; i < FAKE_FILES; i++) {
        if (s_files[i].in_use && strcmp(s_files[i].path, path) == 0) {
            return &s_files[i];
        }
    }
    return NULL;
}

static fake_file_t *fake_alloc(const char *path) {
    fake_file_t *file = fake_find(path);
    if (file != NULL) {
        return file;
    }
    for (uint32_t i = 0U; i < FAKE_FILES; i++) {
        if (!s_files[i].in_use) {
            s_files[i].in_use = true;
            snprintf(s_files[i].path, sizeof(s_files[i].path), "%s", path);
            s_files[i].length = 0U;
            s_files[i].cursor = 0U;
            return &s_files[i];
        }
    }
    return NULL;
}

static bool fake_open(const char *path, uint8_t mode) {
    if (mode == 1U) {
        s_current = fake_alloc(path);
        if (s_current == NULL) {
            return false;
        }
        s_current->length = 0U;
        s_current->cursor = 0U;
        return true;
    }
    s_current = fake_find(path);
    return s_current != NULL;
}

static bool fake_read(void *dst, uint32_t size) {
    if (s_current == NULL || s_current->cursor + size > s_current->length) {
        return false;
    }
    memcpy(dst, s_current->bytes + s_current->cursor, size);
    s_current->cursor += size;
    return true;
}

static bool fake_write(const void *src, uint32_t size) {
    if (s_current == NULL || s_current->cursor + size > FAKE_MAX_BYTES) {
        return false;
    }
    memcpy(s_current->bytes + s_current->cursor, src, size);
    s_current->cursor += size;
    if (s_current->cursor > s_current->length) {
        s_current->length = s_current->cursor;
    }
    return true;
}

static bool fake_seek(uint32_t offset) {
    if (s_current == NULL || offset > FAKE_MAX_BYTES) {
        return false;
    }
    s_current->cursor = offset;
    return true;
}

static bool fake_rename(const char *from, const char *to) {
    if (s_fail_rename) {
        return false;
    }
    fake_file_t *src = fake_find(from);
    if (src == NULL) {
        return false;
    }
    fake_file_t *dst = fake_alloc(to);
    if (dst == NULL) {
        return false;
    }
    memcpy(dst->bytes, src->bytes, src->length);
    dst->length = src->length;
    src->in_use = false;
    return true;
}

static bool fake_close(void) {
    s_current = NULL;
    return true;
}

static bool fake_remove(const char *path) {
    fake_file_t *file = fake_find(path);
    if (file == NULL) {
        return false;
    }
    file->in_use = false;
    return true;
}

static const mixtape_io_t s_io = {
    .open = fake_open,
    .read = fake_read,
    .write = fake_write,
    .seek = fake_seek,
    .rename = fake_rename,
    .close = fake_close,
    .remove = fake_remove,
};

static void fake_reset(void) {
    memset(s_files, 0, sizeof(s_files));
    s_current = NULL;
    s_fail_rename = false;
}

/* Track 1001..1004 have known 30 s durations (30000 ms each). */
static uint32_t track_duration(uint32_t track_id) {
    (void)track_id;
    return 30000U; /* every track is 30 s */
}

static const char *track_path(uint32_t track_id) {
    static char buf[16];
    snprintf(buf, sizeof(buf), "/MUSIC/t%u.mp3", (unsigned)track_id);
    return buf;
}

/* ---- fake audio ops ---- */

static int s_load_count;
static int s_stop_count;
static bool s_playing;

static bool audio_load(const char *path) {
    (void)path;
    s_load_count++;
    s_playing = true;
    return true;
}

static bool audio_seek(uint32_t position_ms) {
    (void)position_ms;
    return true;
}

static bool audio_play(void) {
    s_playing = true;
    return true;
}

static void audio_stop(void) {
    s_stop_count++;
    s_playing = false;
}

static bool audio_playing(void) {
    return s_playing;
}

static bool audio_silence(int16_t *samples, uint32_t frames) {
    (void)samples;
    (void)frames;
    return true;
}

static uint32_t audio_decode_pair(int16_t *a, int16_t *b, uint32_t frames) {
    (void)a;
    (void)b;
    return frames;
}

static const transition_audio_ops_t s_audio_ops = {
    .load = audio_load,
    .seek = audio_seek,
    .play = audio_play,
    .stop = audio_stop,
    .playing = audio_playing,
    .write_silence = audio_silence,
    .decode_pair = audio_decode_pair,
    .on_fade = NULL,
};

static void audio_reset(void) {
    s_load_count = 0;
    s_stop_count = 0;
    s_playing = false;
}

/* Build a 4-track mixtape, 60 s side (2 tracks per side). */
static uint32_t build_mixtape(void) {
    uint32_t id;
    assert(mixtape_create("Sides", 60000U, &id) == AP510_MIXTAPE_OK);
    for (uint32_t i = 0U; i < 4U; i++) {
        assert(mixtape_entry_add(id, 1001U + i, 0U, 0U, 0U, NULL) == AP510_MIXTAPE_OK);
    }
    return id;
}

static void test_full_playback_halts_at_side(void) {
    fake_reset();
    audio_reset();
    mixtape_store_init(&s_io, track_duration);
    const uint32_t id = build_mixtape();

    mixtape_seq_config_t config;
    memset(&config, 0, sizeof(config));
    config.audio_ops = &s_audio_ops;
    config.path_fn = track_path;
    config.config.mode = TRANSITION_MODE_SEAMLESS;
    mixtape_sequencer_init(&config);

    assert(mixtape_sequencer_start(id) == 0);
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_PLAYING);
    assert(s_load_count == 1); /* first entry loaded */

    /* Entry 1 EOF -> pump advances to entry 2 (still on side 1). The pump
     * call that observes EOF performs the advance and returns true (audio
     * continues); the halt booleans below only fire at side/end boundaries. */
    s_playing = false;
    assert(mixtape_sequencer_pump(256U));
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_PLAYING);
    assert(s_load_count == 2);
    mixtape_seq_info_t info;
    assert(mixtape_sequencer_info(&info));
    assert(info.current_entry == 1U);

    /* Entry 2 EOF -> entry 3 would start a NEW side (60 s / 30 s each):
     * the pump halts at the side boundary and returns false. */
    s_playing = false;
    assert(!mixtape_sequencer_pump(256U));
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_SIDE_END);
    assert(s_load_count == 2); /* no new load at the boundary */

    /* Start side 2. */
    mixtape_sequencer_next_side();
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_PLAYING);
    assert(s_load_count == 3);
    assert(mixtape_sequencer_info(&info));
    assert(info.current_side == 1U);
    assert(info.current_entry == 2U);

    /* Entry 3 EOF -> entry 4 (same side): pump advances, returns true. */
    s_playing = false;
    assert(mixtape_sequencer_pump(256U));
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_PLAYING);
    assert(s_load_count == 4);

    /* Entry 4 EOF -> mixtape finished: pump halts and returns false. */
    s_playing = false;
    assert(!mixtape_sequencer_pump(256U));
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_FINISHED);
    assert(s_stop_count >= 1);
}

static void test_stop_resets(void) {
    fake_reset();
    audio_reset();
    mixtape_store_init(&s_io, track_duration);
    const uint32_t id = build_mixtape();

    mixtape_seq_config_t config;
    memset(&config, 0, sizeof(config));
    config.audio_ops = &s_audio_ops;
    config.path_fn = track_path;
    config.config.mode = TRANSITION_MODE_SEAMLESS;
    mixtape_sequencer_init(&config);

    assert(mixtape_sequencer_start(id) == 0);
    mixtape_sequencer_stop();
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_IDLE);
    assert(!mixtape_sequencer_pump(256U));
    mixtape_seq_info_t info;
    assert(!mixtape_sequencer_info(&info)); /* no mixtape loaded */
}

static void test_missing_path_is_error(void) {
    fake_reset();
    audio_reset();
    mixtape_store_init(&s_io, track_duration);
    const uint32_t id = build_mixtape();

    /* No path resolver: entries resolve to NULL -> error at start. */
    mixtape_seq_config_t config;
    memset(&config, 0, sizeof(config));
    config.audio_ops = &s_audio_ops;
    config.config.mode = TRANSITION_MODE_SEAMLESS;
    mixtape_sequencer_init(&config);

    assert(mixtape_sequencer_start(id) != 0);
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_ERROR);
}

static void test_empty_mixtape_finishes(void) {
    fake_reset();
    audio_reset();
    mixtape_store_init(&s_io, track_duration);
    uint32_t id;
    assert(mixtape_create("Empty", 60000U, &id) == AP510_MIXTAPE_OK);

    mixtape_seq_config_t config;
    memset(&config, 0, sizeof(config));
    config.audio_ops = &s_audio_ops;
    config.path_fn = track_path;
    config.config.mode = TRANSITION_MODE_SEAMLESS;
    mixtape_sequencer_init(&config);

    assert(mixtape_sequencer_start(id) == 0);
    assert(mixtape_sequencer_state() == MIXTAPE_SEQ_FINISHED);
}

int main(void) {
    test_full_playback_halts_at_side();
    test_stop_resets();
    test_missing_path_is_error();
    test_empty_mixtape_finishes();
    printf("=== mixtape_sequencer PASS ===\n");
    return 0;
}
