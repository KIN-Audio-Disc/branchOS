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
 *   - tests/test_kdp_fixtures.c uses kdp_dump_ops_only() to re-walk
 *     reassembled frames and compare byte-for-byte against those dumps,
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

/* Renders every op line of `frame` (no leading '#' lines). Returns the
 * number of bytes written; the buffer is always NUL-terminated. */
__attribute__((unused)) static size_t kdp_dump_ops_only(char *out, size_t capacity, const uint8_t *frame, size_t length) {
    size_t used = 0;
    size_t offset = 0;

    while (offset < length) {
        uint8_t opcode = frame[offset];
        size_t payload = 0;

        if (!kdp_op_payload_length(opcode, frame + offset + 1, length - offset - 1, &payload)) {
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
            case KDP_OP_FILL_RECT:
                used = kdp_dump_append(out, capacity, used,
                                       "RECT x=%d y=%d w=%u h=%u colour=%u",
                                       (int)(int16_t)(p[0] | (p[1] << 8)),
                                       (int)(int16_t)(p[2] | (p[3] << 8)),
                                       (unsigned)(p[4] | (p[5] << 8)),
                                       (unsigned)(p[6] | (p[7] << 8)),
                                       (unsigned)(p[8] | (p[9] << 8)));
                break;
            case KDP_OP_ROUND_RECT:
                used = kdp_dump_append(out, capacity, used,
                                       "RECT_ROUND x=%d y=%d w=%u h=%u colour=%u radius=%u",
                                       (int)(int16_t)(p[0] | (p[1] << 8)),
                                       (int)(int16_t)(p[2] | (p[3] << 8)),
                                       (unsigned)(p[4] | (p[5] << 8)),
                                       (unsigned)(p[6] | (p[7] << 8)),
                                       (unsigned)(p[8] | (p[9] << 8)), (unsigned)p[10]);
                break;
            case KDP_OP_CIRCLE:
                used = kdp_dump_append(out, capacity, used, "CIRCLE cx=%d cy=%d r=%u colour=%u",
                                       (int)(int16_t)(p[0] | (p[1] << 8)),
                                       (int)(int16_t)(p[2] | (p[3] << 8)),
                                       (unsigned)(p[4] | (p[5] << 8)),
                                       (unsigned)(p[6] | (p[7] << 8)));
                break;
            case KDP_OP_LINE:
                used = kdp_dump_append(out, capacity, used,
                                       "LINE x0=%d y0=%d x1=%d y1=%d width=%u colour=%u",
                                       (int)(int16_t)(p[0] | (p[1] << 8)),
                                       (int)(int16_t)(p[2] | (p[3] << 8)),
                                       (int)(int16_t)(p[4] | (p[5] << 8)),
                                       (int)(int16_t)(p[6] | (p[7] << 8)), (unsigned)p[8],
                                       (unsigned)(p[9] | (p[10] << 8)));
                break;
            case KDP_OP_TEXT:
                used = kdp_dump_append(out, capacity, used,
                                       "TEXT x=%d y=%d font=%u size=%u colour=%u bytes=%u text=",
                                       (int)(int16_t)(p[0] | (p[1] << 8)),
                                       (int)(int16_t)(p[2] | (p[3] << 8)), (unsigned)p[4],
                                       (unsigned)p[5], (unsigned)(p[6] | (p[7] << 8)),
                                       (unsigned)p[8]);
                kdp_dump_text(out, capacity, &used, p + 9, p[8]);
                break;
            case KDP_OP_BLIT:
                used = kdp_dump_append(out, capacity, used,
                                       "BLIT x=%d y=%d w=%u h=%u res=%u alpha=%u",
                                       (int)(int16_t)(p[0] | (p[1] << 8)),
                                       (int)(int16_t)(p[2] | (p[3] << 8)),
                                       (unsigned)(p[4] | (p[5] << 8)),
                                       (unsigned)(p[6] | (p[7] << 8)),
                                       (unsigned)(p[8] | (p[9] << 8)), (unsigned)p[10]);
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

/* Full canonical dump: '# <scenario>', '# frame_bytes=<n>', then op lines. */
__attribute__((unused)) static size_t kdp_dump_full(char *out, size_t capacity, const uint8_t *frame, size_t length,
                            const char *scenario) {
    size_t used = 0;
    used = kdp_dump_append(out, capacity, used, "# %s\n", scenario);
    used = kdp_dump_append(out, capacity, used, "# frame_bytes=%zu\n", length);
    used += kdp_dump_ops_only(out + used, capacity - used, frame, length);
    if (used > 0 && out[used - 1] == '\0') {
        used--;
    }
    return used;
}

#endif /* AP510_KDP_FIXTURE_DUMP_H */
