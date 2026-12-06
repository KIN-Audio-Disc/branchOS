/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Canonical KDP fixture dump emitter.
 *
 * Renders a raw display list as text using the reference length table
 * (src/kdp_protocol.h). This is the single source of truth for the
 * conformance corpus:
 *
 *   - tools/kdp_fixture_builder.c uses kdp_dump_full() to write the
 *     checked-in <scenario>.dump files,
 *   - a decoder port re-walks the frames/<scenario>.kdp bytes with
 *     kdp_dump_ops_only() and compares byte-for-byte against those dumps
 *     (the desktop mirror is checked that way through tools/kdp_replay.py),
 *   - tools/kdp_fixtures.py derives the <scenario>.json oracles from the
 *     dumps for non-C clients (Swift, desktop).
 *
 * Host-only code; static inline, no dependencies beyond stdio/stdint.
 */
#ifndef AP510_KDP_FIXTURE_DUMP_H
#define AP510_KDP_FIXTURE_DUMP_H

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kdp_protocol.h"

static size_t kdp_dump_append(char *out, size_t capacity, size_t used, const char *fmt, ...) {
    if (used >= capacity) {
        return used;
    }
    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(out + used, capacity - used, fmt, args);
    va_end(args);
    if (written < 0) {
        return used;
    }
    size_t room = capacity - used;
    return used + ((size_t)written < room ? (size_t)written : room - 1);
}

static void kdp_dump_text(char *out, size_t capacity, size_t *used, const uint8_t *data,
                          size_t length) {
    /* Printable ASCII verbatim; everything else as \xNN so the dump is a
     * byte-exact, locale-free rendering of the UTF-8 payload. */
    for (size_t i = 0; i < length; i++) {
        uint8_t c = data[i];
        if (c >= 0x20 && c <= 0x7E && c != '\\') {
            *used = kdp_dump_append(out, capacity, *used, "%c", c);
        } else {
            *used = kdp_dump_append(out, capacity, *used, "\\x%02x", c);
        }
    }
}

static void kdp_dump_bytes(char *out, size_t capacity, size_t *used, const uint8_t *data,
                           size_t length) {
    for (size_t i = 0; i < length; i++) {
        *used = kdp_dump_append(out, capacity, *used, "%02x", data[i]);
    }
}

static uint32_t kdp_dump_u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* Renders every op line of `frame` (no leading '#' lines). `frame` is the
 * encoder's buffer: the pinned six-byte frame header followed by the ops. The
 * header is not an op and gets no line; it is where the walk reads the frame's
 * own flags byte from, which is what selects the dialect. Returns the number of
 * bytes written; the buffer is always NUL-terminated. */
__attribute__((unused)) static size_t kdp_dump_ops_only(char *out, size_t capacity, const uint8_t *frame, size_t length) {
    size_t used = 0;
    size_t offset = (length > (size_t)KDP_FRAME_HEADER_SIZE) ? (size_t)KDP_FRAME_HEADER_SIZE : length;

    while (offset < length) {
        uint8_t opcode = frame[offset];
        size_t payload = 0;

        /* The walk is the generated convenience that reads the frame's own
         * header flags byte: a flag-clear TEXT/IMAGE row takes its table
         * payload bytes, a flagged frame takes its generated u8 length. The
         * legacy 1+n kdp_op_payload_length() would treat the low byte of
         * IMAGE's `res` as a length and mis-step every op after the first
         * picture. */
        if (!kdp_frame_op_payload_length(frame, length, offset, &payload)) {
            used = kdp_dump_append(out, capacity, used, "ERROR unknown or truncated 0x%02x\n",
                                   opcode);
            return used;
        }
        if (offset + 1 + payload > length) {
            used = kdp_dump_append(out, capacity, used, "ERROR truncated payload for 0x%02x\n",
                                   opcode);
            return used;
        }

        const uint8_t *p = frame + offset + 1;
        used = kdp_dump_append(out, capacity, used, "    %02x ", opcode);
        switch (opcode) {
            case KDP_OP_END_FRAME:
                used = kdp_dump_append(out, capacity, used, "END_FRAME");
                break;
            case KDP_OP_CLEAR:
                used = kdp_dump_append(out, capacity, used, "CLEAR colour=%u",
                                       (unsigned)(p[0] | (p[1] << 8)));
                break;
            case KDP_OP_STYLE:
                used = kdp_dump_append(
                    out, capacity, used,
                    "STYLE mask=%u fill_r=%u fill_g=%u fill_b=%u fill_a=%u stroke_r=%u "
                    "stroke_g=%u stroke_b=%u stroke_a=%u text_r=%u text_g=%u text_b=%u "
                    "text_a=%u stroke_weight=%u text_stroke_weight=%u cap=%u join=%u blend=%u",
                    (unsigned)p[KDP_OP_STYLE_MASK_OFF],
                    (unsigned)p[KDP_OP_STYLE_FILL_R_OFF], (unsigned)p[KDP_OP_STYLE_FILL_G_OFF],
                    (unsigned)p[KDP_OP_STYLE_FILL_B_OFF], (unsigned)p[KDP_OP_STYLE_FILL_A_OFF],
                    (unsigned)p[KDP_OP_STYLE_STROKE_R_OFF],
                    (unsigned)p[KDP_OP_STYLE_STROKE_G_OFF],
                    (unsigned)p[KDP_OP_STYLE_STROKE_B_OFF],
                    (unsigned)p[KDP_OP_STYLE_STROKE_A_OFF],
                    (unsigned)p[KDP_OP_STYLE_TEXT_R_OFF], (unsigned)p[KDP_OP_STYLE_TEXT_G_OFF],
                    (unsigned)p[KDP_OP_STYLE_TEXT_B_OFF], (unsigned)p[KDP_OP_STYLE_TEXT_A_OFF],
                    (unsigned)p[KDP_OP_STYLE_STROKE_WEIGHT_OFF],
                    (unsigned)p[KDP_OP_STYLE_TEXT_STROKE_WEIGHT_OFF],
                    (unsigned)p[KDP_OP_STYLE_CAP_OFF], (unsigned)p[KDP_OP_STYLE_JOIN_OFF],
                    (unsigned)p[KDP_OP_STYLE_BLEND_OFF]);
                break;
            case KDP_OP_RECT:
                used = kdp_dump_append(out, capacity, used,
                                       "RECT x=%d y=%d w=%u h=%u radius=%u",
                                       (int)(int16_t)(p[KDP_OP_RECT_X_OFF] |
                                                      (p[KDP_OP_RECT_X_OFF + 1U] << 8)),
                                       (int)(int16_t)(p[KDP_OP_RECT_Y_OFF] |
                                                      (p[KDP_OP_RECT_Y_OFF + 1U] << 8)),
                                       (unsigned)(p[KDP_OP_RECT_W_OFF] |
                                                  (p[KDP_OP_RECT_W_OFF + 1U] << 8)),
                                       (unsigned)(p[KDP_OP_RECT_H_OFF] |
                                                  (p[KDP_OP_RECT_H_OFF + 1U] << 8)),
                                       (unsigned)p[KDP_OP_RECT_RADIUS_OFF]);
                break;
            case KDP_OP_ELLIPSE:
                used = kdp_dump_append(out, capacity, used,
                                       "ELLIPSE cx=%d cy=%d rx=%u ry=%u",
                                       (int)(int16_t)(p[KDP_OP_ELLIPSE_CX_OFF] |
                                                      (p[KDP_OP_ELLIPSE_CX_OFF + 1U] << 8)),
                                       (int)(int16_t)(p[KDP_OP_ELLIPSE_CY_OFF] |
                                                      (p[KDP_OP_ELLIPSE_CY_OFF + 1U] << 8)),
                                       (unsigned)(p[KDP_OP_ELLIPSE_RX_OFF] |
                                                  (p[KDP_OP_ELLIPSE_RX_OFF + 1U] << 8)),
                                       (unsigned)(p[KDP_OP_ELLIPSE_RY_OFF] |
                                                  (p[KDP_OP_ELLIPSE_RY_OFF + 1U] << 8)));
                break;
            case KDP_OP_LINE:
                used = kdp_dump_append(out, capacity, used,
                                       "LINE x0=%d y0=%d x1=%d y1=%d",
                                       (int)(int16_t)(p[KDP_OP_LINE_X0_OFF] |
                                                      (p[KDP_OP_LINE_X0_OFF + 1U] << 8)),
                                       (int)(int16_t)(p[KDP_OP_LINE_Y0_OFF] |
                                                      (p[KDP_OP_LINE_Y0_OFF + 1U] << 8)),
                                       (int)(int16_t)(p[KDP_OP_LINE_X1_OFF] |
                                                      (p[KDP_OP_LINE_X1_OFF + 1U] << 8)),
                                       (int)(int16_t)(p[KDP_OP_LINE_Y1_OFF] |
                                                      (p[KDP_OP_LINE_Y1_OFF + 1U] << 8)));
                break;
            case KDP_OP_TEXT:
                used = kdp_dump_append(
                    out, capacity, used,
                    "TEXT x=%d y=%d angle_bam16=%u em_q8=%u font=%u align=%u n=%u "
                    "tracking_q8=%d word_q8=%d flags=%u text=",
                    (int)(int16_t)(p[KDP_OP_TEXT_X_OFF] | (p[KDP_OP_TEXT_X_OFF + 1U] << 8)),
                    (int)(int16_t)(p[KDP_OP_TEXT_Y_OFF] | (p[KDP_OP_TEXT_Y_OFF + 1U] << 8)),
                    (unsigned)(p[KDP_OP_TEXT_ANGLE_BAM16_OFF] |
                               (p[KDP_OP_TEXT_ANGLE_BAM16_OFF + 1U] << 8)),
                    (unsigned)(p[KDP_OP_TEXT_EM_Q8_OFF] | (p[KDP_OP_TEXT_EM_Q8_OFF + 1U] << 8)),
                    (unsigned)p[KDP_OP_TEXT_FONT_OFF], (unsigned)p[KDP_OP_TEXT_ALIGN_OFF],
                    (unsigned)p[KDP_OP_TEXT_N_OFF],
                    (int)(int16_t)(p[KDP_OP_TEXT_TRACKING_Q8_OFF] |
                                   (p[KDP_OP_TEXT_TRACKING_Q8_OFF + 1U] << 8)),
                    (int)(int16_t)(p[KDP_OP_TEXT_WORD_Q8_OFF] |
                                   (p[KDP_OP_TEXT_WORD_Q8_OFF + 1U] << 8)),
                    (unsigned)p[KDP_OP_TEXT_FLAGS_OFF]);
                kdp_dump_text(out, capacity, &used, p + KDP_OP_TEXT_PAYLOAD,
                              p[KDP_OP_TEXT_N_OFF]);
                break;
            case KDP_OP_TEXT_SHADOW:
                used = kdp_dump_append(
                    out, capacity, used,
                    "TEXT_SHADOW enable=%u colour=%u opacity=%u reserved=%u angle_bam16=%u "
                    "distance_q8=%d blur_q8=%u grow_q8=%d",
                    (unsigned)p[KDP_OP_TEXT_SHADOW_ENABLE_OFF],
                    (unsigned)p[KDP_OP_TEXT_SHADOW_COLOUR_OFF],
                    (unsigned)p[KDP_OP_TEXT_SHADOW_OPACITY_OFF],
                    (unsigned)p[KDP_OP_TEXT_SHADOW_RESERVED_OFF],
                    (unsigned)(p[KDP_OP_TEXT_SHADOW_ANGLE_BAM16_OFF] |
                               (p[KDP_OP_TEXT_SHADOW_ANGLE_BAM16_OFF + 1U] << 8)),
                    (int)(int16_t)(p[KDP_OP_TEXT_SHADOW_DISTANCE_Q8_OFF] |
                                   (p[KDP_OP_TEXT_SHADOW_DISTANCE_Q8_OFF + 1U] << 8)),
                    (unsigned)(p[KDP_OP_TEXT_SHADOW_BLUR_Q8_OFF] |
                               (p[KDP_OP_TEXT_SHADOW_BLUR_Q8_OFF + 1U] << 8)),
                    (int)(int16_t)(p[KDP_OP_TEXT_SHADOW_GROW_Q8_OFF] |
                                   (p[KDP_OP_TEXT_SHADOW_GROW_Q8_OFF + 1U] << 8)));
                break;
            case KDP_OP_IMAGE:
                used = kdp_dump_append(
                    out, capacity, used, "IMAGE res=%u x=%d y=%d w=%u h=%u angle=%u flags=%u "
                                         "dither=%u alpha=%u",
                    (unsigned)(p[KDP_OP_IMAGE_RES_OFF] | (p[KDP_OP_IMAGE_RES_OFF + 1U] << 8)),
                    (int)(int16_t)(p[KDP_OP_IMAGE_X_OFF] | (p[KDP_OP_IMAGE_X_OFF + 1U] << 8)),
                    (int)(int16_t)(p[KDP_OP_IMAGE_Y_OFF] | (p[KDP_OP_IMAGE_Y_OFF + 1U] << 8)),
                    (unsigned)(p[KDP_OP_IMAGE_W_OFF] | (p[KDP_OP_IMAGE_W_OFF + 1U] << 8)),
                    (unsigned)(p[KDP_OP_IMAGE_H_OFF] | (p[KDP_OP_IMAGE_H_OFF + 1U] << 8)),
                    (unsigned)(p[KDP_OP_IMAGE_ANGLE_OFF] |
                               (p[KDP_OP_IMAGE_ANGLE_OFF + 1U] << 8)),
                    (unsigned)p[KDP_OP_IMAGE_FLAGS_OFF], (unsigned)p[KDP_OP_IMAGE_DITHER_OFF],
                    (unsigned)p[KDP_OP_IMAGE_ALPHA_OFF]);
                break;
            case KDP_OP_CLIP:
                used = kdp_dump_append(out, capacity, used, "CLIP x=%d y=%d w=%u h=%u",
                                       (int)(int16_t)(p[0] | (p[1] << 8)),
                                       (int)(int16_t)(p[2] | (p[3] << 8)),
                                       (unsigned)(p[4] | (p[5] << 8)),
                                       (unsigned)(p[6] | (p[7] << 8)));
                break;
            case KDP_OP_CLIP_RESET:
                used = kdp_dump_append(out, capacity, used, "CLIP_RESET");
                break;
            case KDP_OP_RES_DECLARE:
                used = kdp_dump_append(out, capacity, used,
                                       "RES_DECLARE res=%u kind=%u lod=%u w=%u h=%u fmt=%u bytes=%u",
                                       (unsigned)(p[0] | (p[1] << 8)), (unsigned)p[2],
                                       (unsigned)p[3], (unsigned)(p[4] | (p[5] << 8)),
                                       (unsigned)(p[6] | (p[7] << 8)), (unsigned)p[8],
                                       kdp_dump_u32le(p + 9));
                break;
            case KDP_OP_RES_CHUNK:
                used = kdp_dump_append(out, capacity, used,
                                       "RES_CHUNK res=%u offset=%u length=%u data=",
                                       (unsigned)(p[0] | (p[1] << 8)), kdp_dump_u32le(p + 2),
                                       (unsigned)(p[6] | (p[7] << 8)));
                kdp_dump_bytes(out, capacity, &used, p + 8, (size_t)(p[6] | (p[7] << 8)));
                break;
            case KDP_OP_RES_COMMIT:
                used = kdp_dump_append(out, capacity, used, "RES_COMMIT res=%u crc32=%u",
                                       (unsigned)(p[0] | (p[1] << 8)), kdp_dump_u32le(p + 2));
                break;
            case KDP_OP_RES_EVICT:
                used = kdp_dump_append(out, capacity, used, "RES_EVICT res=%u",
                                       (unsigned)(p[0] | (p[1] << 8)));
                break;
            case KDP_OP_FONT_FACE:
                used = kdp_dump_append(out, capacity, used,
                                       "FONT_FACE font=%u flags=%u weight=%u fallback=%u family=",
                                       (unsigned)p[0], (unsigned)p[1],
                                       (unsigned)(p[2] | (p[3] << 8)), (unsigned)p[4]);
                kdp_dump_text(out, capacity, &used, p + 6, p[5]);
                break;
            default:
                if (opcode >= (uint8_t)KDP_OP_EXTENSION_FIRST) {
                    used = kdp_dump_append(out, capacity, used, "EXT opcode=%u length=%u data=",
                                           (unsigned)opcode, (unsigned)(payload - 1));
                    kdp_dump_bytes(out, capacity, &used, p + 1, payload - 1);
                } else {
                    used = kdp_dump_append(out, capacity, used, "UNKNOWN 0x%02x",
                                           (unsigned)opcode);
                }
                break;
        }
        used = kdp_dump_append(out, capacity, used, "\n");
        offset += 1 + payload;
    }
    return used;
}

/* Full canonical dump: '# <scenario>', '# frame_bytes=<n>', '# flags=0xNN',
 * then op lines. `<n>` counts the ops only (the frame header is wire framing,
 * not display-list bytes) and `<NN>` is that header's flags byte, i.e. which
 * walk the op lines were produced by: 0x00 is the closed flag-clear walk, and
 * 0x01 declares the generated extension dialect. */
__attribute__((unused)) static size_t kdp_dump_full(char *out, size_t capacity, const uint8_t *frame, size_t length,
                            const char *scenario) {
    size_t used = 0;
    size_t ops_length =
        (length > (size_t)KDP_FRAME_HEADER_SIZE) ? (length - (size_t)KDP_FRAME_HEADER_SIZE) : 0U;
    uint8_t flags = (length > (size_t)KDP_FRAME_HDR_FLAGS) ? frame[KDP_FRAME_HDR_FLAGS] : 0U;
    used = kdp_dump_append(out, capacity, used, "# %s\n", scenario);
    used = kdp_dump_append(out, capacity, used, "# frame_bytes=%zu\n", ops_length);
    used = kdp_dump_append(out, capacity, used, "# flags=0x%02x\n", (unsigned)flags);
    used += kdp_dump_ops_only(out + used, capacity - used, frame, length);
    if (used > 0 && out[used - 1] == '\0') {
        used--;
    }
    return used;
}

#endif /* AP510_KDP_FIXTURE_DUMP_H */
