/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP - KIN Display Protocol, wire definitions.
 *
 * A display list, not a framebuffer. The device serialises the drawing
 * primitives a sketch already issues (a circle is ~9 bytes) instead of shipping
 * a 115 KB RGB565 frame, which is what makes a wireless mirror feel immediate.
 *
 * This header is the single source of truth shared by the firmware encoder and
 * every client decoder. It is freestanding C11 with no dependencies beyond
 * <stdint.h>/<stdbool.h> so it can be compiled, or transliterated, anywhere.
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
 *
 * Forward compatibility
 * ---------------------
 * A decoder must be able to skip an opcode it does not understand, or a single
 * new primitive would make the whole stream undecodable for older clients.
 *
 *   * Opcodes 0x00-0xBF are CORE. Their payload lengths are fixed by
 *     kdp_op_payload_length() and this table is FROZEN. Never add to it, never
 *     change a length, never reuse a retired opcode.
 *   * Opcodes 0xC0-0xFF are EXTENSION. They carry an explicit u8 payload length
 *     immediately after the opcode, so any decoder can skip them without
 *     knowing what they mean.
 *
 * All future additions go in the extension range. That rule is what keeps a v1
 * client working against a v5 device.
 *
 * KDP v2 (the authoritative op table lives in the kin-engines repository,
 * `gyrfalcon/ops/ops.json`) changes the FRAMING only, and this is what makes a
 * frame self-describing instead of relying on both ends agreeing out of band:
 *
 *   frame := header(6) op* END_FRAME(u16 crc16)
 *   header := u8 version, u8 frame_seq, u8 chunk_index, u8 chunk_count,
 *             u8 flags, u8 reserved
 *
 * Until v2 the version was not on the wire at all; it was a compile-time
 * constant both ends had to agree on. Now byte 0 says which wire this is, and
 * the CRC at the end of the frame says whether the payload survived the link.
 * Every multi-byte field is little-endian and is written byte-wise, never by
 * casting a struct at a buffer.
 *
 * The frame header's chunk_index/chunk_count describe the CODEC's view of a
 * sliced frame; the template does not slice at that level, so the encoder
 * always writes 0 of 1. Link-level slicing is the transport's own 4-byte
 * per-chunk header (KDP_CHUNK_HEADER_SIZE), which is authoritative for
 * reassembly. Two layers, two chunkings, no ambiguity about which governs what.
 *
 * Cross-repo conformance: `tests/vectors/kdp_v2_core.hex` is a byte-for-byte
 * copy of the kin-engines vector of the same name, and the encoder test
 * reproduces it exactly. If this file and that one disagree, one of them is
 * wrong and the test says so.
 */
#ifndef AP510_KDP_PROTOCOL_H
#define AP510_KDP_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bumped only for a breaking change. Additive changes use extension opcodes.
 *
 * v2: every frame now carries the 6-byte header below and an END_FRAME CRC. A
 * v1 decoder cannot read a v2 frame (it would treat the version byte as an
 * opcode), which is exactly why the version is now on the wire. */
#define KDP_VERSION 2U

/* Frame header, at the start of every display list:
 *
 *   version      KDP_VERSION.
 *   frame_seq    the codec's frame counter (wraps at 256). Informational: the
 *                transport's per-chunk seq is authoritative for reassembly.
 *   chunk_index  0-based slice of the codec-level frame; always 0 here.
 *   chunk_count  total slices at the codec level; always 1 here.
 *   flags        reserved, 0 in v2.
 *   reserved     reserved, 0 in v2.
 */
#define KDP_FRAME_HEADER_SIZE 6U
#define KDP_FRAME_HDR_VERSION 0U
#define KDP_FRAME_HDR_FRAME_SEQ 1U
#define KDP_FRAME_HDR_CHUNK_INDEX 2U
#define KDP_FRAME_HDR_CHUNK_COUNT 3U
#define KDP_FRAME_HDR_FLAGS 4U
#define KDP_FRAME_HDR_RESERVED 5U

/* Panel geometry the protocol is specified against. Clients scale to fit. */
#define KDP_CANVAS_WIDTH 240U
#define KDP_CANVAS_HEIGHT 240U

/*
 * Opcodes.
 *
 * The comment after each is its payload layout. "-" means no payload.
 * Three opcodes are variable length; in every case the length is derivable from
 * a byte at a fixed offset, so a decoder never has to guess. See
 * kdp_op_payload_length().
 */
typedef enum {
    /* --- core drawing, 0x00-0x3F ------------------------------------- */
    KDP_OP_END_FRAME = 0x00,  /* u16 crc16 over the payload before this op   */
    KDP_OP_CLEAR = 0x01,      /* u16 colour                                     */
    KDP_OP_RECT = 0x02,       /* i16 x, i16 y, u16 w, u16 h, u16 colour         */
    KDP_OP_RECT_ROUND = 0x03, /* i16 x, i16 y, u16 w, u16 h, u16 colour, u8 r   */
    KDP_OP_CIRCLE = 0x04,     /* i16 cx, i16 cy, u16 r, u16 colour              */
    KDP_OP_LINE = 0x05,       /* i16 x0,y0,x1,y1, u8 width, u16 colour          */
    KDP_OP_TEXT = 0x06,       /* i16 x,y, u8 font, u8 size, u16 colour,
                               * u8 len, u8 utf8[len]              (variable)   */
    KDP_OP_BLIT = 0x07,       /* i16 x, i16 y, u16 w, u16 h, u16 res, u8 alpha  */

    /* --- render state, 0x40-0x7F -------------------------------------- */
    KDP_OP_CLIP = 0x40,       /* i16 x, i16 y, u16 w, u16 h                     */
    KDP_OP_CLIP_RESET = 0x41, /* -                                              */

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
    KDP_OP_EXTENSION_FIRST = 0xC0
} kdp_opcode_t;

/* Resource kinds for KDP_OP_RES_DECLARE. */
typedef enum {
    KDP_RES_KIND_IMAGE = 0U,
    KDP_RES_KIND_GLYPH_ATLAS = 1U
} kdp_resource_kind_t;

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
 * Transport framing.
 *
 * A frame is chunked across BLE notifications. The header is deliberately tiny
 * (four bytes, ~1.6% of a 247-byte ATT MTU) and carries everything a client
 * needs to reassemble without any handshake:
 *
 *   frame_seq    increments per frame and wraps. A client that sees a chunk
 *                whose seq differs from the frame it is assembling discards the
 *                partial frame immediately - that is how a dropped chunk costs
 *                one frame rather than desynchronising the stream.
 *   chunk_index  0-based position within the frame.
 *   chunk_count  total chunks, known up front because the encoder completes a
 *                frame before the transport sends any of it.
 *   flags        see KDP_CHUNK_FLAG_*.
 */
#define KDP_CHUNK_HEADER_SIZE 4U
#define KDP_CHUNK_FLAG_FINAL 0x01U

typedef struct {
    uint8_t frame_seq;
    uint8_t chunk_index;
    uint8_t chunk_count;
    uint8_t flags;
} kdp_chunk_header_t;

/* chunk_count is a u8, so this bounds a single frame. */
#define KDP_MAX_CHUNKS_PER_FRAME 255U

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
    case KDP_OP_END_FRAME:
        /* v2: the CRC covers every payload byte from the end of the 6-byte
         * header up to (not including) this opcode. */
        length = 2U;
        break;
    case KDP_OP_CLIP_RESET:
        length = 0U;
        break;
    case KDP_OP_CLEAR:
    case KDP_OP_RES_EVICT:
        length = 2U;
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

/*
 * CRC-16/CCITT-FALSE over a frame payload: poly 0x1021, init 0xFFFF, no input
 * or output reflection, no final xor. This is the CRC that END_FRAME carries in
 * KDP v2, and it is defined by the wire's authoritative table
 * (gyrfalcon/ops/ops.json, `wire.encoding.crc16` in kin-engines) rather than by
 * this header — the known-answer vector is CRC("123456789") == 0x29B1.
 *
 * Exposed here, not as a static inline, because both the encoder that writes it
 * and every future decoder must use one implementation: two CRC routines that
 * disagree by one initialisation constant produce a wire that fails only on
 * hardware.
 */
uint16_t kdp_crc16(const uint8_t *bytes, size_t count);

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
