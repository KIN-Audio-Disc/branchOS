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

/* >>> GENERATED from tools/kdp_table.py — do not edit by hand. */
/*
 * GENERATED from tools/kdp_table.py — do not edit by hand.
 *
 * The v2 opcode enum (kdp_opcode_t) and the payload-length walk
 * (kdp_op_payload_length()) are generated from tools/kdp_table.py.
 * Regenerate with:
 *
 *     python3 tools/gen_kdp_tables.py
 */
#include "kdp_protocol_table.inc"
/* <<< END GENERATED (tools/kdp_table.py) */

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
