/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * KDP v2 conformance fixture test.
 *
 * Loads every tests/fixtures/kdp_v2 .bin fixture (the path glob is written
 * without a slash-star so this comment block stays valid C), replays the
 * chunk stream through the KDP v2 reassembly rules (docs/KDP_V2.md section 3.1: one
 * partial frame per frame_seq; a chunk whose seq differs discards the
 * partial; a chunk whose seq is not newer than the last completed frame is
 * stale; render only on FINAL and a trailing END_FRAME), walks every op with
 * the shared length-table contract (section 3.2), and validates the
 * END_FRAME CRC-16 (section 3.2 "Integrity").
 *
 * The wire + CRC + length-table logic below is a freestanding copy, identical
 * to the spec (it does not include src/kdp_protocol.h: the fixtures are the
 * ground truth every port must match byte-for-byte). The freestanding walk is
 * now parity-pinned in main() against kdp_op_payload_length() from the
 * generated table (src/kdp_protocol_table.inc, generated from
 * tools/kdp_table.py): the two must agree on every opcode and payload length,
 * so a hand-edit on either side fails the suite while the fixture walk keeps
 * its independence as the conformance oracle.
 *
 * Fixture container format (documented in tests/fixtures/kdp_v2/README.md):
 * each record is u16 LE total chunk length (6-byte header + payload), then
 * the chunk bytes exactly as shipped over BLE. Chunks are concatenated in
 * arrival order.
 *
 * The fixed payload-length table the walker enforces (docs/KDP_V2.md
 * section 3.2, lengths exclude the opcode byte):
 *
 *   0x00 END_FRAME         2      u16 crc16 of the frame payload (excl. this op)
 *   0x01 CLEAR             2      u16 colour
 *   0x02 RECT             10      i16 x, y - u16 w, h, colour
 *   0x03 RECT_ROUND       11      as RECT + u8 r
 *   0x04 CIRCLE            8      i16 cx, cy - u16 r, colour
 *   0x05 LINE             11      i16 x0, y0, x1, y1 - u8 width - u16 colour
 *   0x06 TEXT              9+n    i16 x, y - u8 font, size - u16 colour -
 *                                 u8 n - u8[n] utf8 (n at payload[8])
 *   0x07 BLIT             11      i16 x, y - u16 w, h, res - u8 alpha
 *   0x08 TRIANGLE         14      i16 x0,y0,x1,y1,x2,y2 - u16 colour
 *   0x09 GRADIENT_LINEAR  10+3n   i16 x0,y0,x1,y1 - u8 n - u8 reserved -
 *                                 stops (u8 pos, u16 colour) x n (n at [8])
 *   0x0A GRADIENT_RADIAL   8+3n   i16 cx,cy - u16 r - u8 n - u8 reserved -
 *                                 stops x n (n at [6])
 *   0x0B CD_DISC          13      i16 cx, cy - u16 radius, phase, light -
 *                                 u8 gain, flags, seed
 *   0x40 CLIP              8      i16 x, y - u16 w, h
 *   0x41 CLIP_RESET        0      -
 *   0x42 BLEND_MODE        1      u8 mode
 *   0x43 TRANSFORM        36      blob matrix36 (3x3 16.16, 36 const bytes)
 *   0x44 TRANSFORM_RESET   0      -
 *   0x45 PUSH              0      -
 *   0x46 POP               0      -
 *   0x47 FILL              2      u16 colour
 *   0x48 NO_FILL           0      -
 *   0x49 STROKE            3      u16 colour - u8 weight
 *   0x4A NO_STROKE         0      -
 *   0x4B RING              6      i16 cx, cy - u16 r
 *   0x4C ARC              10      i16 cx, cy - u16 r, ang0, ang1
 *   0x4D ELLIPSE           8      i16 cx, cy - u16 rx, ry
 *   0x4E POLYGON          1+4n    u8 count - verts (i16 x, i16 y) x n (n at [0])
 *   0x4F CURVE            4+4n    u8 kind, closed, tol, count - pts x n (n at [3])
 *   0x50 PEN_ALPHA         1      u8 alpha
 *   0x51 PEN_RECT          8      i16 x, y - u16 w, h
 *   0x52 PEN_DISC          6      i16 cx, cy - u16 r
 *   0x53 PEN_RGB888        4      u8 which, r, g, b
 *   0x80 RES_DECLARE      13      u16 res - u8 kind, lod - u16 w, h - u8 fmt -
 *                                 u32 bytes
 *   0x81 RES_CHUNK         8+n    u16 res - u32 offset - u16 n - u8[n] data
 *                                 (n at [6..7])
 *   0x82 RES_COMMIT        6      u16 res - u32 crc32
 *   0x83 RES_EVICT         2      u16 res
 *   0x84 FONT_FACE         6+n    u8 font, flags - u16 weight - u8 fallback -
 *                                 u8 n - char[n] family (n at [5])
 *   0xC0-0xFF extension    1+n    u8 n - u8[n] payload (n at [0])
 *
 * Decision record (resolved spec ambiguity): the gradient length rows read
 * 10+3n and 8+3n while the field lists sum to 9+3n and 7+3n. The +1 byte in
 * each is a reserved byte (zero on the wire) after the stop count, so the
 * table, the offsets above and the byte sums all agree. A decoder MUST skip
 * the frozen table length, i.e. 10+3n / 8+3n per op.
 *
 * CRC authority: third_party/kin-engines/kdp/ops/ops.json
 * (wire.encoding.crc16) and docs/KDP_V2.md section 3.2 pin CRC-16/CCITT-FALSE:
 * polynomial 0x1021, init 0xFFFF, no reflection, no final XOR. Check value
 * for the ASCII string "123456789" is 0x29B1; every port must use this variant.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The generated v2 table (single source: tools/kdp_table.py) for the length
 * parity sweep in main(). Includable on its own: it brings only stdbool/
 * stddef/stdint and the kdp_opcode_t enum + kdp_op_payload_length(). */
#include "../src/kdp_protocol_table.inc"

#ifndef KDP_V2_FIXTURES_DIR
#define KDP_V2_FIXTURES_DIR "tests/fixtures/kdp_v2"
#endif

/* ---- wire constants (docs/KDP_V2.md sections 3.1 / 3.2) ------------------ */

#define KDP_V2_VERSION 2U
#define KDP_V2_HEADER_SIZE 6U
#define KDP_V2_FLAG_FINAL 0x01U
#define KDP_V2_FLAG_CHECKPOINT 0x02U
#define KDP_V2_FLAG_RESYNC 0x04U
#define KDP_V2_CHECKPOINT_DEPTH 8U /* spec default (sections 3.1 / 3.6) */
#define KDP_V2_CHUNK_CAPACITY 240U /* post-MTU payload capacity, v1 convention */

#define KDP_V2_OP_END_FRAME 0x00U
#define KDP_V2_OP_CLEAR 0x01U
#define KDP_V2_OP_RECT 0x02U
#define KDP_V2_OP_RECT_ROUND 0x03U
#define KDP_V2_OP_CIRCLE 0x04U
#define KDP_V2_OP_LINE 0x05U
#define KDP_V2_OP_TEXT 0x06U
#define KDP_V2_OP_BLIT 0x07U
#define KDP_V2_OP_TRIANGLE 0x08U
#define KDP_V2_OP_GRADIENT_LINEAR 0x09U
#define KDP_V2_OP_GRADIENT_RADIAL 0x0AU
#define KDP_V2_OP_CD_DISC 0x0BU
#define KDP_V2_OP_CLIP 0x40U
#define KDP_V2_OP_CLIP_RESET 0x41U
#define KDP_V2_OP_BLEND_MODE 0x42U
#define KDP_V2_OP_TRANSFORM 0x43U
#define KDP_V2_OP_TRANSFORM_RESET 0x44U
#define KDP_V2_OP_PUSH 0x45U
#define KDP_V2_OP_POP 0x46U
#define KDP_V2_OP_FILL 0x47U
#define KDP_V2_OP_NO_FILL 0x48U
#define KDP_V2_OP_STROKE 0x49U
#define KDP_V2_OP_NO_STROKE 0x4AU
#define KDP_V2_OP_RING 0x4BU
#define KDP_V2_OP_ARC 0x4CU
#define KDP_V2_OP_ELLIPSE 0x4DU
#define KDP_V2_OP_POLYGON 0x4EU
#define KDP_V2_OP_CURVE 0x4FU
#define KDP_V2_OP_PEN_ALPHA 0x50U
#define KDP_V2_OP_PEN_RECT 0x51U
#define KDP_V2_OP_PEN_DISC 0x52U
#define KDP_V2_OP_PEN_RGB888 0x53U
#define KDP_V2_OP_RES_DECLARE 0x80U
#define KDP_V2_OP_RES_CHUNK 0x81U
#define KDP_V2_OP_RES_COMMIT 0x82U
#define KDP_V2_OP_RES_EVICT 0x83U
#define KDP_V2_OP_FONT_FACE 0x84U
#define KDP_V2_OP_EXTENSION_FIRST 0xC0U

#define MAX_CHUNKS 64U
#define MAX_FRAME_BYTES 8192U
#define MAX_COMPLETED_FRAMES 16U

/* ---- CRC-16/CCITT-FALSE, the frozen integrity check (section 3.2) ------- */

static uint16_t kdp_v2_crc16(const uint8_t *data, size_t length) {
    uint16_t crc = 0xFFFFU;
    size_t i;
    for (i = 0U; i < length; i++) {
        unsigned bit;
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (bit = 0U; bit < 8U; bit++) {
            if ((crc & 0x8000U) != 0U) {
                crc = (uint16_t)((crc << 1) ^ 0x1021U);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

/* ---- shared op walk (section 3.2) ---------------------------------------- */

/*
 * Payload length of a v2 core opcode given the bytes that follow it.
 * `payload` points just past the opcode byte; `available` is how many bytes
 * remain in the frame. Returns false when the opcode is unknown or there is
 * not enough data to derive a variable length. Extension opcodes report the
 * explicit u8 length byte plus itself (1+n).
 *
 * This is a freestanding twin of src/kdp_protocol_table.inc's
 * kdp_op_payload_length() (parity-pinned in check_length_table_parity()):
 * every consumer port must match it exactly.
 */
static bool kdp_v2_op_payload_length(uint8_t opcode, const uint8_t *payload, size_t available,
                                     size_t *out_length) {
    size_t length;

    if (out_length == NULL) {
        return false;
    }

    if (opcode >= KDP_V2_OP_EXTENSION_FIRST) {
        if (payload == NULL || available < 1U) {
            return false;
        }
        *out_length = (size_t)payload[0] + 1U;
        return true;
    }

    switch (opcode) {
    case KDP_V2_OP_END_FRAME: /* u16 crc16 trailer (v2) */
    case KDP_V2_OP_CLEAR:
    case KDP_V2_OP_RES_EVICT:
    case KDP_V2_OP_FILL: /* u16 colour, pen state */
        length = 2U;
        break;
    case KDP_V2_OP_STROKE: /* u16 colour, u8 weight */
        length = 3U;
        break;
    case KDP_V2_OP_PEN_RGB888: /* u8 which, r, g, b */
        length = 4U;
        break;
    case KDP_V2_OP_RING: /* i16 cx, cy - u16 r */
    case KDP_V2_OP_PEN_DISC:
        length = 6U;
        break;
    case KDP_V2_OP_RECT:
    case KDP_V2_OP_ARC: /* i16 cx, cy - u16 r, ang0, ang1 */
        length = 10U;
        break;
    case KDP_V2_OP_RECT_ROUND:
    case KDP_V2_OP_LINE:
    case KDP_V2_OP_BLIT:
        length = 11U;
        break;
    case KDP_V2_OP_CIRCLE:
    case KDP_V2_OP_CLIP:
    case KDP_V2_OP_ELLIPSE:  /* i16 cx, cy - u16 rx, ry */
    case KDP_V2_OP_PEN_RECT: /* i16 x, y - u16 w, h */
        length = 8U;
        break;
    case KDP_V2_OP_CD_DISC: /* i16 cx, cy - u16 radius, phase, light - u8 gain, flags, seed */
    case KDP_V2_OP_RES_DECLARE:
        length = 13U;
        break;
    case KDP_V2_OP_TRIANGLE:
        length = 14U;
        break;
    case KDP_V2_OP_GRADIENT_LINEAR:
        /* i16 x0,y0,x1,y1, u8 n, u8 reserved -> n at payload[8]; 10 + 3n. */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 10U + 3U * (size_t)payload[8];
        break;
    case KDP_V2_OP_GRADIENT_RADIAL:
        /* i16 cx,cy, u16 r, u8 n, u8 reserved -> n at payload[6]; 8 + 3n. */
        if (payload == NULL || available < 7U) {
            return false;
        }
        length = 8U + 3U * (size_t)payload[6];
        break;
    case KDP_V2_OP_CLIP_RESET:
    case KDP_V2_OP_TRANSFORM_RESET:
    case KDP_V2_OP_PUSH: /* state scope open/close, no payload */
    case KDP_V2_OP_POP:
    case KDP_V2_OP_NO_FILL:
    case KDP_V2_OP_NO_STROKE:
        length = 0U;
        break;
    case KDP_V2_OP_BLEND_MODE:
    case KDP_V2_OP_PEN_ALPHA: /* u8 alpha */
        length = 1U;
        break;
    case KDP_V2_OP_TRANSFORM:
        /* blob matrix36: a constant 36-byte payload, no length field. */
        length = 36U;
        break;
    case KDP_V2_OP_POLYGON:
        /* u8 count - verts (i16 x, i16 y) x n; n at payload[0], 1 + 4n. */
        if (payload == NULL || available < 1U) {
            return false;
        }
        length = 1U + 4U * (size_t)payload[0];
        break;
    case KDP_V2_OP_CURVE:
        /* u8 kind, closed, tol, count - pts x n; n at payload[3], 4 + 4n. */
        if (payload == NULL || available < 4U) {
            return false;
        }
        length = 4U + 4U * (size_t)payload[3];
        break;
    case KDP_V2_OP_RES_CHUNK:
        /* u16 res, u32 offset, u16 n -> n at payload[6..7]; 8 + n. */
        if (payload == NULL || available < 8U) {
            return false;
        }
        length = 8U + (size_t)(payload[6] | ((size_t)payload[7] << 8));
        break;
    case KDP_V2_OP_RES_COMMIT:
        length = 6U;
        break;
    case KDP_V2_OP_FONT_FACE:
        /* u8 font, u8 flags, u16 weight, u8 fallback, u8 n -> n at payload[5]. */
        if (payload == NULL || available < 6U) {
            return false;
        }
        length = 6U + (size_t)payload[5];
        break;
    case KDP_V2_OP_TEXT:
        /* i16 x, y, u8 font, u8 size, u16 colour, u8 n -> n at payload[8]. */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 9U + (size_t)payload[8];
        break;
    default:
        return false;
    }

    *out_length = length;
    return true;
}

/* ---- completed-frame model ---------------------------------------------- */

typedef struct {
    uint8_t seq;
    uint8_t frame_flags; /* CHECKPOINT / RESYNC bits from the FINAL chunk */
    uint8_t chunks;
    bool crc_ok;
    size_t payload_length;
    uint8_t payload[MAX_FRAME_BYTES];
} completed_frame_t;

typedef struct {
    completed_frame_t frames[MAX_COMPLETED_FRAMES];
    size_t frame_count;
    int discarded; /* partial frames dropped by a seq change */
    int stale;     /* chunks with seq <= last completed (torn-frame guard) */
} replay_t;

/* ---- expected-fixture tables --------------------------------------------- */

typedef struct {
    uint8_t seq;
    uint8_t chunks;
    uint8_t frame_flags; /* frame-level flags on the FINAL chunk */
    bool crc_valid;      /* false => the fixture CRC must be rejected */
    const uint8_t *ops;  /* expected opcode sequence */
    size_t op_count;
} expected_frame_t;

typedef struct {
    const char *name;
    const expected_frame_t *frames;
    size_t frame_count;
    bool check_chunked_semantics; /* frames_chunked: 1 complete / 1 discard / 2 stale */
    bool check_checkpoint_depth;  /* stream_checkpoint: replay-depth rule */
} expected_fixture_t;

/* frames_basic: resources + every core primitive with clip/offscreen coords */
/* 28 ops: CLEAR, RES_DECLARE(atlas), 21x RES_CHUNK(atlas),
 * RES_COMMIT(atlas), RES_DECLARE(image), RES_CHUNK(image), RES_COMMIT(image),
 * END_FRAME. */
static const uint8_t kBasicF0Ops[] = {
    KDP_V2_OP_CLEAR,       KDP_V2_OP_RES_DECLARE, KDP_V2_OP_RES_CHUNK,  KDP_V2_OP_RES_CHUNK,
    KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,  KDP_V2_OP_RES_CHUNK,
    KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,  KDP_V2_OP_RES_CHUNK,
    KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,  KDP_V2_OP_RES_CHUNK,
    KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,  KDP_V2_OP_RES_CHUNK,
    KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_CHUNK,  KDP_V2_OP_RES_COMMIT,
    KDP_V2_OP_RES_DECLARE, KDP_V2_OP_RES_CHUNK,   KDP_V2_OP_RES_COMMIT, KDP_V2_OP_END_FRAME,
};
static const uint8_t kBasicF1Ops[] = {
    KDP_V2_OP_CLEAR, KDP_V2_OP_BLEND_MODE, KDP_V2_OP_RECT,      KDP_V2_OP_RECT,
    KDP_V2_OP_RECT,  KDP_V2_OP_RECT_ROUND, KDP_V2_OP_CIRCLE,    KDP_V2_OP_CIRCLE,
    KDP_V2_OP_LINE,  KDP_V2_OP_LINE,       KDP_V2_OP_TEXT,      KDP_V2_OP_TEXT,
    KDP_V2_OP_BLIT,  KDP_V2_OP_BLIT,       KDP_V2_OP_END_FRAME,
};
static const uint8_t kBasicF2Ops[] = {
    KDP_V2_OP_CLEAR,      KDP_V2_OP_CLIP, KDP_V2_OP_RECT,      KDP_V2_OP_RECT,
    KDP_V2_OP_CLIP_RESET, KDP_V2_OP_RECT, KDP_V2_OP_END_FRAME,
};
static const expected_frame_t kBasicFrames[] = {
    {0U, 22U, 0U, true, kBasicF0Ops, sizeof(kBasicF0Ops) / sizeof(kBasicF0Ops[0])},
    {1U, 1U, 0U, true, kBasicF1Ops, sizeof(kBasicF1Ops) / sizeof(kBasicF1Ops[0])},
    {2U, 1U, 0U, true, kBasicF2Ops, sizeof(kBasicF2Ops) / sizeof(kBasicF2Ops[0])},
};

/* frames_state: CLIP / BLEND_MODE / TRANSFORM / TRANSFORM_RESET sequences */
static const uint8_t kStateF0Ops[] = {
    KDP_V2_OP_CLEAR,      KDP_V2_OP_CLIP,
    KDP_V2_OP_RECT,       KDP_V2_OP_CLIP_RESET,
    KDP_V2_OP_BLEND_MODE, KDP_V2_OP_TRANSFORM,
    KDP_V2_OP_RECT,       KDP_V2_OP_TRANSFORM,
    KDP_V2_OP_CIRCLE,     KDP_V2_OP_TRANSFORM_RESET,
    KDP_V2_OP_RECT,       KDP_V2_OP_END_FRAME,
};
static const uint8_t kStateF1Ops[] = {
    KDP_V2_OP_CLEAR,      KDP_V2_OP_CLIP,       KDP_V2_OP_RECT,       KDP_V2_OP_BLEND_MODE,
    KDP_V2_OP_BLEND_MODE, KDP_V2_OP_BLEND_MODE, KDP_V2_OP_CLIP_RESET, KDP_V2_OP_END_FRAME,
};
static const uint8_t kStateF2Ops[] = {
    KDP_V2_OP_CLEAR,           KDP_V2_OP_TRANSFORM, KDP_V2_OP_RECT,
    KDP_V2_OP_TRANSFORM_RESET, KDP_V2_OP_END_FRAME,
};
static const expected_frame_t kStateFrames[] = {
    {0U, 1U, 0U, true, kStateF0Ops, sizeof(kStateF0Ops) / sizeof(kStateF0Ops[0])},
    {1U, 1U, 0U, true, kStateF1Ops, sizeof(kStateF1Ops) / sizeof(kStateF1Ops[0])},
    {2U, 1U, 0U, true, kStateF2Ops, sizeof(kStateF2Ops) / sizeof(kStateF2Ops[0])},
};

/* frames_gradient: linear + radial, 2/3/4 stops, clip-bounded regions */
static const uint8_t kGradF0Ops[] = {
    KDP_V2_OP_CLEAR,      KDP_V2_OP_CLIP,      KDP_V2_OP_GRADIENT_LINEAR,
    KDP_V2_OP_CLIP_RESET, KDP_V2_OP_CLIP,      KDP_V2_OP_GRADIENT_LINEAR,
    KDP_V2_OP_CLIP_RESET, KDP_V2_OP_CLIP,      KDP_V2_OP_GRADIENT_RADIAL,
    KDP_V2_OP_CLIP_RESET, KDP_V2_OP_CLIP,      KDP_V2_OP_GRADIENT_RADIAL,
    KDP_V2_OP_CLIP_RESET, KDP_V2_OP_END_FRAME,
};
static const uint8_t kGradF1Ops[] = {
    KDP_V2_OP_CLEAR,           KDP_V2_OP_CLIP,       KDP_V2_OP_GRADIENT_LINEAR,
    KDP_V2_OP_GRADIENT_RADIAL, KDP_V2_OP_CLIP_RESET, KDP_V2_OP_END_FRAME,
};
static const expected_frame_t kGradFrames[] = {
    {0U, 1U, 0U, true, kGradF0Ops, sizeof(kGradF0Ops) / sizeof(kGradF0Ops[0])},
    {1U, 1U, 0U, true, kGradF1Ops, sizeof(kGradF1Ops) / sizeof(kGradF1Ops[0])},
};

/* frames_triangle: degenerate (zero-area) + normal + offscreen */
static const uint8_t kTriF0Ops[] = {
    KDP_V2_OP_CLEAR,    KDP_V2_OP_TRIANGLE, KDP_V2_OP_TRIANGLE,  KDP_V2_OP_TRIANGLE,
    KDP_V2_OP_TRIANGLE, KDP_V2_OP_TRIANGLE, KDP_V2_OP_END_FRAME,
};
static const uint8_t kTriF1Ops[] = {
    KDP_V2_OP_CLEAR,
    KDP_V2_OP_TRIANGLE,
    KDP_V2_OP_TRIANGLE,
    KDP_V2_OP_END_FRAME,
};
static const expected_frame_t kTriFrames[] = {
    {0U, 1U, 0U, true, kTriF0Ops, sizeof(kTriF0Ops) / sizeof(kTriF0Ops[0])},
    {1U, 1U, 0U, true, kTriF1Ops, sizeof(kTriF1Ops) / sizeof(kTriF1Ops[0])},
};

/* frames_chunked: only the interrupting seq-6 frame completes. */
static const uint8_t kChunkedF6Ops[] = {
    KDP_V2_OP_CLEAR,     KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE,
    KDP_V2_OP_CIRCLE,    KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE,
    KDP_V2_OP_CIRCLE,    KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE,
    KDP_V2_OP_CIRCLE,    KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE,
    KDP_V2_OP_CIRCLE,    KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE,
    KDP_V2_OP_CIRCLE,    KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_CIRCLE, KDP_V2_OP_TRIANGLE,
    KDP_V2_OP_END_FRAME,
};
static const expected_frame_t kChunkedFrames[] = {
    {6U, 2U, 0U, true, kChunkedF6Ops, sizeof(kChunkedF6Ops) / sizeof(kChunkedF6Ops[0])},
};

/* frames_crc_bad: the one frame decodes but its END_FRAME CRC must fail. */
static const uint8_t kCrcBadOps[] = {
    KDP_V2_OP_CLEAR,
    KDP_V2_OP_RECT,
    KDP_V2_OP_END_FRAME,
};
static const expected_frame_t kCrcBadFrames[] = {
    {9U, 1U, 0U, false, kCrcBadOps, sizeof(kCrcBadOps) / sizeof(kCrcBadOps[0])},
};

/* stream_checkpoint: connect checkpoint + live frames + RESYNC-answer. */
static const uint8_t kCkptF0Ops[] = {KDP_V2_OP_CLEAR, KDP_V2_OP_RECT, KDP_V2_OP_END_FRAME};
static const uint8_t kCkptF1Ops[] = {KDP_V2_OP_CLEAR, KDP_V2_OP_CIRCLE, KDP_V2_OP_END_FRAME};
static const uint8_t kCkptF2Ops[] = {KDP_V2_OP_CLEAR, KDP_V2_OP_RECT_ROUND, KDP_V2_OP_END_FRAME};
static const uint8_t kCkptF3Ops[] = {KDP_V2_OP_CLEAR, KDP_V2_OP_LINE, KDP_V2_OP_END_FRAME};
static const uint8_t kCkptF4Ops[] = {KDP_V2_OP_CLEAR, KDP_V2_OP_TRIANGLE, KDP_V2_OP_END_FRAME};
static const uint8_t kCkptF5Ops[] = {KDP_V2_OP_CLEAR, KDP_V2_OP_RECT, KDP_V2_OP_END_FRAME};
/* seq 6 = replay of seqs 1..5 + the current frame's ops (CLEAR + RECT). */
static const uint8_t kCkptF6Ops[] = {
    KDP_V2_OP_CLEAR,      KDP_V2_OP_CIRCLE,    KDP_V2_OP_END_FRAME, KDP_V2_OP_CLEAR,
    KDP_V2_OP_RECT_ROUND, KDP_V2_OP_END_FRAME, KDP_V2_OP_CLEAR,     KDP_V2_OP_LINE,
    KDP_V2_OP_END_FRAME,  KDP_V2_OP_CLEAR,     KDP_V2_OP_TRIANGLE,  KDP_V2_OP_END_FRAME,
    KDP_V2_OP_CLEAR,      KDP_V2_OP_RECT,      KDP_V2_OP_END_FRAME, KDP_V2_OP_CLEAR,
    KDP_V2_OP_RECT,       KDP_V2_OP_END_FRAME,
};
static const expected_frame_t kCkptFrames[] = {
    {0U, 1U, KDP_V2_FLAG_CHECKPOINT, true, kCkptF0Ops, sizeof(kCkptF0Ops) / sizeof(kCkptF0Ops[0])},
    {1U, 1U, 0U, true, kCkptF1Ops, sizeof(kCkptF1Ops) / sizeof(kCkptF1Ops[0])},
    {2U, 1U, 0U, true, kCkptF2Ops, sizeof(kCkptF2Ops) / sizeof(kCkptF2Ops[0])},
    {3U, 1U, 0U, true, kCkptF3Ops, sizeof(kCkptF3Ops) / sizeof(kCkptF3Ops[0])},
    {4U, 1U, 0U, true, kCkptF4Ops, sizeof(kCkptF4Ops) / sizeof(kCkptF4Ops[0])},
    {5U, 1U, 0U, true, kCkptF5Ops, sizeof(kCkptF5Ops) / sizeof(kCkptF5Ops[0])},
    {6U, 1U, KDP_V2_FLAG_CHECKPOINT | KDP_V2_FLAG_RESYNC, true, kCkptF6Ops,
     sizeof(kCkptF6Ops) / sizeof(kCkptF6Ops[0])},
};

static const expected_fixture_t kFixtures[] = {
    {"frames_basic", kBasicFrames, 3U, false, false},
    {"frames_state", kStateFrames, 3U, false, false},
    {"frames_gradient", kGradFrames, 2U, false, false},
    {"frames_triangle", kTriFrames, 2U, false, false},
    {"frames_chunked", kChunkedFrames, 1U, true, false},
    {"frames_crc_bad", kCrcBadFrames, 1U, false, false},
    {"stream_checkpoint", kCkptFrames, 7U, false, true},
};

/* ---- fixture loading + replay -------------------------------------------- */

static int load_fixture(const char *name, replay_t *out) {
    char path[512];
    FILE *f;
    long file_size;
    uint8_t *stream = NULL;
    size_t offset = 0;
    int rc = 1;

    snprintf(path, sizeof(path), "%s/%s.bin", KDP_V2_FIXTURES_DIR, name);
    f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 1;
    }
    file_size = ftell(f);
    if (file_size < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return 1;
    }
    stream = (uint8_t *)malloc((size_t)file_size);
    if (stream == NULL || fread(stream, 1, (size_t)file_size, f) != (size_t)file_size) {
        fclose(f);
        free(stream);
        return 1;
    }
    fclose(f);

    memset(out, 0, sizeof(*out));
    {
        bool active = false;
        uint8_t act_seq = 0U;
        size_t partial_length = 0;
        size_t partial_chunks = 0;
        int last_completed = -1;
        uint8_t frame_flags = 0U;

        while (offset + 2U <= (size_t)file_size) {
            size_t chunk_bytes = (size_t)stream[offset] | ((size_t)stream[offset + 1] << 8);
            offset += 2U;
            if (chunk_bytes < KDP_V2_HEADER_SIZE || offset + chunk_bytes > (size_t)file_size) {
                fprintf(stderr, "%s: chunk runs past end of stream\n", name);
                goto done;
            }

            const uint8_t *hdr = stream + offset;
            const uint8_t *payload = stream + offset + KDP_V2_HEADER_SIZE;
            size_t payload_length = chunk_bytes - KDP_V2_HEADER_SIZE;
            offset += chunk_bytes;

            /* Header validation: version, reserved, chunk geometry, flags. */
            if (hdr[0] != KDP_V2_VERSION) {
                fprintf(stderr, "%s: chunk version %u, expected %u\n", name, hdr[0],
                        KDP_V2_VERSION);
                goto done;
            }
            if (hdr[5] != 0U) {
                fprintf(stderr, "%s: reserved header byte %u, expected 0\n", name, hdr[5]);
                goto done;
            }
            if (hdr[3] == 0U || hdr[2] >= hdr[3]) {
                fprintf(stderr, "%s: bad chunk index/count (%u/%u)\n", name, hdr[2], hdr[3]);
                goto done;
            }
            if ((hdr[4] & ~(KDP_V2_FLAG_FINAL | KDP_V2_FLAG_CHECKPOINT | KDP_V2_FLAG_RESYNC)) !=
                0U) {
                fprintf(stderr, "%s: unknown flag bits 0x%02x\n", name, hdr[4]);
                goto done;
            }

            /* Drop-stale: a chunk with a different seq discards the partial. */
            if (active && hdr[1] != act_seq) {
                out->discarded++;
                active = false;
            }
            /* A chunk whose seq is not newer than the last completed frame is
             * stale: a late FINAL of a superseded frame must not render. */
            if (last_completed >= 0 && (int)hdr[1] <= last_completed) {
                out->stale++;
                continue;
            }
            if (!active) {
                active = true;
                act_seq = hdr[1];
                partial_length = 0;
                partial_chunks = 0;
                frame_flags = hdr[4] & ~KDP_V2_FLAG_FINAL;
            }
            /* Chunk geometry within a frame: contiguous 0-based indexes. */
            if (hdr[2] != partial_chunks) {
                fprintf(stderr, "%s: chunk index %u, expected %u\n", name, hdr[2],
                        (unsigned)partial_chunks);
                goto done;
            }
            if ((hdr[4] & KDP_V2_FLAG_FINAL) != 0U && hdr[2] + 1U != hdr[3]) {
                fprintf(stderr, "%s: FINAL chunk %u of %u\n", name, hdr[2], hdr[3]);
                goto done;
            }
            partial_chunks++;
            if (partial_length + payload_length > sizeof(out->frames[0].payload)) {
                fprintf(stderr, "%s: frame too large\n", name);
                goto done;
            }
            memcpy(out->frames[out->frame_count].payload + partial_length, payload, payload_length);
            partial_length += payload_length;

            if ((hdr[4] & KDP_V2_FLAG_FINAL) != 0U) {
                completed_frame_t *frame = &out->frames[out->frame_count];
                frame->seq = act_seq;
                frame->frame_flags = frame_flags;
                frame->chunks = (uint8_t)partial_chunks;
                frame->payload_length = partial_length;
                /* The frame payload must end with END_FRAME; its crc16 covers
                 * every byte before the END_FRAME opcode. */
                if (partial_length < 3U ||
                    frame->payload[partial_length - 3] != KDP_V2_OP_END_FRAME) {
                    fprintf(stderr, "%s: frame seq %u missing trailing END_FRAME\n", name, act_seq);
                    goto done;
                }
                {
                    uint16_t stored =
                        (uint16_t)(frame->payload[partial_length - 2] |
                                   ((uint16_t)frame->payload[partial_length - 1] << 8));
                    uint16_t computed = kdp_v2_crc16(frame->payload, partial_length - 3U);
                    frame->crc_ok = stored == computed;
                }
                out->frame_count++;
                last_completed = (int)act_seq;
                active = false;
            }
        }
        if (active) {
            fprintf(stderr, "%s: stream ends with a partial frame\n", name);
            goto done;
        }
    }

    rc = 0;
done:
    free(stream);
    return rc;
}

/* ---- op walk -------------------------------------------------------------- */

static int walk_frame(const expected_fixture_t *fixture, const expected_frame_t *expected,
                      const completed_frame_t *frame) {
    size_t offset = 0;
    size_t op_index = 0;
    const size_t length = frame->payload_length;
    const uint8_t *data = frame->payload;

    while (offset < length) {
        uint8_t opcode = data[offset];
        size_t payload_len = 0;
        size_t op_length;

        if (!kdp_v2_op_payload_length(opcode, data + offset + 1, length - offset - 1,
                                      &payload_len)) {
            fprintf(stderr, "%s: seq %u: cannot derive length for op 0x%02x at %zu\n",
                    fixture->name, expected->seq, opcode, offset);
            return 1;
        }
        op_length = 1U + payload_len;
        if (offset + op_length > length) {
            fprintf(stderr, "%s: seq %u: op 0x%02x at %zu runs past frame end\n", fixture->name,
                    expected->seq, opcode, offset);
            return 1;
        }
        if (op_index >= expected->op_count || opcode != expected->ops[op_index]) {
            fprintf(stderr, "%s: seq %u: op %zu = 0x%02x, expected 0x%02x\n", fixture->name,
                    expected->seq, op_index, opcode,
                    op_index < expected->op_count ? expected->ops[op_index] : 0xFFU);
            return 1;
        }
        /* The final op of every frame is END_FRAME with a 2-byte payload. */
        if (opcode == KDP_V2_OP_END_FRAME && payload_len != 2U) {
            fprintf(stderr, "%s: seq %u: END_FRAME payload %zu, expected 2\n", fixture->name,
                    expected->seq, payload_len);
            return 1;
        }
        offset += op_length;
        op_index++;
    }

    if (op_index != expected->op_count) {
        fprintf(stderr, "%s: seq %u: walked %zu ops, expected %zu\n", fixture->name, expected->seq,
                op_index, expected->op_count);
        return 1;
    }
    if (offset != length) {
        fprintf(stderr, "%s: seq %u: walked %zu of %zu bytes\n", fixture->name, expected->seq,
                offset, length);
        return 1;
    }
    return 0;
}

/* ---- checkpoint replay-depth rule ----------------------------------------- */

/*
 * A CHECKPOINT frame replays the last KDP_CHECKPOINT_DEPTH completed frames of
 * ops + the current frame's ops (section 3.1). The fixture's RESYNC-answer
 * (seq 6) must therefore be byte-identical to the concatenation of the live
 * frames seqs 1..5 (5 <= KDP_CHECKPOINT_DEPTH) plus the current frame's ops
 * (CLEAR 0x0000, RECT 30,30,90,90,0xF81F) plus its own END_FRAME whose CRC
 * covers the whole replayed prefix.
 */
static int check_checkpoint_depth(const char *name, const replay_t *replay) {
    const completed_frame_t *answer = NULL;
    const completed_frame_t *connect = NULL;
    size_t i;
    uint8_t expected[MAX_FRAME_BYTES];
    size_t expected_length = 0;
    uint8_t current_ops[14];
    size_t current_length = 0;
    uint16_t answer_crc;

    for (i = 0; i < replay->frame_count; i++) {
        const completed_frame_t *f = &replay->frames[i];
        if (f->seq == 6U) {
            answer = f;
        }
        if (f->seq == 0U) {
            connect = f;
        }
    }
    if (connect == NULL || answer == NULL) {
        fprintf(stderr, "%s: missing checkpoint frames\n", name);
        return 1;
    }
    if ((connect->frame_flags & KDP_V2_FLAG_CHECKPOINT) == 0U) {
        fprintf(stderr, "%s: connect checkpoint missing CHECKPOINT flag\n", name);
        return 1;
    }
    if ((answer->frame_flags & KDP_V2_FLAG_CHECKPOINT) == 0U ||
        (answer->frame_flags & KDP_V2_FLAG_RESYNC) == 0U) {
        fprintf(stderr, "%s: resync answer missing CHECKPOINT|RESYNC flags\n", name);
        return 1;
    }

    /* Rebuild the expected answer: live seqs 1..5 (5 <= DEPTH), then the
     * current frame's ops, then END_FRAME over the whole prefix. */
    for (i = 0; i < replay->frame_count; i++) {
        const completed_frame_t *f = &replay->frames[i];
        if (f->seq >= 1U && f->seq <= 5U) {
            if (expected_length + f->payload_length > sizeof(expected)) {
                return 1;
            }
            memcpy(expected + expected_length, f->payload, f->payload_length);
            expected_length += f->payload_length;
        }
    }
    {
        /* CLEAR colour 0 */
        current_ops[current_length++] = KDP_V2_OP_CLEAR;
        current_ops[current_length++] = 0x00;
        current_ops[current_length++] = 0x00;
        /* RECT 30, 30, 90, 90, colour 0xF81F */
        current_ops[current_length++] = KDP_V2_OP_RECT;
        current_ops[current_length++] = 30; /* x low */
        current_ops[current_length++] = 0;
        current_ops[current_length++] = 30; /* y low */
        current_ops[current_length++] = 0;
        current_ops[current_length++] = 90; /* w low */
        current_ops[current_length++] = 0;
        current_ops[current_length++] = 90; /* h low */
        current_ops[current_length++] = 0;
        current_ops[current_length++] = 0x1F; /* colour low */
        current_ops[current_length++] = 0xF8; /* colour high */
    }
    if (expected_length + current_length + 3U > sizeof(expected)) {
        return 1;
    }
    memcpy(expected + expected_length, current_ops, current_length);
    expected_length += current_length;
    answer_crc = kdp_v2_crc16(expected, expected_length);
    expected[expected_length++] = KDP_V2_OP_END_FRAME;
    expected[expected_length++] = (uint8_t)(answer_crc & 0xFFU);
    expected[expected_length++] = (uint8_t)(answer_crc >> 8);

    if (expected_length != answer->payload_length ||
        memcmp(expected, answer->payload, expected_length) != 0) {
        fprintf(stderr, "%s: resync-answer does not replay last 5 frames + current\n", name);
        return 1;
    }
    return 0;
}

/* ---- main ----------------------------------------------------------------- */

/* ---- length-table parity pin ---------------------------------------------- */

/*
 * Sweep every opcode byte 0x00..0xFF against payload slices of every
 * interesting length and assert the freestanding walk (the conformance
 * oracle) agrees exactly with the generated table's kdp_op_payload_length()
 * from src/kdp_protocol_table.inc. Both must return the same ok/length for
 * the same input, including the too-short, NULL-payload and unknown-opcode
 * failure paths - so a hand-edit of either side is caught.
 */
/*
 * The four core rows KDP v4 retired, and the row that replaced each one.
 *
 * The table in this file is FREESTANDING and frozen at the v2 corpus: it must
 * keep matching the v2 bytes under tests/fixtures/kdp_v2, so it still knows
 * these opcodes. The generated table projects the vendored pin at v4, which no
 * longer declares them, so it refuses them by name. That disagreement is the
 * whole content of this list: it is exact, and every other opcode must still
 * agree byte for byte.
 *
 * The numbers are unallocated, not re-meant. A v4 frame that carries 0x06, 0x07,
 * 0x51 or 0x52 is MALFORMED and refused; nothing may ever assign them a second
 * meaning, which is why the survivors below are different numbers.
 */
static const struct {
    uint8_t opcode;
    const char *name;
    const char *survivor;
} kRetiredInV4[] = {
    {KDP_V2_OP_TEXT, "TEXT", "TEXT_RUN (0xCC)"},
    {KDP_V2_OP_BLIT, "BLIT", "IMAGE (0xCA)"},
    {KDP_V2_OP_PEN_RECT, "PEN_RECT", "FILL_RECT (0x02)"},
    {KDP_V2_OP_PEN_DISC, "PEN_DISC", "CIRCLE (0x04)"},
};

/* Name of the retired row `opcode` is, or NULL when v4 still declares it. */
static const char *retired_in_v4(uint8_t opcode) {
    for (size_t i = 0U; i < sizeof(kRetiredInV4) / sizeof(kRetiredInV4[0]); i++) {
        if (kRetiredInV4[i].opcode == opcode) {
            return kRetiredInV4[i].name;
        }
    }
    return NULL;
}

static int check_length_table_parity(void) {
    static const size_t probes[] = {0U, 1U, 5U, 6U, 7U, 8U, 9U, 16U, 31U, 255U};
    uint8_t payload[512];
    size_t failed = 0U;
    size_t retired_seen = 0U;

    for (unsigned opcode = 0U; opcode <= 0xFFU; opcode++) {
        size_t pi;
        const char *retired = retired_in_v4((uint8_t)opcode);
        bool retired_known = false;

        for (pi = 0U; pi < sizeof(probes) / sizeof(probes[0]); pi++) {
            size_t available = probes[pi];
            size_t free_len = 0U;
            size_t gen_len = 0U;
            bool free_ok;
            bool gen_ok;

            for (size_t i = 0U; i < available; i++) {
                payload[i] = (uint8_t)(opcode + i * 7U + 3U);
            }
            free_ok = kdp_v2_op_payload_length((uint8_t)opcode, payload, available, &free_len);
            gen_ok = kdp_op_payload_length((uint8_t)opcode, payload, available, &gen_len);
            if (retired != NULL) {
                /* CLASSIFIED, not excused: the freestanding v2 walk must still
                 * know the row (at least one length it can resolve) and the
                 * generated v4 walk must refuse it at EVERY length. A change in
                 * either direction fails here. */
                retired_known = retired_known || free_ok;
                if (gen_ok) {
                    fprintf(stderr,
                            "length parity: retired %s (0x%02x) avail %zu: the generated v4"
                            " walk answered len %zu; a retired opcode is refused, never re-meant\n",
                            retired, opcode, available, gen_len);
                    if (++failed >= 10U) {
                        return 1;
                    }
                }
                continue;
            }
            if (free_ok != gen_ok || (free_ok && free_len != gen_len)) {
                fprintf(stderr,
                        "length parity: opcode 0x%02x avail %zu: freestanding %s%zu"
                        " generated %s%zu\n",
                        opcode, available, free_ok ? "" : "fail(", free_len, gen_ok ? "" : "fail(",
                        gen_len);
                if (++failed >= 10U) {
                    return 1;
                }
            }
        }
        if (retired != NULL) {
            if (!retired_known) {
                fprintf(stderr,
                        "length parity: retired %s (0x%02x) is unknown to the freestanding v2"
                        " walk too; the frozen corpus could not have carried it\n",
                        retired, opcode);
                if (++failed >= 10U) {
                    return 1;
                }
            }
            retired_seen++;
            continue; /* the NULL-payload probe is covered below for the rest */
        }
        /* NULL payload: the variable ops must refuse it at every length. */
        {
            size_t free_len = 0U;
            size_t gen_len = 0U;
            bool free_ok = kdp_v2_op_payload_length((uint8_t)opcode, NULL, 31U, &free_len);
            bool gen_ok = kdp_op_payload_length((uint8_t)opcode, NULL, 31U, &gen_len);
            if (free_ok != gen_ok || (free_ok && free_len != gen_len)) {
                fprintf(stderr, "length parity: opcode 0x%02x NULL payload mismatch\n", opcode);
                if (++failed >= 10U) {
                    return 1;
                }
            }
        }
    }
    if (retired_seen != sizeof(kRetiredInV4) / sizeof(kRetiredInV4[0])) {
        fprintf(stderr, "length parity: %zu retired opcode(s) swept, %zu listed\n", retired_seen,
                sizeof(kRetiredInV4) / sizeof(kRetiredInV4[0]));
        return 1;
    }
    printf("length-table parity: freestanding walk == generated kdp_op_payload_length()"
           " over all 256 opcodes, with the %zu v4-retired rows classified by name\n",
           retired_seen);
    return failed == 0U ? 0 : 1;
}

int main(void) {
    size_t fixture_index;
    int failures = 0;

    /* The freestanding fixture walk must agree with the generated table. */
    if (check_length_table_parity() != 0) {
        return 1;
    }

    /* CRC-16/CCITT-FALSE self-check: every port must reproduce 0x29B1. */
    {
        static const char check[] = "123456789";
        uint16_t crc = kdp_v2_crc16((const uint8_t *)check, sizeof(check) - 1U);
        if (crc != 0x29B1U) {
            fprintf(stderr, "CRC-16/CCITT-FALSE self-check failed: got 0x%04x, expected 0x29B1\n",
                    crc);
            return 1;
        }
    }

    for (fixture_index = 0U; fixture_index < sizeof(kFixtures) / sizeof(kFixtures[0]);
         fixture_index++) {
        const expected_fixture_t *fixture = &kFixtures[fixture_index];
        replay_t replay;
        size_t i;

        if (load_fixture(fixture->name, &replay) != 0) {
            failures++;
            continue;
        }

        if (replay.frame_count != fixture->frame_count) {
            fprintf(stderr, "%s: %zu completed frame(s), expected %zu\n", fixture->name,
                    replay.frame_count, fixture->frame_count);
            failures++;
            continue;
        }

        for (i = 0U; i < fixture->frame_count; i++) {
            const expected_frame_t *expected = &fixture->frames[i];
            const completed_frame_t *frame = &replay.frames[i];

            if (frame->seq != expected->seq) {
                fprintf(stderr, "%s: completed seq %u, expected %u\n", fixture->name, frame->seq,
                        expected->seq);
                failures++;
                continue;
            }
            if (frame->chunks != expected->chunks) {
                fprintf(stderr, "%s: seq %u has %u chunk(s), expected %u\n", fixture->name,
                        frame->seq, frame->chunks, expected->chunks);
                failures++;
                continue;
            }
            if (frame->frame_flags != expected->frame_flags) {
                fprintf(stderr, "%s: seq %u flags 0x%02x, expected 0x%02x\n", fixture->name,
                        frame->seq, frame->frame_flags, expected->frame_flags);
                failures++;
                continue;
            }
            if (walk_frame(fixture, expected, frame) != 0) {
                failures++;
                continue;
            }
            if (frame->crc_ok != expected->crc_valid) {
                fprintf(stderr, "%s: seq %u END_FRAME CRC %s, expected %s\n", fixture->name,
                        frame->seq, frame->crc_ok ? "valid" : "INVALID",
                        expected->crc_valid ? "valid" : "INVALID");
                failures++;
            }
        }

        if (fixture->check_chunked_semantics) {
            /* The interrupted seq-5 frame must cost exactly one partial
             * discard and its two late chunks must be stale. */
            if (replay.discarded != 1 || replay.stale != 2) {
                fprintf(stderr, "%s: expected 1 discard and 2 stale chunks, got %d and %d\n",
                        fixture->name, replay.discarded, replay.stale);
                failures++;
            }
        } else if (replay.discarded != 0 || replay.stale != 0) {
            fprintf(stderr, "%s: unexpected discarded/stale chunks (%d/%d)\n", fixture->name,
                    replay.discarded, replay.stale);
            failures++;
        }

        if (fixture->check_checkpoint_depth &&
            check_checkpoint_depth(fixture->name, &replay) != 0) {
            failures++;
        }
    }

    if (failures != 0) {
        fprintf(stderr, "kdp_v2 fixtures: %d failure(s)\n", failures);
        return 1;
    }
    {
        size_t fixture_count = sizeof(kFixtures) / sizeof(kFixtures[0]);
        size_t total = 0;
        for (fixture_index = 0U; fixture_index < fixture_count; fixture_index++) {
            total += kFixtures[fixture_index].frame_count;
        }
        printf("kdp_v2 fixtures: %zu fixtures, %zu completed frames walked with the shared "
               "length table\n",
               fixture_count, total);
        printf("  END_FRAME CRC-16/CCITT-FALSE verified, drop-stale + checkpoint replay-depth "
               "rules verified\n");
    }
    return 0;
}
