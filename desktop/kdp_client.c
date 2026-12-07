/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP mirror client runtime implementation (desktop/kdp_client.h).
 *
 * Freestanding C11: transport reassembly over the v2 6-byte chunk header,
 * checkpoint/resync recovery, retained objects, the clip/blend/transform
 * state, a software rasteriser, and the uplink encoder.
 *
 * Pixel semantics are the GROUND TRUTH of the committed golden PPMs
 * (tests/fixtures/kdp_v4/golden), which implement the
 * Gyrfalcon §4 contract (docs/GYRFALCON.md):
 *   * 16.16 fixed-point transform applied to primitive GEOMETRY with
 *     round-half-up (`x' = (m00*x + m01*y + m02 + 0x8000) >> 16`); at wire v8
 *     a TEXT run's anchor and glyph origins are mapped by the same matrix and
 *     a uniform scale sizes its cells. Clip is device-space and never
 *     transformed.
 *   * Ellipse/rounded rect: integer midpoint at the doubled pixel center,
 *     `(2px+1-2cx)^2 + (2py+1-2cy)^2 <= 4r^2` (a circle is rx == ry).
 *   * Line: integer Bresenham (both endpoints); thickness draws the v8
 *     style.stroke_weight parallel lines at perpendicular offsets
 *     `-(w-1)/2 .. w/2` with unit
 *     step `(-dy, dx)/gcd(|dx|,|dy|)`; zero length draws one pixel.
 *   * Triangle: fixed-point edge functions at the doubled pixel center;
 *     CCW winding (vertices swapped if needed), inside iff all three edge
 *     values >= 0; zero area draws nothing.
 *   * Gradients cover the current clip region. Linear: integer projection
 *     onto the axis, value = clamp(t,0,1)*255 (axis length 0 => 255). Radial:
 *     value = isqrt((d^2*255^2)/r^2) at the doubled pixel center, 255 beyond
 *     r. Stops interpolate per RGB565 channel (5/6/5) in 16.16 with
 *     round-half-up.
 *   * TEXT: glyphs from the committed GLYPH_ATLAS (res == font_id); the glyph
 *     FACE is style.fill masked by the atlas alpha plane and the BAND is
 *     style.text. No atlas => the v1 5x7 substitute face (fallback, no golden
 *     coverage). TEXT_SHADOW is state from 0xD5, never a text payload field.
 *   * BLIT: nearest-neighbour `sx = (px-x0)*src_w/dw`, effective alpha
 *     `plane_alpha*alpha/255`, skip 0 / replace 255 / else blend.
 *   * Blend: SRC (0, default) replaces ignoring alpha; SRC_OVER / SRC_IN use
 *     the truncating channel formula `dst = (src*a + dst*(255-a)) / 255`.
 *   * State (clip, style, shadow, transform) resets at the start of every frame;
 *     resources persist across frames by id. END_FRAME is a no-op (a
 *     CHECKPOINT payload concatenates frames' ops, each still carrying its
 *     own historical END_FRAME; only the final one is validated by the
 *     decoder). The round mask is NOT applied here (compositor's concern).
 */
#include "kdp_client.h"

#include <string.h>

/* ------------------------------------------------------------------ */
/* Fixed-point helpers                                                 */
/* ------------------------------------------------------------------ */

#define FX_SHIFT 16
#define FX_ONE (1LL << FX_SHIFT)
#define FX_HALF (1LL << (FX_SHIFT - 1))

#if defined(__SIZEOF_INT128__)
/* __extension__ keeps GCC's -Wpedantic -Werror gate green (ISO C has no
 * __int128); clang accepts it identically. */
__extension__ typedef __int128 kdp_i128;
static inline kdp_i128 fx_mul128(int64_t a, int64_t b) {
    return (kdp_i128)a * (kdp_i128)b;
}
#else
typedef int64_t kdp_i128;
/* Conservative fallback for compilers without 128-bit ints. */
static inline kdp_i128 fx_mul128(int64_t a, int64_t b) {
    if (a == 0 || b == 0) {
        return 0;
    }
    if ((a > 0 && b > 0 && a > INT64_MAX / b) || (a < 0 && b < 0 && a < INT64_MAX / b) ||
        (a > 0 && b < 0 && b < INT64_MIN / a) || (a < 0 && b > 0 && a < INT64_MIN / b)) {
        return (a < 0) != (b < 0) ? INT64_MIN : INT64_MAX;
    }
    return a * b;
}
#endif

static const int32_t k_identity[9] = {FX_ONE, 0, 0, 0, FX_ONE, 0, 0, 0, FX_ONE};

/* Transform one device coordinate pair, round-half-up (fixture ground truth:
 * the retired fixture generator's Rasteriser.xf). 16.16 matrix entries are int32, so
 * products with i16-sized coords fit int64 comfortably. */
static int xf_x(const int32_t *m, int x, int y) {
    kdp_i128 v = fx_mul128(m[0], x) + fx_mul128(m[1], y) + (kdp_i128)m[2];
    return (int)((v + FX_HALF) >> FX_SHIFT);
}

static int xf_y(const int32_t *m, int x, int y) {
    kdp_i128 v = fx_mul128(m[3], x) + fx_mul128(m[4], y) + (kdp_i128)m[5];
    return (int)((v + FX_HALF) >> FX_SHIFT);
}

/* Uniform scale factors (round-half-up of m00 / m11). */
static int scale_x(const int32_t *m) {
    return (int)(((kdp_i128)m[0] + FX_HALF) >> FX_SHIFT);
}

static int scale_y(const int32_t *m) {
    return (int)(((kdp_i128)m[4] + FX_HALF) >> FX_SHIFT);
}

/* Integer square root of a non-negative 64-bit value (bit-by-bit method). */
static uint64_t isqrt64(uint64_t n) {
    uint64_t r = 0U;
    uint64_t b = 1ULL << 62;
    while (b > n) {
        b >>= 2;
    }
    while (b != 0U) {
        if (n >= r + b) {
            n -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
        b >>= 2;
    }
    return r;
}

/* ------------------------------------------------------------------ */
/* Byte readers                                                        */
/* ------------------------------------------------------------------ */

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

/* IEEE CRC32 (poly 0xEDB88320), for RES_COMMIT verification. */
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
/* Pool allocator (block list inside the resource pool, no malloc)     */
/* ------------------------------------------------------------------ */

#define POOL_HEADER 8U

static uint8_t *pool_bytes(kdp_client_t *client) {
    return (uint8_t *)client->pool;
}

static uint32_t pool_alloc(kdp_client_t *client, uint32_t bytes) {
    uint32_t need = (bytes + 7U) & ~7U;
    uint8_t *pool = pool_bytes(client);
    uint32_t prev = UINT32_MAX;
    uint32_t cur = client->pool_free_head;
    while (cur != UINT32_MAX) {
        uint32_t size;
        uint32_t next;
        memcpy(&size, &pool[cur], sizeof(size));
        memcpy(&next, &pool[cur + 4U], sizeof(next));
        if (size >= need) {
            if (size >= need + POOL_HEADER + 8U) {
                uint32_t tail = cur + POOL_HEADER + need;
                uint32_t tail_size = size - need - POOL_HEADER;
                memcpy(&pool[tail], &tail_size, sizeof(tail_size));
                memcpy(&pool[tail + 4U], &next, sizeof(next));
                next = tail;
            }
            if (prev == UINT32_MAX) {
                client->pool_free_head = next;
            } else {
                memcpy(&pool[prev + 4U], &next, sizeof(next));
            }
            return cur + POOL_HEADER;
        }
        prev = cur;
        cur = next;
    }
    return 0U;
}

static void pool_free(kdp_client_t *client, uint32_t offset) {
    if (offset == 0U) {
        return;
    }
    uint8_t *pool = pool_bytes(client);
    uint32_t block = offset - POOL_HEADER;
    memcpy(&pool[block + 4U], &client->pool_free_head, sizeof(client->pool_free_head));
    client->pool_free_head = block;
}

static void pool_init(kdp_client_t *client) {
    uint8_t *pool = pool_bytes(client);
    uint32_t total = (uint32_t)(sizeof(client->pool) - POOL_HEADER);
    uint32_t size = total & ~7U;
    memcpy(&pool[0], &size, sizeof(size));
    uint32_t end = UINT32_MAX;
    memcpy(&pool[4], &end, sizeof(end));
    client->pool_free_head = 0U;
}

/* ------------------------------------------------------------------ */
/* Resources                                                           */
/* ------------------------------------------------------------------ */

static kdp_resource_t *find_resource(kdp_client_t *client, uint16_t res) {
    if (res >= KDP_MAX_RESOURCES) {
        return NULL;
    }
    kdp_resource_t *r = &client->resources[res];
    if (!r->in_use) {
        memset(r, 0, sizeof(*r));
        r->in_use = true;
    }
    return r;
}

static void resource_clear_lod(kdp_client_t *client, kdp_lod_t *lod) {
    pool_free(client, lod->pool_offset);
    memset(lod, 0, sizeof(*lod));
}

/* ------------------------------------------------------------------ */
/* Built-in 5x7 bitmap font (public-domain font8x5, column-major:      */
/* each byte is a column, bit 0 is the top row). This is the v1         */
/* substitute face used when no GLYPH_ATLAS is committed for the font   */
/* (docs/KDP.md §5 fallback chain, carried into v2).                   */
/* ------------------------------------------------------------------ */

static const uint8_t k_font5x7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x00, 0x07, 0x00, 0x07, 0x00},
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12}, {0x23, 0x13, 0x08, 0x64, 0x62},
    {0x36, 0x49, 0x55, 0x22, 0x50}, {0x00, 0x05, 0x03, 0x00, 0x00}, {0x00, 0x1C, 0x22, 0x41, 0x00},
    {0x00, 0x41, 0x22, 0x1C, 0x00}, {0x08, 0x2A, 0x1C, 0x2A, 0x08}, {0x08, 0x08, 0x3E, 0x08, 0x08},
    {0x00, 0x50, 0x30, 0x00, 0x00}, {0x00, 0x08, 0x08, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
    {0x20, 0x10, 0x08, 0x04, 0x02}, {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x00, 0x56, 0x36, 0x00, 0x00}, {0x00, 0x08, 0x14, 0x22, 0x41}, {0x14, 0x14, 0x14, 0x14, 0x14},
    {0x41, 0x22, 0x14, 0x08, 0x00}, {0x02, 0x01, 0x51, 0x09, 0x06}, {0x32, 0x49, 0x79, 0x41, 0x3E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22},
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x01, 0x01},
    {0x3E, 0x41, 0x41, 0x51, 0x32}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, {0x00, 0x41, 0x7F, 0x41, 0x00},
    {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E},
    {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01}, {0x3F, 0x40, 0x40, 0x40, 0x3F},
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}, {0x00, 0x7F, 0x41, 0x41, 0x00},
    {0x02, 0x04, 0x08, 0x10, 0x20}, {0x04, 0x02, 0x01, 0x02, 0x04}, {0x40, 0x40, 0x40, 0x40, 0x40},
    {0x00, 0x01, 0x02, 0x04, 0x00}, {0x20, 0x54, 0x54, 0x54, 0x78}, {0x7F, 0x48, 0x44, 0x44, 0x38},
    {0x38, 0x44, 0x44, 0x44, 0x20}, {0x38, 0x44, 0x44, 0x48, 0x7F}, {0x38, 0x54, 0x54, 0x54, 0x18},
    {0x08, 0x7E, 0x09, 0x01, 0x02}, {0x0C, 0x52, 0x52, 0x52, 0x3E}, {0x7F, 0x08, 0x04, 0x04, 0x78},
    {0x00, 0x44, 0x7D, 0x40, 0x00}, {0x20, 0x40, 0x44, 0x3D, 0x00}, {0x7F, 0x10, 0x28, 0x44, 0x00},
    {0x00, 0x41, 0x7F, 0x40, 0x00}, {0x7C, 0x04, 0x18, 0x04, 0x78}, {0x7C, 0x08, 0x04, 0x04, 0x78},
    {0x38, 0x44, 0x44, 0x44, 0x38}, {0x7C, 0x14, 0x14, 0x14, 0x08}, {0x08, 0x14, 0x14, 0x18, 0x7C},
    {0x7C, 0x08, 0x04, 0x04, 0x08}, {0x48, 0x54, 0x54, 0x54, 0x20}, {0x04, 0x3F, 0x44, 0x40, 0x20},
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, {0x1C, 0x20, 0x40, 0x20, 0x1C}, {0x3C, 0x40, 0x30, 0x40, 0x3C},
    {0x44, 0x28, 0x10, 0x28, 0x44}, {0x0C, 0x50, 0x50, 0x50, 0x3C}, {0x44, 0x64, 0x54, 0x4C, 0x44},
    {0x00, 0x08, 0x36, 0x41, 0x00}, {0x00, 0x00, 0x7F, 0x00, 0x00}, {0x00, 0x41, 0x36, 0x08, 0x00},
    {0x08, 0x04, 0x08, 0x10, 0x08},
};

/* ------------------------------------------------------------------ */
/* Compositing (fixture ground truth: Rasteriser.put + blend_rgb565)   */
/* ------------------------------------------------------------------ */

static void plot(kdp_client_t *client, int x, int y, uint16_t colour) {
    client->working[(size_t)y * KDP_CANVAS_WIDTH + (size_t)x] = colour;
}

static uint16_t blend_rgb565(uint16_t src, uint16_t dst, unsigned int alpha) {
    unsigned int inv = 255U - alpha;
    unsigned int sr = (src >> 11) & 0x1FU;
    unsigned int sg = (src >> 5) & 0x3FU;
    unsigned int sb = src & 0x1FU;
    unsigned int dr = (dst >> 11) & 0x1FU;
    unsigned int dg = (dst >> 5) & 0x3FU;
    unsigned int db = dst & 0x1FU;
    unsigned int r = (sr * alpha + dr * inv) / 255U;
    unsigned int g = (sg * alpha + dg * inv) / 255U;
    unsigned int b = (sb * alpha + db * inv) / 255U;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* Composite one pixel through the current clip and blend state. */
/* v8 draw ink. Geometry carries no colour: every fill reads style.fill,
 * every stroke reads style.stroke, and a text band reads style.text. The
 * RGBA bytes are packed into the panel's RGB565; alpha stays separate so
 * put_px() can apply the style's blend mode. */
static uint16_t style_fill_colour(const kdp_client_t *client) {
    return kdp_rgb565(client->style.fill_r, client->style.fill_g, client->style.fill_b);
}

static uint16_t style_stroke_colour(const kdp_client_t *client) {
    return kdp_rgb565(client->style.stroke_r, client->style.stroke_g, client->style.stroke_b);
}

static uint16_t style_text_colour(const kdp_client_t *client) {
    return kdp_rgb565(client->style.text_r, client->style.text_g, client->style.text_b);
}

static void put_px(kdp_client_t *client, int x, int y, uint16_t colour, unsigned int alpha) {
    if (x < 0 || x >= (int)KDP_CANVAS_WIDTH || y < 0 || y >= (int)KDP_CANVAS_HEIGHT) {
        return;
    }
    if (x < client->clip_x || x >= (int)client->clip_x + (int)client->clip_w ||
        y < client->clip_y || y >= (int)client->clip_y + (int)client->clip_h) {
        return;
    }
    if (client->blend_mode == KDP_BLEND_SRC) {
        plot(client, x, y, colour); /* SRC writes src ignoring alpha */
        return;
    }
    /* SRC_OVER / SRC_IN: opaque canvas, SRC_IN == SRC_OVER. */
    if (alpha <= 0U) {
        return;
    }
    if (alpha >= 255U) {
        plot(client, x, y, colour);
        return;
    }
    uint16_t dst = client->working[(size_t)y * KDP_CANVAS_WIDTH + (size_t)x];
    plot(client, x, y, blend_rgb565(colour, dst, alpha));
}

/* Doubled-pixel-center midpoint test. The v8 ELLIPSE row carries rx/ry;
 * a circle is simply rx == ry. */
static bool in_arc(int px, int py, int cx, int cy, int r) {
    int64_t dx2 = 2LL * px + 1 - 2LL * cx;
    int64_t dy2 = 2LL * py + 1 - 2LL * cy;
    int64_t r2 = 4LL * r * r;
    return dx2 * dx2 + dy2 * dy2 <= r2;
}

static bool in_ellipse(int px, int py, int cx, int cy, int rx, int ry) {
    if (rx == ry) {
        return in_arc(px, py, cx, cy, rx);
    }
    kdp_i128 dx2 = 2LL * px + 1 - 2LL * cx;
    kdp_i128 dy2 = 2LL * py + 1 - 2LL * cy;
    kdp_i128 rxs = rx;
    kdp_i128 rys = ry;
    return dx2 * dx2 * rys * rys + dy2 * dy2 * rxs * rxs <= 4 * rxs * rxs * rys * rys;
}

/* ------------------------------------------------------------------ */
/* Gradient stop interpolation (per RGB565 channel, 16.16, round-half-up) */
/* ------------------------------------------------------------------ */

static int interp_channel(int ca, int cb, int maxv, int64_t frac16) {
    int64_t delta = (int64_t)cb - ca;
    int64_t v = (int64_t)ca * 65536 + delta * frac16;
    v = (v + 32768) >> 16;
    if (v < 0) {
        v = 0;
    } else if (v > maxv) {
        v = maxv;
    }
    return (int)v;
}

static uint16_t stop_colour(const kdp_cmd_t *cmd, int value) {
    if (cmd->stop_count == 0U) {
        return 0U;
    }
    if (value <= cmd->stops[0].pos) {
        return cmd->stops[0].colour;
    }
    if (value >= cmd->stops[cmd->stop_count - 1U].pos) {
        return cmd->stops[cmd->stop_count - 1U].colour;
    }
    for (size_t i = 0U; i + 1U < cmd->stop_count; i++) {
        int p0 = cmd->stops[i].pos;
        int p1 = cmd->stops[i + 1U].pos;
        if (p0 <= value && value <= p1) {
            if (p1 == p0) {
                return cmd->stops[i].colour;
            }
            int64_t frac16 = ((int64_t)(value - p0) << 16) / (p1 - p0);
            uint16_t c0 = cmd->stops[i].colour;
            uint16_t c1 = cmd->stops[i + 1U].colour;
            int r = interp_channel((c0 >> 11) & 0x1F, (c1 >> 11) & 0x1F, 31, frac16);
            int g = interp_channel((c0 >> 5) & 0x3F, (c1 >> 5) & 0x3F, 63, frac16);
            int b = interp_channel(c0 & 0x1F, c1 & 0x1F, 31, frac16);
            return (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
    return cmd->stops[cmd->stop_count - 1U].colour;
}

/* ------------------------------------------------------------------ */
/* Primitive rasterisers (match the committed golden PPMs)             */
/* ------------------------------------------------------------------ */

static void draw_rect(kdp_client_t *client, const kdp_cmd_t *cmd) {
    const int32_t *m = client->transform;
    int x0 = xf_x(m, cmd->x0, cmd->y0);
    int y0 = xf_y(m, cmd->x0, cmd->y0);
    int x1 = xf_x(m, cmd->x0 + (int)cmd->w, cmd->y0 + (int)cmd->h);
    int y1 = xf_y(m, cmd->x0 + (int)cmd->w, cmd->y0 + (int)cmd->h);
    if (x1 < x0) {
        int t = x0;
        x0 = x1;
        x1 = t;
    }
    if (y1 < y0) {
        int t = y0;
        y0 = y1;
        y1 = t;
    }
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            put_px(client, px, py, style_fill_colour(client), client->style.fill_a);
        }
    }
}

static void draw_rect_round(kdp_client_t *client, const kdp_cmd_t *cmd) {
    const int32_t *m = client->transform;
    int x0 = xf_x(m, cmd->x0, cmd->y0);
    int y0 = xf_y(m, cmd->x0, cmd->y0);
    int x1 = xf_x(m, cmd->x0 + (int)cmd->w, cmd->y0 + (int)cmd->h);
    int y1 = xf_y(m, cmd->x0 + (int)cmd->w, cmd->y0 + (int)cmd->h);
    if (x1 < x0) {
        int t = x0;
        x0 = x1;
        x1 = t;
    }
    if (y1 < y0) {
        int t = y0;
        y0 = y1;
        y1 = t;
    }
    int sx = scale_x(m);
    int sy = scale_y(m);
    int r = cmd->radius;
    if (sx == sy) {
        r = r * sx; /* radius scales with a uniform transform */
    }
    if (r < 0) {
        r = 0;
    }
    int cx0 = x0 + r;
    int cy0 = y0 + r;
    int cx1 = x1 - 1 - r;
    int cy1 = y1 - 1 - r;
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            bool inside;
            if (px < cx0 && py < cy0) {
                inside = in_arc(px, py, cx0, cy0, r);
            } else if (px > cx1 && py < cy0) {
                inside = in_arc(px, py, cx1, cy0, r);
            } else if (px < cx0 && py > cy1) {
                inside = in_arc(px, py, cx0, cy1, r);
            } else if (px > cx1 && py > cy1) {
                inside = in_arc(px, py, cx1, cy1, r);
            } else {
                inside = true;
            }
            if (inside) {
                put_px(client, px, py, style_fill_colour(client), client->style.fill_a);
            }
        }
    }
}

static void draw_ellipse(kdp_client_t *client, const kdp_cmd_t *cmd) {
    const int32_t *m = client->transform;
    int cx = xf_x(m, cmd->cx, cmd->cy);
    int cy = xf_y(m, cmd->cx, cmd->cy);
    int sx = scale_x(m);
    int sy = scale_y(m);
    int rx = (int)cmd->rx;
    int ry = (int)cmd->ry;
    if (sx == sy) {
        rx *= sx; /* goldens exercise uniform scale only */
        ry *= sy;
    }
    if (rx < 0) {
        rx = 0;
    }
    if (ry < 0) {
        ry = 0;
    }
    int y0 = cy - ry < 0 ? 0 : cy - ry;
    int y1 = cy + ry + 1 > (int)KDP_CANVAS_HEIGHT ? (int)KDP_CANVAS_HEIGHT : cy + ry + 1;
    int x0 = cx - rx < 0 ? 0 : cx - rx;
    int x1 = cx + rx + 1 > (int)KDP_CANVAS_WIDTH ? (int)KDP_CANVAS_WIDTH : cx + rx + 1;
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            if (in_ellipse(px, py, cx, cy, rx, ry)) {
                put_px(client, px, py, style_fill_colour(client), client->style.fill_a);
            }
        }
    }
}

static int gcd_int(int a, int b) {
    if (a < 0) {
        a = -a;
    }
    if (b < 0) {
        b = -b;
    }
    while (b != 0) {
        int t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* Integer Bresenham, both endpoints plotted (fixture ground truth). */
static void bresenham_put(kdp_client_t *client, int x0, int y0, int x1, int y1, uint16_t colour) {
    int dx = x1 - x0 < 0 ? x0 - x1 : x1 - x0;
    int sx = x0 < x1 ? 1 : -1;
    int dy = -(y1 - y0 < 0 ? y0 - y1 : y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int x = x0;
    int y = y0;
    for (;;) {
        put_px(client, x, y, colour, client->style.stroke_a);
        if (x == x1 && y == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y += sy;
        }
    }
}

static void draw_line(kdp_client_t *client, const kdp_cmd_t *cmd) {
    const int32_t *m = client->transform;
    int x0 = xf_x(m, cmd->x0, cmd->y0);
    int y0 = xf_y(m, cmd->x0, cmd->y0);
    int x1 = xf_x(m, cmd->x1, cmd->y1);
    int y1 = xf_y(m, cmd->x1, cmd->y1);
    int dx = x1 - x0;
    int dy = y1 - y0;
    int g = gcd_int(dx, dy);
    if (g == 0) {
        put_px(client, x0, y0, style_stroke_colour(client),
               client->style.stroke_a); /* zero-length line */
        return;
    }
    /* Perpendicular integer unit step (-dy, dx)/g. The offset set is
     * symmetric, so the sign of the step does not affect the pixels. */
    int pxs = -(dy / g);
    int pys = dx / g;
    /* v8 has no inline line width: the stroke band is style state. */
    int width = client->style.stroke_weight < 1U ? 1 : (int)client->style.stroke_weight;
    for (int k = -((width - 1) / 2); k <= (width / 2); k++) {
        bresenham_put(client, x0 + k * pxs, y0 + k * pys, x1 + k * pxs, y1 + k * pys,
                      style_stroke_colour(client));
    }
}

static void draw_triangle(kdp_client_t *client, const kdp_cmd_t *cmd) {
    const int32_t *m = client->transform;
    int x0 = xf_x(m, cmd->x0, cmd->y0);
    int y0 = xf_y(m, cmd->x0, cmd->y0);
    int x1 = xf_x(m, cmd->x1, cmd->y1);
    int y1 = xf_y(m, cmd->x1, cmd->y1);
    int x2 = xf_x(m, cmd->x2, cmd->y2);
    int y2 = xf_y(m, cmd->x2, cmd->y2);
    int64_t area = (int64_t)(x1 - x0) * (y2 - y0) - (int64_t)(y1 - y0) * (x2 - x0);
    if (area == 0) {
        return; /* degenerate: draws nothing */
    }
    if (area < 0) {
        int t = x1;
        x1 = x2;
        x2 = t;
        t = y1;
        y1 = y2;
        y2 = t; /* swap p1/p2 for CCW */
    }
    int minx = x0 < x1 ? x0 : x1;
    minx = minx < x2 ? minx : x2;
    int maxx = x0 > x1 ? x0 : x1;
    maxx = maxx > x2 ? maxx : x2;
    int miny = y0 < y1 ? y0 : y1;
    miny = miny < y2 ? miny : y2;
    int maxy = y0 > y1 ? y0 : y1;
    maxy = maxy > y2 ? maxy : y2;
    if (minx < 0) {
        minx = 0;
    }
    if (miny < 0) {
        miny = 0;
    }
    if (maxx > (int)KDP_CANVAS_WIDTH - 1) {
        maxx = (int)KDP_CANVAS_WIDTH - 1;
    }
    if (maxy > (int)KDP_CANVAS_HEIGHT - 1) {
        maxy = (int)KDP_CANVAS_HEIGHT - 1;
    }
    for (int py = miny; py <= maxy; py++) {
        for (int px = minx; px <= maxx; px++) {
            /* Doubled pixel center: (2px+1, 2py+1); sign preserved. */
            int64_t e0 = (int64_t)(x1 - x0) * (2LL * py + 1 - 2LL * y0) -
                         (int64_t)(y1 - y0) * (2LL * px + 1 - 2LL * x0);
            int64_t e1 = (int64_t)(x2 - x1) * (2LL * py + 1 - 2LL * y1) -
                         (int64_t)(y2 - y1) * (2LL * px + 1 - 2LL * x1);
            int64_t e2 = (int64_t)(x0 - x2) * (2LL * py + 1 - 2LL * y2) -
                         (int64_t)(y0 - y2) * (2LL * px + 1 - 2LL * x2);
            if (e0 >= 0 && e1 >= 0 && e2 >= 0) {
                put_px(client, px, py, style_fill_colour(client), client->style.fill_a);
            }
        }
    }
}

static void draw_gradient_linear(kdp_client_t *client, const kdp_cmd_t *cmd) {
    const int32_t *m = client->transform;
    int x0 = xf_x(m, cmd->x0, cmd->y0);
    int y0 = xf_y(m, cmd->x0, cmd->y0);
    int x1 = xf_x(m, cmd->x1, cmd->y1);
    int y1 = xf_y(m, cmd->x1, cmd->y1);
    int vx = x1 - x0;
    int vy = y1 - y0;
    kdp_i128 den = fx_mul128(vx, vx) + fx_mul128(vy, vy);
    int cy0 = client->clip_y;
    int cy1 = (int)client->clip_y + (int)client->clip_h;
    int cx0 = client->clip_x;
    int cx1 = (int)client->clip_x + (int)client->clip_w;
    for (int py = cy0; py < cy1; py++) {
        for (int px = cx0; px < cx1; px++) {
            int value;
            if (den == 0) {
                value = 255;
            } else {
                kdp_i128 num = fx_mul128(px - x0, vx) + fx_mul128(py - y0, vy);
                if (num < 0) {
                    value = 0;
                } else if (num > den) {
                    value = 255;
                } else {
                    value = (int)((num * 255) / den);
                }
            }
            /* The pin resolves gradients once with the style fill ink's
             * alpha; the stops carry RGB565, never an alpha of their own. */
            put_px(client, px, py, stop_colour(cmd, value), client->style.fill_a);
        }
    }
}

static void draw_gradient_radial(kdp_client_t *client, const kdp_cmd_t *cmd) {
    const int32_t *m = client->transform;
    int cx = xf_x(m, cmd->cx, cmd->cy);
    int cy = xf_y(m, cmd->cx, cmd->cy);
    int r = cmd->r;
    if (r < 0) {
        r = 0;
    }
    kdp_i128 r2 = fx_mul128(2LL * r, 2LL * r);
    int cy0 = client->clip_y;
    int cy1 = (int)client->clip_y + (int)client->clip_h;
    int cx0 = client->clip_x;
    int cx1 = (int)client->clip_x + (int)client->clip_w;
    for (int py = cy0; py < cy1; py++) {
        for (int px = cx0; px < cx1; px++) {
            kdp_i128 dx2 = 2LL * px + 1 - 2LL * cx;
            kdp_i128 dy2 = 2LL * py + 1 - 2LL * cy;
            kdp_i128 d2 = dx2 * dx2 + dy2 * dy2;
            int value;
            if (r == 0 || d2 >= r2) {
                value = 255;
            } else {
                kdp_i128 v = (d2 * 65025) / r2;
                value = (int)isqrt64((uint64_t)v);
            }
            put_px(client, px, py, stop_colour(cmd, value), client->style.fill_a);
        }
    }
}

/* The committed GLYPH_ATLAS for `font` (res == font_id), or NULL. */
static const kdp_lod_t *find_atlas(kdp_client_t *client, uint16_t font) {
    if (font >= KDP_MAX_RESOURCES || !client->resources[font].in_use) {
        return NULL;
    }
    for (int lod = KDP_MAX_LODS - 1; lod >= 0; lod--) {
        const kdp_lod_t *candidate = &client->resources[font].lods[lod];
        if (candidate->in_use && candidate->committed) {
            return candidate;
        }
    }
    return NULL;
}

/* Plot one glyph cell. v8 splits the ink: the FACE is style.fill and the
 * band is style.text (LK_STYLE_TEXT_STROKE_ON + text_stroke_weight). The host
 * fallback has no MSDF band geometry, so the band is a one-cell halo; the
 * face is plotted last so it owns its own pixels. TEXT_SHADOW (0xD5) is the
 * only shadow authority — the text op carries no shadow field — and this
 * 5x7 fallback does not fabricate blur/grow pixels for it. */
static void put_glyph_px(kdp_client_t *client, int x, int y, uint16_t face, unsigned int alpha) {
    if ((client->style.mask & KDP_STYLE_TEXT_STROKE_ON) != 0U &&
        client->style.text_stroke_weight > 0U) {
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                if (dx != 0 || dy != 0) {
                    put_px(client, x + dx, y + dy, style_text_colour(client), client->style.text_a);
                }
            }
        }
    }
    if ((client->style.mask & KDP_STYLE_FILL_ON) != 0U) {
        put_px(client, x, y, face, alpha);
    }
}

/* Atlas text: glyphs from the committed atlas, tinted by the style fill ink
 * with the atlas alpha plane (fixture ground truth: Rasteriser.text). */
static void draw_text_atlas(kdp_client_t *client, const kdp_cmd_t *cmd, const kdp_lod_t *atlas) {
    if (atlas->format != KDP_RES_FMT_RGB565A) {
        return; /* the alpha plane is required for glyphs */
    }
    const int32_t *m = client->transform;
    int sx = scale_x(m);
    int sy = scale_y(m);
    int gx = xf_x(m, cmd->x0, cmd->y0);
    int gy = xf_y(m, cmd->x0, cmd->y0);
    uint32_t sw = atlas->width;
    uint32_t sh = atlas->height;
    const uint8_t *src = pool_bytes(client) + atlas->pool_offset;
    const uint8_t *alpha_plane = src + (size_t)sw * sh * 2U;
    int gw = 5 * sx;
    int gh = 7 * sy;
    for (size_t ci = 0U; ci < cmd->data_len; ci++) {
        uint8_t ch = cmd->data[ci];
        if (ch < 0x20U) {
            continue;
        }
        uint32_t idx = (uint32_t)(ch - 0x20U);
        uint32_t col0 = (idx * 5U) % sw;
        uint32_t row0 = ((idx * 5U) / sw) * 7U;
        int ox = gx + (int)ci * 6 * sx;
        for (int py = 0; py < gh; py++) {
            int dyp = sy != 0 ? py / sy : 0;
            if (dyp >= 7) {
                continue;
            }
            for (int px = 0; px < gw; px++) {
                int dxp = sx != 0 ? px / sx : 0;
                if (dxp >= 5) {
                    continue;
                }
                uint32_t ax = col0 + (uint32_t)dxp;
                uint32_t ay = row0 + (uint32_t)dyp;
                if (ax >= sw || ay >= sh) {
                    continue;
                }
                unsigned int a = alpha_plane[(size_t)ay * sw + ax];
                if (a == 0U) {
                    continue;
                }
                put_glyph_px(client, ox + px, gy + py, style_fill_colour(client), a);
            }
        }
    }
}

/* Substitute face (no committed atlas): the v1 5x7 bitmap font. This is the
 * "system face" fallback of docs/KDP.md §5; it has no golden coverage.
 *
 * The wire carries a true Q8 em; the pin's minimum is one pixel. A smaller
 * em is a counted, named skip - never silently drawn at a native size this
 * fallback has no scaling authority for.
 *
 * At wire v8 the transform state moves text too: the run anchor and each glyph
 * origin are points under the Q16 matrix, and uniform scale sizes the cells.
 * The fallback honours the point map exactly for the translation/similarity
 * cases it can rasterise without an MSDF face; a rotated cell stays axis-aligned
 * here (the same named limitation as the committed atlas path), never a silent
 * draw at the untransformed origin. */
static void draw_text_substitute(kdp_client_t *client, const kdp_cmd_t *cmd) {
    if (cmd->em_q8 < KDP_TEXT_EM_Q8_MIN) {
        client->stats.text_size_skipped++;
        return;
    }
    const int32_t *m = client->transform;
    int sx = scale_x(m);
    int sy = scale_y(m);
    if (sx <= 0 || sy <= 0) {
        return; /* a collapsed axis has no drawable glyph cell */
    }
    for (size_t i = 0U; i < cmd->data_len; i++) {
        uint8_t byte = cmd->data[i];
        int gx = xf_x(m, cmd->x0 + (int)i * 6, cmd->y0);
        int gy = xf_y(m, cmd->x0 + (int)i * 6, cmd->y0);
        if (byte < 0x20U || byte > 0x7EU) {
            for (int py = 0; py < 7 * sy; py++) {
                for (int px = 0; px < 3 * sx; px++) {
                    put_glyph_px(client, gx + px, gy + py, style_fill_colour(client),
                                 client->style.fill_a);
                }
            }
            continue;
        }
        const uint8_t *glyph = k_font5x7[byte - 0x20U];
        for (int col = 0; col < 5; col++) {
            for (int row = 0; row < 7; row++) {
                if (((glyph[col] >> row) & 1U) != 0U) {
                    for (int dy = 0; dy < sy; dy++) {
                        for (int dx = 0; dx < sx; dx++) {
                            put_glyph_px(client, gx + col * sx + dx, gy + row * sy + dy,
                                         style_fill_colour(client), client->style.fill_a);
                        }
                    }
                }
            }
        }
    }
}

static void draw_blit(kdp_client_t *client, const kdp_cmd_t *cmd) {
    /*
     * The client has no rotator and this firmware never emits one: an IMAGE
     * with angle, flags or dither set is a named, counted skip rather than an
     * upright redraw, because drawing a rotated picture unrotated is a
     * wrong-by-silence frame. Branch (2) of the row - what the device's blit
     * door emits - leaves all three zero.
     */
    if (cmd->img_angle_bam16 != 0U || cmd->img_flags != 0U || cmd->dither != 0U) {
        client->stats.blits_rotated++;
        return;
    }

    /* Highest committed LOD; a miss or a non-IMAGE draws nothing. */
    kdp_lod_t *best = NULL;
    if (cmd->res < KDP_MAX_RESOURCES && client->resources[cmd->res].in_use) {
        for (int lod = KDP_MAX_LODS - 1; lod >= 0; lod--) {
            kdp_lod_t *candidate = &client->resources[cmd->res].lods[lod];
            if (candidate->in_use && candidate->committed) {
                best = candidate;
                break;
            }
        }
    }
    if (best == NULL) {
        client->stats.blits_missed++;
        return;
    }
    if (best->kind != KDP_RES_KIND_IMAGE) {
        return; /* BLIT of a glyph atlas draws nothing */
    }
    if (best->format != KDP_RES_FMT_RGB565 && best->format != KDP_RES_FMT_RGB565A) {
        client->stats.blits_undecoded++;
        return;
    }
    client->stats.blits_drawn++;

    const int32_t *m = client->transform;
    int x0 = xf_x(m, cmd->x0, cmd->y0);
    int y0 = xf_y(m, cmd->x0, cmd->y0);
    int x1 = xf_x(m, cmd->x0 + (int)cmd->w, cmd->y0 + (int)cmd->h);
    int y1 = xf_y(m, cmd->x0 + (int)cmd->w, cmd->y0 + (int)cmd->h);
    int dw = x1 - x0;
    int dh = y1 - y0;
    if (dw <= 0 || dh <= 0) {
        return;
    }
    uint32_t sw = best->width;
    uint32_t sh = best->height;
    const uint8_t *src = pool_bytes(client) + best->pool_offset;
    const uint8_t *alpha_plane = src + (size_t)sw * sh * 2U;
    int py0 = y0 < 0 ? 0 : y0;
    int py1 = y1 > (int)KDP_CANVAS_HEIGHT ? (int)KDP_CANVAS_HEIGHT : y1;
    for (int py = py0; py < py1; py++) {
        uint32_t sy = (uint32_t)(((int64_t)(py - y0) * (int64_t)sh) / dh);
        if (sy >= sh) {
            continue;
        }
        for (int px = x0 < 0 ? 0 : x0; px < x1 && px < (int)KDP_CANVAS_WIDTH; px++) {
            uint32_t sx = (uint32_t)(((int64_t)(px - x0) * (int64_t)sw) / dw);
            if (sx >= sw) {
                continue;
            }
            size_t i = (size_t)sy * sw + sx;
            uint16_t pixel = rd_u16(src + i * 2U);
            unsigned int effective;
            if (best->format == KDP_RES_FMT_RGB565A) {
                effective = ((unsigned int)alpha_plane[i] * (unsigned int)cmd->alpha) / 255U;
            } else {
                effective = cmd->alpha;
            }
            if (effective == 0U) {
                continue;
            }
            put_px(client, px, py, pixel, effective);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Command execution                                                   */
/* ------------------------------------------------------------------ */

static void render_reset_state(kdp_client_t *client) {
    client->clip_x = 0;
    client->clip_y = 0;
    client->clip_w = KDP_CANVAS_WIDTH;
    client->clip_h = KDP_CANVAS_HEIGHT;
    /* A v8 frame always carries its own STYLE; these are the host fallback
     * defaults for a hand-encoded frame that omits it. SRC here preserves the
     * client's legacy alpha-replace behaviour for those hand-built frames. */
    memset(&client->style, 0, sizeof(client->style));
    client->style.mask = KDP_STYLE_FILL_ON;
    client->style.fill_a = 255U;
    client->style.stroke_a = 255U;
    client->style.text_a = 255U;
    client->style.stroke_weight = 1U;
    memset(&client->shadow, 0, sizeof(client->shadow));
    client->blend_mode = KDP_BLEND_SRC;
    memcpy(client->transform, k_identity, sizeof(client->transform));
}

static void handle_resource_declare(kdp_client_t *client, const kdp_cmd_t *cmd) {
    if (cmd->lod >= KDP_MAX_LODS) {
        return;
    }
    kdp_resource_t *resource = find_resource(client, cmd->res);
    if (resource == NULL) {
        return;
    }
    kdp_lod_t *lod = &resource->lods[cmd->lod];
    resource_clear_lod(client, lod);
    resource->streaming_lod = cmd->lod;
    lod->in_use = true;
    lod->pool_offset = pool_alloc(client, cmd->byte_length);
    lod->byte_length = cmd->byte_length;
    lod->kind = cmd->kind;
    lod->format = cmd->fmt;
    lod->width = cmd->w;
    lod->height = cmd->h;
    lod->lod = cmd->lod;
    if (lod->pool_offset == 0U && cmd->byte_length != 0U) {
        lod->in_use = false; /* pool exhausted: LOD does not exist */
    }
}

static void handle_resource_chunk(kdp_client_t *client, const kdp_cmd_t *cmd) {
    if (cmd->res >= KDP_MAX_RESOURCES || !client->resources[cmd->res].in_use) {
        return;
    }
    kdp_resource_t *resource = &client->resources[cmd->res];
    kdp_lod_t *entry = &resource->lods[resource->streaming_lod];
    if (!entry->in_use || entry->pool_offset == 0U || cmd->offset >= entry->byte_length) {
        return;
    }
    size_t copy = cmd->data_len;
    uint64_t end64 = (uint64_t)cmd->offset + (uint64_t)copy;
    if (end64 > entry->byte_length) {
        copy = (size_t)(entry->byte_length - cmd->offset);
    }
    uint8_t *dst = pool_bytes(client) + entry->pool_offset + cmd->offset;
    memcpy(dst, cmd->data, copy);
    uint32_t end = cmd->offset + (uint32_t)copy;
    if (end > entry->data_filled) {
        entry->data_filled = end;
    }
}

static void handle_resource_commit(kdp_client_t *client, const kdp_cmd_t *cmd) {
    if (cmd->res >= KDP_MAX_RESOURCES || !client->resources[cmd->res].in_use) {
        return;
    }
    kdp_resource_t *resource = &client->resources[cmd->res];
    kdp_lod_t *entry = &resource->lods[resource->streaming_lod];
    if (entry->in_use && entry->pool_offset != 0U && entry->data_filled == entry->byte_length) {
        const uint8_t *data = pool_bytes(client) + entry->pool_offset;
        uint32_t actual = crc32_ieee(data, entry->byte_length, 0U);
        if (actual != cmd->crc32) {
            client->stats.resource_crc_mismatches++;
            return;
        }
        entry->crc32 = cmd->crc32;
        entry->committed = true;
        client->stats.resources_committed++;
    }
}

static void handle_resource_evict(kdp_client_t *client, const kdp_cmd_t *cmd) {
    if (cmd->res >= KDP_MAX_RESOURCES || !client->resources[cmd->res].in_use) {
        return;
    }
    for (int lod = 0; lod < (int)KDP_MAX_LODS; lod++) {
        resource_clear_lod(client, &client->resources[cmd->res].lods[lod]);
    }
    client->resources[cmd->res].streaming_lod = 0U;
    client->resources[cmd->res].in_use = false;
}

/* The CHECKPOINT/RESYNC bits ride a real FONT_FACE op (src/kdp_protocol.h).
 * A client renders that op as a no-op; only the recovery path consumes it. */
static bool is_sync_font_face(const kdp_cmd_t *cmd) {
    return cmd->opcode == (uint8_t)KDP_OP_FONT_FACE && cmd->font == (uint8_t)KDP_SYNC_FONT_ID &&
           (cmd->flags & (uint8_t)KDP_FONT_FLAG_SYNC_MASK) != 0U;
}

static uint8_t decoded_sync_flags(const kdp_client_t *client) {
    uint8_t flags = 0U;

    for (size_t i = 0U; i < client->last_decode.op_count; ++i) {
        const kdp_cmd_t *cmd = &client->cmds[i];
        if (is_sync_font_face(cmd)) {
            flags |= cmd->flags & (uint8_t)KDP_FONT_FLAG_SYNC_MASK;
        }
    }
    return flags;
}

static void handle_font_face(kdp_client_t *client, const kdp_cmd_t *cmd) {
    for (size_t i = 0U; i < KDP_MAX_FONTS; i++) {
        kdp_font_t *face = &client->fonts[i];
        if (face->in_use && face->font_id == cmd->font) {
            face->in_use = false;
            break;
        }
    }
    for (size_t i = 0U; i < KDP_MAX_FONTS; i++) {
        kdp_font_t *face = &client->fonts[i];
        if (!face->in_use) {
            face->in_use = true;
            face->font_id = cmd->font;
            face->flags = cmd->flags;
            face->weight = cmd->weight;
            face->fallback = cmd->fallback;
            size_t family_len =
                cmd->data_len < KDP_FONT_FAMILY_MAX - 1U ? cmd->data_len : KDP_FONT_FAMILY_MAX - 1U;
            memcpy(face->family, cmd->data, family_len);
            face->family[family_len] = '\0';
            break;
        }
    }
    client->stats.font_faces++;
}

static void render_cmds(kdp_client_t *client, size_t ncmds) {
    for (size_t i = 0U; i < ncmds; i++) {
        const kdp_cmd_t *cmd = &client->cmds[i];
        switch (cmd->opcode) {
        case KDP_OP_CLEAR:
            for (size_t p = 0U; p < KDP_CANVAS_PIXELS; p++) {
                client->working[p] = cmd->colour;
            }
            break;
        case KDP_OP_CLIP: {
            int nx0 = (int)cmd->x0;
            int ny0 = (int)cmd->y0;
            int nx1 = (int)cmd->x0 + (int)cmd->w;
            int ny1 = (int)cmd->y0 + (int)cmd->h;
            if (nx0 < client->clip_x) {
                nx0 = client->clip_x;
            }
            if (ny0 < client->clip_y) {
                ny0 = client->clip_y;
            }
            if (nx1 > (int)client->clip_x + (int)client->clip_w) {
                nx1 = (int)client->clip_x + (int)client->clip_w;
            }
            if (ny1 > (int)client->clip_y + (int)client->clip_h) {
                ny1 = (int)client->clip_y + (int)client->clip_h;
            }
            if (nx1 < nx0 || ny1 < ny0) {
                client->clip_w = 0U;
                client->clip_h = 0U;
            } else {
                client->clip_x = (int16_t)nx0;
                client->clip_y = (int16_t)ny0;
                client->clip_w = (uint16_t)(nx1 - nx0);
                client->clip_h = (uint16_t)(ny1 - ny0);
            }
            break;
        }
        case KDP_OP_CLIP_RESET:
            client->clip_x = 0;
            client->clip_y = 0;
            client->clip_w = KDP_CANVAS_WIDTH;
            client->clip_h = KDP_CANVAS_HEIGHT;
            break;
        case KDP_OP_STYLE:
            /* The one ink authority: fill for faces, stroke for bands/lines,
             * text for glyph bands, and the frame's blend mode. */
            client->style = cmd->style;
            client->blend_mode = cmd->style.blend;
            break;
        case KDP_OP_TEXT_SHADOW:
            client->shadow = cmd->shadow;
            break;
        case KDP_OP_TRANSFORM:
            memcpy(client->transform, cmd->matrix, sizeof(client->transform));
            break;
        case KDP_OP_TRANSFORM_RESET:
            memcpy(client->transform, k_identity, sizeof(client->transform));
            break;
        case KDP_OP_RECT:
            /* The unified row carries radius 0 for a plain box; a non-zero
             * radius selects the same integer corner predicate as before. */
            if ((client->style.mask & KDP_STYLE_FILL_ON) != 0U) {
                if (cmd->radius != 0U) {
                    draw_rect_round(client, cmd);
                } else {
                    draw_rect(client, cmd);
                }
            }
            break;
        case KDP_OP_ELLIPSE:
            if ((client->style.mask & KDP_STYLE_FILL_ON) != 0U) {
                draw_ellipse(client, cmd);
            }
            break;
        case KDP_OP_LINE:
            if ((client->style.mask & KDP_STYLE_STROKE_ON) != 0U) {
                draw_line(client, cmd);
            }
            break;
        case KDP_OP_TRIANGLE:
            if ((client->style.mask & KDP_STYLE_FILL_ON) != 0U) {
                draw_triangle(client, cmd);
            }
            break;
        case KDP_OP_GRADIENT_LINEAR:
            if ((client->style.mask & KDP_STYLE_FILL_ON) != 0U) {
                draw_gradient_linear(client, cmd);
            }
            break;
        case KDP_OP_GRADIENT_RADIAL:
            if ((client->style.mask & KDP_STYLE_FILL_ON) != 0U) {
                draw_gradient_radial(client, cmd);
            }
            break;
        case KDP_OP_TEXT: {
            client->stats.text_runs++;
            const kdp_lod_t *atlas = find_atlas(client, cmd->font);
            if (atlas != NULL) {
                draw_text_atlas(client, cmd, atlas);
            } else {
                draw_text_substitute(client, cmd);
            }
            break;
        }
        case KDP_OP_IMAGE:
            draw_blit(client, cmd);
            break;
        case KDP_OP_RES_DECLARE:
            handle_resource_declare(client, cmd);
            break;
        case KDP_OP_RES_CHUNK:
            handle_resource_chunk(client, cmd);
            break;
        case KDP_OP_RES_COMMIT:
            handle_resource_commit(client, cmd);
            break;
        case KDP_OP_RES_EVICT:
            handle_resource_evict(client, cmd);
            break;
        case KDP_OP_FONT_FACE:
            if (!is_sync_font_face(cmd)) {
                handle_font_face(client, cmd);
            }
            break;
        case KDP_OP_END_FRAME:
            break; /* no-op; a checkpoint concatenates frames' ops */
        case KDP_EXT_INPUT_DESC:
            client->input_encoders = cmd->input_encoders;
            client->input_buttons = cmd->input_buttons;
            client->input_flags = cmd->input_flags;
            client->input_resolution = cmd->input_resolution;
            break;
        case KDP_EXT_INPUT_STATE:
            client->echo_enc = cmd->input_encoders;
            client->echo_position = cmd->input_position;
            client->echo_pressed = cmd->input_pressed;
            client->echo_last_seq = cmd->input_last_seq;
            kdp_client_note_input_echo(client, cmd->input_last_seq);
            break;
        default:
            /* Unknown extension: skipped by the length walk. */
            client->stats.ops_skipped_extension++;
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* History ring                                                        */
/* ------------------------------------------------------------------ */

static void history_push(kdp_client_t *client, const uint8_t *frame, size_t length, uint8_t seq,
                         uint8_t flags) {
    uint8_t slot = client->history_head;
    memcpy(client->history[slot], frame, length);
    client->history_len[slot] = length;
    client->history_seq[slot] = seq;
    client->history_flags[slot] = flags;
    client->history_head = (uint8_t)((slot + 1U) % KDP_CHECKPOINT_DEPTH);
    if (client->history_count < KDP_CHECKPOINT_DEPTH) {
        client->history_count++;
    }
}

bool kdp_client_history_frame(const kdp_client_t *client, size_t index, uint8_t *seq,
                              uint8_t *flags, const uint8_t **payload, size_t *length) {
    if (index >= client->history_count) {
        return false;
    }
    /* Ring order: history[oldest..newest]. */
    size_t start =
        (size_t)client->history_count < KDP_CHECKPOINT_DEPTH ? 0U : (size_t)client->history_head;
    size_t slot = (start + index) % KDP_CHECKPOINT_DEPTH;
    if (seq != NULL) {
        *seq = client->history_seq[slot];
    }
    if (flags != NULL) {
        *flags = client->history_flags[slot];
    }
    if (payload != NULL) {
        *payload = client->history[slot];
    }
    if (length != NULL) {
        *length = client->history_len[slot];
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Present a decoded frame                                             */
/* ------------------------------------------------------------------ */

static kdp_event_t present_frame(kdp_client_t *client, bool checkpoint) {
    size_t ncmds = client->last_decode.op_count;
    if (checkpoint) {
        /* A checkpoint is absolute: render from a blank canvas. */
        memset(client->working, 0, sizeof(client->working));
    } else {
        memcpy(client->working, client->presented, sizeof(client->working));
    }
    render_reset_state(client);
    render_cmds(client, ncmds);
    memcpy(client->presented, client->working, sizeof(client->presented));
    client->frame_index++;
    client->stats.ops_decoded += ncmds;
    return checkpoint ? KDP_EVENT_CHECKPOINT_RENDERED : KDP_EVENT_FRAME_RENDERED;
}

/* ------------------------------------------------------------------ */
/* Public API: feed                                                    */
/* ------------------------------------------------------------------ */

static kdp_event_t finish_frame(kdp_client_t *client, uint8_t seq) {
    client->frame_pending = false;

    /* Whole-frame gap: the seq jumped over at least one completed frame
     * (docs/KDP.md §3.6.2) -> request a checkpoint. */
    int prev = client->last_completed_seq;
    client->last_completed_seq = (int)seq;
    if (prev >= 0) {
        uint8_t delta = (uint8_t)(seq - (uint8_t)prev);
        if (delta > 1U) {
            client->stats.gaps_detected++;
            client->resync_pending = true;
        }
    }

    client->stats.ops_decoded += client->last_decode.op_count;

    if (client->frame_gapped || client->next_chunk_index != client->chunk_count) {
        client->stats.frames_incomplete++;
        client->resync_pending = true;
        return KDP_EVENT_FRAME_INCOMPLETE;
    }

    client->last_decode = kdp_decode_frame(client->frame_buffer, client->frame_length, client->cmds,
                                           KDP_MAX_FRAME_OPS);
    switch (client->last_decode.status) {
    case KDP_DECODE_OK:
        break;
    case KDP_DECODE_CRC_MISMATCH:
        client->stats.frames_crc_mismatch++;
        client->resync_pending = true;
        return KDP_EVENT_FRAME_CRC_MISMATCH;
    case KDP_DECODE_TOO_COMPLEX:
        client->stats.frames_too_complex++;
        return KDP_EVENT_FRAME_TOO_COMPLEX;
    case KDP_DECODE_NO_END_FRAME:
        client->stats.frames_incomplete++;
        client->resync_pending = true;
        return KDP_EVENT_FRAME_INCOMPLETE;
    default:
        client->stats.frames_decode_err++;
        client->resync_pending = true;
        return KDP_EVENT_FRAME_DECODE_ERR;
    }

    /* Complete, CRC-valid frame: retain it for recovery/verification. The
     * flags kept with it are the op-level recovery bits, recovered from the
     * decoded frame, so a replay can still tell an absolute frame from a live
     * one. The chunk header's flags byte is dialect-only. */
    const uint8_t sync_flags = decoded_sync_flags(client);
    history_push(client, client->frame_buffer, client->frame_length, seq, sync_flags);

    bool checkpoint = (sync_flags & KDP_FONT_FLAG_CHECKPOINT) != 0U;
    if (checkpoint) {
        client->synced = true;
        client->resync_pending = false;
        client->stats.checkpoints_rendered++;
        return present_frame(client, true);
    }
    if (!client->synced) {
        /* Live frame before the first checkpoint: wait for the absolute
         * frame; ask for one so a device that skipped it still syncs. */
        client->stats.pre_sync_dropped++;
        client->resync_pending = true;
        return KDP_EVENT_PRE_SYNC_DROPPED;
    }
    client->stats.frames_presented++;
    return present_frame(client, false);
}

kdp_event_t kdp_client_feed_chunk(kdp_client_t *client, const uint8_t *chunk, size_t length) {
    if (client == NULL) {
        return KDP_EVENT_BAD_INPUT;
    }
    client->last_event = KDP_EVENT_NONE;
    client->stats.chunks_received++;
    if (chunk == NULL || length < KDP_CHUNK_HEADER_SIZE) {
        client->stats.bad_inputs++;
        client->last_event = KDP_EVENT_BAD_INPUT;
        return client->last_event;
    }

    kdp_chunk_header_t h;
    if (!kdp_parse_chunk_header(chunk, length, &h)) {
        client->stats.bad_inputs++;
        client->last_event = KDP_EVENT_BAD_INPUT;
        return client->last_event;
    }

    const uint8_t *payload = chunk + KDP_CHUNK_HEADER_SIZE;
    size_t payload_length = length - KDP_CHUNK_HEADER_SIZE;

    /* A chunk whose seq is not newer than the last completed frame is a
     * late piece of a superseded frame (v1 rule, carried forward).
     *
     * The comparison must be wrap-aware: frame_seq is u8 and the device
     * increments it on every submitted frame, so it wraps 255 -> 0. A plain
     * `seq <= last_completed_seq` turns every frame after the wrap into
     * "stale" forever (last_completed_seq pins at 255 and nothing ever
     * presents again — the mirror stalls at the wrap with incomplete=0 and
     * resync=0 while chunks keep climbing). Signed difference of the
     * truncated values is the standard wrap-safe ordering (same rule
     * kin_input uses for its seq): newer iff the difference is positive.
     *
     * A CHECKPOINT is exempt, and that exemption is load-bearing. A
     * checkpoint carries ABSOLUTE state — it replays recent history and ends
     * with its own CRC — so rendering one can never corrupt the canvas no
     * matter what its seq says, and it is the client's ONLY route back from
     * a desynchronised sequence. The device restarts frame_seq at 0 whenever
     * its transport is re-initialised (kdp_stream_set_mtu, called on both
     * CONNECTED and MTU_UPDATED), which puts the device legitimately BEHIND
     * the client mid-session; dropping the checkpoint in that window throws
     * away the very frame that would put the two back in step, and the mirror
     * stays frozen until the device's seq climbs past the client's again.
     * Accepting it re-baselines last_completed_seq (finish_frame stores the
     * seq unconditionally) and recovery is immediate. The signal is the first
     * op in the payload, so chunk 0 already tells the gate this is a checkpoint;
     * later chunks inherit that decision from frame_sync_flags. */
    const uint8_t payload_sync_flags =
        (h.chunk_index == 0U) ? kdp_sync_flags_from_payload(payload, payload_length) : 0U;
    uint8_t frame_sync_flags = payload_sync_flags;
    if (client->frame_pending && h.frame_seq == client->frame_seq) {
        frame_sync_flags |= client->frame_sync_flags;
    }
    const bool payload_is_checkpoint = (frame_sync_flags & KDP_FONT_FLAG_CHECKPOINT) != 0U;
    if (client->last_completed_seq >= 0 && !payload_is_checkpoint &&
        (int8_t)((uint8_t)h.frame_seq - (uint8_t)client->last_completed_seq) <= 0) {
        client->stats.stale_dropped++;
        client->last_event = KDP_EVENT_STALE_DROPPED;
        /*
         * Nothing else in the protocol reacts to a long stale run: no gap is
         * detected (no frame completes), no CRC fails, no frame is
         * incomplete. That silence is what made the stall look healthy in the
         * status panel. Past a threshold, ask for a checkpoint — which now
         * bypasses the gate above, so the request actually resolves the
         * stall instead of joining it. The threshold is comfortably above a
         * normal supersede burst (a few late chunks of one dropped frame) so
         * ordinary drop-stale traffic never triggers a resync.
         */
        if (client->stale_streak < UINT16_MAX) {
            client->stale_streak++;
        }
        if (client->stale_streak == KDP_STALE_RESYNC_THRESHOLD) {
            client->resync_pending = true;
        }
        return client->last_event;
    }
    client->stale_streak = 0U;

    if (!client->frame_pending || h.frame_seq != client->frame_seq) {
        /* A new frame supersedes any partial one - the drop-stale rule. */
        if (client->frame_pending) {
            client->stats.stale_dropped++;
            client->resync_pending = true; /* the discarded partial never completed */
        }
        client->frame_pending = true;
        client->frame_gapped = (h.chunk_index != 0U);
        client->frame_seq = h.frame_seq;
        client->frame_length = 0U;
        client->next_chunk_index = h.chunk_index;
        client->chunk_count = h.chunk_count;
        client->frame_sync_flags = payload_sync_flags;
    } else {
        client->frame_sync_flags |= payload_sync_flags;
    }

    if (h.chunk_index < client->next_chunk_index) {
        return client->last_event; /* duplicate chunk: ignore */
    }
    if (h.chunk_index > client->next_chunk_index) {
        client->frame_gapped = true; /* a lost chunk: frame can never complete */
        return client->last_event;
    }
    if (payload_length > sizeof(client->frame_buffer) - client->frame_length) {
        client->frame_pending = false;
        client->stats.bad_inputs++;
        client->last_event = KDP_EVENT_BAD_INPUT;
        return client->last_event;
    }

    memcpy(&client->frame_buffer[client->frame_length], payload, payload_length);
    client->frame_length += payload_length;
    client->next_chunk_index = h.chunk_index + 1U;

    client->last_event = (h.chunk_index + 1U == h.chunk_count) ? finish_frame(client, h.frame_seq)
                                                               : client->last_event;
    return client->last_event;
}

kdp_event_t kdp_client_feed_frame(kdp_client_t *client, const uint8_t *frame, size_t length) {
    if (client == NULL) {
        return KDP_EVENT_BAD_INPUT;
    }
    client->last_event = KDP_EVENT_NONE;
    if (frame == NULL || length == 0U || length > sizeof(client->frame_buffer)) {
        client->stats.bad_inputs++;
        client->last_event = KDP_EVENT_BAD_INPUT;
        return client->last_event;
    }
    memcpy(client->frame_buffer, frame, length);
    client->frame_length = length;
    client->frame_pending = false;
    client->last_event = finish_frame(client, (uint8_t)client->frame_index);
    return client->last_event;
}

/* ------------------------------------------------------------------ */
/* Public API: accessors                                               */
/* ------------------------------------------------------------------ */

void kdp_client_init(kdp_client_t *client) {
    memset(client, 0, sizeof(*client));
    client->last_completed_seq = -1;
    pool_init(client);
    render_reset_state(client);
    client->input_encoders = 1U;
    client->input_buttons = 1U;
    client->input_flags = 0U;
    /*
     * Default to the protocol's own detents-per-revolution, not an arbitrary
     * placeholder. This value divides the encoder position into an angle, so
     * a wrong default is not a cosmetic default — it is a wrong dial. The old
     * 1024 made the desktop dial turn 64x slower than the device's ring
     * (KDP_UPLINK_DESC_ENCODER_RESOLUTION is 16) for as long as INPUT_DESC
     * had not arrived, which is every frame before the first presented frame
     * of a session and forever if the descriptor is ever missed. Starting at
     * the spec value means a missing descriptor degrades to CORRECT, and
     * INPUT_DESC merely confirms it.
     */
    client->input_resolution = KDP_ENCODER_RESOLUTION_DEFAULT;
}

const uint16_t *kdp_client_canvas(const kdp_client_t *client) {
    return client == NULL ? NULL : client->presented;
}

const kdp_stats_t *kdp_client_stats(const kdp_client_t *client) {
    return client == NULL ? NULL : &client->stats;
}

uint64_t kdp_client_frame_index(const kdp_client_t *client) {
    return client == NULL ? 0U : client->frame_index;
}

bool kdp_client_synced(const kdp_client_t *client) {
    return client != NULL && client->synced;
}

void kdp_client_force_sync(kdp_client_t *client) {
    if (client != NULL) {
        client->synced = true;
    }
}

int kdp_client_last_completed_seq(const kdp_client_t *client) {
    return client == NULL ? -1 : client->last_completed_seq;
}

bool kdp_client_poll_resync(kdp_client_t *client) {
    if (client == NULL) {
        return false;
    }
    bool pending = client->resync_pending;
    client->resync_pending = false;
    if (pending) {
        client->stats.resync_requests++;
    }
    return pending;
}

/* ------------------------------------------------------------------ */
/* Public API: uplink                                                  */
/* ------------------------------------------------------------------ */

void kdp_client_set_encoder(kdp_client_t *client, uint8_t enc, int16_t position) {
    if (client == NULL) {
        return;
    }
    client->enc_id = enc;
    client->enc_position = position;
    client->enc_dirty = true;
}

size_t kdp_client_encode_enc_state(kdp_client_t *client, uint8_t out[KDP_UPLINK_ENC_STATE_LEN]) {
    if (client == NULL || out == NULL || !client->enc_dirty) {
        return 0U;
    }
    out[0] = KDP_UPLINK_OP_ENC_STATE;
    out[1] = client->enc_id;
    out[2] = (uint8_t)(client->enc_position & 0xFF);
    out[3] = (uint8_t)(((uint16_t)client->enc_position >> 8) & 0xFF);
    client->enc_dirty = false;
    client->stats.uplink_enc_sent++;
    return KDP_UPLINK_ENC_STATE_LEN;
}

void kdp_client_push_button(kdp_client_t *client, uint8_t btn, uint8_t state) {
    if (client == NULL) {
        return;
    }
    if (client->btn_ring_count >= KDP_BTN_QUEUE) {
        /* Ring full: drop the oldest unacknowledged event. */
        client->btn_ring[client->btn_ring_head].acked = true;
        client->btn_ring_head = (uint8_t)((client->btn_ring_head + 1U) % KDP_BTN_QUEUE);
        client->btn_ring_count--;
    }
    uint8_t slot = (uint8_t)((client->btn_ring_head + client->btn_ring_count) % KDP_BTN_QUEUE);
    client->btn_ring[slot].btn = btn;
    client->btn_ring[slot].state = state;
    client->btn_ring[slot].seq = client->btn_next_seq++;
    client->btn_ring[slot].acked = false;
    client->btn_ring[slot].retries = 0U;
    client->btn_ring_count++;
}

size_t kdp_client_encode_btn_event(kdp_client_t *client, uint8_t out[KDP_UPLINK_BTN_EVENT_LEN]) {
    if (client == NULL || out == NULL || client->btn_ring_count == 0U) {
        return 0U;
    }
    kdp_pending_btn_t *ev = &client->btn_ring[client->btn_ring_head];
    if (ev->acked) {
        /* All unacked events were acknowledged; nothing to send. */
        return 0U;
    }
    out[0] = KDP_UPLINK_OP_BTN_EVENT;
    out[1] = ev->btn;
    out[2] = ev->state;
    out[3] = ev->seq;
    ev->retries++;
    if (ev->retries > 1U) {
        client->stats.uplink_btn_retried++;
    }
    client->stats.uplink_btn_sent++;
    return KDP_UPLINK_BTN_EVENT_LEN;
}

void kdp_client_note_input_echo(kdp_client_t *client, uint8_t last_btn_seq) {
    if (client == NULL) {
        return;
    }
    while (client->btn_ring_count > 0U) {
        kdp_pending_btn_t *ev = &client->btn_ring[client->btn_ring_head];
        /* seq wraps; acknowledge anything within half the ring of the echo. */
        int8_t delta = (int8_t)(last_btn_seq - ev->seq);
        if (ev->acked || delta < 0) {
            break;
        }
        ev->acked = true;
        client->stats.uplink_btn_acked++;
        client->btn_ring_head = (uint8_t)((client->btn_ring_head + 1U) % KDP_BTN_QUEUE);
        client->btn_ring_count--;
    }
}

size_t kdp_client_encode_resync_request(uint8_t out[KDP_UPLINK_RESYNC_LEN]) {
    if (out == NULL) {
        return 0U;
    }
    out[0] = KDP_UPLINK_OP_RESYNC_REQUEST;
    return KDP_UPLINK_RESYNC_LEN;
}

/* ------------------------------------------------------------------ */
/* Public API: input descriptor / echo                                 */
/* ------------------------------------------------------------------ */

uint8_t kdp_client_input_encoders(const kdp_client_t *client) {
    return client == NULL ? 0U : client->input_encoders;
}

uint8_t kdp_client_input_buttons(const kdp_client_t *client) {
    return client == NULL ? 0U : client->input_buttons;
}

uint8_t kdp_client_input_flags(const kdp_client_t *client) {
    return client == NULL ? 0U : client->input_flags;
}

uint16_t kdp_client_input_resolution(const kdp_client_t *client) {
    return client == NULL ? 0U : client->input_resolution;
}

void kdp_client_input_state(const kdp_client_t *client, uint8_t *enc, int16_t *position,
                            uint8_t *pressed_mask, uint8_t *last_btn_seq) {
    if (client == NULL) {
        return;
    }
    if (enc != NULL) {
        *enc = client->echo_enc;
    }
    if (position != NULL) {
        *position = client->echo_position;
    }
    if (pressed_mask != NULL) {
        *pressed_mask = client->echo_pressed;
    }
    if (last_btn_seq != NULL) {
        *last_btn_seq = client->echo_last_seq;
    }
}

size_t kdp_client_sizeof(void) {
    return sizeof(kdp_client_t);
}
