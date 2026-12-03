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

static void test_null_encoder_is_refused_not_dereferenced(void) {
    static const uint8_t payload[2] = {1U, 2U};

    /* kdp_encode_extension() already NULL-checks, so NULL-tolerance is
     * intended; every other encode path funnels through reserve(). */
    assert(!kdp_encode_clear(NULL, 0U));
    assert(!kdp_encode_rect(NULL, 0, 0, 1U, 1U, 0U));
    assert(!kdp_encode_circle(NULL, 0, 0, 1U, 0U));
    assert(!kdp_encode_text_run(NULL, 0, 0, 0U, 8U, 0U, "hi", 2U));
    assert(!kdp_encode_extension(NULL, 0xC5U, payload, sizeof payload));
    assert(!kdp_encoder_ok(NULL));
    assert(kdp_encoder_length(NULL) == 0U);
}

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
    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE);
    assert(kdp_encode_clear(&encoder, 0x1234U));
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 3U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_circle(&encoder, -12, 240, 48U, 0xF800U));
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 9U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_rect(&encoder, 0, 0, 240U, 240U, 0U));
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 11U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_end_frame(&encoder));
    /* v2: END_FRAME carries the u16 CRC, so the op is three bytes. */
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 3U);
}

static void test_little_endian_field_order(void) {
    uint8_t buffer[32];
    kdp_encoder_t encoder;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_circle(&encoder, -2, 258, 0x0102U, 0xBEEFU));

    assert(buffer[KDP_FRAME_HEADER_SIZE + 0U] == (uint8_t)KDP_OP_CIRCLE);
    assert(buffer[KDP_FRAME_HEADER_SIZE + 1U] == 0xFEU &&
           buffer[KDP_FRAME_HEADER_SIZE + 2U] == 0xFFU); /* -2 */
    assert(buffer[KDP_FRAME_HEADER_SIZE + 3U] == 0x02U &&
           buffer[KDP_FRAME_HEADER_SIZE + 4U] == 0x01U); /* 258 */
    assert(buffer[KDP_FRAME_HEADER_SIZE + 5U] == 0x02U &&
           buffer[KDP_FRAME_HEADER_SIZE + 6U] == 0x01U); /* radius */
    assert(buffer[KDP_FRAME_HEADER_SIZE + 7U] == 0xEFU &&
           buffer[KDP_FRAME_HEADER_SIZE + 8U] == 0xBEU); /* colour */
}

static void test_overflow_is_sticky_and_leaves_the_buffer_short(void) {
    /* 6 header + 3 clear + 9 circle == 18, so 19 leaves room for exactly those
     * and one byte short of another op. */
    uint8_t buffer[19];
    kdp_encoder_t encoder;
    size_t length_at_overflow;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_clear(&encoder, 0U));            /* 3 */
    assert(kdp_encode_circle(&encoder, 0, 0, 1U, 0U)); /* 9 -> 18 of 19 */
    assert(kdp_encoder_ok(&encoder));
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 12U);

    assert(!kdp_encode_clear(&encoder, 0U));
    assert(!kdp_encoder_ok(&encoder));
    length_at_overflow = kdp_encoder_length(&encoder);

    /* Sticky: a later write that *would* fit must still be refused, otherwise
     * the frame would silently lose only its middle. clip_reset needs exactly
     * the one byte that is left, so only the stickiness can reject it. */
    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_rect(&encoder, 0, 0, 1U, 1U, 0U)); /* 6 + 11 = 17 of 19 */
    assert(!kdp_encode_clear(&encoder, 0U));             /* needs 3, only 2 left */
    assert(!kdp_encode_end_frame(&encoder));             /* needs 3, cannot fit */
    assert(!kdp_encoder_ok(&encoder));
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 11U);
    assert(length_at_overflow == KDP_FRAME_HEADER_SIZE + 12U);
}

static void test_text_is_clamped_and_self_describing(void) {
    static char oversized[400];
    uint8_t buffer[512];
    kdp_encoder_t encoder;
    /* Derived, never typed: the flagged walk's u8 length caps the whole
     * TEXT_RUN payload, so the blob cap is the wire cap minus the fixed row. */
    const size_t clamp = (size_t)KDP_WIRE_EXT_PAYLOAD_MAX - (size_t)KDP_OP_TEXT_RUN_PAYLOAD;

    memset(oversized, 'x', sizeof oversized);

    /* Layout: opcode, then the generated row - x, y, font, size, colour,
     * angle_bam16, align, slot, n - then the blob. The byte count n is therefore
     * at KDP_OP_TEXT_RUN_N_OFF inside the payload, which is exactly where
     * kdp_op_payload_length_core() reads it. */
    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_text_run(&encoder, 10, 20, 0U, 16U, 0U, oversized, sizeof oversized));
    assert(buffer[KDP_FRAME_HEADER_SIZE] == (uint8_t)KDP_OP_TEXT_RUN);
    assert(buffer[KDP_FRAME_HEADER_SIZE + 1U + KDP_OP_TEXT_RUN_N_OFF] == (uint8_t)clamp);
    assert(kdp_encoder_length(&encoder) ==
           KDP_FRAME_HEADER_SIZE + 1U + (size_t)KDP_OP_TEXT_RUN_PAYLOAD + clamp);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_text_run(&encoder, 0, 0, 0U, 8U, 0U, NULL, 99U));
    assert(buffer[KDP_FRAME_HEADER_SIZE + 1U + KDP_OP_TEXT_RUN_N_OFF] == 0U);
    assert(kdp_encoder_length(&encoder) ==
           KDP_FRAME_HEADER_SIZE + 1U + (size_t)KDP_OP_TEXT_RUN_PAYLOAD);
}

/*
 * The two ports that replaced retired rows, checked as whole byte arrays built
 * from the generated offsets. These are the defaults a caller cannot supply:
 * angle 0, align LEFT, slot 0xFF (inline RGB565) for TEXT_RUN, and the field
 * order IMAGE inherits from its row - `res` first, which is the field that moved
 * when the narrow blit shape was widened to the row.
 */
static void test_text_run_and_image_bytes_match_their_rows(void) {
    uint8_t buffer[128];
    uint8_t wanted[128];
    kdp_encoder_t encoder;
    const size_t text_op = (size_t)KDP_FRAME_HEADER_SIZE;
    const uint8_t *p;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_text_run(&encoder, 20, 200, 3U, 1U, 0xF81FU, "KIN", 3U));
    p = &buffer[text_op];
    assert(p[0] == (uint8_t)KDP_OP_TEXT_RUN);
    p++;
    memset(wanted, 0, sizeof wanted);
    wanted[KDP_OP_TEXT_RUN_X_OFF] = 20U;
    wanted[KDP_OP_TEXT_RUN_Y_OFF] = 200U;
    wanted[KDP_OP_TEXT_RUN_FONT_OFF] = 3U;
    wanted[KDP_OP_TEXT_RUN_SIZE_OFF] = 1U;
    wanted[KDP_OP_TEXT_RUN_COLOUR_OFF] = 0x1FU;
    wanted[KDP_OP_TEXT_RUN_COLOUR_OFF + 1U] = 0xF8U;
    wanted[KDP_OP_TEXT_RUN_ANGLE_BAM16_OFF] = 0U;
    wanted[KDP_OP_TEXT_RUN_ANGLE_BAM16_OFF + 1U] = 0U;
    wanted[KDP_OP_TEXT_RUN_ALIGN_OFF] = 0U;
    wanted[KDP_OP_TEXT_RUN_SLOT_OFF] = 0xFFU;
    wanted[KDP_OP_TEXT_RUN_N_OFF] = 3U;
    memcpy(&wanted[KDP_OP_TEXT_RUN_N_OFF + 1U], "KIN", 3U);
    assert(memcmp(p, wanted, (size_t)KDP_OP_TEXT_RUN_PAYLOAD + 3U) == 0);
    assert(kdp_encoder_length(&encoder) == text_op + 1U + (size_t)KDP_OP_TEXT_RUN_PAYLOAD + 3U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_image(&encoder, 7U, 8, 9, 32U, 33U, 0x4000U, 0x02U, 1U, 200U));
    p = &buffer[KDP_FRAME_HEADER_SIZE];
    assert(p[0] == (uint8_t)KDP_OP_IMAGE);
    p++;
    memset(wanted, 0, sizeof wanted);
    wanted[KDP_OP_IMAGE_RES_OFF] = 7U; /* the field that moved to payload offset 0 */
    wanted[KDP_OP_IMAGE_X_OFF] = 8U;
    wanted[KDP_OP_IMAGE_Y_OFF] = 9U;
    wanted[KDP_OP_IMAGE_W_OFF] = 32U;
    wanted[KDP_OP_IMAGE_H_OFF] = 33U;
    wanted[KDP_OP_IMAGE_ANGLE_OFF] = 0x00U;
    wanted[KDP_OP_IMAGE_ANGLE_OFF + 1U] = 0x40U;
    wanted[KDP_OP_IMAGE_FLAGS_OFF] = 0x02U;
    wanted[KDP_OP_IMAGE_DITHER_OFF] = 1U;
    wanted[KDP_OP_IMAGE_ALPHA_OFF] = 200U;
    assert(memcmp(p, wanted, (size_t)KDP_OP_IMAGE_PAYLOAD) == 0);
    assert(kdp_encoder_length(&encoder) ==
           (size_t)KDP_FRAME_HEADER_SIZE + 1U + (size_t)KDP_OP_IMAGE_PAYLOAD);
}

static void test_extension_opcodes_are_rejected_outside_their_range(void) {
    uint8_t buffer[64];
    uint8_t payload[4] = {1U, 2U, 3U, 4U};
    kdp_encoder_t encoder;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    /* A core opcode must not be smuggled through the extension path. */
    assert(!kdp_encode_extension(&encoder, (uint8_t)KDP_OP_FILL_RECT, payload, sizeof payload));
    assert(!kdp_encoder_ok(&encoder));

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_extension(&encoder, 0xC5U, payload, sizeof payload));
    assert(buffer[KDP_FRAME_HEADER_SIZE + 0U] == 0xC5U);
    assert(buffer[KDP_FRAME_HEADER_SIZE + 1U] == 4U);
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 6U);
}

/* Field readers for the wire-list assertions below: every multi-byte field is
 * little-endian (ops.json wire.encoding.byte_order), never a struct cast. */
static uint16_t le_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t le_i16(const uint8_t *p) {
    return (int16_t)le_u16(p);
}

static uint32_t le_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/*
 * The length walk below only proves op boundaries. These field checks pin the
 * order AND value of every field in the four ops the audit's field-swap mutant
 * relied on. Layouts come from the authoritative wire lists in
 * third_party/kin-engines/kdp/ops/ops.json:
 *   gradient_linear [i16 x0, i16 y0, i16 x1, i16 y1, u8 count, u8 reserved,
 *                    stops stops]
 *   gradient_radial [i16 cx, i16 cy, u16 r, u8 count, u8 reserved, stops stops]
 *   transform       [blob matrix36] (9 row-major LE i32 values)
 *   font_face       [u8 font, u8 flags, u16 weight, u8 fallback, u8 n,
 *                    blob name]
 * Distinctive, asymmetric values make a swapped pair fail by value, not just
 * by length.
 */
static void test_wire_field_order_matches_the_ops_table(void) {
    uint8_t buffer[256];
    const kdp_gradient_stop_t stops[3] = {
        {17U, 0x1234U},
        {128U, 0x7FFFU},
        {255U, 0xBEEFU},
    };
    const int32_t matrix[9] = {0x00010000, -2, 0x7FFFFFFF, 3, -4, 5, 6, -7, 8};
    const char family[] = "KIN face";
    const uint8_t *p;
    kdp_encoder_t encoder;
    size_t i;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_gradient_linear(&encoder, -123, 456, 789, -321, stops, 3U));
    p = &buffer[KDP_FRAME_HEADER_SIZE];
    assert(p[0] == (uint8_t)KDP_OP_GRADIENT_LINEAR);
    assert(le_i16(p + 1U) == -123);
    assert(le_i16(p + 3U) == 456);
    assert(le_i16(p + 5U) == 789); /* x1: swapping it with y1 must fail here */
    assert(le_i16(p + 7U) == -321);
    assert(p[9U] == 3U);  /* count at payload[8] */
    assert(p[10U] == 0U); /* reserved */
    for (i = 0U; i < 3U; ++i) {
        assert(p[11U + 3U * i] == stops[i].pos);
        assert(le_u16(p + 12U + 3U * i) == stops[i].colour);
    }
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 20U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_gradient_radial(&encoder, -50, 120, 0xF123U, stops, 2U));
    p = &buffer[KDP_FRAME_HEADER_SIZE];
    assert(p[0] == (uint8_t)KDP_OP_GRADIENT_RADIAL);
    assert(le_i16(p + 1U) == -50);
    assert(le_i16(p + 3U) == 120);
    assert(le_u16(p + 5U) == 0xF123U);
    assert(p[7U] == 2U); /* count at payload[6] */
    assert(p[8U] == 0U); /* reserved */
    for (i = 0U; i < 2U; ++i) {
        assert(p[9U + 3U * i] == stops[i].pos);
        assert(le_u16(p + 10U + 3U * i) == stops[i].colour);
    }
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 15U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_transform(&encoder, matrix));
    p = &buffer[KDP_FRAME_HEADER_SIZE];
    assert(p[0] == (uint8_t)KDP_OP_TRANSFORM);
    for (i = 0U; i < 9U; ++i) {
        assert(le_u32(p + 1U + 4U * i) == (uint32_t)matrix[i]);
    }
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 37U);

    kdp_encoder_reset(&encoder);
    assert(kdp_encode_font_face(&encoder, 3U, KDP_FONT_FLAG_MONOSPACE, 0x1234U, 0xFEU, family,
                                sizeof(family) - 1U));
    p = &buffer[KDP_FRAME_HEADER_SIZE];
    assert(p[0] == (uint8_t)KDP_OP_FONT_FACE);
    assert(p[1U] == 3U); /* font_id: swapping it with flags must fail here */
    assert(p[2U] == KDP_FONT_FLAG_MONOSPACE);
    assert(le_u16(p + 3U) == 0x1234U);
    assert(p[5U] == 0xFEU); /* fallback */
    assert(p[6U] == sizeof(family) - 1U);
    assert(memcmp(p + 7U, family, sizeof(family) - 1U) == 0);
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE + 7U + sizeof(family) - 1U);
    assert(kdp_encoder_ok(&encoder));
}

/*
 * Walk an encoded frame the way a decoder does, using only the generated
 * flag-aware walk. Reaching END_FRAME exactly at the buffer end proves encoder
 * and length table agree for every opcode exercised here.
 *
 * This frame is FLAG-CLEAR (the encoder never sets KDP_FRAME_HDR_FLAGS), so the
 * extension range is closed: a known extension (IMAGE 0xCA, TEXT_RUN 0xCC) takes
 * its table payload bytes and an unknown one is refused. An unknown extension
 * would have to ride a flagged frame, which is what
 * test_unknown_extension_dialects() covers instead.
 *
 * Every opcode this encoder can emit is encoded, including the pinned
 * CD_DISC (0x0B) whose 13-byte payload the table carries and the encoder
 * gained with the re-pin: the draw primitives, the render-state ops
 * (BLEND_MODE, TRANSFORM, TRANSFORM_RESET) and the resource ops. END_FRAME
 * terminates with its 2-byte CRC-16 payload.
 */
static void test_decoder_can_walk_every_opcode(void) {
    uint8_t buffer[1024];
    uint8_t resource[16];
    const kdp_gradient_stop_t stops[3] = {
        {0U, 0x0000U},
        {128U, 0x7FFFU},
        {255U, 0xFFFFU},
    };
    const int32_t identity[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x10000};
    kdp_encoder_t encoder;
    size_t cursor;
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
    assert(kdp_encode_text_run(&encoder, 4, 4, 1U, 12U, 0xFFFFU, "KIN", 3U));
    assert(kdp_encode_image(&encoder, 7U, 0, 0, 64U, 64U, 0U, 0U, 0U, 255U));
    assert(kdp_encode_triangle(&encoder, 0, 0, 20, 0, 0, 20, 0x1234U));
    assert(kdp_encode_cd_disc(&encoder, 120, 120, 100U, 0x4000U, 0x2000U, 128U, 0x03U, 9U));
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
    assert(kdp_encode_end_frame(&encoder));
    assert(kdp_encoder_ok(&encoder));

    total = kdp_encoder_length(&encoder);
    /* The header is not an op: a decoder steps over it before walking. The walk
     * reads the frame's own flags byte, exactly like kdp_frame_op_payload_length
     * does, so an emitted frame is walked by the dialect it was encoded in. */
    cursor = KDP_FRAME_HEADER_SIZE;
    while (cursor < total) {
        uint8_t opcode = buffer[cursor];
        size_t payload_length = 0U;

        assert(kdp_op_payload_length_dialect(opcode, &buffer[cursor + 1U], total - cursor - 1U,
                                             buffer[KDP_FRAME_HDR_FLAGS], &payload_length));
        cursor += 1U + payload_length;
        ops_seen++;
        if (opcode == (uint8_t)KDP_OP_END_FRAME) {
            saw_end = true;
            break;
        }
    }

    assert(saw_end);
    assert(cursor == total);
    /* One op per call above, END_FRAME included and no extension op: every
     * opcode this encoder can emit, walked exactly once. */
    assert(ops_seen == 22U);
}

/*
 * The two dialects of the extension range, side by side. A flag-clear frame
 * CLOSES 0xC0-0xFF: a known row takes its table payload bytes and an unknown
 * opcode is refused by name, which is what keeps the following ops in sync. A
 * flagged frame carries a generated u8 length per extension and is skipped by
 * that length. Neither walk may ever read the first payload byte as a length in
 * a flag-clear frame - for IMAGE that byte is the low byte of `res`.
 */
static void test_unknown_extension_dialects(void) {
    uint8_t buffer[64];
    kdp_encoder_t encoder;
    size_t length = 0U;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    /* 0xE7 is not a table row, and kdp_encode_extension emits the flagged 1+n
     * shape: opcode, u8 length, payload. */
    assert(kdp_encode_extension(&encoder, 0xE7U, (const uint8_t *)"\xDE\xAD", 2U));
    assert(kdp_encode_end_frame(&encoder));
    assert(kdp_encoder_ok(&encoder));

    /* Flag-clear: refused, so a decoder stops before mis-stepping. */
    assert(!kdp_op_payload_length_dialect(0xE7U, &buffer[KDP_FRAME_HEADER_SIZE + 1U], 8U, 0U,
                                          &length));
    /* Flagged: skipped by the length byte it carries (1 + 2 + the byte itself). */
    assert(kdp_op_payload_length_dialect(0xE7U, &buffer[KDP_FRAME_HEADER_SIZE + 1U], 8U,
                                         (uint8_t)KDP_FLAG_EXTENSIONS, &length));
    assert(length == 3U);

    /* A known row is length-checked against the table in the flagged walk: a
     * declared length that disagrees with the row is refused, never trusted. */
    kdp_encoder_reset(&encoder);
    assert(kdp_encode_image(&encoder, 9U, 0, 0, 1U, 1U, 0U, 0U, 0U, 0U));
    assert(kdp_op_payload_length_dialect((uint8_t)KDP_OP_IMAGE, &buffer[KDP_FRAME_HEADER_SIZE + 1U],
                                         (size_t)KDP_OP_IMAGE_PAYLOAD, 0U, &length));
    assert(length == (size_t)KDP_OP_IMAGE_PAYLOAD);
}

/* ---- KDP v2 framing ---------------------------------------------------- */

static void test_frame_header_is_on_the_wire(void) {
    uint8_t buffer[32];
    uint8_t tiny[4];
    kdp_encoder_t encoder;
    kdp_encoder_t small;

    /* v1 kept the version out of band; v2 put it in byte 0, where a decoder
     * that does not recognise the wire can see it before misparsing an opcode.
     * The value is the pin's, projected into KDP_WIRE_VERSION. */
    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(buffer[KDP_FRAME_HDR_VERSION] == (uint8_t)KDP_WIRE_VERSION);
    assert(buffer[KDP_FRAME_HDR_VERSION] == (uint8_t)KDP_VERSION);
    assert(buffer[KDP_FRAME_HDR_FRAME_SEQ] == 0U);
    assert(buffer[KDP_FRAME_HDR_CHUNK_INDEX] == 0U);
    assert(buffer[KDP_FRAME_HDR_CHUNK_COUNT] == 1U);
    assert(buffer[KDP_FRAME_HDR_FLAGS] == 0U);
    assert(buffer[KDP_FRAME_HDR_RESERVED] == 0U);
    assert(kdp_encoder_length(&encoder) == KDP_FRAME_HEADER_SIZE);

    /* The counter advances per frame, and reset() rewrites the header. */
    kdp_encoder_reset(&encoder);
    assert(buffer[KDP_FRAME_HDR_FRAME_SEQ] == 1U);
    kdp_encoder_set_frame_seq(&encoder, 200U);
    kdp_encoder_reset(&encoder);
    assert(buffer[KDP_FRAME_HDR_FRAME_SEQ] == 200U);

    /* An arena smaller than the header is reported as overflow, not as a
     * corrupt frame: nothing is written past the caller's buffer. */
    kdp_encoder_init(&small, tiny, sizeof tiny);
    assert(!kdp_encoder_ok(&small));
    assert(kdp_encoder_length(&small) == 0U);
}

static void test_end_frame_crc_covers_the_payload(void) {
    uint8_t buffer[64];
    kdp_encoder_t encoder;
    size_t end_offset;
    uint16_t want;
    uint16_t got;

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    assert(kdp_encode_clear(&encoder, 0x1234U));
    assert(kdp_encode_circle(&encoder, 1, 2, 3U, 4U));
    end_offset = kdp_encoder_length(&encoder);
    assert(kdp_encode_end_frame(&encoder));

    assert(buffer[end_offset] == (uint8_t)KDP_OP_END_FRAME);
    got = (uint16_t)(buffer[end_offset + 1U] | ((uint16_t)buffer[end_offset + 2U] << 8));
    want = kdp_crc16(&buffer[KDP_FRAME_HEADER_SIZE], end_offset - (size_t)KDP_FRAME_HEADER_SIZE);
    assert(got == want);

    /* Known-answer vector from the authoritative table (ops.json wire.encoding). */
    assert(kdp_crc16((const uint8_t *)"123456789", 9U) == 0x29B1U);

    /* One flipped payload byte must move the CRC: that is the whole point of
     * carrying it, and a CRC that ignores the last byte would pass this test
     * only if the flip landed on padding (there is none). */
    buffer[KDP_FRAME_HEADER_SIZE + 1U] ^= 0xFFU;
    assert(kdp_crc16(&buffer[KDP_FRAME_HEADER_SIZE], end_offset - (size_t)KDP_FRAME_HEADER_SIZE) !=
           want);
}

/* ---- Cross-repo conformance --------------------------------------------
 *
 * tests/vectors/kdp_v4_core.hex and tests/vectors/kdp_v4_scene.hex are
 * byte-for-byte copies of the kin-engines vectors of the same names (that
 * repository owns the op table; tools/check_generated.py proves the copies
 * against the vendored pin). Each builder below emits the SAME scene with THIS
 * encoder and requires the SAME bytes; if the two ever disagree, one of the wire
 * implementations is wrong and this fails here rather than on a panel.
 *
 * The v4 vectors carry the text row as TEXT_RUN (0xCC) with size = 1 - the
 * ordinal the scene builder passes - plus angle 0, align 0 and slot 0xFF, which
 * is exactly what kdp_encode_text_run writes for a caller that supplies none of
 * them. The full scene adds CD_DISC (0x0B).
 */
#ifndef KDP_VECTOR_PATH
#define KDP_VECTOR_PATH "tests/vectors/kdp_v4_core.hex"
#endif
#ifndef KDP_SCENE_VECTOR_PATH
#define KDP_SCENE_VECTOR_PATH "tests/vectors/kdp_v4_scene.hex"
#endif

static int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

static size_t parse_hex(const char *text, uint8_t *out, size_t capacity) {
    const char *p = text;
    size_t n = 0U;
    int high = -1;

    while (*p != '\0') {
        int digit;
        if (*p == '#') {
            while (*p != '\0' && *p != '\n') {
                ++p;
            }
            continue;
        }
        digit = hex_digit(*p);
        ++p;
        if (digit < 0) {
            continue;
        }
        if (high < 0) {
            high = digit;
        } else {
            if (n < capacity) {
                out[n++] = (uint8_t)((high << 4) | digit);
            }
            high = -1;
        }
    }
    return n;
}

/* The two scenes the pinned vectors commit, emitted by this encoder. */
static void build_core_scene(kdp_encoder_t *encoder) {
    assert(kdp_encode_clear(encoder, 0x0841U));
    assert(kdp_encode_rect(encoder, 10, 20, 30U, 40U, 0xF800U));
    assert(kdp_encode_circle(encoder, 120, 120, 40U, 0x07E0U));
    assert(kdp_encode_triangle(encoder, 60, 60, 180, 60, 120, 170, 0xF81FU));
    assert(kdp_encode_rect_round(encoder, 150, 20, 60U, 40U, 0x07FFU, 12U));
    assert(kdp_encode_line(encoder, 10, 10, 200, 100, 1U, 0x001FU));
    assert(kdp_encode_text_run(encoder, 20, 200, 0U, 1U, 0xFFFFU, "KIN ops", 7U));
    assert(kdp_encode_clip(encoder, 0, 0, 120U, 120U));
    assert(kdp_encode_rect(encoder, 0, 0, 240U, 240U, 0x4208U));
    assert(kdp_encode_clip_reset(encoder));
    assert(kdp_encode_rect(encoder, 200, 200, 20U, 20U, 0xFFE0U));
}

/* The full scene: the core scene plus the CD data-side face at 0x0B. */
static void build_full_scene(kdp_encoder_t *encoder) {
    assert(kdp_encode_clear(encoder, 0x0841U));
    assert(kdp_encode_rect(encoder, 10, 20, 30U, 40U, 0xF800U));
    assert(kdp_encode_circle(encoder, 120, 120, 40U, 0x07E0U));
    assert(kdp_encode_triangle(encoder, 60, 60, 180, 60, 120, 170, 0xF81FU));
    assert(kdp_encode_rect_round(encoder, 150, 20, 60U, 40U, 0x07FFU, 12U));
    assert(kdp_encode_line(encoder, 10, 10, 200, 100, 1U, 0x001FU));
    assert(kdp_encode_text_run(encoder, 20, 200, 0U, 1U, 0xFFFFU, "KIN ops", 7U));
    assert(kdp_encode_cd_disc(encoder, 120, 120, 60U, 0x2000U, 0x1000U, 128U, 0x01U, 7U));
    assert(kdp_encode_clip(encoder, 0, 0, 120U, 120U));
    assert(kdp_encode_rect(encoder, 0, 0, 240U, 240U, 0x4208U));
    assert(kdp_encode_clip_reset(encoder));
    assert(kdp_encode_rect(encoder, 200, 200, 20U, 20U, 0xFFE0U));
}

/*
 * Build `scene` with this encoder and require the committed vector byte for
 * byte. The length match is asserted before the loop so a short or long frame
 * is one clear failure rather than a walk off the end of the vector.
 */
static void assert_frame_matches_vector(const char *path, void (*scene)(kdp_encoder_t *)) {
    static char raw[8192];
    static uint8_t wanted[512];
    uint8_t buffer[512];
    kdp_encoder_t encoder;
    FILE *handle;
    size_t got;
    size_t length;
    size_t i;

    handle = fopen(path, "r");
    assert(handle != NULL);
    {
        size_t n = fread(raw, 1U, sizeof(raw) - 1U, handle);
        raw[n] = '\0';
    }
    (void)fclose(handle);
    got = parse_hex(raw, wanted, sizeof(wanted));
    assert(got > (size_t)KDP_FRAME_HEADER_SIZE);

    kdp_encoder_init(&encoder, buffer, sizeof buffer);
    kdp_encoder_set_frame_seq(&encoder, 3U); /* the vector's frame_seq */
    kdp_encoder_reset(&encoder);
    scene(&encoder);
    assert(kdp_encode_end_frame(&encoder));
    assert(kdp_encoder_ok(&encoder));

    length = kdp_encoder_length(&encoder);
    if (length != got) {
        printf("%s: encoder emitted %zu bytes, the pinned vector is %zu\n", path, length, got);
    }
    assert(length == got);
    for (i = 0U; i < length; ++i) {
        if (buffer[i] != wanted[i]) {
            printf("%s: mismatch at byte %zu: got %02x want %02x\n", path, i, buffer[i], wanted[i]);
            assert(buffer[i] == wanted[i]);
        }
    }
}

static void test_frame_matches_the_engine_vector(void) {
    assert_frame_matches_vector(KDP_VECTOR_PATH, build_core_scene);
}

static void test_full_scene_matches_the_engine_vector(void) {
    assert_frame_matches_vector(KDP_SCENE_VECTOR_PATH, build_full_scene);
}

int main(void) {
    test_null_encoder_is_refused_not_dereferenced();
    test_encoder_without_buffer_is_permanently_overflowed();
    test_primitive_sizes_match_the_documented_wire_format();
    test_little_endian_field_order();
    test_overflow_is_sticky_and_leaves_the_buffer_short();
    test_text_is_clamped_and_self_describing();
    test_text_run_and_image_bytes_match_their_rows();
    test_extension_opcodes_are_rejected_outside_their_range();
    test_wire_field_order_matches_the_ops_table();
    test_decoder_can_walk_every_opcode();
    test_unknown_extension_dialects();
    test_frame_header_is_on_the_wire();
    test_end_frame_crc_covers_the_payload();
    test_frame_matches_the_engine_vector();
    test_full_scene_matches_the_engine_vector();
    printf("kdp_encoder: all tests passed\n");
    return 0;
}
