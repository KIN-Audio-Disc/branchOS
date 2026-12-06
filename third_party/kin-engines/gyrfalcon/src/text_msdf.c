/* text_msdf.c — the ONE native wire-v7 text path.
 *
 * A bound MSDF face (gfx_msdf_face_view), a Q8 em, a BAM16 angle and the
 * pinned 12-byte Sepia shadow record go in. Sepia's ONE sampler emits shadow,
 * stroke and glyph coverage rows; this file folds those rows into ONE bounded
 * per-cell code (none/face/band/shadow), then calls c_plot ONCE per accepted
 * pixel. There is no bitmap '?' fallback, no host-side replay and no second
 * rasteriser: UTF-8 is decoded here once and the scalar is looked up by
 * Sepia's canonical codepoint rule.
 */
#include "gyrfalcon_color.h"

#include "gyrfalcon_internal.h"

#define GFX_TEXT_RUN_MAX GFX_DOMAIN_TEXT_N_MAX
#define GFX_TEXT_ROW_BYTES GFX_DOMAIN_GRADIENT_POSITION_MAX /* 255: the wire cap */
/* The panel's whole box: one static, allocation-free sheet reused per glyph.
 * Sepia clips its rows to the canvas, so no event can fall outside it. */
static uint8_t g_text_cov[LK_COLOR_W * LK_COLOR_H];
static uint8_t g_text_cov_byte[LK_COLOR_W * LK_COLOR_H];

static int cov_priority(int code) {
  if (code == GFX_DOMAIN_TEXT_COVERAGE_FACE) return 3;
  if (code == GFX_DOMAIN_TEXT_COVERAGE_BAND) return 2;
  if (code == GFX_DOMAIN_TEXT_COVERAGE_SHADOW) return 1;
  return 0; /* none=0 < shadow=1 < band=2 < face=3 */
}

typedef struct {
  int x0, y0, x1, y1;
  int face_on, band_on;
} cov_box;

static void text_sincos(uint16_t angle, int32_t *s, int32_t *c) {
  lk_bam_sincos((int)angle, s, c);
}

/* Sepia emits pass rows; the band wins overlap, then the face, then the
 * shadow. One byte per destination pixel is the only coverage state. */
static void text_row(void *user, int pass, int x, int y, int w,
                     const uint8_t *coverage) {
  cov_box *box = (cov_box *)user;
  int code;
  int i;
  if (pass == SEPIA_PASS_STROKE) {
    if (!box->band_on) return;
    code = GFX_DOMAIN_TEXT_COVERAGE_BAND;
  } else if (pass == SEPIA_PASS_GLYPH) {
    if (!box->face_on) return;
    code = GFX_DOMAIN_TEXT_COVERAGE_FACE;
  } else {
    code = GFX_DOMAIN_TEXT_COVERAGE_SHADOW;
  }
  if (y < 0 || y >= LK_COLOR_H) {
    return;
  }
  for (i = 0; i < w; ++i) {
    int px = x + i;
    uint8_t old;
    if (px < 0 || px >= LK_COLOR_W) {
      continue;
    }
    if (box->x0 < 0 || px < box->x0) box->x0 = px;
    if (px > box->x1) box->x1 = px;
    if (box->y0 < 0 || y < box->y0) box->y0 = y;
    if (y > box->y1) box->y1 = y;
    if (coverage[i] == 0U) {
      continue;
    }
    old = g_text_cov[(size_t)y * LK_COLOR_W + (size_t)px];
    if (cov_priority(code) > cov_priority(old)) {
      g_text_cov[(size_t)y * LK_COLOR_W + (size_t)px] = (uint8_t)code;
      g_text_cov_byte[(size_t)y * LK_COLOR_W + (size_t)px] = coverage[i];
    } else if (code == (int)old && coverage[i] > g_text_cov_byte[
                   (size_t)y * LK_COLOR_W + (size_t)px]) {
      g_text_cov_byte[(size_t)y * LK_COLOR_W + (size_t)px] = coverage[i];
    }
  }
}

/* Canonical UTF-8 only: overlong C0/C1, surrogates and >U+10FFFF are
 * rejected. An invalid scalar advances ONE byte and draws nothing; there is
 * no replacement glyph and no cross-face fallback. */
static uint32_t text_scalar(const char *s, int n, int *used) {
  const uint8_t *p = (const uint8_t *)s;
  uint32_t cp;
  int k, need;
  *used = 1;
  if (n < 1) return 0xFFFFFFFFU;
  if (p[0] < 0x80U) return p[0];
  if (p[0] >= 0xC2U && p[0] <= 0xDFU) { need = 2; cp = p[0] & 0x1FU; }
  else if (p[0] >= 0xE0U && p[0] <= 0xEFU) { need = 3; cp = p[0] & 0x0FU; }
  else if (p[0] >= 0xF0U && p[0] <= 0xF4U) { need = 4; cp = p[0] & 0x07U; }
  else return 0xFFFFFFFFU; /* C0/C1 overlong, continuation byte or F5..FF */
  if (need > n) return 0xFFFFFFFFU;
  for (k = 1; k < need; ++k) {
    if ((p[k] & 0xC0U) != 0x80U) return 0xFFFFFFFFU;
    cp = (cp << 6) | (uint32_t)(p[k] & 0x3FU);
  }
  if ((need == 3 && cp < 0x800U) || (need == 4 && cp < 0x10000U) ||
      cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
    return 0xFFFFFFFFU;
  }
  *used = need;
  return cp;
}

/* Binary search the sorted 6-byte kern records from the bound face. */
static int text_kern(const gfx_msdf_face_view *view, uint32_t left,
                     uint32_t right) {
  uint32_t lo = 0U, hi = view->face.kern_count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2U;
    const sepia_kern_t *k = &view->face.kerns[mid];
    uint64_t key = ((uint64_t)k->left_cp << 16) | (uint64_t)k->right_cp;
    uint64_t want = ((uint64_t)left << 16) | (uint64_t)right;
    if (key == want) return (int)k->kern_fu;
    if (key < want) lo = mid + 1U; else hi = mid;
  }
  return 0;
}

static int16_t sat16(int64_t v) {
  if (v < -32768) return -32768;
  if (v > 32767) return 32767;
  return (int16_t)v;
}

static lk_rgba scaled_ink(lk_rgba ink, uint8_t coverage) {
  ink.a = (uint8_t)(((unsigned)ink.a * (unsigned)coverage + 127U) / 255U);
  return ink;
}

void c_text_msdf(lk_ccanvas *c, const void *face_view, int x, int y,
                 uint16_t angle_bam16, uint16_t em_q8, int align,
                 const char *text, int n, int tracking_q8, int word_q8,
                 int flags, lk_rgba face, lk_rgba band, lk_rgba shadow_ink,
                 int face_on, int band_on, int band_weight) {
  const gfx_msdf_face_view *view = (const gfx_msdf_face_view *)face_view;
  const sepia_glyph_t *glyph[GFX_TEXT_RUN_MAX];
  uint32_t scalar[GFX_TEXT_RUN_MAX];
  int64_t advance[GFX_TEXT_RUN_MAX];
  int count = 0;
  int64_t total = 0;
  int64_t anchor_x, anchor_y;
  sepia_ctx_t ctx;
  sepia_shadow_t sh;
  uint8_t row[GFX_TEXT_ROW_BYTES];
  int32_t sin_q16, cos_q16;
  int i, used, trim = 0;
  cov_box box;

  if (c == 0 || view == 0 || view->face.glyphs == 0 || text == 0 ||
      n < 1 || n > (int)GFX_TEXT_RUN_MAX || em_q8 < GFX_DOMAIN_TEXT_EM_Q8_MIN ||
      align < (int)GFX_DOMAIN_TEXT_ALIGN_MIN ||
      align > (int)GFX_DOMAIN_TEXT_ALIGN_MAX ||
      band_weight < 0 ||
      band_weight > (int)GFX_DOMAIN_STYLE_TEXT_STROKE_WEIGHT_MAX) {
    return;
  }
  if (c->w > LK_COLOR_W || c->h > LK_COLOR_H) {
    return;
  }
  if ((flags & (int)GFX_DOMAIN_TEXT_FLAG_KNOWN) != 0) {
    return; /* named-refused by the executor before this verb */
  }
  lk_bam_sincos((int)angle_bam16, &sin_q16, &cos_q16);
  if (angle_bam16 == 0U) { sin_q16 = 0; cos_q16 = LK_XFORM_ONE; }
  if ((flags & GFX_DOMAIN_TEXT_FLAG_TRIM_LEFT) != 0) {
    while (trim < n && text[trim] == ' ') ++trim;
  }
  i = trim;
  while (i < n) {
    uint32_t cp = text_scalar(text + i, n - i, &used);
    i += used;
    scalar[count] = cp;
    glyph[count] = sepia_glyph_by_codepoint(&view->face, cp);
    advance[count] = total;
    if (glyph[count] != 0) {
      int kern = (count > 0 && scalar[count - 1] != 0xFFFFFFFFU)
                     ? text_kern(view, scalar[count - 1], cp) : 0;
      int64_t step = ((int64_t)glyph[count]->adv_fu * (int64_t)em_q8 *
                      LK_XFORM_ONE) / ((int64_t)view->face.upm << 8);
      step += ((int64_t)tracking_q8 + (cp == 0x20U ? (int64_t)word_q8 : 0)) * 256;
      step += ((int64_t)kern * (int64_t)em_q8 * LK_XFORM_ONE) /
              ((int64_t)view->face.upm << 8);
      total += step;
      if (total < 0) total = 0;
    }
    count++;
  }
  if (total <= 0) return;
  anchor_x = x * LK_XFORM_ONE;
  anchor_y = y * LK_XFORM_ONE;
  if (align == 1) anchor_x -= total / 2;
  else if (align == 2) anchor_x -= total;
  ctx.sincos = text_sincos;
  ctx.atlas = view->atlas;
  ctx.atlas_w = view->atlas_w;
  ctx.atlas_h = view->atlas_h;
  ctx.panel_w = c->w;
  ctx.panel_h = c->h;
  ctx.row_bytes = (int)sizeof(row);
  {
    uint8_t *p = (uint8_t *)&sh;
    size_t k;
    for (k = 0U; k < sizeof(sh); ++k) p[k] = 0U;
  }
  {
    lk_text_shadow s = c_pen_text_shadow(c);
    sh.enable = s.enable; sh.colour = s.colour; sh.opacity = s.opacity;
    sh.reserved = 0U; sh.angle_bam16 = s.angle_bam16;
    sh.distance_q8 = s.distance_q8; sh.blur_q8 = s.blur_q8; sh.grow_q8 = s.grow_q8;
  }
  c_op_begin(c);
  for (i = 0; i < count; ++i) {
    sepia_run_t run;
    int64_t px, py;
    if (glyph[i] == 0) continue; /* invalid/unmapped: advance, draw nothing */
    px = anchor_x + (advance[i] * (int64_t)cos_q16) / LK_XFORM_ONE;
    py = anchor_y + (advance[i] * (int64_t)sin_q16) / LK_XFORM_ONE;
    run.atlas_index = glyph[i]->atlas_index;
    run.x = sat16(px >> 16);
    run.y = sat16(py >> 16);
    run.angle_bam16 = angle_bam16;
    run.em_q8 = em_q8;
    run.color = 0U;
    run.flags = (uint8_t)((flags & GFX_DOMAIN_TEXT_FLAG_NO_OPTICAL) != 0
                              ? SEPIA_RUN_NO_OPTICAL : 0U);
    run.frac_x = (uint8_t)((px >> 8) & 0xFFU);
    run.frac_y = (uint8_t)((py >> 8) & 0xFFU);
    box.x0 = -1; box.y0 = -1; box.x1 = -1; box.y1 = -1;
    box.face_on = face_on; box.band_on = band_on;
    for (size_t k = 0; k < sizeof(g_text_cov); ++k) {
      g_text_cov[k] = 0U;
      g_text_cov_byte[k] = 0U;
    }
    sepia_draw_run_stroked(&ctx, &view->face, &run, &sh,
                           band_on ? (uint8_t)band_weight : 0U,
                           row, text_row, &box);
    if (box.x0 < 0 || box.y0 < 0) continue;
    for (int yy = box.y0; yy <= box.y1; ++yy) {
      for (int xx = box.x0; xx <= box.x1; ++xx) {
        uint8_t code = g_text_cov[(size_t)yy * LK_COLOR_W + (size_t)xx];
        lk_rgba ink;
        if (code == 0U) continue;
        if (code == GFX_DOMAIN_TEXT_COVERAGE_FACE) ink = face;
        else if (code == GFX_DOMAIN_TEXT_COVERAGE_BAND) ink = band;
        else ink = shadow_ink;
        ink = scaled_ink(ink,
              g_text_cov_byte[(size_t)yy * LK_COLOR_W + (size_t)xx]);
        c_plot(c, xx, yy, ink);
      }
    }
  }
}

int gfx_text_msdf_res(lk_ccanvas *c, const gfx_res_store *store, int x, int y,
                      int font, uint16_t angle_bam16, uint16_t em_q8, int align,
                      const char *text, int n, int tracking_q8, int word_q8,
                      int flags, lk_rgba face, lk_rgba band,
                      int face_on, int band_on, int band_weight,
                      const char **why) {
  gfx_msdf_face_view view;
  lk_text_shadow s = c_pen_text_shadow(c);
  lk_rgba shadow_ink;
  if (!gfx_res_view_msdf_face(store, (uint8_t)font, &view)) {
    *why = "text: no MSDF face bound for this font (FONT_FACE HAS_MSDF + a "
           "committed MSDF resource are required)";
    return 0;
  }
  if (s.colour > 2U || s.reserved != 0U) {
    *why = "text: the text_shadow state is outside its generated domain";
    return 0;
  }
  shadow_ink = face;
  if (s.colour == 1U) shadow_ink = c_pen_stroke_rgba(c);
  else if (s.colour == 2U) shadow_ink = c_pen_text_rgba(c);
  shadow_ink.a = (uint8_t)(((unsigned)shadow_ink.a * (unsigned)s.opacity + 127U) / 255U);
  c_text_msdf(c, &view, x, y, angle_bam16, em_q8, align, text, n,
              tracking_q8, word_q8, flags, face, band, shadow_ink,
              face_on, band_on, band_weight);
  return 1;
}
