/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP v2 wire decoder implementation (desktop/kdp_v2_decoder.h).
 *
 * Pure wire -> render-command translation: kdp_v2_decode_frame() walks a
 * complete reassembled frame payload against the frozen v2 length table,
 * verifies the END_FRAME CRC-16, and fills a command array. No state, no
 * rendering, no heap — freestanding C11, safe on strict-alignment targets
 * (all multi-byte fields are read byte-wise).
 */
#include "kdp_v2_decoder.h"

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
 * integrity check of docs/KDP_V2.md §3.2, and it is what
 * tests/vectors/kdp_v2_core.hex carries byte-for-byte.
 *
 * This function used to be CRC-16/ARC (reflected 0xA001, init 0x0000, check
 * 0xBB3D), which is a different wire: the device encoder on this template's
 * other line has always emitted CCITT-FALSE, so the two ends could not agree.
 * See docs/CONSOLIDATION-2026-11-09.md. */
uint16_t kdp_v2_crc16(const uint8_t *data, size_t length) {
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

bool kdp_v2_parse_chunk_header(const uint8_t *chunk, size_t length, kdp_v2_chunk_header_t *out) {
    if (chunk == NULL || out == NULL || length < KDP_V2_CHUNK_HEADER_SIZE) {
        return false;
    }
    kdp_v2_chunk_header_t h;
    h.version = chunk[0];
    h.frame_seq = chunk[1];
    h.chunk_index = chunk[2];
    h.chunk_count = chunk[3];
    h.flags = chunk[4];
    h.reserved = chunk[5];
    if (h.version != KDP_V2_VERSION || h.chunk_count == 0U || h.chunk_index >= h.chunk_count) {
        return false;
    }
    *out = h;
    return true;
}

/* ------------------------------------------------------------------ */
/* Command decoding                                                    */
/* ------------------------------------------------------------------ */

const char *kdp_v2_op_name(uint8_t opcode) {
    switch (opcode) {
    case KDP_V2_OP_END_FRAME:
        return "END_FRAME";
    case KDP_V2_OP_CLEAR:
        return "CLEAR";
    case KDP_V2_OP_RECT:
        return "RECT";
    case KDP_V2_OP_RECT_ROUND:
        return "RECT_ROUND";
    case KDP_V2_OP_CIRCLE:
        return "CIRCLE";
    case KDP_V2_OP_LINE:
        return "LINE";
    case KDP_V2_OP_TRIANGLE:
        return "TRIANGLE";
    case KDP_V2_OP_GRADIENT_LINEAR:
        return "GRADIENT_LINEAR";
    case KDP_V2_OP_GRADIENT_RADIAL:
        return "GRADIENT_RADIAL";
    case KDP_V2_OP_CLIP:
        return "CLIP";
    case KDP_V2_OP_CLIP_RESET:
        return "CLIP_RESET";
    case KDP_V2_OP_BLEND_MODE:
        return "BLEND_MODE";
    case KDP_V2_OP_TRANSFORM:
        return "TRANSFORM";
    case KDP_V2_OP_TRANSFORM_RESET:
        return "TRANSFORM_RESET";
    case KDP_V2_OP_RES_DECLARE:
        return "RES_DECLARE";
    case KDP_V2_OP_RES_CHUNK:
        return "RES_CHUNK";
    case KDP_V2_OP_RES_COMMIT:
        return "RES_COMMIT";
    case KDP_V2_OP_RES_EVICT:
        return "RES_EVICT";
    case KDP_V2_OP_FONT_FACE:
        return "FONT_FACE";
    case KDP_V2_OP_IMAGE:
        return "IMAGE";
    case KDP_V2_OP_TEXT_RUN:
        return "TEXT_RUN";
    default:
        break;
    }
    if (opcode >= (uint8_t)KDP_V2_OP_EXTENSION_FIRST) {
        return "EXT";
    }
    return "UNKNOWN";
}

static void decode_stops(kdp_v2_cmd_t *cmd, const uint8_t *p, size_t count) {
    size_t n = count;
    if (n > KDP_V2_MAX_STOPS) {
        n = KDP_V2_MAX_STOPS;
    }
    for (size_t i = 0U; i < n; i++) {
        cmd->stops[i].pos = p[i * 3U];
        cmd->stops[i].colour = rd_u16(p + i * 3U + 1U);
    }
    cmd->stop_count = (uint8_t)n;
}

/* Fill `cmd` from one op at `frame + off`; payload starts at off+1. */
static void decode_op(const uint8_t *frame, size_t off, kdp_v2_cmd_t *cmd) {
    const uint8_t *p = frame + off + 1U;
    memset(cmd, 0, sizeof(*cmd));
    cmd->opcode = frame[off];

    switch (cmd->opcode) {
    case KDP_V2_OP_END_FRAME:
        cmd->crc16 = rd_u16(p);
        break;
    case KDP_V2_OP_CLEAR:
        cmd->colour = rd_u16(p);
        break;
    case KDP_V2_OP_RECT:
        cmd->x0 = rd_i16(p);
        cmd->y0 = rd_i16(p + 2);
        cmd->w = rd_u16(p + 4);
        cmd->h = rd_u16(p + 6);
        cmd->colour = rd_u16(p + 8);
        break;
    case KDP_V2_OP_RECT_ROUND:
        cmd->x0 = rd_i16(p);
        cmd->y0 = rd_i16(p + 2);
        cmd->w = rd_u16(p + 4);
        cmd->h = rd_u16(p + 6);
        cmd->colour = rd_u16(p + 8);
        cmd->radius = p[10];
        break;
    case KDP_V2_OP_CIRCLE:
        cmd->cx = rd_i16(p);
        cmd->cy = rd_i16(p + 2);
        cmd->r = rd_u16(p + 4);
        cmd->colour = rd_u16(p + 6);
        break;
    case KDP_V2_OP_LINE:
        cmd->x0 = rd_i16(p);
        cmd->y0 = rd_i16(p + 2);
        cmd->x1 = rd_i16(p + 4);
        cmd->y1 = rd_i16(p + 6);
        cmd->width = p[8];
        cmd->colour = rd_u16(p + 9);
        break;
    case KDP_V2_OP_TEXT_RUN:
        /* Every offset below is the generated KDP_OP_TEXT_RUN_<FIELD>_OFF:
         * no field position is typed here. */
        cmd->x0 = rd_i16(p + KDP_OP_TEXT_RUN_X_OFF);
        cmd->y0 = rd_i16(p + KDP_OP_TEXT_RUN_Y_OFF);
        cmd->font = p[KDP_OP_TEXT_RUN_FONT_OFF];
        cmd->size = p[KDP_OP_TEXT_RUN_SIZE_OFF];
        cmd->colour = rd_u16(p + KDP_OP_TEXT_RUN_COLOUR_OFF);
        cmd->text_angle_bam16 = rd_i16(p + KDP_OP_TEXT_RUN_ANGLE_BAM16_OFF);
        cmd->align = p[KDP_OP_TEXT_RUN_ALIGN_OFF];
        cmd->slot = p[KDP_OP_TEXT_RUN_SLOT_OFF];
        cmd->data_len = p[KDP_OP_TEXT_RUN_N_OFF];
        cmd->data = (cmd->data_len > 0U)
                        ? (p + KDP_OP_TEXT_RUN_N_OFF + 1U)
                        : NULL;
        break;
    case KDP_V2_OP_IMAGE:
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
    case KDP_V2_OP_TRIANGLE:
        cmd->x0 = rd_i16(p);
        cmd->y0 = rd_i16(p + 2);
        cmd->x1 = rd_i16(p + 4);
        cmd->y1 = rd_i16(p + 6);
        cmd->x2 = rd_i16(p + 8);
        cmd->y2 = rd_i16(p + 10);
        cmd->colour = rd_u16(p + 12);
        break;
    case KDP_V2_OP_GRADIENT_LINEAR:
        cmd->x0 = rd_i16(p);
        cmd->y0 = rd_i16(p + 2);
        cmd->x1 = rd_i16(p + 4);
        cmd->y1 = rd_i16(p + 6);
        cmd->data_len = p[8]; /* stop count; byte 9 is reserved */
        decode_stops(cmd, p + 10, cmd->data_len);
        break;
    case KDP_V2_OP_GRADIENT_RADIAL:
        cmd->cx = rd_i16(p);
        cmd->cy = rd_i16(p + 2);
        cmd->r = rd_u16(p + 4);
        cmd->data_len = p[6]; /* stop count; byte 7 is reserved */
        decode_stops(cmd, p + 8, cmd->data_len);
        break;
    case KDP_V2_OP_CLIP:
        cmd->x0 = rd_i16(p);
        cmd->y0 = rd_i16(p + 2);
        cmd->w = rd_u16(p + 4);
        cmd->h = rd_u16(p + 6);
        break;
    case KDP_V2_OP_CLIP_RESET:
        break;
    case KDP_V2_OP_BLEND_MODE:
        cmd->blend_mode = p[0];
        break;
    case KDP_V2_OP_TRANSFORM:
        for (int i = 0; i < 9; i++) {
            uint32_t v = rd_u32(p + (size_t)i * 4U);
            cmd->matrix[i] = (int32_t)v;
        }
        break;
    case KDP_V2_OP_TRANSFORM_RESET:
        break;
    case KDP_V2_OP_RES_DECLARE:
        cmd->res = rd_u16(p);
        cmd->kind = p[2];
        cmd->lod = p[3];
        cmd->w = rd_u16(p + 4);
        cmd->h = rd_u16(p + 6);
        cmd->fmt = p[8];
        cmd->byte_length = rd_u32(p + 9);
        break;
    case KDP_V2_OP_RES_CHUNK:
        cmd->res = rd_u16(p);
        cmd->offset = rd_u32(p + 2);
        cmd->data_len = rd_u16(p + 6);
        cmd->data = (cmd->data_len > 0U) ? (p + 8) : NULL;
        break;
    case KDP_V2_OP_RES_COMMIT:
        cmd->res = rd_u16(p);
        cmd->crc32 = rd_u32(p + 2);
        break;
    case KDP_V2_OP_RES_EVICT:
        cmd->res = rd_u16(p);
        break;
    case KDP_V2_OP_FONT_FACE:
        cmd->font = p[0];
        cmd->flags = p[1];
        cmd->weight = rd_u16(p + 2);
        cmd->fallback = p[4];
        cmd->data_len = p[5];
        cmd->data = (cmd->data_len > 0U) ? (p + 6) : NULL;
        break;
    default:
        /* Extension range. The two desktop-pinned rows are FIXED table payloads
         * in the flag-clear walk, so every field is read from its generated
         * offset and the payload length is the table's own - never p[0], which
         * for INPUT_DESC is the encoder count. Any other extension row keeps
         * the explicit length byte + raw bytes treatment. */
        if (cmd->opcode == KDP_V2_EXT_INPUT_DESC) {
            cmd->data = p;
            cmd->data_len = KDP_OP_INPUT_DESC_PAYLOAD;
            cmd->input_encoders = p[KDP_OP_INPUT_DESC_ENCODERS_OFF];
            cmd->input_buttons = p[KDP_OP_INPUT_DESC_BUTTONS_OFF];
            cmd->input_flags = p[KDP_OP_INPUT_DESC_FLAGS_OFF];
            cmd->input_resolution = rd_u16(p + KDP_OP_INPUT_DESC_ENCODER_RESOLUTION_OFF);
        } else if (cmd->opcode == KDP_V2_EXT_INPUT_STATE) {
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

kdp_v2_decode_result_t kdp_v2_decode_frame(const uint8_t *frame, size_t length,
                                           kdp_v2_cmd_t *commands, size_t commands_capacity) {
    kdp_v2_decode_result_t result;
    memset(&result, 0, sizeof(result));
    result.status = KDP_V2_DECODE_NO_END_FRAME;

    if (frame == NULL || length == 0U) {
        return result;
    }

    /* Walk every op. END_FRAME is an ordinary op here: a CHECKPOINT payload
     * is the byte-preserving concatenation of the last KDP_CHECKPOINT_DEPTH
     * completed frames' ops (each still carrying its own historical
     * END_FRAME) followed by the current frame's ops and one final
     * END_FRAME covering the whole prefix (tests/fixtures/kdp_v2/README.md,
     * decision record 3). Only the FINAL END_FRAME is validated. */
    size_t off = 0U;
    size_t end_frame_offset = length; /* where the last END_FRAME's opcode was */
    bool ended = false;

    while (off < length) {
        uint8_t opcode = frame[off];
        size_t payload_bytes;
        size_t consumed;

        if (result.op_count >= KDP_V2_MAX_FRAME_OPS) {
            result.status = KDP_V2_DECODE_TOO_COMPLEX;
            return result;
        }
        if (!kdp_v2_op_payload_length(opcode, frame + off + 1U, length - off - 1U,
                                      KDP_V2_FRAME_FLAGS_CLEAR, &payload_bytes)) {
            result.status = KDP_V2_DECODE_UNKNOWN_OP;
            return result;
        }
        consumed = 1U + payload_bytes;
        if (consumed > length - off) {
            result.status = KDP_V2_DECODE_TRUNCATED_OP;
            return result;
        }

        if (commands != NULL && result.op_count < commands_capacity) {
            decode_op(frame, off, &commands[result.op_count]);
        }
        result.op_count++;

        if (opcode == KDP_V2_OP_END_FRAME) {
            end_frame_offset = off;
            ended = true;
        }
        off += consumed;
    }

    if (!ended || end_frame_offset + 3U != length) {
        /* No trailing END_FRAME, or bytes after the last END_FRAME. */
        result.status = end_frame_offset + 3U == length ? KDP_V2_DECODE_NO_END_FRAME
                                                        : KDP_V2_DECODE_TRAILING_BYTES;
        return result;
    }

    result.end_frame_offset = end_frame_offset;
    result.frame_bytes = length;
    result.crc_wire = (uint16_t)(frame[end_frame_offset + 1U] |
                                 ((uint16_t)frame[end_frame_offset + 2U] << 8));
    /* The final END_FRAME's CRC covers the entire prefix payload. */
    result.crc_computed = kdp_v2_crc16(frame, end_frame_offset);
    if (result.crc_wire != result.crc_computed) {
        result.status = KDP_V2_DECODE_CRC_MISMATCH;
        return result;
    }

    result.status = KDP_V2_DECODE_OK;
    return result;
}
