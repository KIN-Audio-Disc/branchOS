/* rgb222.c — RGB222 pack/expand, the frame quantiser and its ordered dither.
 *
 * Working RGB888 (0..255/channel) -> RGB222 (0..3/channel, packed `rrggbb`).
 * Ordered Bayer 4x4 only: no temporal dither, no error diffusion (the
 * kin-emu colour dump maps channels back with ch*85 for the same reason).
 * That is a POWER decision, not a taste one: a per-pixel temporal phase would
 * make every dithered pixel dirty on every frame, so the panel would be
 * rewritten continuously instead of flushed by dirty lines — bus bandwidth and
 * power this device has neither to spare. Spatial-only dither keeps the
 * dirty-line flush (one bit per gate line) honest, and it is why bits 7..6 of
 * the packed byte are RESERVED and never written: the only field they were
 * reserved for was a temporal-dither phase, and that is rejected (owner
 * decision, recorded in gyrfalcon_color.h and README.md).
 * Integer-only, allocation-free, deterministic (D2/D3/D5).
 *
 * Exact path: q = (v*3 + 127)/255 maps {0,85,170,255} -> {0,1,2,3} exactly.
 * Dithered path: exact levels still snap (v*3 % 255 == 0 => no spread, so
 * solid 64-chip fills stay solid under dither); any in-between value spreads
 * with threshold t = bayer*17, rounding up iff rem + t >= 255, so round-up
 * density is rem/255. c_quantize_to is the ONLY writer of a packed frame;
 * c_quantize_frame is its default RGB222 destination (`c->fb`) and a no-op
 * when the canvas carries no `fb`.
 *
 * Both paths read the packed `gfx_quant_lut` instead of dividing per channel:
 * one load turns (v*3)/255, the exact-level snap and the Bayer threshold into
 * a base plus one compare. tests/test_color.c pins all 256 entries against
 * the arithmetic formula for every Bayer cell and both flags. The frame walk
 * also resolves the round aperture once per row: a row is one visible x run,
 * zeroed either side (aperture-outside pixels are written 0 by design).
 *
 * The output-side palette LUT (c_quantize_frame_lut) is also here, because it
 * is the RGB222 frame writer with one extra step per pixel: quantise exactly
 * as the plain writer does (`c_quant_px_lut(px, 0, 0)` — the same helper, the
 * same row/aperture walk, the same zeroing) and then remap the packed 6-bit
 * code through a caller-owned 64-entry table. The plain writer carries no
 * branch, no table and no extra pass for a feature it does not need, and the
 * palette caller pays for one dependent table load per aperture pixel.
 *
 * Packings live here too, next to the RGB222 arithmetic they grew from: one
 * pure packer per format (lk_color_pack_px) plus the size helpers. RGB565 and
 * RGBA8888 are destinations, not engines — they read the same `work` buffer
 * and share the same aperture walk, which is what makes "a packing is a
 * packer, never an engine" true by construction. RGB222 is the only packing
 * that dithers (the panel is the one 6-bit consumer); RGB565 truncates and
 * RGBA8888 copies verbatim, so `dither` is ignored for those two. */
#include "gyrfalcon_color.h"

#include "gyrfalcon_internal.h"

uint8_t lk_rgb222_pack(uint8_t r, uint8_t g, uint8_t b) {
  uint32_t qr = r > 3u ? 3u : (uint32_t)r;
  uint32_t qg = g > 3u ? 3u : (uint32_t)g;
  uint32_t qb = b > 3u ? 3u : (uint32_t)b;
  return (uint8_t)((qr << 4) | (qg << 2) | qb);
}

lk_rgba lk_rgba_from222(uint8_t v222, uint8_t alpha) {
  lk_rgba o;
  o.r = (uint8_t)(((uint32_t)(v222 >> 4) & 3u) * 85u);
  o.g = (uint8_t)(((uint32_t)(v222 >> 2) & 3u) * 85u);
  o.b = (uint8_t)(((uint32_t)v222 & 3u) * 85u);
  o.a = alpha;
  return o;
}

/* Committed ordered-dither matrix, values 0..15 (level L in 0..16). This TU
 * owns it because dithering is its whole job; c_quantize_frame's colour path
 * is the only consumer. */
const uint8_t gfx_bayer4[4][4] = {
    {0, 8, 2, 10},
    {12, 4, 14, 6},
    {3, 11, 1, 9},
    {15, 7, 13, 5},
};

/* Packed quantise table, derived from the arithmetic formula (values are
 * regenerated only by re-deriving that formula; the test pins every entry):
 *   bits 0..1  base  = (v*3)/255
 *   bits 2..6  up_at = ceil((255 - (v*3)%255)/17), or 16 for an exact level
 *   bit  7     exact round-up bit for the non-dithered path ((v*3)%255 >= 128)
 * A dithered channel rounds up when its Bayer CELL index (0..15) reaches
 * up_at; an exact level stores 16, which no cell reaches. */
const uint8_t gfx_quant_lut[256] = {
    0x40, 0x3C, 0x3C, 0x3C, 0x3C, 0x3C, 0x38, 0x38, 0x38, 0x38, 0x38, 0x38,
    0x34, 0x34, 0x34, 0x34, 0x34, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x2C,
    0x2C, 0x2C, 0x2C, 0x2C, 0x2C, 0x28, 0x28, 0x28, 0x28, 0x28, 0x24, 0x24,
    0x24, 0x24, 0x24, 0x24, 0x20, 0x20, 0x20, 0xA0, 0xA0, 0xA0, 0x9C, 0x9C,
    0x9C, 0x9C, 0x9C, 0x98, 0x98, 0x98, 0x98, 0x98, 0x98, 0x94, 0x94, 0x94,
    0x94, 0x94, 0x94, 0x90, 0x90, 0x90, 0x90, 0x90, 0x8C, 0x8C, 0x8C, 0x8C,
    0x8C, 0x8C, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x84, 0x84, 0x84, 0x84,
    0x84, 0x41, 0x3D, 0x3D, 0x3D, 0x3D, 0x3D, 0x39, 0x39, 0x39, 0x39, 0x39,
    0x39, 0x35, 0x35, 0x35, 0x35, 0x35, 0x31, 0x31, 0x31, 0x31, 0x31, 0x31,
    0x2D, 0x2D, 0x2D, 0x2D, 0x2D, 0x2D, 0x29, 0x29, 0x29, 0x29, 0x29, 0x25,
    0x25, 0x25, 0x25, 0x25, 0x25, 0x21, 0x21, 0x21, 0xA1, 0xA1, 0xA1, 0x9D,
    0x9D, 0x9D, 0x9D, 0x9D, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x95, 0x95,
    0x95, 0x95, 0x95, 0x95, 0x91, 0x91, 0x91, 0x91, 0x91, 0x8D, 0x8D, 0x8D,
    0x8D, 0x8D, 0x8D, 0x89, 0x89, 0x89, 0x89, 0x89, 0x89, 0x85, 0x85, 0x85,
    0x85, 0x85, 0x42, 0x3E, 0x3E, 0x3E, 0x3E, 0x3E, 0x3A, 0x3A, 0x3A, 0x3A,
    0x3A, 0x3A, 0x36, 0x36, 0x36, 0x36, 0x36, 0x32, 0x32, 0x32, 0x32, 0x32,
    0x32, 0x2E, 0x2E, 0x2E, 0x2E, 0x2E, 0x2E, 0x2A, 0x2A, 0x2A, 0x2A, 0x2A,
    0x26, 0x26, 0x26, 0x26, 0x26, 0x26, 0x22, 0x22, 0x22, 0xA2, 0xA2, 0xA2,
    0x9E, 0x9E, 0x9E, 0x9E, 0x9E, 0x9A, 0x9A, 0x9A, 0x9A, 0x9A, 0x9A, 0x96,
    0x96, 0x96, 0x96, 0x96, 0x96, 0x92, 0x92, 0x92, 0x92, 0x92, 0x8E, 0x8E,
    0x8E, 0x8E, 0x8E, 0x8E, 0x8A, 0x8A, 0x8A, 0x8A, 0x8A, 0x8A, 0x86, 0x86,
    0x86, 0x86, 0x86, 0x43,
};

_Static_assert(sizeof(gfx_quant_lut) == 256, "one quant entry per channel value");

/* Bayer cell index (0..15) for (x, y): the matrix value, not the 0..255
 * threshold. */
static unsigned c_bayer_cell(int x, int y) {
  return gfx_bayer4[(unsigned)y & 3u][(unsigned)x & 3u];
}

/* The pre-LUT arithmetic, kept byte-identical for a public caller that passes
 * a channel value above 255 (uint8_t buffer pixels never do). */
static uint32_t c_quant_ch_slow(uint32_t v, unsigned cell, int dither) {
  uint32_t q3 = v * 3u;
  uint32_t base = q3 / 255u;
  if (dither == 0)
    return (q3 + 127u) / 255u;
  if (q3 % 255u == 0u)
    return base;
  if ((q3 % 255u) + cell * 17u >= 255u)
    base++;
  return base > 3u ? 3u : base;
}

/* One channel 0..255 -> 0..3 straight from the packed table. `cell` is the
 * Bayer matrix value (0..15); `dither` mirrors c_quantize_frame's flag. */
static uint32_t c_quant_lut_ch(uint32_t v, unsigned cell, int dither) {
  uint32_t e = gfx_quant_lut[v];
  if (dither == 0)
    return (e & 3u) + (e >> 7); /* bit 7: exact-path round-up */
  return (e & 3u) + (cell >= ((e >> 2) & 31u) ? 1u : 0u);
}

/* One channel, preserving the pre-LUT arithmetic for a channel value above
 * 255 (only reachable through the public helper; buffer pixels are bytes). */
static uint32_t c_quant_ch(uint32_t v, unsigned cell, int dither) {
  if (v > 255u)
    return c_quant_ch_slow(v, cell, dither);
  return c_quant_lut_ch(v, cell, dither);
}

/* One working pixel -> packed RGB222 (top two bits zero). Shared by
 * c_quantize_frame; exposed for the golden tests. */
uint8_t lk_color_quant_px(uint32_t r, uint32_t g, uint32_t b, int x, int y,
                          int dither) {
  unsigned cell = c_bayer_cell(x, y);
  uint32_t qr = c_quant_ch(r, cell, dither);
  uint32_t qg = c_quant_ch(g, cell, dither);
  uint32_t qb = c_quant_ch(b, cell, dither);
  return (uint8_t)((qr << 4) | (qg << 2) | qb);
}

/* One byte of the packed RGB222 plane, straight from the table. */
static uint8_t c_quant_px_lut(const uint8_t *px, unsigned cell, int dither) {
  return (uint8_t)((c_quant_lut_ch(px[0], cell, dither) << 4) |
                   (c_quant_lut_ch(px[1], cell, dither) << 2) |
                   c_quant_lut_ch(px[2], cell, dither));
}

/* ---- Packings ----------------------------------------------------------
 *
 * Sizes first: one declaration of the byte cost, so a caller can bound a
 * destination without knowing which packing it picked (and without
 * LK_COLOR_FB_BYTES' baked-in 240x240 assumption). */
int lk_color_pack_bpp(lk_color_pack_t pack) {
  switch (pack) {
  case LK_PACK_RGB222:
    return 1;
  case LK_PACK_RGB565:
    return 2;
  case LK_PACK_RGBA8888:
    return 4;
  }
  return 0; /* not a packing: callers treat the size as 0 and write nothing */
}

size_t lk_color_pack_bytes(lk_color_pack_t pack, int w, int h) {
  int bpp = lk_color_pack_bpp(pack);
  if (bpp <= 0 || w <= 0 || h <= 0)
    return 0u;
  return (size_t)w * (size_t)h * (size_t)bpp;
}

/* The pure per-pixel packers. RGB222 is the canonical non-dithered pack
 * (lk_color_quant_px with dither 0: the same table arithmetic the frame walk
 * uses), so `x`/`y` are passed through for position-dependent packings and
 * are inert for this one. RGB565 is one little-endian word, low byte first;
 * RGBA8888 is R, G, B, alpha 255 in memory. All integer, no state. */
size_t lk_color_pack_px(lk_color_pack_t pack, uint8_t *dst,
                        const uint8_t *work_px, size_t x, size_t y) {
  if (dst == 0 || work_px == 0)
    return 0u;
  switch (pack) {
  case LK_PACK_RGB222:
    dst[0] = lk_color_quant_px(work_px[0], work_px[1], work_px[2], (int)x,
                               (int)y, 0);
    return 1u;
  case LK_PACK_RGB565: {
    uint32_t v = ((uint32_t)(work_px[0] & 0xF8u) << 8) |
                 ((uint32_t)(work_px[1] & 0xFCu) << 3) |
                 (uint32_t)(work_px[2] >> 3);
    dst[0] = (uint8_t)(v & 0xFFu); /* little-endian: low byte first */
    dst[1] = (uint8_t)(v >> 8);
    return 2u;
  }
  case LK_PACK_RGBA8888:
    dst[0] = work_px[0];
    dst[1] = work_px[1];
    dst[2] = work_px[2];
    dst[3] = 255u; /* the working buffer has no alpha plane: fully opaque */
    return 4u;
  }
  return 0u; /* unknown packing: dst untouched */
}

/* Zero [p, p + n) bytes. A plain byte loop so the compiler can still turn the
 * RGB222 aperture-outside spans into the memset this writer always used (the
 * single-writer cost is the same as before the packing split). */
static void c_zero_bytes(uint8_t *p, size_t n) {
  for (size_t k = 0; k < n; k++)
    p[k] = 0u;
}

/* The frame writer. The aperture walk and both RGB222 dither paths are the
 * code that produced the committed goldens, unchanged: only the row base
 * (`dst` + y*dst_stride instead of `c->fb` + y*stride) and the zero width
 * (bpp bytes instead of one) are parameterised. Non-RGB222 packings share the
 * same walk and delegate each visible pixel to lk_color_pack_px. */
void c_quantize_to(lk_ccanvas *c, lk_color_pack_t pack, uint8_t *dst,
                   size_t dst_stride, int dither) {
  int dz, bpp;
  if (c == 0 || dst == 0 || c->work == 0)
    return;
  bpp = lk_color_pack_bpp(pack);
  if (bpp <= 0)
    return;
  dz = dither != 0 ? 1 : 0;
  /* Every pixel is written: draws only ever touch the round aperture, so
   * without the explicit 0 below 21.5% of the destination would be whatever
   * the caller left there (audit §5.2). Inside-aperture pixels keep the exact
   * same quantise path, so the RGB222 goldens are byte-identical. The
   * aperture is one contiguous run per gate line, resolved once here. */
  for (int y = 0; y < c->h; y++) {
    uint8_t *drow = dst + (size_t)y * dst_stride;
    const uint8_t *brow = gfx_bayer4[(unsigned)y & 3u];
    size_t row_bytes = (size_t)c->w * (size_t)bpp;
    size_t run_lo, run_hi; /* aperture run, in bytes, inclusive of its start */
    long dy = (long)y - (long)LK_COLOR_CY;
    long lo = 0;
    long hi = -1;
    if (dy >= -(long)LK_COLOR_R && dy <= (long)LK_COLOR_R) {
      long dxm = (long)gfx_aperture_halfspan[dy + LK_COLOR_R];
      lo = (long)LK_COLOR_CX - dxm;
      hi = (long)LK_COLOR_CX + dxm;
      if (lo < 0)
        lo = 0;
      if (lo > (long)c->w)
        lo = (long)c->w; /* a canvas narrower than the aperture: no row bytes */
      if (hi > (long)c->w - 1)
        hi = (long)c->w - 1;
    }
    /* Aperture-outside bytes are written 0 in the packing's own width. */
    run_lo = (size_t)lo * (size_t)bpp;
    run_hi = (size_t)(hi + 1) * (size_t)bpp;
    c_zero_bytes(drow, run_lo);
    c_zero_bytes(drow + run_hi, row_bytes - run_hi);
    if (pack == LK_PACK_RGB222) {
      uint8_t *frow = drow; /* RGB222 is one byte per pixel: x is the offset */
      if (dz == 0) {
        long x = lo;
        for (; x + 3 <= hi; x += 4) {
          const uint8_t *px = c_px(c, (int)x, y);
          frow[x] = c_quant_px_lut(px, 0u, 0);
          frow[x + 1] = c_quant_px_lut(px + 3, 0u, 0);
          frow[x + 2] = c_quant_px_lut(px + 6, 0u, 0);
          frow[x + 3] = c_quant_px_lut(px + 9, 0u, 0);
        }
        for (; x <= hi; x++)
          frow[x] = c_quant_px_lut(c_px(c, (int)x, y), 0u, 0);
      } else {
        long x = lo;
        /* Peel to a 4-pixel boundary so each unrolled pixel has a constant
         * Bayer cell, then unroll 4 (the row stride in `fb` is a byte). */
        while (x <= hi && ((unsigned)x & 3u) != 0u) {
          frow[x] =
              c_quant_px_lut(c_px(c, (int)x, y), brow[(unsigned)x & 3u], 1);
          x++;
        }
        for (; x + 3 <= hi; x += 4) {
          const uint8_t *px = c_px(c, (int)x, y);
          frow[x] = c_quant_px_lut(px, brow[0], 1);
          frow[x + 1] = c_quant_px_lut(px + 3, brow[1], 1);
          frow[x + 2] = c_quant_px_lut(px + 6, brow[2], 1);
          frow[x + 3] = c_quant_px_lut(px + 9, brow[3], 1);
        }
        for (; x <= hi; x++) {
          frow[x] =
              c_quant_px_lut(c_px(c, (int)x, y), brow[(unsigned)x & 3u], 1);
        }
      }
    } else {
      /* Multi-byte packing: one pure packer call per visible pixel. The
       * aperture walk and the zeroing above are shared with RGB222, so a new
       * packing inherits the round-panel shape and the full-frame guarantee
       * without a second engine. */
      uint8_t *d = drow + (size_t)lo * (size_t)bpp;
      for (long x = lo; x <= hi; x++, d += (size_t)bpp) {
        (void)lk_color_pack_px(pack, d, c_px(c, (int)x, y), (size_t)x,
                               (size_t)y);
      }
    }
  }
}

/* The default destination: the RGB222 panel frame at `c->fb`, and a no-op
 * when the canvas was initialised fb-less (work is the only source of
 * pixels; `fb` is one possible destination). */
void c_quantize_frame(lk_ccanvas *c, int dither) {
  if (c == 0 || c->fb == 0)
    return;
  c_quantize_to(c, LK_PACK_RGB222, c->fb, (size_t)c->stride, dither);
}

/* The output-side palette LUT (the CLUT stage).
 *
 *   v   = code | reserved            (the byte this pixel packs to)
 *   fb  = (lut[v & 0x3f] & 0x3f) | (v & 0xc0)
 *
 * Bits 5..0 are the RGB222 colour code (`rrggbb`); bits 7..6 are RESERVED and
 * unused (see this file's header: they were held for a temporal-dither phase,
 * which is rejected on power grounds). The packed byte is not fully spoken
 * for, but a colour remap has no business deciding what those two bits mean:
 * the entry is masked to 0x3f (a table must not be able to inject them) and
 * the input byte's `v & 0xc0` is ORed straight back through. That is the whole
 * masking rule; there is no third mask.
 *
 * The reserved field is currently always zero in production, because the only
 * other writer of this plane (c_quantize_frame / c_quantize_to) clears the byte
 * to the 6-bit code. Reading the destination byte is what keeps the field
 * alive across this verb: the pack and the remap are ONE pass here precisely
 * because a pack-then-remap pair would have already zeroed the bits it is
 * supposed to preserve. Any future user of the field must be written up in the
 * frame contract (gyrfalcon_color.h) before code starts setting it; nothing in
 * this engine writes bits 7..6 today, and nothing should.
 *
 * Aperture-outside bytes are written 0, exactly as the plain writer leaves
 * them: they are not panel pixels, so there is no per-pixel field to preserve
 * and code 0's entry must not light a border that does not exist. `lut == NULL`
 * is `c_quantize_frame(c, 0)` verbatim — which also leaves bits 7..6 zero,
 * because that is what the plain writer has always done. */
void c_quantize_frame_lut(lk_ccanvas *c, const uint8_t lut[64]) {
  if (lut == 0) {
    /* No table: exactly the plain writer (no-op cases included), and the
     * reserved bits are left as the packer leaves them — zero. */
    c_quantize_frame(c, 0);
    return;
  }
  if (c == 0 || c->fb == 0 || c->work == 0)
    return;
  /* Same walk as c_quantize_to's RGB222 arm: one aperture run per row, the
   * outside zeroed in the packing's own width, the visible run packed with the
   * same per-pixel helper (c_quant_px_lut, dither 0). */
  for (int y = 0; y < c->h; y++) {
    uint8_t *frow = c->fb + (size_t)y * (size_t)c->stride;
    size_t row_bytes = (size_t)c->w;
    long dy = (long)y - (long)LK_COLOR_CY;
    long lo = 0;
    long hi = -1;
    if (dy >= -(long)LK_COLOR_R && dy <= (long)LK_COLOR_R) {
      long dxm = (long)gfx_aperture_halfspan[dy + LK_COLOR_R];
      lo = (long)LK_COLOR_CX - dxm;
      hi = (long)LK_COLOR_CX + dxm;
      if (lo < 0)
        lo = 0;
      if (lo > (long)c->w)
        lo = (long)c->w; /* a canvas narrower than the aperture */
      if (hi > (long)c->w - 1)
        hi = (long)c->w - 1;
    }
    c_zero_bytes(frow, (size_t)lo);
    c_zero_bytes(frow + (size_t)(hi + 1), row_bytes - (size_t)(hi + 1));
    for (long x = lo; x <= hi; x++) {
      uint8_t v = (uint8_t)(c_quant_px_lut(c_px(c, (int)x, y), 0u, 0) |
                            (frow[x] & 0xC0u));
      frow[x] = (uint8_t)((lut[v & 0x3Fu] & 0x3Fu) | (v & 0xC0u));
    }
  }
}
