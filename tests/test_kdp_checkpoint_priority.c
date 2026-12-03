/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP checkpoint priority: a live frame must NEVER supersede an in-flight
 * CHECKPOINT frame.
 *
 * Regression test for the live-mirror blocker where the client never synced
 * (presented 0, resync loop) even though the device completed frames. Root
 * cause: kdp_transport_submit() unconditionally supersedes an in-flight
 * frame (drop-stale), and a checkpoint can take ~40 chunks at a 247-byte MTU
 * while a live frame arrives every 33 ms — so the checkpoint was superseded
 * on its very next frame, every frame, and never drained. The client stayed
 * pre-sync forever.
 *
 * This test drives the exact sequence deterministically:
 *   1. request a resync so the next completed frame is a CHECKPOINT|RESYNC
 *   2. submit it and DO NOT drain it (transport is busy with the checkpoint)
 *   3. submit a live frame -> must be DROPPED, not supersede the checkpoint
 *   4. drain: the checkpoint must come out intact, then the next frame
 *   5. assert the checkpoint completed (not the live frame), and that the
 *      counter kdp_stream_frames_dropped_for_checkpoint() incremented.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kdp_protocol.h"
#include "kdp_stream.h"

#define TEST_MTU 247U

/* CHECKPOINT/RESYNC are a FONT_FACE op at the start of the payload, inside the
 * CRC - not header bits. The signal op is in chunk 0, so one chunk is enough
 * to identify the frame while the rest of it is still draining. */
static bool chunk_is_checkpoint(const uint8_t *chunk, size_t length) {
    if (length <= (size_t)KDP_CHUNK_HEADER_SIZE) {
        return false;
    }
    return (kdp_sync_flags_from_payload(chunk + KDP_CHUNK_HEADER_SIZE,
                                        length - (size_t)KDP_CHUNK_HEADER_SIZE) &
            (uint8_t)KDP_FONT_FLAG_CHECKPOINT) != 0U;
}

static void encode_frame(void) {
    kdp_encoder_t *encoder = kdp_stream_encoder();
    assert(encoder != NULL);
    (void)kdp_encode_clear(encoder, 0x0000U);
    (void)kdp_encode_rect(encoder, 0, 0, 20, 20, 0xFFFFU);
    (void)kdp_encode_end_frame(encoder);
}

int main(void) {
    uint8_t chunk[KDP_CHUNK_HEADER_SIZE + 256];
    size_t length = 0U;

    kdp_stream_init(TEST_MTU);

    /* A few live frames to populate history + arm the interval. */
    for (int i = 0; i < 3; ++i) {
        assert(kdp_stream_begin_frame(0x0000U));
        encode_frame();
        assert(kdp_stream_end_frame());
        /* drain fully between live frames */
        while (kdp_stream_pending()) {
            assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
        }
    }
    assert(kdp_stream_frames_dropped_for_checkpoint() == 0U);

    /* 1. Arm a resync checkpoint. */
    kdp_stream_request_resync();
    assert(kdp_stream_begin_frame(0x0000U));
    encode_frame();
    assert(kdp_stream_end_frame());

    /* The checkpoint is now in flight. Do NOT drain it. */
    assert(kdp_stream_pending());
    const uint32_t cp_drops_before = kdp_stream_frames_dropped_for_checkpoint();

    /* 2. Submit live frames while the checkpoint is still in flight. These
     * MUST be dropped (end_frame returns false = nothing submitted) rather
     * than superseding the in-flight checkpoint. */
    for (int i = 0; i < 3; ++i) {
        assert(kdp_stream_begin_frame(0x0000U));
        encode_frame();
        /* Live frame while a checkpoint drains: dropped for priority. */
        assert(!kdp_stream_end_frame());
    }

    /* 3. The live frames must have been dropped for checkpoint priority, and
     * the checkpoint must STILL be the frame in flight (not superseded). */
    assert(kdp_stream_frames_dropped_for_checkpoint() > cp_drops_before);
    assert(kdp_stream_pending());

    /* 4. Drain: the first completed frame must be the checkpoint. */
    bool saw_checkpoint = false;
    while (kdp_stream_pending()) {
        assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
        assert(length >= KDP_CHUNK_HEADER_SIZE);
        if (chunk_is_checkpoint(chunk, length)) {
            saw_checkpoint = true;
        }
    }
    assert(saw_checkpoint);

    /* 5. After the checkpoint drains, live frames flow again. */
    assert(kdp_stream_begin_frame(0x0000U));
    encode_frame();
    assert(kdp_stream_end_frame());
    assert(kdp_stream_pending());
    while (kdp_stream_pending()) {
        assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
    }

    printf("kdp_checkpoint_priority: all tests passed "
           "(cp-drop=%u)\n",
           (unsigned)kdp_stream_frames_dropped_for_checkpoint());
    return 0;
}
