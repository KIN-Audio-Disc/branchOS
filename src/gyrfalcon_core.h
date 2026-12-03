/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 0 - core (docs/GYRFALCON.md section 2).
 *
 * 16.16 fixed-point math, pixel types, the static arena allocator, and the
 * single colour-conversion point for the whole graphics stack. Deterministic
 * integer math only: no float anywhere in the raster path, identical pixels
 * on AP510, desktop and iOS (same C source, compiled everywhere).
 *
 * The 16.16 convention matches the KDP wire (src/kdp_protocol.h
 * TRANSFORM): matrix entries are s32 fixed point, coordinates are plain
 * integers. Rounding is round-half-up, exactly like the golden fixture
 * rasteriser (the retired fixture generator's Rasteriser.xf) and the desktop
 * reference client (desktop/kdp_client.c xf_x/xf_y).
 *
 * This header is freestanding C11 (only <stddef.h>/<stdint.h>/<stdbool.h>)
 * so it compiles unchanged for the M55 firmware and the host test suite.
 */
#ifndef AP510_GYRFALCON_CORE_H
#define AP510_GYRFALCON_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* 16.16 fixed-point                                                   */
/* ------------------------------------------------------------------ */

#define GFX_FX_SHIFT 16
#define GFX_FX_ONE ((int32_t)1 << GFX_FX_SHIFT)
#define GFX_FX_HALF ((int32_t)1 << (GFX_FX_SHIFT - 1))
/* Whole number i in 16.16. */
#define GFX_FX_FROM_INT(i) ((int32_t)(i) << GFX_FX_SHIFT)

/*
 * Round a 16.16 value to the nearest integer, round-half-up (ties away from
 * the negative side, toward +infinity): (v + 0x8000) >> 16. This is the
 * exact rounding used by the golden rasteriser and the desktop client.
 */
int32_t gfx_fx_round(int64_t v);

/* a + b / a - b in 16.16 (exact for the integer ranges the stack uses). */
int32_t gfx_fx_add(int32_t a, int32_t b);
int32_t gfx_fx_sub(int32_t a, int32_t b);

/*
 * (a * b) in 16.16, round-half-up. Computed in 64-bit: for the values this
 * stack produces (coordinates bounded by the i16 wire range, matrix entries
 * s32) the product fits int64 with no overflow and no __int128 (which
 * -Wpedantic rejects and whose saturating fallback could differ across
 * toolchains). Deterministic on every compiler.
 */
int32_t gfx_fx_mul(int32_t a, int32_t b);

/*
 * (a / b) in 16.16: ((int64)a << 16) / b, C integer division (truncation
 * toward zero), b != 0. Matches the gradient stop stepping of the golden
 * rasteriser (frac16 = ((value - p0) << 16) / (p1 - p0)).
 */
int32_t gfx_fx_div(int32_t a, int32_t b);

/*
 * Apply the affine transform matrix m (3x3 16.16, row-major, m20=m21=0,
 * m22=65536 on the wire) to the point (x, y), round-half-up:
 *
 *   x' = (m00*x + m01*y + m02 + 0x8000) >> 16
 *   y' = (m10*x + m11*y + m12 + 0x8000) >> 16
 *
 * Products are int64; with i16 coordinates and s32 matrix entries the sum
 * of the two products plus the translation fits int64 comfortably.
 */
int32_t gfx_fx_map_x(const int32_t m[9], int32_t x, int32_t y);
int32_t gfx_fx_map_y(const int32_t m[9], int32_t x, int32_t y);
void gfx_fx_map(const int32_t m[9], int32_t x, int32_t y, int32_t *out_x, int32_t *out_y);

/* Uniform scale factors of m: round-half-up of m00 / m11. */
int32_t gfx_fx_scale_x(const int32_t m[9]);
int32_t gfx_fx_scale_y(const int32_t m[9]);

/*
 * Integer square root of a non-negative 64-bit value (bit-by-bit method).
 * Deterministic; used by the radial gradient (value = isqrt((d2*255^2)/r2)).
 */
uint64_t gfx_core_isqrt64(uint64_t n);

/* ------------------------------------------------------------------ */
/* Pixel types                                                         */
/* ------------------------------------------------------------------ */

/*
 * RGB565: the wire and panel native format, packed 0bRRRRRGGGGGGBBBBB.
 * RGB565A: an RGB565 pixel plus an 8-bit alpha plane (KDP_RES_FMT_RGB565A).
 * ARGB8888: packed 0xAARRGGBB uint32 (a, r, g, b in memory order).
 * RGBA8888: the sketch convention 0xRRGGBBAA (kdp_rgb565_from_rgba8888).
 */
typedef enum {
    GFX_PIXEL_RGB565 = 0,
    GFX_PIXEL_RGB565A = 1,
    GFX_PIXEL_ARGB8888 = 2
} gfx_pixel_format_t;

typedef struct {
    uint16_t rgb;  /* RGB565 */
    uint8_t alpha; /* 0..255 */
} gfx_rgb565a_t;

/* Pack 5/6/5 components into RGB565. */
static inline uint16_t gfx_rgb565(uint8_t red5, uint8_t green6, uint8_t blue5) {
    return (uint16_t)(((uint16_t)(red5 & 0x1FU) << 11) | ((uint16_t)(green6 & 0x3FU) << 5) |
                      (uint16_t)(blue5 & 0x1FU));
}

/* ------------------------------------------------------------------ */
/* Colour conversion - the SINGLE conversion point for the whole stack */
/* ------------------------------------------------------------------ */

/*
 * Convert any supported pixel to RGB565. Every colour helper in layers 1
 * and 2 funnels through this one entry point so the 5/6/5 packing (and any
 * future colour-management change) is defined exactly once.
 */
uint16_t gfx_colour_to_rgb565(gfx_pixel_format_t format, const void *pixel);

/* 8-bit-per-channel RGB (0..255 each) into RGB565. */
static inline uint16_t gfx_rgb565_from_rgb(uint8_t red, uint8_t green, uint8_t blue) {
    return (uint16_t)(((uint16_t)(red & 0xF8U) << 8) | ((uint16_t)(green & 0xFCU) << 3) |
                      (uint16_t)(blue >> 3));
}

/* 0xRRGGBBAA (the sketch/NemaGFX convention) into RGB565, alpha discarded. */
uint16_t gfx_rgb565_from_rgba8888(uint32_t rgba);

/* AARRGGBB into RGB565, alpha discarded. */
uint16_t gfx_rgb565_from_argb8888(uint32_t argb);

/* RGB565 -> 0xRRGGBBAA, alpha 255; channel expansion by bit replication
 * (the standard 5/6/5 -> 8/8/8 used by the PPM fixture generator). */
uint32_t gfx_rgba8888_from_rgb565(uint16_t colour);

/* RGB565 -> 0xAARRGGBB, alpha 255. */
uint32_t gfx_argb8888_from_rgb565(uint16_t colour);

/* ------------------------------------------------------------------ */
/* Static arena allocator (no malloc)                                  */
/* ------------------------------------------------------------------ */

typedef struct gfx_arena {
    uint8_t *base;     /* start of storage, aligned as configured */
    uint8_t *cursor;   /* next free byte */
    uint8_t *end;      /* one past the last usable byte */
    size_t align_mask; /* power-of-two - 1 alignment mask */
} gfx_arena_t;

/*
 * Initialise a bump allocator over caller-provided storage (a static array
 * at firmware scope). `bytes` may be 0 for an empty arena. Alignment is
 * _Alignof(max_align_t); use gfx_arena_init_aligned for a custom power of
 * two. No allocation ever escapes the storage: this is the no-malloc rule.
 */
void gfx_arena_init(gfx_arena_t *arena, void *storage, size_t bytes);
void gfx_arena_init_aligned(gfx_arena_t *arena, void *storage, size_t bytes, size_t align);

/* Return to the initial state; the next alloc reuses the whole block. */
void gfx_arena_reset(gfx_arena_t *arena);

/* Allocate `bytes` (0 is valid and returns a non-NULL aligned pointer that
 * must not be dereferenced). Returns NULL when the arena is exhausted. */
void *gfx_arena_alloc(gfx_arena_t *arena, size_t bytes);

/* Allocate and zero `count * size` bytes (no calloc: explicit loop). */
void *gfx_arena_calloc(gfx_arena_t *arena, size_t count, size_t size);

size_t gfx_arena_used(const gfx_arena_t *arena);
size_t gfx_arena_remaining(const gfx_arena_t *arena);

/* ------------------------------------------------------------------ */
/* Geometry                                                            */
/* ------------------------------------------------------------------ */

/*
 * Input caps shared with the website guards (WEBSITE rect.c/disc.c
 * GFX_RECT_MAX_SIDE / GFX_DISC_MAX_R): absurd extents are rejected by the
 * rasteriser (draw nothing) so end-coordinate math and the O(w*h) /
 * O(r^2) loops stay bounded. Every realistic panel (goldens use w,h <= 128
 * and r <= 48) takes the identical path; only absurd inputs are refused.
 * The fill loop is additionally computed in int64 (the engine's `x + w` in
 * int32 is defect GYRFALCON_MERGE.md §5.3), so INT32-boundary origins
 * cannot wrap.
 */
#define GFX_RECT_MAX_SIDE 4096
#define GFX_DISC_MAX_R 4096

typedef struct {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} gfx_rect_t;

/* Intersect a and b into out (half-open ranges). An empty/void result has
 * w <= 0 or h <= 0. a and out may alias. */
void gfx_rect_intersect(const gfx_rect_t *a, const gfx_rect_t *b, gfx_rect_t *out);

/* True when the half-open rect contains the point. */
bool gfx_rect_contains(const gfx_rect_t *rect, int32_t x, int32_t y);

#ifdef __cplusplus
}
#endif

#endif /* AP510_GYRFALCON_CORE_H */
