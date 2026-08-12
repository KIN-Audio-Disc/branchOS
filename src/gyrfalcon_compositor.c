/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 3 - compositor implementation.
 *
 * Frame assembly: the 240x240 inscribed-circle round mask applied to the
 * caller's framebuffer at present time. The mask is the compositor's concern,
 * never the wire's (docs/GYRFALCON.md section 1 principle 6): the KDP canvas
 * stays a full 240x240 rectangle and every consumer applies the same mask at
 * compositor time. The rule is pinned by tools/kdp_parity.py round_mask():
 *
 *     dx = 2*x - 238, dy = 2*y - 238;  inside iff dx*dx + dy*dy <= 240*240.
 *
 * No malloc: all state lives in one static context. Freestanding C11 so the
 * same source compiles for the M55 firmware and the host test suite.
 */
#include "gyrfalcon_compositor.h"

#include <string.h>

/* 2*0 - 238 = -238 (the doubled-centre offset for x or y = 0). */
#define GFX_MASK_D0 (-((int32_t)GFX_CANVAS_WIDTH - 2))
/* 240*240 = 57600: the doubled-centre radius squared. */
#define GFX_MASK_R2 \
    ((int32_t)GFX_CANVAS_WIDTH * (int32_t)GFX_CANVAS_WIDTH)

typedef struct {
    uint32_t masked_pixels; /* pixels zeroed by the last present */
} gfx_compositor_context_t;

static gfx_compositor_context_t g_compositor;

void gfx_compositor_init(void) {
    memset(&g_compositor, 0, sizeof(g_compositor));
}

void gfx_compositor_begin_frame(void) {
    g_compositor.masked_pixels = 0U;
}

bool gfx_compositor_inside_round_mask(int32_t x, int32_t y) {
    const int32_t dx = 2 * x + GFX_MASK_D0;
    const int32_t dy = 2 * y + GFX_MASK_D0;
    return dx * dx + dy * dy <= GFX_MASK_R2;
}

/*
 * Core mask loop: zero every pixel whose centre falls outside the inscribed
 * circle, return how many were zeroed. `fb` must be non-NULL with a non-NULL
 * pixel pointer (callers check; the public wrappers treat NULL as a no-op).
 */
static uint32_t gfx_compositor_mask_and_count(const gfx_framebuffer_t *fb) {
    const int32_t height = fb->height < (int32_t)GFX_CANVAS_HEIGHT
                               ? fb->height
                               : (int32_t)GFX_CANVAS_HEIGHT;
    const int32_t width = fb->width < (int32_t)GFX_CANVAS_WIDTH
                              ? fb->width
                              : (int32_t)GFX_CANVAS_WIDTH;
    uint32_t masked = 0U;
    int32_t y;
    int32_t x;

    for (y = 0; y < height; ++y) {
        for (x = 0; x < width; ++x) {
            if (!gfx_compositor_inside_round_mask(x, y)) {
                fb->pixels[(size_t)y * (size_t)fb->stride + (size_t)x] = 0x0000U;
                ++masked;
            }
        }
    }
    return masked;
}

void gfx_compositor_apply_round_mask(const gfx_framebuffer_t *fb) {
    if (fb == NULL || fb->pixels == NULL) {
        return;
    }
    (void)gfx_compositor_mask_and_count(fb);
}

uint32_t gfx_compositor_present(const gfx_framebuffer_t *fb) {
    uint32_t masked = 0U;

    if (fb == NULL || fb->pixels == NULL) {
        return 0U;
    }
    masked = gfx_compositor_mask_and_count(fb);
    g_compositor.masked_pixels = masked;
    return masked;
}

uint32_t gfx_compositor_masked_pixels(void) {
    return g_compositor.masked_pixels;
}
