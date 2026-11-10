/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN trim engine — non-destructive time selection within a track.
 *
 * A trim is (start_ms, end_ms); end_ms == 0 means "play to the end of the
 * file". The engine is ms-level pure logic: the caller (the audio player /
 * sequencer) is responsible for mapping ms to exact PCM frame boundaries
 * (frame-accurate: at 48 kHz one frame is ~20.8 µs, so integer ms division
 * is within one frame — inaudible). See TRACK_TRANSITIONS.md §3.
 *
 * Single file-static entry, reset by trim_set_bounds(). Host-testable,
 * integer-only, no malloc.
 */
#ifndef AP510_TRIM_ENGINE_H
#define AP510_TRIM_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Set the active trim bounds. start_ms and end_ms are inclusive-exclusive
 * positions in the track timeline. end_ms == 0 disables the end clamp
 * (play to the end of the file). Calling this always (re)activates a trim.
 */
void trim_set_bounds(uint32_t start_ms, uint32_t end_ms);

/* Reset to an empty trim: start 0, end 0 (full track). */
void trim_reset(void);

/*
 * Report the current playback position (ms). The caller updates this every
 * buffer so trim_exceeded() can be polled without threading a position
 * argument through every call site.
 */
void trim_set_position(uint32_t position_ms);

/*
 * True once the playback position has reached the trim end.
 * Only meaningful when end_ms != 0. Caller polls this each buffer.
 */
bool trim_exceeded(void);

/*
 * Clamp a playback/seek position into [start_ms, end_ms] (or [start_ms,
 * UINT32_MAX] when end_ms == 0). Positions before start clamp to start.
 */
uint32_t trim_clamp(uint32_t position_ms);

/*
 * Effective duration of the active trim: end_ms - start_ms, or the full
 * track duration minus start when end_ms == 0.
 */
uint32_t trim_duration(uint32_t track_duration_ms);

#endif
