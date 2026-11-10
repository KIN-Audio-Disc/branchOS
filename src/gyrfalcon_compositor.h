/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 3 - compositor (docs/GYRFALCON.md section 3).
 *
 * Frame assembly and the 240x240 inscribed-circle round mask. The KDP canvas
 * stays a full 240x240 rectangle - the round mask is the compositor's
 * concern, never the wire's (docs/GYRFALCON.md section 1 principle 6) - and
 * every consumer (device panel, desktop mirror, iOS mirror) applies the same
 * mask at compositor time so they show identical round frames.
 *
 * The mask rule is the exact rule pinned by tools/kdp_parity.py round_mask()
 * and documented in tests/fixtures/kdp_v2/README.md (KDP_V2.md section 3.2
 * note 6): the circle has radius 120 centred at the canvas centre
 * (119.5, 119.5); a pixel's centre is doubled to stay integer, giving
 *
 *     dx = 2*x - (W-2), dy = 2*y - (H-2);  inside iff dx*dx + dy*dy <= W*W.
 *
 * Pixels whose centres fall on or inside the circle are kept; everything
 * outside is zeroed (RGB565 0x0000) at present time, so the round LCD bezel
 * shows nothing in the corners.
 *
 * The compositor is freestanding C11 (only gfx_framebuffer_t from layer 1) so
 * it compiles unchanged for the M55 firmware and the host test suite.
 */
#ifndef AP510_GYRFALCON_COMPOSITOR_H
#define AP510_GYRFALCON_COMPOSITOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gyrfalcon_raster.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Canvas geometry the compositor masks against (== DISPLAY_* in
 * display_service.h; kept local so the compositor is a self-contained layer). */
#define GFX_CANVAS_WIDTH 240
#define GFX_CANVAS_HEIGHT 240

/*
 * Round-mask membership: true when the pixel centre (x, y) lies on or inside
 * the circle inscribed in the 240x240 canvas. The test is integer-only:
 * dx = 2*x - 238, dy = 2*y - 238, inside iff dx*dx + dy*dy <= 240*240.
 * (0,0) and the other three corners are outside; (239,119) is exactly on the
 * circle and is kept.
 */
bool gfx_compositor_inside_round_mask(int32_t x, int32_t y);

/*
 * Apply the inscribed-circle mask to `fb` in place: every pixel whose centre
 * falls outside the circle is written with 0x0000 (black, RGB565). No malloc;
 * a pure loop over the framebuffer. A NULL fb (or fb->pixels) is a no-op.
 */
void gfx_compositor_apply_round_mask(const gfx_framebuffer_t *fb);

/*
 * Frame assembly for the Gyrfalcon path: applies the round mask to the
 * caller's framebuffer and returns the number of pixels the mask zeroes (the
 * outside set). The mask is a pure geometry operation - it replaces, never
 * blends - so a second present of the same frame is byte-identical and
 * reports the same count. Presenting a frame is a one-shot operation in the
 * firmware (once per display_service_present); the count is a diagnostic.
 */
uint32_t gfx_compositor_present(const gfx_framebuffer_t *fb);

/* Initialise the static context (no malloc). */
void gfx_compositor_init(void);

/* Reset per-frame state (masked-pixel counter). Call once per frame, before
 * the first present. */
void gfx_compositor_begin_frame(void);

/* Pixels masked by the most recent gfx_compositor_present() (diagnostics). */
uint32_t gfx_compositor_masked_pixels(void);

#ifdef __cplusplus
}
#endif

#endif /* AP510_GYRFALCON_COMPOSITOR_H */
