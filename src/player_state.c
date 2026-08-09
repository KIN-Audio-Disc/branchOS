/* SPDX-License-Identifier: BSD-3-Clause */
#include "player_state.h"

#include <string.h>

#include "track_list.h"

player_context_t g_player;

static const player_audio_ops_t *s_audio_ops;

/* Free-running detent position, kept in the same spirit as
 * kin_input_encoder_position(): it never wraps, selection is derived from it,
 * and both ends of the link can stay in agreement through a wrap. */
static int32_t s_scroll_position;

/* Long-press edge tracking: latched until released, previous for rising edge. */
static bool s_long_press_latched;
static bool s_long_press_previous;

/* Per-frame input snapshot accumulated by handle_input(), consumed by tick(). */
static struct {
    int32_t pending_delta;
    bool press_event;
    bool pressed;
    uint32_t pressed_frames;
} s_input;

static uint32_t s_loading_frames;
static uint32_t s_back_frames;

/* Positive modulo, matching kin_input's wrap: a ring has no ends. */
static uint32_t wrap_index(int32_t value, uint32_t count) {
    if (count == 0U) {
        return 0U;
    }
    int32_t span = (int32_t)count;
    int32_t wrapped = value % span;
    if (wrapped < 0) {
        wrapped += span;
    }
    return (uint32_t)wrapped;
}

void player_state_init(void) {
    memset(&g_player, 0, sizeof(g_player));
    g_player.state = PLAYER_STATE_BROWSE;
    s_audio_ops = NULL;
    s_scroll_position = 0;
    s_long_press_latched = false;
    s_long_press_previous = false;
    s_loading_frames = 0U;
    s_back_frames = 0U;
    memset(&s_input, 0, sizeof(s_input));
}

void player_state_set_audio_ops(const player_audio_ops_t *ops) {
    s_audio_ops = ops;
}

const player_audio_ops_t *player_state_audio_ops(void) {
    return s_audio_ops;
}

void player_state_seed_scroll(int32_t position) {
    s_scroll_position = position;
}

bool player_state_play_mixtape(void) {
    const player_audio_ops_t *ops = s_audio_ops;
    if (ops == NULL || ops->mixtape_next == NULL) {
        return false;
    }
    if (!ops->mixtape_next()) {
        return false;
    }
    g_player.in_mixtape = true;
    s_loading_frames = 0U;
    g_player.state = PLAYER_STATE_LOADING;
    return true;
}

void player_state_handle_input(int32_t encoder_delta, bool press_event, bool pressed) {
    s_input.pending_delta += encoder_delta;
    if (press_event) {
        s_input.press_event = true;
    }
    s_input.pressed = pressed;
}

/*
 * Kick a track off synchronously: load + play through the ops vtable. Runs at
 * the moment the machine ENTERS LOADING (a click in browse, or an EOF
 * advance), so the audio starts immediately and the spinner is a visual beat
 * on the way to PLAYING rather than a wait. Mirrors the control surface
 * cdc_protocol already uses; decoding stays on the audio task.
 */
static bool player_start_track(uint32_t index) {
    const track_entry_t *entry = track_list_get(index);

    if (entry == NULL || s_audio_ops == NULL || s_audio_ops->load == NULL ||
        s_audio_ops->play == NULL) {
        return false;
    }
    if (!s_audio_ops->load(entry->path)) {
        return false;
    }
    return s_audio_ops->play();
}

void player_state_tick(uint32_t frame_number) {
    const player_audio_ops_t *ops = s_audio_ops;
    const uint32_t count = track_list_count();
    bool long_press_rising;

    (void)frame_number;

    /*
     * Long-press timing. Held for PLAYER_LONG_PRESS_FRAMES consecutive frames
     * (> 500 ms at 30 fps) asserts g_player.long_press_detected; it clears as
     * soon as the finger lifts. The rising edge is consumed by the state that
     * cares (PLAYING), so a hold that started in one state cannot leak into
     * the next.
     */
    if (s_input.pressed) {
        if (!s_long_press_latched) {
            s_input.pressed_frames++;
            if (s_input.pressed_frames >= PLAYER_LONG_PRESS_FRAMES) {
                g_player.long_press_detected = true;
                s_long_press_latched = true;
            }
        }
    } else {
        s_input.pressed_frames = 0U;
        g_player.long_press_detected = false;
        s_long_press_latched = false;
    }
    long_press_rising = g_player.long_press_detected && !s_long_press_previous;
    s_long_press_previous = g_player.long_press_detected;

    switch (g_player.state) {
    case PLAYER_STATE_BROWSE:
        if (s_input.pending_delta != 0) {
            s_scroll_position += s_input.pending_delta;
        }
        g_player.selected_track = wrap_index(s_scroll_position, count);
        g_player.browse_offset = g_player.selected_track;

        if (s_input.press_event && count > 0U) {
            g_player.current_track = g_player.selected_track;
            if (player_start_track(g_player.current_track)) {
                s_loading_frames = 0U;
                g_player.state = PLAYER_STATE_LOADING;
            } else {
                g_player.state = PLAYER_STATE_BROWSE;
            }
        }
        break;

    case PLAYER_STATE_LOADING:
        s_loading_frames++;
        if (s_loading_frames >= PLAYER_LOADING_FRAMES) {
            g_player.state = PLAYER_STATE_PLAYING;
        }
        break;

    case PLAYER_STATE_PLAYING:
        if (long_press_rising) {
            /* Back out: stop audio and pass through the BACK transition.
             * In mixtape mode, also stop the sequencer. */
            if (ops != NULL) {
                if (g_player.in_mixtape && ops->mixtape_stop != NULL) {
                    ops->mixtape_stop();
                }
                if (ops->stop != NULL) {
                    ops->stop();
                }
            }
            g_player.in_mixtape = false;
            s_back_frames = 0U;
            g_player.state = PLAYER_STATE_BACK;
            break;
        }
        if (s_input.press_event) {
            /* Click toggles pause/resume. */
            if (ops != NULL) {
                if (ops->state != NULL && ops->state() == PLAYER_AUDIO_PAUSED) {
                    if (ops->resume != NULL) {
                        ops->resume();
                    }
                } else if (ops->pause != NULL) {
                    ops->pause();
                }
            }
            break;
        }
        /* EOF: the player stopped on its own (never on a manual stop — those
         * take the BACK path above). In mixtape mode the sequencer decides
         * what comes next; otherwise advance the flat track list. */
        if (ops != NULL && ops->state != NULL && ops->state() == PLAYER_AUDIO_STOPPED) {
            if (g_player.in_mixtape && ops->mixtape_next != NULL) {
                /* Stop-at-end: mixtape_next returns false when the mixtape
                 * finished or a side boundary halted it -> back to browse. */
                if (ops->mixtape_next()) {
                    s_loading_frames = 0U;
                    g_player.state = PLAYER_STATE_LOADING;
                } else {
                    g_player.in_mixtape = false;
                    g_player.state = PLAYER_STATE_BROWSE;
                }
            } else if (count > 0U) {
                g_player.current_track = wrap_index((int32_t)(g_player.current_track + 1U), count);
                if (player_start_track(g_player.current_track)) {
                    s_loading_frames = 0U;
                    g_player.state = PLAYER_STATE_LOADING;
                } else {
                    g_player.state = PLAYER_STATE_BROWSE;
                }
            } else {
                g_player.state = PLAYER_STATE_BROWSE;
            }
        }
        break;

    case PLAYER_STATE_BACK:
        s_back_frames++;
        if (s_back_frames >= PLAYER_BACK_FRAMES) {
            g_player.state = PLAYER_STATE_BROWSE;
        }
        break;
    }

    /* Per-frame input is consumed; the next handle_input() starts fresh. */
    s_input.pending_delta = 0;
    s_input.press_event = false;
}
