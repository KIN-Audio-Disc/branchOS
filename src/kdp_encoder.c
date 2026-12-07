/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_encoder.h"

#include <string.h>

#include "gyrfalcon_ops.h"

/*
 * The encoder owns the caller's buffer and the sticky overflow rule; the
 * generated emitter table in the pinned kin-engines owns the wire. Every op
 * below goes through gfx_emit_* or the generated writer, so an opcode, payload
 * size or field offset can no longer be restated here by hand.
 *
 * A local gfx_op_writer is opened on the current frame for each public call:
 * kdp_encoder_t keeps the public shape and its sticky flags, while the writer
 * supplies the generated reserve/CRC rules. No half-op can be exposed: the
 * writer commits length in gfx_op_reserve before the emitter fills fields.
 */

static bool open_writer(kdp_encoder_t *encoder, gfx_op_writer *writer) {
    if (encoder == NULL || encoder->overflow || encoder->buffer == NULL) {
        return false;
    }
    writer->buf = encoder->buffer;
    writer->cap = encoder->capacity;
    writer->len = encoder->length;
    writer->frame_seq = encoder->frame_seq;
    writer->open = 1;
    writer->ops = 0;
    writer->dropped = 0;
    return true;
}

static bool commit_writer(kdp_encoder_t *encoder, const gfx_op_writer *writer, int status) {
    if (status != GFX_OP_OK) {
        encoder->overflow = true;
        return false;
    }
    encoder->length = writer->len;
    return true;
}

/* Wire v8 owns ink in the style state op. The encoder keeps ONE mirror of
 * that record so its p5-shaped convenience functions can still take a colour
 * without restating an opcode: the generated emitter writes the bytes. */
typedef struct {
    uint8_t mask, fr, fg, fb, fa, sr, sg, sb, sa, tr, tg, tb, ta;
    uint8_t stroke_weight, text_stroke_weight, cap, join, blend;
} v7_style_state;

static v7_style_state g_style = {LK_STYLE_FILL_ON,
                                 0U,
                                 0U,
                                 0U,
                                 255U,
                                 0U,
                                 0U,
                                 0U,
                                 255U,
                                 0U,
                                 0U,
                                 0U,
                                 255U,
                                 0U,
                                 0U,
                                 LK_CAP_BUTT,
                                 LK_JOIN_MITER,
                                 LK_BLEND_SRC_OVER};

static void style_reset(void) {
    g_style.mask = LK_STYLE_FILL_ON;
    g_style.fr = 0U;
    g_style.fg = 0U;
    g_style.fb = 0U;
    g_style.fa = 255U;
    g_style.sr = 0U;
    g_style.sg = 0U;
    g_style.sb = 0U;
    g_style.sa = 255U;
    g_style.tr = 0U;
    g_style.tg = 0U;
    g_style.tb = 0U;
    g_style.ta = 255U;
    g_style.stroke_weight = 0U;
    g_style.text_stroke_weight = 0U;
    g_style.cap = LK_CAP_BUTT;
    g_style.join = LK_JOIN_MITER;
    g_style.blend = LK_BLEND_SRC_OVER;
}

static int style_flush(gfx_op_writer *writer) {
    return gfx_emit_style(writer, g_style.mask, g_style.fr, g_style.fg, g_style.fb, g_style.fa,
                          g_style.sr, g_style.sg, g_style.sb, g_style.sa, g_style.tr, g_style.tg,
                          g_style.tb, g_style.ta, g_style.stroke_weight, g_style.text_stroke_weight,
                          g_style.cap, g_style.join, g_style.blend);
}

static void put_ink(uint16_t colour, uint8_t *r, uint8_t *g, uint8_t *b, uint8_t *a) {
    const lk_rgba ink = gfx_rgb565_to_rgba(colour);
    *r = ink.r;
    *g = ink.g;
    *b = ink.b;
    *a = ink.a;
}

static int style_fill(gfx_op_writer *writer, uint16_t colour) {
    put_ink(colour, &g_style.fr, &g_style.fg, &g_style.fb, &g_style.fa);
    g_style.mask = (uint8_t)(g_style.mask | LK_STYLE_FILL_ON);
    return style_flush(writer);
}

static int style_stroke(gfx_op_writer *writer, uint16_t colour, int weight) {
    put_ink(colour, &g_style.sr, &g_style.sg, &g_style.sb, &g_style.sa);
    g_style.stroke_weight = (uint8_t)(weight < 0 ? 0 : weight > 255 ? 255 : weight);
    g_style.mask = (uint8_t)(g_style.mask | LK_STYLE_STROKE_ON);
    return style_flush(writer);
}

static int style_no_stroke(gfx_op_writer *writer) {
    g_style.mask = (uint8_t)(g_style.mask & ~LK_STYLE_STROKE_ON);
    return style_flush(writer);
}

/* A style op and its geometry MUST be emitted in that order. C does not fix
 * the evaluation order of function arguments, so callers assign each emitter's
 * result to a local before calling commit_writer. */

void kdp_encoder_init(kdp_encoder_t *encoder, uint8_t *buffer, size_t capacity) {
    if (encoder == NULL) {
        return;
    }
    encoder->buffer = buffer;
    encoder->capacity = (buffer == NULL) ? 0U : capacity;
    encoder->length = 0U;
    encoder->frame_seq = 0U;
    encoder->overflow = false;
    kdp_encoder_reset(encoder);
}

void kdp_encoder_set_frame_seq(kdp_encoder_t *encoder, uint8_t frame_seq) {
    if (encoder != NULL) {
        encoder->frame_seq = frame_seq;
    }
}

void kdp_encoder_reset(kdp_encoder_t *encoder) {
    gfx_op_writer writer;

    if (encoder == NULL) {
        return;
    }
    encoder->length = 0U;
    style_reset();
    if (encoder->buffer == NULL || gfx_op_begin(&writer, encoder->buffer, encoder->capacity,
                                                encoder->frame_seq) != GFX_OP_OK) {
        /* No usable arena (or one too short for a legal frame) is the same
         * permanent overflow as a frame that outgrew its buffer. */
        encoder->overflow = true;
        return;
    }
    encoder->length = gfx_op_frame_len(&writer);
    encoder->overflow = false;
    encoder->frame_seq++;
}

bool kdp_encoder_ok(const kdp_encoder_t *encoder) {
    return (encoder != NULL) && !encoder->overflow;
}

size_t kdp_encoder_length(const kdp_encoder_t *encoder) {
    return (encoder == NULL) ? 0U : encoder->length;
}

static bool emit_simple(kdp_encoder_t *encoder, int (*emit)(gfx_op_writer *, uint16_t),
                        uint16_t colour) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer, emit(&writer, colour));
}

bool kdp_encode_clear(kdp_encoder_t *encoder, uint16_t colour) {
    return emit_simple(encoder, gfx_emit_clear, colour);
}

bool kdp_encode_rect(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width, uint16_t height,
                     uint16_t colour) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    int style_rc = style_fill(&writer, colour);
    int op_rc = gfx_emit_rect(&writer, x, y, width, height, 0U);
    return commit_writer(encoder, &writer, (style_rc != GFX_OP_OK) ? style_rc : op_rc);
}

bool kdp_encode_rect_round(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width,
                           uint16_t height, uint16_t colour, uint8_t radius) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    int style_rc = style_fill(&writer, colour);
    int op_rc = gfx_emit_rect(&writer, x, y, width, height, radius);
    return commit_writer(encoder, &writer, (style_rc != GFX_OP_OK) ? style_rc : op_rc);
}

bool kdp_encode_circle(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y, uint16_t radius,
                       uint16_t colour) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    int style_rc = style_fill(&writer, colour);
    int op_rc = gfx_emit_ellipse(&writer, centre_x, centre_y, radius, radius);
    return commit_writer(encoder, &writer, (style_rc != GFX_OP_OK) ? style_rc : op_rc);
}

bool kdp_encode_line(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                     uint8_t width, uint16_t colour) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    int style_rc = style_stroke(&writer, colour, width);
    int op_rc = gfx_emit_line(&writer, x0, y0, x1, y1);
    return commit_writer(encoder, &writer, (style_rc != GFX_OP_OK) ? style_rc : op_rc);
}

bool kdp_encode_triangle(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                         int16_t x2, int16_t y2, uint16_t colour) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    int style_rc = style_fill(&writer, colour);
    int op_rc = gfx_emit_triangle(&writer, x0, y0, x1, y1, x2, y2);
    return commit_writer(encoder, &writer, (style_rc != GFX_OP_OK) ? style_rc : op_rc);
}

bool kdp_encode_cd_disc(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y, uint16_t radius,
                        uint16_t phase, uint16_t light, uint8_t gain, uint8_t flags, uint8_t seed) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(
        encoder, &writer,
        gfx_emit_cd_disc(&writer, centre_x, centre_y, radius, phase, light, gain, flags, seed));
}

static uint8_t gradient_stop_count(size_t count) {
    return (count > 255U) ? 255U : (uint8_t)count;
}

/* The generated emitters take the wire stop bytes, not the caller's padded
 * struct. Packing them here keeps the three-byte row in one authority. */
static void pack_stops(const kdp_gradient_stop_t *stops, uint8_t n, uint8_t *packed) {
    unsigned int i;
    for (i = 0U; i < (unsigned int)n; ++i) {
        gfxi_put_u8(&packed[(size_t)i * 3U], stops[i].pos);
        gfxi_put_u16(&packed[(size_t)i * 3U + 1U], stops[i].colour);
    }
}

bool kdp_encode_gradient_linear(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1,
                                int16_t y1, const kdp_gradient_stop_t *stops, size_t count) {
    gfx_op_writer writer;
    uint8_t packed[3U * 255U];
    uint8_t n;

    if (stops == NULL) {
        count = 0U;
    }
    n = gradient_stop_count(count);
    if (n != 0U) {
        pack_stops(stops, n, packed);
    }
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(
        encoder, &writer,
        gfx_emit_gradient_linear(&writer, x0, y0, x1, y1, n, 0U, (n == 0U) ? NULL : packed));
}

bool kdp_encode_gradient_radial(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y,
                                uint16_t radius, const kdp_gradient_stop_t *stops, size_t count) {
    gfx_op_writer writer;
    uint8_t packed[3U * 255U];
    uint8_t n;

    if (stops == NULL) {
        count = 0U;
    }
    n = gradient_stop_count(count);
    if (n != 0U) {
        pack_stops(stops, n, packed);
    }
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer,
                         gfx_emit_gradient_radial(&writer, centre_x, centre_y, radius, n, 0U,
                                                  (n == 0U) ? NULL : packed));
}

bool kdp_encode_text_run(kdp_encoder_t *encoder, int16_t x, int16_t y, uint8_t font_id,
                         uint8_t size, uint16_t colour, const char *utf8, size_t bytes) {
    gfx_op_writer writer;
    uint8_t length;

    if (utf8 == NULL) {
        bytes = 0U;
    }
    length = (bytes > KDP_TEXT_MAX_BYTES) ? (uint8_t)KDP_TEXT_MAX_BYTES : (uint8_t)bytes;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    (void)size; /* wire v8 carries a true Q8 em; this p5-shaped door bakes 8 px */
    int style_rc = style_fill(&writer, colour);
    int op_rc = gfx_emit_text(&writer, x, y, 0U, (uint16_t)(8U << 8), font_id, 0U, length, 0, 0, 0U,
                              (const uint8_t *)utf8);
    return commit_writer(encoder, &writer, (style_rc != GFX_OP_OK) ? style_rc : op_rc);
}

bool kdp_encode_image(kdp_encoder_t *encoder, uint16_t resource_id, int16_t x, int16_t y,
                      uint16_t width, uint16_t height, uint16_t angle, uint8_t flags,
                      uint8_t dither, uint8_t alpha) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(
        encoder, &writer,
        gfx_emit_image(&writer, resource_id, x, y, width, height, angle, flags, dither, alpha));
}

bool kdp_encode_clip(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width,
                     uint16_t height) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    /* The canonical scene turns the line's stroke bit off before clipping;
     * the v8 style state is still an op, so the mirror sees that decision. */
    int style_rc = style_no_stroke(&writer);
    int op_rc = gfx_emit_clip(&writer, x, y, width, height);
    return commit_writer(encoder, &writer, (style_rc != GFX_OP_OK) ? style_rc : op_rc);
}

bool kdp_encode_clip_reset(kdp_encoder_t *encoder) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer, gfx_emit_clip_reset(&writer));
}

bool kdp_encode_blend_mode(kdp_encoder_t *encoder, uint8_t mode) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    g_style.blend = mode;
    return commit_writer(encoder, &writer, style_flush(&writer));
}

bool kdp_encode_transform(kdp_encoder_t *encoder, const int32_t matrix[9]) {
    gfx_op_writer writer;
    uint8_t matrix36[36U];
    unsigned int i;

    if (matrix == NULL) {
        /* A dropped state op loses only that state; the client re-syncs on the
         * next checkpoint. Do not poison the rest of the frame. */
        return false;
    }
    for (i = 0U; i < 9U; ++i) {
        gfxi_put_u32(&matrix36[i * 4U], (uint32_t)matrix[i]);
    }
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer, gfx_emit_transform(&writer, matrix36));
}

bool kdp_encode_transform_reset(kdp_encoder_t *encoder) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer, gfx_emit_transform_reset(&writer));
}

bool kdp_encode_res_declare(kdp_encoder_t *encoder, uint16_t resource_id, uint8_t kind, uint8_t lod,
                            uint16_t width, uint16_t height, uint8_t format, uint32_t byte_length) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(
        encoder, &writer,
        gfx_emit_res_declare(&writer, resource_id, kind, lod, width, height, format, byte_length));
}

bool kdp_encode_res_chunk(kdp_encoder_t *encoder, uint16_t resource_id, uint32_t offset,
                          const uint8_t *data, uint16_t length) {
    gfx_op_writer writer;
    if (data == NULL) {
        length = 0U;
    }
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer,
                         gfx_emit_res_chunk(&writer, resource_id, offset, length, data));
}

bool kdp_encode_res_commit(kdp_encoder_t *encoder, uint16_t resource_id, uint32_t crc32) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer, gfx_emit_res_commit(&writer, resource_id, crc32));
}

bool kdp_encode_res_evict(kdp_encoder_t *encoder, uint16_t resource_id) {
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer, gfx_emit_res_evict(&writer, resource_id));
}

bool kdp_encode_font_face(kdp_encoder_t *encoder, uint8_t font_id, uint8_t flags, uint16_t weight,
                          uint8_t fallback_font_id, const char *family, size_t family_bytes) {
    gfx_op_writer writer;
    uint8_t length;

    if (family == NULL) {
        family_bytes = 0U;
    }
    length = (family_bytes > 255U) ? 255U : (uint8_t)family_bytes;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer,
                         gfx_emit_font_face(&writer, font_id, flags, weight, fallback_font_id,
                                            length, (const uint8_t *)family));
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
    gfx_op_writer writer;
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    return commit_writer(encoder, &writer, gfx_op_end(&writer));
}

bool kdp_encode_extension(kdp_encoder_t *encoder, uint8_t opcode, const uint8_t *payload,
                          size_t length) {
    gfx_op_writer writer;
    uint8_t *slot;

    if (opcode < (uint8_t)KDP_OP_EXTENSION_FIRST || length > 255U) {
        /* An extension that silently lost its tail would be undetectable at
         * the far end, because the length byte is what a skipping decoder
         * trusts. Refuse before touching the frame. */
        if (encoder != NULL) {
            encoder->overflow = true;
        }
        return false;
    }
    if (payload == NULL) {
        length = 0U;
    }
    if (!open_writer(encoder, &writer)) {
        return false;
    }
    slot = gfx_op_reserve(&writer, 1U + length);
    if (slot == NULL) {
        encoder->overflow = true;
        return false;
    }
    gfxi_put_u8(slot, opcode);
    gfxi_put_u8(slot + 1U, (uint8_t)length);
    if (length != 0U) {
        memcpy(slot + 2U, payload, length);
    }
    encoder->length = writer.len;
    return true;
}
