/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP mirror client: wire decoder + software renderer.
 *
 * Byte-exact by construction: the firmware's own wire definitions
 * (src/kdp_protocol.h, frozen length table) and transport implementation
 * (src/kdp_transport.c, chunk framing) are compiled into this translation
 * unit directly, never re-implemented. See docs/KDP_DESKTOP.md.
 *
 * Freestanding C11: no raylib, no platform headers, no heap. All state lives
 * in kin_mirror_t, so the desktop app and the replay tool allocate it once
 * and reuse it.
 */
#include "kin_mirror.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "kdp_protocol.h"  /* src/ - the frozen length table, shared verbatim */
#include "kdp_transport.c" /* src/ - same TU, so framing constants cannot drift */

_Static_assert(KIN_MIRROR_CANVAS_WIDTH == KDP_CANVAS_WIDTH, "mirror canvas must match the panel");
_Static_assert(KIN_MIRROR_CANVAS_HEIGHT == KDP_CANVAS_HEIGHT, "mirror canvas must match the panel");
_Static_assert(KIN_MIRROR_MAX_LODS >= KDP_LOD_MAX + 1U, "LOD table must hold every LOD level");

/* ------------------------------------------------------------------ */
/* Geometry helpers                                                    */
/* ------------------------------------------------------------------ */

static int16_t min_i16(int16_t a, int16_t b) {
    return a < b ? a : b;
}

static int16_t max_i16(int16_t a, int16_t b) {
    return a > b ? a : b;
}

/* Intersect [x0,x1) x [y0,y1) with the canvas AND the current clip rect.
 * Returns false when the intersection is empty. */
static bool clip_region(const kin_mirror_t *mirror, int *x0, int *y0, int *x1, int *y1) {
    int cx0 = mirror->clip_x;
    int cy0 = mirror->clip_y;
    int cx1 = (int)mirror->clip_x + (int)mirror->clip_w;
    int cy1 = (int)mirror->clip_y + (int)mirror->clip_h;

    if (*x0 < cx0) {
        *x0 = cx0;
    }
    if (*y0 < cy0) {
        *y0 = cy0;
    }
    if (*x1 > cx1) {
        *x1 = cx1;
    }
    if (*y1 > cy1) {
        *y1 = cy1;
    }
    if (*x0 < 0) {
        *x0 = 0;
    }
    if (*y0 < 0) {
        *y0 = 0;
    }
    if (*x1 > (int)KIN_MIRROR_CANVAS_WIDTH) {
        *x1 = (int)KIN_MIRROR_CANVAS_WIDTH;
    }
    if (*y1 > (int)KIN_MIRROR_CANVAS_HEIGHT) {
        *y1 = (int)KIN_MIRROR_CANVAS_HEIGHT;
    }
    return *x0 < *x1 && *y0 < *y1;
}

static void plot(kin_mirror_t *mirror, int x, int y, uint16_t colour) {
    mirror->working[(size_t)y * KIN_MIRROR_CANVAS_WIDTH + (size_t)x] = colour;
}

static void fill_rect(kin_mirror_t *mirror, int x0, int y0, int x1, int y1, uint16_t colour) {
    int xx0 = x0;
    int yy0 = y0;
    int xx1 = x1;
    int yy1 = y1;
    if (!clip_region(mirror, &xx0, &yy0, &xx1, &yy1)) {
        return;
    }
    for (int y = yy0; y < yy1; y++) {
        for (int x = xx0; x < xx1; x++) {
            plot(mirror, x, y, colour);
        }
    }
}

/* Rounded-rect inclusion test: inside the core rect, or within radius of the
 * rect edge where the corner circles live. `radius` is already clamped. */
static bool round_rect_contains(int x, int y, int rx, int ry, int rw, int rh, int radius) {
    int cx = x;
    int cy = y;
    if (cx < rx + radius) {
        cx = rx + radius;
    } else if (cx > rx + rw - 1 - radius) {
        cx = rx + rw - 1 - radius;
    }
    if (cy < ry + radius) {
        cy = ry + radius;
    } else if (cy > ry + rh - 1 - radius) {
        cy = ry + rh - 1 - radius;
    }
    int dx = x - cx;
    int dy = y - cy;
    return dx * dx + dy * dy <= radius * radius;
}

static void fill_round_rect(kin_mirror_t *mirror, int x0, int y0, int w, int h, int radius,
                            uint16_t colour) {
    int x1 = x0 + w;
    int y1 = y0 + h;
    int xx0 = x0;
    int yy0 = y0;
    int xx1 = x1;
    int yy1 = y1;
    if (!clip_region(mirror, &xx0, &yy0, &xx1, &yy1)) {
        return;
    }
    for (int y = yy0; y < yy1; y++) {
        for (int x = xx0; x < xx1; x++) {
            if (round_rect_contains(x, y, x0, y0, w, h, radius)) {
                plot(mirror, x, y, colour);
            }
        }
    }
}

static void fill_circle(kin_mirror_t *mirror, int cx, int cy, int64_t radius, uint16_t colour) {
    int x0 = (int)(cx - radius);
    int y0 = (int)(cy - radius);
    int x1 = (int)(cx + radius + 1);
    int y1 = (int)(cy + radius + 1);
    int xx0 = x0;
    int yy0 = y0;
    int xx1 = x1;
    int yy1 = y1;
    if (!clip_region(mirror, &xx0, &yy0, &xx1, &yy1)) {
        return;
    }
    int64_t r2 = radius * radius;
    for (int y = yy0; y < yy1; y++) {
        for (int x = xx0; x < xx1; x++) {
            int64_t dx = (int64_t)x - (int64_t)cx;
            int64_t dy = (int64_t)y - (int64_t)cy;
            if (dx * dx + dy * dy <= r2) {
                plot(mirror, x, y, colour);
            }
        }
    }
}

/*
 * Thick line, `width` pixels centred on the ideal segment. A pixel is covered
 * when 4*dist^2 <= (width-1)^2, i.e. width 1 paints exactly the segment's
 * pixels. All arithmetic is int64; cross products are clamped so the squared
 * value cannot overflow (a pixel that far out can never be covered).
 */
static void fill_line(kin_mirror_t *mirror, int64_t x0, int64_t y0, int64_t x1, int64_t y1,
                      int width, uint16_t colour) {
    int64_t dx = x1 - x0;
    int64_t dy = y1 - y0;
    int64_t len2 = dx * dx + dy * dy;
    int64_t max_d2 = ((int64_t)width - 1) * ((int64_t)width - 1) / 4;

    int minx = (int)((x0 < x1 ? x0 : x1) - width / 2 - 1);
    int maxx = (int)((x0 > x1 ? x0 : x1) + width / 2 + 2);
    int miny = (int)((y0 < y1 ? y0 : y1) - width / 2 - 1);
    int maxy = (int)((y0 > y1 ? y0 : y1) + width / 2 + 2);
    int xx0 = minx;
    int yy0 = miny;
    int xx1 = maxx;
    int yy1 = maxy;
    if (!clip_region(mirror, &xx0, &yy0, &xx1, &yy1)) {
        return;
    }

    for (int y = yy0; y < yy1; y++) {
        for (int x = xx0; x < xx1; x++) {
            int64_t px = x;
            int64_t py = y;
            int64_t cross = dx * (py - y0) - dy * (px - x0);
            int64_t d2;
            if (len2 == 0) {
                d2 = (px - x0) * (px - x0) + (py - y0) * (py - y0);
            } else if (cross > 2147483647LL || cross < -2147483647LL) {
                continue; /* too far to be covered; avoids i64 overflow */
            } else {
                int64_t along = dx * (px - x0) + dy * (py - y0);
                if (along <= 0) {
                    d2 = (px - x0) * (px - x0) + (py - y0) * (py - y0);
                } else if (along >= len2) {
                    d2 = (px - x1) * (px - x1) + (py - y1) * (py - y1);
                } else {
                    d2 = (cross * cross) / len2;
                }
            }
            if (d2 <= max_d2) {
                plot(mirror, x, y, colour);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Built-in 5x7 bitmap font (public-domain font8x5, column-major:      */
/* each byte is a column, bit 0 is the top row).                       */
/* ------------------------------------------------------------------ */

static const uint8_t k_font5x7[95][5] = {
    /* 0x20 ' ' */ {0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x21 '!' */ {0x00, 0x00, 0x5F, 0x00, 0x00},
    /* 0x22 '"' */ {0x00, 0x07, 0x00, 0x07, 0x00},
    /* 0x23 '#' */ {0x14, 0x7F, 0x14, 0x7F, 0x14},
    /* 0x24 '$' */ {0x24, 0x2A, 0x7F, 0x2A, 0x12},
    /* 0x25 '%' */ {0x23, 0x13, 0x08, 0x64, 0x62},
    /* 0x26 '&' */ {0x36, 0x49, 0x55, 0x22, 0x50},
    /* 0x27 '\'' */ {0x00, 0x05, 0x03, 0x00, 0x00},
    /* 0x28 '(' */ {0x00, 0x1C, 0x22, 0x41, 0x00},
    /* 0x29 ')' */ {0x00, 0x41, 0x22, 0x1C, 0x00},
    /* 0x2A '*' */ {0x08, 0x2A, 0x1C, 0x2A, 0x08},
    /* 0x2B '+' */ {0x08, 0x08, 0x3E, 0x08, 0x08},
    /* 0x2C ',' */ {0x00, 0x50, 0x30, 0x00, 0x00},
    /* 0x2D '-' */ {0x08, 0x08, 0x08, 0x08, 0x08},
    /* 0x2E '.' */ {0x00, 0x60, 0x60, 0x00, 0x00},
    /* 0x2F '/' */ {0x20, 0x10, 0x08, 0x04, 0x02},
    /* 0x30 '0' */ {0x3E, 0x51, 0x49, 0x45, 0x3E},
    /* 0x31 '1' */ {0x00, 0x42, 0x7F, 0x40, 0x00},
    /* 0x32 '2' */ {0x42, 0x61, 0x51, 0x49, 0x46},
    /* 0x33 '3' */ {0x21, 0x41, 0x45, 0x4B, 0x31},
    /* 0x34 '4' */ {0x18, 0x14, 0x12, 0x7F, 0x10},
    /* 0x35 '5' */ {0x27, 0x45, 0x45, 0x45, 0x39},
    /* 0x36 '6' */ {0x3C, 0x4A, 0x49, 0x49, 0x30},
    /* 0x37 '7' */ {0x01, 0x71, 0x09, 0x05, 0x03},
    /* 0x38 '8' */ {0x36, 0x49, 0x49, 0x49, 0x36},
    /* 0x39 '9' */ {0x06, 0x49, 0x49, 0x29, 0x1E},
    /* 0x3A ':' */ {0x00, 0x36, 0x36, 0x00, 0x00},
    /* 0x3B ';' */ {0x00, 0x56, 0x36, 0x00, 0x00},
    /* 0x3C '<' */ {0x00, 0x08, 0x14, 0x22, 0x41},
    /* 0x3D '=' */ {0x14, 0x14, 0x14, 0x14, 0x14},
    /* 0x3E '>' */ {0x41, 0x22, 0x14, 0x08, 0x00},
    /* 0x3F '?' */ {0x02, 0x01, 0x51, 0x09, 0x06},
    /* 0x40 '@' */ {0x32, 0x49, 0x79, 0x41, 0x3E},
    /* 0x41 'A' */ {0x7E, 0x11, 0x11, 0x11, 0x7E},
    /* 0x42 'B' */ {0x7F, 0x49, 0x49, 0x49, 0x36},
    /* 0x43 'C' */ {0x3E, 0x41, 0x41, 0x41, 0x22},
    /* 0x44 'D' */ {0x7F, 0x41, 0x41, 0x22, 0x1C},
    /* 0x45 'E' */ {0x7F, 0x49, 0x49, 0x49, 0x41},
    /* 0x46 'F' */ {0x7F, 0x09, 0x09, 0x01, 0x01},
    /* 0x47 'G' */ {0x3E, 0x41, 0x41, 0x51, 0x32},
    /* 0x48 'H' */ {0x7F, 0x08, 0x08, 0x08, 0x7F},
    /* 0x49 'I' */ {0x00, 0x41, 0x7F, 0x41, 0x00},
    /* 0x4A 'J' */ {0x20, 0x40, 0x41, 0x3F, 0x01},
    /* 0x4B 'K' */ {0x7F, 0x08, 0x14, 0x22, 0x41},
    /* 0x4C 'L' */ {0x7F, 0x40, 0x40, 0x40, 0x40},
    /* 0x4D 'M' */ {0x7F, 0x02, 0x0C, 0x02, 0x7F},
    /* 0x4E 'N' */ {0x7F, 0x04, 0x08, 0x10, 0x7F},
    /* 0x4F 'O' */ {0x3E, 0x41, 0x41, 0x41, 0x3E},
    /* 0x50 'P' */ {0x7F, 0x09, 0x09, 0x09, 0x06},
    /* 0x51 'Q' */ {0x3E, 0x41, 0x51, 0x21, 0x5E},
    /* 0x52 'R' */ {0x7F, 0x09, 0x19, 0x29, 0x46},
    /* 0x53 'S' */ {0x46, 0x49, 0x49, 0x49, 0x31},
    /* 0x54 'T' */ {0x01, 0x01, 0x7F, 0x01, 0x01},
    /* 0x55 'U' */ {0x3F, 0x40, 0x40, 0x40, 0x3F},
    /* 0x56 'V' */ {0x1F, 0x20, 0x40, 0x20, 0x1F},
    /* 0x57 'W' */ {0x3F, 0x40, 0x38, 0x40, 0x3F},
    /* 0x58 'X' */ {0x63, 0x14, 0x08, 0x14, 0x63},
    /* 0x59 'Y' */ {0x07, 0x08, 0x70, 0x08, 0x07},
    /* 0x5A 'Z' */ {0x61, 0x51, 0x49, 0x45, 0x43},
    /* 0x5B '[' */ {0x00, 0x7F, 0x41, 0x41, 0x00},
    /* 0x5C '\\' */ {0x02, 0x04, 0x08, 0x10, 0x20},
    /* 0x5D ']' */ {0x00, 0x41, 0x41, 0x7F, 0x00},
    /* 0x5E '^' */ {0x04, 0x02, 0x01, 0x02, 0x04},
    /* 0x5F '_' */ {0x40, 0x40, 0x40, 0x40, 0x40},
    /* 0x60 '`' */ {0x00, 0x01, 0x02, 0x04, 0x00},
    /* 0x61 'a' */ {0x20, 0x54, 0x54, 0x54, 0x78},
    /* 0x62 'b' */ {0x7F, 0x48, 0x44, 0x44, 0x38},
    /* 0x63 'c' */ {0x38, 0x44, 0x44, 0x44, 0x20},
    /* 0x64 'd' */ {0x38, 0x44, 0x44, 0x48, 0x7F},
    /* 0x65 'e' */ {0x38, 0x54, 0x54, 0x54, 0x18},
    /* 0x66 'f' */ {0x08, 0x7E, 0x09, 0x01, 0x02},
    /* 0x67 'g' */ {0x0C, 0x52, 0x52, 0x52, 0x3E},
    /* 0x68 'h' */ {0x7F, 0x08, 0x04, 0x04, 0x78},
    /* 0x69 'i' */ {0x00, 0x44, 0x7D, 0x40, 0x00},
    /* 0x6A 'j' */ {0x20, 0x40, 0x44, 0x3D, 0x00},
    /* 0x6B 'k' */ {0x7F, 0x10, 0x28, 0x44, 0x00},
    /* 0x6C 'l' */ {0x00, 0x41, 0x7F, 0x40, 0x00},
    /* 0x6D 'm' */ {0x7C, 0x04, 0x18, 0x04, 0x78},
    /* 0x6E 'n' */ {0x7C, 0x08, 0x04, 0x04, 0x78},
    /* 0x6F 'o' */ {0x38, 0x44, 0x44, 0x44, 0x38},
    /* 0x70 'p' */ {0x7C, 0x14, 0x14, 0x14, 0x08},
    /* 0x71 'q' */ {0x08, 0x14, 0x14, 0x18, 0x7C},
    /* 0x72 'r' */ {0x7C, 0x08, 0x04, 0x04, 0x08},
    /* 0x73 's' */ {0x48, 0x54, 0x54, 0x54, 0x20},
    /* 0x74 't' */ {0x04, 0x3F, 0x44, 0x40, 0x20},
    /* 0x75 'u' */ {0x3C, 0x40, 0x40, 0x20, 0x7C},
    /* 0x76 'v' */ {0x1C, 0x20, 0x40, 0x20, 0x1C},
    /* 0x77 'w' */ {0x3C, 0x40, 0x30, 0x40, 0x3C},
    /* 0x78 'x' */ {0x44, 0x28, 0x10, 0x28, 0x44},
    /* 0x79 'y' */ {0x0C, 0x50, 0x50, 0x50, 0x3C},
    /* 0x7A 'z' */ {0x44, 0x64, 0x54, 0x4C, 0x44},
    /* 0x7B '{' */ {0x00, 0x08, 0x36, 0x41, 0x00},
    /* 0x7C '|' */ {0x00, 0x00, 0x7F, 0x00, 0x00},
    /* 0x7D '}' */ {0x00, 0x41, 0x36, 0x08, 0x00},
    /* 0x7E '~' */ {0x08, 0x04, 0x08, 0x10, 0x08},
};

/* Draw one byte of UTF-8. Bytes in 0x20..0x7E paint the glyph; everything
 * else (including multi-byte sequences) paints the U+FFFD substitute: a
 * solid 3x7 block. */
static void draw_text_byte(kin_mirror_t *mirror, int x, int y, int scale, uint8_t byte,
                           uint16_t colour) {
    if (byte < 0x20U || byte > 0x7EU) {
        fill_rect(mirror, x, y, x + 3 * scale, y + 7 * scale, colour);
        return;
    }
    const uint8_t *glyph = k_font5x7[byte - 0x20U];
    for (int col = 0; col < 5; col++) {
        for (int row = 0; row < 7; row++) {
            if ((glyph[col] >> row) & 1U) {
                fill_rect(mirror, x + col * scale, y + row * scale, x + (col + 1) * scale,
                          y + (row + 1) * scale, colour);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Pool allocator (block list inside the resource pool, no malloc)     */
/* ------------------------------------------------------------------ */

#define KIN_MIRROR_POOL_HEADER 8U

static uint8_t *pool_bytes(kin_mirror_t *mirror) {
    return (uint8_t *)mirror->pool;
}

/* First-fit allocation. Returns the 8-aligned payload offset, or 0 if the
 * pool cannot satisfy the request. `bytes` is the payload size. The free
 * list is a chain of block headers inside the pool; UINT32_MAX ends the
 * chain (offsets are pool-relative, so 0 is a perfectly good block address
 * and cannot double as the terminator).
 *
 * A block larger than the request is SPLIT: the tail stays on the free list
 * so the pool can hold several LODs at once. That is what progressive images
 * need — LOD escalation keeps the committed LOD resident while the next LOD
 * streams in, so a pool that only ever yields one block would silently fail
 * every DECLARE after the first. */
static uint32_t pool_alloc(kin_mirror_t *mirror, uint32_t bytes) {
    uint32_t need = (bytes + 7U) & ~7U;
    uint8_t *pool = pool_bytes(mirror);
    uint32_t prev = UINT32_MAX;
    uint32_t cur = mirror->pool_free_head;
    while (cur != UINT32_MAX) {
        uint32_t size;
        uint32_t next;
        memcpy(&size, &pool[cur], sizeof(size));
        memcpy(&next, &pool[cur + 4U], sizeof(next));
        if (size >= need) {
            /* Leave the remainder free when it can hold another header plus
             * at least 8 payload bytes; otherwise the whole block goes. */
            if (size >= need + KIN_MIRROR_POOL_HEADER + 8U) {
                uint32_t tail = cur + KIN_MIRROR_POOL_HEADER + need;
                uint32_t tail_size = size - need - KIN_MIRROR_POOL_HEADER;
                memcpy(&pool[tail], &tail_size, sizeof(tail_size));
                memcpy(&pool[tail + 4U], &next, sizeof(next));
                next = tail;
            }
            if (prev == UINT32_MAX) {
                mirror->pool_free_head = next;
            } else {
                memcpy(&pool[prev + 4U], &next, sizeof(next));
            }
            return cur + KIN_MIRROR_POOL_HEADER;
        }
        prev = cur;
        cur = next;
    }
    return 0U;
}

static void pool_free(kin_mirror_t *mirror, uint32_t offset) {
    if (offset == 0U) {
        return;
    }
    uint8_t *pool = pool_bytes(mirror);
    uint32_t block = offset - KIN_MIRROR_POOL_HEADER;
    memcpy(&pool[block + 4U], &mirror->pool_free_head, sizeof(mirror->pool_free_head));
    mirror->pool_free_head = block;
}

static void pool_init(kin_mirror_t *mirror) {
    uint8_t *pool = pool_bytes(mirror);
    uint32_t total = (uint32_t)(sizeof(mirror->pool) - KIN_MIRROR_POOL_HEADER);
    uint32_t size = total & ~7U; /* keep every block 8-aligned */
    memcpy(&pool[0], &size, sizeof(size));
    uint32_t end = UINT32_MAX;
    memcpy(&pool[4], &end, sizeof(end));
    mirror->pool_free_head = 0U; /* one free block covering the whole pool */
}

/* ------------------------------------------------------------------ */
/* Resources                                                           */
/* ------------------------------------------------------------------ */

static kin_mirror_resource_t *find_resource(kin_mirror_t *mirror, uint16_t res) {
    for (size_t i = 0U; i < KIN_MIRROR_MAX_RESOURCES; i++) {
        kin_mirror_resource_t *r = &mirror->resources[i];
        if (r->in_use && i == res) {
            return r;
        }
        if (!r->in_use && i == res) {
            r->in_use = true;
            memset(r->lods, 0, sizeof(r->lods));
            return r;
        }
    }
    return NULL; /* resource id beyond the table */
}

static void resource_clear_lod(kin_mirror_t *mirror, kin_mirror_lod_t *lod) {
    pool_free(mirror, lod->pool_offset);
    memset(lod, 0, sizeof(*lod));
}

/* ------------------------------------------------------------------ */
/* Op log                                                              */
/* ------------------------------------------------------------------ */

static kin_mirror_op_t *op_begin(kin_mirror_t *mirror, uint8_t opcode, const char *name,
                                 size_t payload_bytes) {
    if (mirror->op_count >= KIN_MIRROR_MAX_FRAME_OPS) {
        return NULL;
    }
    kin_mirror_op_t *op = &mirror->ops[mirror->op_count++];
    memset(op, 0, sizeof(*op));
    op->opcode = opcode;
    op->name = name;
    op->payload_bytes = payload_bytes;
    return op;
}

static void op_int(kin_mirror_op_t *op, const char *name, int64_t value) {
    if (op->nfields >= KIN_MIRROR_MAX_FIELD_COUNT) {
        return;
    }
    kin_mirror_field_t *f = &op->fields[op->nfields++];
    f->name = name;
    f->kind = KIN_MIRROR_FIELD_INT;
    f->value_int = value;
}

static void op_bytes(kin_mirror_op_t *op, const char *name, const uint8_t *bytes, size_t len) {
    if (op->nfields >= KIN_MIRROR_MAX_FIELD_COUNT) {
        return;
    }
    kin_mirror_field_t *f = &op->fields[op->nfields++];
    f->name = name;
    f->kind = KIN_MIRROR_FIELD_STR;
    f->value_bytes = bytes;
    f->value_len = len;
}

static void op_data(kin_mirror_op_t *op, const char *name, const uint8_t *bytes, size_t len) {
    if (op->nfields >= KIN_MIRROR_MAX_FIELD_COUNT) {
        return;
    }
    kin_mirror_field_t *f = &op->fields[op->nfields++];
    f->name = name;
    f->kind = KIN_MIRROR_FIELD_DATA;
    f->value_bytes = bytes;
    f->value_len = len;
}

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static int16_t rd_i16(const uint8_t *p) {
    return (int16_t)rd_u16(p);
}

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)rd_u16(p) | ((uint32_t)rd_u16(p + 2) << 16);
}

/* ------------------------------------------------------------------ */
/* IEEE CRC32 (polynomial 0xEDB88320), for RES_COMMIT verification.    */
/* ------------------------------------------------------------------ */

static uint32_t crc32_ieee(const uint8_t *data, size_t length, uint32_t seed) {
    uint32_t crc = seed ^ 0xFFFFFFFFU;
    for (size_t i = 0U; i < length; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

/* ------------------------------------------------------------------ */
/* Decode + render a complete frame payload                            */
/* ------------------------------------------------------------------ */

static const char *event_name(kin_mirror_event_t event) {
    switch (event) {
    case KIN_MIRROR_EVENT_FRAME_RENDERED:
        return "RENDERED";
    case KIN_MIRROR_EVENT_FRAME_INCOMPLETE:
        return "INCOMPLETE";
    case KIN_MIRROR_EVENT_FRAME_DECODE_ERR:
        return "DECODE_ERR";
    case KIN_MIRROR_EVENT_FRAME_TOO_COMPLEX:
        return "TOO_COMPLEX";
    case KIN_MIRROR_EVENT_STALE_DROPPED:
        return "STALE_DROPPED";
    case KIN_MIRROR_EVENT_BAD_INPUT:
        return "BAD_INPUT";
    default:
        return "NONE";
    }
}

static kin_mirror_event_t decode_frame(kin_mirror_t *mirror, const uint8_t *frame, size_t length) {
    size_t off = 0U;
    bool ended = false;
    bool decode_error = false;
    bool too_complex = false;

    /* A new frame draws on top of the last presented one. */
    memcpy(mirror->working, mirror->presented, sizeof(mirror->working));
    mirror->clip_x = 0;
    mirror->clip_y = 0;
    mirror->clip_w = KIN_MIRROR_CANVAS_WIDTH;
    mirror->clip_h = KIN_MIRROR_CANVAS_HEIGHT;

    mirror->op_count = 0U;
    mirror->decoded_payload_bytes = 0U;
    mirror->frame_bytes = length;

    while (off < length) {
        uint8_t opcode = frame[off];
        size_t payload_bytes;
        size_t consumed;
        kin_mirror_op_t *op;

        if (mirror->op_count >= KIN_MIRROR_MAX_FRAME_OPS) {
            too_complex = true;
            break;
        }
        if (!kdp_op_payload_length(opcode, frame + off + 1U, length - off - 1U,
                                   &payload_bytes)) {
            decode_error = true;
            break;
        }
        consumed = 1U + payload_bytes;
        if (consumed > length - off) {
            decode_error = true; /* declared payload overruns the frame */
            break;
        }

        op = op_begin(mirror, opcode, NULL, payload_bytes);
        if (op == NULL) {
            too_complex = true;
            break;
        }
        mirror->stats.ops_decoded++;
        mirror->decoded_payload_bytes += payload_bytes;

        switch (opcode) {
        case KDP_OP_END_FRAME:
            op->name = "END_FRAME";
            ended = true;
            break;
        case KDP_OP_CLEAR: {
            uint16_t colour = rd_u16(frame + off + 1U);
            op->name = "CLEAR";
            op_int(op, "colour", colour);
            for (size_t i = 0U; i < KIN_MIRROR_CANVAS_PIXELS; i++) {
                mirror->working[i] = colour;
            }
            break;
        }
        case KDP_OP_RECT: {
            int16_t x = rd_i16(frame + off + 1U);
            int16_t y = rd_i16(frame + off + 3U);
            uint16_t w = rd_u16(frame + off + 5U);
            uint16_t h = rd_u16(frame + off + 7U);
            uint16_t colour = rd_u16(frame + off + 9U);
            op->name = "RECT";
            op_int(op, "x", x);
            op_int(op, "y", y);
            op_int(op, "w", w);
            op_int(op, "h", h);
            op_int(op, "colour", colour);
            fill_rect(mirror, x, y, (int)x + (int)w, (int)y + (int)h, colour);
            break;
        }
        case KDP_OP_RECT_ROUND: {
            int16_t x = rd_i16(frame + off + 1U);
            int16_t y = rd_i16(frame + off + 3U);
            uint16_t w = rd_u16(frame + off + 5U);
            uint16_t h = rd_u16(frame + off + 7U);
            uint16_t colour = rd_u16(frame + off + 9U);
            uint8_t radius = frame[off + 11U];
            int r = radius;
            if (r > (int)w / 2) {
                r = (int)w / 2;
            }
            if (r > (int)h / 2) {
                r = (int)h / 2;
            }
            op->name = "RECT_ROUND";
            op_int(op, "x", x);
            op_int(op, "y", y);
            op_int(op, "w", w);
            op_int(op, "h", h);
            op_int(op, "colour", colour);
            op_int(op, "radius", radius);
            fill_round_rect(mirror, x, y, (int)w, (int)h, r, colour);
            break;
        }
        case KDP_OP_CIRCLE: {
            int16_t cx = rd_i16(frame + off + 1U);
            int16_t cy = rd_i16(frame + off + 3U);
            uint16_t r = rd_u16(frame + off + 5U);
            uint16_t colour = rd_u16(frame + off + 7U);
            op->name = "CIRCLE";
            op_int(op, "cx", cx);
            op_int(op, "cy", cy);
            op_int(op, "r", r);
            op_int(op, "colour", colour);
            fill_circle(mirror, cx, cy, r, colour);
            break;
        }
        case KDP_OP_LINE: {
            int16_t x0 = rd_i16(frame + off + 1U);
            int16_t y0 = rd_i16(frame + off + 3U);
            int16_t x1 = rd_i16(frame + off + 5U);
            int16_t y1 = rd_i16(frame + off + 7U);
            uint8_t width = frame[off + 9U];
            uint16_t colour = rd_u16(frame + off + 10U);
            op->name = "LINE";
            op_int(op, "x0", x0);
            op_int(op, "y0", y0);
            op_int(op, "x1", x1);
            op_int(op, "y1", y1);
            op_int(op, "width", width);
            op_int(op, "colour", colour);
            fill_line(mirror, x0, y0, x1, y1, width == 0U ? 1 : width, colour);
            break;
        }
        case KDP_OP_TEXT: {
            int16_t x = rd_i16(frame + off + 1U);
            int16_t y = rd_i16(frame + off + 3U);
            uint8_t font = frame[off + 5U];
            uint8_t size = frame[off + 6U];
            uint16_t colour = rd_u16(frame + off + 7U);
            uint8_t len = frame[off + 9U];
            const uint8_t *utf8 = frame + off + 10U;
            int scale = ((int)size + 3) / 7;
            if (scale < 1) {
                scale = 1;
            }
            op->name = "TEXT";
            op_int(op, "x", x);
            op_int(op, "y", y);
            op_int(op, "font", font);
            op_int(op, "size", size);
            op_int(op, "colour", colour);
            op_int(op, "bytes", len);
            op_bytes(op, "text", utf8, len);
            mirror->stats.text_runs++;
            for (int i = 0; i < len; i++) {
                draw_text_byte(mirror, x + i * 6 * scale, y, scale, utf8[i], colour);
            }
            break;
        }
        case KDP_OP_BLIT: {
            int16_t x = rd_i16(frame + off + 1U);
            int16_t y = rd_i16(frame + off + 3U);
            uint16_t w = rd_u16(frame + off + 5U);
            uint16_t h = rd_u16(frame + off + 7U);
            uint16_t res = rd_u16(frame + off + 9U);
            uint8_t alpha = frame[off + 11U];
            op->name = "BLIT";
            op_int(op, "x", x);
            op_int(op, "y", y);
            op_int(op, "w", w);
            op_int(op, "h", h);
            op_int(op, "res", res);
            op_int(op, "alpha", alpha);
            /* Blit the highest committed LOD; a miss draws nothing. */
            kin_mirror_lod_t *best = NULL;
            for (int lod = KIN_MIRROR_MAX_LODS - 1; lod >= 0; lod--) {
                kin_mirror_lod_t *candidate = NULL;
                for (size_t i = 0U; i < KIN_MIRROR_MAX_RESOURCES; i++) {
                    if (mirror->resources[i].in_use && i == res) {
                        candidate = &mirror->resources[i].lods[lod];
                        break;
                    }
                }
                if (candidate != NULL && candidate->in_use && candidate->committed) {
                    best = candidate;
                    break;
                }
            }
            if (best == NULL) {
                mirror->stats.blits_missed++;
                break;
            }
            if (best->format != KDP_RES_FMT_RGB565 && best->format != KDP_RES_FMT_RGB565A) {
                mirror->stats.blits_undecoded++;
                break;
            }
            mirror->stats.blits_drawn++;
            {
                const uint8_t *src = pool_bytes(mirror) + best->pool_offset;
                uint32_t sw = best->width;
                uint32_t sh = best->height;
                /* RGB565A: 2 bytes per pixel, then the 1-byte alpha plane. */
                uint32_t plane = sw * sh * 2U;
                int x0 = x;
                int y0 = y;
                int x1 = (int)x + (int)w;
                int y1 = (int)y + (int)h;
                if (!clip_region(mirror, &x0, &y0, &x1, &y1)) {
                    break;
                }
                for (int py = y0; py < y1; py++) {
                    for (int px = x0; px < x1; px++) {
                        uint32_t sx = ((uint32_t)(px - x) * sw) / w;
                        uint32_t sy = ((uint32_t)(py - y) * sh) / h;
                        if (sx >= sw || sy >= sh) {
                            continue;
                        }
                        uint16_t pixel = rd_u16(src + ((size_t)sy * sw + sx) * 2U);
                        unsigned int a = alpha;
                        if (best->format == KDP_RES_FMT_RGB565A) {
                            uint8_t pa = src[plane + (size_t)sy * sw + sx];
                            a = ((unsigned int)pa * (unsigned int)alpha) / 255U;
                        }
                        if (a == 0U) {
                            continue;
                        }
                        if (a == 255U) {
                            plot(mirror, px, py, pixel);
                            continue;
                        }
                        uint16_t dst = mirror->working[(size_t)py * KIN_MIRROR_CANVAS_WIDTH +
                                                       (size_t)px];
                        unsigned int dr = (dst >> 11) & 0x1FU;
                        unsigned int dg = (dst >> 5) & 0x3FU;
                        unsigned int db = dst & 0x1FU;
                        unsigned int sr = (pixel >> 11) & 0x1FU;
                        unsigned int sg = (pixel >> 5) & 0x3FU;
                        unsigned int sb = pixel & 0x1FU;
                        unsigned int r = (sr * a + dr * (255U - a)) / 255U;
                        unsigned int g = (sg * a + dg * (255U - a)) / 255U;
                        unsigned int b = (sb * a + db * (255U - a)) / 255U;
                        plot(mirror, px, py,
                             (uint16_t)((r << 11) | (g << 5) | b));
                    }
                }
            }
            break;
        }
        case KDP_OP_CLIP: {
            int16_t x = rd_i16(frame + off + 1U);
            int16_t y = rd_i16(frame + off + 3U);
            uint16_t w = rd_u16(frame + off + 5U);
            uint16_t h = rd_u16(frame + off + 7U);
            op->name = "CLIP";
            op_int(op, "x", x);
            op_int(op, "y", y);
            op_int(op, "w", w);
            op_int(op, "h", h);
            int nx0 = max_i16(mirror->clip_x, x);
            int ny0 = max_i16(mirror->clip_y, y);
            int nx1 = min_i16((int16_t)(mirror->clip_x + mirror->clip_w), (int16_t)(x + (int)w));
            int ny1 = min_i16((int16_t)(mirror->clip_y + mirror->clip_h), (int16_t)(y + (int)h));
            if (nx1 < nx0 || ny1 < ny0) {
                mirror->clip_w = 0U;
                mirror->clip_h = 0U;
            } else {
                mirror->clip_x = (int16_t)nx0;
                mirror->clip_y = (int16_t)ny0;
                mirror->clip_w = (uint16_t)(nx1 - nx0);
                mirror->clip_h = (uint16_t)(ny1 - ny0);
            }
            break;
        }
        case KDP_OP_CLIP_RESET:
            op->name = "CLIP_RESET";
            mirror->clip_x = 0;
            mirror->clip_y = 0;
            mirror->clip_w = KIN_MIRROR_CANVAS_WIDTH;
            mirror->clip_h = KIN_MIRROR_CANVAS_HEIGHT;
            break;
        case KDP_OP_RES_DECLARE: {
            uint16_t res = rd_u16(frame + off + 1U);
            uint8_t kind = frame[off + 3U];
            uint8_t lod = frame[off + 4U];
            uint16_t w = rd_u16(frame + off + 5U);
            uint16_t h = rd_u16(frame + off + 7U);
            uint8_t fmt = frame[off + 9U];
            uint32_t bytes = rd_u32(frame + off + 10U);
            op->name = "RES_DECLARE";
            op_int(op, "res", res);
            op_int(op, "kind", kind);
            op_int(op, "lod", lod);
            op_int(op, "w", w);
            op_int(op, "h", h);
            op_int(op, "fmt", fmt);
            op_int(op, "bytes", bytes);
            /* This LOD becomes the one being streamed: RES_CHUNK writes to it
             * and RES_COMMIT applies to it until the next DECLARE. */
            if (lod < KIN_MIRROR_MAX_LODS) {
                kin_mirror_resource_t *resource = find_resource(mirror, res);
                if (resource != NULL) {
                    kin_mirror_lod_t *lod_entry = &resource->lods[lod];
                    resource_clear_lod(mirror, lod_entry);
                    resource->streaming_lod = lod;
                    lod_entry->in_use = true;
                    lod_entry->pool_offset = pool_alloc(mirror, bytes);
                    lod_entry->byte_length = bytes;
                    lod_entry->kind = kind;
                    lod_entry->format = fmt;
                    lod_entry->width = w;
                    lod_entry->height = h;
                    lod_entry->lod = lod;
                    if (lod_entry->pool_offset == 0U && bytes != 0U) {
                        lod_entry->in_use = false; /* pool exhausted: LOD does not exist */
                    }
                }
            }
            break;
        }
        case KDP_OP_RES_CHUNK: {
            uint16_t res = rd_u16(frame + off + 1U);
            uint32_t offset = rd_u32(frame + off + 3U);
            uint16_t len = rd_u16(frame + off + 7U);
            const uint8_t *data = frame + off + 9U;
            op->name = "RES_CHUNK";
            op_int(op, "res", res);
            op_int(op, "offset", offset);
            op_int(op, "length", len);
            op_data(op, "data", data, len);
            /* Chunks belong to the LOD being streamed (most recently
             * declared). Writing into an already-committed LOD would corrupt
             * the image the mirror is still showing. */
            if (res < KIN_MIRROR_MAX_RESOURCES && mirror->resources[res].in_use) {
                kin_mirror_resource_t *resource = &mirror->resources[res];
                kin_mirror_lod_t *entry = &resource->lods[resource->streaming_lod];
                if (entry->in_use && entry->pool_offset != 0U && offset < entry->byte_length) {
                    size_t copy = (size_t)len;
                    uint64_t end64 = (uint64_t)offset + (uint64_t)copy;
                    if (end64 > entry->byte_length) {
                        copy = (size_t)(entry->byte_length - offset);
                    }
                    uint8_t *dst = pool_bytes(mirror) + entry->pool_offset + offset;
                    memcpy(dst, data, copy);
                    uint32_t end = offset + (uint32_t)copy;
                    if (end > entry->data_filled) {
                        entry->data_filled = end;
                    }
                }
            }
            break;
        }
        case KDP_OP_RES_COMMIT: {
            uint16_t res = rd_u16(frame + off + 1U);
            uint32_t crc = rd_u32(frame + off + 3U);
            op->name = "RES_COMMIT";
            op_int(op, "res", res);
            op_int(op, "crc32", crc);
            /* Per docs/KDP.md §4, RES_COMMIT applies to the LOD being
             * streamed, and only renders it when the data is complete AND
             * its IEEE CRC32 matches the value on the wire. */
            if (res < KIN_MIRROR_MAX_RESOURCES && mirror->resources[res].in_use) {
                kin_mirror_resource_t *resource = &mirror->resources[res];
                kin_mirror_lod_t *entry = &resource->lods[resource->streaming_lod];
                if (entry->in_use && entry->pool_offset != 0U &&
                    entry->data_filled == entry->byte_length) {
                    const uint8_t *data = pool_bytes(mirror) + entry->pool_offset;
                    uint32_t actual = crc32_ieee(data, entry->byte_length, 0U);
                    if (actual != crc) {
                        mirror->stats.crc_mismatches++;
                        break;
                    }
                    entry->crc32 = crc;
                    entry->committed = true;
                    mirror->stats.resources_committed++;
                }
            }
            break;
        }
        case KDP_OP_RES_EVICT: {
            uint16_t res = rd_u16(frame + off + 1U);
            op->name = "RES_EVICT";
            op_int(op, "res", res);
            if (res < KIN_MIRROR_MAX_RESOURCES && mirror->resources[res].in_use) {
                for (int lod = 0; lod < (int)KIN_MIRROR_MAX_LODS; lod++) {
                    resource_clear_lod(mirror, &mirror->resources[res].lods[lod]);
                }
                mirror->resources[res].streaming_lod = 0U;
                mirror->resources[res].in_use = false;
            }
            break;
        }
        case KDP_OP_FONT_FACE: {
            uint8_t font = frame[off + 1U];
            uint8_t flags = frame[off + 2U];
            uint16_t weight = rd_u16(frame + off + 3U);
            uint8_t fallback = frame[off + 5U];
            uint8_t len = frame[off + 6U];
            const uint8_t *family = frame + off + 7U;
            op->name = "FONT_FACE";
            op_int(op, "font", font);
            op_int(op, "flags", flags);
            op_int(op, "weight", weight);
            op_int(op, "fallback", fallback);
            op_bytes(op, "family", family, len);
            mirror->stats.font_faces++;
            for (size_t i = 0U; i < KIN_MIRROR_MAX_FONTS; i++) {
                kin_mirror_font_t *face = &mirror->fonts[i];
                if (face->in_use && face->font_id == font) {
                    face->in_use = false;
                    break;
                }
            }
            for (size_t i = 0U; i < KIN_MIRROR_MAX_FONTS; i++) {
                kin_mirror_font_t *face = &mirror->fonts[i];
                if (!face->in_use) {
                    face->in_use = true;
                    face->font_id = font;
                    face->flags = flags;
                    face->weight = weight;
                    face->fallback = fallback;
                    size_t family_len = len < KIN_MIRROR_FONT_FAMILY_MAX - 1U
                                            ? len
                                            : KIN_MIRROR_FONT_FAMILY_MAX - 1U;
                    memcpy(face->family, family, family_len);
                    face->family[family_len] = '\0';
                    break;
                }
            }
            break;
        }
        default:
            /* Extension range: skippable blind, logged for the op audit.
             * The canonical name is "EXT" with opcode/length/data fields
             * (matches the fixture oracles). */
            if (opcode >= (uint8_t)KDP_OP_EXTENSION_FIRST) {
                op->name = "EXT";
                op_int(op, "opcode", opcode);
                op_int(op, "length", (int64_t)(payload_bytes - 1U));
                op_data(op, "data", frame + off + 2U, payload_bytes - 1U);
                mirror->stats.ops_skipped_extension++;
            } else {
                op->name = "UNKNOWN";
            }
            break;
        }

        if (ended) {
            off += consumed;
            break;
        }
        off += consumed;
    }

    if (too_complex) {
        mirror->last_event = KIN_MIRROR_EVENT_FRAME_TOO_COMPLEX;
        mirror->stats.frames_too_complex++;
        return mirror->last_event;
    }
    if (decode_error) {
        mirror->last_event = KIN_MIRROR_EVENT_FRAME_DECODE_ERR;
        mirror->stats.frames_decode_err++;
        return mirror->last_event;
    }
    if (!ended || off != length) {
        /* No trailing END_FRAME (or bytes after it): discard the frame. */
        mirror->last_event = KIN_MIRROR_EVENT_FRAME_INCOMPLETE;
        mirror->stats.frames_incomplete++;
        return mirror->last_event;
    }

    memcpy(mirror->presented, mirror->working, sizeof(mirror->presented));
    mirror->frame_index++;
    mirror->stats.frames_presented++;
    mirror->last_event = KIN_MIRROR_EVENT_FRAME_RENDERED;
    return mirror->last_event;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void kin_mirror_init(kin_mirror_t *mirror) {
    memset(mirror, 0, sizeof(*mirror));
    mirror->frame_seq = 0xFFU;
    mirror->last_completed_seq = -1;
    pool_init(mirror);
    mirror->clip_w = KIN_MIRROR_CANVAS_WIDTH;
    mirror->clip_h = KIN_MIRROR_CANVAS_HEIGHT;
}

kin_mirror_event_t kin_mirror_feed_chunk(kin_mirror_t *mirror, const uint8_t *chunk,
                                         size_t length) {
    uint8_t seq;
    uint8_t index;
    uint8_t count;
    uint8_t flags;
    const uint8_t *payload;
    size_t payload_length;

    if (mirror == NULL) {
        return KIN_MIRROR_EVENT_BAD_INPUT;
    }
    mirror->last_event = KIN_MIRROR_EVENT_NONE;
    mirror->stats.chunks_received++;
    if (chunk == NULL || length < KDP_CHUNK_HEADER_SIZE) {
        mirror->stats.bad_inputs++;
        mirror->last_event = KIN_MIRROR_EVENT_BAD_INPUT;
        return mirror->last_event;
    }

    seq = chunk[0];
    index = chunk[1];
    count = chunk[2];
    flags = chunk[3];
    payload = chunk + KDP_CHUNK_HEADER_SIZE;
    payload_length = length - KDP_CHUNK_HEADER_SIZE;

    if (count == 0U || index >= count) {
        mirror->stats.bad_inputs++;
        mirror->last_event = KIN_MIRROR_EVENT_BAD_INPUT;
        return mirror->last_event;
    }

    /* A chunk whose seq is not newer than the last completed frame is a
     * late piece of a superseded frame. It is FINAL-flagged on the wire, so
     * starting a partial from it would render a torn frame; reject it. */
    if (mirror->last_completed_seq >= 0 && (int)seq <= mirror->last_completed_seq) {
        mirror->stats.stale_dropped++;
        mirror->last_event = KIN_MIRROR_EVENT_STALE_DROPPED;
        return mirror->last_event;
    }

    if (!mirror->frame_pending || seq != mirror->frame_seq) {
        /* A new frame supersedes any partial one - the drop-stale rule. */
        if (mirror->frame_pending) {
            mirror->stats.stale_dropped++;
            mirror->last_event = KIN_MIRROR_EVENT_STALE_DROPPED;
        }
        mirror->frame_pending = true;
        mirror->frame_gapped = (index != 0U);
        mirror->frame_seq = seq;
        mirror->frame_length = 0U;
        mirror->next_chunk_index = index;
        mirror->chunk_count = count;
    }

    if (index < mirror->next_chunk_index) {
        return mirror->last_event; /* duplicate chunk: ignore */
    }
    if (index > mirror->next_chunk_index) {
        mirror->frame_gapped = true; /* a lost chunk: frame can never complete */
        return mirror->last_event;
    }
    if (payload_length > sizeof(mirror->frame_buffer) - mirror->frame_length) {
        mirror->frame_pending = false;
        mirror->stats.bad_inputs++;
        mirror->last_event = KIN_MIRROR_EVENT_BAD_INPUT;
        return mirror->last_event;
    }

    memcpy(&mirror->frame_buffer[mirror->frame_length], payload, payload_length);
    mirror->frame_length += payload_length;
    mirror->next_chunk_index = index + 1U;

    if ((flags & KDP_CHUNK_FLAG_FINAL) == 0U) {
        return mirror->last_event;
    }

    mirror->frame_pending = false;
    mirror->last_completed_seq = (int)seq;
    if (mirror->frame_gapped || mirror->next_chunk_index != mirror->chunk_count) {
        mirror->stats.frames_incomplete++;
        mirror->last_event = KIN_MIRROR_EVENT_FRAME_INCOMPLETE;
        return mirror->last_event;
    }
    return decode_frame(mirror, mirror->frame_buffer, mirror->frame_length);
}

kin_mirror_event_t kin_mirror_feed_frame(kin_mirror_t *mirror, const uint8_t *frame,
                                         size_t length) {
    if (mirror == NULL) {
        return KIN_MIRROR_EVENT_BAD_INPUT;
    }
    mirror->last_event = KIN_MIRROR_EVENT_NONE;
    if (frame == NULL || length == 0U || length > sizeof(mirror->frame_buffer)) {
        mirror->stats.bad_inputs++;
        mirror->last_event = KIN_MIRROR_EVENT_BAD_INPUT;
        return mirror->last_event;
    }
    /* Copy so the op log's STR/DATA fields can point into frame_buffer. */
    memcpy(mirror->frame_buffer, frame, length);
    return decode_frame(mirror, mirror->frame_buffer, length);
}

const uint16_t *kin_mirror_canvas(const kin_mirror_t *mirror) {
    return mirror == NULL ? NULL : mirror->presented;
}

const kin_mirror_stats_t *kin_mirror_stats(const kin_mirror_t *mirror) {
    return mirror == NULL ? NULL : &mirror->stats;
}

uint64_t kin_mirror_frame_index(const kin_mirror_t *mirror) {
    return mirror == NULL ? 0U : mirror->frame_index;
}

size_t kin_mirror_sizeof(void) {
    return sizeof(kin_mirror_t);
}

/* ------------------------------------------------------------------ */
/* JSON dump                                                           */
/* ------------------------------------------------------------------ */

static void json_append(char **cursor, char *end, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (*cursor < end) {
        int written = vsnprintf(*cursor, (size_t)(end - *cursor), fmt, ap);
        if (written > 0) {
            *cursor += written;
        }
    }
    va_end(ap);
}

/* Escape raw bytes as JSON string content. Output is pure ASCII: bytes in
 * 0x20..0x7E pass through (quote/backslash escaped), everything else becomes
 * \u00XX, so the dump is valid JSON regardless of the text encoding. */
static void json_string_escape(char **cursor, char *end, const uint8_t *bytes, size_t length) {
    const char *hex = "0123456789abcdef";
    for (size_t i = 0U; i < length; i++) {
        uint8_t b = bytes[i];
        if (b == '"') {
            json_append(cursor, end, "\\\"");
        } else if (b == '\\') {
            json_append(cursor, end, "\\\\");
        } else if (b >= 0x20U && b <= 0x7EU) {
            json_append(cursor, end, "%c", (char)b);
        } else {
            /* One byte becomes \u00XX (the JSON escape for a latin-1 code
             * unit); the digit order is 0,0,hi,lo. */
            json_append(cursor, end, "\\u00%c%c", hex[(b >> 4) & 0xFU], hex[b & 0xFU]);
        }
    }
}

static void json_field_value(char **cursor, char *end, const kin_mirror_field_t *field) {
    switch (field->kind) {
    case KIN_MIRROR_FIELD_INT:
        json_append(cursor, end, "%lld", (long long)field->value_int);
        break;
    case KIN_MIRROR_FIELD_STR:
        json_append(cursor, end, "\"");
        json_string_escape(cursor, end, field->value_bytes, field->value_len);
        json_append(cursor, end, "\"");
        break;
    case KIN_MIRROR_FIELD_DATA: {
        const char *hex = "0123456789abcdef";
        json_append(cursor, end, "\"");
        for (size_t i = 0U; i < field->value_len; i++) {
            json_append(cursor, end, "%c%c", hex[field->value_bytes[i] >> 4],
                        hex[field->value_bytes[i] & 0xFU]);
        }
        json_append(cursor, end, "\"");
        break;
    }
    }
}

size_t kin_mirror_ops_to_json(const kin_mirror_t *mirror, char *buffer, size_t capacity) {
    char *cursor = buffer;
    char *end = buffer + capacity;

    if (mirror == NULL || buffer == NULL || capacity == 0U) {
        return 0U;
    }

    json_append(&cursor, end, "{\"frame\":%llu,\"presented\":%s,\"event\":\"%s\","
                              "\"decoded_payload_bytes\":%llu,\"frame_bytes\":%llu,\"ops\":[",
                (unsigned long long)mirror->frame_index,
                mirror->last_event == KIN_MIRROR_EVENT_FRAME_RENDERED ? "true" : "false",
                event_name(mirror->last_event), (unsigned long long)mirror->decoded_payload_bytes,
                (unsigned long long)mirror->frame_bytes);
    for (size_t i = 0U; i < mirror->op_count; i++) {
        const kin_mirror_op_t *op = &mirror->ops[i];
        if (i != 0U) {
            json_append(&cursor, end, ",");
        }
        json_append(&cursor, end, "{\"op\":%u,\"name\":\"%s\",\"payload_bytes\":%llu,\"fields\":{",
                    op->opcode, op->name == NULL ? "?" : op->name,
                    (unsigned long long)op->payload_bytes);
        for (size_t f = 0U; f < op->nfields; f++) {
            if (f != 0U) {
                json_append(&cursor, end, ",");
            }
            json_append(&cursor, end, "\"%s\":", op->fields[f].name);
            json_field_value(&cursor, end, &op->fields[f]);
        }
        json_append(&cursor, end, "}}");
    }
    json_append(&cursor, end, "]}");
    if (cursor >= end) {
        cursor = end - 1U;
    }
    *cursor = '\0';
    return (size_t)(cursor - buffer);
}
