/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP v2 - KIN Display Protocol, wire definitions.
 *
 * A display list, not a framebuffer. The device serialises the drawing
 * primitives a sketch already issues (a circle is ~9 bytes) instead of shipping
 * a 115 KB RGB565 frame, which is what makes a wireless mirror feel immediate.
 *
 * v2 is the wire half of Gyrfalcon (docs/GYRFALCON.md): a stateful-but-
 * recoverable GPU instruction stream. It replaces v1 in one lockstep release
 * (docs/KDP_V2.md); the v1 length table is gone from this file.
 *
 * This header is the single source of truth shared by the firmware encoder and
 * every client decoder. It is freestanding C11 with no dependencies beyond
 * <stdint.h>/<stddef.h> so it can be compiled, or transliterated, anywhere.
 *
 * Wire conventions
 * ----------------
 *   * Little-endian throughout, matching both Cortex-M and every client we care
 *     about. No alignment is assumed: all multi-byte fields are written
 *     byte-wise, so the format is safe on strict-alignment targets.
 *   * Colours are RGB565, the display's native format. Converting once on the
 *     device is cheaper than converting every pixel on the client.
 *   * Coordinates are signed 16-bit. The panel is 240x240, so this is
 *     deliberately generous: primitives may be positioned partly offscreen and
 *     the client clips, exactly as the on-device GPU does.
 *   * Draw ops carry their colour inline (self-contained = loss-tolerant): a
 *     dropped op loses only that draw, never the stream state. State ops
 *     (clip, blend, transform) amortise across many draws and are cheap to
 *     re-sync.
 *
 * Forward compatibility
 * ---------------------
 * A decoder must be able to skip an opcode it does not understand, or a single
 * new primitive would make the whole stream undecodable for older clients.
 *
 *   * Opcodes 0x00-0xBF are CORE. Their payload lengths are fixed by
 *     kdp_op_payload_length() and this table is FROZEN for v2. Never add to it,
 *     never change a length, never reuse a retired opcode.
 *   * Opcodes 0xC0-0xFF are EXTENSION. They carry an explicit u8 payload length
 *     immediately after the opcode, so any decoder can skip them without
 *     knowing what they mean.
 *
 * All future additions go in the extension range.
 */
#ifndef AP510_KDP_PROTOCOL_H
#define AP510_KDP_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bumped only for a breaking change. Additive changes use extension opcodes. */
#define KDP_VERSION 2U

/* Panel geometry the protocol is specified against. Clients scale to fit. */
#define KDP_CANVAS_WIDTH 240U
#define KDP_CANVAS_HEIGHT 240U

/*
 * Checkpoint/recovery constants (KDP_V2.md §3.1/§3.6). Both sides of the link
 * need these: the device schedules CHECKPOINT frames on this cadence, and a
 * client keeps the last KDP_CHECKPOINT_DEPTH complete frames so it can apply a
 * checkpoint replay without a state dump.
 */
/* A checkpoint replays the last KDP_CHECKPOINT_DEPTH completed frames' ops. */
#define KDP_CHECKPOINT_DEPTH 8U
/*
 * Device emits a CHECKPOINT every KDP_CHECKPOINT_INTERVAL frames, and one
 * immediately on connect.
 *
 * This is a scheduling policy, not a wire constant — unlike
 * KDP_CHECKPOINT_DEPTH it is not pinned by tests/fixtures/kdp_v2 — and it
 * trades recovery latency against how often the live stream stalls. A
 * checkpoint is ~39 chunks where a live frame is one, and a live frame may
 * never supersede an in-flight checkpoint (kdp_stream.c), so every checkpoint
 * is a window in which the mirror shows nothing new. At 30 frames the device
 * spent roughly a third of its time inside that window.
 *
 * 90 frames (~3 s at 30 fps) makes the periodic checkpoint the backstop it was
 * meant to be rather than the dominant traffic. Recovery does NOT get slower
 * in the cases that matter, because none of them wait for the periodic
 * checkpoint: a connect forces one immediately (kdp_stream_set_mtu), and any
 * gap, CRC failure, incomplete frame or stale run makes the client send
 * RESYNC_REQUEST, which schedules one on the next frame. The interval only
 * bounds how long an undetected divergence could persist.
 */
#define KDP_CHECKPOINT_INTERVAL 90U

/*
 * Opcodes.
 *
 * The comment after each is its payload layout. "-" means no payload.
 * The variable-length ops all carry a length byte at a fixed offset, so a
 * decoder never has to guess. See kdp_op_payload_length().
 */
typedef enum {
    /* --- core drawing, 0x00-0x3F ------------------------------------- */
    KDP_OP_END_FRAME = 0x00,       /* u16 crc16 of the frame payload (excl. header)    */
    KDP_OP_CLEAR = 0x01,           /* u16 colour                                        */
    KDP_OP_RECT = 0x02,            /* i16 x, i16 y, u16 w, u16 h, u16 colour            */
    KDP_OP_RECT_ROUND = 0x03,      /* i16 x, i16 y, u16 w, u16 h, u16 colour, u8 r      */
    KDP_OP_CIRCLE = 0x04,          /* i16 cx, i16 cy, u16 r, u16 colour                 */
    KDP_OP_LINE = 0x05,            /* i16 x0,y0,x1,y1, u8 width, u16 colour             */
    KDP_OP_TEXT = 0x06,            /* i16 x,y, u8 font, u8 size, u16 colour,
                                    * u8 len, u8 utf8[len]                 (variable)  */
    KDP_OP_BLIT = 0x07,            /* i16 x, i16 y, u16 w, u16 h, u16 res, u8 alpha     */
    KDP_OP_TRIANGLE = 0x08,        /* i16 x0,y0,x1,y1,x2,y2, u16 colour                 */
    KDP_OP_GRADIENT_LINEAR = 0x09, /* i16 x0,y0,x1,y1, u8 n, u8 reserved,
                                    * stops (u8 pos, u16 colour) x n (variable)  */
    KDP_OP_GRADIENT_RADIAL = 0x0A, /* i16 cx, i16 cy, u16 r, u8 n, u8 reserved,
                                    * stops (u8 pos, u16 colour) x n (variable)  */

    /* --- render state, 0x40-0x7F -------------------------------------- */
    KDP_OP_CLIP = 0x40,            /* i16 x, i16 y, u16 w, u16 h                    */
    KDP_OP_CLIP_RESET = 0x41,      /* -                                             */
    KDP_OP_BLEND_MODE = 0x42,      /* u8 mode (0 = SRC, 1 = SRC_OVER, 2 = SRC_IN)   */
    KDP_OP_TRANSFORM = 0x43,       /* 3x3 16.16 fixed matrix:
                                    * 9 x s32 little-endian, row-major (36 bytes)   */
    KDP_OP_TRANSFORM_RESET = 0x44, /* -                                          */

    /* --- resource streaming, 0x80-0xBF -------------------------------- */
    KDP_OP_RES_DECLARE = 0x80, /* u16 res, u8 kind, u8 lod, u16 w, u16 h,
                                * u8 fmt, u32 byte_length                       */
    KDP_OP_RES_CHUNK = 0x81,   /* u16 res, u32 offset, u16 len,
                                * u8 data[len]                     (variable)   */
    KDP_OP_RES_COMMIT = 0x82,  /* u16 res, u32 crc32                            */
    KDP_OP_RES_EVICT = 0x83,   /* u16 res                                       */
    KDP_OP_FONT_FACE = 0x84,   /* u8 font, u8 flags, u16 weight, u8 fallback,
                                * u8 len, char family[len]         (variable)   */

    /* --- extension, 0xC0-0xFF ----------------------------------------- */
    KDP_OP_EXTENSION_FIRST = 0xC0,

    /*
     * Input-channel extension ops (KDP_V2.md §3.4/§3.5), pinned to match the
     * desktop client (desktop/kdp_v2_decoder.h). Both are extension-range ops,
     * so the length walk skips them blind via their u8 length byte; the
     * payload layouts below are for the Wave B input pipeline, which emits
     * them with kdp_encode_extension.
     */
    KDP_OP_INPUT_DESC = 0xC0, /* u8 encoders, u8 buttons, u8 flags,
                               * u16 encoder_resolution (downlink, on connect) */
    KDP_OP_INPUT_STATE = 0xC1 /* u8 enc, i16 position, u8 pressed_mask,
                               * u8 last_btn_seq (downlink echo) */
} kdp_opcode_t;

/* Resource kinds for KDP_OP_RES_DECLARE. */
typedef enum { KDP_RES_KIND_IMAGE = 0U, KDP_RES_KIND_GLYPH_ATLAS = 1U } kdp_resource_kind_t;

/* Resource pixel/payload formats for KDP_OP_RES_DECLARE. */
typedef enum {
    KDP_RES_FMT_RGB565 = 0U,
    KDP_RES_FMT_RGB565A = 1U, /* RGB565 followed by an 8-bit alpha plane */
    KDP_RES_FMT_JPEG = 2U,
    KDP_RES_FMT_PNG = 3U
} kdp_resource_format_t;

/*
 * Level of detail for progressive images.
 *
 * LOD 0 is a thumbnail small enough to arrive in a single frame's budget, so
 * something correct is on screen almost immediately; higher LODs stream in the
 * background and replace it. A client renders the highest committed LOD it has
 * and must never show a partially received one.
 */
#define KDP_LOD_THUMBNAIL 0U
#define KDP_LOD_FULL 1U
#define KDP_LOD_MAX 3U

/* Font flags for KDP_OP_FONT_FACE. */
#define KDP_FONT_FLAG_ITALIC 0x01U
#define KDP_FONT_FLAG_MONOSPACE 0x02U
/* The device is streaming a glyph atlas for this face; prefer it once committed. */
#define KDP_FONT_FLAG_HAS_ATLAS 0x04U

/* Terminates a font fallback chain: resolve against the client's system face. */
#define KDP_FONT_FALLBACK_SYSTEM 0xFFU

/* Longest UTF-8 byte string a single KDP_OP_TEXT can carry. */
#define KDP_TEXT_MAX_BYTES 255U

/*
 * Gradient stop for KDP_OP_GRADIENT_LINEAR / KDP_OP_GRADIENT_RADIAL.
 *
 * The wire layout of a stop is exactly three bytes: (u8 pos, u16 colour LE).
 * This struct is a C convenience for callers; the encoder reads the fields
 * individually, never the struct bytes, so the padding this type may carry on
 * a given ABI is irrelevant to the wire format.
 */
typedef struct {
    uint8_t pos;     /* stop position, 0..255 (fraction of the gradient) */
    uint16_t colour; /* RGB565 */
} kdp_gradient_stop_t;

/*
 * Transport framing.
 *
 * A frame is chunked across BLE notifications. The header is six bytes
 * (~2.4% of a 247-byte ATT MTU):
 *
 *   version     = KDP_VERSION. A client that sees any other version drops the
 *                 connection/chunk; v2 replaces v1 in one lockstep release.
 *   frame_seq   increments per frame and wraps. A client that sees a chunk
 *                whose seq differs from the frame it is assembling discards the
 *                partial frame immediately - that is how a dropped chunk costs
 *                one frame rather than desynchronising the stream.
 *   chunk_index 0-based position within the frame.
 *   chunk_count total chunks, known up front because the encoder completes a
 *                frame before the transport sends any of it.
 *   flags       see KDP_CHUNK_FLAG_*.
 *   reserved    = 0.
 */
#define KDP_CHUNK_HEADER_SIZE 6U
#define KDP_CHUNK_FLAG_FINAL 0x01U
#define KDP_CHUNK_FLAG_CHECKPOINT 0x02U
#define KDP_CHUNK_FLAG_RESYNC 0x04U

typedef struct {
    uint8_t version;
    uint8_t frame_seq;
    uint8_t chunk_index;
    uint8_t chunk_count;
    uint8_t flags;
    uint8_t reserved;
} kdp_chunk_header_t;

/* chunk_count is a u8, so this bounds a single frame. */
#define KDP_MAX_CHUNKS_PER_FRAME 255U

/*
 * CRC-16 used by KDP_OP_END_FRAME (KDP_V2.md §3.2).
 *
 * Frozen for v2: CRC-16/ARC (a.k.a. CRC-16/IBM) - reflected polynomial 0xA001
 * (normal 0x8005), init 0x0000, no final XOR. Check value for the ASCII string
 * "123456789" is 0xBB3D; the device encoder and every client port must compute
 * exactly this (pinned against tests/fixtures/kdp_v2 and
 * desktop/kdp_v2_decoder.h). `data` must be non-NULL when `length` != 0; a
 * zero-length input yields the init value, which is the mathematically correct
 * CRC of an empty payload.
 */
static inline uint16_t kdp_crc16(const uint8_t *data, size_t length) {
    uint16_t crc = 0x0000U;

    if (data == NULL) {
        return crc;
    }
    while (length-- != 0U) {
        unsigned int bit;

        crc ^= *data++;
        for (bit = 0U; bit < 8U; ++bit) {
            crc = (uint16_t)((crc & 1U) ? ((crc >> 1U) ^ 0xA001U) : (crc >> 1U));
        }
    }
    return crc;
}

/*
 * Payload length of a core opcode, given the bytes that follow it.
 *
 * `payload` points just past the opcode byte and `available` is how many bytes
 * remain. Returns false when the opcode is unknown, or when `available` is too
 * small to determine the length of a variable-length opcode.
 *
 * Extension opcodes (>= KDP_OP_EXTENSION_FIRST) report the length stored in
 * their first payload byte, plus that byte itself.
 */
static inline bool kdp_op_payload_length(uint8_t opcode, const uint8_t *payload, size_t available,
                                         size_t *out_length) {
    size_t length;
    size_t stops;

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

    switch (opcode) {
    case KDP_OP_CLIP_RESET:
    case KDP_OP_TRANSFORM_RESET:
        length = 0U;
        break;
    /* END_FRAME carries a u16 crc16 of the frame payload. */
    case KDP_OP_END_FRAME:
    case KDP_OP_CLEAR:
    case KDP_OP_RES_EVICT:
        length = 2U;
        break;
    case KDP_OP_BLEND_MODE:
        length = 1U;
        break;
    /* CIRCLE is cx,cy,r,colour; CLIP is x,y,w,h and carries no colour. */
    case KDP_OP_CIRCLE:
    case KDP_OP_CLIP:
        length = 8U;
        break;
    case KDP_OP_RECT:
        length = 10U;
        break;
    /* Distinct primitives whose payloads happen to be the same width. */
    case KDP_OP_RECT_ROUND:
    case KDP_OP_LINE:
    case KDP_OP_BLIT:
        length = 11U;
        break;
    case KDP_OP_TRIANGLE:
        length = 14U;
        break;
    case KDP_OP_TRANSFORM:
        /* 3x3 16.16 matrix: 9 x s32 = 36 bytes. */
        length = 36U;
        break;
    case KDP_OP_RES_COMMIT:
        length = 6U;
        break;
    case KDP_OP_RES_DECLARE:
        length = 13U;
        break;
    case KDP_OP_TEXT:
        /* i16 x, i16 y, u8 font, u8 size, u16 colour, u8 len -> len at [8]. */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 9U + (size_t)payload[8];
        break;
    case KDP_OP_GRADIENT_LINEAR:
        /* i16 x0,y0,x1,y1 (8) + u8 n (1) + u8 reserved (1) + stops (3n):
         * n at payload offset 8, stops begin at payload offset 10. The
         * reserved byte is zero on the wire; it reconciles the field list with
         * the frozen 10+3n length (docs/KDP_V2.md §3.2, resolved in
         * tests/fixtures/kdp_v2 and desktop/kdp_v2_decoder.h). */
        if (payload == NULL || available < 9U) {
            return false;
        }
        stops = (size_t)payload[8];
        length = 10U + 3U * stops;
        break;
    case KDP_OP_GRADIENT_RADIAL:
        /* i16 cx,cy (4) + u16 r (2) + u8 n (1) + u8 reserved (1) + stops (3n):
         * n at payload offset 6, stops begin at payload offset 8. */
        if (payload == NULL || available < 7U) {
            return false;
        }
        stops = (size_t)payload[6];
        length = 8U + 3U * stops;
        break;
    case KDP_OP_RES_CHUNK:
        /* u16 res, u32 offset, u16 len -> length at [6..7]. */
        if (payload == NULL || available < 8U) {
            return false;
        }
        length = 8U + ((size_t)payload[6] | ((size_t)payload[7] << 8));
        break;
    case KDP_OP_FONT_FACE:
        /* u8 font, u8 flags, u16 weight, u8 fallback, u8 len -> len at [5]. */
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

/* Pack an 8-8-8 colour into the RGB565 the wire and panel both use. */
static inline uint16_t kdp_rgb565(uint8_t red, uint8_t green, uint8_t blue) {
    return (uint16_t)(((uint16_t)(red & 0xF8U) << 8) | ((uint16_t)(green & 0xFCU) << 3) |
                      (uint16_t)(blue >> 3));
}

/*
 * Pack a 0xRRGGBBAA value into RGB565, alpha discarded.
 *
 * Note the byte order: this is NemaGFX's convention, which is what
 * display_service and every sketch in this repo already pass around. It is
 * deliberately NOT 0xAARRGGBB - having two colour conventions in one codebase
 * is how a mirror ends up with its red and blue swapped relative to the panel.
 */
static inline uint16_t kdp_rgb565_from_rgba8888(uint32_t rgba) {
    return kdp_rgb565((uint8_t)((rgba >> 24) & 0xFFU), (uint8_t)((rgba >> 16) & 0xFFU),
                      (uint8_t)((rgba >> 8) & 0xFFU));
}

#endif
