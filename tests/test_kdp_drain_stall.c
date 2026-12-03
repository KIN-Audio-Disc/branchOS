/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP drain watchdog: an undrained frame must never block the stream forever.
 *
 * "A live frame must NEVER supersede an in-flight checkpoint"
 * (test_kdp_checkpoint_priority.c) is correct while the checkpoint is being
 * sent, and a trap when nothing is sending it. Nothing pumps
 * kdp_stream_next_chunk() except the GATT notify callback, so with no
 * subscriber the connect checkpoint stays in flight forever and EVERY frame
 * the device draws is dropped in its favour. Measured on hardware:
 *
 *   [INFO] frame 660: kdp drop 0 / complete 0 / cp-drop 567, ble conn 0
 *   [INFO] frame 690: kdp drop 0 / complete 0 / cp-drop 597, ble conn 0
 *
 * cp-drop climbing by exactly 30 per second — one per rendered frame, without
 * a single exception — from four seconds after boot, unbounded.
 *
 * The dropped pixels are not the damage; nobody is watching. The damage is
 * that history_record() only runs for frames that are actually submitted, so a
 * stream jammed this way STOPS RECORDING HISTORY, and the checkpoint a client
 * eventually receives replays state frozen at the moment of the jam instead of
 * anything recent. The mirror connects and shows a stale screen.
 *
 * These tests pin the rule that resolves it: a frame nobody is draining is a
 * blockage, not an in-flight frame, and gets abandoned so live frames (and
 * history) resume.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kdp_protocol.h"
#include "kdp_stream.h"

#define TEST_MTU 247U
/* Comfortably past KDP_STREAM_DRAIN_STALL_FRAMES (30). */
#define STALL_FRAMES 200

static void encode_frame(uint16_t colour) {
    kdp_encoder_t *encoder = kdp_stream_encoder();
    assert(encoder != NULL);
    (void)kdp_encode_clear(encoder, 0x0000U);
    (void)kdp_encode_rect(encoder, 0, 0, 20, 20, colour);
    (void)kdp_encode_end_frame(encoder);
}

/* Render one frame and submit it, WITHOUT draining any chunk — exactly what
 * the device does when no client is subscribed. */
static void frame_without_draining(uint16_t colour) {
    if (kdp_stream_begin_frame(0x0000U)) {
        encode_frame(colour);
        (void)kdp_stream_end_frame();
    }
}

/* The recovery signal is the first op of a checkpoint frame's payload. Only
 * chunk 0 carries it; later chunks of the same frame inherit the decision in
 * a receiver. This helper keeps the tests on the wire, not on a header bit. */
static bool chunk_is_checkpoint(const uint8_t *chunk, size_t length) {
    if (length <= (size_t)KDP_CHUNK_HEADER_SIZE) {
        return false;
    }
    return (kdp_sync_flags_from_payload(chunk + KDP_CHUNK_HEADER_SIZE,
                                        length - (size_t)KDP_CHUNK_HEADER_SIZE) &
            (uint8_t)KDP_FONT_FLAG_CHECKPOINT) != 0U;
}

static void drain_all(void) {
    uint8_t chunk[KDP_CHUNK_HEADER_SIZE + 256];
    size_t length = 0U;
    while (kdp_stream_pending()) {
        assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
    }
}

/*
 * The regression. With nothing draining, the stream must not spend the rest of
 * its life dropping every frame for a checkpoint that cannot go anywhere.
 */
static void test_undrained_checkpoint_does_not_block_forever(void) {
    /* The device sequence: CONNECTED arms a checkpoint (kdp_stream_set_mtu),
     * and then the client takes several seconds to enable notifications — or
     * never does, because the connection fails during discovery. Nothing
     * drains, so the checkpoint must not hold the stream hostage. */
    kdp_stream_init(TEST_MTU);
    kdp_stream_set_mtu(TEST_MTU);

    for (int i = 0; i < STALL_FRAMES; ++i) {
        frame_without_draining((uint16_t)i);
    }

    /* Before the fix this was every frame, forever: cp-drop climbing by one
     * per rendered frame with complete stuck at 0. The watchdog bounds it at
     * roughly the stall threshold. */
    const uint32_t dropped = kdp_stream_frames_dropped_for_checkpoint();
    assert(dropped < (uint32_t)STALL_FRAMES / 2U);

    /* And the blockage was abandoned rather than left in flight. */
    assert(kdp_stream_frames_abandoned_undrained() > 0U);
}

/*
 * The complementary half: with nobody draining, a PERIODIC checkpoint should
 * never be scheduled in the first place. It cannot be delivered and it costs
 * every live frame behind it, so the cheapest fix is not to create it.
 */
static void test_no_periodic_checkpoint_into_a_stream_nobody_reads(void) {
    kdp_stream_init(TEST_MTU);

    /* Well past KDP_CHECKPOINT_INTERVAL (90) with no drain at all. */
    for (int i = 0; i < 400; ++i) {
        frame_without_draining((uint16_t)i);
    }

    /* No checkpoint was ever queued, so nothing was ever dropped for one. */
    assert(kdp_stream_frames_dropped_for_checkpoint() == 0U);
}

/*
 * The point of unblocking: history has to keep advancing, or the checkpoint a
 * client eventually gets replays state frozen at the jam.
 */
static void test_history_keeps_recording_while_nobody_drains(void) {
    kdp_stream_init(TEST_MTU);

    for (int i = 0; i < STALL_FRAMES; ++i) {
        frame_without_draining(0x1234U);
    }

    /* A client arrives: connect resets the transport and arms a checkpoint. */
    kdp_stream_set_mtu(TEST_MTU);
    frame_without_draining(0x4321U);

    /* The checkpoint must be non-trivial — it replays recorded history. A
     * stream that stopped recording produces a checkpoint carrying only the
     * current frame, which is how the mirror came up showing stale content. */
    size_t checkpoint_bytes = 0U;
    uint8_t chunk[KDP_CHUNK_HEADER_SIZE + 256];
    size_t length = 0U;
    bool saw_checkpoint = false;
    while (kdp_stream_pending()) {
        assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
        if (chunk_is_checkpoint(chunk, length)) {
            saw_checkpoint = true;
            checkpoint_bytes += length - (size_t)KDP_CHUNK_HEADER_SIZE;
        }
    }
    assert(saw_checkpoint);
    /* Several frames' worth of replayed ops, not a single frame's. */
    assert(checkpoint_bytes > 200U);
}

/*
 * The watchdog must not disturb a stream that IS being drained: a checkpoint
 * mid-flight still wins over live frames, which is the rule
 * test_kdp_checkpoint_priority.c exists to protect.
 */
static void test_a_draining_checkpoint_is_still_protected(void) {
    /* The 23-byte ATT minimum, deliberately: at TEST_MTU a checkpoint this
     * small fits in ONE chunk, so a single read drains it completely and there
     * is no "in flight" state left to protect. The device's checkpoints are
     * ~9 KiB and span ~39 chunks; the small MTU reproduces that shape without
     * needing a realistic frame. */
    kdp_stream_init(23U);
    drain_all();

    for (int i = 0; i < 5; ++i) {
        frame_without_draining((uint16_t)i);
        drain_all();
    }

    kdp_stream_request_resync();
    frame_without_draining(0xAAAAU);

    /* Take ONE chunk: the checkpoint is genuinely in flight and progressing. */
    uint8_t chunk[KDP_CHUNK_HEADER_SIZE + 256];
    size_t length = 0U;
    assert(kdp_stream_pending());
    assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
    assert(chunk_is_checkpoint(chunk, length));
    const uint8_t checkpoint_seq = chunk[1];

    const uint32_t before = kdp_stream_frames_dropped_for_checkpoint();
    const uint32_t abandoned_before = kdp_stream_frames_abandoned_undrained();

    /* A live frame arrives while it drains: it must be dropped, not promoted,
     * and the checkpoint must not be abandoned. */
    frame_without_draining(0xBBBBU);
    assert(kdp_stream_frames_dropped_for_checkpoint() == before + 1U);
    assert(kdp_stream_frames_abandoned_undrained() == abandoned_before);

    /* The rest of the checkpoint is still there, intact. The signal op was
     * in chunk 0 (already consumed), so continuity is proved by the frame's
     * own seq, in-order indexes and dialect-clear header bytes. */
    bool still_checkpoint = kdp_stream_pending();
    uint8_t expected_index = 1U;
    while (kdp_stream_pending()) {
        assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
        still_checkpoint = still_checkpoint && chunk[1] == checkpoint_seq &&
                           chunk[2] == expected_index && chunk[4] == 0U;
        expected_index++;
    }
    assert(still_checkpoint);
}

/*
 * When a subscriber does appear, it must get a checkpoint. Resuming the drain
 * is exactly the moment a client exists to receive one, so the watchdog owes
 * it a checkpoint rather than dropping straight into live frames it cannot
 * interpret.
 */
static void test_a_checkpoint_follows_the_resumed_drain(void) {
    kdp_stream_init(TEST_MTU);
    kdp_stream_set_mtu(TEST_MTU); /* connect: arms a checkpoint nobody drains */

    for (int i = 0; i < STALL_FRAMES; ++i) {
        frame_without_draining((uint16_t)i);
    }
    assert(kdp_stream_frames_abandoned_undrained() > 0U);

    /* Someone starts taking chunks. */
    uint8_t chunk[KDP_CHUNK_HEADER_SIZE + 256];
    size_t length = 0U;
    bool saw_checkpoint = false;
    for (int i = 0; i < 40 && !saw_checkpoint; ++i) {
        while (kdp_stream_pending()) {
            assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
            if (chunk_is_checkpoint(chunk, length)) {
                saw_checkpoint = true;
            }
        }
        frame_without_draining(0x0F0FU);
    }
    assert(saw_checkpoint);
}

int main(void) {
    test_undrained_checkpoint_does_not_block_forever();
    test_no_periodic_checkpoint_into_a_stream_nobody_reads();
    test_history_keeps_recording_while_nobody_drains();
    test_a_draining_checkpoint_is_still_protected();
    test_a_checkpoint_follows_the_resumed_drain();
    printf("kdp drain stall: 5 tests passed\n");
    return 0;
}
