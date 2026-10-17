/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 2 - primitives + state implementation.
 *
 * The op surface mirrors KDP v2 1:1. State (clip/blend/transform) is applied
 * exactly like the desktop reference client (desktop/kdp_v2_client.c):
 *
 *   * Geometry is transformed first (16.16, round-half-up); clip is
 *     device-space and never transformed; the rasteriser then runs on the
 *     transformed geometry.
 *   * CIRCLE/RECT_ROUND radii scale by the integer scale factor only under
 *     a uniform transform (sx == sy); GRADIENT_RADIAL's radius does NOT
 *     scale (reference behaviour).
 *   * CLIP intersects with the current clip; CLIP_RESET restores the full
 *     canvas; state resets at every frame start.
 *
 * The static context holds everything - no malloc, no dynamic state.
 */
#include "gyrfalcon_prim.h"

#include <string.h>

/* Static context: the single no-malloc instance. */
typedef struct {
    gfx_framebuffer_t fb;
    bool fb_bound;
    gfx_state_t state;
    gfx_text_glyph_fn text_fn;
    void *text_user;
    struct {
        bool in_use;
        gfx_image_t img;
    } resources[GFX_PRIM_MAX_RESOURCES];
} gfx_prim_context_t;

static gfx_prim_context_t g_ctx;

static const int32_t gfx_identity[9] = {GFX_FX_ONE, 0, 0, 0, GFX_FX_ONE, 0, 0, 0, GFX_FX_ONE};

/* ------------------------------------------------------------------ */
/* Context setup                                                       */
/* ------------------------------------------------------------------ */

void gfx_prim_init(void) {
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.fb_bound = false;
    gfx_prim_begin_frame();
}

void gfx_prim_begin_frame(void) {
    g_ctx.state.blend = (uint8_t)GFX_BLEND_SRC;
    memcpy(g_ctx.state.matrix, gfx_identity, sizeof(g_ctx.state.matrix));
    gfx_prim_clip_reset();
}

void gfx_prim_set_framebuffer(const gfx_framebuffer_t *fb) {
    if (fb == NULL || fb->pixels == NULL) {
        g_ctx.fb_bound = false;
        memset(&g_ctx.fb, 0, sizeof(g_ctx.fb));
    } else {
        g_ctx.fb = *fb;
        g_ctx.fb_bound = true;
    }
    gfx_prim_begin_frame();
}

const gfx_state_t *gfx_prim_state(void) {
    return &g_ctx.state;
}

/* Build the painter for the current frame state. */
static gfx_painter_t gfx_prim_painter(void) {
    gfx_painter_t p;

    p.fb = g_ctx.fb;
    p.clip.x = g_ctx.state.clip_x;
    p.clip.y = g_ctx.state.clip_y;
    p.clip.w = g_ctx.state.clip_w;
    p.clip.h = g_ctx.state.clip_h;
    p.blend = (gfx_blend_mode_t)g_ctx.state.blend;
    return p;
}

/* ------------------------------------------------------------------ */
/* Draw ops                                                            */
/* ------------------------------------------------------------------ */

void gfx_prim_clear(uint16_t colour) {
    if (g_ctx.fb_bound) {
        gfx_raster_clear(&g_ctx.fb, colour);
    }
}

void gfx_prim_rect(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t colour) {
    const int32_t *m;
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
    gfx_painter_t p;

    if (!g_ctx.fb_bound) {
        return;
    }
    m = g_ctx.state.matrix;
    x0 = gfx_fx_map_x(m, x, y);
    y0 = gfx_fx_map_y(m, x, y);
    x1 = gfx_fx_map_x(m, x + (int32_t)w, y + (int32_t)h);
    y1 = gfx_fx_map_y(m, x + (int32_t)w, y + (int32_t)h);
    p = gfx_prim_painter();
    gfx_raster_fill_rect(&p, x0, y0, x1 - x0, y1 - y0, colour);
}

void gfx_prim_round_rect(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t colour, uint8_t r) {
    const int32_t *m;
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
    int32_t radius;
    gfx_painter_t p;

    if (!g_ctx.fb_bound) {
        return;
    }
    m = g_ctx.state.matrix;
    x0 = gfx_fx_map_x(m, x, y);
    y0 = gfx_fx_map_y(m, x, y);
    x1 = gfx_fx_map_x(m, x + (int32_t)w, y + (int32_t)h);
    y1 = gfx_fx_map_y(m, x + (int32_t)w, y + (int32_t)h);
    radius = r;
    /* Radius scales with a uniform transform only (reference rule). */
    if (gfx_fx_scale_x(m) == gfx_fx_scale_y(m)) {
        radius = radius * gfx_fx_scale_x(m);
    }
    if (radius < 0) {
        radius = 0;
    }
    p = gfx_prim_painter();
    gfx_raster_fill_round_rect(&p, x0, y0, x1 - x0, y1 - y0, radius, colour);
}

void gfx_prim_circle(int16_t cx, int16_t cy, uint16_t r, uint16_t colour) {
    const int32_t *m;
    int32_t gx;
    int32_t gy;
    int32_t radius;
    gfx_painter_t p;

    if (!g_ctx.fb_bound) {
        return;
    }
    m = g_ctx.state.matrix;
    gx = gfx_fx_map_x(m, cx, cy);
    gy = gfx_fx_map_y(m, cx, cy);
    radius = r;
    /* Goldens exercise circles under uniform scale only (reference rule).
     * int64 product: radius (u16) times a hostile scale (s32) wraps int32;
     * radii past GFX_DISC_MAX_R draw nothing, exactly like the raster
     * backstop (and the website's disc), so the wire cannot blow up the
     * O(r^2) loop. A negative (mirrored) scale keeps the old radius < 0
     * rule below, i.e. draws the r = 0 shape (nothing). */
    if (gfx_fx_scale_x(m) == gfx_fx_scale_y(m)) {
        int64_t scaled = (int64_t)radius * (int64_t)gfx_fx_scale_x(m);
        if (scaled > (int64_t)GFX_DISC_MAX_R) {
            return;
        }
        radius = (int32_t)(scaled < 0 ? 0 : scaled);
    } else if (radius > (int32_t)GFX_DISC_MAX_R) {
        return;
    }
    if (radius < 0) {
        radius = 0;
    }
    p = gfx_prim_painter();
    gfx_raster_fill_circle(&p, gx, gy, radius, colour);
}

void gfx_prim_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t width, uint16_t colour) {
    const int32_t *m;
    int32_t tx0;
    int32_t ty0;
    int32_t tx1;
    int32_t ty1;
    gfx_painter_t p;

    if (!g_ctx.fb_bound) {
        return;
    }
    m = g_ctx.state.matrix;
    tx0 = gfx_fx_map_x(m, x0, y0);
    ty0 = gfx_fx_map_y(m, x0, y0);
    tx1 = gfx_fx_map_x(m, x1, y1);
    ty1 = gfx_fx_map_y(m, x1, y1);
    p = gfx_prim_painter();
    gfx_raster_line(&p, tx0, ty0, tx1, ty1, width, colour);
}

void gfx_prim_triangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2,
                       uint16_t colour) {
    const int32_t *m;
    int32_t tx0;
    int32_t ty0;
    int32_t tx1;
    int32_t ty1;
    int32_t tx2;
    int32_t ty2;
    gfx_painter_t p;

    if (!g_ctx.fb_bound) {
        return;
    }
    m = g_ctx.state.matrix;
    tx0 = gfx_fx_map_x(m, x0, y0);
    ty0 = gfx_fx_map_y(m, x0, y0);
    tx1 = gfx_fx_map_x(m, x1, y1);
    ty1 = gfx_fx_map_y(m, x1, y1);
    tx2 = gfx_fx_map_x(m, x2, y2);
    ty2 = gfx_fx_map_y(m, x2, y2);
    p = gfx_prim_painter();
    gfx_raster_fill_triangle(&p, tx0, ty0, tx1, ty1, tx2, ty2, colour);
}

void gfx_prim_gradient_linear(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                              const gfx_gradient_stop_t *stops, uint8_t n) {
    const int32_t *m;
    int32_t tx0;
    int32_t ty0;
    int32_t tx1;
    int32_t ty1;
    gfx_painter_t p;

    if (!g_ctx.fb_bound) {
        return;
    }
    m = g_ctx.state.matrix;
    tx0 = gfx_fx_map_x(m, x0, y0);
    ty0 = gfx_fx_map_y(m, x0, y0);
    tx1 = gfx_fx_map_x(m, x1, y1);
    ty1 = gfx_fx_map_y(m, x1, y1);
    p = gfx_prim_painter();
    gfx_raster_gradient_linear(&p, tx0, ty0, tx1, ty1, stops, n);
}

void gfx_prim_gradient_radial(int16_t cx, int16_t cy, uint16_t r, const gfx_gradient_stop_t *stops,
                              uint8_t n) {
    const int32_t *m;
    int32_t gx;
    int32_t gy;
    gfx_painter_t p;

    if (!g_ctx.fb_bound) {
        return;
    }
    m = g_ctx.state.matrix;
    gx = gfx_fx_map_x(m, cx, cy);
    gy = gfx_fx_map_y(m, cx, cy);
    /* The radial gradient radius does NOT scale (reference behaviour). */
    p = gfx_prim_painter();
    gfx_raster_gradient_radial(&p, gx, gy, r, stops, n);
}

void gfx_prim_text(int16_t x, int16_t y, uint8_t font, uint8_t size, uint16_t colour,
                   const uint8_t *utf8, size_t len) {
    const int32_t *m;
    int32_t sx;
    int32_t sy;
    int32_t gx;
    int32_t gy;
    int32_t ox;
    size_t i;
    gfx_painter_t p;

    if (!g_ctx.fb_bound || g_ctx.text_fn == NULL || (len != 0U && utf8 == NULL)) {
        return; /* placeholder: no provider registered => draws nothing */
    }
    m = g_ctx.state.matrix;
    sx = gfx_fx_scale_x(m);
    sy = gfx_fx_scale_y(m);
    if (sx < 1 || sy < 1) {
        return; /* reference: a non-positive scale draws nothing */
    }
    gx = gfx_fx_map_x(m, x, y);
    gy = gfx_fx_map_y(m, x, y);
    p = gfx_prim_painter();
    ox = gx;
    for (i = 0U; i < len; ++i) {
        uint8_t ch = utf8[i];
        gfx_glyph_t glyph;
        int32_t advance = 0;
        if (ch < 0x20U) {
            continue; /* control byte: skipped without advance (atlas rule) */
        }
        if (!g_ctx.text_fn(g_ctx.text_user, font, size, ch, &glyph, &advance)) {
            continue; /* provider rejects the codepoint: no draw, no advance */
        }
        gfx_raster_glyph_scaled(&p, &glyph, ox, gy, sx, sy, colour);
        ox += advance * sx;
    }
}

void gfx_prim_blit(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t res, uint8_t alpha) {
    const gfx_image_t *img;
    const int32_t *m;
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
    int32_t dw;
    int32_t dh;
    gfx_painter_t p;

    if (!g_ctx.fb_bound) {
        return;
    }
    img = gfx_prim_resource(res);
    if (img == NULL) {
        return; /* missing resource draws nothing (v1 rule) */
    }
    m = g_ctx.state.matrix;
    x0 = gfx_fx_map_x(m, x, y);
    y0 = gfx_fx_map_y(m, x, y);
    x1 = gfx_fx_map_x(m, x + (int32_t)w, y + (int32_t)h);
    y1 = gfx_fx_map_y(m, x + (int32_t)w, y + (int32_t)h);
    dw = x1 - x0;
    dh = y1 - y0;
    if (dw <= 0 || dh <= 0) {
        return;
    }
    p = gfx_prim_painter();
    gfx_raster_blit(&p, img, x0, y0, dw, dh, alpha);
}

/* ------------------------------------------------------------------ */
/* State ops                                                           */
/* ------------------------------------------------------------------ */

void gfx_prim_clip(int16_t x, int16_t y, uint16_t w, uint16_t h) {
    int32_t nx0;
    int32_t ny0;
    int32_t nx1;
    int32_t ny1;

    nx0 = (int32_t)x;
    ny0 = (int32_t)y;
    nx1 = (int32_t)x + (int32_t)w;
    ny1 = (int32_t)y + (int32_t)h;
    if (nx0 < (int32_t)g_ctx.state.clip_x) {
        nx0 = g_ctx.state.clip_x;
    }
    if (ny0 < (int32_t)g_ctx.state.clip_y) {
        ny0 = g_ctx.state.clip_y;
    }
    if (nx1 > (int32_t)g_ctx.state.clip_x + (int32_t)g_ctx.state.clip_w) {
        nx1 = (int32_t)g_ctx.state.clip_x + (int32_t)g_ctx.state.clip_w;
    }
    if (ny1 > (int32_t)g_ctx.state.clip_y + (int32_t)g_ctx.state.clip_h) {
        ny1 = (int32_t)g_ctx.state.clip_y + (int32_t)g_ctx.state.clip_h;
    }
    if (nx1 < nx0 || ny1 < ny0) {
        g_ctx.state.clip_w = 0U;
        g_ctx.state.clip_h = 0U;
    } else {
        g_ctx.state.clip_x = (int16_t)nx0;
        g_ctx.state.clip_y = (int16_t)ny0;
        g_ctx.state.clip_w = (uint16_t)(nx1 - nx0);
        g_ctx.state.clip_h = (uint16_t)(ny1 - ny0);
    }
}

void gfx_prim_clip_reset(void) {
    if (g_ctx.fb_bound) {
        g_ctx.state.clip_x = 0;
        g_ctx.state.clip_y = 0;
        g_ctx.state.clip_w = (uint16_t)g_ctx.fb.width;
        g_ctx.state.clip_h = (uint16_t)g_ctx.fb.height;
    } else {
        g_ctx.state.clip_x = 0;
        g_ctx.state.clip_y = 0;
        g_ctx.state.clip_w = 0U;
        g_ctx.state.clip_h = 0U;
    }
}

void gfx_prim_blend_mode(uint8_t mode) {
    g_ctx.state.blend = mode;
}

void gfx_prim_transform(const int32_t matrix[9]) {
    if (matrix != NULL) {
        memcpy(g_ctx.state.matrix, matrix, sizeof(g_ctx.state.matrix));
    }
}

void gfx_prim_transform_reset(void) {
    memcpy(g_ctx.state.matrix, gfx_identity, sizeof(g_ctx.state.matrix));
}

/* ------------------------------------------------------------------ */
/* Retained resources                                                  */
/* ------------------------------------------------------------------ */

bool gfx_prim_resource_register(uint16_t res, const gfx_image_t *img) {
    if (res >= GFX_PRIM_MAX_RESOURCES || img == NULL) {
        return false;
    }
    g_ctx.resources[res].in_use = true;
    g_ctx.resources[res].img = *img;
    return true;
}

bool gfx_prim_resource_unregister(uint16_t res) {
    if (res >= GFX_PRIM_MAX_RESOURCES) {
        return false;
    }
    g_ctx.resources[res].in_use = false;
    return true;
}

const gfx_image_t *gfx_prim_resource(uint16_t res) {
    if (res >= GFX_PRIM_MAX_RESOURCES || !g_ctx.resources[res].in_use) {
        return NULL;
    }
    return &g_ctx.resources[res].img;
}

void gfx_prim_set_text_glyph_fn(gfx_text_glyph_fn fn, void *user) {
    g_ctx.text_fn = fn;
    g_ctx.text_user = user;
}
