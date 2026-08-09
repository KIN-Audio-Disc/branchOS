/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN cross-track transition engine.
 *
 * A pure sequencing state machine that decides WHAT happens at a mixtape
 * entry boundary. It does not decode audio itself — it drives a small
 * audio-ops vtable (load/seek/play/stop/decode/write-silence) so the whole
 * engine is host-testable with a fake. On device, the vtable binds to
 * audio_player; the mixtape sequencer owns the entry list and calls into
 * this engine at each boundary.
 *
 * Modes (TRACK_TRANSITIONS.md §2):
 *   GAP       — configurable silence between entries (default 1500 ms)
 *   SEAMLESS  — next entry starts immediately on EOF (no gap)
 *   CROSSFADE — overlap; outgoing fades out while incoming fades in
 *
 * Side boundary: when a mixtape side fills, playback halts instead of
 * advancing (the last entry is never split). A separate call starts the
 * next side.
 *
 * Crossfade curves (pure, deterministic):
 *   LINEAR        gain = t / d
 *   EQUAL_POWER   gain = sqrt(t / d)
 *   EXPONENTIAL   gain = (t / d)^2
 *
 * No malloc, freestanding C11, host-testable.
 */
#ifndef AP510_TRANSITION_ENGINE_H
#define AP510_TRANSITION_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TRANSITION_MODE_GAP = 0,
    TRANSITION_MODE_SEAMLESS,
    TRANSITION_MODE_CROSSFADE,
} transition_mode_t;

typedef enum {
    TRANSITION_CURVE_LINEAR = 0,
    TRANSITION_CURVE_EQUAL_POWER,
    TRANSITION_CURVE_EXPONENTIAL,
} transition_curve_t;

typedef struct {
    transition_mode_t mode;
    transition_curve_t curve;
    uint32_t gap_ms;       /* GAP: silence inserted between entries */
    uint32_t crossfade_ms; /* CROSSFADE: overlap duration (max) */
} transition_config_t;

typedef enum {
    TRANSITION_STATE_IDLE,
    TRANSITION_STATE_PLAYING,
    TRANSITION_STATE_GAP_SILENCE,
    TRANSITION_STATE_CROSSFADE,
} transition_state_t;

/*
 * Audio control surface. All pointers may be NULL (treated as unavailable).
 * The engine calls these synchronously in transition_engine_pump().
 */
typedef struct {
    /* Load a track/entry by path; seek to a start position (ms). */
    bool (*load)(const char *path);
    bool (*seek)(uint32_t position_ms);
    bool (*play)(void);
    void (*stop)(void);
    bool (*playing)(void); /* false == at EOF or stopped */

    /*
     * Called once per pump while the engine is in GAP_SILENCE or while the
     * outgoing side of a CROSSFADE needs a fade-out frame. Returns true if
     * the frame was consumed. `samples` is interleaved stereo int16.
     */
    bool (*write_silence)(int16_t *samples, uint32_t frames);

    /*
     * CROSSFADE double-decode: decode one buffer from each of two open
     * tracks into the provided stereo buffers. Returns the number of
     * interleaved stereo frames decoded (same for both on success).
     */
    uint32_t (*decode_pair)(int16_t *out_a, int16_t *out_b, uint32_t frames);

    /* Progress hook: reports the current fade fraction in [0,1]. */
    void (*on_fade)(float fraction_out, float fraction_in);
} transition_audio_ops_t;

/*
 * One entry in the playback plan. The sequencer fills this in before each
 * advance; the engine uses it to know what to load and where to seek.
 */
typedef struct {
    const char *path;
    uint32_t start_ms; /* 0 = from beginning */
    uint32_t end_ms;   /* 0 = to end of track */
} transition_entry_t;

/*
 * Reason playback stopped, reported by transition_engine_stopped_reason().
 */
typedef enum {
    TRANSITION_STOP_NONE,      /* still playing */
    TRANSITION_STOP_SIDE,      /* side boundary: halt, don't advance */
    TRANSITION_STOP_END,       /* mixtape finished */
    TRANSITION_STOP_ERROR,     /* consecutive load failures */
} transition_stop_reason_t;

/*
 * Engine instance. Opaque to callers (the layout is the implementation's);
 * sized to hold all internal state inline so no heap allocation or opaque
 * pointer is needed. Never declare your own — always transition_engine_init.
 */
typedef struct {
    /* Internal state. Do not access these fields directly. */
    transition_state_t state;
    transition_stop_reason_t stop_reason;
    const transition_audio_ops_t *ops;
    transition_config_t config;
    transition_entry_t current;
    transition_entry_t pending; /* next entry held during a GAP */
    bool has_pending;
    uint32_t silence_remaining_ms;
    uint32_t fade_remaining_ms;
    uint32_t fade_total_ms;
    uint32_t consecutive_failures;
    bool side_started;
    uint64_t side_used_ms;
    uint32_t side_duration_ms;
} transition_engine_t;

/* Init/reset. Also clears side accumulation. */
void transition_engine_init(transition_engine_t *engine,
                            const transition_audio_ops_t *ops,
                            const transition_config_t *config);

/*
 * After transition_engine_advance() entered GAP_SILENCE, the caller pumps
 * until the gap countdown reaches zero, then calls this to actually start
 * the pending next entry. Keeps the gap logic out of the pump loop.
 */
void transition_engine_finish_gap(transition_engine_t *engine);

/* Start playing `entry` as the first entry of a side. */
void transition_engine_start_side(transition_engine_t *engine,
                                  const transition_entry_t *entry,
                                  uint32_t side_duration_ms);

/*
 * Advance to the next entry. `next` describes the following entry, or NULL
 * when this was the last entry of the mixtape. `side_duration_ms` is the
 * configured side length (0 = no side limit); the engine halts instead of
 * advancing when the running total would cross the side boundary.
 * Called at EOF / trim end of the current entry.
 */
void transition_engine_advance(transition_engine_t *engine,
                               const transition_entry_t *next,
                               uint32_t side_duration_ms);

/*
 * Pump the engine. Call this at the audio buffer rate (every
 * audio_player_task tick). Drives the vtable: during GAP_SILENCE it writes
 * silence frames and counts down; during CROSSFADE it decodes both sides
 * and mixes; otherwise it just observes the playing state and signals EOF
 * when the current entry finishes.
 *
 * Returns true when the engine is still producing audio (playing, gap, or
 * crossfade). Returns false when the engine has halted (side boundary, end
 * of mixtape, or error) — the caller should then ask why.
 */
bool transition_engine_pump(transition_engine_t *engine, uint32_t frames);

/* Reason for the most recent halt. */
transition_stop_reason_t transition_engine_stopped_reason(const transition_engine_t *engine);

/* Current state (for UI). */
transition_state_t transition_engine_state(const transition_engine_t *engine);

/*
 * Pure crossfade curve helpers (unit-testable directly).
 * t in [0, duration_ms], d = duration_ms. Returns gain in [0,1].
 */
float transition_curve_gain(transition_curve_t curve, uint32_t t, uint32_t d);

#endif
