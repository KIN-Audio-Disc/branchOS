/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Transport tests.
 *
 * The behaviour worth pinning down is what happens under pressure: that a slow
 * link costs frames rather than latency, that an abandoned frame cannot bleed
 * into the next one, and that a malformed frame cannot disturb a good one.
 *
 * Ported to the v2 wire (docs/KDP_V2.md §3.1): the chunk header is six bytes
 * (version, frame_seq, chunk_index, chunk_count, flags, reserved), submit()
 * takes a KDP_CHUNK_FLAG_* set that rides every chunk of the frame, and a
 * checkpoint frame stamps CHECKPOINT on every one of its chunks.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kdp_transport.h"

#define CHUNK_BUFFER 64U

static void fill(uint8_t *buffer, size_t length, uint8_t seed) {
    for (size_t i = 0U; i < length; ++i) {
        buffer[i] = (uint8_t)(seed + (uint8_t)i);
    }
}

static void test_single_chunk_frame_is_final_immediately(void) {
    kdp_transport_t transport;
    uint8_t frame[8];
    uint8_t chunk[CHUNK_BUFFER];
    size_t length = 0U;

    fill(frame, sizeof frame, 1U);
    kdp_transport_init(&transport, 32U);
    assert(kdp_transport_submit(&transport, frame, sizeof frame, 0U));
    assert(kdp_transport_busy(&transport));

    assert(kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));
    assert(length == KDP_CHUNK_HEADER_SIZE + sizeof frame);
    assert(chunk[0] == (uint8_t)KDP_VERSION); /* v2 wire version */
    assert(chunk[2] == 0U);                   /* chunk_index */
    assert(chunk[3] == 1U);                   /* chunk_count, one chunk */
    assert(chunk[4] == 0U);                   /* flags: live frame is flag-clear */
    assert(chunk[2] + 1U == chunk[3]);        /* completeness: no FINAL bit exists */
    assert(chunk[5] == 0U);                   /* reserved */
    assert(memcmp(&chunk[KDP_CHUNK_HEADER_SIZE], frame, sizeof frame) == 0);

    assert(!kdp_transport_busy(&transport));
    assert(!kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));
    assert(transport.frames_completed == 1U);
    assert(transport.frames_dropped == 0U);
}

static void test_multi_chunk_frame_reassembles_in_order(void) {
    kdp_transport_t transport;
    uint8_t frame[100];
    uint8_t chunk[CHUNK_BUFFER];
    uint8_t rebuilt[sizeof frame];
    size_t rebuilt_length = 0U;
    size_t length = 0U;
    uint8_t expected_index = 0U;
    uint8_t seq = 0U;
    bool seen_final = false;

    fill(frame, sizeof frame, 7U);
    kdp_transport_init(&transport, 30U); /* -> 4 chunks */
    assert(kdp_transport_chunks_required(&transport, sizeof frame) == 4U);
    assert(kdp_transport_submit(&transport, frame, sizeof frame, 0U));

    while (kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length)) {
        if (expected_index == 0U) {
            seq = chunk[1];
        }
        assert(chunk[0] == (uint8_t)KDP_VERSION); /* one version on the wire */
        assert(chunk[1] == seq);                  /* one frame, one seq */
        assert(chunk[2] == expected_index);
        assert(chunk[3] == 4U);
        assert(chunk[5] == 0U); /* reserved */
        assert(chunk[4] == 0U); /* a live frame's dialect bit is clear */
        memcpy(&rebuilt[rebuilt_length], &chunk[KDP_CHUNK_HEADER_SIZE],
               length - KDP_CHUNK_HEADER_SIZE);
        rebuilt_length += length - KDP_CHUNK_HEADER_SIZE;
        expected_index++;
        seen_final = (chunk[2] + 1U == chunk[3]);
    }

    assert(seen_final);
    assert(expected_index == 4U);
    assert(rebuilt_length == sizeof frame);
    assert(memcmp(rebuilt, frame, sizeof frame) == 0);
}

/*
 * The core latency property: submitting while busy abandons the older frame
 * instead of queueing it, and the new frame starts at chunk 0 under a fresh
 * sequence number so a client can tell the two apart.
 */
static void test_submit_while_busy_drops_the_stale_frame(void) {
    kdp_transport_t transport;
    uint8_t old_frame[100];
    uint8_t new_frame[40];
    uint8_t chunk[CHUNK_BUFFER];
    size_t length = 0U;
    uint8_t old_seq;

    fill(old_frame, sizeof old_frame, 0x10U);
    fill(new_frame, sizeof new_frame, 0x80U);

    kdp_transport_init(&transport, 30U);
    assert(kdp_transport_submit(&transport, old_frame, sizeof old_frame, 0U));
    assert(kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));
    old_seq = chunk[1];
    assert(kdp_transport_busy(&transport));

    assert(kdp_transport_submit(&transport, new_frame, sizeof new_frame, 0U));
    assert(transport.frames_dropped == 1U);

    assert(kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));
    assert(chunk[0] == (uint8_t)KDP_VERSION);
    assert(chunk[1] != old_seq); /* new frame, new seq -> client discards partial */
    assert(chunk[2] == 0U);      /* restarts at chunk 0, no bleed-through */
    assert(chunk[3] == 2U);
    assert(memcmp(&chunk[KDP_CHUNK_HEADER_SIZE], new_frame, 30U) == 0);

    /* The abandoned frame's remaining chunks are never emitted. */
    assert(kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));
    assert(chunk[4] == 0U);            /* still flag-clear */
    assert(chunk[2] + 1U == chunk[3]); /* and this is the last chunk */
    assert(!kdp_transport_busy(&transport));
    assert(transport.frames_completed == 1U);
}

static void test_bounded_latency_under_a_slow_link(void) {
    kdp_transport_t transport;
    uint8_t frames[8][60];
    uint8_t chunk[CHUNK_BUFFER];
    size_t length = 0U;

    kdp_transport_init(&transport, 20U); /* 3 chunks per frame */
    for (unsigned int i = 0U; i < 8U; ++i) {
        fill(frames[i], sizeof frames[i], (uint8_t)(i * 16U));
    }

    /* Renderer produces 8 frames; link drains one chunk per frame time. */
    for (unsigned int i = 0U; i < 8U; ++i) {
        (void)kdp_transport_submit(&transport, frames[i], sizeof frames[i], 0U);
        (void)kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length);
    }

    /* Whatever is in flight must be the newest frame, never an older one. */
    assert(memcmp(&chunk[KDP_CHUNK_HEADER_SIZE], frames[7], 20U) == 0);
    assert(transport.frames_submitted == 8U);
    assert(transport.frames_dropped == 7U);
}

static void test_malformed_frames_cannot_disturb_one_in_flight(void) {
    kdp_transport_t transport;
    uint8_t frame[40];
    uint8_t chunk[CHUNK_BUFFER];
    size_t length = 0U;

    fill(frame, sizeof frame, 3U);
    kdp_transport_init(&transport, 20U);
    assert(kdp_transport_submit(&transport, frame, sizeof frame, 0U));
    assert(kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));

    /* Empty, NULL and oversized submissions are all rejected outright. */
    assert(!kdp_transport_submit(&transport, frame, 0U, 0U));
    assert(!kdp_transport_submit(&transport, NULL, 10U, 0U));
    assert(
        !kdp_transport_submit(&transport, frame, (size_t)KDP_MAX_CHUNKS_PER_FRAME * 20U + 1U, 0U));
    assert(transport.frames_rejected == 3U);
    assert(transport.frames_dropped == 0U);

    /* The good frame is still going out untouched. */
    assert(kdp_transport_busy(&transport));
    assert(kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));
    assert(chunk[4] == 0U);            /* flag-clear dialect */
    assert(chunk[2] + 1U == chunk[3]); /* last chunk of the frame */
    assert(memcmp(&chunk[KDP_CHUNK_HEADER_SIZE], &frame[20], 20U) == 0);
}

static void test_output_buffer_smaller_than_mtu_is_refused(void) {
    kdp_transport_t transport;
    uint8_t frame[64];
    uint8_t chunk[16];
    uint8_t full[256];
    size_t length = 0U;

    fill(frame, sizeof frame, 1U);
    kdp_transport_init(&transport, 200U); /* claims one chunk... */
    assert(kdp_transport_submit(&transport, frame, sizeof frame, 0U));

    /* ...so a 16-byte buffer cannot take it. Emitting clipped 12-byte
     * payloads would need six chunks while the header claims one, with
     * chunk_index running past chunk_count. Refuse and leave the frame
     * untouched so the caller can retry with an MTU-sized buffer. */
    assert(!kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));
    assert(kdp_transport_busy(&transport));

    /* Too small to hold a header plus a byte is refused rather than truncated. */
    assert(!kdp_transport_next_chunk(&transport, chunk, KDP_CHUNK_HEADER_SIZE, &length));

    /* The frame still goes out intact once the caller offers enough room. */
    assert(kdp_transport_next_chunk(&transport, full, sizeof full, &length));
    assert(length == KDP_CHUNK_HEADER_SIZE + sizeof frame);
    assert(full[0] == (uint8_t)KDP_VERSION);
    assert(full[2] == 0U);           /* chunk_index */
    assert(full[3] == 1U);           /* chunk_count */
    assert(full[4] == 0U);           /* flags: flag-clear live frame */
    assert(full[2] + 1U == full[3]); /* completeness */
    assert(memcmp(&full[KDP_CHUNK_HEADER_SIZE], frame, sizeof frame) == 0);
    assert(!kdp_transport_busy(&transport));
}

/* Regression test: the header's chunk_count must always equal the real chunk
 * count. Against the old accounting an undersized `out` buffer silently
 * clipped the payload, so a 4-chunk frame went out as 9 chunks with
 * chunk_index running past chunk_count; now the short buffer is refused. */
static void test_undersized_buffer_never_splits_a_frame(void) {
    kdp_transport_t transport;
    uint8_t frame[100];
    uint8_t small[16];
    uint8_t chunk[CHUNK_BUFFER];
    uint8_t rebuilt[sizeof frame];
    size_t rebuilt_length = 0U;
    size_t length = 0U;
    uint8_t expected_index = 0U;
    bool seen_final = false;

    fill(frame, sizeof frame, 9U);
    kdp_transport_init(&transport, 30U); /* -> 4 chunks */
    assert(kdp_transport_submit(&transport, frame, sizeof frame, 0U));

    /* 12 bytes of room cannot hold a 30-byte payload with 100 bytes to go. */
    assert(!kdp_transport_next_chunk(&transport, small, sizeof small, &length));
    assert(kdp_transport_busy(&transport));

    /* With MTU-sized buffers every index stays below the header count and
     * the last claimed chunk is the one where chunk_index + 1 == chunk_count. */
    while (kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length)) {
        assert(chunk[2] == expected_index);
        assert(chunk[2] < chunk[3]);
        assert(chunk[3] == 4U);
        assert(chunk[4] == 0U); /* every live chunk is dialect-clear */
        memcpy(&rebuilt[rebuilt_length], &chunk[KDP_CHUNK_HEADER_SIZE],
               length - KDP_CHUNK_HEADER_SIZE);
        rebuilt_length += length - KDP_CHUNK_HEADER_SIZE;
        expected_index++;
        if (chunk[2] + 1U == chunk[3]) {
            assert(!seen_final);
            seen_final = true;
        } else {
            assert(!seen_final);
        }
    }

    assert(seen_final);
    assert(expected_index == 4U);
    assert(rebuilt_length == sizeof frame);
    assert(memcmp(rebuilt, frame, sizeof frame) == 0);
}

static void test_short_tail_fits_a_small_buffer(void) {
    kdp_transport_t transport;
    uint8_t frame[8];
    uint8_t chunk[16];
    size_t length = 0U;

    fill(frame, sizeof frame, 2U);
    kdp_transport_init(&transport, 32U); /* one chunk */
    assert(kdp_transport_submit(&transport, frame, sizeof frame, 0U));

    /* Only 8 bytes remain and they fit the 12-byte room, so this is still
     * the single claimed chunk - no split, no refusal. */
    assert(kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));
    assert(length == KDP_CHUNK_HEADER_SIZE + sizeof frame);
    assert(chunk[2] == 0U); /* chunk_index */
    assert(chunk[3] == 1U); /* chunk_count */
    assert(chunk[4] == 0U); /* flags: flag-clear live frame */
    assert(chunk[2] + 1U == chunk[3]);
    assert(!kdp_transport_busy(&transport));
}

static void test_abort_counts_a_drop_and_clears_the_frame(void) {
    kdp_transport_t transport;
    uint8_t frame[40];
    uint8_t chunk[CHUNK_BUFFER];
    size_t length = 0U;

    fill(frame, sizeof frame, 5U);
    kdp_transport_init(&transport, 20U);
    assert(kdp_transport_submit(&transport, frame, sizeof frame, 0U));
    assert(kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));

    kdp_transport_abort(&transport);
    assert(!kdp_transport_busy(&transport));
    assert(transport.frames_dropped == 1U);
    assert(!kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length));

    kdp_transport_abort(&transport); /* idempotent when idle */
    assert(transport.frames_dropped == 1U);
}

/*
 * The v2 recovery contract (KDP_V2.md §3.1): the flags byte passed to submit
 * rides every chunk of the frame, so a checkpoint frame is recognisable from
 * its first chunk and a client can start applying it before it has fully
 * arrived. A live frame must never carry the checkpoint flag.
 */
static void test_checkpoint_flags_propagate_to_every_chunk(void) {
    kdp_transport_t transport;
    uint8_t frame[100];
    uint8_t chunk[CHUNK_BUFFER];
    size_t length = 0U;
    unsigned int chunks_seen = 0U;
    bool seen_final = false;

    fill(frame, sizeof frame, 0x40U);
    kdp_transport_init(&transport, 30U); /* -> 4 chunks */

    /* A live frame carries no checkpoint flag on any chunk. */
    assert(kdp_transport_submit(&transport, frame, sizeof frame, 0U));
    while (kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length)) {
        assert((chunk[4] & KDP_CHUNK_FLAG_CHECKPOINT) == 0U);
        chunks_seen++;
    }
    assert(chunks_seen == 4U);

    /* A checkpoint frame stamps CHECKPOINT on every chunk, including the
     * last one; completeness is chunk_index + 1 == chunk_count, never a bit. */
    chunks_seen = 0U;
    seen_final = false;
    assert(kdp_transport_submit(&transport, frame, sizeof frame, KDP_CHUNK_FLAG_CHECKPOINT));
    while (kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length)) {
        assert((chunk[4] & KDP_CHUNK_FLAG_CHECKPOINT) != 0U);
        assert((chunk[4] & KDP_CHUNK_FLAG_RESYNC) == 0U);
        if (chunk[2] + 1U == chunk[3]) {
            seen_final = true;
            assert((chunk[4] & KDP_CHUNK_FLAG_CHECKPOINT) != 0U); /* rides the last chunk */
        }
        chunks_seen++;
    }
    assert(chunks_seen == 4U);
    assert(seen_final);

    /* RESYNC may be OR'd in alongside CHECKPOINT; it must ride every chunk. */
    chunks_seen = 0U;
    seen_final = false;
    assert(kdp_transport_submit(&transport, frame, sizeof frame,
                                (uint8_t)(KDP_CHUNK_FLAG_CHECKPOINT | KDP_CHUNK_FLAG_RESYNC)));
    while (kdp_transport_next_chunk(&transport, chunk, sizeof chunk, &length)) {
        assert((chunk[4] & KDP_CHUNK_FLAG_CHECKPOINT) != 0U);
        assert((chunk[4] & KDP_CHUNK_FLAG_RESYNC) != 0U);
        if (chunk[2] + 1U == chunk[3]) {
            seen_final = true;
        }
        chunks_seen++;
    }
    assert(chunks_seen == 4U);
    assert(seen_final);
    assert(transport.frames_completed == 3U);
    assert(transport.frames_dropped == 0U);
}

int main(void) {
    test_single_chunk_frame_is_final_immediately();
    test_multi_chunk_frame_reassembles_in_order();
    test_submit_while_busy_drops_the_stale_frame();
    test_bounded_latency_under_a_slow_link();
    test_malformed_frames_cannot_disturb_one_in_flight();
    test_output_buffer_smaller_than_mtu_is_refused();
    test_undersized_buffer_never_splits_a_frame();
    test_short_tail_fits_a_small_buffer();
    test_abort_counts_a_drop_and_clears_the_frame();
    test_checkpoint_flags_propagate_to_every_chunk();
    printf("kdp_transport: all tests passed\n");
    return 0;
}
