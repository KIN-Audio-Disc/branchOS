/* SPDX-License-Identifier: BSD-3-Clause */
#include "transition_engine.h"

#include <math.h>

#include <string.h>

/* Internal state now lives directly in transition_engine_t (see header). */

/*
 * Crossfade mix scratch. The device runs exactly one transition engine (the
 * mixtape sequencer embeds it in a file-static singleton and the pump is
 * driven only by the single audio task), so the 2 x 1 KiB PCM buffers for the
 * double-decode mix live at file scope instead of on the stack. That keeps
 * transition_engine_pump() within the 2048-byte stack-frame budget in
 * config/memory-budgets.json. Both buffers are fully rewritten by
 * decode_pair() before every read, so no state persists across pumps.
 */
static int16_t s_crossfade_buf_a[256 * 2] = {0};
static int16_t s_crossfade_buf_b[256 * 2] = {0};

void transition_engine_init(transition_engine_t *engine, const transition_audio_ops_t *ops,
                            const transition_config_t *config) {
    if (engine == NULL) {
        return;
    }
    memset(engine, 0, sizeof(*engine));
    engine->ops = ops;
    if (config != NULL) {
        engine->config = *config;
    } else {
        engine->config.mode = TRANSITION_MODE_GAP;
        engine->config.curve = TRANSITION_CURVE_EQUAL_POWER;
        engine->config.gap_ms = 1500U;
        engine->config.crossfade_ms = 3000U;
    }
}

float transition_curve_gain(transition_curve_t curve, uint32_t t, uint32_t d) {
    if (d == 0U) {
        return 0.0f;
    }
    const float frac = (float)t / (float)d;
    if (frac >= 1.0f) {
        return 1.0f;
    }
    switch (curve) {
    case TRANSITION_CURVE_LINEAR:
        return frac;
    case TRANSITION_CURVE_EXPONENTIAL:
        return frac * frac;
    case TRANSITION_CURVE_EQUAL_POWER:
    default:
        return sqrtf(frac);
    }
}

static void start_entry(transition_engine_t *s, const transition_entry_t *entry) {
    const transition_audio_ops_t *ops = s->ops;
    if (ops == NULL || entry == NULL || entry->path == NULL || ops->load == NULL ||
        ops->seek == NULL || ops->play == NULL) {
        s->stop_reason = TRANSITION_STOP_ERROR;
        s->state = TRANSITION_STATE_IDLE;
        s->consecutive_failures++;
        return;
    }
    if (!ops->load(entry->path)) {
        s->stop_reason = TRANSITION_STOP_ERROR;
        s->state = TRANSITION_STATE_IDLE;
        s->consecutive_failures++;
        return;
    }
    if (entry->start_ms != 0U && !ops->seek(entry->start_ms)) {
        s->stop_reason = TRANSITION_STOP_ERROR;
        s->state = TRANSITION_STATE_IDLE;
        s->consecutive_failures++;
        return;
    }
    if (!ops->play()) {
        s->stop_reason = TRANSITION_STOP_ERROR;
        s->state = TRANSITION_STATE_IDLE;
        s->consecutive_failures++;
        return;
    }
    s->current = *entry;
    s->consecutive_failures = 0U;
    s->stop_reason = TRANSITION_STOP_NONE;
    s->state = TRANSITION_STATE_PLAYING;
}

void transition_engine_start_side(transition_engine_t *engine, const transition_entry_t *entry,
                                  uint32_t side_duration_ms) {
    transition_engine_t *s = engine;
    if (s == NULL || entry == NULL) {
        return;
    }
    s->side_duration_ms = side_duration_ms;
    s->side_used_ms = 0U;
    s->side_started = true;
    s->has_pending = false;
    s->consecutive_failures = 0U;
    s->silence_remaining_ms = 0U;
    s->fade_remaining_ms = 0U;
    s->fade_total_ms = 0U;
    start_entry(s, entry);
}

void transition_engine_advance(transition_engine_t *engine, const transition_entry_t *next,
                               uint32_t side_duration_ms) {
    transition_engine_t *s = engine;
    if (s == NULL) {
        return;
    }

    /* Add the finished entry's duration to the side total. The engine does
     * not know exact durations (that lives in the sequencer); it uses the
     * convention that the sequencer passes the entry duration by leaving
     * end_ms/start_ms populated in `current` and calling this at EOF. */
    if (s->current.end_ms != 0U) {
        s->side_used_ms += (s->current.end_ms >= s->current.start_ms)
                               ? (uint64_t)(s->current.end_ms - s->current.start_ms)
                               : 0U;
    } else {
        /* Unknown duration: count the entry as its trim length when known,
         * else as a single unit so the side never fills spuriously. */
        s->side_used_ms += 1U;
    }
    s->side_duration_ms = side_duration_ms;

    if (next == NULL) {
        if (s->ops != NULL && s->ops->stop != NULL) {
            s->ops->stop();
        }
        s->stop_reason = TRANSITION_STOP_END;
        s->state = TRANSITION_STATE_IDLE;
        return;
    }

    /* Side boundary: would adding the next entry cross the side limit? The
     * sequencer supplies the next entry's duration through a convention:
     * if next->end_ms != 0 it is a known trim; otherwise we assume the
     * worst case of one more unit so we never overrun. */
    uint64_t next_dur = 0U;
    if (next->end_ms != 0U) {
        next_dur =
            (next->end_ms >= next->start_ms) ? (uint64_t)(next->end_ms - next->start_ms) : 0U;
    } else {
        next_dur = 1U;
    }
    if (side_duration_ms != 0U && s->side_used_ms + next_dur > side_duration_ms &&
        s->side_used_ms != 0U) {
        if (s->ops != NULL && s->ops->stop != NULL) {
            s->ops->stop();
        }
        s->stop_reason = TRANSITION_STOP_SIDE;
        s->state = TRANSITION_STATE_IDLE;
        return;
    }

    if (s->config.mode == TRANSITION_MODE_GAP) {
        s->pending = *next;
        s->has_pending = true;
        s->silence_remaining_ms = s->config.gap_ms;
        s->state = TRANSITION_STATE_GAP_SILENCE;
        return;
    }
    if (s->config.mode == TRANSITION_MODE_CROSSFADE) {
        s->fade_total_ms = s->config.crossfade_ms;
        s->fade_remaining_ms = s->config.crossfade_ms;
        /* Start the next entry immediately for the overlap, then enter the
         * crossfade state (start_entry sets PLAYING; we override after). */
        start_entry(s, next);
        if (s->state == TRANSITION_STATE_PLAYING) {
            s->state = TRANSITION_STATE_CROSSFADE;
        }
        return;
    }
    /* SEAMLESS: load next entry immediately. */
    start_entry(s, next);
}

bool transition_engine_pump(transition_engine_t *engine, uint32_t frames) {
    transition_engine_t *s = engine;
    if (s == NULL) {
        return false;
    }
    const transition_audio_ops_t *ops = s->ops;
    if (ops == NULL) {
        return false;
    }

    switch (s->state) {
    case TRANSITION_STATE_GAP_SILENCE: {
        /* Buffer duration in ms: frames / 48k * 1000, rounded up. */
        const uint32_t buffer_ms = (frames * 1000U + 47999U) / 48000U;
        int16_t silence[256 * 2] = {0};
        if (s->silence_remaining_ms > buffer_ms) {
            s->silence_remaining_ms -= buffer_ms;
        } else {
            s->silence_remaining_ms = 0U;
        }
        if (ops->write_silence != NULL) {
            (void)ops->write_silence(silence, frames);
        }
        if (s->silence_remaining_ms == 0U && s->has_pending) {
            /* Gap done: start the pending next entry automatically. */
            s->has_pending = false;
            s->state = TRANSITION_STATE_PLAYING;
            start_entry(s, &s->pending);
        }
        return true;
    }

    case TRANSITION_STATE_CROSSFADE: {
        if (ops->decode_pair == NULL) {
            /* No double-decode support: fall back to seamless. */
            s->state = TRANSITION_STATE_PLAYING;
            return true;
        }
        /* Mix into the file-scope scratch (see declaration above) instead of
         * 2 x 1 KiB stack arrays, keeping the pump under the stack budget. */
        const uint32_t got = ops->decode_pair(s_crossfade_buf_a, s_crossfade_buf_b, frames);
        const uint32_t buffer_ms = (got * 1000U + 47999U) / 48000U;

        if (s->fade_total_ms == 0U) {
            s->fade_total_ms = 1U;
        }
        const uint32_t elapsed = s->fade_total_ms - s->fade_remaining_ms;
        const float gain_a =
            s->fade_remaining_ms == 0U
                ? 0.0f
                : (1.0f - transition_curve_gain(s->config.curve, elapsed, s->fade_total_ms));
        const float gain_b = transition_curve_gain(s->config.curve, elapsed, s->fade_total_ms);
        for (uint32_t i = 0U; i < got * 2U; i++) {
            const float mixed =
                (float)s_crossfade_buf_a[i] * gain_a + (float)s_crossfade_buf_b[i] * gain_b;
            int32_t v = (int32_t)mixed;
            if (v > 32767) {
                v = 32767;
            }
            if (v < -32768) {
                v = -32768;
            }
            s_crossfade_buf_a[i] = (int16_t)v;
        }
        if (s->fade_remaining_ms > buffer_ms) {
            s->fade_remaining_ms -= buffer_ms;
        } else {
            s->fade_remaining_ms = 0U;
        }
        if (s->fade_remaining_ms == 0U) {
            /* Crossfade finished: hand off to the incoming track. */
            s->state = TRANSITION_STATE_PLAYING;
        }
        if (ops->on_fade != NULL) {
            ops->on_fade(gain_a, gain_b);
        }
        return true;
    }

    case TRANSITION_STATE_PLAYING:
    default: {
        /* Observe: is the current entry still producing audio? */
        if (ops->playing != NULL && !ops->playing()) {
            /* EOF reached. The caller decides what is next; it will call
             * transition_engine_advance(). Until then we report "halted". */
            if (ops->stop != NULL) {
                ops->stop();
            }
            s->state = TRANSITION_STATE_IDLE;
            s->stop_reason = TRANSITION_STOP_END; /* provisional; advance() overwrites */
            return false;
        }
        return true;
    }
    }
}

/*
 * The GAP state needs the pending next entry. Because the engine owns the
 * boundary logic, gap completion is signalled by the sequencer calling
 * transition_engine_advance() again with the same `next` — this helper
 * exists so callers can chain: advance(next) -> pump until silence_remaining
 * hits 0 -> advance_finish(next). Kept minimal: the engine stores the
 * pending entry in `current` after advance() with gap state, and when the
 * gap countdown reaches zero the caller must call
 * transition_engine_finish_gap() to actually start it.
 */
static void finish_gap(transition_engine_t *s) {
    if (!s->has_pending) {
        s->state = TRANSITION_STATE_IDLE;
        return;
    }
    s->has_pending = false;
    start_entry(s, &s->pending);
}

void transition_engine_finish_gap(transition_engine_t *engine) {
    transition_engine_t *s = engine;
    if (s == NULL || s->state != TRANSITION_STATE_GAP_SILENCE) {
        return;
    }
    finish_gap(s);
}

transition_stop_reason_t transition_engine_stopped_reason(const transition_engine_t *engine) {
    return engine == NULL ? TRANSITION_STOP_ERROR : engine->stop_reason;
}

transition_state_t transition_engine_state(const transition_engine_t *engine) {
    return engine == NULL ? TRANSITION_STATE_IDLE : engine->state;
}
