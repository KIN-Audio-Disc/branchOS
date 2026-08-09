/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN player state machine.
 *
 * Owns the browse/play/back transitions of the music player UI and the
 * ring/click input semantics, including long-press timing. Pure state: it
 * draws nothing and touches no hardware. The only side effects are calls
 * through an audio-ops vtable, so the whole machine is host-testable without
 * an audio stack.
 *
 * The machine runs on the display task. Every frame the display task hands it
 * a snapshot of the input state (encoder delta since last frame, press edge,
 * press level) via player_state_handle_input(), then calls player_state_tick()
 * to advance. Long-press is timed here from the press level: held for
 * PLAYER_LONG_PRESS_FRAMES consecutive frames (> 500 ms at 30 fps) sets
 * g_player.long_press_detected; it clears when the finger lifts.
 *
 * Transitions
 * -----------
 *   BROWSE  -- click on selected track --> LOADING
 *   LOADING -- ops->load + ops->play ok, PLAYER_LOADING_FRAMES --> PLAYING
 *   LOADING -- load failed --> BROWSE
 *   PLAYING -- long press --> BACK
 *   PLAYING -- click --> pause/resume
 *   PLAYING -- EOF (ops->state() stopped) --> next track, LOADING
 *   BACK    -- PLAYER_BACK_FRAMES --> BROWSE
 *
 * Audio ownership: decoding stays on the audio task (audio_player_task());
 * this machine only issues control calls (load/play/pause/stop), the same
 * control surface cdc_protocol already uses.
 *
 * No malloc; all state is g_player + file-static input timing.
 * Freestanding C11, host-testable.
 */
#ifndef AP510_PLAYER_STATE_H
#define AP510_PLAYER_STATE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    PLAYER_STATE_BROWSE = 0, /* coverflow browsing */
    PLAYER_STATE_LOADING,    /* loading track (spinner) */
    PLAYER_STATE_PLAYING,    /* now-playing screen */
    PLAYER_STATE_BACK        /* transition back to browse */
} player_state_t;

/* Long-press threshold: > 500 ms, i.e. 15 frames at the 30 Hz display rate. */
#define PLAYER_LONG_PRESS_MS 500U
#define PLAYER_LONG_PRESS_FRAMES 15U

/* How many frames LOADING / BACK linger so the transition reads visually. */
#define PLAYER_LOADING_FRAMES 10U
#define PLAYER_BACK_FRAMES 8U

/* Ops-contract values for player_audio_ops_t::state, matching
 * audio_player_state_t so the machine never needs audio_player.h. */
#define PLAYER_AUDIO_STOPPED 0
#define PLAYER_AUDIO_PLAYING 1
#define PLAYER_AUDIO_PAUSED 2

typedef struct {
    player_state_t state;
    uint32_t current_track;   /* index into track_list of the playing track */
    uint32_t selected_track;  /* index of the highlighted track in browse */
    uint32_t browse_offset;   /* wrapped scroll position (== selected_track) */
    bool in_mixtape;          /* true while playing through a mixtape */
    bool long_press_detected; /* true while held past the long-press threshold */
} player_context_t;

extern player_context_t g_player;

/* Audio control surface, wired to audio_player_* by app_runtime (and to
 * fakes by host tests). All pointers may be NULL; a NULL is treated as "not
 * available" and the machine falls back to browsing. */
typedef struct {
    bool (*load)(const char *path); /* open + init a track */
    bool (*play)(void);             /* start from position 0 */
    void (*stop)(void);
    void (*pause)(void);
    void (*resume)(void);
    uint32_t (*position_ms)(void);
    int32_t (*state)(void); /* PLAYER_AUDIO_* */

    /*
     * Mixtape mode (HEAVEN.md §9). When non-NULL, the machine is in mixtape
     * playback: EOF calls `mixtape_next` (which advances the mixtape via the
     * sequencer and starts the next entry) instead of wrapping the flat track
     * list. `mixtape_next` returns false when the mixtape is finished or a
     * side boundary halted it — the machine then returns to BROWSE. The
     * device binds these to mixtape_sequencer_* in app_runtime; host tests
     * bind fakes.
     */
    bool (*mixtape_next)(void); /* advance to next mixtape entry; false=done */
    void (*mixtape_stop)(void); /* stop mixtape playback (long-press) */
} player_audio_ops_t;

/* Reset the machine to BROWSE, selection 0. Does not touch the audio ops. */
void player_state_init(void);

/* Bind the audio control surface. Call once at boot. */
void player_state_set_audio_ops(const player_audio_ops_t *ops);

/* The bound ops (NULL when none). Used by the renderer for progress/pause. */
const player_audio_ops_t *player_state_audio_ops(void);

/*
 * Feed one frame's input snapshot. `encoder_delta` is the detent delta since
 * the previous frame, `press_event` a latched rising edge, `pressed` the
 * current level. Call once per frame, before player_state_tick().
 */
void player_state_handle_input(int32_t encoder_delta, bool press_event, bool pressed);

/*
 * Advance the machine one frame. `frame_number` drives animation-independent
 * timing (spinner phase lives in the renderer; this only counts frames).
 */
void player_state_tick(uint32_t frame_number);

/* Seed the free-running scroll position from the encoder's absolute position
 * (e.g. at boot, so the device and the mirror start in agreement). */
void player_state_seed_scroll(int32_t position);

/*
 * Enter mixtape playback: mark the machine as in-mixtape and start the
 * first entry through `ops->mixtape_next()`. Returns false when mixtape
 * playback cannot start (no ops, or the sequencer immediately finished).
 * The audio layer must have the mixtape loaded before calling.
 */
bool player_state_play_mixtape(void);

#endif
