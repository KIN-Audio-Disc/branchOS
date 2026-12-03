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

/* The wire version carried in every chunk header, taken from the pinned table
 * (KDP_WIRE_VERSION, projected from ops.json by tools/check_generated.py) rather
 * than typed here: a client that greets a device on a different version must
 * disagree about the pin, not about a copy of a number. */
#define KDP_V2_VERSION KDP_WIRE_VERSION

/* Panel geometry the protocol is specified against. Consumers scale to fit
 * and apply the round mask at compositor time. */
#define KDP_V2_CANVAS_WIDTH 240U
#define KDP_V2_CANVAS_HEIGHT 240U
#define KDP_V2_CANVAS_PIXELS (KDP_V2_CANVAS_WIDTH * KDP_V2_CANVAS_HEIGHT)

/* Transport framing (docs/KDP_V2.md §3.1). */
#define KDP_V2_CHUNK_HEADER_SIZE 6U
#define KDP_V2_CHUNK_FLAG_CHECKPOINT 0x02U  /* absolute resync frame */
#define KDP_V2_CHUNK_FLAG_RESYNC 0x04U      /* checkpoint sent as a resync answer */
#define KDP_V2_MAX_CHUNKS_PER_FRAME 255U

/* A single reassembled frame payload can be at most this large. */
#define KDP_V2_MAX_FRAME_BYTES (128U * 1024U)
/* Ops per frame beyond this drop the frame whole rather than truncating it. */
#define KDP_V2_MAX_FRAME_OPS 256U
/* Longest gradient stop list a single op can carry (3 bytes per stop). */
#define KDP_V2_MAX_STOPS 64U

/* >>> GENERATED from tools/kdp_table.py — do not edit by hand. */
/*
 * GENERATED from tools/kdp_table.py — do not edit by hand.
 *
 * The desktop decoder uses the generated v2 table (src/kdp_protocol_table.inc)
 * under its historical KDP_V2_* spellings. The walk is the generated
 * kdp_op_payload_length_dialect(), so it takes the frame header's flags byte:
 * a flag-clear frame CLOSES the 0xC0-0xFF range (a known extension takes its
 * table payload bytes, an unknown one is refused), while a flagged frame
 * carries a generated u8 length per extension. Assuming the flagged shape for
 * every extension is what mis-steps an IMAGE row, whose first payload byte is
 * the low byte of `res`, not a length. Regenerate with:
 *
 *     python3 tools/gen_kdp_tables.py
 *
 * v4 retired these rows, so no alias is emitted for them:
 *   TEXT 0x06 -> KDP_OP_TEXT_RUN (0xCC)
 *   BLIT 0x07 -> KDP_OP_IMAGE (0xCA)
 * Their numbers stay unallocated; the generated walk refuses them by name.
 */
#include "../src/kdp_protocol_table.inc"

typedef kdp_opcode_t kdp_v2_opcode_t;
#define KDP_V2_OP_END_FRAME KDP_OP_END_FRAME
#define KDP_V2_OP_CLEAR KDP_OP_CLEAR
#define KDP_V2_OP_RECT KDP_OP_FILL_RECT
#define KDP_V2_OP_RECT_ROUND KDP_OP_ROUND_RECT
#define KDP_V2_OP_CIRCLE KDP_OP_CIRCLE
#define KDP_V2_OP_LINE KDP_OP_LINE
#define KDP_V2_OP_TRIANGLE KDP_OP_TRIANGLE
#define KDP_V2_OP_GRADIENT_LINEAR KDP_OP_GRADIENT_LINEAR
#define KDP_V2_OP_GRADIENT_RADIAL KDP_OP_GRADIENT_RADIAL
#define KDP_V2_OP_CLIP KDP_OP_CLIP
#define KDP_V2_OP_CLIP_RESET KDP_OP_CLIP_RESET
#define KDP_V2_OP_BLEND_MODE KDP_OP_BLEND_MODE
#define KDP_V2_OP_TRANSFORM KDP_OP_TRANSFORM
#define KDP_V2_OP_TRANSFORM_RESET KDP_OP_TRANSFORM_RESET
#define KDP_V2_OP_RES_DECLARE KDP_OP_RES_DECLARE
#define KDP_V2_OP_RES_CHUNK KDP_OP_RES_CHUNK
#define KDP_V2_OP_RES_COMMIT KDP_OP_RES_COMMIT
#define KDP_V2_OP_RES_EVICT KDP_OP_RES_EVICT
#define KDP_V2_OP_FONT_FACE KDP_OP_FONT_FACE
#define KDP_V2_OP_EXTENSION_FIRST KDP_OP_EXTENSION_FIRST

static inline bool kdp_v2_op_payload_length(uint8_t opcode, const uint8_t *payload,
                                            size_t available, uint8_t flags,
                                            size_t *out_length) {
    return kdp_op_payload_length_dialect(opcode, payload, available, flags, out_length);
}
/* <<< END GENERATED (tools/kdp_table.py) */

/*
 * The two v4 rows the retired TEXT/BLIT names map onto, spelled in this
 * namespace's historical style. These are ORDINARY defines, not generated ones:
 * tools/kdp_table.py is frozen at the v2 wire (it also drives the iOS Swift
 * enum), so it cannot name a v4 row. KDP_V2_OP_TEXT (0x06) and KDP_V2_OP_BLIT
 * (0x07) are deliberately absent rather than re-pointed - a re-pointed alias
 * would make a v3 byte mean a v4 op, and the generated walk already refuses
 * both numbers by name.
 */
#define KDP_V2_OP_IMAGE KDP_OP_IMAGE       /* 0xCA: res, x, y, w, h, angle, flags, dither, alpha */
#define KDP_V2_OP_TEXT_RUN KDP_OP_TEXT_RUN /* 0xCC: x, y, font, size, colour, angle, align, slot, n, utf8 */

/* The pin's one drawable text size (ops.json ops.text_run: "`size` keeps
 * `text`'s one drawable value 1; every other size is a counted, named skip").
 * Mirrors src/kdp_encoder.h KDP_TEXT_SIZE_DRAWABLE, which the device producer
 * and the conformance fixture builder put on the wire; the #ifndef lets a TU
 * that includes both headers agree instead of colliding. */
#ifndef KDP_TEXT_SIZE_DRAWABLE
#define KDP_TEXT_SIZE_DRAWABLE 1U
#endif

/*
 * The frame flags this decoder walks with: 0, i.e. the CLOSED flag-clear
 * dialect, where a 0xC0+ op takes its generated table payload bytes and an
 * unknown extension is refused by name.
 *
 * It is a named constant rather than a literal 0 because the value is a claim
 * about the wire, and the claim is now simply true:
 *
 *   * The device encoder emits FLAGS = 0 (src/kdp_encoder.c kdp_encoder_reset)
 *     and src/kdp_stream.c strips that six-byte header before submitting ops,
 *     so the op stream handed to kdp_v2_decode_frame() carries no frame header
 *     of its own and has no flags byte to read.
 *   * src/kdp_transport.c no longer ORs a FINAL bit into the chunk header's
 *     flags byte. That byte is the codec's DIALECT (bit 0 = KDP_FLAG_EXTENSIONS)
 *     plus this template's CHECKPOINT/RESYNC scheduling (bits 1-2), and it is
 *     never a completeness bit: a frame is complete when
 *     chunk_index + 1 == chunk_count.
 *   * Every live op this device emits is a KNOWN row of the pinned table, so
 *     clear is the correct live dialect, not a mask over a mismatch.
 *
 * If a flagged record frame (state_core/state_host, IMU) ever ships, the
 * honest fix is to plumb the chunk header's dialect (& KDP_FLAG_EXTENSIONS)
 * into this argument where the frame header can be read - not to extend this
 * constant or to trust payload[0] as a length.
 */
#define KDP_V2_FRAME_FLAGS_CLEAR 0U

/* Extension opcodes pinned for the desktop client (invisible to the length
 * walk; see ambiguity #4 above). Both come from the generated table, so a pin
 * renumber lands here too instead of in a hand-typed literal. */
#define KDP_V2_EXT_INPUT_DESC KDP_OP_INPUT_DESC   /* u8 encoders, u8 buttons, u8 flags,
                                                   * u16 encoder_resolution (downlink) */
#define KDP_V2_EXT_INPUT_STATE KDP_OP_INPUT_STATE /* u8 enc, i16 position, u8 pressed_mask,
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
 *   u8 flags        bit0 EXTENSIONS (the codec DIALECT; must be 0 on live frames);
 *                   bit1/bit2 CHECKPOINT/RESYNC are this template's scheduling,
 *                   not pin flags; completeness is chunk_index + 1 == chunk_count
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
    int16_t x0, y0, x1, y1; /* RECT/RECT_ROUND/IMAGE origin + extent corners,
                             * LINE endpoints, TRIANGLE p0,p1, GRADIENT_LINEAR axis */
    int16_t cx, cy;         /* CIRCLE / GRADIENT_RADIAL centre */
    int16_t x2, y2;         /* TRIANGLE p2 */
    uint16_t w, h;          /* RECT/RECT_ROUND/IMAGE size */
    uint16_t r;             /* CIRCLE radius */
    uint8_t radius;         /* RECT_ROUND corner radius */
    uint8_t width;          /* LINE width */
    uint8_t alpha;          /* IMAGE alpha (a BLIT's alpha, same field) */
    uint8_t font, size;     /* TEXT_RUN font id and size ORDINAL (not pixels) */
    uint16_t colour;        /* RGB565 */

    /* IMAGE / TEXT_RUN angles. The wire widths differ, so the fields do too:
     * TEXT_RUN carries i16 angle_bam16 (src/kdp_protocol_table.inc), IMAGE
     * carries u16 angle. */
    int16_t text_angle_bam16; /* TEXT_RUN angle (i16, 0 = upright) */
    uint16_t img_angle_bam16; /* IMAGE angle (u16, 0 = upright, no rotator) */
    uint8_t img_flags;      /* IMAGE flags (the `flags` field above is FONT_FACE's) */
    uint8_t dither;         /* IMAGE dither mode */
    uint8_t align;          /* TEXT_RUN alignment (0 = LEFT) */
    uint8_t slot;           /* TEXT_RUN palette slot (0xFF = inline RGB565 colour) */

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

    /* variable data (TEXT_RUN utf8, RES_CHUNK data, FONT_FACE family, extension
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
