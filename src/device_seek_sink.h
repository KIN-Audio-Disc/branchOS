/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * device_seek_sink.h — the device host's one consumer of leafOS's authored
 * seek generation/target pair (motion_state ids 48/49).
 *
 * leafOS owns the transport and the cursor-reset state machine; the device
 * player owns the audible decoder. Before this sink, `audio_player_seek()` had
 * exactly one caller (CDC SEEK), so an ACCEPTED FF/REWIND or queue step on the
 * device changed the ring cursor and the leafOS media facts without ever
 * repositioning the audio stream.
 *
 * The wire pair is published by the pinned core in the motion_state lane:
 *   id 48 `motion_cursor_reset_generation` (u16, additive, one per accepted
 *          jump; 0 on a fresh core; a non-zero first observation is an event)
 *   id 49 `motion_cursor_reset_target_q16` (i32, degrees<<16 in 0..359)
 * Both ids land together in every motion record once an accepted jump has
 * happened. Generation 65535 -> 0 is a change, not a reset to baseline.
 *
 * ONE SEEK PER GENERATION. The sink observes the motion lane on EVERY host
 * presentation (including hidden IND gates, crossfade scopes and paused
 * transport), latches a new generation once, and calls audio_player_seek()
 * exactly once when a known duration lets it convert the Q16 target to ms.
 * Repeated identical records never seek again; a refused/corrupt/partial
 * record never consumes a pending generation; an unknown duration holds the
 * notice rather than inventing a zero position. audio_player_state() is never
 * written by this sink, so pause/resume/play state cannot regress.
 *
 * No WAMR, no allocation, no floats and no second state machine for transport.
 */
#ifndef AP510_DEVICE_SEEK_SINK_H
#define AP510_DEVICE_SEEK_SINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* leafOS's progress arc is 360 degrees; the core clamps the authored target to
 * 0..359. The inverse projection to ms uses the audibly loaded duration, not a
 * guessed track length. */
#define DEVICE_SEEK_FULL_TURN_DEGREES 360U
#define DEVICE_SEEK_MAX_DEGREES 359U

typedef struct {
    bool observed;       /* false until the first well-formed motion record */
    uint16_t generation; /* last observed id-48 value */
    int32_t target_q16;  /* paired id-49 value of that generation */
    bool pending;        /* one unconsumed generation */
    uint32_t seeks;      /* number of audio_player_seek() calls dispatched */
    uint32_t last_seek_ms;
} device_seek_sink_t;

void device_seek_sink_reset(device_seek_sink_t *sink);

/* Parse the motion_state RECORD (opcode + u8 length already stripped) with the
 * PIN'S generated record table. Returns false on NULL/malformed/incomplete
 * bytes, leaving the sink untouched; returns true for a well-formed record even
 * when no generation changed. A partial pair (48 without 49, or vice versa) is
 * refused whole, never half-consumed. */
bool device_seek_sink_observe(device_seek_sink_t *sink, const uint8_t *record, size_t len);

/* Convert the latched generation's target to ms against `duration_ms`. With an
 * unknown duration (0) the pending generation is HELD, not cleared. Returns
 * true only when the sink consumed the generation and wrote *out_ms. */
bool device_seek_sink_take(device_seek_sink_t *sink, uint32_t duration_ms, uint32_t *out_ms);

/* The one host dispatch: take() then one audio_player_seek() call. Returns true
 * when the seek was dispatched (regardless of the decoder's success), so a
 * failed seek is still one call for that generation and never retried in a
 * loop. Does not touch audio_player_state(). */
bool device_seek_sink_dispatch(device_seek_sink_t *sink, uint32_t duration_ms);

#endif /* AP510_DEVICE_SEEK_SINK_H */
