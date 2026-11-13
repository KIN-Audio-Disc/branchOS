/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 0 (core) host tests.
 *
 * Fixed-point 16.16 rounding, colour conversion through the single
 * conversion point, the static arena allocator, integer square root and
 * rect geometry. Golden values below are hand-computed from the frozen
 * semantics (round-half-up: (v + 0x8000) >> 16; RGB565 <-> RGB888 by bit
 * replication).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_core.h"

static void test_fx_round_half_up(void) {
    /* (v + 0x8000) >> 16, ties rounding up toward +infinity. */
    assert(gfx_fx_round(0LL) == 0);
    assert(gfx_fx_round(0x7FFELL) == 0);
    assert(gfx_fx_round(0x7FFFLL) == 0);
    assert(gfx_fx_round(0x8000LL) == 1);
    assert(gfx_fx_round(0x8001LL) == 1);
    assert(gfx_fx_round(0x17FFFLL) == 1);
    assert(gfx_fx_round(0x18000LL) == 2);
    /* Negative half: -0x8000 + 0x8000 = 0 -> 0 (round-half-up, not away). */
    assert(gfx_fx_round(-0x8000LL) == 0);
    assert(gfx_fx_round(-0x8001LL) == -1);
    assert(gfx_fx_round(-0x10000LL) == -1);
    /* -1.5 rounds half-up toward +infinity: -1, not -2. */
    assert(gfx_fx_round(-0x18000LL) == -1);
    assert(gfx_fx_round(-0x18001LL) == -2);     /* -1.50001.. -> -2 */
    assert(gfx_fx_round(0x1234567LL) == 0x123); /* 0x1234567 >> 16 + half */
}

static void test_fx_mul(void) {
    /* 1.5 * 2.0 = 3.0 */
    assert(gfx_fx_mul(0x18000, 0x20000) == 0x30000);
    /* 2.5 * 2.5 = 6.25 */
    assert(gfx_fx_mul(0x28000, 0x28000) == 0x64000);
    /* (-1.5) * 2.0 = -3.0 */
    assert(gfx_fx_mul((int32_t)-0x18000, 0x20000) == (int32_t)-0x30000);
    /* 1.0 * 1.0 = 1.0 */
    assert(gfx_fx_mul(GFX_FX_ONE, GFX_FX_ONE) == GFX_FX_ONE);
    /* 0.5 * 0.5 = 0.25 exactly */
    assert(gfx_fx_mul(0x8000, 0x8000) == 0x4000);
    /* Round-half-up inside the multiply: (0x18000 * 0x10000 + 0x8000) >> 16 */
    assert(gfx_fx_mul(0x18000, 0x10000) == 0x18000);
}

static void test_fx_div(void) {
    /* 3.0 / 2.0 = 1.5 */
    assert(gfx_fx_div(0x30000, 0x20000) == 0x18000);
    /* 1.0 / 4.0 = 0.25 */
    assert(gfx_fx_div(GFX_FX_ONE, 4 * GFX_FX_ONE) == 0x4000);
    /* Truncation toward zero, matching the gradient stop fraction:
     * 1.0 / 3.0 = 21845.33... -> 21845 = 0x5555. */
    assert(gfx_fx_div(GFX_FX_ONE, 3 * GFX_FX_ONE) == 0x5555);
    /* Negative division truncates toward zero: -1.0 / 3.0 -> -0x5555. */
    assert(gfx_fx_div(-GFX_FX_ONE, 3 * GFX_FX_ONE) == -0x5555);
    assert(gfx_fx_div(GFX_FX_ONE, 0) == 0); /* caller bug: degrades to 0 */
}

static void test_fx_map(void) {
    const int32_t ident[9] = {GFX_FX_ONE, 0, 0, 0, GFX_FX_ONE, 0, 0, 0, GFX_FX_ONE};
    const int32_t trans[9] = {GFX_FX_ONE, 0, 5 * GFX_FX_ONE, 0, GFX_FX_ONE, 3 * GFX_FX_ONE,
                              0,          0, GFX_FX_ONE};
    const int32_t scaled[9] = {
        2 * GFX_FX_ONE, 0, 8 * GFX_FX_ONE, 0, 2 * GFX_FX_ONE, 8 * GFX_FX_ONE, 0, 0, GFX_FX_ONE};
    int32_t ox;
    int32_t oy;

    ox = gfx_fx_map_x(ident, 10, -4);
    oy = gfx_fx_map_y(ident, 10, -4);
    assert(ox == 10 && oy == -4);
    /* Translation, round-half-up. */
    ox = gfx_fx_map_x(trans, 1, 1);
    oy = gfx_fx_map_y(trans, 1, 1);
    assert(ox == 6 && oy == 4);
    /* Scale + translation: (50,50) -> (108,108), matching the golden
     * frames_state fixture circle under (2x, 2x) + (8,8). */
    ox = gfx_fx_map_x(scaled, 50, 50);
    oy = gfx_fx_map_y(scaled, 50, 50);
    assert(ox == 108 && oy == 108);
    /* Half-step rounds up: 0.5 -> 1 under translation 0.5. */
    {
        const int32_t half[9] = {GFX_FX_ONE, 0, 0x8000, 0, GFX_FX_ONE, 0x8000, 0, 0, GFX_FX_ONE};
        assert(gfx_fx_map_x(half, 0, 0) == 1);
        assert(gfx_fx_map_y(half, 0, 0) == 1);
    }
    assert(gfx_fx_scale_x(scaled) == 2);
    assert(gfx_fx_scale_y(scaled) == 2);
}

static void test_isqrt64(void) {
    assert(gfx_core_isqrt64(0U) == 0U);
    assert(gfx_core_isqrt64(1U) == 1U);
    assert(gfx_core_isqrt64(2U) == 1U);
    assert(gfx_core_isqrt64(3U) == 1U);
    assert(gfx_core_isqrt64(4U) == 2U);
    assert(gfx_core_isqrt64(15U) == 3U);
    assert(gfx_core_isqrt64(16U) == 4U);
    assert(gfx_core_isqrt64(50800U) == 225U); /* radial gradient golden */
    assert(gfx_core_isqrt64(2032U) == 45U);
    assert(gfx_core_isqrt64(65025U) == 255U);
    assert(gfx_core_isqrt64(4294967295ULL) == 65535U);
    assert(gfx_core_isqrt64(18446744073709551615ULL) == 4294967295ULL);
}

static void test_colour_conversion(void) {
    /* 5/6/5 packing. */
    assert(gfx_rgb565(31, 63, 31) == 0xFFFFU);
    assert(gfx_rgb565(31, 0, 0) == 0xF800U);
    assert(gfx_rgb565(0, 63, 0) == 0x07E0U);
    assert(gfx_rgb565(0, 0, 31) == 0x001FU);
    /* 8-bit RGB -> RGB565 masks down (matches kdp_rgb565). */
    assert(gfx_rgb565_from_rgb(255, 0, 0) == 0xF800U);
    assert(gfx_rgb565_from_rgb(0, 255, 0) == 0x07E0U);
    assert(gfx_rgb565_from_rgb(0, 0, 255) == 0x001FU);
    assert(
        gfx_rgb565_from_rgb(0x12, 0x34, 0x56) ==
        ((uint16_t)((0x12 & 0xF8) << 8) | (uint16_t)((0x34 & 0xFC) << 3) | (uint16_t)(0x56 >> 3)));
    /* 0xRRGGBBAA -> RGB565, alpha discarded. */
    assert(gfx_rgb565_from_rgba8888(0xFF0000FFU) == 0xF800U);
    assert(gfx_rgb565_from_rgba8888(0x00FF00FFU) == 0x07E0U);
    assert(gfx_rgb565_from_rgba8888(0x0000FF00U) == 0x001FU);
    /* 0xAARRGGBB -> RGB565, alpha discarded. */
    assert(gfx_rgb565_from_argb8888(0xFF0000FFU) == 0x001FU);
    assert(gfx_rgb565_from_argb8888(0x00FF0000U) == 0xF800U);
    /* RGB565 -> RGBA8888 by bit replication, alpha 255. */
    assert(gfx_rgba8888_from_rgb565(0xF800U) == 0xFF0000FFU);
    assert(gfx_rgba8888_from_rgb565(0x07E0U) == 0x00FF00FFU);
    assert(gfx_rgba8888_from_rgb565(0x001FU) == 0x0000FFFFU);
    assert(gfx_rgba8888_from_rgb565(0xFFFFU) == 0xFFFFFFFFU);
    /* Round-trip replication: 0x8410 = r5=16, g6=32, b5=16 ->
     * r8=(16<<3)|(16>>2)=132=0x84, g8=(32<<2)|(32>>4)=130=0x82, b8=0x84. */
    assert(gfx_rgba8888_from_rgb565(0x8410U) == 0x848284FFU);
    /* ARGB8888 round trip via the single conversion point. */
    {
        uint32_t argb = 0xFF102030U;
        uint16_t c = gfx_colour_to_rgb565(GFX_PIXEL_ARGB8888, &argb);
        uint32_t rgb565a_owned;
        gfx_rgb565a_t a;

        assert(c == gfx_rgb565_from_rgb(0x10, 0x20, 0x30));
        a.rgb = 0x1234U;
        a.alpha = 0xABU;
        rgb565a_owned = gfx_colour_to_rgb565(GFX_PIXEL_RGB565A, &a);
        assert(rgb565a_owned == 0x1234U);
    }
}

static void test_argb8888_from_rgb565_exhaustive(void) {
    /* Contract src/gyrfalcon_core.h:145-146: RGB565 -> 0xAARRGGBB, alpha 255,
     * with 5/6/5 -> 8/8/8 expansion by bit replication (same rule as the
     * RGBA form): r8 = (r5 << 3) | (r5 >> 2), g8 = (g6 << 2) | (g6 >> 4),
     * b8 = (b5 << 3) | (b5 >> 2). The ARGB value is the RGBA value rotated
     * right by 8 with alpha forced to 0xFF: 0xFFRRGGBB. The old left-shift
     * implementation dropped R and produced 0xGGBBFFFF-shaped output
     * (e.g. red 0xF800 -> 0x0000FFFF, alpha byte 0x00), so every assertion
     * below fails against it. */
    assert(gfx_argb8888_from_rgb565(0xF800U) == 0xFFFF0000U); /* opaque red */
    assert(gfx_argb8888_from_rgb565(0x07E0U) == 0xFF00FF00U); /* opaque green */
    assert(gfx_argb8888_from_rgb565(0x001FU) == 0xFF0000FFU); /* opaque blue */
    assert(gfx_argb8888_from_rgb565(0xFFFFU) == 0xFFFFFFFFU); /* white */
    assert(gfx_argb8888_from_rgb565(0x0000U) == 0xFF000000U); /* black */
    assert(gfx_argb8888_from_rgb565(0x8410U) == 0xFF848284U); /* replication */
    for (uint32_t i = 0U; i < 65536U; ++i) {
        uint16_t colour = (uint16_t)i;
        uint32_t argb = gfx_argb8888_from_rgb565(colour);
        uint32_t rgba = gfx_rgba8888_from_rgb565(colour);
        unsigned int r5 = ((unsigned int)colour >> 11) & 0x1FU;
        unsigned int g6 = ((unsigned int)colour >> 5) & 0x3FU;
        unsigned int b5 = (unsigned int)colour & 0x1FU;
        unsigned int r8 = (r5 << 3) | (r5 >> 2);
        unsigned int g8 = (g6 << 2) | (g6 >> 4);
        unsigned int b8 = (b5 << 3) | (b5 >> 2);
        assert(((argb >> 24) & 0xFFU) == 0xFFU); /* A == 0xFF */
        assert(((argb >> 16) & 0xFFU) == r8);    /* R in bits 23..16 */
        assert(((argb >> 8) & 0xFFU) == g8);     /* G in bits 15..8 */
        assert((argb & 0xFFU) == b8);            /* B in bits 7..0 */
        /* Rotate-right consistency with the RGBA form. */
        assert(argb == ((rgba >> 8) | 0xFF000000U));
    }
}

static void test_arena(void) {
    /* _Alignas(8) makes the byte-count assertions deterministic: the arena
     * aligns every allocation, so the counts below assume the 8-byte case.
     * (gfx_arena_init defaults to _Alignof(max_align_t), which is 8 on
     * Apple clang but 16 on GCC/CI — don't let the host ABI decide the
     * test's expected layout.) */
    static _Alignas(8) uint8_t storage[64];
    gfx_arena_t arena;
    void *p1;
    void *p2;
    void *p3;

    gfx_arena_init_aligned(&arena, storage, sizeof(storage), 8U);
    assert(gfx_arena_used(&arena) == 0U);
    assert(gfx_arena_remaining(&arena) == 64U);

    p1 = gfx_arena_alloc(&arena, 16U);
    assert(p1 == (void *)storage); /* first alloc is aligned to the base */
    assert(gfx_arena_used(&arena) == 16U);

    p2 = gfx_arena_alloc(&arena, 8U);
    assert((uintptr_t)p2 == (uintptr_t)p1 + 16U);
    assert(gfx_arena_used(&arena) == 24U);

    /* OOM when the request does not fit. */
    p3 = gfx_arena_alloc(&arena, 64U);
    assert(p3 == NULL);
    assert(gfx_arena_remaining(&arena) == 40U);

    gfx_arena_reset(&arena);
    assert(gfx_arena_used(&arena) == 0U);
    p3 = gfx_arena_alloc(&arena, 64U);
    assert(p3 == (void *)storage);

    /* Alignment: the default-init path aligns to max_align_t on every host
     * (re-init: the arena above is pinned to 8 for deterministic counts). */
    gfx_arena_init(&arena, storage, sizeof(storage));
    gfx_arena_reset(&arena);
    (void)gfx_arena_alloc(&arena, 1U);
    p1 = gfx_arena_alloc(&arena, 3U);
    assert(((uintptr_t)p1 % _Alignof(max_align_t)) == 0U);
}

static void test_arena_calloc(void) {
    static uint8_t storage[32];
    gfx_arena_t arena;
    uint8_t *p;

    gfx_arena_init(&arena, storage, sizeof(storage));
    p = (uint8_t *)gfx_arena_calloc(&arena, 8U, 4U);
    assert(p != NULL);
    for (size_t i = 0U; i < 32U; ++i) {
        assert(p[i] == 0U);
    }
    /* Overflow-guarded count*size. */
    assert(gfx_arena_calloc(&arena, (size_t)-1, 2U) == NULL);
}

static void test_rect_geometry(void) {
    gfx_rect_t a = {2, 2, 8, 8};
    gfx_rect_t b = {4, 4, 20, 20};
    gfx_rect_t out;
    gfx_rect_t empty = {10, 10, 2, 2};

    gfx_rect_intersect(&a, &b, &out);
    assert(out.x == 4 && out.y == 4 && out.w == 6 && out.h == 6);

    gfx_rect_intersect(&a, &empty, &out);
    assert(out.w == 0 || out.h == 0);

    assert(gfx_rect_contains(&a, 4, 4));
    assert(gfx_rect_contains(&a, 9, 9));
    /* Half-open [2, 10) x [2, 10): the lower edges and the far edge. */
    assert(gfx_rect_contains(&a, 2, 2));
    assert(gfx_rect_contains(&a, 9, 9));
    assert(!gfx_rect_contains(&a, 10, 10));
    assert(!gfx_rect_contains(&a, 1, 5));
}

int main(void) {
    test_fx_round_half_up();
    test_fx_mul();
    test_fx_div();
    test_fx_map();
    test_isqrt64();
    test_colour_conversion();
    test_argb8888_from_rgb565_exhaustive();
    test_arena();
    test_arena_calloc();
    test_rect_geometry();
    printf("gyrfalcon_core: all tests passed\n");
    return 0;
}
