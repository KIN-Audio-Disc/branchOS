/* text_raster.c — the MSDF sampler: glyph runs in, coverage out (renders nothing
 * else).
 *
 * Contract: docs/GLYPH_RUN.md §1.1 and §3. Layout (src/text.c) owns POSITIONS
 * and emits glyph runs; this unit owns PIXELS: it takes each run, finds the
 * glyph's cell in the bound atlas, inverse-maps the destination box into cell
 * space, bilinearly samples the three distance channels, and hands one row of
 * 8-bit coverage at a time through op `coverage_blit` (0xC8), whose payload
 * carries the exact 8-bit ink. Text therefore rides the ONE work writer
 * (`c_plot`): clip stack, round aperture, alpha composite, dirty-line bits and
 * `touched_pixels` all behave exactly as for a `c_rect` of the same area, and
 * text can be drawn BETWEEN other elements at a call site.
 *
 * ── Integer only, and why every formula looks like that ──────────────────
 *
 * The wasm build is `-nostdlib` with zero libm imports and the core is
 * deterministic by contract (AGENTS.md §2), so there is no float, no `exp`, no
 * `sqrt`, no `long` (32-bit on ILP32) anywhere below. Everything is Q16.16 or
 * Q8 with `int64_t` intermediates, and every division truncates toward zero —
 * the same single rounding rule src/text.c documents, because the two units
 * must agree about where a glyph's pixels are.
 *
 *   1. SCALE.  scale_q16 = (em_px << 16) / bake_px
 *      `bake_px` is the atlas' em size (32 for the reference bake). At
 *      em == bake the scale is exactly 65536, i.e. 1:1, and the sampler reads
 *      one texel per pixel with no interpolation weight at all.
 *
 *   2. WHERE.  The run carries the PEN origin on the baseline, as a whole
 *      pixel PLUS a Q8 fraction: pen_q16 = (x << 16) | (frac_x << 8), exactly
 *      (the Q8 fraction is the top half of the 16-bit remainder, and layout
 *      rounds it down, so the reconstructed pen is never more than 1/256 px
 *      away from the exact one). Every offset below is measured from THAT pen
 *      — one coherent translation on both axes, applied to the destination box
 *      and to the per-pixel inverse map alike, so the fraction reaches the
 *      sampler instead of being rounded away at the run boundary. A run with
 *      frac_x == frac_y == 0 gives the pen the pre-fraction sampler used, bit
 *      for bit: that is why the committed goldens did not move.
 *      The ink box is (bear_x_fu, bear_y_fu) for its top-left corner, w_px/h_px
 *      cells at `scale` for its size:
 *        ink_x_q16 = trunc(bear_x_fu * em_px * 65536 / upm)
 *        ink_y_q16 = trunc(bear_y_fu * em_px * 65536 / upm)
 *        ink_w_q16 = w_px * scale_q16
 *        ink_h_q16 = h_px * scale_q16
 *      bear_y_fu is measured DOWN from the baseline, so an ascender's top is
 *      negative and the box lies above the pen. y-down throughout: no flip
 *      anywhere in this file.
 *
 *   3. ROTATE. `lk_bam_sincos` — gyrfalcon's committed BAM16 table — is the
 *      single authority (0 = +x, 16384 = +y, y-down), the same one polar, the
 *      CD face and c_ring walk. Forward: (X cos - Y sin, X sin + Y cos) >> 16.
 *      Angle 0 is short-circuited to cos = 65536, sin = 0: the table's cos(0)
 *      is 65534/65536, and a rotation of nothing must move nothing.
 *
 *   4. BOX. The four ink corners are rotated about the pen origin, the AABB is
 *      taken, floored/ceiled to whole pixels, translated to panel coordinates,
 *      grown by one pixel (a rotated box can contain a pixel whose centre is
 *      outside the AABB of its corners) and clipped to the panel. All of that
 *      arithmetic is `int64_t`: a prior audit found real signed-overflow UB in
 *      a derived-coordinate path in this codebase, and the per-pixel inverse
 *      map multiplies a 2^17-ish coordinate by a 2^16 cosine.
 *
 *   5. SAMPLE. Per destination pixel: inverse-rotate its CENTRE (px + 0.5)
 *      about the pen INCLUDING the Q8 fraction, subtract the ink origin,
 *      reject outside [0, ink_w) x [0, ink_h), map to cell pixels with
 *      tx_q16 = u_q16 * 65536 / scale_q16, then bilinear:
 *      weights (256 - f, f) per axis sum to exactly 256, applied as two 1-D
 *      lerps per channel (top/bottom then vertical), then
 *
 *        m   = median3(r, g, b)        <- corners stay sharp
 *        d   = m - 128 + (bias_q8 >> 8)   <- optical weight (below)
 *        cov = 128 + (d * screen_px_range_q8) / 256, clamped to [0, 255]
 *
 *      where screen_px_range_q8 = pxrange_q8 * em_px / bake_px (Q8 pixels,
 *      4 px -> 1024 at em == bake). The median is what makes a corner sharp:
 *      averaging the three channels instead smooths exactly the corner the
 *      MSDF encoding put there, so it is a DIFFERENT algorithm, not a
 *      simplification, and the golden would move.
 *
 *      OPTICAL WEIGHT (bias_q8). MSDF preserves SHAPE at any scale but not
 *      WEIGHT: below the bake size an edge lands mid-ramp and the same text
 *      reads thinner at em 24 than at em 32 (measured: GLYPH_RUN §9). The bias
 *      is a size-dependent push of the distance toward "inside", from
 *      leafos_core.h:
 *
 *        bias_q8 = (bake_px > em_px)
 *                    ? ((bake_px - em_px) * LK_TEXT_OPTICAL_K_Q8) / bake_px
 *                    : 0;
 *        bias_q8 = min(bias_q8, LK_TEXT_OPTICAL_MAX_Q8);
 *
 *      It is exactly 0 at em >= bake, monotone non-increasing in em, and
 *      bounded — it never dilates a glyph (no geometry moves), it only lifts
 *      coverage along the ramp. A run whose flags carry LK_TEXT_RUN_NO_OPTICAL
 *      is sampled with bias_q8 = 0: the exactness gates pin the field itself.
 *
 *      TRADE-OFF, stated rather than hidden: `d * range` is a LINEAR ramp
 *      across the distance field. The analytic form msdfgen's reference
 *      shader uses is `saturate(0.5 - sd * range * dFdx)`-equivalent, i.e. a
 *      screen-derivative-scaled ramp; the "true" analytic coverage is a
 *      sigmoid and needs `exp`/`sqrt`, which this build excludes. A linear
 *      ramp is off by a fraction of a level in the mid-tones of an edge and
 *      exact at 0 and 255, so a glyph's body and background are right and its
 *      antialiasing is honest-but-cheap. That is the trade, and it is pinned
 *      by text-raster-alpha-ramp.
 *
 *   6. EMIT. One row of coverage at a time (LK_TEXT_ROW_BYTES in lk_core, not
 *      on the wasm stack) into a `coverage_blit` op that closes its own frame,
 *      so each row lands where a direct blit used to. Pixels the sampler
 *      rejects stay 0, and `cov == 0` is c_blit_a8's source-skip: an uninked
 *      pixel is never even visited, so an empty cell costs no plot and marks
 *      nothing dirty.
 *
 *   7. SHADOW (v0.10.0, the drop-shadow contract in leafos_core.h). A shadow
 *      is a SECOND PASS of this same sampler, drawn before the glyph pass: the
 *      same inverse map and the same median3, with (a) the pen shifted by
 *      `distance_q8` along the shadow's own BAM16 angle in PANEL space, (b) the
 *      distance threshold shifted by `grow` (one int64 multiply and divide per
 *      RUN), (c) the ramp divided by (1 + blur) so the edge widens instead of
 *      staying 1 px, and (d) a paint built from the shadow's system colour with
 *      its alpha scaled by `opacity`. Zero in every field is the exact
 *      identity — blur 0 divides by 256, grow 0 adds 0, offset 0 adds 0 — so
 *      shadow-off is byte-identical to the pre-shadow sampler by construction,
 *      and the committed text/polar goldens did not move. It is ONE tap: a
 *      shadow pixel needs only its own distance sample, so the pass adds 0 B of
 *      state. Arbitrary RGB, blend modes, inner shadows, knockout and
 *      slice-shaped shadows are NOT this contract (see the v2 note in the
 *      header); a blurred bitmap copy is exactly what this avoids.
 *
 * COLOUR: the run's `color` is a SYSTEM COLOUR slot (GLYPH_RUN §2.4),
 * resolved against the registry's token row — LK_TOKEN_TEXT (0, fg),
 * LK_TOKEN_BASE (1, bg), LK_TOKEN_SELECTION (2, ac) — and turned into a paint
 * with gyrfalcon's `lk_cpaint_solid`. The three names are the Look page's
 * three roles (owner directive 2026-10-31: text / selection / base are the
 * system colours, leafos_core.h LK_TOKEN_*), so a caller says WHICH system
 * colour it means instead of a bare number. A slot the core does not know
 * paints nothing (a palette index is an index: it must not wrap to a different
 * colour). There is NO colour outside the token row: the radial selection used
 * to be a fixed orange and is now the selection token, so nothing in the frame
 * is unreachable from the theme any more.
 */
#include "leafos_core.h"

/* The wire this unit also writes: one op per run — `text` (0x06) upright,
 * `text_angle` (0xC2) rotated — plus the face it draws with (leafos_sketch.h,
 * "text on the wire"). The sampler below owns the PIXELS; that seam owns the
 * INTENT, and it appends to the sketch segment that is already open — no
 * segment, buffer or arena region of its own. */
#include "leafos_sketch.h"

/* The ABI this unit transmits is a fact: a glyph run is 14 B and the glyph
 * record it resolves is 16 B (src/text.c asserts its own copy of the run and
 * the fields it reads). */
_Static_assert(sizeof(lk_glyph_run_t) == 14, "a glyph run is 14 bytes");
_Static_assert(offsetof(lk_glyph_run_t, frac_x) == 12, "run: frac_x");
_Static_assert(offsetof(lk_glyph_run_t, frac_y) == 13, "run: frac_y");
_Static_assert(sizeof(sepia_glyph_t) == 16, "a glyph record is 16 bytes");

/* The shadow record is a PUBLISHED ABI (it crosses the wasm boundary as seven
 * scalars, never as a struct, but a host that does write one must land on the
 * same layout). 12 B, alignment 2, no padding: every byte is a field, so an
 * all-zero record has no indeterminate byte in it — which is what makes
 * "all zero == shadow off" exact. */
_Static_assert(sizeof(lk_text_shadow_t) == 12, "a text shadow is 12 bytes");
_Static_assert(offsetof(lk_text_shadow_t, enable) == 0, "shadow: enable");
_Static_assert(offsetof(lk_text_shadow_t, colour) == 1, "shadow: colour");
_Static_assert(offsetof(lk_text_shadow_t, opacity) == 2, "shadow: opacity");
_Static_assert(offsetof(lk_text_shadow_t, reserved) == 3, "shadow: reserved");
_Static_assert(offsetof(lk_text_shadow_t, angle_bam16) == 4, "shadow: angle");
_Static_assert(offsetof(lk_text_shadow_t, distance_q8) == 6, "shadow: distance");
_Static_assert(offsetof(lk_text_shadow_t, blur_q8) == 8, "shadow: blur");
_Static_assert(offsetof(lk_text_shadow_t, grow_q8) == 10, "shadow: grow");

/* Gate the run's optical flag against the style bit it mirrors, so the two
 * halves of "disable optical weight" can never drift into two different bits. */
_Static_assert(LK_TEXT_RUN_NO_OPTICAL == LK_TEXT_STYLE_NO_OPTICAL,
               "run flag bit1 mirrors style flag bit1");

#define LK_TX_ONE_Q16 ((int64_t)65536)

/* The run array carries an atlas slot, not a codepoint, so the record is found
 * by scanning the metrics table for that slot. 99 records is one pass per run
 * per frame — small next to a glyph's pixel work — and it needs no second
 * ordering to trust (the atlas descriptor's order is the compiler's, not
 * layout's). A miss means "this table has no such glyph": no coverage. */
static const sepia_glyph_t *by_atlas_slot(const sepia_font_t *m,
                                          uint16_t atlas_index) {
  uint32_t i;
  if (m == 0 || m->glyphs == 0)
    return 0;
  for (i = 0; i < m->glyph_count; i++)
    if (m->glyphs[i].atlas_index == atlas_index)
      return &m->glyphs[i];
  return 0;
}

/* floor for a signed 64-bit value divided by 65536 (C division truncates
 * toward zero, which would push a negative AABB edge the wrong way). */
static int64_t floor_q16(int64_t v) {
  int64_t q = v / LK_TX_ONE_Q16;
  if (v < 0 && q * LK_TX_ONE_Q16 != v)
    q -= 1;
  return q;
}

/* ceil, the same way round. */
static int64_t ceil_q16(int64_t v) {
  int64_t q = v / LK_TX_ONE_Q16;
  if (v > 0 && q * LK_TX_ONE_Q16 != v)
    q += 1;
  return q;
}

/* One channel of the 4-texel bilinear sample: two 1-D lerps whose weights
 * (256 - f, f) sum to exactly 256 on each axis. Rounding is +128 >> 8 — an
 * integer rounding, so it is identical on every host and in wasm. */
static int bilinear_u8(int v00, int v10, int v01, int v11, int fx8, int fy8) {
  int top = (v00 * (256 - fx8) + v10 * fx8 + 128) >> 8;
  int bot = (v01 * (256 - fx8) + v11 * fx8 + 128) >> 8;
  return (top * (256 - fy8) + bot * fy8 + 128) >> 8;
}

/* median of three: the MSDF corner rule (see the header comment). */
static int median3(int a, int b, int c) {
  if (a > b) {
    int t = a;
    a = b;
    b = t;
  }
  if (b > c) {
    b = c;
  }
  return a > b ? a : b;
}

/* ── atlas binding ─────────────────────────────────────────────────────── */

int lk_text_bind_atlas(lk_core *c, const uint8_t *rgb, int w, int h) {
  const sepia_font_t *m;
  uint32_t i;
  if (c == 0)
    return 0;
  if (rgb == 0) {
    /* NULL UNBINDS — the same rule as lk_text_bind_metrics, and deliberate:
     * a renderer must be able to give its atlas back without a second verb.
     * The previous binding is dropped, which is a state change, so it is
     * reported as one (1), not as a refusal (0). */
    c->text_atlas = 0;
    c->text_atlas_w = 0;
    c->text_atlas_h = 0;
    return 1;
  }
  if (w <= 0 || h <= 0)
    return 0; /* an extent with no pixels holds no glyph */
  m = c->text_metrics;
  if (m != 0) {
    /* The extent must be able to hold every cell the BOUND table names, and
     * the bake size says what "one em of atlas" is: an extent smaller than the
     * baked em cannot contain any glyph box, so it disagrees with bake_px on
     * its face. Both are refusals, never clamps, and a refusal binds NOTHING
     * (the previous atlas survives — the cover-bind rule). */
    int64_t need_x = 0;
    int64_t need_y = 0;
    if (m->bake_px == 0)
      return 0; /* a table with no bake size cannot be sampled at all */
    if (w < (int)m->bake_px || h < (int)m->bake_px)
      return 0; /* smaller than one baked em: it is not this font's atlas */
    if (m->glyphs != 0) {
      for (i = 0; i < m->glyph_count; i++) {
        int64_t ex = (int64_t)m->glyphs[i].atlas_x + (int64_t)m->glyphs[i].w_px;
        int64_t ey = (int64_t)m->glyphs[i].atlas_y + (int64_t)m->glyphs[i].h_px;
        if (ex > need_x)
          need_x = ex;
        if (ey > need_y)
          need_y = ey;
      }
    }
    if (need_x > (int64_t)w || need_y > (int64_t)h)
      return 0; /* a cell runs off the extent: wrong atlas, not a clip */
  }
  c->text_atlas = rgb;
  c->text_atlas_w = w;
  c->text_atlas_h = h;
  return 1;
}

/* ── the sampler ───────────────────────────────────────────────────────── */

/* One PASS over the field: the glyph pass (pass == 0) is the sampler's own
 * behaviour, and a shadow pass is the same sampling with a moved pen, a
 * shifted threshold, a wider ramp and a different paint. Keeping the two in
 * ONE function is the whole point of the contract (see the header comment):
 * a shadow is a second sample of the same field, not a second renderer.
 *
 * Every field is zero for the glyph pass, and every use below is written so
 * that zero is EXACT: an offset of 0 adds nothing, a bias of 0 adds nothing,
 * and a blur of 0 divides by 256 — which is exact in integers — so
 * `spr_eff_q8 == spr_q8` bit for bit. That is why shadow-off and the
 * committed text goldens cannot move. */
typedef struct {
  int64_t dx_q16; /* pen offset, panel space, Q16.16 */
  int64_t dy_q16;
  int bias_add;   /* distance units added to the threshold (grow) */
  int64_t spr_q8; /* effective distance->coverage ramp, Q8 */
  int slack_px;   /* destination-box expansion: grow + blur + |offset| */
} lk_tex_pass;

/* |v| Q8 pixels -> whole pixels, rounded UP: the slack a `grow_q8`/`blur_q8`
 * needs is the band it can reach, and a band is never less than a pixel. */
static int ceil_px_q8(int v) {
  int a = v < 0 ? -v : v;
  return (a + 255) >> 8;
}

/* Q16.16 -> whole pixels, rounded UP (the offset's reach for the box slack). */
static int ceil_px_q16(int64_t v) {
  int64_t a = v < 0 ? -v : v;
  return (int)((a + 65535) / 65536);
}

/* Resolve one run's SYSTEM COLOUR slot against the registry tokens. Returns 0
 * when the slot is not a colour this core has. The slots are
 * LK_TOKEN_TEXT / LK_TOKEN_BASE / LK_TOKEN_SELECTION and the row's width is
 * LK_TOKEN_COUNT (leafos_core.h): one palette, three names, no bare numbers.
 * The RGBA is the ONE resolution — the paint below and the wire's RGB565 word
 * (the text seam, wire_runs) both read it, so the ink that draws and the ink
 * on the wire cannot be two different colours. */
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

static int palette_paint(const lk_core *c, uint8_t color, lk_cpaint *out) {
  lk_rgba rgba;
  if (palette_rgba(c, color, &rgba) == 0)
    return 0;
  *out = lk_cpaint_solid(rgba);
  return 1;
}

/* Rasterise ONE run. `pass` NULL is the glyph pass; a non-NULL pass is the
 * shadow pass (see lk_tex_pass), which samples the SAME field with a moved
 * pen, a shifted threshold, a wider ramp and its own paint. Returns 0 when
 * the run covered nothing, 1 when it drew. */
static int draw_run(lk_core *c, const lk_glyph_run_t *r, lk_cpaint paint,
                    const lk_tex_pass *pass) {
  const sepia_font_t *m = c->text_metrics;
  const sepia_glyph_t *g;
  int32_t sin_q16 = 0;
  int32_t cos_q16 = 0;
  int em_px;
  int w_px;
  int h_px;
  int64_t scale_q16;
  int64_t spr_q8;
  int64_t spr_eff_q8;
  int bias_px = 0;
  int bias_add = 0;
  int slack_px = 0;
  int64_t pen_x_q16;
  int64_t pen_y_q16;
  int64_t ink_x;
  int64_t ink_y;
  int64_t ink_w;
  int64_t ink_h;
  int64_t bx0, bx1, by0, by1;
  int row_count = 0;

  if (m == 0 || c->text_atlas == 0)
    return 0;
  if (m->upm < LK_TEXT_UPM_MIN || m->upm > LK_TEXT_UPM_MAX || m->bake_px == 0)
    return 0;
  g = by_atlas_slot(m, r->atlas_index);
  if (g == 0)
    return 0; /* this table has no such glyph: nothing to sample */
  if ((g->flags & 1u) == 0u)
    return 0; /* the record says: no ink at all (a space, a blank) */
  w_px = (int)g->w_px;
  h_px = (int)g->h_px;
  if (w_px <= 0 || h_px <= 0)
    return 0;
  if ((int64_t)g->atlas_x + w_px > (int64_t)c->text_atlas_w ||
      (int64_t)g->atlas_y + h_px > (int64_t)c->text_atlas_h)
    return 0; /* a cell the bound extent cannot address: draw nothing */

  /* em_q8 is the authority for size (GLYPH_RUN §2.3): a run can only carry an
   * 8-bit em, so em_px is recovered from it exactly. */
  em_px = (int)(r->em_q8 >> 8);
  if (em_px < 1)
    return 0;

  /* 1. scale. bake_px != 0 (checked above), so this cannot divide by zero. */
  scale_q16 = ((int64_t)em_px << 16) / (int64_t)m->bake_px;
  if (scale_q16 <= 0)
    return 0; /* a scale below one Q16 quantum draws nothing, not a line */
  /* screen_px_range in Q8 pixels: pxrange_q8 * em / bake. */
  spr_q8 = ((int64_t)m->pxrange_q8 * (int64_t)em_px) / (int64_t)m->bake_px;
  /* The shadow pass carries its own ramp and threshold; the glyph pass leaves
   * both exactly as computed above (spr_eff == spr, no bias added). */
  spr_eff_q8 = spr_q8;
  if (pass != 0) {
    spr_eff_q8 = pass->spr_q8;
    bias_add = pass->bias_add;
    slack_px = pass->slack_px;
  }

  /* OPTICAL WEIGHT: a size-dependent push toward "inside" (the header comment
   * derives the form; leafos_core.h owns the two constants). Exactly 0 at
   * em >= bake, so text at or above the bake size is sampled from the field
   * verbatim — which is what the committed goldens are. `>> 8` is the Q8
   * bias's whole-pixel part: the ramp below is in whole distance units. */
  if ((r->flags & LK_TEXT_RUN_NO_OPTICAL) == 0u &&
      (int64_t)m->bake_px > (int64_t)em_px) {
    int64_t bias_q8 = (((int64_t)m->bake_px - (int64_t)em_px) *
                       (int64_t)LK_TEXT_OPTICAL_K_Q8) /
                      (int64_t)m->bake_px;
    if (bias_q8 > (int64_t)LK_TEXT_OPTICAL_MAX_Q8)
      bias_q8 = (int64_t)LK_TEXT_OPTICAL_MAX_Q8;
    bias_px = (int)(bias_q8 >> 8);
  }

  /* THE PEN, whole pixel plus Q8 fraction (see the header, item 2). This is
   * the ONE place the fraction is turned back into a position: every offset
   * below is measured from it, so a run and its fraction cannot disagree. */
  pen_x_q16 = ((int64_t)r->x << 16) + ((int64_t)r->frac_x << 8);
  pen_y_q16 = ((int64_t)r->y << 16) + ((int64_t)r->frac_y << 8);
  /* The shadow's pen is the glyph's pen plus a PANEL-SPACE offset. Adding it
   * here — before the box, before the inverse map — is what makes the shadow
   * the same glyph in a different place rather than a different drawing. */
  if (pass != 0) {
    pen_x_q16 += pass->dx_q16;
    pen_y_q16 += pass->dy_q16;
  }

  /* 2. the ink box, glyph-local, y-down from the pen on the baseline. */
  ink_x = ((int64_t)g->bear_x_fu * (int64_t)em_px * LK_TX_ONE_Q16) /
          (int64_t)m->upm;
  ink_y = ((int64_t)g->bear_y_fu * (int64_t)em_px * LK_TX_ONE_Q16) /
          (int64_t)m->upm;
  ink_w = (int64_t)w_px * scale_q16;
  ink_h = (int64_t)h_px * scale_q16;

  /* 3. rotation: the core's one BAM16 authority, angle 0 exact. */
  if (r->angle_bam16 != 0u) {
    lk_bam_sincos((int)r->angle_bam16, &sin_q16, &cos_q16);
  } else {
    sin_q16 = 0;
    cos_q16 = (int32_t)LK_TX_ONE_Q16;
  }

  /* 4. destination box: rotate the four corners, take the AABB, in 64 bits. */
  {
    int64_t cxs[4];
    int64_t cys[4];
    int64_t minx, maxx, miny, maxy;
    int k;
    cxs[0] = ink_x;
    cys[0] = ink_y;
    cxs[1] = ink_x + ink_w;
    cys[1] = ink_y;
    cxs[2] = ink_x;
    cys[2] = ink_y + ink_h;
    cxs[3] = ink_x + ink_w;
    cys[3] = ink_y + ink_h;
    minx = maxx = 0;
    miny = maxy = 0;
    for (k = 0; k < 4; k++) {
      int64_t rx = (cxs[k] * (int64_t)cos_q16 - cys[k] * (int64_t)sin_q16) /
                   LK_TX_ONE_Q16;
      int64_t ry = (cxs[k] * (int64_t)sin_q16 + cys[k] * (int64_t)cos_q16) /
                   LK_TX_ONE_Q16;
      if (k == 0 || rx < minx)
        minx = rx;
      if (k == 0 || rx > maxx)
        maxx = rx;
      if (k == 0 || ry < miny)
        miny = ry;
      if (k == 0 || ry > maxy)
        maxy = ry;
    }
    bx0 = floor_q16(pen_x_q16 + minx);
    bx1 = ceil_q16(pen_x_q16 + maxx);
    by0 = floor_q16(pen_y_q16 + miny);
    by1 = ceil_q16(pen_y_q16 + maxy);
  }
  /* One pixel of slack on every side: a rotated box can contain a pixel whose
   * centre is inside the box but outside the corners' AABB. The per-pixel test
   * below rejects the rest, and the clip stack rejects the panel's outside. A
   * SHADOW pass adds its own slack first — the offset it moved by, the pixels
   * `grow` spreads into and the band `blur` widens — because the halo lives
   * OUTSIDE the glyph's box and a box that did not grow would cut it off. */
  bx0 -= 1 + (int64_t)slack_px;
  by0 -= 1 + (int64_t)slack_px;
  bx1 += 1 + (int64_t)slack_px;
  by1 += 1 + (int64_t)slack_px;
  if (bx0 < 0)
    bx0 = 0;
  if (by0 < 0)
    by0 = 0;
  if (bx1 > (int64_t)LK_COLOR_W)
    bx1 = (int64_t)LK_COLOR_W;
  if (by1 > (int64_t)LK_COLOR_H)
    by1 = (int64_t)LK_COLOR_H;
  if (bx0 >= bx1 || by0 >= by1)
    return 0; /* entirely off-panel: not a draw, and not a clip */
  /* The clip above is what makes the row buffer large enough: a box wider than
   * the panel (a 255 px glyph at the edge) is clipped to 240 columns. This
   * check is the belt to that brace — if the clip were ever removed, a wider
   * row would run off the end of `c->text_row` (a member of lk_core, so the
   * write would land in the core's own state), and refusing is the only
   * honest answer. text-atlas-bind draws exactly that case. */
  if (bx1 - bx0 > (int64_t)LK_TEXT_ROW_BYTES)
    return 0;

  /* 5+6. per row: fill the coverage row, hand it to coverage_blit. */
  for (int64_t py = by0; py < by1; py++) {
    int n = 0;
    int64_t dy_q16 = (py * LK_TX_ONE_Q16 + 32768) - pen_y_q16;
    for (int64_t px = bx0; px < bx1; px++) {
      uint8_t cov = 0;
      int64_t dx_q16 = (px * LK_TX_ONE_Q16 + 32768) - pen_x_q16;
      /* inverse rotation (the transpose), 64-bit: |dx| <= ~2^24 after the
       * pixel-centre form and |cos| <= 2^16, so the product stays inside
       * int64 with room to spare. */
      int64_t gx_q16 =
          (dx_q16 * (int64_t)cos_q16 + dy_q16 * (int64_t)sin_q16) / LK_TX_ONE_Q16;
      int64_t gy_q16 =
          (-dx_q16 * (int64_t)sin_q16 + dy_q16 * (int64_t)cos_q16) / LK_TX_ONE_Q16;
      int64_t u_q16 = gx_q16 - ink_x;
      int64_t v_q16 = gy_q16 - ink_y;
      if (u_q16 >= 0 && v_q16 >= 0 && u_q16 < ink_w && v_q16 < ink_h) {
        int64_t tx_q16 = u_q16 * LK_TX_ONE_Q16 / scale_q16;
        int64_t ty_q16 = v_q16 * LK_TX_ONE_Q16 / scale_q16;
        /* Q16.16 texel coords -> the integer texel (>>16) and the Q8
         * fraction (bits 8..15). Using >>8 for the index would be reading
         * the Q8 fraction AS the index — every pixel would land on texel
         * 128-ish and the sampler would clamp to the cell's edge. */
        int tx = (int)(tx_q16 >> 16);
        int ty = (int)(ty_q16 >> 16);
        int fx8 = (int)((tx_q16 >> 8) & 255);
        int fy8 = (int)((ty_q16 >> 8) & 255);
        int tx1;
        int ty1;
        const uint8_t *row_a;
        const uint8_t *row_b;
        int m0, m1, m2, median, d, cv;
        if (tx > w_px - 1)
          tx = w_px - 1;
        if (ty > h_px - 1)
          ty = h_px - 1;
        tx1 = tx + 1 < w_px ? tx + 1 : tx;
        ty1 = ty + 1 < h_px ? ty + 1 : ty;
        row_a = c->text_atlas +
                (((size_t)g->atlas_y + (size_t)ty) * (size_t)c->text_atlas_w *
                     3u +
                 ((size_t)g->atlas_x + (size_t)tx) * 3u);
        row_b = c->text_atlas +
                (((size_t)g->atlas_y + (size_t)ty1) * (size_t)c->text_atlas_w *
                     3u +
                 ((size_t)g->atlas_x + (size_t)tx) * 3u);
        /* three channels, each bilinear over the same four texels; a stride-3
         * sub-pixel read is the neighbouring texels' bytes. */
        {
          const uint8_t *ta = row_a;
          const uint8_t *tb = row_b;
          const uint8_t *ta1 = row_a + (size_t)(tx1 - tx) * 3u;
          const uint8_t *tb1 = row_b + (size_t)(tx1 - tx) * 3u;
          int ch;
          int med[3];
          for (ch = 0; ch < 3; ch++)
            med[ch] = bilinear_u8(ta[ch], ta1[ch], tb[ch], tb1[ch], fx8, fy8);
          m0 = med[0];
          m1 = med[1];
          m2 = med[2];
        }
        median = median3(m0, m1, m2);
        d = median - 128 + bias_px + bias_add;
        cv = (int)(128 + ((int64_t)d * spr_eff_q8) / 256);
        if (cv < 0)
          cv = 0;
        else if (cv > 255)
          cv = 255;
        cov = (uint8_t)cv;
      }
      c->text_row[n] = cov;
      n += 1;
    }
    if (n > 0) {
      (void)lk_coverage_blit(c, (int16_t)bx0, (int16_t)py, (uint16_t)n, 1u,
                             (uint16_t)n, (uint16_t)n, paint.solid, c->text_row);
      row_count += 1;
    }
  }
  return row_count > 0 ? 1 : 0;
}

/* ── THE WIRE: the draw's INTENT, one op per upright run ──────────────────
 *
 * leafos_sketch.h, "text on the wire", is the contract; this is the façade
 * that feeds it. Everything below reads what the layout ALREADY placed: no
 * second placement and no arithmetic of its own beyond mapping a run and its
 * scalar onto the op's six fields.
 *
 * THE ONE DUPLICATION, stated rather than hidden. A run carries an atlas slot
 * and a pen, not the scalar it came from (leafos_core.h lk_glyph_run_t), and
 * the op's payload is UTF-8, so the seam has to recover which bytes of the
 * caller's string each run consumed. It does that by walking the string with
 * the SAME rules src/text.c uses — `utf8_next`'s validity rules and the same
 * sorted-by-code-point glyph table — and taking one run per glyph-bearing
 * scalar, in order. Both walks are total functions of (string, table), so the
 * pairing is exact by construction; and where it is not, the seam emits NOTHING
 * for the leftover run and counts it, because an op carrying somebody else's
 * bytes is worse than a counted gap. */

/* Does the bound table carry this code point? The table is sorted by code point
 * (lk_text_metrics.h), which src/text.c's find_glyph also relies on. */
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

/* One UTF-8 scalar, decoded by src/text.c `utf8_next`'s rules byte for byte:
 * the same advance on a bad lead byte, on a truncated sequence and on a bad
 * continuation, and the same overlong/surrogate/out-of-range refusals. Returns
 * the sequence's length in bytes (> 0) and the scalar through `out`, or 0 for a
 * sequence that unit rejects — the caller then treats it as "the layout emitted
 * no run here". */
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

/* Put the laid-out runs on the wire: one op per run, into the segment that is
 * already open. WHICH OP IS THE RUN'S OWN ANGLE AND NOTHING ELSE — `text`
 * (0x06) at angle 0, `text_angle` (0xC2) for every other angle — so rotation
 * is not a loss and there is no rotation counter. A run the sketch arena
 * cannot hold is not emitted (the segment is one CRC'd frame and cannot be
 * flushed mid-picture); that is the one loss, and it is counted. NOTHING here
 * can move a pixel: this writes bytes, and the executor refuses those bytes by
 * name (0x06 for its size, 0xC2 for the missing rotated-text verb). */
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
      continue; /* a scalar with no glyph: the layout emitted no run for it */
    r = &c->text_runs[q];
    q += 1;
    /* The run's own em is the size's authority (GLYPH_RUN §2.3): em_q8 >> 8 is
     * the whole-pixel em the sampler used. The SAME size goes into whichever
     * op the run's angle selects — the two ops carry it in the same field, and
     * neither draws in this build. */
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

int lk_text_draw(lk_core *c, int x, int y, const char *s, int len, int em_px,
                 uint16_t angle_bam16, uint8_t color) {
  return lk_text_draw_shadowed(c, x, y, s, len, em_px, angle_bam16, color, 0,
                               0);
}

/* Resolve the shadow record into ONE pass. Returns 0 when the shadow draws
 * nothing: disabled, fully transparent, or a palette slot this core cannot
 * paint (a palette index is an index — it must not wrap to a different
 * colour, the same rule the glyph colour follows).
 *
 * The three conversions live here, per RUN (never per pixel):
 *
 *   offset  distance_q8 along angle_bam16, rotated by the same
 *           `lk_bam_sincos` authority the run's own rotation uses, angle 0
 *           short-circuited to the exact identity (cos 65536, sin 0) so a
 *           shadow straight along +x moves by EXACTLY its whole pixels.
 *   grow    a distance-THRESHOLD shift. One screen pixel of growth is a
 *           coverage shift of 128 by construction (the ramp spans 0..255 over
 *           one pixel), and the ramp turns distance into coverage as
 *           d * spr / 256, so the distance units that buy that shift are
 *           128 * 256 / spr: grow_units = grow_q8 * 128 / spr_q8. A zero
 *           pxrange (spr_q8 == 0) has no ramp to shift, so grow is 0 there.
 *   blur    a ramp WIDTH. The transition band is 1 px wide at blur 0 and
 *           (1 + blur) px wide after, so the ramp is DIVIDED by
 *           (1 + blur_q8/256): spr_eff = (spr << 8) / (256 + blur_q8). At
 *           blur_q8 == 0 that division is exact and spr_eff == spr.
 *
 * The box slack is grow + blur + the offset's reach in whole pixels: a halo
 * lives outside the glyph's box, so the box has to reach it before the clip
 * and the distance test decide. */
static int shadow_pass(const lk_core *c, const lk_text_shadow_t *sh,
                       lk_cpaint *paint, lk_tex_pass *pass) {
  int32_t sin_q16 = 0;
  int32_t cos_q16 = (int32_t)LK_TX_ONE_Q16;
  int64_t dist_q16;
  if (sh == 0 || sh->enable == 0u || sh->opacity == 0u)
    return 0;
  if (palette_paint(c, sh->colour, paint) == 0)
    return 0;
  /* Opacity scales the PAINT's alpha (a = (a*opacity + 127)/255), the engine's
   * own rounding, so a token that already carries alpha is modulated rather
   * than replaced. */
  paint->solid.a = (uint8_t)(((int)paint->solid.a * (int)sh->opacity + 127) /
                             255);
  if (sh->angle_bam16 != 0u)
    lk_bam_sincos((int)sh->angle_bam16, &sin_q16, &cos_q16);
  dist_q16 = (int64_t)sh->distance_q8 << 8;
  pass->dx_q16 = (dist_q16 * (int64_t)cos_q16) / LK_TX_ONE_Q16;
  pass->dy_q16 = (dist_q16 * (int64_t)sin_q16) / LK_TX_ONE_Q16;
  pass->bias_add = 0;
  pass->spr_q8 = 0; /* filled per run: the ramp depends on em and the bake */
  {
    int reach = ceil_px_q16(pass->dx_q16);
    int reach_y = ceil_px_q16(pass->dy_q16);
    if (reach_y > reach)
      reach = reach_y;
    pass->slack_px = ceil_px_q8((int)sh->grow_q8) +
                     ceil_px_q8((int)sh->blur_q8) + reach;
  }
  return 1;
}

/* The shadow pass's per-run ramp and threshold, from the run's own spr_q8
 * (which carries em/bake and the atlas' pxrange). Returns the pass with
 * `spr_q8`/`bias_add` filled; a NULL `sh` is never passed here. */
static void shadow_tune(const lk_text_shadow_t *sh, int64_t spr_q8,
                        lk_tex_pass *pass) {
  pass->spr_q8 = (spr_q8 << 8) / (256 + (int64_t)sh->blur_q8);
  pass->bias_add = 0;
  if (spr_q8 > 0)
    pass->bias_add = (int)(((int64_t)sh->grow_q8 * 128) / spr_q8);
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
  lk_cpaint paint;
  lk_cpaint sh_paint;
  lk_tex_pass sh_pass;
  lk_rgba ink;
  int has_shadow;
  int runs;
  int drawn = 0;
  int i;
  if (c == 0)
    return 0;
  /* Refuse BEFORE laying out: a draw with no atlas or no metrics must not move
   * the run array (or the generation) and must write no byte. That is the
   * "unbound draws nothing" rule, and it is why it is checked here rather than
   * deep in draw_run. */
  if (c->text_atlas == 0 || c->text_metrics == 0)
    return 0;
  if (palette_rgba(c, color, &ink) == 0)
    return 0; /* a palette slot this core cannot paint: nothing is drawn */
  paint = lk_cpaint_solid(ink);
  /* A shadow that cannot paint is not a shadow: the glyph draw still happens
   * (it is the caller's line), and the pass is simply absent. That is why the
   * glyph palette slot is refused above and the shadow's is not. */
  has_shadow = shadow_pass(c, shadow, &sh_paint, &sh_pass);
  runs = lk_text_layout_styled(c, s, len, x, y, em_px, angle_bam16, color, st);
  if (runs <= 0)
    return 0;
  for (i = 0; i < runs; i++) {
    const lk_glyph_run_t *r = &c->text_runs[i];
    /* The shadow FIRST, so the glyph composites on top of it: z-order is call
     * order (c_blit_a8 composites through c_plot), exactly as for two
     * rectangles. */
    if (has_shadow) {
      /* The per-run ramp: the sampler's own expression, so the shadow's blur
       * and the glyph's ramp cannot disagree about what spr means. */
      int em_run = (int)(r->em_q8 >> 8);
      int64_t spr_run = 0;
      if (c->text_metrics->bake_px != 0u && em_run > 0)
        spr_run = ((int64_t)c->text_metrics->pxrange_q8 * (int64_t)em_run) /
                  (int64_t)c->text_metrics->bake_px;
      shadow_tune(shadow, spr_run, &sh_pass);
      (void)draw_run(c, r, sh_paint, &sh_pass);
    }
    if (draw_run(c, r, paint, 0))
      drawn += 1;
  }
  /* The INTENT is emitted AFTER the rows, into its own segment: a draw's
   * coverages close one frame each at the point a direct blit used to paint,
   * and the last frame of the draw is the face + one op per run. */
  wire_runs(c, (const uint8_t *)s, len, runs, &ink);
  /* Close the intent segment; the rows already closed theirs at the point
   * each direct blit used to paint. */
  (void)lk_sketch_flush(c);
  return drawn;
}
