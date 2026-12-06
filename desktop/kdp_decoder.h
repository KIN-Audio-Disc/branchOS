/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP wire decoder — freestanding C11, no raylib, no heap.
 *
 * The desktop client of the live KDP wire (docs/KDP.md): pure wire ->
 * render-command translation. Opcode values, payload lengths, framing
 * constants and the CRC are the same pin-derived definitions the device
 * encoder uses; this decoder holds no second copy of a wire fact.
 *
 * Layout conventions (carried from v1 into the current wire):
 *   * little-endian, fixed-width fields; no alignment assumptions
 *   * CLEAR and gradient stops carry RGB565; draw ink lives in the v7 STYLE
 *     state op (fill/stroke/text RGBA), never inline on a geometry op
 *   * coordinates signed 16-bit, may fall off-canvas
 *   * payload lengths are given excluding the opcode byte
 *   * 0xC0-0xFF are EXTENSION ops; with the flag-clear dialect the generated
 *     table supplies their length and an unknown op is refused, with the
 *     flagged dialect they carry an explicit u8 length and can be skipped
 *
 * The decoder is a *translator*: kdp_decode_frame() walks a complete
 * reassembled frame payload and fills a caller-owned array of kdp_cmd_t.
 * It holds no state of its own (clip/blend/transform/resource state lives in
 * the client runtime, desktop/kdp_client.c), so the desktop mirror and the
 * headless replay tool see the same bytes the device emits.
 *
 * Spec ambiguities resolved here (see docs/KDP_DESKTOP.md for the full list):
 *   1. GRADIENT_LINEAR is 10+3n and GRADIENT_RADIAL is 8+3n exactly as the
 *      generated table states; the extra byte over the field sum is a reserved
 *      byte placed immediately after `n` (stops begin at payload offset 10
 *      for linear, 8 for radial).
 *   2. END_FRAME carries CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no
 *      reflection), shared with src/kdp_encoder.c; check value for
 *      "123456789" is 0x29B1.
 *   3. TRANSFORM's 36-byte payload is 9 little-endian 32-bit 16.16 fixed
 *      matrix entries.
 *   4. The extension opcodes for INPUT_DESC (0xC0) and INPUT_STATE (0xC1)
 *      are pinned here for the desktop client; they are invisible to the
 *      length walk, so any future pinning by the firmware stays compatible.
 */
#ifndef DESKTOP_KDP_DECODER_H
#define DESKTOP_KDP_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Shared wire constants, enums and the uplink opcode/length definitions. */
#include "../src/kdp_protocol.h"
#include "../src/kdp_uplink.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Canvas pixel count: the firmware header pins width and height separately;
 * the client needs the product for its two static framebuffers. */
#define KDP_CANVAS_PIXELS (KDP_CANVAS_WIDTH * KDP_CANVAS_HEIGHT)

/* A single reassembled frame payload can be at most this large. */
#define KDP_MAX_FRAME_BYTES (128U * 1024U)
/* Ops per frame beyond this drop the frame whole rather than truncating it. */
#define KDP_MAX_FRAME_OPS 256U
/* Longest gradient stop list a single op can carry (3 bytes per stop). */
#define KDP_MAX_STOPS 64U

/* >>> GENERATED from tools/gen_kdp_tables.py — do not edit by hand. */
/*
 * GENERATED from tools/gen_kdp_tables.py — do not edit by hand.
 *
 * The desktop decoder walks the pin-derived table (src/kdp_protocol_table.inc)
 * with the KDP_OP_* names the pin itself defines: no version-suffixed aliases
 * remain. The walk is kdp_op_payload_length_dialect(), so it takes the frame
 * header's flags byte: a flag-clear frame CLOSES the 0xC0-0xFF range (a known
 * extension takes its table payload bytes, an unknown one is refused), while a
 * flagged frame carries a generated u8 length per extension. Assuming the
 * flagged shape for every extension is what mis-steps an IMAGE row, whose
 * first payload byte is the low byte of `res`, not a length. Regenerate with:
 *
 *     python3 tools/gen_kdp_tables.py
 */
#include "../src/kdp_protocol_table.inc"

static inline bool kdp_decode_op_payload_length(uint8_t opcode, const uint8_t *payload,
                                                size_t available, uint8_t flags,
                                                size_t *out_length) {
    return kdp_op_payload_length_dialect(opcode, payload, available, flags, out_length);
}
/* <<< END GENERATED (tools/gen_kdp_tables.py) */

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
 *     so the op stream handed to kdp_decode_frame() carries no frame header
 *     of its own and has no flags byte to read.
 *   * src/kdp_transport.c no longer ORs a FINAL bit into the chunk header's
 *     flags byte. That byte is the codec's DIALECT (bit 0 = KDP_FLAG_EXTENSIONS)
 *     only; CHECKPOINT/RESYNC are a FONT_FACE op in the payload (inside the
 *     CRC), and a frame is complete when chunk_index + 1 == chunk_count.
 *   * Every live op this device emits is a KNOWN row of the pinned table, so
 *     clear is the correct live dialect, not a mask over a mismatch.
 *
 * If a flagged record frame (state_core/state_host, IMU) ever ships, the
 * honest fix is to plumb the chunk header's dialect (& KDP_FLAG_EXTENSIONS)
 * into this argument where the frame header can be read — not to extend this
 * constant or to trust payload[0] as a length.
 */
#define KDP_FRAME_FLAGS_CLEAR 0U

/* Extension opcodes pinned for the desktop client (invisible to the length
 * walk; see ambiguity #4 above). Both come from the generated table, so a pin
 * renumber lands here too instead of in a hand-typed literal. */
#define KDP_EXT_INPUT_DESC                                                                         \
    KDP_OP_INPUT_DESC /* u8 encoders, u8 buttons, u8 flags,                                        \
                       * u16 encoder_resolution (downlink) */
#define KDP_EXT_INPUT_STATE                                                                        \
    KDP_OP_INPUT_STATE /* u8 enc, i16 position, u8 pressed_mask,                                   \
                        * u8 last_btn_seq (downlink echo) */

/* Style mask bits, named by the pin's LK_STYLE_* domain. These are bit
 * positions inside STYLE's u8 mask, not opcodes or field offsets. */
#define KDP_STYLE_FILL_ON 0x01U
#define KDP_STYLE_STROKE_ON 0x02U
#define KDP_STYLE_TEXT_STROKE_ON 0x04U

/* The pin's smallest drawable em (GFX_DOMAIN_TEXT_EM_Q8_MIN): one pixel in
 * true Q8, not the retired text size ordinal. */
#define KDP_TEXT_EM_Q8_MIN 256U

/* Blend modes for STYLE's `blend` field (docs/KDP.md §3.2). */
#define KDP_BLEND_SRC 0U
#define KDP_BLEND_SRC_OVER 1U
#define KDP_BLEND_SRC_IN 2U

/* The one v7 state record carrying every draw ink. All nine fields are read
 * from the generated KDP_OP_STYLE_*_OFF macros; none is a geometry field. */
typedef struct {
    uint8_t mask;
    uint8_t fill_r, fill_g, fill_b, fill_a;
    uint8_t stroke_r, stroke_g, stroke_b, stroke_a;
    uint8_t text_r, text_g, text_b, text_a;
    uint8_t stroke_weight, text_stroke_weight, cap, join, blend;
} kdp_style_t;

/* The pinned 12-byte Sepia shadow record from TEXT_SHADOW (0xD5). `colour`
 * is a token: 0 fill, 1 stroke, 2 text ink; the text op carries no shadow. */
typedef struct {
    uint8_t enable, colour, opacity, reserved;
    uint16_t angle_bam16;
    int16_t distance_q8;
    uint16_t blur_q8;
    int16_t grow_q8;
} kdp_text_shadow_t;

/*
 * One decoded command. A small fixed struct covering every core op plus the
 * two desktop-pinned extensions; `data` points into the caller's frame
 * buffer and stays valid until the next decode. Unused fields are zero.
 * Geometry ops carry geometry only: ink is STYLE state, decoded here and
 * applied by the stateful client.
 */
typedef struct {
    uint8_t opcode;

    /* geometry (wire values; may be off-canvas) */
    int16_t x0, y0, x1, y1; /* RECT/IMAGE origin + extent corners,
                             * LINE endpoints, TRIANGLE p0,p1, GRADIENT_LINEAR axis */
    int16_t cx, cy;         /* ELLIPSE / GRADIENT_RADIAL centre */
    int16_t x2, y2;         /* TRIANGLE p2 */
    uint16_t w, h;          /* RECT/IMAGE size */
    uint16_t rx, ry;        /* ELLIPSE radii */
    uint16_t r;             /* GRADIENT_RADIAL radius */
    uint8_t radius;         /* RECT corner radius */
    uint8_t alpha;          /* IMAGE alpha (an image field, not pen ink) */
    uint8_t font;           /* TEXT / FONT_FACE font id */
    uint16_t colour;        /* RGB565: CLEAR only; gradient stops have their own */

    /* IMAGE / TEXT angles: TEXT carries u16 BAM16, IMAGE carries u16 angle. */
    uint16_t text_angle_bam16;    /* TEXT angle (BAM16, 0 = upright) */
    uint16_t img_angle_bam16;     /* IMAGE angle (0 = upright, no rotator) */
    uint8_t img_flags;            /* IMAGE flags (the `flags` field below is FONT_FACE's) */
    uint8_t dither;               /* IMAGE dither mode */
    uint8_t align;                /* TEXT alignment (0 = LEFT) */
    uint16_t em_q8;               /* TEXT em in true Q8 (not a size ordinal) */
    int16_t tracking_q8, word_q8; /* TEXT signed Q8 spacing */
    uint8_t text_flags;           /* TEXT bit0 trim-left, bit1 no-optical */

    /* resources */
    uint16_t res;           /* IMAGE res, RES_DECLARE/CHUNK/COMMIT/EVICT res */
    uint8_t kind, lod, fmt; /* RES_DECLARE */
    uint32_t byte_length;   /* RES_DECLARE */
    uint32_t offset;        /* RES_CHUNK */
    uint32_t crc32;         /* RES_COMMIT */

    /* fonts */
    uint8_t flags;    /* FONT_FACE flags */
    uint16_t weight;  /* FONT_FACE weight */
    uint8_t fallback; /* FONT_FACE fallback */

    /* state decoded from its own ops, applied by kdp_client.c */
    kdp_style_t style;        /* STYLE (0x0C) */
    kdp_text_shadow_t shadow; /* TEXT_SHADOW (0xD5) */
    int32_t matrix[9];        /* TRANSFORM, row-major 3x3, each 16.16 fixed */

    /* END_FRAME */
    uint16_t crc16; /* wire CRC-16 value carried by END_FRAME */

    /* extension payloads (INPUT_DESC / INPUT_STATE) */
    uint8_t input_encoders;    /* INPUT_DESC */
    uint8_t input_buttons;     /* INPUT_DESC */
    uint8_t input_flags;       /* INPUT_DESC */
    uint16_t input_resolution; /* INPUT_DESC */
    int16_t input_position;    /* INPUT_STATE */
    uint8_t input_pressed;     /* INPUT_STATE */
    uint8_t input_last_seq;    /* INPUT_STATE */

    /* variable data (TEXT utf8, RES_CHUNK data, FONT_FACE family, extension
     * payload after the length byte) */
    const uint8_t *data;
    size_t data_len;

    /* gradient stops (up to KDP_MAX_STOPS; extras are skipped) */
    uint8_t stop_count;
    kdp_gradient_stop_t stops[KDP_MAX_STOPS];
} kdp_cmd_t;

/* Outcome of decoding one complete frame payload. */
typedef enum {
    KDP_DECODE_OK = 0,         /* walked cleanly, CRC-16 verified */
    KDP_DECODE_NO_END_FRAME,   /* ran out of bytes before END_FRAME */
    KDP_DECODE_TRAILING_BYTES, /* bytes after END_FRAME */
    KDP_DECODE_UNKNOWN_OP,     /* unknown core opcode */
    KDP_DECODE_TRUNCATED_OP,   /* opcode says more payload than remains */
    KDP_DECODE_TOO_COMPLEX,    /* op budget exceeded; frame dropped whole */
    KDP_DECODE_CRC_MISMATCH,   /* END_FRAME crc16 != computed crc16 */
} kdp_decode_status_t;

typedef struct {
    kdp_decode_status_t status;
    size_t op_count;         /* commands decoded (END_FRAME included) */
    size_t frame_bytes;      /* payload bytes walked */
    uint16_t crc_wire;       /* crc16 from the wire */
    uint16_t crc_computed;   /* crc16 computed over the pre-END_FRAME bytes */
    size_t end_frame_offset; /* byte offset of the END_FRAME opcode, or frame length */
} kdp_decode_result_t;

/* Unpack the 6-byte chunk header of a transport chunk. Returns false when
 * `chunk` is NULL, `length` < KDP_CHUNK_HEADER_SIZE, or the header fields
 * are structurally invalid (version != KDP_VERSION, chunk_count == 0, index >= count). */
bool kdp_parse_chunk_header(const uint8_t *chunk, size_t length, kdp_chunk_header_t *out);

/*
 * CRC-16/ARC (a.k.a. CRC-16/IBM) over `data` — the END_FRAME integrity check
 * of docs/KDP.md §3.2, frozen by src/kdp_protocol.h (reflected poly
 * 0xA001, init 0x0000, no final XOR; check value for "123456789" is 0xBB3D).
 */
uint16_t kdp_decode_crc16(const uint8_t *data, size_t length);

/*
 * Decode a complete reassembled frame payload into `commands` (capacity
 * `commands_capacity`). On success the CRC-16 carried by END_FRAME has been
 * verified (result.status == KDP_DECODE_OK). END_FRAME must be the last
 * op; a frame without it, with trailing bytes, with an unknown core opcode,
 * or with a truncated payload is dropped whole. `commands` may be NULL to
 * dry-run (only the walk is performed).
 */
kdp_decode_result_t kdp_decode_frame(const uint8_t *frame, size_t length, kdp_cmd_t *commands,
                                     size_t commands_capacity);

/* Canonical op name for diagnostics, e.g. "RECT", "ELLIPSE", "EXT_0xC1". */
const char *kdp_decode_op_name(uint8_t opcode);

#ifdef __cplusplus
}
#endif

#endif /* DESKTOP_KDP_DECODER_H */
