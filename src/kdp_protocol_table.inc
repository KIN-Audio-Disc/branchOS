/* SPDX-License-Identifier: BSD-3-Clause */
/* GENERATED from tools/check_generated.py - do not edit by hand.
 *
 * Provenance: the wire op surface below is derived from the vendored
 * kin-engines tree third_party/kin-engines/, pinned commit
 * 31c188e449ef1c629e7ae0c5221562a0c99fb53c (third_party/PINS.json), and from nothing
 * else. The two pinned inputs are
 *
 *   kdp/ops/ops.json
 *   kdp/ops/generated/ops_layout.inc
 *
 * cross-checked against the GFX_OP_* opcodes and framing constants in
 * kdp/ops/generated/ops_wire.h. Upstream generates that header from the
 * same ops.json, so this file is a projection of the pinned KDP authority,
 * never a second opinion about it.
 *
 * Regenerate with:
 *
 *     python3 tools/check_generated.py --write
 *
 * and verify with:
 *
 *     python3 tools/check_generated.py
 *
 * Pin: 31c188e449ef - 48 wire ops.
 *
 * The pinned table spells its opcodes GFX_OP_*; this repository spells them
 * KDP_OP_*. That is a rename of the pin's own names (KDP_OP_CD_DISC is
 * GFX_OP_CD_DISC and nothing else).
 * #included by src/kdp_protocol.h (firmware), desktop/kdp_v2_decoder.h
 * (desktop client) and tests/test_kdp_v2_fixtures.c (the conformance oracle).
 *
 * Core opcodes 0x00-0xBF keep their frozen lengths in both dialect walks.
 * KDP v0.0.1 declares the extension walk in the pin: header flags bit 0 makes
 * 0xC0+ ops carry a generated u8 payload length, checked against the table for
 * a known op and used to skip an unknown one. With the bit clear the extension
 * range is CLOSED. kdp_op_payload_length_dialect() implements both walks;
 * kdp_frame_op_payload_length() reads the flag from a 6-byte frame header.
 * The four-argument kdp_op_payload_length() is the legacy flagged-channel
 * wrapper this template's existing clients still call.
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
    KDP_OP_EXTENSION_FIRST = 0xC0, /* range selected by header flags bit 0 */
    KDP_OP_INPUT_DESC = 0xC0,     /* u8 encoders, u8 buttons, u8 flags, u16 encoder_resolution */
    KDP_OP_INPUT_STATE = 0xC1,    /* u8 enc, i16 position, u8 pressed_mask, u8 last_btn_seq */
    KDP_OP_TEXT_ANGLE = 0xC2,     /* i16 x, i16 y, u8 font, u8 size, u16 colour, i16 angle_bam16, u8 n, blob utf8 */
    KDP_OP_TEXT_STYLED = 0xC3,    /* i16 x, i16 y, u8 font, u8 size, u8 align, u8 slot, u16 colour, u8 len, blob utf8 */
    KDP_OP_PALETTE_SET = 0xC4,    /* u8 r0, u8 g0, u8 b0, u8 r1, u8 g1, u8 b1, u8 r2, u8 g2, u8 b2 */
    KDP_OP_LINE_RGBA = 0xC5,      /* i16 x0, i16 y0, i16 x1, i16 y1, u8 r, u8 g, u8 b, u8 a */
    KDP_OP_RECT_OUTLINE_RGBA = 0xC6, /* i16 x, i16 y, u16 w, u16 h, u8 t, u8 r, u8 g, u8 b, u8 a */
    KDP_OP_POINT_RGBA = 0xC7,     /* i16 x, i16 y, u8 r, u8 g, u8 b, u8 a */
    KDP_OP_COVERAGE_BLIT = 0xC8,  /* i16 x, i16 y, u16 w, u16 h, u16 stride, u16 n, u8 r, u8 g, u8 b, u8 a, blob cov */
    KDP_OP_SPRITE = 0xC9,         /* u16 res, i16 x, i16 y, u16 w, u16 h, u16 angle, u8 flags, u8 dither, u8 alpha */
    KDP_OP_IMAGE = 0xCA,          /* u16 res, i16 x, i16 y, u16 w, u16 h, u8 flags, u8 dither, u8 alpha */

} kdp_opcode_t;

/* The pinned extension-range rows above are the table half of the flag-aware
 * walk below: their payload bytes are the lengths a flagged frame must declare. */

/*
 * KDP v0.0.1 framing, from the pinned kdp/ops/generated/ops_wire.h:
 * wire version 2, 6-byte header, flags byte at offset
 * 4, bit 0 (0x01) selects the self-describing extension walk.
 * The header is outside the CRC; every payload byte, including any generated
 * extension length byte, is inside it. A flag-blind decoder refuses a flagged
 * frame by name rather than guessing which walk it carries.
 */
#define KDP_WIRE_VERSION 2U
#define KDP_WIRE_HEADER_BYTES 6U
#define KDP_WIRE_HDR_FLAGS 4U
#define KDP_FLAG_EXTENSIONS 0x01U

/*
 * Payload length of a CORE opcode (0x00-0xBF), given the bytes after it.
 *
 * `payload` points just past the opcode byte and `available` is how many bytes
 * remain. Returns false when the opcode is unknown, or when `available` is too
 * small to determine the length of a variable-length opcode. Core payloads are
 * fixed by the pinned table in BOTH dialect walks, so their bytes are unchanged.
 */
static inline bool kdp_op_payload_length_core(uint8_t opcode, const uint8_t *payload,
                                              size_t available, size_t *out_length) {
    size_t length;

    if (out_length == NULL) {
        return false;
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

/*
 * A KNOWN extension opcode is one the pinned table declares. The table's own
 * payload byte count is recomputed from its layout row below; the generated u8
 * length on the wire is checked against it, never trusted in its place.
 */
static inline bool kdp_extension_is_known(uint8_t opcode) {
    switch (opcode) {
    case KDP_OP_INPUT_DESC:
    case KDP_OP_INPUT_STATE:
    case KDP_OP_TEXT_ANGLE:
    case KDP_OP_TEXT_STYLED:
    case KDP_OP_PALETTE_SET:
    case KDP_OP_LINE_RGBA:
    case KDP_OP_RECT_OUTLINE_RGBA:
    case KDP_OP_POINT_RGBA:
    case KDP_OP_COVERAGE_BLIT:
    case KDP_OP_SPRITE:
    case KDP_OP_IMAGE:
        break;
    default:
        return false;
    }
    return true;
}

/* Table payload bytes for a known extension. `payload` starts just after the
 * opcode (and, in the flagged walk, just after its generated length byte). */
static inline bool kdp_extension_table_length(uint8_t opcode,
                                              const uint8_t *payload,
                                              size_t available, size_t *out_length) {
    if (out_length == NULL) {
        return false;
    }

    switch (opcode) {
    case KDP_OP_INPUT_DESC: /* u8 encoders, u8 buttons, u8 flags, u16 encoder_resolution */
    case KDP_OP_INPUT_STATE: /* u8 enc, i16 position, u8 pressed_mask, u8 last_btn_seq */
        *out_length = 5U;
        return true;
    case KDP_OP_TEXT_ANGLE: /* i16 x, i16 y, u8 font, u8 size, u16 colour, i16 angle_bam16, u8 n, blob utf8 */
    case KDP_OP_TEXT_STYLED: /* i16 x, i16 y, u8 font, u8 size, u8 align, u8 slot, u16 colour, u8 len, blob utf8 */
        /* The length field at payload[10] needs 11 byte(s). */
        if (payload == NULL || available < 11U) {
            return false;
        }
        *out_length = 11U + (size_t)payload[10];
        return true;
    case KDP_OP_PALETTE_SET: /* u8 r0, u8 g0, u8 b0, u8 r1, u8 g1, u8 b1, u8 r2, u8 g2, u8 b2 */
        *out_length = 9U;
        return true;
    case KDP_OP_LINE_RGBA: /* i16 x0, i16 y0, i16 x1, i16 y1, u8 r, u8 g, u8 b, u8 a */
        *out_length = 12U;
        return true;
    case KDP_OP_RECT_OUTLINE_RGBA: /* i16 x, i16 y, u16 w, u16 h, u8 t, u8 r, u8 g, u8 b, u8 a */
    case KDP_OP_IMAGE: /* u16 res, i16 x, i16 y, u16 w, u16 h, u8 flags, u8 dither, u8 alpha */
        *out_length = 13U;
        return true;
    case KDP_OP_POINT_RGBA: /* i16 x, i16 y, u8 r, u8 g, u8 b, u8 a */
        *out_length = 8U;
        return true;
    case KDP_OP_COVERAGE_BLIT: /* i16 x, i16 y, u16 w, u16 h, u16 stride, u16 n, u8 r, u8 g, u8 b, u8 a, blob cov */
        /* The length field at payload[10] needs 12 byte(s). */
        if (payload == NULL || available < 12U) {
            return false;
        }
        *out_length = 16U + ((size_t)payload[10] | ((size_t)payload[11] << 8));
        return true;
    case KDP_OP_SPRITE: /* u16 res, i16 x, i16 y, u16 w, u16 h, u16 angle, u8 flags, u8 dither, u8 alpha */
        *out_length = 15U;
        return true;
    default:
        return false;
    }
}

/*
 * Legacy single-walk export, kept byte-for-byte for this template's existing
 * clients (desktop decoder, fixture dump, encoder tests). They emit and read the
 * flagged channel, so 0xC0+ still means opcode + u8 length + payload here.
 * New frame decoders must use kdp_op_payload_length_dialect() with the header
 * flags, or kdp_frame_op_payload_length() which reads the header for them.
 */
static inline bool kdp_op_payload_length(uint8_t opcode, const uint8_t *payload,
                                         size_t available, size_t *out_length) {
    if (out_length == NULL) {
        return false;
    }

    if (opcode >= (uint8_t)KDP_OP_EXTENSION_FIRST) {
        if (payload == NULL || available < 1U) {
            return false;
        }
        *out_length = (size_t)payload[0] + 1U;
        return true;
    }

    return kdp_op_payload_length_core(opcode, payload, available, out_length);
}

/*
 * Flag-aware payload length. Core 0x00-0xBF is fixed in either dialect.
 * With flags bit 0 clear the extension range is CLOSED: a known op takes its
 * table payload bytes and an unknown op is refused. With the bit set an
 * extension carries a generated u8 length; a known op's declared length must
 * equal the table's payload bytes, while an unknown op is skipped by that
 * length. `payload` points just past the opcode byte in both cases.
 */
static inline bool kdp_op_payload_length_dialect(uint8_t opcode,
                                                 const uint8_t *payload,
                                                 size_t available, uint8_t flags,
                                                 size_t *out_length) {
    if (out_length == NULL) {
        return false;
    }

    if (opcode < (uint8_t)KDP_OP_EXTENSION_FIRST) {
        return kdp_op_payload_length_core(opcode, payload, available, out_length);
    }

    if ((flags & (uint8_t)KDP_FLAG_EXTENSIONS) == 0U) {
        return kdp_extension_table_length(opcode, payload, available, out_length);
    }

    if (payload == NULL || available < 1U) {
        return false;
    }
    size_t declared = (size_t)payload[0];
    if (available < 1U + declared) {
        return false;
    }
    if (kdp_extension_is_known(opcode)) {
        size_t expected = 0U;
        if (!kdp_extension_table_length(opcode, payload + 1U, available - 1U,
                                        &expected) || expected != declared) {
            return false; /* table mismatch or unvalidatable known extension */
        }
    }
    *out_length = 1U + declared; /* unknown extensions are skippable */
    return true;
}

/* Convenience for a frame decoder holding the pinned 6-byte header: read the
 * frame's own flags byte instead of assuming every 0xC0+ op is length-prefixed.
 * `opcode_offset` indexes the opcode inside `frame`; END_FRAME is handled by
 * the caller as a core opcode with its two CRC bytes.
 */
static inline bool kdp_frame_op_payload_length(const uint8_t *frame,
                                               size_t frame_length,
                                               size_t opcode_offset,
                                               size_t *out_length) {
    if (frame == NULL || frame_length < 6U ||
        opcode_offset >= frame_length) {
        return false;
    }
    return kdp_op_payload_length_dialect(frame[opcode_offset],
                                         frame + opcode_offset + 1U,
                                         frame_length - opcode_offset - 1U,
                                         frame[4U], out_length);
}

#endif
