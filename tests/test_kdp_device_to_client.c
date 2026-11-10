/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP end-to-end: the REAL device stream driven into the REAL mirror client.
 *
 * Every other KDP test exercises one side. test_kdp_v2_client_resource feeds
 * the client hand-written chunks; test_kdp_checkpoint_priority drives the
 * device and inspects the transport. Nothing ran the device's own encoder,
 * transport and checkpoint scheduler into the client's reassembly and stale
 * gate for long enough to cross a protocol boundary — which is exactly where
 * the live mirror kept dying:
 *
 *   "presented stopped at 246, chunks climbing, synced=yes, incomplete=0,
 *    resync=0" — and nothing recovers it, ever.
 *
 * frame_seq is uint8_t (kdp_transport.c begin_frame) and wraps 255 -> 0 after
 * 256 submitted frames. Any client-side ordering rule that is not wrap-aware
 * turns the wrap into a permanent stall, and because the stall is silent
 * (no incomplete frames, no CRC errors, no resync) every counter says
 * "healthy" while the mirror is frozen. 246 is not a coincidence: it is 256
 * seq values minus the handful consumed before the first checkpoint synced
 * the client.
 *
 * These tests run the full loop for well over the wrap and assert the mirror
 * is still presenting on the other side, plus the two ways the device's seq
 * can legitimately jump backwards under the client (an MTU change and a
 * reconnect both re-init the transport).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kdp_protocol.h"
#include "kdp_stream.h"
#include "kdp_uplink.h"
#include "kdp_v2_client.h"

#define TEST_MTU 247U
/* Comfortably past the 256-frame wrap, so a stall cannot hide behind it. */
#define TEST_FRAMES 900

static kdp_v2_client_t g_client;

/* One frame of device-side drawing. kdp_stream_end_frame() appends END_FRAME
 * and the CRC itself, so the encoder must not. */
static void encode_frame(uint16_t colour) {
    kdp_encoder_t *encoder = kdp_stream_encoder();
    assert(encoder != NULL);
    (void)kdp_encode_rect(encoder, 10, 10, 40, 40, colour);
}

/*
 * Drain everything the transport has and feed each chunk to the client
 * exactly as the BLE notify path plus the bridge would. Returns the number of
 * chunks fed.
 */
static int pump(kdp_v2_client_t *client) {
    uint8_t chunk[KDP_CHUNK_HEADER_SIZE + TEST_MTU];
    size_t length = 0U;
    int fed = 0;

    while (kdp_stream_pending()) {
        assert(kdp_stream_next_chunk(chunk, sizeof(chunk), &length));
        (void)kdp_v2_client_feed_chunk(client, chunk, length);
        fed++;
    }
    return fed;
}

/* Produce one frame on the device and deliver it, honouring the device's
 * checkpoint priority (end_frame returns false when the frame was dropped so
 * an in-flight checkpoint can finish draining). */
static void frame_through(kdp_v2_client_t *client, uint16_t colour) {
    if (kdp_stream_begin_frame(0x0000U)) {
        encode_frame(colour);
        (void)kdp_stream_end_frame();
    }
    (void)pump(client);
}

/*
 * The regression: run past the frame_seq wrap and require the mirror to keep
 * presenting. A non-wrap-aware stale gate pins last_completed_seq at 255 and
 * every later frame compares as "not newer" forever.
 */
static void test_survives_frame_seq_wrap(void) {
    kdp_stream_init(TEST_MTU);
    kdp_v2_client_init(&g_client);

    uint64_t presented_at_wrap = 0U;
    for (int i = 0; i < TEST_FRAMES; ++i) {
        frame_through(&g_client, (uint16_t)(i & 0xFFFFU));
        /* Around the first wrap (256 submitted frames), snapshot progress. */
        if (i == 300) {
            presented_at_wrap = kdp_v2_client_stats(&g_client)->frames_presented;
        }
    }

    const kdp_v2_stats_t *s = kdp_v2_client_stats(&g_client);

    /* Synced via the device's own connect checkpoint — no force_sync here. */
    assert(kdp_v2_client_synced(&g_client));
    /* The mirror is still alive well past the wrap: presentation kept going
     * after the snapshot, which is precisely what the stall killed. */
    assert(presented_at_wrap > 0U);
    assert(s->frames_presented > presented_at_wrap);
    /* And it presented a substantial share of what the device shipped. The
     * device drops live frames while a checkpoint drains, so this is not 1:1;
     * the point is that it is not FROZEN. */
    assert(s->frames_presented > (uint64_t)(TEST_FRAMES / 4));
    /* No silent corruption on the way. */
    assert(s->frames_crc_mismatch == 0U);
    assert(s->bad_inputs == 0U);
}

/*
 * The device restarts frame_seq at 0 whenever the transport is re-initialised
 * — kdp_stream_set_mtu() does exactly that, and the BLE host calls it on
 * CONNECTED and again on MTU_UPDATED. The client's last_completed_seq does not
 * reset with it, so the sequence legitimately jumps BACKWARDS mid-session.
 * The mirror must recover promptly rather than dropping everything as stale
 * until the device catches back up.
 */
static void test_recovers_when_device_seq_restarts(void) {
    kdp_stream_init(TEST_MTU);
    kdp_v2_client_init(&g_client);

    /* Run far enough that last_completed_seq is a large value. */
    for (int i = 0; i < 200; ++i) {
        frame_through(&g_client, 0x1234U);
    }
    assert(kdp_v2_client_synced(&g_client));
    const uint64_t before = kdp_v2_client_stats(&g_client)->frames_presented;
    assert(before > 0U);

    /* The MTU update mid-session: device seq goes back to 0. */
    kdp_stream_set_mtu(TEST_MTU);

    /* A handful of frames must be enough to be presenting again. Ten frames
     * is well inside one checkpoint interval, so this fails loudly if the
     * client sits out the whole seq range it has already seen. */
    for (int i = 0; i < 10; ++i) {
        frame_through(&g_client, 0x4321U);
    }
    const uint64_t after = kdp_v2_client_stats(&g_client)->frames_presented;
    assert(after > before);
}

/*
 * A CHECKPOINT is absolute state and is the client's ONLY recovery path. It
 * must never be discarded by the sequence-ordering rule: if the client's idea
 * of "newest" is ahead of the device for any reason, dropping the checkpoint
 * throws away the very frame that would resynchronise the two. Drive a
 * backwards seq jump and require the checkpoint to land.
 */
static void test_checkpoint_is_never_dropped_as_stale(void) {
    kdp_stream_init(TEST_MTU);
    kdp_v2_client_init(&g_client);

    for (int i = 0; i < 120; ++i) {
        frame_through(&g_client, 0x0F0FU);
    }
    const uint64_t checkpoints_before = kdp_v2_client_stats(&g_client)->checkpoints_rendered;
    assert(checkpoints_before > 0U);

    /* Restart the device's seq, then ask for a resync checkpoint straight
     * away: its seq is tiny while the client's last_completed_seq is ~120. */
    kdp_stream_set_mtu(TEST_MTU);
    kdp_stream_request_resync();
    frame_through(&g_client, 0x00FFU);

    assert(kdp_v2_client_stats(&g_client)->checkpoints_rendered > checkpoints_before);
    assert(kdp_v2_client_synced(&g_client));
}

/*
 * The two ends must divide the encoder position by the SAME number, or their
 * dials turn at different ratios for the same input. The device advertises
 * KDP_UPLINK_DESC_ENCODER_RESOLUTION in INPUT_DESC; the client has to seed
 * itself with the identical value, because a client that has not yet seen the
 * descriptor still renders a dial.
 *
 * This is the regression for a desktop dial that turned 64x slower than the
 * device's ring: the client defaulted its resolution to 1024 while the device
 * used 16, so until INPUT_DESC landed (and forever if it was ever missed) the
 * same position produced two completely different angles.
 */
static void test_encoder_resolution_matches_the_device(void) {
    kdp_v2_client_init(&g_client);

    /* The seeded default is the device's constant — not a placeholder.
     * Both sides are compile-time constants, so pin it at build time. */
    _Static_assert(KDP_V2_ENCODER_RESOLUTION_DEFAULT == KDP_UPLINK_DESC_ENCODER_RESOLUTION,
                   "client default must equal the wire descriptor constant");
    assert(kdp_v2_client_input_resolution(&g_client) == KDP_UPLINK_DESC_ENCODER_RESOLUTION);

    /* And a real INPUT_DESC over the wire agrees with it rather than changing
     * it — i.e. the descriptor confirms the default instead of repairing it. */
    kdp_stream_init(TEST_MTU);
    assert(kdp_stream_begin_frame(0x0000U));
    {
        kdp_encoder_t *encoder = kdp_stream_encoder();
        uint8_t desc[5];
        assert(encoder != NULL);
        assert(kdp_uplink_write_desc(desc, sizeof(desc)) == sizeof(desc));
        (void)kdp_encode_extension(encoder, (uint8_t)KDP_OP_INPUT_DESC, desc, sizeof(desc));
    }
    (void)kdp_stream_end_frame();
    (void)pump(&g_client);

    assert(kdp_v2_client_input_resolution(&g_client) == KDP_UPLINK_DESC_ENCODER_RESOLUTION);
}

int main(void) {
    test_survives_frame_seq_wrap();
    test_recovers_when_device_seq_restarts();
    test_checkpoint_is_never_dropped_as_stale();
    test_encoder_resolution_matches_the_device();
    printf("kdp device->client end-to-end: 4 tests passed\n");
    return 0;
}
