/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Encoder tests.
 *
 * The load-bearing property is that kdp_op_payload_length() - which every
 * decoder relies on to walk a display list - agrees exactly with what the
 * encoder emits. If those two ever disagree the stream becomes undecodable
 * from the first mismatched opcode, so the walk test below is the one that
 * really matters.
 *
 * Ported to the v2 wire (docs/KDP_V2.md §3.2): END_FRAME is no longer a bare
 * opcode - it now carries the u16 CRC-16 of the display list written so far,
 * and the length table gained the v2 render-state and gradient ops. The walk
 * test exercises every opcode in the frozen v2 table.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kdp_encoder.h"

static void test_encoder_without_buffer_is_permanently_overflowed(void) {
    kdp_encoder_t encoder;

    kdp_encoder_init(&encoder, NULL, 64U);
    assert(!kdp_encoder_ok(&encoder));
    assert(!kdp_encode_clear(&encoder, 0U));
    assert(kdp_encoder_length(&encoder) == 0U);

    kdp_encoder_reset(&encoder);
    assert(!kdp_encoder_ok(&encoder));
}

static void test_primitive_sizes_match_the_documented_wire_format(void) {
    uint8_t buffer[256];
    kdp_encoder_t encoder;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_clear(&encoder, 0x1234U));
    assert(kdp_encoder_length(&encoder) == 3U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_circle(&encoder, -12, 240, 48U, 0xF800U));
    assert(kdp_encoder_length(&encoder) == 9U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_rect(&encoder, 0, 0, 240U, 240U, 0U));
    assert(kdp_encoder_length(&encoder) == 11U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_end_frame(&encoder));
    assert(kdp_encoder_length(&encoder) == 3U); /* op + u16 crc16 */
}

static void test_little_endian_field_order(void) {
    uint8_t buffer[32];
    kdp_encoder_t encoder;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_circle(&encoder, -2, 258, 0x0102U, 0xBEEFU));

    assert(buffer[0] == (uint8_t)KDP_OP_CIRCLE);
    assert(buffer[1] == 0xFEU && buffer[2] == 0xFFU); /* -2 */
    assert(buffer[3] == 0x02U && buffer[4] == 0x01U); /* 258 */
    assert(buffer[5] == 0x02U && buffer[6] == 0x01U); /* radius */
    assert(buffer[7] == 0xEFU && buffer[8] == 0xBEU); /* colour */
}

static void test_overflow_is_sticky_and_leaves_the_buffer_short(void) {
    uint8_t buffer[12];
    kdp_encoder_t encoder;
    size_t length_at_overflow;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_clear(&encoder, 0U));            /* 3 */
    assert(kdp_encode_circle(&encoder, 0, 0, 1U, 0U)); /* 9 -> exactly full */
    assert(kdp_encoder_ok(&encoder));
    assert(kdp_encoder_length(&encoder) == 12U);

    assert(!kdp_encode_clear(&encoder, 0U));
    assert(!kdp_encoder_ok(&encoder));
    length_at_overflow = kdp_encoder_length(&encoder);

    /* Sticky: a later write that *would* fit must still be refused, otherwise
     * the frame would silently lose only its middle. clip_reset needs exactly
     * the one byte that is left, so only the stickiness can reject it. */
    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_rect(&encoder, 0, 0, 1U, 1U, 0U)); /* 11 of 12 */
    assert(!kdp_encode_clear(&encoder, 0U));             /* needs 3, only 1 left */
    assert(!kdp_encode_clip_reset(&encoder));            /* needs 1, would fit */
    assert(!kdp_encoder_ok(&encoder));
    assert(kdp_encoder_length(&encoder) == 11U);
    assert(length_at_overflow == 12U);
}

static void test_text_is_clamped_and_self_describing(void) {
    static char oversized[400];
    uint8_t buffer[512];
    kdp_encoder_t encoder;

    memset(oversized, 'x', sizeof oversized);

    /* Layout: op[0] x[1..2] y[3..4] font[5] size[6] colour[7..8] len[9].
     * The length byte therefore sits at payload offset 8, which is exactly
     * where kdp_op_payload_length() reads it. */
    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_text(&encoder, 10, 20, 0U, 16U, 0U, oversized, sizeof oversized));
    assert(buffer[9] == 255U);
    assert(kdp_encoder_length(&encoder) == 10U + 255U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_text(&encoder, 0, 0, 0U, 8U, 0U, NULL, 99U));
    assert(buffer[9] == 0U);
    assert(kdp_encoder_length(&encoder) == 10U);
}

static void test_extension_opcodes_are_rejected_outside_their_range(void) {
    uint8_t buffer[64];
    uint8_t payload[4] = {1U, 2U, 3U, 4U};
    kdp_encoder_t encoder;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    /* A core opcode must not be smuggled through the extension path. */
    assert(!kdp_encode_extension(&encoder, (uint8_t)KDP_OP_RECT, payload, sizeof payload));
    assert(!kdp_encoder_ok(&encoder));

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_extension(&encoder, 0xC5U, payload, sizeof payload));
    assert(buffer[0] == 0xC5U);
    assert(buffer[1] == 4U);
    assert(kdp_encoder_length(&encoder) == 6U);
}

/*
 * Walk an encoded frame the way a decoder does, using only
 * kdp_op_payload_length(). Reaching END_FRAME exactly at the buffer end proves
 * encoder and length table agree for every opcode exercised here - including
 * an extension opcode the "decoder" has never seen.
 *
 * Every core opcode in the frozen v2 table (docs/KDP_V2.md §3.2) is encoded:
 * the v2 draw primitives (TRIANGLE, both gradients), the render-state ops
 * (BLEND_MODE, TRANSFORM, TRANSFORM_RESET), and the v1-era primitives that
 * carried over. END_FRAME terminates with its 2-byte CRC-16 payload.
 */
static void test_decoder_can_walk_every_opcode(void) {
    uint8_t buffer[1024];
    uint8_t resource[16];
    uint8_t extension[3] = {9U, 9U, 9U};
    const kdp_gradient_stop_t stops[3] = {
        {0U, 0x0000U},
        {128U, 0x7FFFU},
        {255U, 0xFFFFU},
    };
    const int32_t identity[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x10000};
    kdp_encoder_t encoder;
    size_t cursor = 0U;
    size_t total;
    unsigned int ops_seen = 0U;
    bool saw_end = false;

    memset(resource, 0xA5, sizeof resource);
    kdp_encoder_init(&encoder, buffer, sizeof buffer);

    assert(kdp_encode_clear(&encoder, 0x0000U));
    assert(kdp_encode_rect(&encoder, 1, 2, 3U, 4U, 5U));
    assert(kdp_encode_rect_round(&encoder, 1, 2, 3U, 4U, 5U, 6U));
    assert(kdp_encode_circle(&encoder, 7, 8, 9U, 10U));
    assert(kdp_encode_line(&encoder, 0, 0, 10, 10, 2U, 0xFFFFU));
    assert(kdp_encode_text(&encoder, 4, 4, 1U, 12U, 0xFFFFU, "KIN", 3U));
    assert(kdp_encode_blit(&encoder, 0, 0, 64U, 64U, 7U, 255U));
    assert(kdp_encode_triangle(&encoder, 0, 0, 20, 0, 0, 20, 0x1234U));
    assert(kdp_encode_gradient_linear(&encoder, 0, 0, 240, 0, stops, 3U));
    assert(kdp_encode_gradient_radial(&encoder, 120, 120, 60U, stops, 2U));
    assert(kdp_encode_clip(&encoder, 0, 0, 240U, 240U));
    assert(kdp_encode_clip_reset(&encoder));
    assert(kdp_encode_blend_mode(&encoder, 1U));
    assert(kdp_encode_transform(&encoder, identity));
    assert(kdp_encode_transform_reset(&encoder));
    assert(kdp_encode_res_declare(&encoder, 7U, (uint8_t)KDP_RES_KIND_IMAGE, KDP_LOD_THUMBNAIL, 32U,
                                  32U, (uint8_t)KDP_RES_FMT_RGB565, sizeof resource));
    assert(kdp_encode_res_chunk(&encoder, 7U, 0U, resource, (uint16_t)sizeof resource));
    assert(kdp_encode_res_commit(&encoder, 7U, 0xDEADBEEFU));
    assert(kdp_encode_res_evict(&encoder, 7U));
    assert(kdp_encode_font_face(&encoder, 1U, KDP_FONT_FLAG_MONOSPACE, 600U,
                                KDP_FONT_FALLBACK_SYSTEM, "Berkeley Mono", 13U));
    assert(kdp_encode_extension(&encoder, 0xF0U, extension, sizeof extension));
    assert(kdp_encode_end_frame(&encoder));
    assert(kdp_encoder_ok(&encoder));

    total = kdp_encoder_length(&encoder);
    while (cursor < total) {
        uint8_t opcode = buffer[cursor];
        size_t payload_length = 0U;

        assert(kdp_op_payload_length(opcode, &buffer[cursor + 1U], total - cursor - 1U,
                                     &payload_length));
        cursor += 1U + payload_length;
        ops_seen++;
        if (opcode == (uint8_t)KDP_OP_END_FRAME) {
            saw_end = true;
            break;
        }
    }

    assert(saw_end);
    assert(cursor == total);
    assert(ops_seen == 22U);
}

/*
 * A NULL encoder must be refused, not dereferenced. Every encode path
 * funnels through reserve(), so one test covers them all; without the guard
 * the first call faults (each assert below segfaults in turn against the
 * unfixed code).
 */
static void test_null_encoder_is_refused_not_dereferenced(void) {
    static const int32_t identity[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x10000};
    static const kdp_gradient_stop_t stops[1] = {{0U, 0U}};
    static const uint8_t bytes[4] = {1U, 2U, 3U, 4U};

    assert(!kdp_encode_clear(NULL, 0U));
    assert(!kdp_encode_rect(NULL, 0, 0, 1U, 1U, 0U));
    assert(!kdp_encode_rect_round(NULL, 0, 0, 1U, 1U, 0U, 0U));
    assert(!kdp_encode_circle(NULL, 0, 0, 1U, 0U));
    assert(!kdp_encode_line(NULL, 0, 0, 1, 1, 1U, 0U));
    assert(!kdp_encode_triangle(NULL, 0, 0, 1, 0, 0, 1, 0U));
    assert(!kdp_encode_gradient_linear(NULL, 0, 0, 1, 1, stops, 1U));
    assert(!kdp_encode_gradient_radial(NULL, 0, 0, 1U, stops, 1U));
    assert(!kdp_encode_text(NULL, 0, 0, 0U, 8U, 0U, "x", 1U));
    assert(!kdp_encode_blit(NULL, 0, 0, 1U, 1U, 0U, 0U));
    assert(!kdp_encode_clip(NULL, 0, 0, 1U, 1U));
    assert(!kdp_encode_clip_reset(NULL));
    assert(!kdp_encode_blend_mode(NULL, 0U));
    assert(!kdp_encode_transform(NULL, identity));
    assert(!kdp_encode_transform_reset(NULL));
    assert(!kdp_encode_res_declare(NULL, 0U, 0U, 0U, 1U, 1U, 0U, 0U));
    assert(!kdp_encode_res_chunk(NULL, 0U, 0U, bytes, (uint16_t)sizeof bytes));
    assert(!kdp_encode_res_commit(NULL, 0U, 0U));
    assert(!kdp_encode_res_evict(NULL, 0U));
    assert(!kdp_encode_font_face(NULL, 0U, 0U, 0U, 0U, "x", 1U));
    assert(!kdp_encode_end_frame(NULL));
    assert(!kdp_encode_extension(NULL, (uint8_t)KDP_OP_EXTENSION_FIRST, bytes, sizeof bytes));
}

int main(void) {
    test_null_encoder_is_refused_not_dereferenced();
    test_encoder_without_buffer_is_permanently_overflowed();
    test_primitive_sizes_match_the_documented_wire_format();
    test_little_endian_field_order();
    test_overflow_is_sticky_and_leaves_the_buffer_short();
    test_text_is_clamped_and_self_describing();
    test_extension_opcodes_are_rejected_outside_their_range();
    test_decoder_can_walk_every_opcode();
    printf("kdp_encoder: all tests passed\n");
    return 0;
}
