/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP display-list encoder.
 *
 * Serialises drawing primitives into a caller-owned buffer. No allocation, no
 * hardware dependencies, no knowledge of BLE - which keeps it fully testable on
 * the host and reusable by anything that wants to emit a KDP stream.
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
 * unsigned, so a caller cannot express a negative extent.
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

/*
 * UTF-8 text. `bytes` is a byte count, not a character count, and is clamped to
 * KDP_TEXT_MAX_BYTES. The caller is responsible for not splitting a multi-byte
 * sequence; a client renders whatever it is given and substitutes U+FFFD for
 * malformed input rather than rejecting the frame.
 */
bool kdp_encode_text(kdp_encoder_t *encoder, int16_t x, int16_t y, uint8_t font_id, uint8_t size_px,
                     uint16_t colour, const char *utf8, size_t bytes);

/*
 * Draw a previously declared resource. If the client has no committed LOD for
 * `resource_id` yet it draws nothing and the rest of the frame still renders -
 * missing artwork must never blank a screen.
 */
bool kdp_encode_blit(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width, uint16_t height,
                     uint16_t resource_id, uint8_t alpha);

bool kdp_encode_clip(kdp_encoder_t *encoder, int16_t x, int16_t y, uint16_t width, uint16_t height);
bool kdp_encode_clip_reset(kdp_encoder_t *encoder);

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
 * This is the only supported way to add primitives after v1.
 */
bool kdp_encode_extension(kdp_encoder_t *encoder, uint8_t opcode, const uint8_t *payload,
                          size_t length);

#endif
