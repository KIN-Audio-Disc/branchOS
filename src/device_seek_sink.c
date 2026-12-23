/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * device_seek_sink.c — one audio_player_seek() per leafOS cursor-reset
 * generation, driven by the generated motion_state record table.
 *
 * The ids and widths come from src/kdp_protocol_table.inc (derived by
 * tools/check_generated.py from the pinned kin-graphics ops table), never from
 * a hand-typed constant here. The record is walked whole before the sink's
 * state changes, so a truncated or malformed lane cannot consume a generation.
 *
 * Visibility rule (leafos/docs/STATE.md M8): hidden IND gates, crossfade
 * scopes and pause/UNKNOWN frames are NOT places to drop a generation. The
 * device host observes every presentation and dispatches once the audibly
 * loaded duration is known; it never calls pause/resume/stop, so the player's
 * three-state machine is untouched.
 */
#include "device_seek_sink.h"

#include <stdint.h>

#include "audio_player.h"
#include "kdp_protocol_table.inc"

/* Compute the Q16 degrees of a target, clamped to the core's authored range.
 * Negative or absent targets land at 0 degrees (track start), never a wrapped
 * position. */
static uint32_t target_degrees(int32_t target_q16) {
    int32_t degrees = target_q16 >> 16;

    if (degrees < 0) {
        return 0U;
    }
    if ((uint32_t)degrees > DEVICE_SEEK_MAX_DEGREES) {
        return DEVICE_SEEK_MAX_DEGREES;
    }
    return (uint32_t)degrees;
}

void device_seek_sink_reset(device_seek_sink_t *sink) {
    if (sink == NULL) {
        return;
    }
    sink->observed = false;
    sink->generation = 0U;
    sink->target_q16 = 0;
    sink->pending = false;
    sink->seeks = 0U;
    sink->last_seek_ms = 0U;
}

bool device_seek_sink_observe(device_seek_sink_t *sink, const uint8_t *record, size_t len) {
    const kdp_record_field *fields;
    size_t field_count = 0U;
    kdp_record_reader reader;
    uint8_t id;
    uint8_t width;
    const uint8_t *value;
    bool has_generation = false;
    bool has_target = false;
    uint16_t generation = 0U;
    int32_t target_q16 = 0;
    int rc;

    if (sink == NULL || (record == NULL && len != 0U)) {
        return false;
    }
    fields = kdp_record_table(KDP_OP_MOTION_STATE, &field_count);
    if (fields == NULL || field_count == 0U ||
        kdp_record_open(&reader, record, len, fields, field_count) != (int)KDP_RECORD_OK) {
        return false;
    }
    while ((rc = kdp_record_next(&reader, fields, field_count, &id, &width, &value)) == 1) {
        const kdp_record_field *field = kdp_record_find(fields, field_count, id);

        if (id == KDP_RECORD_MOTION_STATE_ID_MOTION_CURSOR_RESET_GENERATION) {
            if (field == NULL || field->width != 2U || width != 2U) {
                return false;
            }
            has_generation = true;
            generation = (uint16_t)kdp_record_get_u(value, width);
        } else if (id == KDP_RECORD_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16) {
            if (field == NULL || field->width != 4U || width != 4U) {
                return false;
            }
            has_target = true;
            target_q16 = kdp_record_get_i(value, width);
        }
    }
    if (rc != 0 || reader.at != len) {
        return false;
    }
    /* leafOS publishes the pair together; a partial record is not a command. */
    if (!has_generation || !has_target) {
        return true;
    }
    /* A non-zero generation on the FIRST observation is a genuine event, not a
     * baseline to discard. Any later inequality (including u16 wrap) is one
     * event, latched once until dispatch. */
    if (!sink->observed) {
        sink->observed = true;
        if (generation != 0U) {
            sink->pending = true;
        }
    } else if (generation != sink->generation) {
        sink->pending = true;
    }
    sink->generation = generation;
    sink->target_q16 = target_q16;
    return true;
}

bool device_seek_sink_take(device_seek_sink_t *sink, uint32_t duration_ms, uint32_t *out_ms) {
    uint32_t position_ms;

    if (sink == NULL || !sink->pending || duration_ms == 0U) {
        return false;
    }
    position_ms = (uint32_t)(((uint64_t)target_degrees(sink->target_q16) * (uint64_t)duration_ms) /
                             (uint64_t)DEVICE_SEEK_FULL_TURN_DEGREES);
    if (position_ms > duration_ms) {
        position_ms = duration_ms;
    }
    sink->pending = false;
    if (out_ms != NULL) {
        *out_ms = position_ms;
    }
    return true;
}

bool device_seek_sink_dispatch(device_seek_sink_t *sink, uint32_t duration_ms) {
    uint32_t position_ms;

    if (!device_seek_sink_take(sink, duration_ms, &position_ms)) {
        return false;
    }
    /* Exactly one call for this generation. A refused seek is not retried on
     * the next tick, so no duplicate seeks can pile up. */
    (void)audio_player_seek(position_ms);
    sink->seeks++;
    sink->last_seek_ms = position_ms;
    return true;
}
