/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN beat sync analysis core.
 *
 * Detects a track's tempo, builds a beat grid, and computes beat-aligned
 * crossfade transitions (BEAT_SYNC_ENGINE.md). Pure analysis: the caller
 * supplies PCM through a decode hook; on device that hook decodes the first
 * ~10 s of a track via the audio player. Host tests feed synthetic PCM.
 *
 * Pipeline (BEAT_SYNC_ENGINE.md §3.1):
 *   48 kHz stereo s16 in -> downsample to 11025 Hz mono -> energy envelope
 *   -> hand-rolled autocorrelation at one lag (src/beat_sync.c, autocorr_at_lag)
 *   -> peak in 60-200 BPM lag range -> parabolic refine -> beat grid.
 *
 * Buffers are file-static and reused (one analysis at a time), no malloc.
 * Deterministic, host-testable.
 */
#ifndef AP510_BEAT_SYNC_H
#define AP510_BEAT_SYNC_H

#include <stdbool.h>
#include <stdint.h>

#define BEAT_GRID_MAX 512U

typedef struct {
    float bpm;
    float beat_interval_ms;
    uint32_t beat_count;
    uint32_t beat_offsets_ms[BEAT_GRID_MAX];
    uint32_t first_downbeat_ms;
    uint8_t time_signature; /* 4, 3, or 0 = unknown */
} beat_grid_t;

/*
 * PCM source hook. Fills `buf` with up to `frames` interleaved stereo s16
 * frames starting at `offset` (in frames). Returns the number of frames
 * actually written (0 at EOF).
 */
typedef uint32_t (*beat_sync_read_fn)(int16_t *buf, uint32_t frames, uint32_t offset);

/*
 * Analyze the first ~10 s of a track. `read_fn` must be non-NULL; `grid_out`
 * receives the detected tempo + beat grid. Returns false when analysis fails
 * (silence, no read_fn, degenerate input).
 */
bool beat_sync_analyze(beat_sync_read_fn read_fn, uint32_t sample_rate, beat_grid_t *grid_out);

/*
 * Find a beat-aligned crossfade between two tracks. grid_a is the outgoing
 * track (its last downbeat at or before a_end_ms is the fade-out point),
 * grid_b the incoming track (its first downbeat at or after b_start_ms is
 * the fade-in point). Returns the crossfade duration in ms (>=100), or 0
 * when beat alignment is not possible (BPMs differ by >10, or no valid
 * alignment within max_crossfade_ms).
 */
uint32_t beat_sync_find_crossfade(const beat_grid_t *grid_a, uint32_t a_end_ms,
                                  const beat_grid_t *grid_b, uint32_t b_start_ms,
                                  uint32_t max_crossfade_ms);

/* Detect 3/4 vs 4/4 from a grid; 4 on ambiguity. */
uint8_t beat_grid_detect_time_signature(const beat_grid_t *grid);

/* Internal helpers exposed for unit tests. */
uint32_t beat_sync_bpm_to_lag_ms(float bpm);
uint32_t beat_sync_lag_ms_to_bpm(uint32_t lag_ms);

#endif
