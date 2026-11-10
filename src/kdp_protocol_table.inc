/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * GENERATED from tools/kdp_table.py — do not edit by hand.
 *
 * The frozen KDP v2 opcode enum + payload-length walk, generated from
 * tools/kdp_table.py (docs/KDP_V2.md section 3.2). #included by
 * src/kdp_protocol.h (firmware wrapper) and by the desktop decoder
 * (desktop/kdp_v2_decoder.h). Core opcodes 0x00-0xBF have fixed, frozen
 * lengths; extension opcodes 0xC0-0xFF carry an explicit u8 length byte
 * so any decoder can step over them blind.
 *
 * Regenerate with:
 *
 *     python3 tools/gen_kdp_tables.py
 */
#ifndef AP510_KDP_PROTOCOL_TABLE_INC
#define AP510_KDP_PROTOCOL_TABLE_INC

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    /* --- core drawing, 0x00-0x3F ------------------------------------------------------------- */
    KDP_OP_END_FRAME = 0x00,      /* u16 crc16 of the frame payload (excl. header) */
    KDP_OP_CLEAR = 0x01,          /* u16 colour */
    KDP_OP_RECT = 0x02,           /* i16 x, y, u16 w, h, colour */
    KDP_OP_RECT_ROUND = 0x03,     /* as RECT + u8 r */
    KDP_OP_CIRCLE = 0x04,         /* i16 cx, cy, u16 r, colour */
    KDP_OP_LINE = 0x05,           /* i16 x0,y0,x1,y1, u8 width, u16 colour */
    KDP_OP_TEXT = 0x06,           /* i16 x, y, u8 font/size, u16 colour, u8 n, u8[n] utf8 */
    KDP_OP_BLIT = 0x07,           /* i16 x, y, u16 w, h, res, u8 alpha */
    KDP_OP_TRIANGLE = 0x08,       /* i16 x0,y0,x1,y1,x2,y2, u16 colour */
    KDP_OP_GRADIENT_LINEAR = 0x09, /* i16 x0,y0,x1,y1, u8 n, reserved, stops x n */
    KDP_OP_GRADIENT_RADIAL = 0x0A, /* i16 cx, cy, u16 r, u8 n, reserved, stops x n */

    /* --- render state, 0x40-0x7F ------------------------------------------------------------- */
    KDP_OP_CLIP = 0x40,           /* i16 x, y, u16 w, h */
    KDP_OP_CLIP_RESET = 0x41,     /* - */
    KDP_OP_BLEND_MODE = 0x42,     /* u8 mode (0 = SRC, 1 = SRC_OVER, 2 = SRC_IN) */
    KDP_OP_TRANSFORM = 0x43,      /* 3x3 16.16 matrix (9 x s32 LE, row-major) */
    KDP_OP_TRANSFORM_RESET = 0x44, /* - */

    /* --- resource streaming, 0x80-0xBF ------------------------------------------------------- */
    KDP_OP_RES_DECLARE = 0x80,    /* u16 res, u8 kind/lod, u16 w, h, u8 fmt, u32 bytes */
    KDP_OP_RES_CHUNK = 0x81,      /* u16 res, u32 offset, u16 n, u8[n] data */
    KDP_OP_RES_COMMIT = 0x82,     /* u16 res, u32 crc32 */
    KDP_OP_RES_EVICT = 0x83,      /* u16 res */
    KDP_OP_FONT_FACE = 0x84,      /* u8 font/flags, u16 weight, u8 fallback, u8 n, char[n] */

    /* --- extension, 0xC0-0xFF ---------------------------------------------------------------- */
    KDP_OP_EXTENSION_FIRST = 0xC0, /* start of the length-prefixed extension range */

    /*
     * Input-channel extension ops (KDP_V2.md sections 3.4/3.5), pinned to
     * match the clients. Both are extension-range ops, so the length walk
     * skips them blind via their u8 length byte; the payload layouts below
     * are for the input pipelines that emit/decode them.
     */
    KDP_OP_INPUT_DESC = 0xC0,     /* u8 encoders, buttons, flags, u16 encoder_resolution */
    KDP_OP_INPUT_STATE = 0xC1,    /* u8 enc, i16 position, u8 pressed_mask, last_btn_seq */
} kdp_opcode_t;

/*
 * Payload length of a core opcode, given the bytes that follow it.
 *
 * `payload` points just past the opcode byte and `available` is how many bytes
 * remain. Returns false when the opcode is unknown, or when `available` is too
 * small to determine the length of a variable-length opcode. Extension opcodes
 * (>= KDP_OP_EXTENSION_FIRST) report the length stored in their first payload
 * byte, plus that byte itself.
 */
static inline bool kdp_op_payload_length(uint8_t opcode, const uint8_t *payload,
                                         size_t available, size_t *out_length) {
    size_t length;

    if (out_length == NULL) {
        return false;
    }

    /* Extension opcodes report the length stored in their first payload byte,
     * plus that byte itself (1 + payload[0]). */
    if (opcode >= (uint8_t)KDP_OP_EXTENSION_FIRST) {
        if (payload == NULL || available < 1U) {
            return false;
        }
        *out_length = (size_t)payload[0] + 1U;
        return true;
    }

    switch (opcode) {
    case KDP_OP_CLIP_RESET: /* - */
    case KDP_OP_TRANSFORM_RESET: /* - */
        length = 0U;
        break;

    case KDP_OP_BLEND_MODE: /* u8 mode (0 = SRC, 1 = SRC_OVER, 2 = SRC_IN) */
        length = 1U;
        break;

    case KDP_OP_END_FRAME: /* u16 crc16 of the frame payload (excl. header) */
    case KDP_OP_CLEAR: /* u16 colour */
    case KDP_OP_RES_EVICT: /* u16 res */
        length = 2U;
        break;

    case KDP_OP_RES_COMMIT: /* u16 res, u32 crc32 */
        length = 6U;
        break;

    case KDP_OP_CIRCLE: /* i16 cx, cy, u16 r, colour */
    case KDP_OP_CLIP: /* i16 x, y, u16 w, h */
        length = 8U;
        break;

    case KDP_OP_RECT: /* i16 x, y, u16 w, h, colour */
        length = 10U;
        break;

    case KDP_OP_RECT_ROUND: /* as RECT + u8 r */
    case KDP_OP_LINE: /* i16 x0,y0,x1,y1, u8 width, u16 colour */
    case KDP_OP_BLIT: /* i16 x, y, u16 w, h, res, u8 alpha */
        length = 11U;
        break;

    case KDP_OP_RES_DECLARE: /* u16 res, u8 kind/lod, u16 w, h, u8 fmt, u32 bytes */
        length = 13U;
        break;

    case KDP_OP_TRIANGLE: /* i16 x0,y0,x1,y1,x2,y2, u16 colour */
        length = 14U;
        break;

    case KDP_OP_TRANSFORM: /* 3x3 16.16 matrix (9 x s32 LE, row-major) */
        length = 36U;
        break;

    case KDP_OP_TEXT:
        /* i16 x, i16 y, u8 font, u8 size, u16 colour, u8 len -> len at [8] (needs 9 bytes). */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 9U + (size_t)payload[8];
        break;

    case KDP_OP_GRADIENT_LINEAR:
        /* i16 x0,y0,x1,y1 (8) + u8 n (1) + u8 reserved (1) + stops (3n), n at [8] (needs 9 bytes). */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 10U + 3U * (size_t)payload[8];
        break;

    case KDP_OP_GRADIENT_RADIAL:
        /* i16 cx,cy (4) + u16 r (2) + u8 n (1) + u8 reserved (1) + stops (3n), n at [6] (needs 7 bytes). */
        if (payload == NULL || available < 7U) {
            return false;
        }
        length = 8U + 3U * (size_t)payload[6];
        break;

    case KDP_OP_RES_CHUNK:
        /* u16 res, u32 offset, u16 len -> len at [6..7] (needs 8 bytes). */
        if (payload == NULL || available < 8U) {
            return false;
        }
        length = 8U + ((size_t)payload[6] | ((size_t)payload[7] << 8));
        break;

    case KDP_OP_FONT_FACE:
        /* u8 font, u8 flags, u16 weight, u8 fallback, u8 len -> len at [5] (needs 6 bytes). */
        if (payload == NULL || available < 6U) {
            return false;
        }
        length = 6U + (size_t)payload[5];
        break;

    default:
        return false;
    }

    *out_length = length;
    return true;
}

#endif
