/* text_raster.c — the thin leafOS adapter over Sepia's MSDF runtime.
 *
 * Contract: docs/GLYPH_RUN.md §1.1 and §2.5. Layout (src/text.c) owns
 * POSITIONS; Sepia owns the METRICS ABI, slot lookup, atlas validation, the
 * Q16/Q8 box/rotation/sample math, coverage rows and the glyph/shadow/band
 * passes.
 * This file owns only what a font engine must not know: core state, the atlas
 * binding, system-colour resolution, the `coverage_blit` sink (the one
 * c_plot writer), and the KDP wire intent.
 *
 * There is deliberately no bilinear/median/box/rotation arithmetic here. A
 * second copy would be a second answer to the same glyph; the host Sepia
 * suite pins the arithmetic independently of this core.
 */
#include "leafos_core.h"
#include "leafos_sketch.h"

/* The wire the adapter writes: one op per run, `text` (0x06) upright,
 * `text_angle` (0xC2) rotated. Sepia never sees these bytes. */
_Static_assert(sizeof(lk_glyph_run_t) == 14, "a glyph run is 14 bytes");
_Static_assert(offsetof(lk_glyph_run_t, frac_x) == 12, "run: frac_x");
_Static_assert(offsetof(lk_glyph_run_t, frac_y) == 13, "run: frac_y");
_Static_assert(sizeof(sepia_glyph_t) == 16, "a glyph record is 16 bytes");
_Static_assert(sizeof(lk_text_shadow_t) == 12, "a text shadow is 12 bytes");
_Static_assert(LK_TEXT_RUN_NO_OPTICAL == SEPIA_RUN_NO_OPTICAL,
               "run flag mirrors the Sepia bit");
_Static_assert(LK_TEXT_OPTICAL_K_Q8 == SEPIA_OPTICAL_K_Q8 &&
                   LK_TEXT_OPTICAL_MAX_Q8 == SEPIA_OPTICAL_MAX_Q8 &&
                   LK_TEXT_UPM_MIN == SEPIA_UPM_MIN &&
                   LK_TEXT_UPM_MAX == SEPIA_UPM_MAX,
               "the core's ABI limits alias Sepia's");

/* ── atlas binding ─────────────────────────────────────────────────────── */

int lk_text_bind_atlas(lk_core *c, const uint8_t *rgb, int w, int h) {
  if (c == 0)
    return 0;
  if (rgb == 0) {
    /* NULL UNBINDS — the same rule as lk_text_bind_metrics. Dropping the old
     * binding is a state change, so it returns 1, not a refusal. */
    c->text_atlas = 0;
    c->text_atlas_w = 0;
    c->text_atlas_h = 0;
    return 1;
  }
  /* Sepia refuses an extent with no pixels, one smaller than the baked em,
   * and an extent that cannot address a named cell. A refusal binds NOTHING:
   * the previous atlas survives (the cover-bind rule). */
  if (sepia_atlas_validate(c->text_metrics, rgb, w, h) == 0)
    return 0;
  c->text_atlas = rgb;
  c->text_atlas_w = w;
  c->text_atlas_h = h;
  return 1;
}

/* ── the two seams Sepia needs ─────────────────────────────────────────── */

/* The one BAM16 authority stays gyrfalcon's committed table; Sepia asks for a
 * sine/cosine pair but owns every rotation formula that consumes it. */
static void lk_sepia_sincos(uint16_t angle, int32_t *sin_q16,
                            int32_t *cos_q16) {
  lk_bam_sincos((int)angle, sin_q16, cos_q16);
}

typedef struct {
  lk_core *c;
  lk_cpaint glyph;
  lk_cpaint shadow;
  lk_cpaint stroke;
} lk_tex_sink;

/* One Sepia coverage row becomes one `coverage_blit` op, closing its own
 * frame at the point a direct blit used to. Which paint it carries is the
 * consumer's decision: pass 0 shadow, pass 2 the style's text ink, pass 1 the
 * glyph. Slot 2 is the EXISTING wire ink selector — no new op, no second paint
 * source — and the band rows are emitted before the glyph rows that cover
 * their inner half. */
static void lk_tex_emit(void *user, int pass, int x, int y, int w,
                        const uint8_t *coverage) {
  lk_tex_sink *s = (lk_tex_sink *)user;
  lk_cpaint paint = pass == SEPIA_PASS_SHADOW ? s->shadow : s->glyph;

  if (pass == SEPIA_PASS_STROKE) {
    (void)lk_coverage_blit_ink(s->c, (int16_t)x, (int16_t)y, (uint16_t)w, 1u,
                               (uint16_t)w, (uint16_t)w, 2u, s->stroke.solid,
                               coverage);
    return;
  }
  (void)lk_coverage_blit(s->c, (int16_t)x, (int16_t)y, (uint16_t)w, 1u,
                         (uint16_t)w, (uint16_t)w, paint.solid, coverage);
}

/* Resolve one run's SYSTEM COLOUR slot against the registry tokens. The slots
 * are LK_TOKEN_TEXT / LK_TOKEN_BASE / LK_TOKEN_SELECTION (leafos_core.h); an
 * unknown index paints nothing rather than wrapping to another colour. The
 * same RGBA feeds the paint and the wire's RGB565 word, so the ink that draws
 * and the ink on the wire cannot be two different colours. */
static int palette_rgba(const lk_core *c, uint8_t color, lk_rgba *out) {
  if (c == 0 || color >= LK_TOKEN_COUNT)
    return 0;
  switch (color) {
  case LK_TOKEN_TEXT:
    out->r = c->reg.tokens.fg_r;
    out->g = c->reg.tokens.fg_g;
    out->b = c->reg.tokens.fg_b;
    out->a = c->reg.tokens.fg_a;
    break;
  case LK_TOKEN_BASE:
    out->r = c->reg.tokens.bg_r;
    out->g = c->reg.tokens.bg_g;
    out->b = c->reg.tokens.bg_b;
    out->a = c->reg.tokens.bg_a;
    break;
  default: /* LK_TOKEN_SELECTION */
    out->r = c->reg.tokens.ac_r;
    out->g = c->reg.tokens.ac_g;
    out->b = c->reg.tokens.ac_b;
    out->a = c->reg.tokens.ac_a;
    break;
  }
  return 1;
}

/* A shadow that cannot paint is not a shadow: the glyph draw still happens,
 * which is why the GLYPH palette slot is refused before layout and the
 * shadow's is not. */
static int shadow_paint(const lk_core *c, const lk_text_shadow_t *sh,
                        lk_cpaint *out) {
  lk_rgba rgba;
  if (sh == 0 || sh->enable == 0u || sh->opacity == 0u)
    return 0;
  if (palette_rgba(c, sh->colour, &rgba) == 0)
    return 0;
  *out = lk_cpaint_solid(rgba);
  /* Opacity scales the PAINT's alpha: a = (a*opacity + 127)/255. */
  out->solid.a =
      (uint8_t)(((int)out->solid.a * (int)sh->opacity + 127) / 255);
  return 1;
}

/* The core's shadow record is wire state; Sepia's is a pure pass parameter.
 * Mapping field by field here keeps the host contract parser able to read the
 * core struct without giving Sepia a second opinion about what the fields
 * mean. Colour is a token slot and travels unchanged, never interpreted. */
static sepia_shadow_t sepia_shadow_of(const lk_text_shadow_t *sh) {
  sepia_shadow_t out = {0u, 0u, 0u, 0u, 0u, 0, 0u, 0};
  if (sh == 0)
    return out;
  out.enable = sh->enable;
  out.colour = sh->colour;
  out.opacity = sh->opacity;
  out.reserved = sh->reserved;
  out.angle_bam16 = sh->angle_bam16;
  out.distance_q8 = sh->distance_q8;
  out.blur_q8 = sh->blur_q8;
  out.grow_q8 = sh->grow_q8;
  return out;
}

/* ── THE WIRE: the draw's INTENT, one op per upright run ──────────────────
 *
 * leafos_sketch.h, "text on the wire", is the contract; this is the façade
 * that feeds it. Everything below reads what layout ALREADY placed: no second
 * placement and no arithmetic of its own beyond mapping a run and its scalar
 * onto the op's six fields.
 *
 * THE ONE DUPLICATION, stated rather than hidden. A run carries an atlas slot
 * and a pen, not the scalar it came from, and the op's payload is UTF-8, so
 * the seam has to recover which bytes of the caller's string each run
 * consumed. It walks the string with the SAME rules src/text.c uses and takes
 * one run per glyph-bearing scalar, in order. Both walks are total functions
 * of (string, table), so the pairing is exact; where it is not, the seam emits
 * NOTHING for the leftover run and counts it. */
static int carries_cp(const sepia_font_t *m, uint32_t cp) {
  uint32_t lo = 0;
  uint32_t hi;
  if (m == 0 || m->glyphs == 0 || m->glyph_count == 0)
    return 0;
  hi = m->glyph_count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2u;
    uint32_t gc = (uint32_t)m->glyphs[mid].codepoint;
    if (gc == cp)
      return 1;
    if (gc < cp)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return 0;
}

/* One UTF-8 scalar, decoded by src/text.c `utf8_next`'s rules byte for byte. */
static int utf8_scalar(const uint8_t *s, int len, int *i, uint32_t *out) {
  uint8_t b0 = s[*i];
  uint32_t cp;
  int need;
  int k;

  if (b0 < 0x80u) {
    *i += 1;
    *out = (uint32_t)b0;
    return 1;
  }
  if ((b0 & 0xE0u) == 0xC0u) {
    need = 1;
    cp = (uint32_t)(b0 & 0x1Fu);
  } else if ((b0 & 0xF0u) == 0xE0u) {
    need = 2;
    cp = (uint32_t)(b0 & 0x0Fu);
  } else if ((b0 & 0xF8u) == 0xF0u) {
    need = 3;
    cp = (uint32_t)(b0 & 0x07u);
  } else {
    *i += 1;
    return 0;
  }
  if (*i + need >= len) {
    *i += 1;
    return 0;
  }
  for (k = 1; k <= need; k++) {
    uint8_t b = s[*i + k];
    if ((b & 0xC0u) != 0x80u) {
      *i += 1;
      return 0;
    }
    cp = (cp << 6) | (uint32_t)(b & 0x3Fu);
  }
  *i += need + 1;
  if ((need == 1 && cp < 0x80u) || (need == 2 && cp < 0x800u) ||
      (need == 3 && cp < 0x10000u))
    return 0;
  if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
    return 0;
  *out = cp;
  return need + 1;
}

static void wire_runs(lk_core *c, const uint8_t *s, int len, int runs,
                      const lk_rgba *ink) {
  uint16_t colour = gfx_rgb565_from_rgba(*ink);
  uint16_t dropped = 0;
  int i = 0;
  int q = 0;

  while (i < len && q < runs) {
    uint32_t cp = 0;
    int at = i;
    int n = utf8_scalar(s, len, &i, &cp);
    const lk_glyph_run_t *r;

    if (n <= 0 || carries_cp(c->text_metrics, cp) == 0)
      continue; /* a scalar with no glyph: layout emitted no run for it */
    r = &c->text_runs[q];
    q += 1;
    if (r->angle_bam16 != 0u) {
      if (lk_sketch_text_angle(c, r->x, r->y, (uint8_t)(r->em_q8 >> 8), colour,
                               (int16_t)r->angle_bam16, s + at, (uint8_t)n) !=
          GFX_OP_OK)
        dropped += 1;
    } else if (lk_sketch_text(c, r->x, r->y, (uint8_t)(r->em_q8 >> 8), colour,
                              s + at, (uint8_t)n) != GFX_OP_OK) {
      dropped += 1;
    }
  }
  if (q < runs)
    dropped += (uint16_t)(runs - q); /* unpaired: never emit another run's bytes */
  if (dropped != 0u)
    (void)lk_sketch_text_lost(c, dropped);
}

/* ── the public entry points ───────────────────────────────────────────── */

int lk_text_draw(lk_core *c, int x, int y, const char *s, int len, int em_px,
                 uint16_t angle_bam16, uint8_t color) {
  return lk_text_draw_shadowed(c, x, y, s, len, em_px, angle_bam16, color, 0,
                               0);
}

int lk_text_draw_styled(lk_core *c, int x, int y, const char *s, int len,
                        int em_px, uint16_t angle_bam16, uint8_t color,
                        const lk_text_style_t *st) {
  return lk_text_draw_shadowed(c, x, y, s, len, em_px, angle_bam16, color, st,
                               0);
}

int lk_text_draw_shadowed(lk_core *c, int x, int y, const char *s, int len,
                          int em_px, uint16_t angle_bam16, uint8_t color,
                          const lk_text_style_t *st,
                          const lk_text_shadow_t *shadow) {
  sepia_ctx_t ctx;
  sepia_shadow_t sh_params = {0, 0, 0, 0, 0u, 0, 0u, 0};
  lk_cpaint paint;
  lk_cpaint sh_paint;
  lk_tex_sink sink;
  lk_pen_style_v6 wire_style;
  lk_rgba ink;
  uint8_t stroke_weight = 0u;
  int has_shadow;
  int runs;
  int drawn = 0;
  int i;

  sink.stroke = lk_cpaint_solid((lk_rgba){0u, 0u, 0u, 0u});
  if (c == 0)
    return 0;
  /* Refuse BEFORE laying out: an unbound draw must not move the run array or
   * the generation, and must write no byte. */
  if (c->text_atlas == 0 || c->text_metrics == 0)
    return 0;
  if (palette_rgba(c, color, &ink) == 0)
    return 0;
  /* The stroke is the v6 style record's THIRD ink, never a fill and never a
   * second colour source. Reading the writer's mirror before any emit means
   * an AS `style()` that has not been flushed yet still reaches this draw.
   * Weight 0 or a clear TEXT_STROKE bit is the exact unstroked path: no new
   * op, no new row, no byte moved. Over the engine's bounded band is a named
   * refusal BEFORE layout — never a clipped imitation of a wider stroke. */
  if (lk_sketch_style_v6(c, &wire_style) == GFX_OP_OK &&
      (wire_style.mask & (uint8_t)LK_STYLE_TEXT_STROKE_ON) != 0u) {
    if (wire_style.text_stroke_weight > SEPIA_STROKE_WEIGHT_MAX)
      return 0;
    if (wire_style.text_stroke_weight != 0u) {
      stroke_weight = wire_style.text_stroke_weight;
      sink.stroke = lk_cpaint_solid((lk_rgba){wire_style.text_r,
                                              wire_style.text_g,
                                              wire_style.text_b,
                                              wire_style.text_a});
    }
  }
  paint = lk_cpaint_solid(ink);
  has_shadow = shadow_paint(c, shadow, &sh_paint);
  sh_params = sepia_shadow_of(shadow);
  if (has_shadow == 0)
    sh_params.enable = 0u;

  runs = lk_text_layout_styled(c, s, len, x, y, em_px, angle_bam16, color, st);
  if (runs <= 0)
    return 0;

  ctx.sincos = lk_sepia_sincos;
  ctx.atlas = c->text_atlas;
  ctx.atlas_w = c->text_atlas_w;
  ctx.atlas_h = c->text_atlas_h;
  ctx.panel_w = LK_COLOR_W;
  ctx.panel_h = LK_COLOR_H;
  ctx.row_bytes = LK_TEXT_ROW_BYTES;
  sink.c = c;
  sink.glyph = paint;
  sink.shadow = sh_paint;

  for (i = 0; i < runs; i++) {
    const lk_glyph_run_t *r = &c->text_runs[i];
    /* Sepia emits the shadow FIRST, then the band, then the glyph: each
     * pass composites over the previous one in call order. The sink selects
     * the paint; Sepia never sees a palette. */
    int result = sepia_draw_run_stroked(
        &ctx, c->text_metrics, r, has_shadow ? &sh_params : 0, stroke_weight,
        c->text_row, lk_tex_emit, &sink);
    if ((result & SEPIA_DREW_GLYPH) != 0)
      drawn += 1;
  }
  /* The INTENT is emitted AFTER the rows, into its own segment: a draw's
   * coverages close one frame each at the point a direct blit used to paint. */
  wire_runs(c, (const uint8_t *)s, len, runs, &ink);
  (void)lk_sketch_flush(c);
  return drawn;
}
