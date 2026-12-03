/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_encoder.h"

#include <string.h>

/*
 * Every field is written byte-wise. That costs a handful of instructions
 * against a packed struct cast, and buys freedom from alignment traps and from
 * the compiler's idea of struct layout - the wire format is defined by this
 * file alone, not by an ABI.
 *
 * v2 (docs/KDP_V2.md): draw ops carry their colour inline (self-contained),
 * and every frame is terminated by END_FRAME carrying the CRC-16 of the
 * display list, so a client can detect a corrupt frame and request a
 * checkpoint rather than render garbage.
 */

static bool reserve(kdp_encoder_t *encoder, size_t bytes) {
    /* kdp_encode_extension() already tolerates NULL, so NULL-tolerance is
     * intended: every encode path funnels through here first. */
    if (encoder == NULL) {
        return false;
    }
    if (encoder->overflow) {
        return false;
    }
    if (bytes > encoder->capacity - encoder->length) {
        encoder->overflow = true;
        return false;
    }
    return true;
}

static void put_u8(kdp_encoder_t *encoder, uint8_t value) {
    encoder->buffer[encoder->length++] = value;
}

static void put_u16(kdp_encoder_t *encoder, uint16_t value) {
    put_u8(encoder, (uint8_t)(value & 0xFFU));
    put_u8(encoder, (uint8_t)((value >> 8) & 0xFFU));
}

static void put_i16(kdp_encoder_t *encoder, int16_t value) {
    put_u16(encoder, (uint16_t)value);
}

static void put_u32(kdp_encoder_t *encoder, uint32_t value) {
    put_u16(encoder, (uint16_t)(value & 0xFFFFU));
    put_u16(encoder, (uint16_t)((value >> 16) & 0xFFFFU));
}

static void put_bytes(kdp_encoder_t *encoder, const void *data, size_t length) {
    if (length != 0U) {
        memcpy(&encoder->buffer[encoder->length], data, length);
        encoder->length += length;
    }
}

void kdp_encoder_init(kdp_encoder_t *encoder, uint8_t *buffer, size_t capacity) {
    if (encoder == NULL) {
        return;
    }
    encoder->buffer = buffer;
    encoder->capacity = (buffer == NULL) ? 0U : capacity;
    encoder->frame_seq = 0U;
    /* No usable buffer is reported the same way as a frame that got too big. */
    encoder->overflow = (encoder->capacity == 0U);
    kdp_encoder_reset(encoder);
}

void kdp_encoder_set_frame_seq(kdp_encoder_t *encoder, uint8_t frame_seq) {
    if (encoder == NULL) {
        return;
    }
    encoder->frame_seq = frame_seq;
}

void kdp_encoder_reset(kdp_encoder_t *encoder) {
    if (encoder == NULL) {
        return;
    }
    encoder->length = 0U;
    encoder->overflow = (encoder->capacity < (size_t)KDP_FRAME_HEADER_SIZE);
    if (encoder->overflow) {
        return;
    }

    /* The frame header is the encoder's, not the transport's: it describes the
     * display list that follows, and it is what makes the version check a wire
     * fact instead of an out-of-band assumption. */
    encoder->buffer[KDP_FRAME_HDR_VERSION] = (uint8_t)KDP_VERSION;
    encoder->buffer[KDP_FRAME_HDR_FRAME_SEQ] = encoder->frame_seq;
    encoder->buffer[KDP_FRAME_HDR_CHUNK_INDEX] = 0U;
    encoder->buffer[KDP_FRAME_HDR_CHUNK_COUNT] = 1U;
    encoder->buffer[KDP_FRAME_HDR_FLAGS] = 0U;
    encoder->buffer[KDP_FRAME_HDR_RESERVED] = 0U;
    encoder->length = (size_t)KDP_FRAME_HEADER_SIZE;
    encoder->frame_seq++;
}

bool kdp_encoder_ok(const kdp_encoder_t *encoder) {
    return (encoder != NULL) && !encoder->overflow;
}

size_t kdp_encoder_length(const kdp_encoder_t *encoder) {
    return (encoder == NULL) ? 0U : encoder->length;
}

bool kdp_encode_clear(kdp_encoder_t *encoder, uint16_t colour) {
    if (!reserve(encoder, 3U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_CLEAR);
    put_u16(encoder, colour);
    return true;
}

bool kdp_encode_rect(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width, uint16_t height,
                     uint16_t colour) {
    if (!reserve(encoder, 11U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_FILL_RECT);
    put_i16(encoder, x);
    put_i16(encoder, y);
    put_u16(encoder, width);
    put_u16(encoder, height);
    put_u16(encoder, colour);
    return true;
}

bool kdp_encode_rect_round(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width,
                           uint16_t height, uint16_t colour, uint8_t radius) {
    if (!reserve(encoder, 12U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_ROUND_RECT);
    put_i16(encoder, x);
    put_i16(encoder, y);
    put_u16(encoder, width);
    put_u16(encoder, height);
    put_u16(encoder, colour);
    put_u8(encoder, radius);
    return true;
}

bool kdp_encode_circle(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y, uint16_t radius,
                       uint16_t colour) {
    if (!reserve(encoder, 9U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_CIRCLE);
    put_i16(encoder, centre_x);
    put_i16(encoder, centre_y);
    put_u16(encoder, radius);
    put_u16(encoder, colour);
    return true;
}

bool kdp_encode_line(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                     uint8_t width, uint16_t colour) {
    if (!reserve(encoder, 12U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_LINE);
    put_i16(encoder, x0);
    put_i16(encoder, y0);
    put_i16(encoder, x1);
    put_i16(encoder, y1);
    put_u8(encoder, width);
    put_u16(encoder, colour);
    return true;
}

bool kdp_encode_triangle(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                         int16_t x2, int16_t y2, uint16_t colour) {
    if (!reserve(encoder, 15U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_TRIANGLE);
    put_i16(encoder, x0);
    put_i16(encoder, y0);
    put_i16(encoder, x1);
    put_i16(encoder, y1);
    put_i16(encoder, x2);
    put_i16(encoder, y2);
    put_u16(encoder, colour);
    return true;
}

bool kdp_encode_cd_disc(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y, uint16_t radius,
                        uint16_t phase, uint16_t light, uint8_t gain, uint8_t flags, uint8_t seed) {
    /* 1 op + i16 cx,cy (4) + u16 radius, phase, light (6) + u8 gain, flags,
     * seed (3) = 14 bytes, the pinned 13-byte payload (ops.json cd_disc). */
    if (!reserve(encoder, 14U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_CD_DISC);
    put_i16(encoder, centre_x);
    put_i16(encoder, centre_y);
    put_u16(encoder, radius);
    put_u16(encoder, phase);
    put_u16(encoder, light);
    put_u8(encoder, gain);
    put_u8(encoder, flags);
    put_u8(encoder, seed);
    return true;
}

static uint8_t gradient_stop_count(size_t count) {
    return (count > 255U) ? 255U : (uint8_t)count;
}

bool kdp_encode_gradient_linear(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1,
                                int16_t y1, const kdp_gradient_stop_t *stops, size_t count) {
    uint8_t n;
    unsigned int i;

    if (stops == NULL) {
        count = 0U;
    }
    n = gradient_stop_count(count);

    /* 1 op + i16 x0,y0,x1,y1 (8) + u8 n (1) + u8 reserved (1) + stops (3n). */
    if (!reserve(encoder, 11U + 3U * (size_t)n)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_GRADIENT_LINEAR);
    put_i16(encoder, x0);
    put_i16(encoder, y0);
    put_i16(encoder, x1);
    put_i16(encoder, y1);
    put_u8(encoder, n);
    put_u8(encoder, 0U); /* reserved; reconciles 10+3n (docs/KDP_V2.md §3.2) */
    for (i = 0U; i < (unsigned int)n; ++i) {
        put_u8(encoder, stops[i].pos);
        put_u16(encoder, stops[i].colour);
    }
    return true;
}

bool kdp_encode_gradient_radial(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y,
                                uint16_t radius, const kdp_gradient_stop_t *stops, size_t count) {
    uint8_t n;
    unsigned int i;

    if (stops == NULL) {
        count = 0U;
    }
    n = gradient_stop_count(count);

    /* 1 op + i16 cx,cy (4) + u16 r (2) + u8 n (1) + u8 reserved (1) + stops (3n). */
    if (!reserve(encoder, 9U + 3U * (size_t)n)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_GRADIENT_RADIAL);
    put_i16(encoder, centre_x);
    put_i16(encoder, centre_y);
    put_u16(encoder, radius);
    put_u8(encoder, n);
    put_u8(encoder, 0U); /* reserved; reconciles 8+3n (docs/KDP_V2.md §3.2) */
    for (i = 0U; i < (unsigned int)n; ++i) {
        put_u8(encoder, stops[i].pos);
        put_u16(encoder, stops[i].colour);
    }
    return true;
}

/*
 * The two asserts below are the only place in this file that states a field
 * width sum. They recompute the generated payload byte count from the widths
 * this encoder writes, so a pin that changed a field width fails at compile
 * time here instead of emitting a run the generated walk cannot step over.
 * Written field order: x(2) y(2) font(1) size(1) colour(2) angle_bam16(2)
 * align(1) slot(1) n(1).
 */
_Static_assert(2U + 2U + 1U + 1U + 2U + 2U + 1U + 1U + 1U == KDP_OP_TEXT_RUN_PAYLOAD,
               "kdp_encode_text_run field widths must sum to KDP_OP_TEXT_RUN_PAYLOAD");
/* res(2) x(2) y(2) w(2) h(2) angle(2) flags(1) dither(1) alpha(1). */
_Static_assert(2U + 2U + 2U + 2U + 2U + 2U + 1U + 1U + 1U == KDP_OP_IMAGE_PAYLOAD,
               "kdp_encode_image field widths must sum to KDP_OP_IMAGE_PAYLOAD");

bool kdp_encode_text_run(kdp_encoder_t *encoder, int16_t x, int16_t y, uint8_t font_id,
                         uint8_t size, uint16_t colour, const char *utf8, size_t bytes) {
    uint8_t length;

    if (utf8 == NULL) {
        bytes = 0U;
    }
    length = (bytes > KDP_TEXT_MAX_BYTES) ? (uint8_t)KDP_TEXT_MAX_BYTES : (uint8_t)bytes;

    if (!reserve(encoder, 1U + (size_t)KDP_OP_TEXT_RUN_PAYLOAD + (size_t)length)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_TEXT_RUN);
    put_i16(encoder, x);
    put_i16(encoder, y);
    put_u8(encoder, font_id);
    put_u8(encoder, size); /* wire ordinal, forwarded verbatim */
    put_u16(encoder, colour);
    /* Defaults for a caller that supplies neither align nor slot: LEFT, and
     * slot 0xFF = inline RGB565 from the payload colour. This producer never
     * emits palette_set (0xC4), so a slot < 3 would name palette state the peer
     * never received. No rotated-text verb exists, so angle is 0. */
    put_i16(encoder, 0);    /* angle_bam16 */
    put_u8(encoder, 0U);    /* align: 0 = LEFT */
    put_u8(encoder, 0xFFU); /* slot: 0xFF = inline colour */
    put_u8(encoder, length);
    put_bytes(encoder, utf8, length);
    return true;
}

/*
 * `resource_id` is wire offset 0, so it leads. The argument order after it is
 * the wire order, which makes a mis-ordered call site visible where it is
 * written rather than only in a byte diff.
 */
bool kdp_encode_image(kdp_encoder_t *encoder, uint16_t resource_id, int16_t x, int16_t y,
                      uint16_t width, uint16_t height, uint16_t angle, uint8_t flags,
                      uint8_t dither, uint8_t alpha) {
    if (!reserve(encoder, 1U + (size_t)KDP_OP_IMAGE_PAYLOAD)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_IMAGE);
    put_u16(encoder, resource_id);
    put_i16(encoder, x);
    put_i16(encoder, y);
    put_u16(encoder, width);
    put_u16(encoder, height);
    put_u16(encoder, angle);
    put_u8(encoder, flags);
    put_u8(encoder, dither);
    put_u8(encoder, alpha);
    return true;
}

bool kdp_encode_clip(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width,
                     uint16_t height) {
    if (!reserve(encoder, 9U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_CLIP);
    put_i16(encoder, x);
    put_i16(encoder, y);
    put_u16(encoder, width);
    put_u16(encoder, height);
    return true;
}

bool kdp_encode_clip_reset(kdp_encoder_t *encoder) {
    if (!reserve(encoder, 1U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_CLIP_RESET);
    return true;
}

bool kdp_encode_blend_mode(kdp_encoder_t *encoder, uint8_t mode) {
    if (!reserve(encoder, 2U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_BLEND_MODE);
    put_u8(encoder, mode);
    return true;
}

bool kdp_encode_transform(kdp_encoder_t *encoder, const int32_t matrix[9]) {
    unsigned int i;

    if (matrix == NULL) {
        /* A dropped state op loses only that state; the client re-syncs on the
         * next checkpoint. Do not poison the rest of the frame. */
        return false;
    }
    if (!reserve(encoder, 37U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_TRANSFORM);
    for (i = 0U; i < 9U; ++i) {
        put_u32(encoder, (uint32_t)matrix[i]);
    }
    return true;
}

bool kdp_encode_transform_reset(kdp_encoder_t *encoder) {
    if (!reserve(encoder, 1U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_TRANSFORM_RESET);
    return true;
}

bool kdp_encode_res_declare(kdp_encoder_t *encoder, uint16_t resource_id, uint8_t kind, uint8_t lod,
                            uint16_t width, uint16_t height, uint8_t format, uint32_t byte_length) {
    if (!reserve(encoder, 14U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_RES_DECLARE);
    put_u16(encoder, resource_id);
    put_u8(encoder, kind);
    put_u8(encoder, lod);
    put_u16(encoder, width);
    put_u16(encoder, height);
    put_u8(encoder, format);
    put_u32(encoder, byte_length);
    return true;
}

bool kdp_encode_res_chunk(kdp_encoder_t *encoder, uint16_t resource_id, uint32_t offset,
                          const uint8_t *data, uint16_t length) {
    if (data == NULL) {
        length = 0U;
    }
    if (!reserve(encoder, 9U + (size_t)length)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_RES_CHUNK);
    put_u16(encoder, resource_id);
    put_u32(encoder, offset);
    put_u16(encoder, length);
    put_bytes(encoder, data, length);
    return true;
}

bool kdp_encode_res_commit(kdp_encoder_t *encoder, uint16_t resource_id, uint32_t crc32) {
    if (!reserve(encoder, 7U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_RES_COMMIT);
    put_u16(encoder, resource_id);
    put_u32(encoder, crc32);
    return true;
}

bool kdp_encode_res_evict(kdp_encoder_t *encoder, uint16_t resource_id) {
    if (!reserve(encoder, 3U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_RES_EVICT);
    put_u16(encoder, resource_id);
    return true;
}

bool kdp_encode_font_face(kdp_encoder_t *encoder, uint8_t font_id, uint8_t flags, uint16_t weight,
                          uint8_t fallback_font_id, const char *family, size_t family_bytes) {
    uint8_t length;

    if (family == NULL) {
        family_bytes = 0U;
    }
    length = (family_bytes > 255U) ? 255U : (uint8_t)family_bytes;

    if (!reserve(encoder, 7U + (size_t)length)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_FONT_FACE);
    put_u8(encoder, font_id);
    put_u8(encoder, flags);
    put_u16(encoder, weight);
    put_u8(encoder, fallback_font_id);
    put_u8(encoder, length);
    put_bytes(encoder, family, length);
    return true;
}

uint16_t kdp_crc16(const uint8_t *bytes, size_t count) {
    uint16_t crc = 0xFFFFU;
    size_t i;
    int bit;

    if (bytes == NULL) {
        return crc;
    }
    for (i = 0U; i < count; ++i) {
        crc ^= (uint16_t)((uint16_t)bytes[i] << 8);
        for (bit = 0; bit < 8; ++bit) {
            if ((crc & 0x8000U) != 0U) {
                crc = (uint16_t)((uint16_t)(crc << 1) ^ 0x1021U);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

bool kdp_encode_end_frame(kdp_encoder_t *encoder) {
    size_t crc_offset;
    uint16_t crc;

    if (encoder == NULL || encoder->overflow) {
        return false;
    }
    /*
     * The CRC covers what is already in the frame, starting at the offset the
     * generated table names for the dialect the frame actually declares:
     * KDP_CRC_OFFSET(flags) is the payload (offset 6) for a flag-clear frame and
     * the 6-byte header too (offset 0) for a flagged one - the same expression
     * the pin's decoder CRCs from (the walk behind kdp_frame_decode(),
     * third_party/kin-engines/kdp/src/frame.c). Deriving the offset from
     * KDP_FRAME_HEADER_SIZE instead produced the right VALUE for the one
     * dialect this encoder writes and the wrong RULE for every other, which is
     * exactly how a flagged fixture came to store a payload-only CRC under a
     * header that says otherwise.
     *
     * Computed before the reserve so a rejected write cannot fold its own
     * opcode in; and from the flags byte IN the buffer, not a caller argument,
     * so a dialect declared in the header is the dialect CRC'd. length is at
     * least KDP_FRAME_HEADER_SIZE here (kdp_encoder_reset() flags a smaller
     * buffer as overflow) and KDP_CRC_OFFSET() only ever returns 0 or the
     * header size, so the span cannot underflow.
     */
    crc_offset = KDP_CRC_OFFSET(encoder->buffer[KDP_FRAME_HDR_FLAGS]);
    crc = kdp_crc16(&encoder->buffer[crc_offset], encoder->length - crc_offset);

    if (!reserve(encoder, 3U)) {
        return false;
    }
    put_u8(encoder, (uint8_t)KDP_OP_END_FRAME);
    put_u16(encoder, crc);
    return true;
}

/*
 * Escape hatch for a row this encoder does not model. It emits the LEGACY 1+n
 * shape: an extension opcode followed by a u8 payload length and the payload.
 *
 * That is the shape a FLAGGED frame carries (header KDP_FLAG_EXTENSIONS set), so
 * the frame this lands in must have that bit set: the strict flag-clear walk
 * closes the 0xC0-0xFF range and refuses an unknown extension by name rather
 * than guessing. No shipped path calls it; tools/kdp_fixture_builder.c is the one
 * caller, and only to build the extension_skip fixture.
 */
bool kdp_encode_extension(kdp_encoder_t *encoder, uint8_t opcode, const uint8_t *payload,
                          size_t length) {
    if (opcode < (uint8_t)KDP_OP_EXTENSION_FIRST || length > 255U) {
        /*
         * Refusing here rather than truncating is deliberate: an extension that
         * silently lost its tail would be undetectable at the far end, because
         * the length byte is exactly what a skipping decoder trusts.
         */
        if (encoder != NULL) {
            encoder->overflow = true;
        }
        return false;
    }
    if (payload == NULL) {
        length = 0U;
    }
    if (!reserve(encoder, 2U + length)) {
        return false;
    }
    put_u8(encoder, opcode);
    put_u8(encoder, (uint8_t)length);
    put_bytes(encoder, payload, length);
    return true;
}
