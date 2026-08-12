/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP v2 wire decoder — freestanding C11, no raylib, no heap.
 *
 * The first client of the KDP v2 protocol (docs/KDP_V2.md): pure
 * wire -> render-command translation. src/kdp_protocol.h has since landed
 * the v2 table (KDP_VERSION 2); this decoder is the desktop port of that
 * same frozen walk, byte-for-byte, so a stream that decodes on the device
 * decodes identically here. The length table matches docs/KDP_V2.md §3.2
 * exactly and agrees with the fixture corpus (tests/fixtures/kdp_v2).
 *
 * Layout conventions (frozen by KDP v2, carried from v1):
 *   * little-endian, fixed-width fields; no alignment assumptions
 *   * colours are RGB565; coordinates signed 16-bit, may fall off-canvas
 *   * payload lengths are given excluding the opcode byte
 *   * 0xC0-0xFF are EXTENSION ops: the byte after the opcode is an explicit
 *     u8 length so any decoder can step over them blind
 *
 * The decoder is a *translator*: kdp_v2_decode_frame() walks a complete
 * reassembled frame payload and fills a caller-owned array of kdp_v2_cmd_t.
 * It holds no state of its own (clip/blend/transform/resource state lives in
 * the client runtime, desktop/kdp_v2_client.c) so it is portable to any
 * consumer: the desktop mirror, the headless replay tool, and later the iOS
 * port.
 *
 * Spec ambiguities resolved here (see docs/KDP_DESKTOP.md for the full list):
 *   1. GRADIENT_LINEAR is 10+3n and GRADIENT_RADIAL is 8+3n exactly as the
 *      §3.2 table states; the extra byte over the field sum is a reserved
 *      byte placed immediately after `n` (stops begin at payload offset 10
 *      for linear, 8 for radial). Confirmed by src/kdp_protocol.h and the
 *      fixture corpus; parity passes.
 *   2. END_FRAME carries CRC-16/ARC (a.k.a. CRC-16/IBM): reflected poly
 *      0xA001, init 0x0000, no final XOR — frozen by src/kdp_protocol.h
 *      and matching the desktop port (check value "123456789" = 0xBB3D).
 *   3. TRANSFORM's 36-byte payload is 9 little-endian 32-bit 16.16 fixed
 *      matrix entries. The §3.2 "(18 x i16)" wording is a byte-count
 *      shorthand for 36 bytes.
 *   4. The extension opcodes for INPUT_DESC (0xC0) and INPUT_STATE (0xC1)
 *      are pinned here for the desktop client; they are invisible to the
 *      length walk, so any future pinning by the firmware stays compatible.
 */
#ifndef DESKTOP_KDP_V2_DECODER_H
#define DESKTOP_KDP_V2_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The v2 wire version carried in every chunk header (docs/KDP_V2.md §3.1). */
#define KDP_V2_VERSION 2U

/* Panel geometry the protocol is specified against. Consumers scale to fit
 * and apply the round mask at compositor time. */
#define KDP_V2_CANVAS_WIDTH 240U
#define KDP_V2_CANVAS_HEIGHT 240U
#define KDP_V2_CANVAS_PIXELS (KDP_V2_CANVAS_WIDTH * KDP_V2_CANVAS_HEIGHT)

/* Transport framing (docs/KDP_V2.md §3.1). */
#define KDP_V2_CHUNK_HEADER_SIZE 6U
#define KDP_V2_CHUNK_FLAG_FINAL 0x01U       /* last chunk of the frame */
#define KDP_V2_CHUNK_FLAG_CHECKPOINT 0x02U  /* absolute resync frame */
#define KDP_V2_CHUNK_FLAG_RESYNC 0x04U      /* checkpoint sent as a resync answer */
#define KDP_V2_MAX_CHUNKS_PER_FRAME 255U

/* A single reassembled frame payload can be at most this large. */
#define KDP_V2_MAX_FRAME_BYTES (128U * 1024U)
/* Ops per frame beyond this drop the frame whole rather than truncating it. */
#define KDP_V2_MAX_FRAME_OPS 256U
/* Longest gradient stop list a single op can carry (3 bytes per stop). */
#define KDP_V2_MAX_STOPS 64U

/*
 * Opcodes (docs/KDP_V2.md §3.2). The comment after each is its payload
 * layout, excluding the opcode byte. "-" means no payload.
 */
typedef enum {
    /* --- core drawing, 0x00-0x3F ------------------------------------- */
    KDP_V2_OP_END_FRAME = 0x00,  /* u16 crc16 of the frame payload (excl. header) */
    KDP_V2_OP_CLEAR = 0x01,      /* u16 colour                                     */
    KDP_V2_OP_RECT = 0x02,       /* i16 x, i16 y, u16 w, u16 h, u16 colour         */
    KDP_V2_OP_RECT_ROUND = 0x03, /* i16 x, i16 y, u16 w, u16 h, u16 colour, u8 r   */
    KDP_V2_OP_CIRCLE = 0x04,     /* i16 cx, i16 cy, u16 r, u16 colour              */
    KDP_V2_OP_LINE = 0x05,       /* i16 x0,y0,x1,y1, u8 width, u16 colour          */
    KDP_V2_OP_TEXT = 0x06,       /* i16 x,y, u8 font, u8 size, u16 colour,
                                  * u8 n, u8 utf8[n]                     (variable) */
    KDP_V2_OP_BLIT = 0x07,       /* i16 x, i16 y, u16 w, u16 h, u16 res, u8 alpha  */
    KDP_V2_OP_TRIANGLE = 0x08,   /* i16 x0,y0,x1,y1,x2,y2, u16 colour               */
    KDP_V2_OP_GRADIENT_LINEAR = 0x09, /* i16 x0,y0,x1,y1, u8 n, u8 reserved,
                                       * stops (u8 pos, u16 colour) x n  (variable) */
    KDP_V2_OP_GRADIENT_RADIAL = 0x0A, /* i16 cx,cy, u16 r, u8 n, u8 reserved,
                                       * stops (u8 pos, u16 colour) x n  (variable) */

    /* --- render state, 0x40-0x7F -------------------------------------- */
    KDP_V2_OP_CLIP = 0x40,         /* i16 x, i16 y, u16 w, u16 h                     */
    KDP_V2_OP_CLIP_RESET = 0x41,   /* -                                               */
    KDP_V2_OP_BLEND_MODE = 0x42,   /* u8 mode (0=SRC, 1=SRC_OVER, 2=SRC_IN, ...)      */
    KDP_V2_OP_TRANSFORM = 0x43,    /* 3x3 16.16 fixed matrix, 9 x i32 LE (36 bytes)   */
    KDP_V2_OP_TRANSFORM_RESET = 0x44, /* -                                           */

    /* --- resource streaming, 0x80-0xBF -------------------------------- */
    KDP_V2_OP_RES_DECLARE = 0x80, /* u16 res, u8 kind, u8 lod, u16 w, u16 h,
                                   * u8 fmt, u32 byte_length                         */
    KDP_V2_OP_RES_CHUNK = 0x81,   /* u16 res, u32 offset, u16 n, u8 data[n]          */
    KDP_V2_OP_RES_COMMIT = 0x82,  /* u16 res, u32 crc32                               */
    KDP_V2_OP_RES_EVICT = 0x83,   /* u16 res                                          */
    KDP_V2_OP_FONT_FACE = 0x84,   /* u8 font, u8 flags, u16 weight, u8 fallback,
                                   * u8 n, char family[n]                  (variable) */

    /* --- extension range, 0xC0-0xFF ---------------------------------- */
    KDP_V2_OP_EXTENSION_FIRST = 0xC0
} kdp_v2_opcode_t;

/* Extension opcodes pinned for the desktop client (invisible to the length
 * walk; see ambiguity #4 above). */
#define KDP_V2_EXT_INPUT_DESC 0xC0U   /* u8 encoders, u8 buttons, u8 flags,
                                       * u16 encoder_resolution (downlink) */
#define KDP_V2_EXT_INPUT_STATE 0xC1U  /* u8 enc, i16 position, u8 pressed_mask,
                                       * u8 last_btn_seq (downlink echo) */

/* Resource kinds and formats for RES_DECLARE (unchanged from v1). */
typedef enum {
    KDP_V2_RES_KIND_IMAGE = 0U,
    KDP_V2_RES_KIND_GLYPH_ATLAS = 1U
} kdp_v2_resource_kind_t;

typedef enum {
    KDP_V2_RES_FMT_RGB565 = 0U,
    KDP_V2_RES_FMT_RGB565A = 1U, /* RGB565 followed by an 8-bit alpha plane */
    KDP_V2_RES_FMT_JPEG = 2U,
    KDP_V2_RES_FMT_PNG = 3U
} kdp_v2_resource_format_t;

/* LOD levels for progressive images (v1 values, unchanged). */
#define KDP_V2_LOD_THUMBNAIL 0U
#define KDP_V2_LOD_FULL 1U
#define KDP_V2_LOD_MAX 3U

/* Font flags / fallback sentinel (v1 values, unchanged). */
#define KDP_V2_FONT_FLAG_ITALIC 0x01U
#define KDP_V2_FONT_FLAG_MONOSPACE 0x02U
#define KDP_V2_FONT_FLAG_HAS_ATLAS 0x04U
#define KDP_V2_FONT_FALLBACK_SYSTEM 0xFFU
#define KDP_V2_TEXT_MAX_BYTES 255U

/* Blend modes for BLEND_MODE (docs/KDP_V2.md §3.2). */
#define KDP_V2_BLEND_SRC 0U
#define KDP_V2_BLEND_SRC_OVER 1U
#define KDP_V2_BLEND_SRC_IN 2U

/*
 * Uplink opcodes (client -> device, docs/KDP_V2.md §3.4). These are pinned
 * for the desktop client; the firmware's kdp_uplink.c decodes them.
 */
#define KDP_V2_UPLINK_OP_RESYNC 0x00U  /* control write, no payload */
#define KDP_V2_UPLINK_OP_ENC_STATE 0x01U /* u8 enc, i16 position (write-without-response) */
#define KDP_V2_UPLINK_OP_BTN_EVENT 0x02U /* u8 btn, u8 state, u8 seq (write request) */
/* Full uplink message lengths (opcode byte + payload). */
#define KDP_V2_UPLINK_ENC_STATE_LEN 4U
#define KDP_V2_UPLINK_BTN_EVENT_LEN 4U
#define KDP_V2_UPLINK_RESYNC_LEN 1U

/* Button event states (docs/KDP_V2.md §3.4). */
#define KDP_V2_BTN_DOWN 0U
#define KDP_V2_BTN_UP 1U
#define KDP_V2_BTN_CLICK 2U

/*
 * Transport chunk header (docs/KDP_V2.md §3.1), 6 bytes:
 *   u8 version      = 2
 *   u8 frame_seq    increments per frame, wraps; a different seq discards
 *                   any partial frame in hand (drop-stale, v1 rule)
 *   u8 chunk_index  0-based position within the frame
 *   u8 chunk_count  known up front; the encoder completes a frame before shipping
 *   u8 flags        bit0 FINAL, bit1 CHECKPOINT, bit2 RESYNC (answer)
 *   u8 reserved     = 0
 */
typedef struct {
    uint8_t version;
    uint8_t frame_seq;
    uint8_t chunk_index;
    uint8_t chunk_count;
    uint8_t flags;
    uint8_t reserved;
} kdp_v2_chunk_header_t;

/* One decoded gradient stop: position 0..255 along the axis, RGB565 colour. */
typedef struct {
    uint8_t pos;
    uint16_t colour;
} kdp_v2_stop_t;

/*
 * One decoded command. A small fixed struct covering every core op plus the
 * two desktop-pinned extensions; `data` points into the caller's frame
 * buffer and stays valid until the next decode. Unused fields are zero.
 */
typedef struct {
    uint8_t opcode;

    /* geometry (wire values; may be off-canvas) */
    int16_t x0, y0, x1, y1; /* RECT/RECT_ROUND/BLIT origin + extent corners,
                             * LINE endpoints, TRIANGLE p0,p1, GRADIENT_LINEAR axis */
    int16_t cx, cy;         /* CIRCLE / GRADIENT_RADIAL centre */
    int16_t x2, y2;         /* TRIANGLE p2 */
    uint16_t w, h;          /* RECT/RECT_ROUND/BLIT size */
    uint16_t r;             /* CIRCLE radius */
    uint8_t radius;         /* RECT_ROUND corner radius */
    uint8_t width;          /* LINE width */
    uint8_t alpha;          /* BLIT alpha */
    uint8_t font, size;     /* TEXT font id and size px */
    uint16_t colour;        /* RGB565 */

    /* resources */
    uint16_t res;           /* BLIT res, RES_DECLARE/CHUNK/COMMIT/EVICT res */
    uint8_t kind, lod, fmt; /* RES_DECLARE */
    uint32_t byte_length;   /* RES_DECLARE */
    uint32_t offset;        /* RES_CHUNK */
    uint32_t crc32;         /* RES_COMMIT */

    /* fonts */
    uint8_t flags;          /* FONT_FACE flags */
    uint16_t weight;        /* FONT_FACE weight */
    uint8_t fallback;       /* FONT_FACE fallback */

    /* state */
    uint8_t blend_mode;     /* BLEND_MODE */
    int32_t matrix[9];      /* TRANSFORM, row-major 3x3, each 16.16 fixed */

    /* END_FRAME */
    uint16_t crc16;         /* wire CRC-16 value carried by END_FRAME */

    /* extension payloads (INPUT_DESC / INPUT_STATE) */
    uint8_t input_encoders;   /* INPUT_DESC */
    uint8_t input_buttons;    /* INPUT_DESC */
    uint8_t input_flags;      /* INPUT_DESC */
    uint16_t input_resolution;/* INPUT_DESC */
    int16_t input_position;   /* INPUT_STATE */
    uint8_t input_pressed;    /* INPUT_STATE */
    uint8_t input_last_seq;   /* INPUT_STATE */

    /* variable data (TEXT utf8, RES_CHUNK data, FONT_FACE family, extension
     * payload after the length byte) */
    const uint8_t *data;
    size_t data_len;

    /* gradient stops (up to KDP_V2_MAX_STOPS; extras are skipped) */
    uint8_t stop_count;
    kdp_v2_stop_t stops[KDP_V2_MAX_STOPS];
} kdp_v2_cmd_t;

/* Outcome of decoding one complete frame payload. */
typedef enum {
    KDP_V2_DECODE_OK = 0,            /* walked cleanly, CRC-16 verified */
    KDP_V2_DECODE_NO_END_FRAME,      /* ran out of bytes before END_FRAME */
    KDP_V2_DECODE_TRAILING_BYTES,    /* bytes after END_FRAME */
    KDP_V2_DECODE_UNKNOWN_OP,        /* unknown core opcode */
    KDP_V2_DECODE_TRUNCATED_OP,      /* opcode says more payload than remains */
    KDP_V2_DECODE_TOO_COMPLEX,       /* op budget exceeded; frame dropped whole */
    KDP_V2_DECODE_CRC_MISMATCH,      /* END_FRAME crc16 != computed crc16 */
} kdp_v2_decode_status_t;

typedef struct {
    kdp_v2_decode_status_t status;
    size_t op_count;        /* commands decoded (END_FRAME included) */
    size_t frame_bytes;     /* payload bytes walked */
    uint16_t crc_wire;      /* crc16 from the wire */
    uint16_t crc_computed;  /* crc16 computed over the pre-END_FRAME bytes */
    size_t end_frame_offset; /* byte offset of the END_FRAME opcode, or frame length */
} kdp_v2_decode_result_t;

/*
 * Payload length of a v2 core opcode, given the bytes that follow it.
 *
 * `payload` points just past the opcode byte and `available` is how many
 * bytes remain. Returns false when the opcode is unknown, or when
 * `available` is too small to determine the length of a variable-length
 * opcode. Extension opcodes (>= KDP_V2_OP_EXTENSION_FIRST) report the
 * length stored in their first payload byte, plus that byte itself.
 *
 * This is the byte-exact port of the shared kdp_op_payload_length() contract
 * (src/kdp_protocol.h) against the v2 table of docs/KDP_V2.md §3.2.
 */
static inline bool kdp_v2_op_payload_length(uint8_t opcode, const uint8_t *payload,
                                            size_t available, size_t *out_length) {
    size_t length;

    if (out_length == NULL) {
        return false;
    }

    if (opcode >= (uint8_t)KDP_V2_OP_EXTENSION_FIRST) {
        if (payload == NULL || available < 1U) {
            return false;
        }
        *out_length = (size_t)payload[0] + 1U;
        return true;
    }

    switch (opcode) {
    case KDP_V2_OP_CLIP_RESET:
    case KDP_V2_OP_TRANSFORM_RESET:
        length = 0U;
        break;
    case KDP_V2_OP_BLEND_MODE:
        length = 1U;
        break;
    case KDP_V2_OP_END_FRAME: /* u16 crc16 */
    case KDP_V2_OP_CLEAR:
    case KDP_V2_OP_RES_EVICT:
        length = 2U;
        break;
    case KDP_V2_OP_CIRCLE:
    case KDP_V2_OP_CLIP:
        length = 8U;
        break;
    case KDP_V2_OP_RECT:
        length = 10U;
        break;
    case KDP_V2_OP_RECT_ROUND:
    case KDP_V2_OP_LINE:
    case KDP_V2_OP_BLIT:
        length = 11U;
        break;
    case KDP_V2_OP_TRIANGLE:
        length = 14U;
        break;
    case KDP_V2_OP_TRANSFORM:
        length = 36U;
        break;
    case KDP_V2_OP_RES_COMMIT:
        length = 6U;
        break;
    case KDP_V2_OP_RES_DECLARE:
        length = 13U;
        break;
    case KDP_V2_OP_GRADIENT_RADIAL:
        /* i16 cx, i16 cy, u16 r, u8 n -> n at payload offset 6. */
        if (payload == NULL || available < 7U) {
            return false;
        }
        length = 8U + 3U * (size_t)payload[6];
        break;
    case KDP_V2_OP_GRADIENT_LINEAR:
        /* i16 x0, i16 y0, i16 x1, i16 y1, u8 n -> n at payload offset 8. */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 10U + 3U * (size_t)payload[8];
        break;
    case KDP_V2_OP_TEXT:
        /* i16 x, i16 y, u8 font, u8 size, u16 colour, u8 n -> n at [8]. */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 9U + (size_t)payload[8];
        break;
    case KDP_V2_OP_RES_CHUNK:
        /* u16 res, u32 offset, u16 n -> n at payload offset 6..7. */
        if (payload == NULL || available < 8U) {
            return false;
        }
        length = 8U + ((size_t)payload[6] | ((size_t)payload[7] << 8));
        break;
    case KDP_V2_OP_FONT_FACE:
        /* u8 font, u8 flags, u16 weight, u8 fallback, u8 n -> n at [5]. */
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

/* Unpack the 6-byte chunk header of a transport chunk. Returns false when
 * `chunk` is NULL, `length` < KDP_V2_CHUNK_HEADER_SIZE, or the header fields
 * are structurally invalid (version != 2, chunk_count == 0, index >= count). */
bool kdp_v2_parse_chunk_header(const uint8_t *chunk, size_t length, kdp_v2_chunk_header_t *out);

/*
 * CRC-16/ARC (a.k.a. CRC-16/IBM) over `data` — the END_FRAME integrity check
 * of docs/KDP_V2.md §3.2, frozen by src/kdp_protocol.h (reflected poly
 * 0xA001, init 0x0000, no final XOR; check value for "123456789" is 0xBB3D).
 */
uint16_t kdp_v2_crc16(const uint8_t *data, size_t length);

/*
 * Decode a complete reassembled frame payload into `commands` (capacity
 * `commands_capacity`). On success the CRC-16 carried by END_FRAME has been
 * verified (result.status == KDP_V2_DECODE_OK). END_FRAME must be the last
 * op; a frame without it, with trailing bytes, with an unknown core opcode,
 * or with a truncated payload is dropped whole. `commands` may be NULL to
 * dry-run (only the walk is performed).
 */
kdp_v2_decode_result_t kdp_v2_decode_frame(const uint8_t *frame, size_t length,
                                           kdp_v2_cmd_t *commands, size_t commands_capacity);

/* Canonical op name for diagnostics, e.g. "RECT_ROUND", "EXT_0xC1". */
const char *kdp_v2_op_name(uint8_t opcode);

#ifdef __cplusplus
}
#endif

#endif /* DESKTOP_KDP_V2_DECODER_H */
