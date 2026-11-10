/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 1 (software rasteriser) host tests.
 *
 * Every golden below was computed by hand from the frozen semantics of
 * tools/kdp_v2_fixtures.py and desktop/kdp_v2_client.c (doubled-pixel-
 * centre midpoint circles, integer Bresenham + parallel width offsets,
 * CCW edge functions at the doubled centre, truncating 16.16 gradient
 * stop stepping, per-channel truncating blend, nearest-neighbour blit).
 * The same formulas are also cross-checked against the golden PPM corpus
 * in tests/fixtures/kdp_v2 via the parity flow (P1 gate).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_raster.h"

#define W 64U
#define H 64U

static uint16_t g_canvas[W * H];

static void reset_canvas(uint16_t colour) {
    for (size_t i = 0U; i < W * H; ++i) {
        g_canvas[i] = colour;
    }
}

static uint16_t px(int32_t x, int32_t y) {
    return g_canvas[(size_t)y * W + (size_t)x];
}

/* Pixels on the 64x64 canvas that differ from the background. */
static unsigned count_drawn(uint16_t bg) {
    unsigned n = 0U;

    for (size_t i = 0U; i < W * H; ++i) {
        if (g_canvas[i] != bg) {
            ++n;
        }
    }
    return n;
}

static gfx_framebuffer_t fb_of(void) {
    gfx_framebuffer_t fb;

    fb.pixels = g_canvas;
    fb.stride = (int32_t)W;
    fb.width = (int32_t)W;
    fb.height = (int32_t)H;
    return fb;
}

static gfx_painter_t full_painter(gfx_blend_mode_t blend) {
    gfx_painter_t p;

    p.fb = fb_of();
    p.clip.x = 0;
    p.clip.y = 0;
    p.clip.w = (int32_t)W;
    p.clip.h = (int32_t)H;
    p.blend = blend;
    return p;
}

/* ---- rect -------------------------------------------------------- */

static void test_rect(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_rect(&p, 2, 2, 4, 4, 0xF800U);
    assert(px(1, 1) == 0xAAAAU);
    assert(px(2, 2) == 0xF800U);
    assert(px(5, 5) == 0xF800U);
    assert(px(6, 6) == 0xAAAAU);
    assert(px(2, 6) == 0xAAAAU);

    /* Partly offscreen (negative origin): visible part clipped by canvas. */
    gfx_raster_fill_rect(&p, -2, -2, 8, 8, 0x07E0U);
    assert(px(0, 0) == 0x07E0U);
    assert(px(5, 5) == 0x07E0U);
    assert(px(6, 0) == 0xAAAAU);
    assert(px(0, 6) == 0xAAAAU);

    /* Fully offscreen: draws nothing. */
    reset_canvas(0xAAAAU);
    gfx_raster_fill_rect(&p, 70, 70, 4, 4, 0x001FU);
    assert(px(10, 10) == 0xAAAAU);
    assert(px(63, 63) == 0xAAAAU);
}

/* ---- circle ------------------------------------------------------ */

static void test_circle_r1(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    /* Doubled-centre midpoint at r=1: centres at Chebyshev distance 1 ->
     * (2px+1-2cx)^2 <= 4 covers px,cx in {2,3} x {2,3}, a 2x2 block. */
    reset_canvas(0xAAAAU);
    gfx_raster_fill_circle(&p, 3, 3, 1, 0xF800U);
    for (int32_t dy = 2; dy <= 3; ++dy) {
        for (int32_t dx = 2; dx <= 3; ++dx) {
            assert(px(dx, dy) == 0xF800U);
        }
    }
    assert(px(4, 3) == 0xAAAAU); /* dx2=3 -> 9 > 4 */
    assert(px(1, 3) == 0xAAAAU); /* dx2=-3 -> 9 > 4 */
    assert(px(3, 4) == 0xAAAAU);
    assert(px(3, 1) == 0xAAAAU);
}

static void test_circle_r20(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0x0000U);
    gfx_raster_fill_circle(&p, 30, 30, 20, 0x07FFU);
    assert(px(30, 30) == 0x07FFU);
    assert(px(30, 10) == 0x07FFU); /* top: dy2=-39, 1522 <= 1600 */
    assert(px(30, 9) == 0x0000U);  /* above: dy2=-41, 1682 > 1600 */
    assert(px(49, 30) == 0x07FFU); /* right: dx2=39, 1522 <= 1600 */
    assert(px(50, 30) == 0x0000U); /* beyond: dx2=41, 1682 > 1600 */
    assert(px(10, 10) == 0x0000U); /* bbox corner outside the arc */
    assert(px(30, 50) == 0x0000U); /* bottom outside */
}

static void test_circle_offscreen(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_circle(&p, 80, 80, 10, 0xF800U);
    assert(px(63, 63) == 0xAAAAU);
    assert(px(0, 0) == 0xAAAAU);
}

/* ---- rounded rect ------------------------------------------------ */

static void test_round_rect(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_round_rect(&p, 1, 1, 10, 10, 3, 0xFBE0U);
    /* Corner (1,1) is outside the arc (dx2^2+dy2^2 = 50 > 36). */
    assert(px(1, 1) == 0xAAAAU);
    /* (2,2): 18 <= 36, inside. */
    assert(px(2, 2) == 0xFBE0U);
    /* Body pixels are always filled. */
    assert(px(4, 4) == 0xFBE0U);
    assert(px(7, 3) == 0xFBE0U);
    /* Lower-left corner arc: (1,8): 34 <= 36, inside. */
    assert(px(1, 8) == 0xFBE0U);
    /* (1,9): 50 > 36, outside. */
    assert(px(1, 9) == 0xAAAAU);
    /* Lower-right corner (10,10) is outside. */
    assert(px(10, 10) == 0xAAAAU);
    assert(px(6, 5) == 0xFBE0U);
}

/* ---- lines ------------------------------------------------------- */

static void test_line_horizontal(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_line(&p, 1, 2, 6, 2, 1, 0xFFFFU);
    for (int32_t x = 1; x <= 6; ++x) {
        assert(px(x, 2) == 0xFFFFU);
    }
    assert(px(0, 2) == 0xAAAAU);
    assert(px(7, 2) == 0xAAAAU);
    assert(px(3, 3) == 0xAAAAU);
}

static void test_line_vertical(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_line(&p, 3, 1, 3, 5, 1, 0xFFFFU);
    for (int32_t y = 1; y <= 5; ++y) {
        assert(px(3, y) == 0xFFFFU);
    }
    assert(px(3, 0) == 0xAAAAU);
    assert(px(3, 6) == 0xAAAAU);
    assert(px(2, 3) == 0xAAAAU);
}

static void test_line_diagonal(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_line(&p, 0, 0, 5, 5, 1, 0xFFFFU);
    for (int32_t i = 0; i <= 5; ++i) {
        assert(px(i, i) == 0xFFFFU);
    }
    assert(px(5, 4) == 0xAAAAU);
    assert(px(1, 0) == 0xAAAAU);
}

static void test_line_width(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    /* Horizontal width 3: parallel offsets k in {-1,0,1} -> rows 3..5. */
    gfx_raster_line(&p, 0, 4, 8, 4, 3, 0xFFFFU);
    for (int32_t y = 3; y <= 5; ++y) {
        for (int32_t x = 0; x <= 8; ++x) {
            assert(px(x, y) == 0xFFFFU);
        }
    }
    assert(px(4, 2) == 0xAAAAU);
    assert(px(4, 6) == 0xAAAAU);

    /* Zero length: a single pixel (width ignored). */
    reset_canvas(0xAAAAU);
    gfx_raster_line(&p, 4, 4, 4, 4, 5, 0x001FU);
    assert(px(4, 4) == 0x001FU);
    assert(px(4, 3) == 0xAAAAU);
}

/* ---- triangles --------------------------------------------------- */

static void test_triangle_right(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    /* Right triangle (1,1),(8,1),(1,8): CCW. The doubled-centre rule
     * excludes the two hypotenuse/vertex pixels whose centres fall
     * outside the edge lines - this is the fixture semantics. */
    gfx_raster_fill_triangle(&p, 1, 1, 8, 1, 1, 8, 0x07E0U);
    assert(px(1, 1) == 0x07E0U);
    assert(px(2, 1) == 0x07E0U);
    assert(px(4, 4) == 0x07E0U);
    assert(px(1, 2) == 0x07E0U);
    assert(px(8, 8) == 0xAAAAU);
    assert(px(1, 8) == 0xAAAAU); /* vertex pixel centre outside e1 */
    assert(px(8, 1) == 0xAAAAU); /* vertex pixel centre outside e1 */
    assert(px(8, 2) == 0xAAAAU);
    assert(px(5, 6) == 0xAAAAU);
}

static void test_triangle_degenerate(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_triangle(&p, 10, 10, 10, 10, 20, 20, 0x001FU);
    gfx_raster_fill_triangle(&p, 0, 0, 50, 50, 100, 100, 0xFFFFU); /* collinear */
    assert(px(10, 10) == 0xAAAAU);
    assert(px(20, 20) == 0xAAAAU);
    assert(px(0, 0) == 0xAAAAU);
}

static void test_triangle_clipped(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    /* Mostly offscreen triangle: only the canvas region is written. */
    gfx_raster_fill_triangle(&p, -5, -5, 9, 0, 0, 9, 0xF81FU);
    assert(px(0, 0) == 0xF81FU);
    assert(px(1, 0) == 0xF81FU);
    assert(px(9, 0) == 0xAAAAU);
    assert(px(0, 9) == 0xAAAAU);
}

/* ---- gradients --------------------------------------------------- */

static void test_gradient_linear(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);
    const gfx_gradient_stop_t stops[2] = {{0U, 0x0000U}, {255U, 0xFFFFU}};

    reset_canvas(0x0000U);
    gfx_raster_gradient_linear(&p, 0, 0, 10, 0, stops, 2);
    /* value = clamp((px*10*255)/100). */
    assert(px(0, 0) == 0x0000U);
    assert(px(1, 0) == 0x18C3U);  /* value 25, frac 6425 -> r3 g6 b3 */
    assert(px(9, 0) == 0xE73CU);  /* value 229, frac 58853 -> r28 g57 b28 */
    assert(px(15, 0) == 0xFFFFU); /* clamped at 255 */
    assert(px(63, 0) == 0xFFFFU);
    /* The axis is horizontal so every row carries the same value. */
    assert(px(1, 40) == 0x18C3U);
}

static void test_gradient_radial(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);
    const gfx_gradient_stop_t stops[2] = {{0U, 0xFFFFU}, {255U, 0x0000U}};

    reset_canvas(0x0000U);
    gfx_raster_gradient_radial(&p, 6, 6, 4, stops, 2);
    /* Centre (6,6): d2=2 -> v=2032 -> value 45 -> interp 0xFFFF->0x0000. */
    assert(px(6, 6) == 0xD69AU);
    /* (2,6): d2=50 -> v=50800 -> value 225 -> r4 g7 b4 = 0x20E4. */
    assert(px(2, 6) == 0x20E4U);
    /* (10,6): d2=82 >= r2=64 -> value 255 -> last stop 0x0000. */
    assert(px(10, 6) == 0x0000U);
    assert(px(0, 6) == 0x0000U);
    assert(px(6, 0) == 0x0000U);
}

/* ---- merge item 2: overflow, caps, disc rule ---------------------- */

/*
 * Merge defect §5.3: fill_rect computed `x + w` in int32, which wraps at
 * the INT32 boundary (signed overflow is UB; in practice the wrapped end
 * mirrors and the rect paints ~4G pixels of garbage). Ends are int64 now:
 * INT32-boundary origins are fully offscreen and draw nothing, and the
 * run completes (it must not hang or trap under UBSan).
 */
static void test_rect_overflow_clamped(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_rect(&p, INT32_MAX, 0, 1, 1, 0xF800U);
    gfx_raster_fill_rect(&p, INT32_MAX - 3, 8, 10, 4, 0xF800U);
    gfx_raster_fill_rect(&p, INT32_MIN, 0, 4, 4, 0xF800U);
    gfx_raster_fill_rect(&p, 0, INT32_MAX, 4, 4, 0xF800U);
    gfx_raster_fill_rect(&p, 0, INT32_MIN, 4, 4, 0xF800U);
    gfx_raster_fill_rect(&p, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX, 0xF800U);
    assert(count_drawn(0xAAAAU) == 0U);
    assert(px(0, 0) == 0xAAAAU);
    assert(px(63, 63) == 0xAAAAU);
}

/*
 * Website cap GFX_RECT_MAX_SIDE ported to the engine: absurd extents draw
 * nothing (website rect.c rejects the same way). The boundary itself still
 * paints: (0,0,4096,1) covers row 0 of the 64-wide canvas.
 */
static void test_rect_cap(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_rect(&p, 0, 0, GFX_RECT_MAX_SIDE + 1, 4, 0xF800U);
    gfx_raster_fill_rect(&p, 0, 0, 4, GFX_RECT_MAX_SIDE + 1, 0xF800U);
    gfx_raster_fill_rect(&p, 0, 0, GFX_RECT_MAX_SIDE + 1, GFX_RECT_MAX_SIDE + 1, 0xF800U);
    assert(count_drawn(0xAAAAU) == 0U);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_rect(&p, 0, 0, GFX_RECT_MAX_SIDE, 1, 0x07E0U);
    assert(count_drawn(0xAAAAU) == 64U);
    for (int32_t x = 0; x < 64; ++x) {
        assert(px(x, 0) == 0x07E0U);
    }
    assert(px(0, 1) == 0xAAAAU);
}

/*
 * Negative geometry is OPEN (owner decision, see RASTER_MERGE_REPORT §5):
 * the website no-ops on w/h <= 0 while the engine mirrors. This test pins
 * the ENGINE side only so a future decision has a failing-then-passing
 * gate either way; it chooses nothing.
 */
static void test_rect_negative_open(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    /* Engine mirrors today: (8,8,-3,4) paints [5,8) x [8,12), 12 px. The
     * website draws 0 px for the same inputs (digest R04). */
    reset_canvas(0xAAAAU);
    gfx_raster_fill_rect(&p, 8, 8, -3, 4, 0xF800U);
    assert(count_drawn(0xAAAAU) == 12U);
    assert(px(5, 8) == 0xF800U);
    assert(px(7, 11) == 0xF800U);
    assert(px(8, 8) == 0xAAAAU);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_rect(&p, 12, 12, -4, -4, 0xF800U);
    assert(count_drawn(0xAAAAU) == 16U);

    /* Zero extents agree (both draw nothing): not part of the dispute. */
    reset_canvas(0xAAAAU);
    gfx_raster_fill_rect(&p, 8, 8, 0, 4, 0xF800U);
    gfx_raster_fill_rect(&p, 8, 8, 4, 0, 0xF800U);
    assert(count_drawn(0xAAAAU) == 0U);
}

/* Engine pixel-centre disc census: fill_circle counts at (32,32), r=0..8. */
static unsigned engine_disc_count(int32_t cx, int32_t cy, int32_t r) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0x0000U);
    gfx_raster_fill_circle(&p, cx, cy, r, 0xFFFFU);
    return count_drawn(0x0000U);
}

/*
 * Website lattice rule (WEBSITE/packages/gyrfalcon/src/disc.c, both the
 * mono and colour paths): dx = floor(sqrt(r^2 - dy^2)) rows. Kept here as
 * the SUPERSEDED reference the merge retires.
 */
static unsigned lattice_disc_count(int r) {
    unsigned n = 0U;

    for (int dy = -r; dy <= r; ++dy) {
        int rem = r * r - dy * dy;
        int dx = 0;
        while ((dx + 1) * (dx + 1) <= rem) {
            ++dx;
        }
        n += (unsigned)(2 * dx + 1);
    }
    return n;
}

/*
 * Merge item 2, disc: the engine's pixel-centre rule wins; the website's
 * 13 px lattice at r=2 is superseded.
 *
 * CORRECTION to GYRFALCON_MERGE.md §2 / DISPLAY.md §8, recorded here so
 * the suite guards it: those notes claim "at r=2: 5 px vs 13 px". The
 * 13 px website figure reproduces (lattice_disc_count(2) == 13), but no
 * engine-side implementation renders 5 px at r=2 — the firmware rasteriser
 * (in_arc), the desktop client, and the fixture generator all render
 * 12 px (doubled-centre test, verified by the digest pair and by hand).
 * No radius renders 5 px under the pixel-centre rule (r=0..8 give
 * 0,4,12,32,52,80,112,156,208); 5 px is the LATTICE count at r=1. The
 * divergence is real (12 vs 13 at r=2, the half-pixel column), only
 * smaller than stated, and the decision is unchanged: engine wins.
 */
static void test_disc_r2_pixel_centre(void) {
    static const unsigned engine_counts[9] = {0U,  4U,  12U, 32U, 52U,
                                              80U, 112U, 156U, 208U};
    static const unsigned lattice_counts[9] = {1U,  5U,  13U, 29U, 49U,
                                               81U, 113U, 149U, 197U};
    int r;

    for (r = 0; r <= 8; ++r) {
        assert(engine_disc_count(32, 32, r) == engine_counts[r]);
        assert(lattice_disc_count(r) == lattice_counts[r]);
    }
    /* The merge sentence, corrected: engine 12, website 13, divergent. */
    assert(engine_disc_count(32, 32, 2) == 12U);
    assert(lattice_disc_count(2) == 13U);
    assert(engine_disc_count(32, 32, 2) != lattice_disc_count(2));
}

/*
 * Disc caps and extremes: r past GFX_DISC_MAX_R draws nothing (website
 * disc.c rejects the same way); extreme centres are fully offscreen and
 * complete without wrapping; negative r draws the r = 0 shape (nothing),
 * which coincides with the website's no-op (digest D13 agrees).
 */
static void test_disc_cap_and_extreme(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_circle(&p, 32, 32, GFX_DISC_MAX_R + 1, 0xF800U);
    gfx_raster_fill_circle(&p, 32, 32, INT32_MAX, 0xF800U);
    gfx_raster_fill_circle(&p, INT32_MAX, INT32_MAX, 5, 0xF800U);
    gfx_raster_fill_circle(&p, INT32_MIN, INT32_MIN, 5, 0xF800U);
    gfx_raster_fill_circle(&p, 32, 32, -3, 0xF800U);
    gfx_raster_fill_circle(&p, 32, 32, -2147483647 - 1, 0xF800U);
    assert(count_drawn(0xAAAAU) == 0U);

    /* r = 0 draws nothing under the pixel-centre rule (differs from the
     * website's single pixel: digest D00). */
    assert(engine_disc_count(32, 32, 0) == 0U);
}

/* Round-rect extremes use the same int64/cap hardening: fully offscreen or
 * absurd inputs draw nothing and terminate. */
static void test_round_rect_extreme(void) {
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_fill_round_rect(&p, INT32_MAX - 3, 8, 10, 4, 2, 0xF800U);
    gfx_raster_fill_round_rect(&p, 0, 0, GFX_RECT_MAX_SIDE + 1, 8, 2, 0xF800U);
    gfx_raster_fill_round_rect(&p, 4, 4, 8, 8, GFX_DISC_MAX_R + 1, 0xF800U);
    assert(count_drawn(0xAAAAU) == 0U);

    /* Ordinary path untouched: r = 0 degenerates to a plain rect. */
    reset_canvas(0xAAAAU);
    gfx_raster_fill_round_rect(&p, 2, 2, 4, 4, 0, 0xF800U);
    assert(count_drawn(0xAAAAU) == 16U);
}

/* ---- blend / glyph / blit ---------------------------------------- */

static void test_blend_rgb565(void) {
    /* dst = (src*a + dst*(255-a))/255, truncating per channel. */
    assert(gfx_raster_blend_rgb565(0xF800U, 0x001FU, 255U) == 0xF800U);
    assert(gfx_raster_blend_rgb565(0xF800U, 0x001FU, 0U) == 0x001FU);
    assert(gfx_raster_blend_rgb565(0xF800U, 0x001FU, 128U) == 0x780FU);
    assert(gfx_raster_blend_rgb565(0x07E0U, 0x0000U, 128U) == 0x03E0U);
}

static void test_glyph_1bit(void) {
    /* 3x3 ring, 1-bit packed rows: MSB is the leftmost pixel. */
    static const uint8_t data[3] = {0xE0U, 0xA0U, 0xE0U};
    const gfx_glyph_t glyph = {3U, 3U, GFX_GLYPH_1BIT, 0U, data, 4U, 0, 0};
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0xAAAAU);
    gfx_raster_glyph(&p, &glyph, 1, 1, 0xFFFFU);
    assert(px(1, 1) == 0xFFFFU);
    assert(px(2, 1) == 0xFFFFU);
    assert(px(3, 1) == 0xFFFFU);
    assert(px(1, 2) == 0xFFFFU);
    assert(px(2, 2) == 0xAAAAU);
    assert(px(3, 2) == 0xFFFFU);
    assert(px(1, 3) == 0xFFFFU);
    assert(px(3, 3) == 0xFFFFU);
    assert(px(4, 1) == 0xAAAAU);
    assert(px(1, 4) == 0xAAAAU);
}

static void test_glyph_alpha8_blend(void) {
    /* 1x1 glyph at alpha 128 over black with SRC_OVER. */
    static const uint8_t data[1] = {128U};
    const gfx_glyph_t glyph = {1U, 1U, GFX_GLYPH_ALPHA8, 0U, data, 2U, 0, 0};
    gfx_painter_t p = full_painter(GFX_BLEND_SRC_OVER);

    reset_canvas(0x0000U);
    gfx_raster_glyph(&p, &glyph, 0, 0, 0xF800U);
    /* (31*128)/255 = 15 -> 0x7800. */
    assert(px(0, 0) == 0x7800U);
}

static void test_blit_rgb565a(void) {
    /* 2x2 RGB565A image: red/128, green/255, blue/128, white/0. */
    static const uint8_t data[12] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00,
                                     0xFF, 0xFF, 0x80, 0xFF, 0x80, 0x00};
    const gfx_image_t img = {2U, 2U, GFX_IMAGE_RGB565A, 0U, data};

    /* SRC blend: alpha is ignored, only plane==0 skips. */
    {
        gfx_painter_t p = full_painter(GFX_BLEND_SRC);

        reset_canvas(0x0000U);
        gfx_raster_blit(&p, &img, 1, 1, 2, 2, 255U);
        assert(px(1, 1) == 0xF800U);
        assert(px(2, 1) == 0x07E0U);
        assert(px(1, 2) == 0x001FU);
        assert(px(2, 2) == 0x0000U); /* plane alpha 0 -> skipped */
    }
    /* SRC_OVER with op alpha 128: effective = plane*128/255. */
    {
        gfx_painter_t p = full_painter(GFX_BLEND_SRC_OVER);

        reset_canvas(0x0000U);
        gfx_raster_blit(&p, &img, 1, 1, 2, 2, 128U);
        /* plane 128 * 128 / 255 = 64 -> red 31*64/255 = 7 -> 0x3800. */
        assert(px(1, 1) == 0x3800U);
        /* plane 255 * 128 / 255 = 128 -> green 63*128/255 = 31 -> 0x3E0. */
        assert(px(2, 1) == 0x03E0U);
        /* plane 128 -> blue 7 -> 0x0007. */
        assert(px(1, 2) == 0x0007U);
        assert(px(2, 2) == 0x0000U);
    }
    /* Op alpha 0 draws nothing at all. */
    {
        gfx_painter_t p = full_painter(GFX_BLEND_SRC_OVER);

        reset_canvas(0x0000U);
        gfx_raster_blit(&p, &img, 1, 1, 2, 2, 0U);
        assert(px(1, 1) == 0x0000U);
        assert(px(2, 1) == 0x0000U);
    }
    /* RGB565 (no alpha plane): effective == op alpha. */
    {
        static const uint8_t rgb_data[8] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00, 0xFF, 0xFF};
        const gfx_image_t rgb = {2U, 2U, GFX_IMAGE_RGB565, 0U, rgb_data};
        gfx_painter_t p = full_painter(GFX_BLEND_SRC_OVER);

        reset_canvas(0x0000U);
        gfx_raster_blit(&p, &rgb, 1, 1, 2, 2, 128U);
        assert(px(1, 1) == 0x7800U); /* red 31*128/255 = 15 -> 0x7800 */
        assert(px(2, 1) == 0x03E0U); /* green 63*128/255 = 31 */
    }
}

static void test_blit_nearest_neighbour_scale(void) {
    /* 2x2 solid-green source stretched 4x: every dest pixel samples the
     * same source pixel per quadrant (nearest-neighbour, truncating). */
    static const uint8_t data[12] = {0xE0, 0x07, 0xE0, 0x07, 0xE0, 0x07,
                                     0xE0, 0x07, 0xFF, 0xFF, 0xFF, 0xFF};
    const gfx_image_t img = {2U, 2U, GFX_IMAGE_RGB565A, 0U, data};
    gfx_painter_t p = full_painter(GFX_BLEND_SRC);

    reset_canvas(0x0000U);
    gfx_raster_blit(&p, &img, 0, 0, 8, 8, 255U);
    for (int32_t y = 0; y < 8; ++y) {
        for (int32_t x = 0; x < 8; ++x) {
            assert(px(x, y) == 0x07E0U);
        }
    }
}

int main(void) {
    test_rect();
    test_rect_overflow_clamped();
    test_rect_cap();
    test_rect_negative_open();
    test_disc_r2_pixel_centre();
    test_disc_cap_and_extreme();
    test_round_rect_extreme();
    test_circle_r1();
    test_circle_r20();
    test_circle_offscreen();
    test_round_rect();
    test_line_horizontal();
    test_line_vertical();
    test_line_diagonal();
    test_line_width();
    test_triangle_right();
    test_triangle_degenerate();
    test_triangle_clipped();
    test_gradient_linear();
    test_gradient_radial();
    test_blend_rgb565();
    test_glyph_1bit();
    test_glyph_alpha8_blend();
    test_blit_rgb565a();
    test_blit_nearest_neighbour_scale();
    printf("gyrfalcon_raster: all tests passed\n");
    return 0;
}
