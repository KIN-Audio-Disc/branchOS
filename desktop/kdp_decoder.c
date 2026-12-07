/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP wire decoder implementation (desktop/kdp_decoder.h).
 *
 * Pure wire -> render-command translation: kdp_decode_frame() walks a
 * complete reassembled frame payload against the pinned length table,
 * verifies the END_FRAME CRC-16, and fills a command array. No state, no
 * rendering, no heap — freestanding C11, safe on strict-alignment targets
 * (all multi-byte fields are read byte-wise).
 */
#include "kdp_decoder.h"

#include <string.h>

/* ------------------------------------------------------------------ */
/* Byte readers (little-endian, unaligned-safe)                        */
/* ------------------------------------------------------------------ */

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static int16_t rd_i16(const uint8_t *p) {
    return (int16_t)rd_u16(p);
}

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)rd_u16(p) | ((uint32_t)rd_u16(p + 2) << 16);
}

/* ------------------------------------------------------------------ */
/* CRC-16/CCITT-FALSE                                                 */
/* ------------------------------------------------------------------ */

/* Frozen by kin-engines gyrfalcon/ops/ops.json `wire.encoding.crc16` and by
 * src/kdp_protocol.h: poly 0x1021, init 0xFFFF, no input or output reflection,
 * no final XOR. Check value for "123456789" is 0x29B1. This is the END_FRAME
 * integrity check of docs/KDP.md §3.2, and it is what
 * tests/vectors/kdp_v8_core.hex carries byte-for-byte.
 *
 * This function used to be CRC-16/ARC (reflected 0xA001, init 0x0000, check
 * 0xBB3D), which is a different wire: the device encoder on this template's
 * other line has always emitted CCITT-FALSE, so the two ends could not agree.
 * See docs/CONSOLIDATION-2026-11-09.md. */
uint16_t kdp_decode_crc16(const uint8_t *data, size_t length) {
    uint16_t crc = 0xFFFFU;
    for (size_t i = 0U; i < length; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int bit = 0; bit < 8; bit++) {
            crc = (uint16_t)((crc & 0x8000U) ? ((uint16_t)(crc << 1) ^ 0x1021U)
                                             : (uint16_t)(crc << 1));
        }
    }
    return crc;
}

/* ------------------------------------------------------------------ */
/* Chunk header                                                        */
/* ------------------------------------------------------------------ */

bool kdp_parse_chunk_header(const uint8_t *chunk, size_t length, kdp_chunk_header_t *out) {
    if (chunk == NULL || out == NULL || length < KDP_CHUNK_HEADER_SIZE) {
        return false;
    }
    kdp_chunk_header_t h;
    h.version = chunk[0];
    h.frame_seq = chunk[1];
    h.chunk_index = chunk[2];
    h.chunk_count = chunk[3];
    h.flags = chunk[4];
    h.reserved = chunk[5];
    if (h.version != KDP_VERSION || h.chunk_count == 0U || h.chunk_index >= h.chunk_count) {
        return false;
    }
    *out = h;
    return true;
}

/* ------------------------------------------------------------------ */
/* Command decoding                                                    */
/* ------------------------------------------------------------------ */

const char *kdp_decode_op_name(uint8_t opcode) {
    switch (opcode) {
    case KDP_OP_END_FRAME:
        return "END_FRAME";
    case KDP_OP_CLEAR:
        return "CLEAR";
    case KDP_OP_STYLE:
        return "STYLE";
    case KDP_OP_RECT:
        return "RECT";
    case KDP_OP_LINE:
        return "LINE";
    case KDP_OP_TRIANGLE:
        return "TRIANGLE";
    case KDP_OP_GRADIENT_LINEAR:
        return "GRADIENT_LINEAR";
    case KDP_OP_GRADIENT_RADIAL:
        return "GRADIENT_RADIAL";
    case KDP_OP_CD_DISC:
        return "CD_DISC";
    case KDP_OP_CLIP:
        return "CLIP";
    case KDP_OP_CLIP_RESET:
        return "CLIP_RESET";
    case KDP_OP_TRANSFORM:
        return "TRANSFORM";
    case KDP_OP_TRANSFORM_RESET:
        return "TRANSFORM_RESET";
    case KDP_OP_PUSH:
        return "PUSH";
    case KDP_OP_POP:
        return "POP";
    case KDP_OP_RING:
        return "RING";
    case KDP_OP_ARC:
        return "ARC";
    case KDP_OP_ELLIPSE:
        return "ELLIPSE";
    case KDP_OP_POLYGON:
        return "POLYGON";
    case KDP_OP_CURVE:
        return "CURVE";
    case KDP_OP_RES_DECLARE:
        return "RES_DECLARE";
    case KDP_OP_RES_CHUNK:
        return "RES_CHUNK";
    case KDP_OP_RES_COMMIT:
        return "RES_COMMIT";
    case KDP_OP_RES_EVICT:
        return "RES_EVICT";
    case KDP_OP_FONT_FACE:
        return "FONT_FACE";
    case KDP_OP_INPUT_DESC:
        return "INPUT_DESC";
    case KDP_OP_INPUT_STATE:
        return "INPUT_STATE";
    case KDP_OP_TEXT:
        return "TEXT";
    case KDP_OP_TEXT_SHADOW:
        return "TEXT_SHADOW";
    case KDP_OP_POINT:
        return "POINT";
    case KDP_OP_COVERAGE_BLIT:
        return "COVERAGE_BLIT";
    case KDP_OP_IMAGE:
        return "IMAGE";
    case KDP_OP_STATE_CORE:
        return "STATE_CORE";
    case KDP_OP_STATE_HOST:
        return "STATE_HOST";
    default:
        break;
    }
    if (opcode >= (uint8_t)KDP_OP_EXTENSION_FIRST) {
        return "EXT";
    }
    return "UNKNOWN";
}

static void decode_stops(kdp_cmd_t *cmd, const uint8_t *p, size_t count) {
    size_t n = count;
    if (n > KDP_MAX_STOPS) {
        n = KDP_MAX_STOPS;
    }
    for (size_t i = 0U; i < n; i++) {
        cmd->stops[i].pos = p[i * 3U];
        cmd->stops[i].colour = rd_u16(p + i * 3U + 1U);
    }
    cmd->stop_count = (uint8_t)n;
}

/* Fill `cmd` from one op at `frame + off`; payload starts at off+1. */
static void decode_op(const uint8_t *frame, size_t off, kdp_cmd_t *cmd) {
    const uint8_t *p = frame + off + 1U;
    memset(cmd, 0, sizeof(*cmd));
    cmd->opcode = frame[off];

    switch (cmd->opcode) {
    case KDP_OP_END_FRAME:
        cmd->crc16 = rd_u16(p + KDP_OP_END_FRAME_CRC16_OFF);
        break;
    case KDP_OP_CLEAR:
        cmd->colour = rd_u16(p + KDP_OP_CLEAR_COLOUR_OFF);
        break;
    case KDP_OP_STYLE:
        /* The v8 ink authority. Every byte below is a generated offset: no
         * colour is read from a geometry op. */
        cmd->style.mask = p[KDP_OP_STYLE_MASK_OFF];
        cmd->style.fill_r = p[KDP_OP_STYLE_FILL_R_OFF];
        cmd->style.fill_g = p[KDP_OP_STYLE_FILL_G_OFF];
        cmd->style.fill_b = p[KDP_OP_STYLE_FILL_B_OFF];
        cmd->style.fill_a = p[KDP_OP_STYLE_FILL_A_OFF];
        cmd->style.stroke_r = p[KDP_OP_STYLE_STROKE_R_OFF];
        cmd->style.stroke_g = p[KDP_OP_STYLE_STROKE_G_OFF];
        cmd->style.stroke_b = p[KDP_OP_STYLE_STROKE_B_OFF];
        cmd->style.stroke_a = p[KDP_OP_STYLE_STROKE_A_OFF];
        cmd->style.text_r = p[KDP_OP_STYLE_TEXT_R_OFF];
        cmd->style.text_g = p[KDP_OP_STYLE_TEXT_G_OFF];
        cmd->style.text_b = p[KDP_OP_STYLE_TEXT_B_OFF];
        cmd->style.text_a = p[KDP_OP_STYLE_TEXT_A_OFF];
        cmd->style.stroke_weight = p[KDP_OP_STYLE_STROKE_WEIGHT_OFF];
        cmd->style.text_stroke_weight = p[KDP_OP_STYLE_TEXT_STROKE_WEIGHT_OFF];
        cmd->style.cap = p[KDP_OP_STYLE_CAP_OFF];
        cmd->style.join = p[KDP_OP_STYLE_JOIN_OFF];
        cmd->style.blend = p[KDP_OP_STYLE_BLEND_OFF];
        break;
    case KDP_OP_RECT:
        /* Unified rect: geometry only, radius included. */
        cmd->x0 = rd_i16(p + KDP_OP_RECT_X_OFF);
        cmd->y0 = rd_i16(p + KDP_OP_RECT_Y_OFF);
        cmd->w = rd_u16(p + KDP_OP_RECT_W_OFF);
        cmd->h = rd_u16(p + KDP_OP_RECT_H_OFF);
        cmd->radius = p[KDP_OP_RECT_RADIUS_OFF];
        break;
    case KDP_OP_ELLIPSE:
        cmd->cx = rd_i16(p + KDP_OP_ELLIPSE_CX_OFF);
        cmd->cy = rd_i16(p + KDP_OP_ELLIPSE_CY_OFF);
        cmd->rx = rd_u16(p + KDP_OP_ELLIPSE_RX_OFF);
        cmd->ry = rd_u16(p + KDP_OP_ELLIPSE_RY_OFF);
        break;
    case KDP_OP_LINE:
        cmd->x0 = rd_i16(p + KDP_OP_LINE_X0_OFF);
        cmd->y0 = rd_i16(p + KDP_OP_LINE_Y0_OFF);
        cmd->x1 = rd_i16(p + KDP_OP_LINE_X1_OFF);
        cmd->y1 = rd_i16(p + KDP_OP_LINE_Y1_OFF);
        break;
    case KDP_OP_TEXT:
        /* Every offset below is the generated KDP_OP_TEXT_<FIELD>_OFF; the
         * utf8 blob begins after the generated fixed payload. */
        cmd->x0 = rd_i16(p + KDP_OP_TEXT_X_OFF);
        cmd->y0 = rd_i16(p + KDP_OP_TEXT_Y_OFF);
        cmd->text_angle_bam16 = rd_u16(p + KDP_OP_TEXT_ANGLE_BAM16_OFF);
        cmd->em_q8 = rd_u16(p + KDP_OP_TEXT_EM_Q8_OFF);
        cmd->font = p[KDP_OP_TEXT_FONT_OFF];
        cmd->align = p[KDP_OP_TEXT_ALIGN_OFF];
        cmd->data_len = p[KDP_OP_TEXT_N_OFF];
        cmd->tracking_q8 = rd_i16(p + KDP_OP_TEXT_TRACKING_Q8_OFF);
        cmd->word_q8 = rd_i16(p + KDP_OP_TEXT_WORD_Q8_OFF);
        cmd->text_flags = p[KDP_OP_TEXT_FLAGS_OFF];
        cmd->data = (cmd->data_len > 0U) ? (p + KDP_OP_TEXT_PAYLOAD) : NULL;
        break;
    case KDP_OP_TEXT_SHADOW:
        cmd->shadow.enable = p[KDP_OP_TEXT_SHADOW_ENABLE_OFF];
        cmd->shadow.colour = p[KDP_OP_TEXT_SHADOW_COLOUR_OFF];
        cmd->shadow.opacity = p[KDP_OP_TEXT_SHADOW_OPACITY_OFF];
        cmd->shadow.reserved = p[KDP_OP_TEXT_SHADOW_RESERVED_OFF];
        cmd->shadow.angle_bam16 = rd_u16(p + KDP_OP_TEXT_SHADOW_ANGLE_BAM16_OFF);
        cmd->shadow.distance_q8 = rd_i16(p + KDP_OP_TEXT_SHADOW_DISTANCE_Q8_OFF);
        cmd->shadow.blur_q8 = rd_u16(p + KDP_OP_TEXT_SHADOW_BLUR_Q8_OFF);
        cmd->shadow.grow_q8 = rd_i16(p + KDP_OP_TEXT_SHADOW_GROW_Q8_OFF);
        break;
    case KDP_OP_IMAGE:
        cmd->res = rd_u16(p + KDP_OP_IMAGE_RES_OFF);
        cmd->x0 = rd_i16(p + KDP_OP_IMAGE_X_OFF);
        cmd->y0 = rd_i16(p + KDP_OP_IMAGE_Y_OFF);
        cmd->w = rd_u16(p + KDP_OP_IMAGE_W_OFF);
        cmd->h = rd_u16(p + KDP_OP_IMAGE_H_OFF);
        cmd->img_angle_bam16 = rd_u16(p + KDP_OP_IMAGE_ANGLE_OFF);
        cmd->img_flags = p[KDP_OP_IMAGE_FLAGS_OFF];
        cmd->dither = p[KDP_OP_IMAGE_DITHER_OFF];
        cmd->alpha = p[KDP_OP_IMAGE_ALPHA_OFF];
        break;
    case KDP_OP_TRIANGLE:
        cmd->x0 = rd_i16(p + KDP_OP_TRIANGLE_X0_OFF);
        cmd->y0 = rd_i16(p + KDP_OP_TRIANGLE_Y0_OFF);
        cmd->x1 = rd_i16(p + KDP_OP_TRIANGLE_X1_OFF);
        cmd->y1 = rd_i16(p + KDP_OP_TRIANGLE_Y1_OFF);
        cmd->x2 = rd_i16(p + KDP_OP_TRIANGLE_X2_OFF);
        cmd->y2 = rd_i16(p + KDP_OP_TRIANGLE_Y2_OFF);
        break;
    case KDP_OP_GRADIENT_LINEAR:
        cmd->x0 = rd_i16(p + KDP_OP_GRADIENT_LINEAR_X0_OFF);
        cmd->y0 = rd_i16(p + KDP_OP_GRADIENT_LINEAR_Y0_OFF);
        cmd->x1 = rd_i16(p + KDP_OP_GRADIENT_LINEAR_X1_OFF);
        cmd->y1 = rd_i16(p + KDP_OP_GRADIENT_LINEAR_Y1_OFF);
        cmd->data_len = p[KDP_OP_GRADIENT_LINEAR_COUNT_OFF];
        decode_stops(cmd, p + KDP_OP_GRADIENT_LINEAR_PAYLOAD, cmd->data_len);
        break;
    case KDP_OP_GRADIENT_RADIAL:
        cmd->cx = rd_i16(p + KDP_OP_GRADIENT_RADIAL_CX_OFF);
        cmd->cy = rd_i16(p + KDP_OP_GRADIENT_RADIAL_CY_OFF);
        cmd->r = rd_u16(p + KDP_OP_GRADIENT_RADIAL_R_OFF);
        cmd->data_len = p[KDP_OP_GRADIENT_RADIAL_COUNT_OFF];
        decode_stops(cmd, p + KDP_OP_GRADIENT_RADIAL_PAYLOAD, cmd->data_len);
        break;
    case KDP_OP_CLIP:
        cmd->x0 = rd_i16(p + KDP_OP_CLIP_X_OFF);
        cmd->y0 = rd_i16(p + KDP_OP_CLIP_Y_OFF);
        cmd->w = rd_u16(p + KDP_OP_CLIP_W_OFF);
        cmd->h = rd_u16(p + KDP_OP_CLIP_H_OFF);
        break;
    case KDP_OP_CLIP_RESET:
        break;
    case KDP_OP_TRANSFORM:
        for (int i = 0; i < 9; i++) {
            uint32_t v = rd_u32(p + (size_t)i * 4U);
            cmd->matrix[i] = (int32_t)v;
        }
        break;
    case KDP_OP_TRANSFORM_RESET:
        break;
    case KDP_OP_RES_DECLARE:
        cmd->res = rd_u16(p + KDP_OP_RES_DECLARE_RES_OFF);
        cmd->kind = p[KDP_OP_RES_DECLARE_KIND_OFF];
        cmd->lod = p[KDP_OP_RES_DECLARE_LOD_OFF];
        cmd->w = rd_u16(p + KDP_OP_RES_DECLARE_W_OFF);
        cmd->h = rd_u16(p + KDP_OP_RES_DECLARE_H_OFF);
        cmd->fmt = p[KDP_OP_RES_DECLARE_FMT_OFF];
        cmd->byte_length = rd_u32(p + KDP_OP_RES_DECLARE_BYTES_OFF);
        break;
    case KDP_OP_RES_CHUNK:
        cmd->res = rd_u16(p + KDP_OP_RES_CHUNK_RES_OFF);
        cmd->offset = rd_u32(p + KDP_OP_RES_CHUNK_OFFSET_OFF);
        cmd->data_len = rd_u16(p + KDP_OP_RES_CHUNK_N_OFF);
        cmd->data = (cmd->data_len > 0U) ? (p + KDP_OP_RES_CHUNK_PAYLOAD) : NULL;
        break;
    case KDP_OP_RES_COMMIT:
        cmd->res = rd_u16(p + KDP_OP_RES_COMMIT_RES_OFF);
        cmd->crc32 = rd_u32(p + KDP_OP_RES_COMMIT_CRC32_OFF);
        break;
    case KDP_OP_RES_EVICT:
        cmd->res = rd_u16(p + KDP_OP_RES_EVICT_RES_OFF);
        break;
    case KDP_OP_FONT_FACE:
        cmd->font = p[KDP_OP_FONT_FACE_FONT_OFF];
        cmd->flags = p[KDP_OP_FONT_FACE_FLAGS_OFF];
        cmd->weight = rd_u16(p + KDP_OP_FONT_FACE_WEIGHT_OFF);
        cmd->fallback = p[KDP_OP_FONT_FACE_FALLBACK_OFF];
        cmd->data_len = p[KDP_OP_FONT_FACE_N_OFF];
        cmd->data = (cmd->data_len > 0U) ? (p + KDP_OP_FONT_FACE_PAYLOAD) : NULL;
        break;
    default:
        /* Extension range. The two desktop-pinned rows are FIXED table payloads
         * in the flag-clear walk, so every field is read from its generated
         * offset and the payload length is the table's own - never p[0], which
         * for INPUT_DESC is the encoder count. Any other extension row keeps
         * the explicit length byte + raw bytes treatment. */
        if (cmd->opcode == KDP_EXT_INPUT_DESC) {
            cmd->data = p;
            cmd->data_len = KDP_OP_INPUT_DESC_PAYLOAD;
            cmd->input_encoders = p[KDP_OP_INPUT_DESC_ENCODERS_OFF];
            cmd->input_buttons = p[KDP_OP_INPUT_DESC_BUTTONS_OFF];
            cmd->input_flags = p[KDP_OP_INPUT_DESC_FLAGS_OFF];
            cmd->input_resolution = rd_u16(p + KDP_OP_INPUT_DESC_ENCODER_RESOLUTION_OFF);
        } else if (cmd->opcode == KDP_EXT_INPUT_STATE) {
            cmd->data = p;
            cmd->data_len = KDP_OP_INPUT_STATE_PAYLOAD;
            cmd->input_encoders = p[KDP_OP_INPUT_STATE_ENC_OFF];
            cmd->input_position = rd_i16(p + KDP_OP_INPUT_STATE_POSITION_OFF);
            cmd->input_pressed = p[KDP_OP_INPUT_STATE_PRESSED_MASK_OFF];
            cmd->input_last_seq = p[KDP_OP_INPUT_STATE_LAST_BTN_SEQ_OFF];
        } else {
            cmd->data_len = (p[0] > 0U) ? (size_t)p[0] : 0U;
            cmd->data = (cmd->data_len > 0U) ? (p + 1) : NULL;
        }
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Frame walk                                                          */
/* ------------------------------------------------------------------ */

kdp_decode_result_t kdp_decode_frame(const uint8_t *frame, size_t length, kdp_cmd_t *commands,
                                     size_t commands_capacity) {
    kdp_decode_result_t result;
    memset(&result, 0, sizeof(result));
    result.status = KDP_DECODE_NO_END_FRAME;

    if (frame == NULL || length == 0U) {
        return result;
    }

    /* Walk every op. END_FRAME is an ordinary op here: a CHECKPOINT payload
     * is the byte-preserving concatenation of the last KDP_CHECKPOINT_DEPTH
     * completed frames' ops (each still carrying its own historical
     * END_FRAME) followed by the current frame's ops and one final
     * END_FRAME covering the whole prefix (docs/KDP.md, checkpoint section).
     * Only the FINAL END_FRAME is validated. */
    size_t off = 0U;
    size_t end_frame_offset = length; /* where the last END_FRAME's opcode was */
    bool ended = false;

    while (off < length) {
        uint8_t opcode = frame[off];
        size_t payload_bytes;
        size_t consumed;

        if (result.op_count >= KDP_MAX_FRAME_OPS) {
            result.status = KDP_DECODE_TOO_COMPLEX;
            return result;
        }
        if (!kdp_decode_op_payload_length(opcode, frame + off + 1U, length - off - 1U,
                                          KDP_FRAME_FLAGS_CLEAR, &payload_bytes)) {
            result.status = KDP_DECODE_UNKNOWN_OP;
            return result;
        }
        consumed = 1U + payload_bytes;
        if (consumed > length - off) {
            result.status = KDP_DECODE_TRUNCATED_OP;
            return result;
        }

        if (commands != NULL && result.op_count < commands_capacity) {
            decode_op(frame, off, &commands[result.op_count]);
        }
        result.op_count++;

        if (opcode == KDP_OP_END_FRAME) {
            end_frame_offset = off;
            ended = true;
        }
        off += consumed;
    }

    const size_t end_frame_bytes = 1U + (size_t)KDP_OP_END_FRAME_PAYLOAD;
    if (!ended || end_frame_offset + end_frame_bytes != length) {
        /* No trailing END_FRAME, or bytes after the last END_FRAME. */
        result.status = end_frame_offset + end_frame_bytes == length ? KDP_DECODE_NO_END_FRAME
                                                                     : KDP_DECODE_TRAILING_BYTES;
        return result;
    }

    result.end_frame_offset = end_frame_offset;
    result.frame_bytes = length;
    result.crc_wire = rd_u16(frame + end_frame_offset + 1U);
    /* The final END_FRAME's CRC covers the entire prefix payload. */
    result.crc_computed = kdp_decode_crc16(frame, end_frame_offset);
    if (result.crc_wire != result.crc_computed) {
        result.status = KDP_DECODE_CRC_MISMATCH;
        return result;
    }

    result.status = KDP_DECODE_OK;
    return result;
}
