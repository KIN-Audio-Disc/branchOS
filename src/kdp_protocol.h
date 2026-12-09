/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP - KIN Display Protocol, wire definitions.
 *
 * A display list, not a framebuffer. The device serialises the drawing
 * primitives a sketch already issues (a circle is ~9 bytes) instead of shipping
 * a 115 KB RGB565 frame, which is what makes a wireless mirror feel immediate.
 *
 * This header is the single source of truth shared by the firmware encoder and
 * every client decoder. It is freestanding C11: its only dependencies are
 * standard headers and the sibling, include-free canvas geometry header that
 * holds the panel constants. It compiles, or transliterates, anywhere.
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
 *   * Opcodes 0xC0-0xFF are EXTENSION. The flag-clear dialect uses the
 *     generated table like core ops; only flags bit 0 puts a u8 length byte
 *     after the opcode, so a flagged decoder can skip unknown extensions.
 *
 * All future additions go in the extension range. That rule is what keeps a v1
 * client working against a v5 device.
 *
 * KDP (authority: kin-engines `kdp/ops/ops.json`, mirrored byte-for-byte
 * into `gyrfalcon/ops/ops.json`) changes the FRAMING only, and this is what makes a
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
 * always writes 0 of 1, and the transport rewrites those fields per chunk as it
 * slices. The six-byte header is therefore written once on the wire: the encoder
 * owns it, the transport fills in the real chunking.
 *
 * Cross-repo conformance: `tests/vectors/kdp_v8_core.hex` and
 * `tests/vectors/kdp_v8_scene.hex` are byte-for-byte copies of the kin-engines
 * vectors of the same names (tools/check_generated.py proves the copies against
 * the pin), and the encoder test reproduces both exactly. If this file and
 * those disagree, one of them is wrong and the test says so.
 */
#ifndef AP510_KDP_PROTOCOL_H
#define AP510_KDP_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kin_canvas_geometry.h"

/* Bumped only for a breaking change. Additive changes use extension opcodes.
 *
 * v2: every frame now carries the 6-byte header below and an END_FRAME CRC. A
 * v1 decoder cannot read a KDP frame (it would treat the version byte as an
 * opcode), which is exactly why the version is now on the wire.
 *
 * The value is NOT typed here any more: it is the pinned wire version, projected
 * by tools/check_generated.py from ops.json into KDP_WIRE_VERSION in
 * src/kdp_protocol_table.inc. A hand-typed 2U sat here while the vendored pin
 * said 4, which made the version byte the one wire fact this template got from
 * its own memory rather than from the authority - and it is why the pinned
 * conformance vector could not be reproduced byte for byte.
 */
#define KDP_VERSION KDP_WIRE_VERSION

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
#define KDP_CANVAS_WIDTH KIN_CANVAS_GEOMETRY_WIDTH
#define KDP_CANVAS_HEIGHT KIN_CANVAS_GEOMETRY_HEIGHT

/*
 * Checkpoint/recovery constants (KDP.md §3.1/§3.6). Both sides of the link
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
 * This is a scheduling policy, not a wire constant - unlike
 * KDP_CHECKPOINT_DEPTH it is not pinned by tests/fixtures/kdp_v4 - and it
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
 * The frozen KDP opcode table and its payload-length walk are GENERATED from
 * the op table, which is not this repository's: it lives in `kin-engines`
 * (`gyrfalcon/ops/ops.json`, docs/KDP.md §3.2), vendored at a pinned commit
 * under third_party/. The generated text is src/kdp_protocol_table.inc, kept
 * beside this header so the firmware, the desktop decoder and the tests all read
 * one table: all 40 pinned wire ops, including the ones this template's
 * rasteriser does not draw yet (CD_DISC 0x0B, the pen state ops 0x45-0x53, the
 * gradients, BLEND_MODE, TRANSFORM), because a decoder must be able to step over
 * every op the pin defines. tools/check_generated.py re-derives that file from
 * the pin and fails by name if the committed copy drifts; `no payload` in its
 * comments means the op has no payload, and the variable-length core ops derive
 * their length from a byte at a fixed offset, so a decoder never has to guess.
 * See kdp_op_payload_length().
 */
/* >>> GENERATED from the kin-engines op table - do not edit by hand. */
/*
 * The opcode enum (kdp_opcode_t) and the payload-length walk
 * (kdp_op_payload_length()) come from the pinned kin-engines op
 * table, and that file is GENERATED from tools/check_generated.py -
 * not from this one. Regenerate it with:
 *
 *     python3 tools/check_generated.py --write
 *
 * This include site is emitted by tools/gen_kdp_tables.py:
 */
#include "kdp_protocol_table.inc"
/* <<< END GENERATED */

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

/* Font flags for KDP_OP_FONT_FACE. Bits 0-2 are the pin's face attributes. */
#define KDP_FONT_FLAG_ITALIC 0x01U
#define KDP_FONT_FLAG_MONOSPACE 0x02U
/* The device is streaming a glyph atlas for this face; prefer it once committed. */
#define KDP_FONT_FLAG_HAS_ATLAS 0x04U

/*
 * Recovery signal, carried in the pin's KDP_OP_FONT_FACE `flags` field (not in
 * the chunk header). A checkpoint frame starts with one FONT_FACE op whose
 * font id is KDP_SYNC_FONT_ID, empty family, and these flag bits; it is the
 * first op in the payload, before END_FRAME and inside the CRC. The client
 * consumes the op and does not register it as a real font. Bits 0-2 keep their
 * pin meanings, so this re-means no pinned bit. There is no new opcode: the
 * generated table still projects only the pin's rows. FONT_FACE is 0x84, i.e.
 * CORE, and the pin's `op_layout` says a core opcode is fixed-walk in BOTH
 * dialects, so the same seven bytes parse identically with flags bit 0 clear
 * or set (third_party/kin-engines/kdp/ops/ops.json).
 */
#define KDP_FONT_FLAG_CHECKPOINT 0x08U
#define KDP_FONT_FLAG_RESYNC 0x10U
#define KDP_FONT_FLAG_SYNC_MASK (KDP_FONT_FLAG_CHECKPOINT | KDP_FONT_FLAG_RESYNC)
/* Reserved font id: no real face may claim this slot. */
#define KDP_SYNC_FONT_ID 0xFFU

/* Terminates a font fallback chain: resolve against the client's system face. */
#define KDP_FONT_FALLBACK_SYSTEM 0xFFU

/*
 * Longest UTF-8 byte string a single KDP_OP_TEXT can carry.
 *
 * Derived, not typed: the flagged walk's length byte is a u8, so the whole
 * payload - the 16-byte fixed row plus the blob - is capped by
 * KDP_WIRE_EXT_PAYLOAD_MAX. Both macros come from the generated table include
 * above, which is why this one sits after it.
 */
#define KDP_TEXT_MAX_BYTES (KDP_WIRE_EXT_PAYLOAD_MAX - KDP_OP_TEXT_PAYLOAD)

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
 * Transport framing (KDP.md §3.1): ONE six-byte header per chunk, ~2.4% of a
 * 247-byte ATT MTU, carrying everything a client needs to reassemble without a
 * handshake:
 *
 *   version      KDP_VERSION. A client that sees any other version drops it.
 *   frame_seq    increments per frame and wraps. A client that sees a chunk
 *                whose seq differs from the frame it is assembling discards the
 *                partial frame immediately - that is how a dropped chunk costs
 *                one frame rather than desynchronising the stream.
 *   chunk_index  0-based position within the frame.
 *   chunk_count  total chunks, known up front because the encoder completes a
 *                frame before the transport sends any of it.
 *   flags        the frame's DIALECT byte. Bit 0 is KDP_FLAG_EXTENSIONS (the
 *                pin's own), and it selects the opcode walk and the CRC start
 *                (KDP_CRC_OFFSET). Nothing else is legal here; the pin's frame
 *                reader refuses any other bit (KDP_FRAME_BAD_FLAGS). There is
 *                no FINAL bit: completeness is chunk_index + 1 == chunk_count.
 *                CHECKPOINT/RESYNC ride the FONT_FACE op defined above, inside
 *                the frame payload and its CRC.
 *   reserved     = 0.
 *
 * `frame := header(6) op* END_FRAME(u16 crc16)` - the same six fields the frame
 * header above describes, which is why the two are one header on the wire and
 * not two: the encoder owns the header (that is what makes the CRC boundary -
 * "everything after the six-byte header" - decidable, and what
 * tests/vectors/kdp_v8_core.hex pins byte-for-byte), and the transport rewrites
 * chunk_index/chunk_count only as it slices: the byte at out[4] is the frame's
 * dialect byte (bit 0 only), and completeness is stated by
 * chunk_index + 1 == chunk_count, never by a flag. kdp_stream.c therefore
 * submits the ops after the encoded header, not the header twice.
 */
#define KDP_CHUNK_HEADER_SIZE 6U

typedef struct {
    uint8_t version;
    uint8_t frame_seq;
    uint8_t chunk_index;
    uint8_t chunk_count;
    uint8_t flags;
    uint8_t reserved;
} kdp_chunk_header_t;

/*
 * Read the recovery signal from the FIRST op of a reassembled frame payload.
 * The producer puts it there, so the first chunk already carries the decision
 * while the rest of a checkpoint may still be in flight. A non-signal op, a
 * real font face, or a short payload reads as 0. Both dialect walks agree on
 * where a core op's fields are, so no header flags argument is needed.
 */
static inline uint8_t kdp_sync_flags_from_payload(const uint8_t *ops, size_t length) {
    if (ops == NULL || length <= (size_t)KDP_OP_FONT_FACE_FLAGS_OFF + 1U ||
        ops[0] != (uint8_t)KDP_OP_FONT_FACE ||
        ops[1U + (size_t)KDP_OP_FONT_FACE_FONT_OFF] != (uint8_t)KDP_SYNC_FONT_ID) {
        return 0U;
    }
    return ops[1U + (size_t)KDP_OP_FONT_FACE_FLAGS_OFF] & (uint8_t)KDP_FONT_FLAG_SYNC_MASK;
}

/* chunk_count is a u8, so this bounds a single frame. */
#define KDP_MAX_CHUNKS_PER_FRAME 255U

/*
 * CRC-16/CCITT-FALSE over a frame payload: poly 0x1021, init 0xFFFF, no input
 * or output reflection, no final xor. This is the CRC that END_FRAME carries in
 * KDP, and it is defined by the wire's authoritative table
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
