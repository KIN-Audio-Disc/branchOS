/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP v2 display-list encoder.
 *
 * Serialises drawing primitives into a caller-owned buffer. No allocation, no
 * hardware dependencies, no knowledge of BLE - which keeps it fully testable on
 * the host and reusable by anything that wants to emit a KDP v2 stream.
 *
 * Overflow is sticky. Once a write does not fit, every subsequent write is a
 * no-op and kdp_encoder_ok() stays false for the rest of the frame. The caller
 * checks once, before shipping, and drops the whole frame rather than
 * transmitting a truncated display list that would decode into garbage. A
 * dropped frame is invisible at 30 fps; a corrupt one is not.
 *
 * Typical use:
 *
 *     kdp_encoder_t enc;
 *     kdp_encoder_init(&enc, buffer, sizeof buffer);
 *     kdp_encode_clear(&enc, kdp_rgb565(0, 0, 0));
 *     kdp_encode_circle(&enc, 120, 120, 48, kdp_rgb565(255, 64, 0));
 *     kdp_encode_end_frame(&enc);
 *     if (kdp_encoder_ok(&enc)) {
 *         ship(buffer, kdp_encoder_length(&enc));
 *     }
 *
 * In v2 every completed frame is terminated by KDP_OP_END_FRAME carrying the
 * CRC-16 (kdp_crc16) of the display list written so far. A client that computes
 * a mismatch discards the frame and requests a checkpoint (KDP_V2.md §3.2).
 */
#ifndef AP510_KDP_ENCODER_H
#define AP510_KDP_ENCODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kdp_protocol.h"

typedef struct {
    uint8_t *buffer;
    size_t capacity;
    size_t length;
    uint8_t frame_seq;
    bool overflow;
} kdp_encoder_t;

/*
 * Bind an encoder to a buffer. Passing a NULL buffer or zero capacity is
 * allowed and yields an encoder that is permanently in overflow, which lets
 * callers treat "no buffer available" and "frame too complex" identically.
 */
void kdp_encoder_init(kdp_encoder_t *encoder, uint8_t *buffer, size_t capacity);

/* Rewind and start a new frame: writes the KDP v2 6-byte header (version,
 * frame_seq, chunk 0 of 1, flags 0, reserved 0) and advances `frame_seq`.
 * Clears the sticky overflow flag. A capacity smaller than the header leaves
 * the encoder permanently in overflow, exactly as a NULL buffer does. */
void kdp_encoder_reset(kdp_encoder_t *encoder);

/* Set the frame counter the next reset() writes. The counter is informational
 * (the transport's per-chunk seq governs reassembly); set it when a caller
 * wants the two numbering schemes to line up. */
void kdp_encoder_set_frame_seq(kdp_encoder_t *encoder, uint8_t frame_seq);

/* False once any write has failed to fit. */
bool kdp_encoder_ok(const kdp_encoder_t *encoder);

/* Bytes written so far. Meaningful only while kdp_encoder_ok(). */
size_t kdp_encoder_length(const kdp_encoder_t *encoder);

/*
 * Primitives. Each returns true when the write fit.
 *
 * Coordinates may fall outside the canvas; clients clip. Widths and heights are
 * unsigned, so a caller cannot express a negative extent. Colours are inline
 * with every draw op (self-contained ops beat state - a dropped op loses only
 * that draw).
 */
bool kdp_encode_clear(kdp_encoder_t *encoder, uint16_t colour);
bool kdp_encode_rect(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width, uint16_t height,
                     uint16_t colour);
bool kdp_encode_rect_round(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width,
                           uint16_t height, uint16_t colour, uint8_t radius);
bool kdp_encode_circle(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y, uint16_t radius,
                       uint16_t colour);
bool kdp_encode_line(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                     uint8_t width, uint16_t colour);
bool kdp_encode_triangle(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                         int16_t x2, int16_t y2, uint16_t colour);

/*
 * The CD data-side face (KDP_OP_CD_DISC, 0x0B): integer Stam grating plus a
 * radial-dome coat, the op the pinned table carries at 0x0B and this encoder
 * used to be unable to emit at all. The payload is fixed and frozen - i16 cx,
 * i16 cy, u16 radius, u16 phase, u16 light, u8 gain, u8 flags, u8 seed, 13
 * bytes - and the field list is the pinned table's, not this header's
 * invention: `phase`/`light` are BAM16 angles (masked to 16 bits by the
 * renderer), `gain` is u8 with 128 = 1.0, and `flags` packs
 * order[1:0] (1..3), wear[3:2], groove[4], lod[6:5]. This function only
 * serialises that; it does not draw, clamp or interpret a single field, so a
 * pinned constant it cannot express is a caller mistake, not a dropped byte.
 */
bool kdp_encode_cd_disc(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y, uint16_t radius,
                        uint16_t phase, uint16_t light, uint8_t gain, uint8_t flags, uint8_t seed);

/*
 * Gradient fills. `stops` is an array of `count` gradient stops; `count` is a
 * byte count of stops and is clamped to 255. Wire layout of each op is
 * <geometry>, u8 n, u8 reserved (= 0), stops (u8 pos, u16 colour) x n, for a
 * frozen payload of 10+3n (linear) / 8+3n (radial) - the reserved byte is
 * what reconciles the §3.2 length table with the field list. The stop struct
 * fields are read individually (see kdp_gradient_stop_t). Passing NULL stops
 * with a nonzero count encodes an empty gradient (n = 0).
 */
bool kdp_encode_gradient_linear(kdp_encoder_t *encoder, int16_t x0, int16_t y0, int16_t x1,
                                int16_t y1, const kdp_gradient_stop_t *stops, size_t count);
bool kdp_encode_gradient_radial(kdp_encoder_t *encoder, int16_t centre_x, int16_t centre_y,
                                uint16_t radius, const kdp_gradient_stop_t *stops, size_t count);

/* The pin's one drawable text size (ops.json ops.text_run: "`size` keeps
 * `text`'s one drawable value 1; every other size is a counted, named skip").
 * Single source of truth for the ordinal both the producer
 * (display_service_text) and the conformance fixture builder put on the wire;
 * the encoder itself never maps pixels to it. */
#define KDP_TEXT_SIZE_DRAWABLE 1U

/*
 * UTF-8 text run (KDP_OP_TEXT_RUN). `bytes` is a byte count, not a character
 * count, and is clamped to KDP_TEXT_MAX_BYTES. The caller is responsible for
 * not splitting a multi-byte sequence; a client renders whatever it is given
 * and substitutes U+FFFD for malformed input rather than rejecting the frame.
 *
 * `size` is a wire ORDINAL, not a pixel height, and is forwarded verbatim: the
 * encoder does no pixel-to-ordinal mapping and never clamps (the wire is the
 * caller's bytes). A producer MUST pass KDP_TEXT_SIZE_DRAWABLE: the pin keeps
 * text's one drawable value 1, and a v4 peer counts any other ordinal as a
 * counted, named skip. Any pixels->ordinal mapping therefore lives at the
 * producer boundary (display_service.c), never here.
 *
 * The producer supplies neither `align` nor `slot`, so the encoder writes the
 * only correct pair for a producer that never emits PALETTE_SET (0xC4):
 * align 0 (LEFT) and slot 0xFF (inline RGB565 from this op's colour). Angle is
 * 0 - the wire has a rotation field but this firmware never rotates text.
 */
bool kdp_encode_text_run(kdp_encoder_t *encoder, int16_t x, int16_t y, uint8_t font_id,
                         uint8_t size, uint16_t colour, const char *utf8, size_t bytes);

/*
 * Draw a previously declared resource (KDP_OP_IMAGE): res, x, y, w, h, angle,
 * flags, dither, alpha - the argument order is the wire order, `resource_id`
 * first because it is wire offset 0. If the client has no committed LOD for
 * `resource_id` yet it draws nothing and the rest of the frame still renders -
 * missing artwork must never blank a screen.
 */
bool kdp_encode_image(kdp_encoder_t *encoder, uint16_t resource_id, int16_t x, int16_t y,
                      uint16_t width, uint16_t height, uint16_t angle, uint8_t flags,
                      uint8_t dither, uint8_t alpha);

bool kdp_encode_clip(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width, uint16_t height);
bool kdp_encode_clip_reset(kdp_encoder_t *encoder);

/* Render state ops (amortise across many draws, cheap to re-sync). */
bool kdp_encode_blend_mode(kdp_encoder_t *encoder, uint8_t mode);

/*
 * Set the current transform to a 3x3 16.16 fixed-point matrix. `matrix` holds
 * 9 int32_t values in row-major order (m00, m01, m02, m10, ... m22); each is
 * written as four little-endian bytes, so the wire payload is exactly 36 bytes
 * (KDP_V2.md §3.2). Returns false (without poisoning the frame) if `matrix` is
 * NULL - a dropped transform op loses only that state, which the client
 * re-syncs on the next checkpoint.
 */
bool kdp_encode_transform(kdp_encoder_t *encoder, const int32_t matrix[9]);
bool kdp_encode_transform_reset(kdp_encoder_t *encoder);

/* Resource streaming. See docs/KDP.md for the progressive-image flow. */
bool kdp_encode_res_declare(kdp_encoder_t *encoder, uint16_t resource_id, uint8_t kind, uint8_t lod,
                            uint16_t width, uint16_t height, uint8_t format, uint32_t byte_length);
bool kdp_encode_res_chunk(kdp_encoder_t *encoder, uint16_t resource_id, uint32_t offset,
                          const uint8_t *data, uint16_t length);
bool kdp_encode_res_commit(kdp_encoder_t *encoder, uint16_t resource_id, uint32_t crc32);
bool kdp_encode_res_evict(kdp_encoder_t *encoder, uint16_t resource_id);

/*
 * Declare a font face and its fallback.
 *
 * `fallback_font_id` chains to another declared face, or
 * KDP_FONT_FALLBACK_SYSTEM to stop at the client's own system font. This is
 * deliberately the same shape as a CSS font-family list: text is legible on the
 * first frame using a substitute, and sharpens if a glyph atlas arrives later.
 */
bool kdp_encode_font_face(kdp_encoder_t *encoder, uint8_t font_id, uint8_t flags, uint16_t weight,
                          uint8_t fallback_font_id, const char *family, size_t family_bytes);

/*
 * Terminates the display list: the opcode plus the CRC-16/CCITT-FALSE of every
 * payload byte between the frame header and this opcode. A frame without it is
 * incomplete and dropped; a frame whose CRC does not match is corrupt and must
 * be dropped too rather than rendered. In v1 this op had no payload - if a
 * caller was collecting frames that end at the opcode, they end three bytes
 * later now.
 */
bool kdp_encode_end_frame(kdp_encoder_t *encoder);

/*
 * Emit an extension opcode. `opcode` must be >= KDP_OP_EXTENSION_FIRST and
 * `length` <= 255, so that decoders which predate the extension can skip it.
 * This is the only supported way to add primitives after v2 freezes.
 */
bool kdp_encode_extension(kdp_encoder_t *encoder, uint8_t opcode, const uint8_t *payload,
                          size_t length);

#endif
