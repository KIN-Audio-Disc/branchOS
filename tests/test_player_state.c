/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Player state machine tests.
 *
 * The machine is pure: input in, state transitions + audio-ops calls out.
 * These tests drive it with a fake audio surface and a fake catalog and check
 * the transitions: click-to-play, load failure, long-press-to-back, EOF
 * auto-advance, and pause/resume.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kin_catalog_fake.h"
#include "player_state.h"
#include "track_list.h"

static char s_loaded_path[100];
static int32_t s_fake_state; /* PLAYER_AUDIO_* */
static int s_load_ok;
static uint32_t s_load_calls;
static uint32_t s_play_calls;
static uint32_t s_stop_calls;
static uint32_t s_pause_calls;
static uint32_t s_resume_calls;

static bool fake_load(const char *path) {
    s_load_calls++;
    snprintf(s_loaded_path, sizeof(s_loaded_path), "%s", path != NULL ? path : "");
    return s_load_ok != 0;
}

static bool fake_play(void) {
    s_play_calls++;
    s_fake_state = PLAYER_AUDIO_PLAYING;
    return true;
}

static void fake_stop(void) {
    s_stop_calls++;
    s_fake_state = PLAYER_AUDIO_STOPPED;
}

static void fake_pause(void) {
    s_pause_calls++;
    s_fake_state = PLAYER_AUDIO_PAUSED;
}

static void fake_resume(void) {
    s_resume_calls++;
    s_fake_state = PLAYER_AUDIO_PLAYING;
}

static uint32_t fake_position(void) {
    return 0U;
}

static int32_t fake_state(void) {
    return s_fake_state;
}

static const player_audio_ops_t s_ops = {
    .load = fake_load,
    .play = fake_play,
    .stop = fake_stop,
    .pause = fake_pause,
    .resume = fake_resume,
    .position_ms = fake_position,
    .state = fake_state,
};

static void make_record(kin_catalog_record_t *rec, uint32_t id, const char *title,
                        const char *path) {
    memset(rec, 0, sizeof(*rec));
    rec->id = id;
    rec->duration_ms = 120000U;
    rec->art_format = (uint8_t)ID3_ART_JPEG;
    snprintf(rec->title, sizeof(rec->title), "%s", title);
    snprintf(rec->path, sizeof(rec->path), "%s", path);
    snprintf(rec->artist, sizeof(rec->artist), "Artist %u", (unsigned int)id);
    snprintf(rec->album, sizeof(rec->album), "Album %u", (unsigned int)id);
}

static void seed_three_tracks(void) {
    kin_catalog_record_t records[3];
    uint32_t i;

    for (i = 0; i < 3U; ++i) {
        char path[32];
        char title[32];
        snprintf(path, sizeof(path), "/MUSIC/track%u.mp3", (unsigned int)i);
        snprintf(title, sizeof(title), "Track %u", (unsigned int)i);
        make_record(&records[i], i, title, path);
    }
    test_kin_catalog_fake_set(records, 3U);
    track_list_init();
    assert(track_list_build_from_catalog());

    player_state_init();
    player_state_set_audio_ops(&s_ops);
    s_fake_state = PLAYER_AUDIO_STOPPED;
    s_load_ok = 1;
    s_load_calls = s_play_calls = s_stop_calls = s_pause_calls = s_resume_calls = 0;
    memset(s_loaded_path, 0, sizeof(s_loaded_path));
}

/* One frame with the given input, then a tick. */
static void frame(int32_t delta, bool press_event, bool pressed, uint32_t frame_number) {
    player_state_handle_input(delta, press_event, pressed);
    player_state_tick(frame_number);
}

static void test_browse_scrolls_and_wraps(void) {
    seed_three_tracks();

    assert(g_player.state == PLAYER_STATE_BROWSE);
    assert(g_player.selected_track == 0U);

    frame(1, false, false, 1);
    assert(g_player.selected_track == 1U);

    frame(5, false, false, 2); /* 1 + 5 = 6 -> wraps to 0 */
    assert(g_player.selected_track == 0U);

    frame(-2, false, false, 3); /* 6 - 2 = 4 -> wraps to 1 */
    assert(g_player.selected_track == 1U);
    assert(g_player.browse_offset == 1U);
}

static void test_click_starts_playback_of_selected_track(void) {
    uint32_t frame_number = 10;

    seed_three_tracks();
    frame(1, false, false, frame_number++); /* select track 1 */

    frame(0, true, false, frame_number++); /* click */
    assert(g_player.state == PLAYER_STATE_LOADING);
    assert(g_player.current_track == 1U);

    /* The load+play happen on the first LOADING tick. */
    assert(s_load_calls == 1U);
    assert(s_play_calls == 1U);
    assert(strcmp(s_loaded_path, "/MUSIC/track1.mp3") == 0);

    while (g_player.state == PLAYER_STATE_LOADING) {
        frame(0, false, false, frame_number++);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);
    assert(s_fake_state == PLAYER_AUDIO_PLAYING);
}

static void test_load_failure_returns_to_browse(void) {
    uint32_t frame_number = 10;

    seed_three_tracks();
    s_load_ok = 0;

    frame(0, true, false, frame_number++);
    assert(g_player.state == PLAYER_STATE_BROWSE);
    assert(s_play_calls == 0U); /* never got to play() */
    assert(s_fake_state == PLAYER_AUDIO_STOPPED);
}

static void test_long_press_in_playing_goes_back(void) {
    uint32_t frame_number = 10;
    uint32_t i;

    seed_three_tracks();

    /* Get to PLAYING. */
    frame(0, true, false, frame_number++);
    for (i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, frame_number++);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);
    assert(!g_player.long_press_detected);

    /* Hold for the long-press threshold. */
    for (i = 0; i < PLAYER_LONG_PRESS_FRAMES; ++i) {
        frame(0, false, true, frame_number++);
    }
    assert(g_player.long_press_detected);
    assert(g_player.state == PLAYER_STATE_BACK);
    assert(s_stop_calls == 1U);

    /* Release clears the flag; the BACK transition drains back to browse. */
    frame(0, false, false, frame_number++);
    assert(!g_player.long_press_detected);
    for (i = 0; i < PLAYER_BACK_FRAMES; ++i) {
        frame(0, false, false, frame_number++);
    }
    assert(g_player.state == PLAYER_STATE_BROWSE);
}

static void test_eof_advances_to_next_track(void) {
    uint32_t frame_number = 10;
    uint32_t i;

    seed_three_tracks();

    frame(0, true, false, frame_number++);
    for (i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, frame_number++);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);
    assert(g_player.current_track == 0U);

    /* EOF: the player stops by itself. */
    s_fake_state = PLAYER_AUDIO_STOPPED;
    frame(0, false, false, frame_number++);
    assert(g_player.state == PLAYER_STATE_LOADING);
    assert(g_player.current_track == 1U);
    assert(strcmp(s_loaded_path, "/MUSIC/track1.mp3") == 0);

    for (i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, frame_number++);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);
    assert(g_player.current_track == 1U);
}

static void test_click_toggles_pause_resume(void) {
    uint32_t frame_number = 10;
    uint32_t i;

    seed_three_tracks();

    frame(0, true, false, frame_number++);
    for (i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, frame_number++);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);

    frame(0, true, false, frame_number++);
    assert(s_pause_calls == 1U);
    assert(s_fake_state == PLAYER_AUDIO_PAUSED);

    frame(0, true, false, frame_number++);
    assert(s_resume_calls == 1U);
    assert(s_fake_state == PLAYER_AUDIO_PLAYING);
}

static void test_browse_ignores_long_press(void) {
    uint32_t frame_number = 10;
    uint32_t i;

    seed_three_tracks();

    for (i = 0; i < PLAYER_LONG_PRESS_FRAMES + 2U; ++i) {
        frame(0, false, true, frame_number++);
    }
    /* The flag asserts but BROWSE consumes nothing: no audio calls, no state
     * change. */
    assert(g_player.long_press_detected);
    assert(g_player.state == PLAYER_STATE_BROWSE);
    assert(s_stop_calls == 0U);
    assert(s_load_calls == 0U);
}

/* ---- mixtape mode ---- */

static int s_mixtape_next_calls;
static int s_mixtape_stop_calls;
static int s_mixtape_remaining; /* >0: mixtape_next succeeds, then decrements */

static bool fake_mixtape_next(void) {
    s_mixtape_next_calls++;
    if (s_mixtape_remaining <= 0) {
        return false; /* mixtape finished / side boundary */
    }
    s_mixtape_remaining--;
    s_fake_state = PLAYER_AUDIO_PLAYING;
    return true;
}

static void fake_mixtape_stop(void) {
    s_mixtape_stop_calls++;
    s_fake_state = PLAYER_AUDIO_STOPPED;
}

static const player_audio_ops_t s_mixtape_ops = {
    .load = fake_load,
    .play = fake_play,
    .stop = fake_stop,
    .pause = fake_pause,
    .resume = fake_resume,
    .position_ms = fake_position,
    .state = fake_state,
    .mixtape_next = fake_mixtape_next,
    .mixtape_stop = fake_mixtape_stop,
};

static void seed_mixtape(void) {
    seed_three_tracks(); /* populates the flat list so BROWSE still works */
    player_state_set_audio_ops(&s_mixtape_ops);
    s_mixtape_next_calls = 0;
    s_mixtape_stop_calls = 0;
    s_mixtape_remaining = 0;
    s_fake_state = PLAYER_AUDIO_STOPPED;
}

static void test_play_mixtape_starts_loading(void) {
    seed_mixtape();
    s_mixtape_remaining = 3; /* a 3-entry mixtape */

    assert(player_state_play_mixtape());
    assert(g_player.state == PLAYER_STATE_LOADING);
    assert(g_player.in_mixtape);
    assert(s_mixtape_next_calls == 1U);

    /* Drain loading into playing. */
    for (uint32_t i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, 100U + i);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);
}

static void test_mixtape_eof_advances_until_finished(void) {
    seed_mixtape();
    s_mixtape_remaining = 3;

    assert(player_state_play_mixtape());
    for (uint32_t i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, 100U + i);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);

    /* First EOF: mixtape_next() -> entry 2 (remaining 3 -> 2). */
    s_fake_state = PLAYER_AUDIO_STOPPED;
    frame(0, false, false, 200U);
    assert(g_player.state == PLAYER_STATE_LOADING);
    assert(g_player.in_mixtape);
    assert(s_mixtape_next_calls == 2U);
    for (uint32_t i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, 201U + i);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);

    /* Second EOF: entry 3 (remaining 2 -> 1). */
    s_fake_state = PLAYER_AUDIO_STOPPED;
    frame(0, false, false, 300U);
    assert(s_mixtape_next_calls == 3U);
    for (uint32_t i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, 301U + i);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);

    /* Third EOF: mixtape_next() returns false -> back to BROWSE (stop-at-end). */
    s_fake_state = PLAYER_AUDIO_STOPPED;
    frame(0, false, false, 400U);
    assert(s_mixtape_next_calls == 4U);
    assert(g_player.state == PLAYER_STATE_BROWSE);
    assert(!g_player.in_mixtape);
}

static void test_mixtape_long_press_stops_sequencer(void) {
    seed_mixtape();
    s_mixtape_remaining = 5;

    assert(player_state_play_mixtape());
    for (uint32_t i = 0; i < PLAYER_LOADING_FRAMES; ++i) {
        frame(0, false, false, 100U + i);
    }
    assert(g_player.state == PLAYER_STATE_PLAYING);
    assert(g_player.in_mixtape);

    /* Long-press: mixtape_stop + audio stop, then BACK. */
    for (uint32_t i = 0; i < PLAYER_LONG_PRESS_FRAMES; ++i) {
        frame(0, false, true, 200U + i);
    }
    assert(g_player.state == PLAYER_STATE_BACK);
    assert(s_mixtape_stop_calls == 1U);
    assert(s_stop_calls == 1U);
    assert(!g_player.in_mixtape);
}

static void test_play_mixtape_fails_without_ops(void) {
    seed_mixtape();
    player_state_set_audio_ops(&s_ops); /* no mixtape hooks */
    assert(!player_state_play_mixtape());
    assert(g_player.state == PLAYER_STATE_BROWSE);
    assert(!g_player.in_mixtape);
}

static void test_play_mixtape_fails_when_immediately_done(void) {
    seed_mixtape();
    s_mixtape_remaining = 0; /* sequencer reports finished on first call */
    assert(!player_state_play_mixtape());
    assert(g_player.state == PLAYER_STATE_BROWSE);
    assert(!g_player.in_mixtape);
}

int main(void) {
    test_browse_scrolls_and_wraps();
    test_click_starts_playback_of_selected_track();
    test_load_failure_returns_to_browse();
    test_long_press_in_playing_goes_back();
    test_eof_advances_to_next_track();
    test_click_toggles_pause_resume();
    test_browse_ignores_long_press();
    test_play_mixtape_starts_loading();
    test_mixtape_eof_advances_until_finished();
    test_mixtape_long_press_stops_sequencer();
    test_play_mixtape_fails_without_ops();
    test_play_mixtape_fails_when_immediately_done();
    printf("player_state: all tests passed\n");
    return 0;
}
