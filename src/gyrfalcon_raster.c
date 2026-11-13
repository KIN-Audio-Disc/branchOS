/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 1 - software rasteriser implementation.
 *
 * Every rasteriser below is a direct C port of the pixel semantics frozen
 * in tools/kdp_v2_fixtures.py (golden corpus) and desktop/kdp_v2_client.c
 * (reference client): same formulas, same integer widths, same loop
 * orientation. The parity harness proved the reference client pixel-identical
 * to the goldens; these functions reproduce the reference client exactly.
 *
 * No float, no malloc, no hidden state. The scalar loops below ARE the
 * reference; the MVE sections are opt-in acceleration (GFX_ENABLE_MVE_ACCEL)
 * and must reproduce the scalar pixels bit-for-bit before being enabled.
 */
#include "gyrfalcon_raster.h"

/* ------------------------------------------------------------------ */
/* MVE acceleration (opt-in)                                           */
/*                                                                     */
/* The scalar loops in this file are THE reference (docs/GYRFALCON.md  */
/* section 4: identical pixels on every target). The MVE sections are  */
/* per-hotspot #if blocks compiled only when GFX_ENABLE_MVE_ACCEL is   */
/* defined for an MVE-capable target; they must reproduce the scalar   */
/* pixels bit-for-bit. They stay disabled until parity is proven on    */
/* hardware (P3 of the migration gate).                                */
/* ------------------------------------------------------------------ */
#if defined(GFX_ENABLE_MVE_ACCEL) && defined(__ARM_FEATURE_MVE)
#include <arm_mve.h>
#endif

/* ------------------------------------------------------------------ */
/* Painter / compositing                                               */
/* ------------------------------------------------------------------ */

void gfx_raster_put_px(gfx_painter_t *painter, int32_t x, int32_t y, uint16_t colour,
                       uint8_t alpha) {
    gfx_framebuffer_t *fb;
    uint16_t *dst;

    if (painter == NULL || painter->fb.pixels == NULL) {
        return;
    }
    fb = &painter->fb;
    if (x < 0 || x >= fb->width || y < 0 || y >= fb->height) {
        return;
    }
    if (x < painter->clip.x || x >= painter->clip.x + painter->clip.w || y < painter->clip.y ||
        y >= painter->clip.y + painter->clip.h) {
        return;
    }
    dst = &fb->pixels[(size_t)y * (size_t)fb->stride + (size_t)x];
    if (painter->blend == GFX_BLEND_SRC) {
        *dst = colour; /* SRC writes src ignoring alpha */
        return;
    }
    /* SRC_OVER / SRC_IN: opaque canvas, SRC_IN == SRC_OVER. */
    if (alpha <= 0U) {
        return;
    }
    if (alpha >= 255U) {
        *dst = colour;
        return;
    }
    *dst = gfx_raster_blend_rgb565(colour, *dst, alpha);
}

uint16_t gfx_raster_blend_rgb565(uint16_t src, uint16_t dst, unsigned int alpha) {
    const unsigned int inv = 255U - alpha;
    const unsigned int sr = (src >> 11) & 0x1FU;
    const unsigned int sg = (src >> 5) & 0x3FU;
    const unsigned int sb = src & 0x1FU;
    const unsigned int dr = (dst >> 11) & 0x1FU;
    const unsigned int dg = (dst >> 5) & 0x3FU;
    const unsigned int db = dst & 0x1FU;
    const unsigned int r = (sr * alpha + dr * inv) / 255U;
    const unsigned int g = (sg * alpha + dg * inv) / 255U;
    const unsigned int b = (sb * alpha + db * inv) / 255U;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

void gfx_raster_clear(const gfx_framebuffer_t *fb, uint16_t colour) {
    int32_t y;

    if (fb == NULL || fb->pixels == NULL || fb->width <= 0 || fb->height <= 0) {
        return;
    }
    /* Fill the whole framebuffer regardless of clip (KDP CLEAR semantics). */
    for (y = 0; y < fb->height; ++y) {
        uint16_t *row = &fb->pixels[(size_t)y * (size_t)fb->stride];
        int32_t x;
#if defined(GFX_ENABLE_MVE_ACCEL) && defined(__ARM_FEATURE_MVE)
        /* MVE hotspot: 16-byte-aligned rows clear 8 pixels per vector.
         * gfx_raster_clear ignores clip, so only canvas bounds apply. */
        if ((((uintptr_t)row) & 0xFU) == 0U && (fb->width & 7) == 0) {
            uint16x8_t v = vdupq_n_u16(colour);
            uint16_t *p = row;
            int32_t remaining = fb->width;
            while (remaining >= 8) {
                vstrhq_u16(p, v);
                p += 8;
                remaining -= 8;
            }
            continue;
        }
#endif
        for (x = 0; x < fb->width; ++x) {
            row[x] = colour;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Geometry helpers                                                    */
/* ------------------------------------------------------------------ */

bool gfx_raster_in_arc(int32_t px, int32_t py, int32_t cx, int32_t cy, int32_t r) {
    const int64_t dx2 = 2LL * px + 1 - 2LL * cx;
    const int64_t dy2 = 2LL * py + 1 - 2LL * cy;
    const int64_t r2 = 4LL * r * r;

    return dx2 * dx2 + dy2 * dy2 <= r2;
}

/*
 * 64-bit variant of the arc test for hardened callers whose corner
 * centres can sit outside int32 (extreme origins + radius). The early-out
 * keeps the squares small: |dx2| > 2r can never satisfy the test, so the
 * products below stay far inside int64 for every capped radius. For
 * int32-range inputs the result is exactly in_arc's.
 */
static bool gfx_in_arc_bounded(int64_t px, int64_t py, int64_t cx, int64_t cy, int64_t r) {
    int64_t dx2;
    int64_t dy2;
    int64_t r2;

    if (r < 0) {
        r = 0;
    }
    dx2 = 2LL * px + 1 - 2LL * cx;
    if (dx2 > 2LL * r || dx2 < -2LL * r) {
        return false;
    }
    dy2 = 2LL * py + 1 - 2LL * cy;
    if (dy2 > 2LL * r || dy2 < -2LL * r) {
        return false;
    }
    r2 = 4LL * r * r;
    return dx2 * dx2 + dy2 * dy2 <= r2;
}

/* ------------------------------------------------------------------ */
/* Filled primitives                                                   */
/* ------------------------------------------------------------------ */

void gfx_raster_fill_rect(gfx_painter_t *painter, int32_t x, int32_t y, int32_t w, int32_t h,
                          uint16_t colour) {
    /* int64 ends: `x + w` in int32 wraps at the INT32 boundary (merge
     * defect §5.3); the website's `long` form never wraps. */
    int64_t x0 = (int64_t)x;
    int64_t y0 = (int64_t)y;
    int64_t x1 = (int64_t)x + (int64_t)w;
    int64_t y1 = (int64_t)y + (int64_t)h;
    int32_t ix0;
    int32_t iy0;
    int32_t ix1;
    int32_t iy1;
    int32_t py;

    if (painter == NULL) {
        return;
    }
    /* Normalise mirrored geometry exactly like the desktop reference. */
    if (x1 < x0) {
        int64_t t = x0;
        x0 = x1;
        x1 = t;
    }
    if (y1 < y0) {
        int64_t t = y0;
        y0 = y1;
        y1 = t;
    }
    /* Website cap: absurd extents draw nothing, so the loop below stays
     * bounded (at most GFX_RECT_MAX_SIDE^2 put_px calls). */
    if (x1 - x0 > (int64_t)GFX_RECT_MAX_SIDE || y1 - y0 > (int64_t)GFX_RECT_MAX_SIDE) {
        return;
    }
    /* Narrow to int32 for the loop: put_px takes int32, so pixels outside
     * int32 are undrawable and dropping them changes no pixel. The
     * exclusive end clamps to INT32_MAX (not INT32_MAX + 1, which no
     * int32 loop variable could reach without wrapping); the dropped
     * x == INT32_MAX column is off every real canvas (width <= INT32_MAX
     * rejects it in put_px), so no visible pixel is lost. */
    if (x0 < (int64_t)INT32_MIN) {
        x0 = (int64_t)INT32_MIN;
    }
    if (x1 > (int64_t)INT32_MAX) {
        x1 = (int64_t)INT32_MAX;
    }
    if (y0 < (int64_t)INT32_MIN) {
        y0 = (int64_t)INT32_MIN;
    }
    if (y1 > (int64_t)INT32_MAX) {
        y1 = (int64_t)INT32_MAX;
    }
    ix0 = (int32_t)x0;
    iy0 = (int32_t)y0;
    ix1 = (int32_t)x1;
    iy1 = (int32_t)y1;
    for (py = iy0; py < iy1; ++py) {
        int32_t px;
#if defined(GFX_ENABLE_MVE_ACCEL) && defined(__ARM_FEATURE_MVE)
        /* MVE hotspot: the whole row is written SRC-style, fully inside the
         * clip and canvas, and the row start is 16-byte aligned. Every
         * condition is checked so the vector path is pixel-identical to the
         * scalar put_px loop below (which remains the reference). */
        if (painter->fb.pixels != NULL && painter->blend == GFX_BLEND_SRC && ix0 >= 0 &&
            ix1 <= painter->fb.width && py >= painter->clip.y &&
            py < painter->clip.y + painter->clip.h && ix0 >= painter->clip.x &&
            ix1 <= painter->clip.x + painter->clip.w) {
            uint16_t *row = &painter->fb.pixels[(size_t)py * (size_t)painter->fb.stride];
            if ((((uintptr_t)&row[ix0]) & 0xFU) == 0U && ((ix1 - ix0) & 7) == 0) {
                uint16x8_t v = vdupq_n_u16(colour);
                uint16_t *p = row + ix0;
                int32_t remaining = ix1 - ix0;
                while (remaining >= 8) {
                    vstrhq_u16(p, v);
                    p += 8;
                    remaining -= 8;
                }
                continue;
            }
        }
#endif
        for (px = ix0; px < ix1; ++px) {
            gfx_raster_put_px(painter, px, py, colour, 255U);
        }
    }
}

void gfx_raster_fill_round_rect(gfx_painter_t *painter, int32_t x, int32_t y, int32_t w, int32_t h,
                                int32_t r, uint16_t colour) {
    /* int64 ends (same overflow class as fill_rect) and int64 corner
     * centres (x0 + r can leave int32 at extreme origins). */
    int64_t x0 = (int64_t)x;
    int64_t y0 = (int64_t)y;
    int64_t x1 = (int64_t)x + (int64_t)w;
    int64_t y1 = (int64_t)y + (int64_t)h;
    int64_t cx0;
    int64_t cy0;
    int64_t cx1;
    int64_t cy1;
    int64_t rr = (int64_t)r;
    int32_t ix0;
    int32_t iy0;
    int32_t ix1;
    int32_t iy1;
    int32_t py;

    if (painter == NULL) {
        return;
    }
    if (x1 < x0) {
        int64_t t = x0;
        x0 = x1;
        x1 = t;
    }
    if (y1 < y0) {
        int64_t t = y0;
        y0 = y1;
        y1 = t;
    }
    if (rr < 0) {
        rr = 0;
    }
    /* Absurd extents / radii draw nothing (the disc-cap rule applied to
     * the corner arcs; there is no website round-rect to match, so the
     * merge takes the same "absurd input draws nothing" line). This
     * also bounds the loop and keeps 4r^2 inside int64. */
    if (x1 - x0 > (int64_t)GFX_RECT_MAX_SIDE || y1 - y0 > (int64_t)GFX_RECT_MAX_SIDE ||
        rr > (int64_t)GFX_DISC_MAX_R) {
        return;
    }
    if (x0 < (int64_t)INT32_MIN) {
        x0 = (int64_t)INT32_MIN;
    }
    if (x1 > (int64_t)INT32_MAX) {
        x1 = (int64_t)INT32_MAX;
    }
    if (y0 < (int64_t)INT32_MIN) {
        y0 = (int64_t)INT32_MIN;
    }
    if (y1 > (int64_t)INT32_MAX) {
        y1 = (int64_t)INT32_MAX;
    }
    ix0 = (int32_t)x0;
    iy0 = (int32_t)y0;
    ix1 = (int32_t)x1;
    iy1 = (int32_t)y1;
    /* Corner arc centres (integer pixel coordinates), matching the desktop
     * reference exactly. int64 so extreme origins cannot wrap. */
    cx0 = x0 + rr;
    cy0 = y0 + rr;
    cx1 = x1 - 1 - rr;
    cy1 = y1 - 1 - rr;
    for (py = iy0; py < iy1; ++py) {
        int32_t px;
        for (px = ix0; px < ix1; ++px) {
            bool inside;
            if ((int64_t)px < cx0 && (int64_t)py < cy0) {
                inside = gfx_in_arc_bounded(px, py, cx0, cy0, rr);
            } else if ((int64_t)px > cx1 && (int64_t)py < cy0) {
                inside = gfx_in_arc_bounded(px, py, cx1, cy0, rr);
            } else if ((int64_t)px < cx0 && (int64_t)py > cy1) {
                inside = gfx_in_arc_bounded(px, py, cx0, cy1, rr);
            } else if ((int64_t)px > cx1 && (int64_t)py > cy1) {
                inside = gfx_in_arc_bounded(px, py, cx1, cy1, rr);
            } else {
                inside = true;
            }
            if (inside) {
                gfx_raster_put_px(painter, px, py, colour, 255U);
            }
        }
    }
}

void gfx_raster_fill_circle(gfx_painter_t *painter, int32_t cx, int32_t cy, int32_t r,
                            uint16_t colour) {
    /* int64 bounds: `cy - r` in int32 wraps at extreme centres, and
     * 4r^2 in int64 overflows past r ~ 1.5e9, so the website's
     * GFX_DISC_MAX_R cap is enforced first (absurd radii draw nothing,
     * exactly like the website's disc). */
    int64_t y0;
    int64_t y1;
    int64_t x0;
    int64_t x1;
    int32_t py;

    if (painter == NULL || painter->fb.pixels == NULL) {
        return;
    }
    if (r < 0) {
        r = 0;
    }
    if (r > (int32_t)GFX_DISC_MAX_R) {
        return;
    }
    /* Loop bounds clamped to the canvas first, exactly like the reference
     * (additionally in int64 so extreme centres cannot wrap). Clamping
     * to the canvas changes no pixel: put_px clips there anyway. */
    y0 = (int64_t)cy - (int64_t)r < 0 ? 0 : (int64_t)cy - (int64_t)r;
    y1 = (int64_t)cy + (int64_t)r + 1 > (int64_t)painter->fb.height ? (int64_t)painter->fb.height
                                                                    : (int64_t)cy + (int64_t)r + 1;
    x0 = (int64_t)cx - (int64_t)r < 0 ? 0 : (int64_t)cx - (int64_t)r;
    x1 = (int64_t)cx + (int64_t)r + 1 > (int64_t)painter->fb.width ? (int64_t)painter->fb.width
                                                                   : (int64_t)cx + (int64_t)r + 1;
    for (py = (int32_t)y0; (int64_t)py < y1; ++py) {
        int64_t px;
        /* |px - cx| <= r keeps in_arc's doubled gutter inside int64 for
         * every capped radius; without the gate an extreme centre would
         * overflow dx2*dx2 even in int64. Inside the gate the call is
         * exactly the reference test. */
        for (px = x0; px < x1; ++px) {
            int64_t d = px - (int64_t)cx;
            int64_t e = (int64_t)py - (int64_t)cy;
            if (d < -(int64_t)r || d > (int64_t)r || e < -(int64_t)r || e > (int64_t)r) {
                continue;
            }
            if (gfx_raster_in_arc((int32_t)px, py, cx, cy, r)) {
                gfx_raster_put_px(painter, (int32_t)px, py, colour, 255U);
            }
        }
    }
}

void gfx_raster_fill_triangle(gfx_painter_t *painter, int32_t x0, int32_t y0, int32_t x1,
                              int32_t y1, int32_t x2, int32_t y2, uint16_t colour) {
    int64_t area;
    int32_t minx;
    int32_t maxx;
    int32_t miny;
    int32_t maxy;
    int32_t py;

    if (painter == NULL) {
        return;
    }
    /* int64 vertex differences: x1 - x0 in int32 wraps when the
     * vertices span the INT32 range (same overflow class as fill_rect). */
    area = ((int64_t)x1 - (int64_t)x0) * ((int64_t)y2 - (int64_t)y0) -
           ((int64_t)y1 - (int64_t)y0) * ((int64_t)x2 - (int64_t)x0);
    if (area == 0) {
        return; /* degenerate: draws nothing */
    }
    if (area < 0) {
        int32_t t = x1;
        x1 = x2;
        x2 = t;
        t = y1;
        y1 = y2;
        y2 = t; /* swap p1/p2 for CCW */
    }
    minx = x0 < x1 ? x0 : x1;
    minx = minx < x2 ? minx : x2;
    maxx = x0 > x1 ? x0 : x1;
    maxx = maxx > x2 ? maxx : x2;
    miny = y0 < y1 ? y0 : y1;
    miny = miny < y2 ? miny : y2;
    maxy = y0 > y1 ? y0 : y1;
    maxy = maxy > y2 ? maxy : y2;
    if (minx < 0) {
        minx = 0;
    }
    if (miny < 0) {
        miny = 0;
    }
    if (maxx > painter->fb.width - 1) {
        maxx = painter->fb.width - 1;
    }
    if (maxy > painter->fb.height - 1) {
        maxy = painter->fb.height - 1;
    }
    for (py = miny; py <= maxy; ++py) {
        int32_t px;
        for (px = minx; px <= maxx; ++px) {
            /* Doubled pixel centre: (2px+1, 2py+1); sign preserved.
             * Differences in int64 (see area above). */
            const int64_t e0 = ((int64_t)x1 - x0) * (2LL * py + 1 - 2LL * y0) -
                               ((int64_t)y1 - y0) * (2LL * px + 1 - 2LL * x0);
            const int64_t e1 = ((int64_t)x2 - x1) * (2LL * py + 1 - 2LL * y1) -
                               ((int64_t)y2 - y1) * (2LL * px + 1 - 2LL * x1);
            const int64_t e2 = ((int64_t)x0 - x2) * (2LL * py + 1 - 2LL * y2) -
                               ((int64_t)y0 - y2) * (2LL * px + 1 - 2LL * x2);
            if (e0 >= 0 && e1 >= 0 && e2 >= 0) {
                gfx_raster_put_px(painter, px, py, colour, 255U);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Lines                                                               */
/* ------------------------------------------------------------------ */

static int gfx_gcd_int(int a, int b) {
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
static void gfx_bresenham(gfx_painter_t *painter, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                          uint16_t colour) {
    int dx;
    int sx;
    int dy;
    int sy;
    int err;
    int x;
    int y;

    dx = x1 - x0 < 0 ? x0 - x1 : x1 - x0;
    sx = x0 < x1 ? 1 : -1;
    dy = -(y1 - y0 < 0 ? y0 - y1 : y1 - y0);
    sy = y0 < y1 ? 1 : -1;
    err = dx + dy;
    x = x0;
    y = y0;
    for (;;) {
        gfx_raster_put_px(painter, x, y, colour, 255U);
        if (x == x1 && y == y1) {
            break;
        }
        {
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
}

void gfx_raster_line(gfx_painter_t *painter, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                     int32_t width, uint16_t colour) {
    int32_t dx;
    int32_t dy;
    int32_t g;
    int32_t pxs;
    int32_t pys;
    int32_t k;

    if (painter == NULL) {
        return;
    }
    dx = x1 - x0;
    dy = y1 - y0;
    g = gfx_gcd_int(dx, dy);
    if (g == 0) {
        gfx_raster_put_px(painter, x0, y0, colour, 255U); /* zero-length line */
        return;
    }
    /* Perpendicular integer unit step (-dy, dx)/g. The offset set is
     * symmetric, so the sign of the step does not affect the pixels. */
    pxs = -(dy / g);
    pys = dx / g;
    if (width < 1) {
        width = 1;
    }
    for (k = -((width - 1) / 2); k <= (width / 2); ++k) {
        gfx_bresenham(painter, x0 + k * pxs, y0 + k * pys, x1 + k * pxs, y1 + k * pys, colour);
    }
}

/* ------------------------------------------------------------------ */
/* Gradients                                                           */
/* ------------------------------------------------------------------ */

static int gfx_interp_channel(int ca, int cb, int maxv, int64_t frac16) {
    int64_t delta = (int64_t)cb - ca;
    int64_t v = (int64_t)ca * 65536 + delta * frac16;
    v = (v + 32768) >> 16; /* round-half-up in 16.16 */
    if (v < 0) {
        v = 0;
    } else if (v > maxv) {
        v = maxv;
    }
    return (int)v;
}

uint16_t gfx_raster_stop_colour(const gfx_gradient_stop_t *stops, int stop_count, int value) {
    int i;

    if (stop_count <= 0) {
        return 0U;
    }
    if (value <= stops[0].pos) {
        return stops[0].colour;
    }
    if (value >= stops[stop_count - 1].pos) {
        return stops[stop_count - 1].colour;
    }
    for (i = 0; i + 1 < stop_count; ++i) {
        int p0 = stops[i].pos;
        int p1 = stops[i + 1].pos;
        if (p0 <= value && value <= p1) {
            if (p1 == p0) {
                return stops[i].colour;
            }
            {
                int64_t frac16 = ((int64_t)(value - p0) << 16) / (p1 - p0);
                uint16_t c0 = stops[i].colour;
                uint16_t c1 = stops[i + 1].colour;
                int r = gfx_interp_channel((c0 >> 11) & 0x1F, (c1 >> 11) & 0x1F, 31, frac16);
                int g = gfx_interp_channel((c0 >> 5) & 0x3F, (c1 >> 5) & 0x3F, 63, frac16);
                int b = gfx_interp_channel(c0 & 0x1F, c1 & 0x1F, 31, frac16);
                return (uint16_t)((r << 11) | (g << 5) | b);
            }
        }
    }
    return stops[stop_count - 1].colour;
}

void gfx_raster_gradient_linear(gfx_painter_t *painter, int32_t x0, int32_t y0, int32_t x1,
                                int32_t y1, const gfx_gradient_stop_t *stops, int stop_count) {
    int32_t vx;
    int32_t vy;
    int64_t den;
    int32_t py;

    if (painter == NULL || painter->fb.pixels == NULL) {
        return;
    }
    vx = x1 - x0;
    vy = y1 - y0;
    den = (int64_t)vx * vx + (int64_t)vy * vy;
    /* Gradients cover the current clip region (reference behaviour). */
    for (py = painter->clip.y; py < painter->clip.y + painter->clip.h; ++py) {
        int32_t px;
        for (px = painter->clip.x; px < painter->clip.x + painter->clip.w; ++px) {
            int value;
            if (den == 0) {
                value = 255;
            } else {
                int64_t num = (int64_t)(px - x0) * vx + (int64_t)(py - y0) * vy;
                if (num < 0) {
                    value = 0;
                } else if (num > den) {
                    value = 255;
                } else {
                    value = (int)((num * 255) / den);
                }
            }
            gfx_raster_put_px(painter, px, py, gfx_raster_stop_colour(stops, stop_count, value),
                              255U);
        }
    }
}

void gfx_raster_gradient_radial(gfx_painter_t *painter, int32_t cx, int32_t cy, int32_t r,
                                const gfx_gradient_stop_t *stops, int stop_count) {
    int64_t r2;
    int32_t py;

    if (painter == NULL || painter->fb.pixels == NULL) {
        return;
    }
    if (r < 0) {
        r = 0;
    }
    r2 = (int64_t)(2LL * r) * (2LL * r);
    /* Gradients cover the current clip region (reference behaviour). */
    for (py = painter->clip.y; py < painter->clip.y + painter->clip.h; ++py) {
        int32_t px;
        for (px = painter->clip.x; px < painter->clip.x + painter->clip.w; ++px) {
            int64_t dx2 = 2LL * px + 1 - 2LL * cx;
            int64_t dy2 = 2LL * py + 1 - 2LL * cy;
            int64_t d2 = dx2 * dx2 + dy2 * dy2;
            int value;
            if (r == 0 || d2 >= r2) {
                value = 255;
            } else {
                int64_t v = (d2 * 65025) / r2; /* 65025 = 255^2 */
                value = (int)gfx_core_isqrt64((uint64_t)v);
            }
            gfx_raster_put_px(painter, px, py, gfx_raster_stop_colour(stops, stop_count, value),
                              255U);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Glyphs and images                                                   */
/* ------------------------------------------------------------------ */

/* Read the RGB565 pixel at (px, py) of a glyph bitmap (1-bit or alpha8).
 * Returns the alpha (0 or 255 for 1-bit) and the pixel index. */
static unsigned int gfx_glyph_alpha(const gfx_glyph_t *glyph, int px, int py) {
    if (glyph->format == GFX_GLYPH_ALPHA8) {
        return glyph->data[(size_t)py * glyph->width + (size_t)px];
    }
    /* GFX_GLYPH_1BIT: row-major, byte-packed rows, MSB is the leftmost bit. */
    {
        size_t byte = (size_t)py * ((size_t)glyph->width + 7U) / 8U + (size_t)(px / 8);
        return (glyph->data[byte] & (uint8_t)(0x80U >> (unsigned int)(px & 7))) != 0U ? 255U : 0U;
    }
}

void gfx_raster_glyph_scaled(gfx_painter_t *painter, const gfx_glyph_t *glyph, int32_t x, int32_t y,
                             int32_t sx, int32_t sy, uint16_t colour) {
    int32_t gw;
    int32_t gh;
    int32_t py;

    if (painter == NULL || glyph == NULL || glyph->data == NULL) {
        return;
    }
    if (sx < 1 || sy < 1) {
        return; /* a zero/negative scale draws nothing (reference rule) */
    }
    gw = (int32_t)glyph->width * sx;
    gh = (int32_t)glyph->height * sy;
    for (py = 0; py < gh; ++py) {
        int32_t dyp = py / sy;
        int32_t px;
        if (dyp >= (int32_t)glyph->height) {
            continue;
        }
        for (px = 0; px < gw; ++px) {
            int32_t dxp = px / sx;
            unsigned int alpha;
            if (dxp >= (int32_t)glyph->width) {
                continue;
            }
            alpha = gfx_glyph_alpha(glyph, dxp, dyp);
            if (alpha == 0U) {
                continue;
            }
            gfx_raster_put_px(painter, x + px, y + py, colour, (uint8_t)alpha);
        }
    }
}

void gfx_raster_glyph(gfx_painter_t *painter, const gfx_glyph_t *glyph, int32_t x, int32_t y,
                      uint16_t colour) {
    gfx_raster_glyph_scaled(painter, glyph, x, y, 1, 1, colour);
}

/* Read a little-endian u16 from a byte buffer (wire/resource layout). */
static uint16_t gfx_rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

void gfx_raster_blit(gfx_painter_t *painter, const gfx_image_t *img, int32_t x, int32_t y,
                     int32_t w, int32_t h, uint8_t alpha) {
    int32_t dw;
    int32_t dh;
    uint32_t sw;
    uint32_t sh;

    if (painter == NULL || img == NULL || img->data == NULL) {
        return;
    }
    if (img->format != GFX_IMAGE_RGB565 && img->format != GFX_IMAGE_RGB565A) {
        return;
    }
    dw = w;
    dh = h;
    if (dw <= 0 || dh <= 0) {
        return;
    }
    sw = img->width;
    sh = img->height;
    {
        /* int64 ends: `y + dh` in int32 wraps at extreme origins (same
         * overflow class as fill_rect); the loop below is canvas-clamped
         * so it stays bounded. */
        int64_t py0 = (int64_t)y < 0 ? 0 : (int64_t)y;
        int64_t py1 = (int64_t)y + (int64_t)dh > (int64_t)painter->fb.height
                          ? (int64_t)painter->fb.height
                          : (int64_t)y + (int64_t)dh;
        int64_t px0 = (int64_t)x < 0 ? 0 : (int64_t)x;
        int64_t px1 = (int64_t)x + (int64_t)dw > (int64_t)painter->fb.width
                          ? (int64_t)painter->fb.width
                          : (int64_t)x + (int64_t)dw;
        int64_t py;
        for (py = py0; py < py1; ++py) {
            /* py - y in [0, dh): int64, no wrap; sy < sh by construction. */
            uint32_t sy = (uint32_t)(((py - (int64_t)y) * (int64_t)sh) / dh);
            int64_t px;
            if (sy >= sh) {
                continue;
            }
            for (px = px0; px < px1; ++px) {
                /* px, py are canvas-clamped (int32 range): value-preserving. */
                int32_t ix = (int32_t)px;
                int32_t iy = (int32_t)py;
                uint32_t sx = (uint32_t)((((int64_t)ix - (int64_t)x) * (int64_t)sw) / dw);
                size_t index;
                uint16_t src_pixel;
                unsigned int effective;
                if (sx >= sw) {
                    continue;
                }
                index = (size_t)sy * sw + sx;
                src_pixel = gfx_rd_u16(&img->data[index * 2U]);
                if (img->format == GFX_IMAGE_RGB565A) {
                    unsigned int plane = img->data[(size_t)sw * sh * 2U + index];
                    effective = (plane * (unsigned int)alpha) / 255U;
                } else {
                    effective = alpha;
                }
                if (effective == 0U) {
                    continue;
                }
                gfx_raster_put_px(painter, ix, iy, src_pixel, (uint8_t)effective);
            }
        }
    }
}
