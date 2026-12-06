/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 1 - software rasteriser (docs/GYRFALCON.md section 4).
 *
 * Span-based rasterisers over a gfx_framebuffer_t. Every function is pure:
 * it takes the framebuffer + clip + blend state (a gfx_painter_t) and the
 * geometry inline, writes pixels, and returns. No hidden state, no malloc,
 * no float. All coordinates are in DEVICE space - the 16.16 transform is
 * applied by layer 2 (gyrfalcon_prim) before calling in, exactly like the
 * desktop reference client transforms geometry first and then rasterises.
 *
 * Pixel semantics are frozen to the golden fixture corpus
 * (tests/fixtures/kdp_v4/golden, committed PPM data) and the
 * desktop reference client (desktop/kdp_client.c) - where those two
 * agree, that is the spec:
 *
 *   * Circle/rounded-rect: integer midpoint at the doubled pixel centre,
 *     (2px+1-2cx)^2 + (2py+1-2cy)^2 <= (2r)^2.
 *   * Line: integer Bresenham (both endpoints); thickness draws `width`
 *     parallel lines at perpendicular offsets -((w-1)/2) .. w/2 with unit
 *     step (-dy, dx)/gcd(|dx|,|dy|); zero length draws one pixel.
 *   * Triangle: fixed-point edge functions at the doubled pixel centre;
 *     CCW winding (vertices swapped if needed), inside iff all three edge
 *     values >= 0; zero area draws nothing.
 *   * Gradients cover the current clip region. Linear: integer projection
 *     onto the axis, value = clamp(t,0,1)*255 (axis length 0 => 255).
 *     Radial: value = isqrt((d^2*255^2)/r^2) at the doubled pixel centre,
 *     255 beyond r. Stops interpolate per RGB565 channel (5/6/5) in 16.16
 *     with round-half-up.
 *   * BLIT: nearest-neighbour sx = (px-x0)*sw/dw, effective alpha
 *     plane_alpha*alpha/255, skip 0 / replace 255 / else blend.
 *   * Blend: SRC (0) replaces ignoring alpha; SRC_OVER / SRC_IN use the
 *     truncating channel formula dst = (src*a + dst*(255-a)) / 255.
 *
 * Anti-aliasing is OFF in v2.0 (docs/GYRFALCON.md section 4).
 */
#ifndef AP510_GYRFALCON_RASTER_H
#define AP510_GYRFALCON_RASTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gyrfalcon_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Framebuffer / painter                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    uint16_t *pixels; /* RGB565, row-major */
    int32_t stride;   /* pixels per row (>= width) */
    int32_t width;
    int32_t height;
} gfx_framebuffer_t;

/* Blend modes, matching the v7 STYLE.blend field exactly (src/kdp_protocol.h). */
typedef enum {
    GFX_BLEND_SRC = 0,      /* replace, ignoring alpha (default) */
    GFX_BLEND_SRC_OVER = 1, /* alpha compositing over an opaque canvas */
    GFX_BLEND_SRC_IN = 2    /* opaque canvas: identical to SRC_OVER */
} gfx_blend_mode_t;

/*
 * The raster context: framebuffer + device-space clip + blend mode. Layer 2
 * builds one painter per draw op from its gfx_state_t. The clip is
 * device-space and is NEVER transformed.
 */
typedef struct {
    gfx_framebuffer_t fb;
    gfx_rect_t clip;
    gfx_blend_mode_t blend;
} gfx_painter_t;

/*
 * Composite one pixel through the painter's canvas bounds, clip and blend
 * mode. This is the single write path for every rasteriser (the exact
 * put_px() of the desktop reference client).
 */
void gfx_raster_put_px(gfx_painter_t *painter, int32_t x, int32_t y, uint16_t colour,
                       uint8_t alpha);

/*
 * Truncating channel-wise blend in RGB565 space:
 * dst = (src*a + dst*(255-a)) / 255 per channel (5/6/5), matching
 * src/kdp_images.c blend_rgb565() and the fixture generator.
 */
uint16_t gfx_raster_blend_rgb565(uint16_t src, uint16_t dst, unsigned int alpha);

/* Fill the whole framebuffer regardless of clip (KDP CLEAR semantics). */
void gfx_raster_clear(const gfx_framebuffer_t *fb, uint16_t colour);

/* ------------------------------------------------------------------ */
/* Geometry helpers (doubled-pixel-centre midpoint)                    */
/* ------------------------------------------------------------------ */

/*
 * Doubled-pixel-centre midpoint test for the filled circle (cx, cy, r):
 * (2px+1-2cx)^2 + (2py+1-2cy)^2 <= (2r)^2. Also the corner test for the
 * rounded rect. r may be negative (treated as 0 by callers).
 */
bool gfx_raster_in_arc(int32_t px, int32_t py, int32_t cx, int32_t cy, int32_t r);

/* ------------------------------------------------------------------ */
/* Filled primitives                                                   */
/* ------------------------------------------------------------------ */

/*
 * Axis-aligned filled rect over the half-open range [x, x+w) x [y, y+h).
 * x1 < x0 or y1 < y0 (mirrored geometry) is normalised first, matching the
 * desktop reference: negative w/h may not be passed in.
 */
void gfx_raster_fill_rect(gfx_painter_t *painter, int32_t x, int32_t y, int32_t w, int32_t h,
                          uint16_t colour);

/*
 * Filled rounded rect: rect with the four corners cut by arcs of radius r
 * centred at (x+r, y+r), (x+w-1-r, y+r), (x+r, y+h-1-r), (x+w-1-r,
 * y+h-1-r). Pixels inside a corner zone must also lie inside that corner's
 * arc; r <= 0 degenerates to a plain rect.
 */
void gfx_raster_fill_round_rect(gfx_painter_t *painter, int32_t x, int32_t y, int32_t w, int32_t h,
                                int32_t r, uint16_t colour);

/* Filled circle by the doubled-pixel-centre midpoint test. */
void gfx_raster_fill_circle(gfx_painter_t *painter, int32_t cx, int32_t cy, int32_t r,
                            uint16_t colour);

/* Filled triangle, CCW edge functions at the doubled pixel centre. A
 * degenerate (zero-area) triangle draws nothing. */
void gfx_raster_fill_triangle(gfx_painter_t *painter, int32_t x0, int32_t y0, int32_t x1,
                              int32_t y1, int32_t x2, int32_t y2, uint16_t colour);

/* ------------------------------------------------------------------ */
/* Lines                                                               */
/* ------------------------------------------------------------------ */

/*
 * Line from (x0,y0) to (x1,y1) with thickness `width` (>= 1): integer
 * Bresenham, both endpoints plotted. The thickness draws `width` parallel
 * lines at perpendicular offsets -((width-1)/2) .. width/2 with unit step
 * (-dy, dx)/gcd(|dx|,|dy|). Zero length draws a single pixel.
 */
void gfx_raster_line(gfx_painter_t *painter, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                     int32_t width, uint16_t colour);

/* ------------------------------------------------------------------ */
/* Gradients                                                           */
/* ------------------------------------------------------------------ */

/* Gradient stop: pos 0..255 (fraction of the gradient), colour RGB565.
 * Mirrors kdp_gradient_stop_t / the wire layout byte-for-byte. */
typedef struct {
    uint8_t pos;
    uint16_t colour;
} gfx_gradient_stop_t;

/* Interpolate the gradient colour at a 0..255 position across the stops
 * (sorted ascending; value clamped to [first, last]). Per-RGB565-channel
 * interpolation in 16.16 with round-half-up. stop_count 0 yields black. */
uint16_t gfx_raster_stop_colour(const gfx_gradient_stop_t *stops, int stop_count, int value);

/*
 * Linear gradient from (x0,y0) to (x1,y1). Covers the painter's clip region
 * (the desktop reference iterates the clip, not a bounding box). The axis
 * projection is integer: value = clamp(((px-x0)*vx + (py-y0)*vy) / (vx^2 +
 * vy^2), 0, 1) * 255; a zero-length axis yields value 255 everywhere.
 */
void gfx_raster_gradient_linear(gfx_painter_t *painter, int32_t x0, int32_t y0, int32_t x1,
                                int32_t y1, const gfx_gradient_stop_t *stops, int stop_count);

/*
 * Radial gradient centred at (cx, cy) with radius r. Covers the painter's
 * clip region. value = isqrt((d^2 * 255^2) / (2r)^2) at the doubled pixel
 * centre; 255 at or beyond r.
 */
void gfx_raster_gradient_radial(gfx_painter_t *painter, int32_t cx, int32_t cy, int32_t r,
                                const gfx_gradient_stop_t *stops, int stop_count);

/* ------------------------------------------------------------------ */
/* Glyphs and images                                                   */
/* ------------------------------------------------------------------ */

/* Glyph formats for gfx_glyph_t. */
#define GFX_GLYPH_1BIT 0U   /* 1 bit per pixel, alpha 0 or 255 */
#define GFX_GLYPH_ALPHA8 1U /* 1 byte per pixel, alpha 0..255 */

/*
 * A single rasterised glyph, defined here so the font wave
 * (src/gyrfalcon_font.*, later) can build against a frozen shape.
 *
 * `data` layout by format:
 *   GFX_GLYPH_1BIT:   width*height bits, row-major, each row padded to a
 *                     byte boundary, bit 7 (MSB) of the first byte of a row
 *                     is the leftmost pixel (a set bit draws `colour`).
 *   GFX_GLYPH_ALPHA8: width*height bytes, row-major, one alpha per pixel.
 *
 * advance/bearing_x/bearing_y are metrics for the font wave; the rasteriser
 * itself draws the bitmap at the requested origin and ignores them.
 */
typedef struct {
    uint16_t width;      /* glyph width in pixels */
    uint16_t height;     /* glyph height in pixels */
    uint8_t format;      /* GFX_GLYPH_1BIT or GFX_GLYPH_ALPHA8 */
    uint8_t reserved;    /* 0 */
    const uint8_t *data; /* bitmap */
    uint8_t advance;     /* advance width in pixels (metrics) */
    int8_t bearing_x;    /* left bearing (metrics) */
    int8_t bearing_y;    /* top bearing (metrics) */
} gfx_glyph_t;

/*
 * Blit one glyph at (x, y) tinted by `colour`; set/alpha pixels composite
 * with the glyph alpha (1-bit: 255; ALPHA8: the stored byte), transparent
 * pixels are skipped. The clip and blend of the painter apply.
 */
void gfx_raster_glyph(gfx_painter_t *painter, const gfx_glyph_t *glyph, int32_t x, int32_t y,
                      uint16_t colour);

/*
 * Scaled variant: draws the glyph at (x, y) scaled by the integer factors
 * (sx, sy) >= 1, sampling the source bitmap at px/sx, py/sy (the reference
 * atlas-text rule; a non-positive scale draws nothing).
 */
void gfx_raster_glyph_scaled(gfx_painter_t *painter, const gfx_glyph_t *glyph, int32_t x, int32_t y,
                             int32_t sx, int32_t sy, uint16_t colour);

/* Image formats for gfx_image_t, matching KDP_RES_FMT_*. */
#define GFX_IMAGE_RGB565 0U  /* width*height*2 bytes, RGB565 row-major */
#define GFX_IMAGE_RGB565A 1U /* RGB565 plane + width*height alpha bytes */

/* A decoded image resource (RGB565 or RGB565A). */
typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t format;      /* GFX_IMAGE_RGB565 or GFX_IMAGE_RGB565A */
    uint8_t reserved;    /* 0 */
    const uint8_t *data; /* RGB565 plane; RGB565A appends an alpha plane */
} gfx_image_t;

/*
 * Nearest-neighbour blit of `img` scaled to the destination rect
 * [x, x+w) x [y, y+h). sx = (px-x)*sw/dw, sy = (py-y)*sh/dh (integer,
 * truncating). For RGB565A the effective alpha is plane_alpha*alpha/255;
 * for RGB565 it is `alpha`. A zero w/h (or transformed to zero) draws
 * nothing. Missing data or unsupported format draws nothing.
 */
void gfx_raster_blit(gfx_painter_t *painter, const gfx_image_t *img, int32_t x, int32_t y,
                     int32_t w, int32_t h, uint8_t alpha);

#ifdef __cplusplus
}
#endif

#endif /* AP510_GYRFALCON_RASTER_H */
