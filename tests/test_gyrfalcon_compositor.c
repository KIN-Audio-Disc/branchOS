/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 3 (compositor) host tests.
 *
 * Three groups, matching the P2 contract:
 *
 *  1. Round-mask geometry: the exact inscribed-circle rule pinned by
 *     tools/kdp_parity.py round_mask() / docs/KDP.md section 3.2:
 *
 *         dx = 2*x - 238, dy = 2*y - 238;  inside iff dx*dx + dy*dy <= 240*240.
 *
 *     Centre pixels inside, corners outside, boundary pixels exactly on the
 *     circle kept (239,119 is the edge case).
 *
 *  2. Frame assembly: present() zeroes exactly the outside pixels, is
 *     idempotent for a second present of the same frame, and leaves the
 *     in-circle pixels untouched.
 *
 *  3. Golden PPM replay: the ops of three fixture frames
 *     (tests/fixtures/kdp_v4/golden/, committed PPM data generated with
 *     the Gyrfalcon section-4 fixed-point semantics) are replayed through
 *     gfx_prim into a 240x240 RGB565 canvas and compared byte-for-byte
 *     against the golden PPM (5/6/5 -> 8/8/8 bit replication). A final check
 *     applies gfx_compositor_present() to a rendered frame and compares the
 *     result against the golden masked with the same round rule - exactly the
 *     parity runner's --mask-round comparison.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyrfalcon_compositor.h"
#include "gyrfalcon_prim.h"

#ifndef GFX_FIXTURES_DIR
#define GFX_FIXTURES_DIR "tests/fixtures/kdp_v4/golden"
#endif

#define W 240
#define H 240
#define PPM_PIXEL_BYTES ((size_t)(W * H * 3))

static uint16_t g_canvas[W * H];

static void clear_canvas(uint16_t colour) {
    size_t i;
    for (i = 0U; i < (size_t)(W * H); ++i) {
        g_canvas[i] = colour;
    }
}

static uint16_t pp(int32_t x, int32_t y) {
    return g_canvas[(size_t)y * (size_t)W + (size_t)x];
}

static gfx_framebuffer_t bind_canvas(void) {
    gfx_framebuffer_t fb;

    fb.pixels = g_canvas;
    fb.stride = (int32_t)W;
    fb.width = (int32_t)W;
    fb.height = (int32_t)H;
    gfx_prim_set_framebuffer(&fb);
    return fb;
}

/* Reference count of pixels whose centres fall outside the round mask. */
static uint32_t count_outside_mask(void) {
    uint32_t n = 0U;
    int32_t y;
    int32_t x;

    for (y = 0; y < H; ++y) {
        for (x = 0; x < W; ++x) {
            if (!gfx_compositor_inside_round_mask(x, y)) {
                ++n;
            }
        }
    }
    return n;
}

/* ---- 1. round-mask geometry --------------------------------------- */

static void test_round_mask_geometry(void) {
    /* Centre of the canvas is well inside. */
    assert(gfx_compositor_inside_round_mask(119, 119));
    assert(gfx_compositor_inside_round_mask(120, 120));
    assert(gfx_compositor_inside_round_mask(0, 120)); /* left edge, mid-height */

    /* The four corners are outside. */
    assert(!gfx_compositor_inside_round_mask(0, 0));
    assert(!gfx_compositor_inside_round_mask(239, 0));
    assert(!gfx_compositor_inside_round_mask(0, 239));
    assert(!gfx_compositor_inside_round_mask(239, 239));

    /* Exact inscribed-circle rule at the boundary:
     * (239,119): dx = 2*239-238 = 240, dy = 0 -> 240^2 <= 240^2, kept.
     * (239,120): dx = 240, dy = 2 -> 57604 > 57600, masked. */
    assert(gfx_compositor_inside_round_mask(239, 119));
    assert(!gfx_compositor_inside_round_mask(239, 120));

    /* (119,238): dx = 0, dy = 238 -> 56644 <= 57600, kept. */
    assert(gfx_compositor_inside_round_mask(119, 238));
    /* (0,119): dx = -238, dy = 0 -> 56644 <= 57600, kept. */
    assert(gfx_compositor_inside_round_mask(0, 119));
}

/* ---- 2. frame assembly --------------------------------------------- */

static void test_round_mask_application(void) {
    gfx_framebuffer_t fb = bind_canvas();
    uint32_t masked;

    clear_canvas(0xFFFFU);
    masked = gfx_compositor_present(&fb);
    assert(masked == count_outside_mask());
    assert(masked > 0U);

    /* Corners zeroed; centre kept. */
    assert(pp(0, 0) == 0x0000U);
    assert(pp(239, 0) == 0x0000U);
    assert(pp(0, 239) == 0x0000U);
    assert(pp(239, 239) == 0x0000U);
    assert(pp(119, 119) == 0xFFFFU);
    assert(pp(120, 120) == 0xFFFFU);
    /* Boundary pixel exactly on the circle is kept. */
    assert(pp(239, 119) == 0xFFFFU);
    /* A pixel just outside the circle on the same row is zeroed. */
    assert(pp(239, 120) == 0x0000U);
}

static void test_frame_assembly_idempotent(void) {
    gfx_framebuffer_t fb = bind_canvas();
    uint32_t first;
    uint32_t second;

    clear_canvas(0xFFFFU);
    gfx_compositor_begin_frame();
    first = gfx_compositor_present(&fb);
    assert(first == count_outside_mask());
    assert(gfx_compositor_masked_pixels() == first);

    /* The mask is pure geometry: a second present of the same frame zeroes
     * the same outside set (already zero) and reports the same count. */
    second = gfx_compositor_present(&fb);
    assert(second == first);
    assert(gfx_compositor_masked_pixels() == second);

    /* In-place: the round shape holds and the centre is untouched. */
    assert(pp(119, 119) == 0xFFFFU);
    assert(pp(0, 0) == 0x0000U);
    assert(pp(239, 120) == 0x0000U);

    /* NULL / empty framebuffers are safe no-ops. */
    assert(gfx_compositor_present(NULL) == 0U);
}

/* ---- 3. golden PPM replay ------------------------------------------ */

static int read_golden(const char *name, uint8_t *rgb, size_t size) {
    static const char kHeader[] = "P6\n240 240\n255\n";
    char path[512];
    char header[sizeof(kHeader)];
    FILE *f;

    (void)snprintf(path, sizeof(path), "%s/%s", GFX_FIXTURES_DIR, name);
    f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "gyrfalcon_compositor: cannot open %s\n", path);
        return -1;
    }
    if (fread(header, 1, sizeof(kHeader) - 1U, f) != sizeof(kHeader) - 1U ||
        memcmp(header, kHeader, sizeof(kHeader) - 1U) != 0) {
        fprintf(stderr, "gyrfalcon_compositor: %s: bad PPM header\n", path);
        (void)fclose(f);
        return -1;
    }
    if (fread(rgb, 1, size, f) != size) {
        fprintf(stderr, "gyrfalcon_compositor: %s: short pixel data\n", path);
        (void)fclose(f);
        return -1;
    }
    (void)fclose(f);
    return 0;
}

/* RGB565 canvas -> PPM RGB888 via bit replication (the fixture convention:
 * r8 = (r5<<3)|(r5>>2), g8 = (g6<<2)|(g6>>4), b8 = (b5<<3)|(b5>>2)). */
static void canvas_to_rgb888(const uint16_t *px, uint8_t *rgb) {
    size_t i;
    for (i = 0U; i < (size_t)(W * H); ++i) {
        const uint16_t c = px[i];
        const uint8_t r5 = (uint8_t)((c >> 11) & 0x1FU);
        const uint8_t g6 = (uint8_t)((c >> 5) & 0x3FU);
        const uint8_t b5 = (uint8_t)(c & 0x1FU);
        rgb[i * 3U] = (uint8_t)((r5 << 3) | (r5 >> 2));
        rgb[i * 3U + 1U] = (uint8_t)((g6 << 2) | (g6 >> 4));
        rgb[i * 3U + 2U] = (uint8_t)((b5 << 3) | (b5 >> 2));
    }
}

static int compare_rgb(const uint8_t *a, const uint8_t *b, const char *label) {
    size_t i;
    for (i = 0U; i < PPM_PIXEL_BYTES; ++i) {
        if (a[i] != b[i]) {
            const size_t px = i / 3U;
            fprintf(stderr, "FAIL %s: first diff at (%zu,%zu) channel %zu: %u vs %u\n", label,
                    px % (size_t)W, px / (size_t)W, i % 3U, (unsigned)a[i], (unsigned)b[i]);
            return 1;
        }
    }
    return 0;
}

/* Zero the golden's RGB outside the round mask (parity runner --mask-round). */
static void mask_rgb_round(uint8_t *rgb) {
    int32_t y;
    int32_t x;
    for (y = 0; y < H; ++y) {
        for (x = 0; x < W; ++x) {
            if (!gfx_compositor_inside_round_mask(x, y)) {
                const size_t i = ((size_t)y * (size_t)W + (size_t)x) * 3U;
                rgb[i] = rgb[i + 1U] = rgb[i + 2U] = 0U;
            }
        }
    }
}

/* frames_state_f0: CLEAR, CLIP, RECT, CLIP_RESET, BLEND_MODE, TRANSFORM
 * (translation + uniform 2x scale), CIRCLE, TRANSFORM_RESET, RECT - the
 * stateful frame with no resources. */
static void render_state_f0(void) {
    const int32_t m_translate[9] = {GFX_FX_ONE, 0, 20 * GFX_FX_ONE, 0, GFX_FX_ONE, 10 * GFX_FX_ONE,
                                    0,          0, GFX_FX_ONE};
    const int32_t m_scale[9] = {
        2 * GFX_FX_ONE, 0, 8 * GFX_FX_ONE, 0, 2 * GFX_FX_ONE, 8 * GFX_FX_ONE, 0, 0, GFX_FX_ONE};

    gfx_prim_begin_frame();
    gfx_prim_clear(0x0000U);
    gfx_prim_clip(20, 20, 200, 200);
    gfx_prim_rect(0, 0, 240, 240, 0x001FU);
    gfx_prim_clip_reset();
    gfx_prim_blend_mode((uint8_t)GFX_BLEND_SRC);
    gfx_prim_transform(m_translate);
    gfx_prim_rect(10, 10, 60, 40, 0xF800U);
    gfx_prim_transform(m_scale);
    gfx_prim_circle(50, 50, 15, 0x07FFU);
    gfx_prim_transform_reset();
    gfx_prim_rect(150, 150, 40, 40, 0x07E0U);
}

/* frames_gradient_f1: CLIP + GRADIENT_LINEAR (2-stop) + GRADIENT_RADIAL
 * (3-stop) + CLIP_RESET over a clipped sub-region. */
static void render_gradient_f1(void) {
    const gfx_gradient_stop_t stops_l[2] = {{0U, 0x0000U}, {255U, 0xFFFFU}};
    const gfx_gradient_stop_t stops_r[3] = {{0U, 0xF800U}, {127U, 0xFFE0U}, {255U, 0xFFFFU}};

    gfx_prim_begin_frame();
    gfx_prim_clear(0x0000U);
    gfx_prim_clip(40, 40, 160, 160);
    gfx_prim_gradient_linear(0, 0, 239, 239, stops_l, 2);
    gfx_prim_gradient_radial(200, 60, 80, stops_r, 3);
    gfx_prim_clip_reset();
}

/* frames_triangle_f1: CLEAR + two TRIANGLE fills. */
static void render_triangle_f1(void) {
    gfx_prim_begin_frame();
    gfx_prim_clear(0xFFFFU);
    gfx_prim_triangle(120, 10, 230, 150, 10, 150, 0x07FFU);
    gfx_prim_triangle(60, 60, 180, 60, 120, 180, 0xF81FU);
}

static void test_golden_state_f0(void) {
    uint8_t golden[PPM_PIXEL_BYTES];
    uint8_t rendered[PPM_PIXEL_BYTES];

    (void)bind_canvas();
    assert(read_golden("frames_state_f0.ppm", golden, sizeof(golden)) == 0);
    render_state_f0();
    canvas_to_rgb888(g_canvas, rendered);
    assert(compare_rgb(rendered, golden, "state_f0") == 0);
}

static void test_golden_gradient_f1(void) {
    uint8_t golden[PPM_PIXEL_BYTES];
    uint8_t rendered[PPM_PIXEL_BYTES];

    (void)bind_canvas();
    assert(read_golden("frames_gradient_f1.ppm", golden, sizeof(golden)) == 0);
    render_gradient_f1();
    canvas_to_rgb888(g_canvas, rendered);
    assert(compare_rgb(rendered, golden, "gradient_f1") == 0);
}

static void test_golden_triangle_f1(void) {
    uint8_t golden[PPM_PIXEL_BYTES];
    uint8_t rendered[PPM_PIXEL_BYTES];

    (void)bind_canvas();
    assert(read_golden("frames_triangle_f1.ppm", golden, sizeof(golden)) == 0);
    render_triangle_f1();
    canvas_to_rgb888(g_canvas, rendered);
    assert(compare_rgb(rendered, golden, "triangle_f1") == 0);
}

/* The compositor's round mask applied to a rendered frame must equal the
 * golden masked with the same rule - the parity runner's --mask-round check,
 * done entirely in C. */
static void test_golden_round_masked(void) {
    uint8_t golden[PPM_PIXEL_BYTES];
    uint8_t rendered[PPM_PIXEL_BYTES];
    gfx_framebuffer_t fb = bind_canvas();

    assert(read_golden("frames_gradient_f1.ppm", golden, sizeof(golden)) == 0);
    mask_rgb_round(golden);

    render_gradient_f1();
    gfx_compositor_begin_frame();
    assert(gfx_compositor_present(&fb) == count_outside_mask());
    assert(gfx_compositor_masked_pixels() == count_outside_mask());

    canvas_to_rgb888(g_canvas, rendered);
    assert(compare_rgb(rendered, golden, "gradient_f1 round-masked") == 0);
}

int main(void) {
    gfx_prim_init();
    gfx_compositor_init();

    test_round_mask_geometry();
    test_round_mask_application();
    test_frame_assembly_idempotent();
    test_golden_state_f0();
    test_golden_gradient_f1();
    test_golden_triangle_f1();
    test_golden_round_masked();

    printf("gyrfalcon_compositor: all tests passed\n");
    return 0;
}
