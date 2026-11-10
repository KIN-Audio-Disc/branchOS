/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Resource sender tests.
 *
 * The sender must emit exactly RES_DECLARE, then RES_CHUNK ops covering the
 * payload in order, then RES_COMMIT - and never more than one op per tick
 * (the pacing contract that lets resource bytes ride behind live frames). The
 * LOD policy must start LOD 0 on connect and escalate only after a commit and
 * a quiet link. Tests walk the produced ops with kdp_op_payload_length(), the
 * same walk a client decoder uses.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kdp_encoder.h"
#include "kdp_protocol.h"
#include "kdp_resource_sender.h"

/* Walk an encoded frame and count ops of each kind. */
typedef struct {
    unsigned int declares;
    unsigned int chunks;
    unsigned int commits;
    unsigned int other;
    size_t end_cursor;
} op_counts_t;

static void count_ops(const uint8_t *buffer, size_t length, op_counts_t *out) {
    size_t cursor = 0U;

    memset(out, 0, sizeof(*out));
    while (cursor < length) {
        const uint8_t opcode = buffer[cursor];
        size_t payload_length = 0U;

        assert(kdp_op_payload_length(opcode, &buffer[cursor + 1U], length - cursor - 1U,
                                     &payload_length));
        switch (opcode) {
        case KDP_OP_RES_DECLARE:
            out->declares++;
            break;
        case KDP_OP_RES_CHUNK:
            out->chunks++;
            break;
        case KDP_OP_RES_COMMIT:
            out->commits++;
            break;
        default:
            out->other++;
            break;
        }
        cursor += 1U + payload_length;
    }
    out->end_cursor = cursor;
}

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)rd_u16(p) | ((uint32_t)rd_u16(p + 2U) << 16);
}

static void test_single_chunk_sequence(void) {
    uint8_t buffer[512];
    uint8_t payload[16];
    kdp_encoder_t encoder;
    kdp_resource_sender_t sender;
    kdp_resource_job_t job;
    op_counts_t counts;
    size_t i;

    for (i = 0U; i < sizeof(payload); ++i) {
        payload[i] = (uint8_t)i;
    }
    memset(&job, 0, sizeof(job));
    job.resource_id = 7U;
    job.kind = (uint8_t)KDP_RES_KIND_IMAGE;
    job.lod = KDP_LOD_THUMBNAIL;
    job.width = 4U;
    job.height = 4U;
    job.format = (uint8_t)KDP_RES_FMT_RGB565;
    job.data = payload;
    job.byte_length = sizeof(payload);

    kdp_resource_sender_init(&sender, 240U);
    assert(kdp_resource_sender_start(&sender, &job));

    kdp_encoder_init(&encoder, buffer, sizeof(buffer));
    /* Tick 1: RES_DECLARE. */
    assert(kdp_resource_sender_tick(&sender, &encoder) == KDP_RES_TICK_PROGRESS);
    /* Ticks 2..: one RES_CHUNK, then RES_COMMIT. */
    assert(kdp_resource_sender_tick(&sender, &encoder) == KDP_RES_TICK_PROGRESS);
    assert(kdp_resource_sender_tick(&sender, &encoder) == KDP_RES_TICK_DONE);
    assert(kdp_resource_sender_done(&sender));
    /* Further ticks are idle. */
    assert(kdp_resource_sender_tick(&sender, &encoder) == KDP_RES_TICK_IDLE);

    /* The encoder writes the six-byte KDP v2 frame header and kdp_stream strips
     * it before the transport writes the same header per chunk (KDP_V2.md
     * section 3.1: one header on the wire), so the OPS start after it. */
    const uint8_t *const ops = &buffer[KDP_FRAME_HEADER_SIZE];
    const size_t ops_length = kdp_encoder_length(&encoder) - (size_t)KDP_FRAME_HEADER_SIZE;

    count_ops(ops, ops_length, &counts);
    assert(counts.declares == 1U);
    assert(counts.chunks == 1U);
    assert(counts.commits == 1U);
    assert(counts.other == 0U);
    assert(counts.end_cursor == ops_length);

    /* RES_DECLARE payload: res=7, kind=0, lod=0, w=4, h=4, fmt=0, len=16. */
    assert(ops[0] == (uint8_t)KDP_OP_RES_DECLARE);
    assert(rd_u16(&ops[1]) == 7U);
    assert(ops[3] == 0U && buffer[4] == 0U);
    assert(rd_u16(&ops[5]) == 4U && rd_u16(&ops[7]) == 4U);
    assert(ops[9] == 0U);
    assert(rd_u32(&ops[10]) == 16U);

    /* RES_CHUNK: res=7, offset=0, len=16, payload follows. */
    assert(ops[14] == (uint8_t)KDP_OP_RES_CHUNK);
    assert(rd_u16(&ops[15]) == 7U);
    assert(rd_u32(&ops[17]) == 0U);
    assert(rd_u16(&ops[21]) == 16U);
    assert(memcmp(&ops[23], payload, sizeof(payload)) == 0U);

    /* RES_COMMIT: res=7, crc of the payload. */
    assert(ops[39] == (uint8_t)KDP_OP_RES_COMMIT);
    assert(rd_u16(&ops[40]) == 7U);
    assert(rd_u32(&ops[42]) == kdp_resource_sender_crc32(payload, sizeof(payload)));
}

static void test_multi_chunk_pacing(void) {
    uint8_t buffer[1024];
    uint8_t payload[300];
    kdp_encoder_t encoder;
    kdp_resource_sender_t sender;
    kdp_resource_job_t job;
    unsigned int ticks = 0U;
    size_t i;

    for (i = 0U; i < sizeof(payload); ++i) {
        payload[i] = (uint8_t)(i * 7U);
    }
    memset(&job, 0, sizeof(job));
    job.resource_id = 3U;
    job.kind = (uint8_t)KDP_RES_KIND_IMAGE;
    job.lod = KDP_LOD_FULL;
    job.width = 10U;
    job.height = 10U;
    job.format = (uint8_t)KDP_RES_FMT_RGB565;
    job.data = payload;
    job.byte_length = sizeof(payload);

    /* 100-byte chunks: 300 bytes -> 3 chunks. */
    kdp_resource_sender_init(&sender, 100U);
    assert(kdp_resource_sender_start(&sender, &job));

    kdp_encoder_init(&encoder, buffer, sizeof(buffer));
    while (!kdp_resource_sender_done(&sender) && ticks < 20U) {
        const kdp_res_tick_status_t status = kdp_resource_sender_tick(&sender, &encoder);
        assert(status == KDP_RES_TICK_PROGRESS || status == KDP_RES_TICK_DONE);
        ticks++;
    }
    assert(ticks == 5U); /* declare + 3 chunks + commit */

    /* Verify chunk offsets are sequential and non-overlapping. The walk starts
     * after the encoder's six-byte frame header (see kdp_stream end_frame). */
    {
        size_t cursor = (size_t)KDP_FRAME_HEADER_SIZE + 1U; /* after DECLARE op byte */
        uint32_t expected_offset = 0U;

        /* Skip the declare op (13 payload bytes after opcode). */
        cursor += 13U;
        while (cursor < kdp_encoder_length(&encoder)) {
            const uint8_t opcode = buffer[cursor];

            if (opcode == (uint8_t)KDP_OP_RES_CHUNK) {
                const uint32_t offset = rd_u32(&buffer[cursor + 3U]);
                const uint16_t length = rd_u16(&buffer[cursor + 7U]);

                assert(offset == expected_offset);
                expected_offset += length;
                cursor += 1U + 8U + length;
            } else if (opcode == (uint8_t)KDP_OP_RES_COMMIT) {
                cursor += 1U + 6U;
            } else {
                assert(!"unexpected opcode in stream");
            }
        }
        assert(expected_offset == sizeof(payload));
    }
}

static void test_chunk_respects_encoder_capacity(void) {
    uint8_t buffer[64]; /* tiny arena: a 60-byte chunk cannot fit */
    uint8_t roomy[256]; /* enough for the same job */
    uint8_t payload[60];
    kdp_encoder_t encoder;
    kdp_resource_sender_t sender;
    kdp_resource_job_t job;

    memset(payload, 0xAB, sizeof(payload));
    memset(&job, 0, sizeof(job));
    job.resource_id = 1U;
    job.kind = (uint8_t)KDP_RES_KIND_IMAGE;
    job.lod = 0U;
    job.width = 1U;
    job.height = 1U;
    job.format = (uint8_t)KDP_RES_FMT_RGB565;
    job.data = payload;
    job.byte_length = sizeof(payload);

    kdp_resource_sender_init(&sender, 60U);
    assert(kdp_resource_sender_start(&sender, &job));

    kdp_encoder_init(&encoder, buffer, sizeof(buffer));
    assert(kdp_resource_sender_tick(&sender, &encoder) == KDP_RES_TICK_PROGRESS); /* declare */
    /* The chunk needs 9 + 60 = 69 bytes; the encoder has 64 - 6 (frame header)
     * - 14 (declare) = 44 free, so the tick must block rather than overflow the
     * frame. */
    assert(kdp_resource_sender_tick(&sender, &encoder) == KDP_RES_TICK_BLOCKED);
    assert(kdp_encoder_ok(&encoder)); /* frame not poisoned */
    assert(kdp_resource_sender_done(&sender) == false);

    /* A roomier encoder lets the same job finish. */
    kdp_encoder_init(&encoder, roomy, sizeof(roomy));
    assert(kdp_resource_sender_tick(&sender, &encoder) == KDP_RES_TICK_PROGRESS);
    assert(kdp_resource_sender_tick(&sender, &encoder) == KDP_RES_TICK_DONE);
    assert(kdp_resource_sender_done(&sender));
}

static void test_crc32_known_vector(void) {
    /* CRC-32 of "123456789" is 0xCBF43926. */
    const char *data = "123456789";
    assert(kdp_resource_sender_crc32((const uint8_t *)data, 9U) == 0xCBF43926U);
    assert(kdp_resource_sender_crc32(NULL, 0U) == 0U);
}

static void test_start_rejects_bad_jobs(void) {
    kdp_resource_sender_t sender;
    kdp_resource_job_t job;

    kdp_resource_sender_init(&sender, 100U);
    memset(&job, 0, sizeof(job));
    job.resource_id = 1U;
    job.kind = (uint8_t)KDP_RES_KIND_IMAGE;
    job.width = 1U;
    job.height = 1U;
    job.format = (uint8_t)KDP_RES_FMT_RGB565;

    /* NULL data with nonzero length. */
    job.data = NULL;
    job.byte_length = 8U;
    assert(!kdp_resource_sender_start(&sender, &job));

    /* Zero length. */
    job.data = (const uint8_t *)"abcd";
    job.byte_length = 0U;
    assert(!kdp_resource_sender_start(&sender, &job));

    /* NULL sender/job. */
    assert(!kdp_resource_sender_start(NULL, &job));
    assert(!kdp_resource_sender_start(&sender, NULL));
}

static void test_lod_policy_sequence(void) {
    kdp_lod_policy_t policy;
    uint32_t dropped = 0U;
    uint32_t completed = 0U;
    uint32_t settle;
    uint32_t i;

    kdp_lod_policy_init(&policy, 0U);
    settle = kdp_lod_policy_settle();
    policy.max_lod = 1U; /* the resource offers LOD 0 and LOD 1 */

    /* No client: nothing. */
    assert(kdp_lod_policy_tick(&policy, false, dropped, completed, true) == KDP_LOD_ACTION_NONE);

    /* Connect: start LOD 0. */
    assert(kdp_lod_policy_tick(&policy, true, dropped, completed, true) ==
           KDP_LOD_ACTION_START_LOD0);

    /* LOD 0 done + quiet frames -> escalate. */
    completed += 1U;
    for (i = 0U; i + 1U < settle; ++i) {
        assert(kdp_lod_policy_tick(&policy, true, dropped, ++completed, true) ==
               KDP_LOD_ACTION_NONE);
    }
    assert(kdp_lod_policy_tick(&policy, true, dropped, ++completed, true) ==
           KDP_LOD_ACTION_ESCALATE);
    assert(policy.current_lod == 1U);
}

static void test_lod_policy_drop_holds_escalation(void) {
    kdp_lod_policy_t policy;
    uint32_t dropped = 0U;
    uint32_t completed = 0U;
    uint32_t settle = kdp_lod_policy_settle();
    uint32_t i;

    kdp_lod_policy_init(&policy, 0U);
    policy.max_lod = 1U;
    assert(kdp_lod_policy_tick(&policy, true, dropped, completed, true) ==
           KDP_LOD_ACTION_START_LOD0);

    /* Approach but do not reach the settle threshold, then drop: the quiet
     * streak resets and escalation must wait a full fresh settle window. */
    for (i = 0U; i + 1U < settle; ++i) {
        (void)kdp_lod_policy_tick(&policy, true, dropped, ++completed, true);
    }
    assert(policy.quiet_frames == settle - 1U);
    dropped += 1U;
    assert(kdp_lod_policy_tick(&policy, true, dropped, completed, true) == KDP_LOD_ACTION_NONE);
    assert(policy.quiet_frames == 0U);

    /* Restart the quiet streak from zero; escalation comes only after settle. */
    for (i = 0U; i + 1U < settle; ++i) {
        assert(kdp_lod_policy_tick(&policy, true, dropped, ++completed, true) ==
               KDP_LOD_ACTION_NONE);
    }
    assert(kdp_lod_policy_tick(&policy, true, dropped, ++completed, true) ==
           KDP_LOD_ACTION_ESCALATE);
}

static void test_lod_policy_disconnect_resets(void) {
    kdp_lod_policy_t policy;
    uint32_t dropped = 0U;
    uint32_t completed = 0U;

    kdp_lod_policy_init(&policy, 0U);
    assert(kdp_lod_policy_tick(&policy, true, dropped, completed, true) ==
           KDP_LOD_ACTION_START_LOD0);
    assert(kdp_lod_policy_tick(&policy, true, dropped, ++completed, true) == KDP_LOD_ACTION_NONE);
    /* Disconnect: pause, and the quiet streak is forgotten. */
    assert(kdp_lod_policy_tick(&policy, false, dropped, completed, true) == KDP_LOD_ACTION_NONE);
    assert(policy.quiet_frames == 0U);
    assert(!policy.client_connected);
    /* Reconnect restarts from LOD 0. */
    assert(kdp_lod_policy_tick(&policy, true, dropped, completed, true) ==
           KDP_LOD_ACTION_START_LOD0);
}

static void test_manager_streams_lods_in_order(void) {
    uint8_t buffer[1024];
    uint8_t lod0[32];
    uint8_t lod1[64];
    kdp_encoder_t encoder;
    kdp_resource_manager_t manager;
    kdp_resource_job_t lods[2];
    op_counts_t counts;
    uint32_t dropped = 0U;
    uint32_t completed = 0U;
    unsigned int frame;
    unsigned int i;

    for (i = 0U; i < sizeof(lod0); ++i) {
        lod0[i] = (uint8_t)(i + 1U);
    }
    for (i = 0U; i < sizeof(lod1); ++i) {
        lod1[i] = (uint8_t)(i + 0x40U);
    }

    memset(&lods[0], 0, sizeof(lods[0]));
    lods[0].resource_id = 5U;
    lods[0].kind = (uint8_t)KDP_RES_KIND_IMAGE;
    lods[0].lod = KDP_LOD_THUMBNAIL;
    lods[0].width = 4U;
    lods[0].height = 4U;
    lods[0].format = (uint8_t)KDP_RES_FMT_RGB565;
    lods[0].data = lod0;
    lods[0].byte_length = sizeof(lod0);

    memset(&lods[1], 0, sizeof(lods[1]));
    lods[1].resource_id = 5U;
    lods[1].kind = (uint8_t)KDP_RES_KIND_IMAGE;
    lods[1].lod = KDP_LOD_FULL;
    lods[1].width = 8U;
    lods[1].height = 8U;
    lods[1].format = (uint8_t)KDP_RES_FMT_RGB565;
    lods[1].data = lod1;
    lods[1].byte_length = sizeof(lod1);

    kdp_resource_manager_init(&manager, 240U, 3U); /* settle fast for the test */
    assert(kdp_resource_manager_register(&manager, lods, 2U));

    kdp_encoder_init(&encoder, buffer, sizeof(buffer));

    /* No client: manager idle. */
    assert(kdp_resource_manager_tick(&manager, &encoder, false, dropped, completed) ==
           KDP_LOD_ACTION_NONE);
    assert(kdp_encoder_length(&encoder) == (size_t)KDP_FRAME_HEADER_SIZE); /* header only */

    /* Connect: first tick starts LOD 0 (declare), then chunks, then commit. */
    assert(kdp_resource_manager_tick(&manager, &encoder, true, dropped, completed) ==
           KDP_LOD_ACTION_NONE);

    /* Stream until LOD 0 commits. */
    for (frame = 0U; frame < 8U && !kdp_resource_sender_done(&manager.sender); ++frame) {
        (void)kdp_resource_manager_tick(&manager, &encoder, true, dropped, ++completed);
    }
    assert(kdp_resource_sender_done(&manager.sender));

    /* Let the settle window elapse with a healthy link, then escalate. */
    for (frame = 0U; frame < 8U; ++frame) {
        (void)kdp_resource_manager_tick(&manager, &encoder, true, dropped, ++completed);
    }
    assert(manager.policy.current_lod == 1U);

    /* Stream LOD 1 to completion. */
    for (frame = 0U; frame < 8U && !kdp_resource_sender_done(&manager.sender); ++frame) {
        (void)kdp_resource_manager_tick(&manager, &encoder, true, dropped, ++completed);
    }
    assert(kdp_resource_sender_done(&manager.sender));

    /* The frame holds exactly one declare + one commit per LOD, and the chunks
     * of both LODs (32/240=1 chunk + 64/240=1 chunk). */
    count_ops(&buffer[KDP_FRAME_HEADER_SIZE],
              kdp_encoder_length(&encoder) - (size_t)KDP_FRAME_HEADER_SIZE, &counts);
    assert(counts.declares == 2U);
    assert(counts.commits == 2U);
    assert(counts.chunks == 2U);
    assert(counts.other == 0U);

    kdp_resource_manager_clear(&manager);
    assert(kdp_resource_manager_tick(&manager, &encoder, true, dropped, ++completed) ==
           KDP_LOD_ACTION_NONE);
}

int main(void) {
    test_single_chunk_sequence();
    test_multi_chunk_pacing();
    test_chunk_respects_encoder_capacity();
    test_crc32_known_vector();
    test_start_rejects_bad_jobs();
    test_lod_policy_sequence();
    test_lod_policy_drop_holds_escalation();
    test_lod_policy_disconnect_resets();
    test_manager_streams_lods_in_order();
    printf("kdp_resource_sender: all tests passed\n");
    return 0;
}
