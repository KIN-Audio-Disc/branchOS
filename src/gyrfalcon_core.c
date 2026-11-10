/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 0 - core implementation (docs/GYRFALCON.md section 2).
 *
 * All math is deterministic integer arithmetic. The rounding and conversion
 * rules below are pinned to the golden fixture rasteriser
 * (tools/kdp_v2_fixtures.py) and the desktop reference client
 * (desktop/kdp_v2_client.c), which the parity harness proved pixel-identical:
 *
 *   * 16.16 round-half-up on fixed-point rounding: (v + 0x8000) >> 16.
 *   * C integer division (truncation toward zero) everywhere else, e.g.
 *     the gradient stop fraction ((value - p0) << 16) / (p1 - p0).
 *   * RGB565 <-> RGB888 by bit replication (5/6/5 -> 8/8/8):
 *     r8 = (r5 << 3) | (r5 >> 2); g8 = (g6 << 2) | (g6 >> 4);
 *     b8 = (b5 << 3) | (b5 >> 2).
 */
#include "gyrfalcon_core.h"

/* ------------------------------------------------------------------ */
/* Fixed point                                                         */
/* ------------------------------------------------------------------ */

int32_t gfx_fx_round(int64_t v) {
    return (int32_t)((v + GFX_FX_HALF) >> GFX_FX_SHIFT);
}

int32_t gfx_fx_add(int32_t a, int32_t b) {
    return (int32_t)(a + b);
}

int32_t gfx_fx_sub(int32_t a, int32_t b) {
    return (int32_t)(a - b);
}

int32_t gfx_fx_mul(int32_t a, int32_t b) {
    int64_t v = (int64_t)a * (int64_t)b;
    return (int32_t)((v + GFX_FX_HALF) >> GFX_FX_SHIFT);
}

int32_t gfx_fx_div(int32_t a, int32_t b) {
    if (b == 0) {
        return 0; /* division by zero is a caller bug; degrade to 0 */
    }
    /* Multiply by 2^16 rather than shifting: a left shift of a negative
     * value is UB in C, and a * 65536 is exact for every int32 a. */
    return (int32_t)(((int64_t)a * (int64_t)GFX_FX_ONE) / b);
}

int32_t gfx_fx_map_x(const int32_t m[9], int32_t x, int32_t y) {
    int64_t v = (int64_t)m[0] * x + (int64_t)m[1] * y + (int64_t)m[2];
    return (int32_t)((v + GFX_FX_HALF) >> GFX_FX_SHIFT);
}

int32_t gfx_fx_map_y(const int32_t m[9], int32_t x, int32_t y) {
    int64_t v = (int64_t)m[3] * x + (int64_t)m[4] * y + (int64_t)m[5];
    return (int32_t)((v + GFX_FX_HALF) >> GFX_FX_SHIFT);
}

void gfx_fx_map(const int32_t m[9], int32_t x, int32_t y, int32_t *out_x, int32_t *out_y) {
    if (out_x != NULL) {
        *out_x = gfx_fx_map_x(m, x, y);
    }
    if (out_y != NULL) {
        *out_y = gfx_fx_map_y(m, x, y);
    }
}

int32_t gfx_fx_scale_x(const int32_t m[9]) {
    return (int32_t)(((int64_t)m[0] + GFX_FX_HALF) >> GFX_FX_SHIFT);
}

int32_t gfx_fx_scale_y(const int32_t m[9]) {
    return (int32_t)(((int64_t)m[4] + GFX_FX_HALF) >> GFX_FX_SHIFT);
}

uint64_t gfx_core_isqrt64(uint64_t n) {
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
/* Colour conversion (single point)                                    */
/* ------------------------------------------------------------------ */

uint16_t gfx_colour_to_rgb565(gfx_pixel_format_t format, const void *pixel) {
    if (pixel == NULL) {
        return 0U;
    }
    switch (format) {
    case GFX_PIXEL_RGB565:
        return *(const uint16_t *)pixel;
    case GFX_PIXEL_RGB565A:
        return ((const gfx_rgb565a_t *)pixel)->rgb;
    case GFX_PIXEL_ARGB8888:
        return gfx_rgb565_from_argb8888(*(const uint32_t *)pixel);
    default:
        return 0U;
    }
}

uint16_t gfx_rgb565_from_rgba8888(uint32_t rgba) {
    /* 0xRRGGBBAA: NemaGFX/sketch convention (see kdp_rgb565_from_rgba8888). */
    return gfx_rgb565_from_rgb((uint8_t)((rgba >> 24) & 0xFFU), (uint8_t)((rgba >> 16) & 0xFFU),
                               (uint8_t)((rgba >> 8) & 0xFFU));
}

uint16_t gfx_rgb565_from_argb8888(uint32_t argb) {
    /* 0xAARRGGBB. */
    return gfx_rgb565_from_rgb((uint8_t)((argb >> 16) & 0xFFU), (uint8_t)((argb >> 8) & 0xFFU),
                               (uint8_t)(argb & 0xFFU));
}

uint32_t gfx_rgba8888_from_rgb565(uint16_t colour) {
    const uint8_t r5 = (uint8_t)((colour >> 11) & 0x1FU);
    const uint8_t g6 = (uint8_t)((colour >> 5) & 0x3FU);
    const uint8_t b5 = (uint8_t)(colour & 0x1FU);
    const uint32_t r8 = (uint32_t)((r5 << 3) | (r5 >> 2));
    const uint32_t g8 = (uint32_t)((g6 << 2) | (g6 >> 4));
    const uint32_t b8 = (uint32_t)((b5 << 3) | (b5 >> 2));
    return (r8 << 24) | (g8 << 16) | (b8 << 8) | 0xFFU;
}

uint32_t gfx_argb8888_from_rgb565(uint16_t colour) {
    /* 0xAARRGGBB: rotate the 0xRRGGBBAA value right by 8 and force alpha
     * to 0xFF (the low byte of the RGBA form is already 0xFF, so this is
     * the rotate-right inverse of the old left shift, which dropped R and
     * produced 0xGGBBFFFF-shaped output). */
    return (gfx_rgba8888_from_rgb565(colour) >> 8) | 0xFF000000U;
}

/* ------------------------------------------------------------------ */
/* Arena                                                               */
/* ------------------------------------------------------------------ */

static size_t gfx_arena_align_up(size_t value, size_t align) {
    return (value + (align - 1U)) & ~(align - 1U);
}

void gfx_arena_init(gfx_arena_t *arena, void *storage, size_t bytes) {
    gfx_arena_init_aligned(arena, storage, bytes, _Alignof(max_align_t));
}

void gfx_arena_init_aligned(gfx_arena_t *arena, void *storage, size_t bytes, size_t align) {
    uint8_t *base;
    size_t offset;

    if (arena == NULL || storage == NULL) {
        return;
    }
    if (align < 1U) {
        align = 1U;
    }
    /* Normalise to a power of two and build the alignment mask. */
    {
        size_t a = 1U;
        while (a < align) {
            a <<= 1;
        }
        align = a;
    }
    arena->align_mask = align - 1U;
    /* Round the storage start up to the alignment boundary. */
    base = (uint8_t *)storage;
    offset = (size_t)((uintptr_t)base & arena->align_mask);
    if (offset != 0U) {
        size_t bump = align - offset;
        base = base + bump;
        bytes = (bytes > bump) ? (bytes - bump) : 0U;
    }
    arena->base = base;
    arena->cursor = base;
    arena->end = base + bytes;
}

void gfx_arena_reset(gfx_arena_t *arena) {
    if (arena != NULL) {
        arena->cursor = arena->base;
    }
}

void *gfx_arena_alloc(gfx_arena_t *arena, size_t bytes) {
    uint8_t *result;

    if (arena == NULL) {
        return NULL;
    }
    result = arena->cursor;
    {
        size_t aligned = gfx_arena_align_up(bytes, arena->align_mask + 1U);
        if ((size_t)(arena->end - result) < aligned) {
            return NULL; /* exhausted */
        }
        arena->cursor = result + aligned;
    }
    return result;
}

void *gfx_arena_calloc(gfx_arena_t *arena, size_t count, size_t size) {
    uint8_t *p;
    size_t bytes;
    size_t i;

    if (size != 0U && count > (size_t)-1 / size) {
        return NULL; /* overflow */
    }
    bytes = count * size;
    p = (uint8_t *)gfx_arena_alloc(arena, bytes);
    if (p == NULL) {
        return NULL;
    }
    for (i = 0U; i < bytes; ++i) {
        p[i] = 0U;
    }
    return p;
}

size_t gfx_arena_used(const gfx_arena_t *arena) {
    if (arena == NULL) {
        return 0U;
    }
    return (size_t)(arena->cursor - arena->base);
}

size_t gfx_arena_remaining(const gfx_arena_t *arena) {
    if (arena == NULL) {
        return 0U;
    }
    return (size_t)(arena->end - arena->cursor);
}

/* ------------------------------------------------------------------ */
/* Geometry                                                            */
/* ------------------------------------------------------------------ */

void gfx_rect_intersect(const gfx_rect_t *a, const gfx_rect_t *b, gfx_rect_t *out) {
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;

    if (a == NULL || b == NULL || out == NULL) {
        return;
    }
    x0 = (a->x > b->x) ? a->x : b->x;
    y0 = (a->y > b->y) ? a->y : b->y;
    x1 = (a->x + a->w < b->x + b->w) ? a->x + a->w : b->x + b->w;
    y1 = (a->y + a->h < b->y + b->h) ? a->y + a->h : b->y + b->h;
    if (x1 < x0 || y1 < y0) {
        out->x = x0;
        out->y = y0;
        out->w = 0;
        out->h = 0;
    } else {
        out->x = x0;
        out->y = y0;
        out->w = x1 - x0;
        out->h = y1 - y0;
    }
}

bool gfx_rect_contains(const gfx_rect_t *rect, int32_t x, int32_t y) {
    if (rect == NULL) {
        return false;
    }
    return x >= rect->x && x < rect->x + rect->w && y >= rect->y && y < rect->y + rect->h;
}
