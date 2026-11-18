/* SPDX-License-Identifier: BSD-3-Clause */
/* GENERATED from tools/check_generated.py - do not edit by hand.
 *
 * Provenance: the wire op surface below is derived from the vendored
 * kin-engines tree third_party/kin-engines/, pinned commit
 * f61416249f7bae1a633929fba9ec9845501b1077 (third_party/PINS.json), and from nothing
 * else. The two pinned inputs are
 *
 *   gyrfalcon/ops/ops.json
 *   gyrfalcon/ops/generated/ops_layout.inc
 *
 * cross-checked against the GFX_OP_* opcodes in
 * gyrfalcon/ops/generated/ops_wire.h. Upstream generates that layout file from the
 * same ops.json, so this file is a projection of the pinned table, never a
 * second opinion about it.
 *
 * Regenerate with:
 *
 *     python3 tools/check_generated.py --write
 *
 * and verify with:
 *
 *     python3 tools/check_generated.py
 *
 * Pin: f61416249f7b - 42 wire ops.
 *
 * The pinned table spells its opcodes GFX_OP_*; this repository spells them
 * KDP_OP_*. That is a rename of the pin's own names (KDP_OP_CD_DISC is
 * GFX_OP_CD_DISC and nothing else), plus the two historical spellings at the
 * end of the enum, which alias the pinned name rather than restating it.
 * #included by src/kdp_protocol.h (firmware), desktop/kdp_v2_decoder.h
 * (desktop client) and tests/test_kdp_v2_fixtures.c (the conformance oracle).
 *
 * Core opcodes 0x00-0xBF have frozen lengths from the pinned layout rows;
 * extension opcodes 0xC0-0xFF are this repository's length-prefixed channel
 * (opcode, u8 payload length, payload), so any decoder can step over them
 * blind. The pin frames its three extension ops with fixed payloads instead;
 * that divergence is documented in tools/check_generated.py and in
 * docs/KDP.md, and reconciling it is an encoder change, not a table one.
 */
#ifndef AP510_KDP_PROTOCOL_TABLE_INC
#define AP510_KDP_PROTOCOL_TABLE_INC

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    /* --- core drawing, 0x00-0x3F ------------------------------------------------------------- */
    KDP_OP_END_FRAME = 0x00,      /* u16 crc16 */
    KDP_OP_CLEAR = 0x01,          /* u16 colour */
    KDP_OP_FILL_RECT = 0x02,      /* i16 x, i16 y, u16 w, u16 h, u16 colour */
    KDP_OP_ROUND_RECT = 0x03,     /* i16 x, i16 y, u16 w, u16 h, u16 colour, u8 radius */
    KDP_OP_CIRCLE = 0x04,         /* i16 cx, i16 cy, u16 r, u16 colour */
    KDP_OP_LINE = 0x05,           /* i16 x0, i16 y0, i16 x1, i16 y1, u8 width, u16 colour */
    KDP_OP_TEXT = 0x06,           /* i16 x, i16 y, u8 font, u8 size, u16 colour, u8 len, blob utf8 */
    KDP_OP_BLIT = 0x07,           /* i16 x, i16 y, u16 w, u16 h, u16 res, u8 alpha */
    KDP_OP_TRIANGLE = 0x08,       /* i16 x0, i16 y0, i16 x1, i16 y1, i16 x2, i16 y2, u16 colour */
    KDP_OP_GRADIENT_LINEAR = 0x09, /* i16 x0, i16 y0, i16 x1, i16 y1, u8 count, u8 reserved, stops stops */
    KDP_OP_GRADIENT_RADIAL = 0x0A, /* i16 cx, i16 cy, u16 r, u8 count, u8 reserved, stops stops */
    KDP_OP_CD_DISC = 0x0B,        /* i16 cx, i16 cy, u16 radius, u16 phase, u16 light, u8 gain, u8 flags, u8 seed */

    /* --- render state, 0x40-0x7F ------------------------------------------------------------- */
    KDP_OP_CLIP = 0x40,           /* i16 x, i16 y, u16 w, u16 h */
    KDP_OP_CLIP_RESET = 0x41,     /* no payload */
    KDP_OP_BLEND_MODE = 0x42,     /* u8 mode */
    KDP_OP_TRANSFORM = 0x43,      /* blob matrix36 */
    KDP_OP_TRANSFORM_RESET = 0x44, /* no payload */
    KDP_OP_PUSH = 0x45,           /* no payload */
    KDP_OP_POP = 0x46,            /* no payload */
    KDP_OP_FILL = 0x47,           /* u16 colour */
    KDP_OP_NO_FILL = 0x48,        /* no payload */
    KDP_OP_STROKE = 0x49,         /* u16 colour, u8 weight */
    KDP_OP_NO_STROKE = 0x4A,      /* no payload */
    KDP_OP_RING = 0x4B,           /* i16 cx, i16 cy, u16 r */
    KDP_OP_ARC = 0x4C,            /* i16 cx, i16 cy, u16 r, u16 ang0, u16 ang1 */
    KDP_OP_ELLIPSE = 0x4D,        /* i16 cx, i16 cy, u16 rx, u16 ry */
    KDP_OP_POLYGON = 0x4E,        /* u8 count, blob verts */
    KDP_OP_CURVE = 0x4F,          /* u8 kind, u8 closed, u8 tol, u8 count, blob pts */
    KDP_OP_PEN_ALPHA = 0x50,      /* u8 alpha */
    KDP_OP_PEN_RECT = 0x51,       /* i16 x, i16 y, u16 w, u16 h */
    KDP_OP_PEN_DISC = 0x52,       /* i16 cx, i16 cy, u16 r */
    KDP_OP_PEN_RGB888 = 0x53,     /* u8 which, u8 r, u8 g, u8 b */

    /* --- resource streaming, 0x80-0xBF ------------------------------------------------------- */
    KDP_OP_RES_DECLARE = 0x80,    /* u16 res, u8 kind, u8 lod, u16 w, u16 h, u8 fmt, u32 bytes */
    KDP_OP_RES_CHUNK = 0x81,      /* u16 res, u32 offset, u16 n, blob data */
    KDP_OP_RES_COMMIT = 0x82,     /* u16 res, u32 crc32 */
    KDP_OP_RES_EVICT = 0x83,      /* u16 res */
    KDP_OP_FONT_FACE = 0x84,      /* u8 font, u8 flags, u16 weight, u8 fallback, u8 n, blob name */

    /* --- extension range, 0xC0-0xFF ---------------------------------------------------------- */
    KDP_OP_EXTENSION_FIRST = 0xC0, /* start of the length-prefixed extension range */
    KDP_OP_INPUT_DESC = 0xC0,     /* u8 encoders, u8 buttons, u8 flags, u16 encoder_resolution */
    KDP_OP_INPUT_STATE = 0xC1,    /* u8 enc, i16 position, u8 pressed_mask, u8 last_btn_seq */
    KDP_OP_TEXT_ANGLE = 0xC2,     /* i16 x, i16 y, u8 font, u8 size, u16 colour, i16 angle_bam16, u8 n, blob utf8 */
    KDP_OP_TEXT_STYLED = 0xC3,    /* i16 x, i16 y, u8 font, u8 size, u8 align, u8 slot, u16 colour, u8 len, blob utf8 */
    KDP_OP_PALETTE_SET = 0xC4,    /* u8 r0, u8 g0, u8 b0, u8 r1, u8 g1, u8 b1, u8 r2, u8 g2, u8 b2 */

} kdp_opcode_t;

/*
 * Historical spellings. Two of the names this repository's sources use
 * predate the pinned table; they are the same opcodes and the same bytes,
 * so they alias the pinned name instead of becoming a second table. The
 * pinned spelling is the authority (and the one in the walk below); these
 * lines are generated, so neither side can drift silently.
 */
#define KDP_OP_RECT KDP_OP_FILL_RECT
#define KDP_OP_RECT_ROUND KDP_OP_ROUND_RECT

/* The pinned extension-range rows above are carried for their opcode values and names;
 * their payloads are walked by the length-prefixed channel below (see the header). */

/*
 * Payload length of an opcode, given the bytes that follow it.
 *
 * `payload` points just past the opcode byte and `available` is how many bytes
 * remain. Returns false when the opcode is unknown, or when `available` is too
 * small to determine the length of a variable-length opcode. Extension opcodes
 * (>= KDP_OP_EXTENSION_FIRST) report the length stored in their first payload
 * byte, plus that byte itself.
 *
 * Every core case below is generated from the pinned layout row, so this walk
 * and the pinned decoder cannot disagree about a payload size: a re-pin that
 * changes one retypes this table or turns tools/check_generated.py red.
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
    case KDP_OP_CLIP_RESET: /* no payload */
    case KDP_OP_TRANSFORM_RESET: /* no payload */
    case KDP_OP_PUSH: /* no payload */
    case KDP_OP_POP: /* no payload */
    case KDP_OP_NO_FILL: /* no payload */
    case KDP_OP_NO_STROKE: /* no payload */
        length = 0U;
        break;

    case KDP_OP_BLEND_MODE: /* u8 mode */
    case KDP_OP_PEN_ALPHA: /* u8 alpha */
        length = 1U;
        break;

    case KDP_OP_END_FRAME: /* u16 crc16 */
    case KDP_OP_CLEAR: /* u16 colour */
    case KDP_OP_FILL: /* u16 colour */
    case KDP_OP_RES_EVICT: /* u16 res */
        length = 2U;
        break;

    case KDP_OP_STROKE: /* u16 colour, u8 weight */
        length = 3U;
        break;

    case KDP_OP_PEN_RGB888: /* u8 which, u8 r, u8 g, u8 b */
        length = 4U;
        break;

    case KDP_OP_RING: /* i16 cx, i16 cy, u16 r */
    case KDP_OP_PEN_DISC: /* i16 cx, i16 cy, u16 r */
    case KDP_OP_RES_COMMIT: /* u16 res, u32 crc32 */
        length = 6U;
        break;

    case KDP_OP_CIRCLE: /* i16 cx, i16 cy, u16 r, u16 colour */
    case KDP_OP_CLIP: /* i16 x, i16 y, u16 w, u16 h */
    case KDP_OP_ELLIPSE: /* i16 cx, i16 cy, u16 rx, u16 ry */
    case KDP_OP_PEN_RECT: /* i16 x, i16 y, u16 w, u16 h */
        length = 8U;
        break;

    case KDP_OP_FILL_RECT: /* i16 x, i16 y, u16 w, u16 h, u16 colour */
    case KDP_OP_ARC: /* i16 cx, i16 cy, u16 r, u16 ang0, u16 ang1 */
        length = 10U;
        break;

    case KDP_OP_ROUND_RECT: /* i16 x, i16 y, u16 w, u16 h, u16 colour, u8 radius */
    case KDP_OP_LINE: /* i16 x0, i16 y0, i16 x1, i16 y1, u8 width, u16 colour */
    case KDP_OP_BLIT: /* i16 x, i16 y, u16 w, u16 h, u16 res, u8 alpha */
        length = 11U;
        break;

    case KDP_OP_CD_DISC: /* i16 cx, i16 cy, u16 radius, u16 phase, u16 light, u8 gain, u8 flags, u8 seed */
    case KDP_OP_RES_DECLARE: /* u16 res, u8 kind, u8 lod, u16 w, u16 h, u8 fmt, u32 bytes */
        length = 13U;
        break;

    case KDP_OP_TRIANGLE: /* i16 x0, i16 y0, i16 x1, i16 y1, i16 x2, i16 y2, u16 colour */
        length = 14U;
        break;

    case KDP_OP_TRANSFORM: /* blob matrix36 (36 constant bytes) */
        length = 36U;
        break;

    case KDP_OP_TEXT: /* i16 x, i16 y, u8 font, u8 size, u16 colour, u8 len, blob utf8 */
        /* The length field at payload[8] must be readable: 9 byte(s) including it. */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 9U + (size_t)payload[8];
        break;

    case KDP_OP_GRADIENT_LINEAR: /* i16 x0, i16 y0, i16 x1, i16 y1, u8 count, u8 reserved, stops stops */
        /* The length field at payload[8] must be readable: 9 byte(s) including it. */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 10U + 3U * (size_t)payload[8];
        break;

    case KDP_OP_GRADIENT_RADIAL: /* i16 cx, i16 cy, u16 r, u8 count, u8 reserved, stops stops */
        /* The length field at payload[6] must be readable: 7 byte(s) including it. */
        if (payload == NULL || available < 7U) {
            return false;
        }
        length = 8U + 3U * (size_t)payload[6];
        break;

    case KDP_OP_POLYGON: /* u8 count, blob verts */
        /* The length field at payload[0] must be readable: 1 byte(s) including it. */
        if (payload == NULL || available < 1U) {
            return false;
        }
        length = 1U + 4U * (size_t)payload[0];
        break;

    case KDP_OP_CURVE: /* u8 kind, u8 closed, u8 tol, u8 count, blob pts */
        /* The length field at payload[3] must be readable: 4 byte(s) including it. */
        if (payload == NULL || available < 4U) {
            return false;
        }
        length = 4U + 4U * (size_t)payload[3];
        break;

    case KDP_OP_RES_CHUNK: /* u16 res, u32 offset, u16 n, blob data */
        /* The length field at payload[6] must be readable: 8 byte(s) including it. */
        if (payload == NULL || available < 8U) {
            return false;
        }
        length = 8U + 1U * ((size_t)payload[6] | ((size_t)payload[7] << 8));
        break;

    case KDP_OP_FONT_FACE: /* u8 font, u8 flags, u16 weight, u8 fallback, u8 n, blob name */
        /* The length field at payload[5] must be readable: 6 byte(s) including it. */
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
