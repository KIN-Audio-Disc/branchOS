/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 2 (primitives + state) host tests.
 *
 * The op surface mirrors KDP v2 1:1: geometry is transformed by the state
 * matrix (16.16, round-half-up), clip is device-space and cumulative,
 * blend/transform/clip reset at frame start. Goldens below reuse the
 * frozen raster semantics verified in test_gyrfalcon_raster.c, with the
 * transform applied as the desktop reference client applies it.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_prim.h"

#define PW 16U
#define PH 16U

static uint16_t g_canvas[PW * PH];

static void clear_canvas(uint16_t colour) {
    for (size_t i = 0U; i < PW * PH; ++i) {
        g_canvas[i] = colour;
    }
}

static uint16_t pp(int32_t x, int32_t y) {
    return g_canvas[(size_t)y * PW + (size_t)x];
}

static void bind_canvas(void) {
    gfx_framebuffer_t fb;

    fb.pixels = g_canvas;
    fb.stride = (int32_t)PW;
    fb.width = (int32_t)PW;
    fb.height = (int32_t)PH;
    gfx_prim_set_framebuffer(&fb);
}

/* ---- state ------------------------------------------------------- */

static void test_state_defaults(void) {
    const gfx_state_t *s;

    gfx_prim_init();
    bind_canvas();
    s = gfx_prim_state();
    assert(s->clip_x == 0 && s->clip_y == 0);
    assert(s->clip_w == PW && s->clip_h == PH);
    assert(s->blend == (uint8_t)GFX_BLEND_SRC);
    assert(s->matrix[0] == GFX_FX_ONE);
    assert(s->matrix[1] == 0 && s->matrix[2] == 0);
    assert(s->matrix[3] == 0 && s->matrix[4] == GFX_FX_ONE && s->matrix[5] == 0);
    assert(s->matrix[6] == 0 && s->matrix[7] == 0 && s->matrix[8] == GFX_FX_ONE);
}

static void test_state_serialises_1to1(void) {
    const int32_t m[9] = {
        2 * GFX_FX_ONE, 1, 5 * GFX_FX_ONE, 0, 3 * GFX_FX_ONE, 7 * GFX_FX_ONE, 0, 0, GFX_FX_ONE};
    const gfx_state_t *s;

    gfx_prim_init();
    bind_canvas();
    gfx_prim_transform(m);
    gfx_prim_clip(2, 2, 10, 10);
    gfx_prim_blend_mode((uint8_t)GFX_BLEND_SRC_OVER);
    s = gfx_prim_state();
    /* CLIP payload: i16 x, i16 y, u16 w, u16 h. */
    assert(s->clip_x == 2 && s->clip_y == 2);
    assert(s->clip_w == 10U && s->clip_h == 10U);
    /* BLEND_MODE payload: u8. */
    assert(s->blend == (uint8_t)GFX_BLEND_SRC_OVER);
    /* TRANSFORM payload: 9 x s32 LE, row-major. */
    for (int i = 0; i < 9; ++i) {
        assert(s->matrix[i] == m[i]);
    }
}

static void test_clip_intersects_and_resets(void) {
    const gfx_state_t *s;

    gfx_prim_init();
    bind_canvas();
    gfx_prim_clip(2, 2, 8, 8);
    gfx_prim_clip(4, 4, 20, 20); /* intersects: [4,10) x [4,10) */
    s = gfx_prim_state();
    assert(s->clip_x == 4 && s->clip_y == 4);
    assert(s->clip_w == 6U && s->clip_h == 6U);
    gfx_prim_clip_reset();
    s = gfx_prim_state();
    assert(s->clip_x == 0 && s->clip_y == 0);
    assert(s->clip_w == PW && s->clip_h == PH);
}

static void test_begin_frame_resets(void) {
    const gfx_state_t *s;
    int32_t m[9] = {2 * GFX_FX_ONE, 0, 0, 0, 2 * GFX_FX_ONE, 0, 0, 0, GFX_FX_ONE};

    gfx_prim_init();
    bind_canvas();
    gfx_prim_transform(m);
    gfx_prim_clip(1, 1, 3, 3);
    gfx_prim_blend_mode((uint8_t)GFX_BLEND_SRC_IN);
    gfx_prim_begin_frame();
    s = gfx_prim_state();
    assert(s->clip_w == PW && s->clip_h == PH);
    assert(s->blend == (uint8_t)GFX_BLEND_SRC);
    assert(s->matrix[0] == GFX_FX_ONE && s->matrix[4] == GFX_FX_ONE);
    assert(s->matrix[2] == 0 && s->matrix[5] == 0);
}

/* ---- draw ops ---------------------------------------------------- */

static void test_clear_ignores_clip(void) {
    gfx_prim_init();
    bind_canvas();
    clear_canvas(0x0000U);
    gfx_prim_clip(0, 0, 4, 4);
    gfx_prim_clear(0xFFFFU);
    assert(pp(0, 0) == 0xFFFFU);
    assert(pp(15, 15) == 0xFFFFU); /* outside the clip, still cleared */
}

static void test_rect_identity_and_translate(void) {
    gfx_prim_init();
    bind_canvas();
    clear_canvas(0xAAAAU);
    gfx_prim_rect(1, 1, 2, 2, 0xF800U);
    assert(pp(1, 1) == 0xF800U);
    assert(pp(2, 2) == 0xF800U);
    assert(pp(3, 3) == 0xAAAAU);

    /* Translation (5, 3): (1,1,2,2) -> (6,4,2,2). */
    {
        const int32_t m[9] = {GFX_FX_ONE, 0, 5 * GFX_FX_ONE, 0, GFX_FX_ONE, 3 * GFX_FX_ONE,
                              0,          0, GFX_FX_ONE};

        clear_canvas(0xAAAAU);
        gfx_prim_transform(m);
        gfx_prim_rect(1, 1, 2, 2, 0x07E0U);
        assert(pp(6, 4) == 0x07E0U);
        assert(pp(7, 5) == 0x07E0U);
        assert(pp(5, 4) == 0xAAAAU);
        assert(pp(6, 3) == 0xAAAAU);
    }
}

static void test_transform_reset(void) {
    const int32_t m[9] = {GFX_FX_ONE, 0, 10 * GFX_FX_ONE, 0, GFX_FX_ONE, 10 * GFX_FX_ONE,
                          0,          0, GFX_FX_ONE};

    gfx_prim_init();
    bind_canvas();
    gfx_prim_transform(m);
    gfx_prim_transform_reset();
    clear_canvas(0xAAAAU);
    gfx_prim_rect(1, 1, 2, 2, 0x001FU);
    assert(pp(1, 1) == 0x001FU);
    assert(pp(11, 11) == 0xAAAAU); /* the old translation did not apply */
}

static void test_circle_scale_uniform(void) {
    const int32_t m[9] = {2 * GFX_FX_ONE, 0, 0, 0, 2 * GFX_FX_ONE, 0, 0, 0, GFX_FX_ONE};

    gfx_prim_init();
    bind_canvas();
    clear_canvas(0x0000U);
    gfx_prim_transform(m);
    /* (4,4, r=2) under 2x -> centre (8,8), r=4. */
    gfx_prim_circle(4, 4, 2, 0x07FFU);
    assert(pp(8, 8) == 0x07FFU);
    assert(pp(11, 8) == 0x07FFU); /* dx2=7: 50 <= 64 */
    assert(pp(12, 8) == 0x0000U); /* dx2=9: 82 > 64 */
}

static void test_line_translate(void) {
    const int32_t m[9] = {GFX_FX_ONE, 0, 2 * GFX_FX_ONE, 0, GFX_FX_ONE, 2 * GFX_FX_ONE,
                          0,          0, GFX_FX_ONE};

    gfx_prim_init();
    bind_canvas();
    clear_canvas(0xAAAAU);
    gfx_prim_transform(m);
    gfx_prim_line(0, 0, 4, 0, 1, 0xFFFFU); /* -> (2,2)..(6,2) */
    for (int32_t x = 2; x <= 6; ++x) {
        assert(pp(x, 2) == 0xFFFFU);
    }
    assert(pp(4, 1) == 0xAAAAU);
    assert(pp(7, 2) == 0xAAAAU);
}

static void test_triangle_translate(void) {
    const int32_t m[9] = {GFX_FX_ONE, 0, GFX_FX_ONE, 0, GFX_FX_ONE, GFX_FX_ONE, 0, 0, GFX_FX_ONE};

    gfx_prim_init();
    bind_canvas();
    clear_canvas(0xAAAAU);
    gfx_prim_transform(m);
    /* (0,0),(4,0),(0,4) -> (1,1),(5,1),(1,5); CCW edge rule keeps the
     * two non-vertex axis pixels but drops the right-angle vertex pixels. */
    gfx_prim_triangle(0, 0, 4, 0, 0, 4, 0x07E0U);
    assert(pp(1, 1) == 0x07E0U);
    assert(pp(2, 2) == 0x07E0U);
    assert(pp(5, 1) == 0xAAAAU); /* vertex pixel centre outside e1 */
    assert(pp(1, 5) == 0xAAAAU);
}

static void test_gradient_linear_translate(void) {
    const int32_t m[9] = {GFX_FX_ONE, 0, 3 * GFX_FX_ONE, 0, GFX_FX_ONE, 0, 0, 0, GFX_FX_ONE};
    const gfx_gradient_stop_t stops[2] = {{0U, 0x0000U}, {255U, 0xFFFFU}};

    gfx_prim_init();
    bind_canvas();
    clear_canvas(0x0000U);
    gfx_prim_transform(m);
    /* Axis (0,0)->(4,0) maps to (3,0)->(7,0): vx=4, den=16. */
    gfx_prim_gradient_linear(0, 0, 4, 0, stops, 2);
    assert(pp(0, 0) == 0x0000U); /* num < 0 -> stop 0 */
    assert(pp(3, 0) == 0x0000U); /* num == 0 */
    assert(pp(7, 0) == 0xFFFFU); /* num == den -> 255 */
    assert(pp(15, 0) == 0xFFFFU);
}

static void test_blend_and_blit(void) {
    /* 2x2 RGB565A image: red/128, green/255, blue/128, white/0. */
    static const uint8_t data[12] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00,
                                     0xFF, 0xFF, 0x80, 0xFF, 0x80, 0x00};
    const gfx_image_t img = {2U, 2U, GFX_IMAGE_RGB565A, 0U, data};

    gfx_prim_init();
    bind_canvas();
    assert(gfx_prim_resource_register(7, &img));
    clear_canvas(0x0000U);

    /* SRC (default): replace, alpha ignored except plane==0. */
    gfx_prim_blit(0, 0, 2, 2, 7, 255U);
    assert(pp(0, 0) == 0xF800U);
    assert(pp(1, 0) == 0x07E0U);
    assert(pp(0, 1) == 0x001FU);
    assert(pp(1, 1) == 0x0000U);

    /* SRC_OVER: plane alpha composites. */
    clear_canvas(0x0000U);
    gfx_prim_blend_mode((uint8_t)GFX_BLEND_SRC_OVER);
    gfx_prim_blit(0, 0, 2, 2, 7, 255U);
    assert(pp(0, 0) == 0x7800U); /* red 31*128/255 = 15 */
    assert(pp(1, 0) == 0x07E0U); /* plane 255 replaces */
    assert(pp(0, 1) == 0x000FU); /* blue 31*128/255 = 15 */

    /* Unregistered res draws nothing. */
    clear_canvas(0x0000U);
    gfx_prim_blend_mode((uint8_t)GFX_BLEND_SRC);
    gfx_prim_blit(0, 0, 2, 2, 99, 255U);
    assert(pp(0, 0) == 0x0000U);
    assert(pp(1, 1) == 0x0000U);

    assert(gfx_prim_resource_unregister(7));
    assert(gfx_prim_resource(7) == NULL);
}

/* ---- text placeholder -------------------------------------------- */

static bool test_glyph_provider(void *user, uint8_t font, uint8_t size, uint8_t codepoint,
                                gfx_glyph_t *out, int32_t *advance) {
    /* 2x2 solid 1-bit glyph for 'X', advance 3. */
    static const uint8_t x_data[2] = {0xFFU, 0xFFU};

    (void)user;
    (void)font;
    (void)size;
    if (codepoint != (uint8_t)'X') {
        return false;
    }
    out->width = 2U;
    out->height = 2U;
    out->format = GFX_GLYPH_1BIT;
    out->reserved = 0U;
    out->data = x_data;
    out->advance = 3U;
    out->bearing_x = 0;
    out->bearing_y = 0;
    *advance = 3;
    return true;
}

static void test_text_placeholder(void) {
    gfx_prim_init();
    bind_canvas();

    /* No provider registered: TEXT draws nothing (placeholder contract). */
    clear_canvas(0xAAAAU);
    gfx_prim_text(1, 1, 0, 7, 0xFFFFU, (const uint8_t *)"X", 1U);
    assert(pp(1, 1) == 0xAAAAU);

    /* With a provider: glyphs at the origin, advancing per char. */
    gfx_prim_set_text_glyph_fn(test_glyph_provider, NULL);
    clear_canvas(0xAAAAU);
    gfx_prim_text(1, 1, 0, 7, 0xFFFFU, (const uint8_t *)"XX", 2U);
    assert(pp(1, 1) == 0xFFFFU);
    assert(pp(2, 2) == 0xFFFFU);
    assert(pp(4, 1) == 0xFFFFU); /* second char at ox = 1 + 3 */
    assert(pp(5, 2) == 0xFFFFU);
    assert(pp(3, 1) == 0xAAAAU); /* between the glyphs */
    assert(pp(6, 1) == 0xAAAAU);

    /* Unsupported codepoint: skipped without advance. */
    clear_canvas(0xAAAAU);
    gfx_prim_text(0, 0, 0, 7, 0xFFFFU, (const uint8_t *)"AB", 2U);
    assert(pp(0, 0) == 0xAAAAU);
    assert(pp(1, 1) == 0xAAAAU);
}

/* ---- stateful frame sequencing ----------------------------------- */

/*
 * Merge item 2, wire boundary: circle radii past GFX_DISC_MAX_R draw
 * nothing (raster backstop agrees; website disc rejects the same way), and
 * a hostile uniform scale cannot wrap the radius product. Absurd rect
 * extents likewise draw nothing via the raster cap (prim needs no separate
 * RECT cap: every rect funnels through gfx_raster_fill_rect, so a prim
 * check would be redundant — stated, not skipped).
 */
static void test_circle_wire_cap(void) {
    const int32_t big[9] = {1000 * GFX_FX_ONE, 0, 0, 0, 1000 * GFX_FX_ONE, 0, 0, 0, GFX_FX_ONE};

    gfx_prim_init();
    bind_canvas();

    clear_canvas(0xAAAAU);
    gfx_prim_circle(8, 8, 5000, 0xF800U);
    assert(pp(8, 8) == 0xAAAAU);

    /* Hostile uniform scale: r = 2000 at 1000x would wrap int32 and loop
     * O(r^2); it draws nothing instead. */
    clear_canvas(0xAAAAU);
    gfx_prim_transform(big);
    gfx_prim_circle(0, 0, 2000, 0xF800U);
    assert(pp(8, 8) == 0xAAAAU);
    gfx_prim_transform_reset();

    /* Ordinary path untouched: r = 2 renders the pixel-centre disc. */
    clear_canvas(0xAAAAU);
    gfx_prim_circle(8, 8, 2, 0xF800U);
    assert(pp(8, 8) == 0xF800U);
    assert(pp(10, 8) == 0xAAAAU); /* dx2 = 5: 25 + 1 > 16, outside */
    assert(pp(6, 8) == 0xF800U);  /* dx2 = -3: 9 + 1 <= 16, inside */
}

static void test_rect_wire_cap(void) {
    gfx_prim_init();
    bind_canvas();

    clear_canvas(0xAAAAU);
    gfx_prim_rect(0, 0, 60000, 60000, 0xF800U);
    assert(pp(0, 0) == 0xAAAAU);
    assert(pp(15, 15) == 0xAAAAU);

    /* Ordinary path untouched. */
    clear_canvas(0xAAAAU);
    gfx_prim_rect(1, 1, 2, 2, 0x001FU);
    assert(pp(1, 1) == 0x001FU);
}

static void test_clip_bounds_draws(void) {
    gfx_prim_init();
    bind_canvas();
    clear_canvas(0xAAAAU);
    /* CLIP to a sub-region; a rect over the whole canvas only paints the
     * clipped part (reference: clip bounds every draw op). */
    gfx_prim_clip(2, 2, 4, 4);
    gfx_prim_rect(0, 0, 16, 16, 0x001FU);
    assert(pp(2, 2) == 0x001FU);
    assert(pp(5, 5) == 0x001FU);
    assert(pp(1, 1) == 0xAAAAU);
    assert(pp(6, 6) == 0xAAAAU);
}

int main(void) {
    test_state_defaults();
    test_state_serialises_1to1();
    test_clip_intersects_and_resets();
    test_begin_frame_resets();
    test_clear_ignores_clip();
    test_rect_identity_and_translate();
    test_transform_reset();
    test_circle_scale_uniform();
    test_line_translate();
    test_triangle_translate();
    test_gradient_linear_translate();
    test_blend_and_blit();
    test_text_placeholder();
    test_circle_wire_cap();
    test_rect_wire_cap();
    test_clip_bounds_draws();
    printf("gyrfalcon_prim: all tests passed\n");
    return 0;
}
