/* image.c — lk_image: the handle, the pixel, the rectangle, the draw.
 *
 * include/leafos/leafos_image.h is the contract and docs/API.md is the reason
 * for it; this file is only the arithmetic. Four rules it is bound by, each of
 * which has cost this workspace a cycle before:
 *
 *   ONE QUANTISER. lk_image_draw quantises through gyrfalcon's
 *   lk_color_quant_px — the frame writer's own Bayer matrix and exact-level
 *   snap — at the DESTINATION pixel, exactly as src/pack.c's tile blit does for
 *   the pack's undithered wire art. There is no second dither here, no second
 *   matrix, and no pre-quantise: art is undithered on the wire and the dither is
 *   the blit's single pass (leafos_pack.h, pica docs/ART.md).
 *
 *   ONE SCALER. The destination -> source map is draw.c lk_cover_blit_hub's
 *   (sx = u * (w - 1) / (dst_w - 1), floor, edge to edge). A 176x176 image
 *   drawn into a 176-wide rect is therefore the IDENTITY map — which is what
 *   makes the medallion equivalence (tests/test_image.c gate d) a proof that
 *   this class reproduces the pack's own sampler rather than approximating it.
 *
 *   ONE RASTERISER. Every painted pixel goes through c_point, so the clip stack,
 *   the round aperture, the compositor, the dirty-line bit and the cost counters
 *   stay gyrfalcon's. This file plots; it does not rasterise.
 *
 *   NO OWNERSHIP. `px` is borrowed. Nothing here allocates, frees, copies a
 *   whole image or writes through a read-only handle — the compiler refuses the
 *   last one (lk_image_mut is a separate type), which is the point.
 *
 * Integer only, no heap, no float, no clock, no state outside the caller's
 * buffers and the core's canvas.
 */
#include "leafos_core.h"

#include "gyrfalcon_res.h" /* the caller-owned RGB444 LOD store */
#include "leafos_coverflow.h" /* LK_COVERFLOW_CENTER_*: the centre reflection's
                               * rect, whose disc it mirrors */
#include "leafos_image.h"
#include "leafos_sketch.h" /* lk_sketch_res_for + the 0xCA emitter */

#include "radial.h" /* LK_RADIAL_CX / LK_RADIAL_CY: the medallion's centre */

/* The tile id is high so it cannot name a font atlas; one LOD is committed
 * at a time and evicted before the next artist's bytes replace it. */
#define LK_IMAGE_RES_ID 0xE001u

/* Register tight-or-strided caller RGB444 bytes as ONE LOD. No pixel travels
 * through the wire arena; the chunk copy lands in the store's own pool. */
static int lk_image_resource(lk_core *c, lk_image img) {
  gfx_res_store *res = lk_sketch_res_for(c);
  const uint32_t bytes = (uint32_t)img.w * (uint32_t)img.h * 2u;
  int row;
  const char *why;

  if (res == 0 || img.format != LK_FMT_RGB444 ||
      bytes > (uint32_t)GFX_RES_LOD_BYTES)
    return 0;
  gfx_res_evict(res, LK_IMAGE_RES_ID);
  if (gfx_res_declare(res, LK_IMAGE_RES_ID, GFX_RES_KIND_IMAGE, 0,
                      img.w, img.h, GFX_RES_FMT_RGB444, bytes) != 0)
    return 0;
  for (row = 0; row < (int)img.h; row++) {
    why = gfx_res_chunk(res, LK_IMAGE_RES_ID,
                        (uint32_t)((size_t)row * (size_t)img.w * 2u),
                        img.px + (size_t)row * (size_t)img.stride,
                        (uint16_t)((uint32_t)img.w * 2u));
    if (why != 0)
      return 0;
  }
  return gfx_res_commit(res, LK_IMAGE_RES_ID, 0u) == 0;
}

/* ── Formats ─────────────────────────────────────────────────────────────
 *
 * One table, because a second `switch (format)` somewhere else is how two
 * answers to "how many bytes is this pixel" start. */
int lk_image_bpp(uint8_t format) {
  switch (format) {
  case LK_FMT_RGB444:
    return 2;
  case LK_FMT_RGB222:
    return 1;
  case LK_FMT_RGB888:
    return 3;
  default:
    return 0; /* not a format: every caller treats 0 as a refusal */
  }
}

/* Geometry, validated once, in the 16-bit fields the handle actually carries.
 * A stride <= 0 means TIGHT (w * bpp): the pack's art and the panel's working
 * buffer are both tight, and making the caller compute it would be a second
 * place to get it wrong. A stride NARROWER than one row cannot address the row,
 * so it is refused rather than clamped — the same rule lk_cover_bind applies. */
static int geometry(int w, int h, uint8_t format, int stride, uint16_t *w16,
                    uint16_t *h16, uint16_t *stride16) {
  const int bpp = lk_image_bpp(format);
  int64_t tight;
  if (bpp == 0)
    return 0;
  if (w <= 0 || h <= 0 || w > 65535 || h > 65535)
    return 0;
  tight = (int64_t)w * (int64_t)bpp;
  if (stride <= 0)
    stride = (int)tight;
  if ((int64_t)stride < tight || stride > 65535)
    return 0;
  *w16 = (uint16_t)w;
  *h16 = (uint16_t)h;
  *stride16 = (uint16_t)stride;
  return 1;
}

lk_image lk_image_new(const uint8_t *px, int w, int h, uint8_t format,
                      int stride) {
  lk_image img;
  img.w = 0u;
  img.h = 0u;
  img.format = 0u;
  img.stride = 0u;
  img.px = 0;
  if (px == 0)
    return img; /* the refusal value: a handle that names nothing */
  if (!geometry(w, h, format, stride, &img.w, &img.h, &img.stride))
    return img;
  img.format = format;
  img.px = px;
  return img;
}

lk_image_mut lk_image_mut_new(uint8_t *px, int w, int h, uint8_t format,
                              int stride) {
  lk_image_mut img;
  img.w = 0u;
  img.h = 0u;
  img.format = 0u;
  img.stride = 0u;
  img.px = 0;
  if (px == 0)
    return img;
  if (!geometry(w, h, format, stride, &img.w, &img.h, &img.stride))
    return img;
  img.format = format;
  img.px = px;
  return img;
}

lk_image lk_image_mut_view(const lk_image_mut *img) {
  lk_image out;
  out.w = 0u;
  out.h = 0u;
  out.format = 0u;
  out.stride = 0u;
  out.px = 0;
  if (img == 0 || img->px == 0)
    return out;
  out.w = img->w;
  out.h = img->h;
  out.format = img->format;
  out.stride = img->stride;
  out.px = img->px; /* the one direction const allows: writable -> readable */
  return out;
}

/* ── One pixel, by value ────────────────────────────────────────────────
 *
 * The byte order is the WIRE's, read as bytes rather than as a u16 word, so the
 * expansion cannot depend on the host's endianness (pica stores
 * `(r << 8) | (g << 4) | b` as a LITTLE-ENDIAN u16: byte 0 is `ggggbbbb`, byte 1
 * is `0000rrrr`). Expansion is nibble * 17 — the same full-scale map
 * gyrfalcon's lk_rgba_from222 uses for its 2-bit channels, one nibble up. */
lk_rgba lk_image_at(lk_image img, int x, int y) {
  lk_rgba o;
  const uint8_t *p;
  const int bpp = lk_image_bpp(img.format);
  o.r = 0u;
  o.g = 0u;
  o.b = 0u;
  o.a = 0u;
  if (bpp == 0 || img.px == 0)
    return o;
  if (x < 0 || y < 0 || x >= (int)img.w || y >= (int)img.h)
    return o;
  p = img.px + (size_t)y * (size_t)img.stride + (size_t)x * (size_t)bpp;
  switch (img.format) {
  case LK_FMT_RGB444:
    o.r = (uint8_t)(((uint32_t)p[1] & 15u) * 17u);
    o.g = (uint8_t)(((uint32_t)p[0] >> 4) * 17u);
    o.b = (uint8_t)(((uint32_t)p[0] & 15u) * 17u);
    o.a = 255u;
    return o;
  case LK_FMT_RGB222:
    /* The panel's packing, expanded by the engine's own rule (level * 85). */
    o = lk_rgba_from222(p[0], 255u);
    return o;
  case LK_FMT_RGB888:
    o.r = p[0];
    o.g = p[1];
    o.b = p[2];
    o.a = 255u;
    return o;
  default:
    return o; /* unreachable: lk_image_bpp already refused it */
  }
}

/* ── One pixel, in place ────────────────────────────────────────────────
 *
 * The nearest representable value, and NOT a dithered one: a store has no
 * destination coordinates to dither at, and the dither in this tree is the
 * blit's single pass. The RGB444 inverse is the exact inverse of the *17
 * expansion, rounded to nearest ((ch + 8) / 17), so put(at(v)) == v for every
 * value at() can produce. RGB222 goes through the canonical packer
 * (lk_color_quant_px with dither 0 — the non-dithered panel arithmetic
 * gyrfalcon_color.h names as THE packer), not through a second copy of it. */
int lk_image_put(lk_image_mut *img, int x, int y, lk_rgba c) {
  uint8_t *p;
  int bpp;
  if (img == 0 || img->px == 0)
    return LK_IMAGE_ERR_ARG;
  bpp = lk_image_bpp(img->format);
  if (bpp == 0)
    return LK_IMAGE_ERR_ARG;
  if (x < 0 || y < 0 || x >= (int)img->w || y >= (int)img->h)
    return LK_IMAGE_ERR_BOUNDS;
  p = img->px + (size_t)y * (size_t)img->stride + (size_t)x * (size_t)bpp;
  switch (img->format) {
  case LK_FMT_RGB444: {
    const uint32_t r4 = ((uint32_t)c.r + 8u) / 17u;
    const uint32_t g4 = ((uint32_t)c.g + 8u) / 17u;
    const uint32_t b4 = ((uint32_t)c.b + 8u) / 17u;
    p[0] = (uint8_t)((g4 << 4) | b4);
    p[1] = (uint8_t)r4; /* the wire's high byte uses its low nibble only */
    return LK_IMAGE_OK;
  }
  case LK_FMT_RGB222:
    p[0] = lk_color_quant_px(c.r, c.g, c.b, 0, 0, 0);
    return LK_IMAGE_OK;
  case LK_FMT_RGB888:
    p[0] = c.r;
    p[1] = c.g;
    p[2] = c.b;
    return LK_IMAGE_OK;
  default:
    return LK_IMAGE_ERR_ARG; /* unreachable: bpp refused it above */
  }
}

/* ── A rectangle, into the caller's handle ──────────────────────────────
 *
 * Per-pixel through at/put, so a padded source and a different destination
 * format are both just facts about the handles rather than special cases here.
 * Rows are walked with the handles' own strides, which is the whole claim: a
 * rectangle, never a smear.
 *
 * SELF-OVERLAP is the one case that needs an order, and it is memmove's: when
 * both handles name the SAME buffer with the SAME geometry, a forward walk would
 * clobber a source pixel it has not read yet if the source rectangle sits below
 * or to the right of the destination (sy > 0, or sy == 0 && sx > 0). Then the
 * walk runs backwards. Any other pairing (different buffers, different formats,
 * different strides) cannot alias pixel-for-pixel, so it walks forward. */
int lk_image_region(lk_image_mut *dst, lk_image src, int sx, int sy, int w,
                    int h) {
  int i, j, back = 0;
  if (dst == 0 || dst->px == 0)
    return LK_IMAGE_ERR_ARG;
  if (src.px == 0 || lk_image_bpp(dst->format) == 0 ||
      lk_image_bpp(src.format) == 0)
    return LK_IMAGE_ERR_ARG;
  if (w <= 0 || h <= 0)
    return LK_IMAGE_ERR_ARG;
  /* The source rectangle must be inside src, the destination rectangle inside
   * dst: a copy that half-lands is a refusal, not a partial write. */
  if (sx < 0 || sy < 0 || (int64_t)sx + (int64_t)w > (int64_t)src.w ||
      (int64_t)sy + (int64_t)h > (int64_t)src.h)
    return LK_IMAGE_ERR_BOUNDS;
  if ((int64_t)w > (int64_t)dst->w || (int64_t)h > (int64_t)dst->h)
    return LK_IMAGE_ERR_BOUNDS;
  if (dst->px == src.px && dst->format == src.format &&
      dst->stride == src.stride && (sy > 0 || (sy == 0 && sx > 0)))
    back = 1;
  for (j = 0; j < h; j++) {
    const int sj = back ? (h - 1 - j) : j;
    for (i = 0; i < w; i++) {
      const int si = back ? (w - 1 - i) : i;
      const lk_rgba c = lk_image_at(src, sx + si, sy + sj);
      if (lk_image_put(dst, si, sj, c) != LK_IMAGE_OK)
        return LK_IMAGE_ERR_BOUNDS; /* unreachable: bounds checked above */
    }
  }
  return LK_IMAGE_OK;
}

/* ── Commit a rectangle to the canvas (p5's updatePixels) ───────────────
 *
 * Every pixel goes through c_point, which owns the clip stack, the round
 * aperture, the compositor, the touched-pixel counter and the DIRTY-LINE bit.
 * That last one is the whole reason this verb exists: a write through
 * lk_image_put reaches the working buffer and NOTHING ELSE, so the panel flush —
 * which ships changed gate lines, not changed bytes — would not carry it. After
 * this call it does, for exactly the lines the rectangle covers.
 *
 * No second bitmap, no revision counter: the canvas already tracks dirty lines
 * (gyrfalcon_color.h "Partial-flush accessors"), and a second answer to "which
 * lines changed" is how a frame and its flush start disagreeing. */
int lk_image_touch(struct lk_core *canvas, lk_image img, int x, int y, int w,
                   int h) {
  int i, j;
  if (canvas == 0)
    return LK_IMAGE_ERR_ARG;
  if (img.px == 0 || lk_image_bpp(img.format) == 0)
    return LK_IMAGE_ERR_ARG;
  if (w <= 0 || h <= 0)
    return LK_IMAGE_ERR_ARG;
  if (x < 0 || y < 0 || (int64_t)x + (int64_t)w > (int64_t)img.w ||
      (int64_t)y + (int64_t)h > (int64_t)img.h)
    return LK_IMAGE_ERR_BOUNDS;
  for (j = 0; j < h; j++) {
    for (i = 0; i < w; i++) {
      const int px = x + i;
      const int py = y + j;
      c_point(&canvas->cc, px, py, lk_image_at(img, px, py));
    }
  }
  return LK_IMAGE_OK;
}

/* ── Draw it (p5's image()) ─────────────────────────────────────────────
 *
 * The destination -> source map is draw.c lk_cover_blit_hub's, integer and edge
 * to edge; a 1-pixel destination axis reads source index 0 rather than dividing
 * by zero. Then ONE quantise at the DESTINATION pixel (the pack's own single
 * pass, src/pack.c lk_pack_draw_tile) and c_point with the exact level, so the
 * frame writer's pass afterwards snaps it through byte for byte.
 *
 * The medallion clip is the ONE special case and it is a clip, not a second
 * draw: a destination rect that IS the medallion's square is the medallion, and
 * the medallion is the product's one circular surface (leafos_core.h "The
 * medallion": every centre pixel goes through lk_medallion_inside). Without it,
 * art drawn into the centre would paint the square's corners over the rim and
 * the sectors. The predicate is the existing one, and the rect is the existing
 * square — no new geometry is described here. */
int lk_image_draw(struct lk_core *canvas, lk_image img, int x, int y, int w,
                  int h, int opacity) {
  const int sw = (int)img.w;
  const int sh = (int)img.h;
  int dither, medallion, i, j, painted = 0;

  if (canvas == 0)
    return LK_IMAGE_ERR_ARG;
  if (img.px == 0 || lk_image_bpp(img.format) == 0)
    return LK_IMAGE_ERR_ARG;
  if (w <= 0 || h <= 0)
    return LK_IMAGE_ERR_ARG;
  if (opacity < 0)
    opacity = 0;
  else if (opacity > 255)
    opacity = 255;

  /* Photographic art always takes the ordered dither (lk_color_quant_px
   * with dither 1): the frame writer (draw.c lk_draw) quantizes the work
   * buffer with dither 0 so text and the nav ring land on exact levels, and
   * this blit is one of the two pre-quantized art paths that the writer then
   * snaps through unchanged. Independent of the tokens.dither flag. */
  dither = 1;
  medallion = (w == LK_MEDALLION_D && h == LK_MEDALLION_D &&
               x == LK_RADIAL_CX - LK_MEDALLION_R &&
               y == LK_RADIAL_CY - LK_MEDALLION_R);

  /* THE WIRE PATH: 0xCA reads sw/sh from the committed LOD, applies the same
   * edge-to-edge sx/sy map and takes the explicit medallion footprint when
   * this box IS the medallion square. The return value is the same count the
   * direct loop would report; only gfx_ops moves (one op, not one c_point
   * per pixel). */
  if (lk_image_resource(canvas, img)) {
    uint8_t flags = medallion ? GFX_IMAGE_FLAG_CLIP_MEDALLION : 0u;
    if (lk_sketch_image(canvas, LK_IMAGE_RES_ID, (int16_t)x, (int16_t)y,
                        (uint16_t)w, (uint16_t)h, flags,
                        GFX_IMAGE_DITHER_ORDERED, (uint8_t)opacity) ==
        GFX_OP_OK) {
      int count = 0;
      for (j = 0; j < h; j++) {
        const int dy = y + j;
        for (i = 0; i < w; i++) {
          const int dx = x + i;
          if (medallion && !lk_medallion_inside(dx - LK_RADIAL_CX,
                                                dy - LK_RADIAL_CY))
            continue;
          count += 1;
        }
      }
      return count;
    }
  }

  for (j = 0; j < h; j++) {
    const int dy = y + j;
    const int64_t sy = (h == 1) ? 0 : (int64_t)j * (int64_t)(sh - 1) /
                                            (int64_t)(h - 1);
    for (i = 0; i < w; i++) {
      const int dx = x + i;
      const int64_t sx = (w == 1) ? 0 : (int64_t)i * (int64_t)(sw - 1) /
                                              (int64_t)(w - 1);
      lk_rgba src;
      uint8_t q;
      /* The clip FIRST, so a clipped-away pixel is neither read nor
       * quantised: the circle is the destination's shape, not a mask over a
       * finished pass. */
      if (medallion &&
          !lk_medallion_inside(dx - LK_RADIAL_CX, dy - LK_RADIAL_CY))
        continue;
      src = lk_image_at(img, (int)sx, (int)sy);
      q = lk_color_quant_px(src.r, src.g, src.b, dx, dy, dither);
      c_point(&canvas->cc, dx, dy, lk_rgba_from222(q, (uint8_t)opacity));
      painted++;
    }
  }
  return painted;
}

/* ── Draw a vertical reflection (CoverFlow's floor) ─────────────────────
 *
 * The rect (x, y, w, h) is REFLECTED art: row j of the rect shows the
 * source row mirrored top-to-bottom (sy = (sh-1) - j*(sh-1)/(h-1), the same
 * edge-to-edge integer map as lk_image_draw, flipped), and each row's
 * opacity fades linearly from base_opacity at the cover's foot to 0 at the
 * bottom of the rect (integer, no float):
 *
 *   a(j) = base_opacity * (h - 1 - j) / (h - 1)   (h > 1; a(0) = base)
 *
 * The quantize and the plot are lk_image_draw's (ordered dither, c_point),
 * so the reflection is the same raster as the cover, flipped and faded,
 * and the panel clip/aperture/dirty-line rules are the canvas's, not this
 * loop's: a caller passes a rect that runs off the panel and only panel
 * pixels are plotted. When the rect is the CoverFlow centre reflection
 * (x = CX - 64, w = 128, y = CY + R, i.e. BROWSE's medallion footprint
 * below the r64 disc), each pixel is additionally clipped by
 * the disc mirrored about the rect's top edge (the reflection axis):
 * pixel (dx, j) below the axis is inside iff dx^2 + (R - j)^2 <= R^2
 * (j = rows below the foot), so the floor carries the circle's footprint
 * only, never the square's corners. Returns the number of destination
 * pixels handed to c_point, or LK_IMAGE_ERR_ARG as lk_image_draw. */
int lk_image_draw_reflect(struct lk_core *canvas, lk_image img, int x, int y,
                          int w, int h, int base_opacity) {
  const int sw = (int)img.w;
  const int sh = (int)img.h;
  /* The one centre reflection: BROWSE's medallion strip. */
  const int centre_reflect =
      (w == LK_COVERFLOW_CENTER_D &&
       x == LK_COVERFLOW_CX - LK_COVERFLOW_CENTER_R &&
       y == LK_COVERFLOW_CY + LK_COVERFLOW_CENTER_R);
  int i, j, painted = 0;

  if (canvas == 0)
    return LK_IMAGE_ERR_ARG;
  if (img.px == 0 || lk_image_bpp(img.format) == 0)
    return LK_IMAGE_ERR_ARG;
  if (w <= 0 || h <= 0)
    return LK_IMAGE_ERR_ARG;
  if (base_opacity < 0)
    base_opacity = 0;
  else if (base_opacity > 255)
    base_opacity = 255;
  if (base_opacity == 0)
    return 0;

  /* THE WIRE PATH: REVERSE-Y + ROW-FADE are 0xCA's explicit bits, and the
   * reflected-foot disc is the CLIP-REFLECT selector — the same predicates
   * as the loops below, evaluated before any texel or Bayer threshold. */
  if (lk_image_resource(canvas, img)) {
    uint8_t flags = GFX_IMAGE_FLAG_REVERSE_Y | GFX_IMAGE_FLAG_ROW_FADE;
    if (centre_reflect)
      flags |= GFX_IMAGE_FLAG_CLIP_REFLECT;
    if (lk_sketch_image(canvas, LK_IMAGE_RES_ID, (int16_t)x, (int16_t)y,
                        (uint16_t)w, (uint16_t)h, flags,
                        GFX_IMAGE_DITHER_ORDERED, (uint8_t)base_opacity) ==
        GFX_OP_OK) {
      int count = 0;
      for (j = 0; j < h; j++) {
        const int alpha = (h == 1) ? base_opacity
                                   : (base_opacity * (h - 1 - j)) / (h - 1);
        if (alpha <= 0)
          continue;
        for (i = 0; i < w; i++) {
          const int dx = x + i;
          if (centre_reflect) {
            const int off = LK_COVERFLOW_CENTER_R - j;
            const int rel = dx - LK_COVERFLOW_CX;
            if (rel * rel + off * off >
                LK_COVERFLOW_CENTER_R * LK_COVERFLOW_CENTER_R)
              continue;
          }
          count += 1;
        }
      }
      return count;
    }
  }

  for (j = 0; j < h; j++) {
    const int dy = y + j;
    const int64_t sy = (h == 1)
                           ? (int64_t)(sh - 1)
                           : (int64_t)(sh - 1) -
                                 (int64_t)j * (int64_t)(sh - 1) /
                                     (int64_t)(h - 1);
    const int alpha =
        (h == 1) ? base_opacity
                 : (base_opacity * (h - 1 - j)) / (h - 1);
    if (alpha <= 0)
      continue;
    for (i = 0; i < w; i++) {
      const int dx = x + i;
      const int64_t sx = (w == 1) ? 0 : (int64_t)i * (int64_t)(sw - 1) /
                                              (int64_t)(w - 1);
      lk_rgba src;
      uint8_t q;
      if (centre_reflect) {
        /* The disc mirrored about its foot (y, the top of this rect):
         * row j below the foot reflects row j above it, inside iff
         * (dx)^2 + (R - j)^2 <= R^2 in the cover disc's own axes — the
         * footprint shrinks away from the foot, never the corners. */
        const int off = LK_COVERFLOW_CENTER_R - j;
        const int rel = dx - LK_COVERFLOW_CX;
        if (rel * rel + off * off >
            LK_COVERFLOW_CENTER_R * LK_COVERFLOW_CENTER_R)
          continue;
      }
      src = lk_image_at(img, (int)sx, (int)sy);
      q = lk_color_quant_px(src.r, src.g, src.b, dx, dy, 1);
      c_point(&canvas->cc, dx, dy, lk_rgba_from222(q, (uint8_t)alpha));
      painted++;
    }
  }
  return painted;
}
