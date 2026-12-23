/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * test_device_seek_sink.c — the ONE audio_player_seek() consumer of leafOS's
 * authored motion_state generation/target pair (ids 48/49).
 *
 * Uses the pinned generated record table (src/kdp_protocol_table.inc) and a
 * counting fake for audio_player_seek / audio_player_info / audio_player_state.
 * Proves one seek per generation, no duplicate seeks, held generations on an
 * unknown duration or malformed record, and no transport-state regression.
 * No WAMR, no hardware, no audio output.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "audio_player.h"
#include "device_seek_sink.h"
#include "kdp_protocol_table.inc"

static uint32_t s_seek_calls;
static uint32_t s_seek_positions[16];
static bool s_seek_result = true;
static uint32_t s_duration_ms = 360000U;
static uint32_t s_state_queries;

bool audio_player_seek(uint32_t position_ms) {
    if (s_seek_calls < sizeof(s_seek_positions) / sizeof(s_seek_positions[0])) {
        s_seek_positions[s_seek_calls] = position_ms;
    }
    s_seek_calls++;
    return s_seek_result;
}

bool audio_player_info(audio_player_info_t *info) {
    if (info == NULL || s_duration_ms == 0U) {
        return false;
    }
    info->duration_ms = s_duration_ms;
    info->sample_rate = AUDIO_PLAYER_SAMPLE_RATE;
    info->channels = AUDIO_PLAYER_CHANNELS;
    return true;
}

audio_player_state_t audio_player_state(void) {
    s_state_queries++;
    return AUDIO_PLAYER_PAUSED;
}

static void fakes_reset(void) {
    memset(s_seek_positions, 0, sizeof(s_seek_positions));
    s_seek_calls = 0U;
    s_seek_result = true;
    s_duration_ms = 360000U;
    s_state_queries = 0U;
}

/* Build a motion_state RECORD payload (opcode + u8 length already stripped)
 * with the generated writer. `include_generation` / `include_target` can omit
 * one half of the pair; `add_other` appends a known earlier field to check the
 * skip-safe walk; `pad` appends trailing garbage to test full-span refusal. */
static size_t build_record(uint8_t *out, size_t cap, bool include_generation, uint16_t generation,
                           bool include_target, int32_t target_q16, bool add_other, bool pad) {
    kdp_record_writer writer;
    size_t len;

    assert(kdp_record_begin_motion_state(&writer, out, cap) == (int)KDP_RECORD_OK);
    if (add_other) {
        assert(kdp_record_put_u8(&writer, KDP_RECORD_MOTION_STATE_ID_MOTION_SLOT, 0U) ==
               (int)KDP_RECORD_OK);
    }
    if (include_generation) {
        assert(kdp_record_put_u16(&writer,
                                  KDP_RECORD_MOTION_STATE_ID_MOTION_CURSOR_RESET_GENERATION,
                                  generation) == (int)KDP_RECORD_OK);
    }
    if (include_target) {
        assert(kdp_record_put_i32(&writer,
                                  KDP_RECORD_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16,
                                  target_q16) == (int)KDP_RECORD_OK);
    }
    len = kdp_record_len(&writer);
    if (pad && len + 3U <= cap) {
        out[len] = 0xFEU;
        out[len + 1U] = 1U;
        out[len + 2U] = 0x00U;
        len += 3U;
    }
    return len;
}

int main(void) {
    device_seek_sink_t sink;
    uint8_t record[128];
    size_t len;
    uint32_t position_ms = 0U;

    /* The generated table names ids 48 and 49 at their pinned widths. */
    assert(KDP_RECORD_MOTION_STATE_ID_MOTION_CURSOR_RESET_GENERATION == 48U);
    assert(KDP_RECORD_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16 == 49U);
    assert(kdp_record_motion_state(48U)->width == 2U);
    assert(kdp_record_motion_state(49U)->width == 4U);

    fakes_reset();
    device_seek_sink_reset(&sink);
    assert(!sink.observed && !sink.pending && sink.seeks == 0U);
    device_seek_sink_reset(NULL);
    assert(!device_seek_sink_observe(NULL, record, 0U));
    assert(!device_seek_sink_observe(&sink, NULL, 1U));
    assert(!device_seek_sink_take(NULL, 1000U, &position_ms));
    assert(!device_seek_sink_dispatch(NULL, 1000U));

    /* Generation 0 on the first observation is the baseline: no seek. */
    len = build_record(record, sizeof(record), true, 0U, true, 0, true, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(sink.observed && !sink.pending && sink.generation == 0U);
    assert(!device_seek_sink_take(&sink, s_duration_ms, &position_ms));
    /* Repeated identical records never seek again. */
    assert(device_seek_sink_observe(&sink, record, len));
    assert(device_seek_sink_observe(&sink, record, len));
    assert(!device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 0U);

    /* One accepted FF jump: generation 1, target 90 degrees. */
    len = build_record(record, sizeof(record), true, 1U, true, 90 << 16, true, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(sink.pending && sink.generation == 1U);
    assert(device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 1U && s_seek_positions[0] == 90000U);
    assert(sink.seeks == 1U && sink.last_seek_ms == 90000U && !sink.pending);
    /* Same presentation repeated: no duplicate seek. */
    assert(device_seek_sink_observe(&sink, record, len));
    assert(!device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 1U);

    /* u16 wrap 65535 -> 0 is a change, not a reset to baseline. */
    len = build_record(record, sizeof(record), true, 65535U, true, 180 << 16, false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 2U && s_seek_positions[1] == 180000U);
    len = build_record(record, sizeof(record), true, 0U, true, 270 << 16, false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 3U && s_seek_positions[2] == 270000U);

    /* Out-of-range targets clamp to the core's 0..359 degree range. */
    len = build_record(record, sizeof(record), true, 1U, true, -(5 << 16), false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 4U && s_seek_positions[3] == 0U);
    len = build_record(record, sizeof(record), true, 2U, true, 400 << 16, false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 5U && s_seek_positions[4] == 359000U);

    /* Unknown duration holds the pending generation: no invented zero seek. */
    len = build_record(record, sizeof(record), true, 3U, true, 45 << 16, false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(sink.pending);
    assert(!device_seek_sink_take(&sink, 0U, &position_ms));
    assert(!device_seek_sink_dispatch(&sink, 0U));
    assert(s_seek_calls == 5U && sink.pending);

    /* A malformed/truncated record does not consume the held generation. */
    assert(!device_seek_sink_observe(&sink, record, len - 1U));
    assert(!device_seek_sink_observe(&sink, record, 1U));
    assert(sink.pending && sink.generation == 3U);
    /* An empty well-formed record is accepted without consuming a notice. */
    assert(device_seek_sink_observe(&sink, NULL, 0U));
    assert(sink.pending);

    /* A partial pair is refused whole without changing generation or pending. */
    len = build_record(record, sizeof(record), true, 4U, false, 0, false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(sink.generation == 3U && sink.pending);
    len = build_record(record, sizeof(record), false, 0U, true, 10 << 16, false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(sink.generation == 3U && sink.pending);

    /* With known duration the HELD generation dispatches exactly once. */
    assert(device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 6U && s_seek_positions[5] == 45000U && !sink.pending);
    assert(!device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 6U);

    /* A refused audio_player_seek still consumes the generation (no retry loop). */
    len = build_record(record, sizeof(record), true, 5U, true, 120 << 16, false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    s_seek_result = false;
    assert(device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 7U && s_seek_positions[6] == 120000U && !sink.pending);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(!device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 7U);

    /* The sink never queries or mutates transport state. */
    assert(s_state_queries == 0U);
    assert(audio_player_state() == AUDIO_PLAYER_PAUSED);

    /* reset clears everything, and a non-zero first generation is an event. */
    device_seek_sink_reset(&sink);
    assert(!sink.observed && !sink.pending && sink.seeks == 0U && sink.last_seek_ms == 0U);
    len = build_record(record, sizeof(record), true, 7U, true, 30 << 16, false, false);
    assert(device_seek_sink_observe(&sink, record, len));
    assert(sink.pending);
    assert(device_seek_sink_dispatch(&sink, s_duration_ms));
    assert(s_seek_calls == 8U && s_seek_positions[7] == 30000U);

    printf("device_seek_sink: %u seeks from %u observed generations, "
           "0 transport-state calls\n",
           (unsigned)sink.seeks, (unsigned)sink.generation);
    return 0;
}
