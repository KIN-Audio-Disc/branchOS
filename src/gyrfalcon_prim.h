/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Gyrfalcon layer 2 - primitives + state (docs/GYRFALCON.md section 3).
 *
 * The frozen op set as C calls mirroring KDP v2 1:1 (src/kdp_protocol.h):
 * every gfx_prim_* draw call takes the same parameters as its wire op, so a
 * KDP v2 frame can be executed on the device by decoding it straight into
 * these calls. The gfx_state_t (clip, blend mode, 3x3 16.16 transform)
 * serialises 1:1 with the KDP state ops:
 *
 *   clip  -> KDP_OP_CLIP / CLIP_RESET   (i16 x, i16 y, u16 w, u16 h)
 *   blend -> KDP_OP_BLEND_MODE          (u8 mode)
 *   matrix-> KDP_OP_TRANSFORM / RESET    (9 x s32 LE, row-major)
 *
 * Draw ops carry their colour inline (docs/GYRFALCON.md principle 8). State
 * resets at the start of every frame (gfx_prim_begin_frame), matching the
 * reference client: clip to full canvas, blend SRC, identity transform.
 *
 * TEXT and BLIT are the two ops that need retained resources. TEXT is a
 * placeholder: it rasterises through a caller-registered glyph provider
 * (the font wave registers one); with no provider it draws nothing. BLIT
 * resolves `res` through the small static resource table and rasterises
 * RGB565/RGB565A images.
 *
 * No malloc: everything lives in one static context (gfx_prim_init sets it
 * up). The framebuffer is bound with gfx_prim_set_framebuffer and stays
 * caller-owned.
 */
#ifndef AP510_GYRFALCON_PRIM_H
#define AP510_GYRFALCON_PRIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gyrfalcon_core.h"
#include "gyrfalcon_raster.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* State (serialises 1:1 with the KDP v2 state ops)                    */
/* ------------------------------------------------------------------ */

typedef struct {
    int16_t clip_x;            /* KDP_OP_CLIP i16 x */
    int16_t clip_y;            /* KDP_OP_CLIP i16 y */
    uint16_t clip_w;           /* KDP_OP_CLIP u16 w */
    uint16_t clip_h;           /* KDP_OP_CLIP u16 h */
    uint8_t blend;             /* KDP_OP_BLEND_MODE u8 (gfx_blend_mode_t) */
    uint8_t reserved;          /* 0, wire-pad for the 36-byte matrix row */
    int32_t matrix[9];         /* KDP_OP_TRANSFORM 3x3 16.16, row-major */
} gfx_state_t;

/* ------------------------------------------------------------------ */
/* Context setup                                                       */
/* ------------------------------------------------------------------ */

/* Initialise the static context (no malloc) and reset frame state. The
 * framebuffer is unbound until gfx_prim_set_framebuffer; draw ops with no
 * bound framebuffer are no-ops. */
void gfx_prim_init(void);

/* Reset per-frame state: clip to the whole bound canvas, blend SRC,
 * identity transform. The reference client does this at every frame start
 * and on checkpoint render. */
void gfx_prim_begin_frame(void);

/* Bind the framebuffer draw ops rasterise into (caller-owned pixels). Also
 * resets the frame state so the new canvas starts clean. */
void gfx_prim_set_framebuffer(const gfx_framebuffer_t *fb);

/* Pointer to the live state (for serialisation / diagnostics). */
const gfx_state_t *gfx_prim_state(void);

/* ------------------------------------------------------------------ */
/* Draw ops (parameters mirror KDP v2 1:1)                             */
/* ------------------------------------------------------------------ */

/* CLEAR: fill the whole canvas regardless of clip. */
void gfx_prim_clear(uint16_t colour);

/* RECT: x, y, w, h, colour. Geometry is transformed by the state matrix;
 * the rasteriser receives the transformed corners. */
void gfx_prim_rect(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t colour);

/* RECT_ROUND: as RECT plus a corner radius r. */
void gfx_prim_round_rect(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t colour,
                         uint8_t r);

/* CIRCLE: cx, cy, r, colour. */
void gfx_prim_circle(int16_t cx, int16_t cy, uint16_t r, uint16_t colour);

/* LINE: x0,y0,x1,y1, width, colour. */
void gfx_prim_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t width,
                   uint16_t colour);

/* TRIANGLE: x0,y0,x1,y1,x2,y2, colour. */
void gfx_prim_triangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2,
                       uint16_t colour);

/* GRADIENT_LINEAR: x0,y0,x1,y1, stops (n <= GFX_PRIM_MAX_STOPS). */
void gfx_prim_gradient_linear(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                              const gfx_gradient_stop_t *stops, uint8_t n);

/* GRADIENT_RADIAL: cx,cy,r, stops. */
void gfx_prim_gradient_radial(int16_t cx, int16_t cy, uint16_t r,
                              const gfx_gradient_stop_t *stops, uint8_t n);

/* TEXT: x, y, font, size, colour, utf8 bytes. Placeholder: rasterises via
 * the registered glyph provider (see gfx_prim_set_text_glyph_fn); with no
 * provider registered it draws nothing. Bytes < 0x20 are skipped without
 * advance (reference atlas behaviour). */
void gfx_prim_text(int16_t x, int16_t y, uint8_t font, uint8_t size, uint16_t colour,
                   const uint8_t *utf8, size_t len);

/* BLIT: x, y, w, h, res, alpha. Resolves `res` in the static resource
 * table; an unregistered resource draws nothing. */
void gfx_prim_blit(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t res, uint8_t alpha);

/* ------------------------------------------------------------------ */
/* State ops (serialise 1:1 with the KDP v2 state ops)                 */
/* ------------------------------------------------------------------ */

/* CLIP: intersect the new clip with the current one (reference client
 * behaviour: CLIP is cumulative; the golden corpus never nests clips, so
 * replace-vs-intersect is unobservable there - we follow the client). */
void gfx_prim_clip(int16_t x, int16_t y, uint16_t w, uint16_t h);

/* CLIP_RESET: clip to the whole bound canvas. */
void gfx_prim_clip_reset(void);

/* BLEND_MODE: 0 SRC, 1 SRC_OVER, 2 SRC_IN (see gfx_blend_mode_t). */
void gfx_prim_blend_mode(uint8_t mode);

/* TRANSFORM: 3x3 16.16 matrix, row-major (9 s32, exactly the wire layout). */
void gfx_prim_transform(const int32_t matrix[9]);

/* TRANSFORM_RESET: identity. */
void gfx_prim_transform_reset(void);

/* ------------------------------------------------------------------ */
/* Retained resources (BLIT)                                           */
/* ------------------------------------------------------------------ */

#define GFX_PRIM_MAX_RESOURCES 32U
#define GFX_PRIM_MAX_STOPS 16U

/* Register an image resource under `res` (0..GFX_PRIM_MAX_RESOURCES-1);
 * `img` is copied by value, `img->data` stays caller-owned. Replaces any
 * existing entry. Returns false when res is out of range or img is NULL. */
bool gfx_prim_resource_register(uint16_t res, const gfx_image_t *img);
bool gfx_prim_resource_unregister(uint16_t res);
const gfx_image_t *gfx_prim_resource(uint16_t res);

/* ------------------------------------------------------------------ */
/* TEXT placeholder: glyph provider (the font wave registers one)      */
/* ------------------------------------------------------------------ */

/*
 * Provider contract for the font wave: given font/size/codepoint (a raw
 * UTF-8 byte; the v1/v2 ASCII convention is one byte per glyph), fill
 * *out_glyph with the bitmap at scale 1 and *out_advance with the advance
 * width in pixels. Return false to skip the codepoint (no draw, no
 * advance). The prim layer scales the bitmap and the advance by the state
 * transform's (sx, sy), mirroring the reference atlas path.
 */
typedef bool (*gfx_text_glyph_fn)(void *user, uint8_t font, uint8_t size, uint8_t codepoint,
                                  gfx_glyph_t *out_glyph, int32_t *out_advance);

void gfx_prim_set_text_glyph_fn(gfx_text_glyph_fn fn, void *user);

#ifdef __cplusplus
}
#endif

#endif /* AP510_GYRFALCON_PRIM_H */
