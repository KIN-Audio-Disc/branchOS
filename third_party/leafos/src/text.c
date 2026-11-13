/* text.c — the layout engine: string + metrics in, positioned glyph runs out.
 *
 * Contract: docs/GLYPH_RUN.md. This unit owns POSITIONS and nothing else — no
 * font parsing, no distance field, no bitmap, no colour, no dither, no
 * scaling. A backend (MSDF in the browser, the hardware VG engine on device)
 * takes the run array and rasterises; the two never cross.
 *
 * Why the run array is the parity surface, and what keeps it one:
 *
 *  - every number here is an integer. The pen is accumulated in 1/256 FONT
 *    UNIT (exact: a tracking step is fractional in font units and must not be
 *    rounded per glyph), converted to Q16.16 pixels with one 64-bit multiply
 *    and one division truncating toward zero (§3), and the pixel is then the
 *    FLOOR of that with the remainder carried in frac_x/frac_y (§2.1). There
 *    is no other rounding rule in this file;
 *  - `upm` is the only divisor and it is validated (`> 0`) at bind AND here, so
 *    no division can ever see a zero;
 *  - kerning is a sorted binary search over the generator's `sepia_kern_t[]`,
 *    miss == 0, and `kern_count == 0` never dereferences the array;
 *  - every byte of a run is a field (14 B, no padding — static-asserted
 *    below), so the emitted BYTES are the same on every host and both
 *    backends. The golden hash and the native-vs-wasm gate both hash raw
 *    bytes, which is only meaningful because of that;
 *  - rotation walks the core's single BAM16 authority, `lk_bam_sincos`
 *    (gyrfalcon's committed `gfx_bam_sin_q15` table). No second table, no
 *    libm. Angle 0 is short-circuited to the exact identity so an upright line
 *    is not perturbed by the table's Q15 rounding.
 *
 * The one thing layout does NOT do with metrics is apply ink bearings: the run
 * carries the PEN origin on the baseline, which is what a `y`-only row needs
 * and what the kerned advance is defined against. Bearings, like the angle,
 * are the backend's transform over the same table.
 */
#include "leafos_core.h"

/* The shapes this unit transmits are ABI facts, not implementation detail:
 * the generated table is read as a packed array, and the run array is read
 * out of linear memory by a host that assumes this layout. A compiler or a
 * header change that moves any of it is a build error here rather than a
 * silently different parity surface in the field. The run has no padding at
 * all (4 x 2 B + 6 x 1 B = 14 B, alignment 2), so hashing the array hashes
 * fields and nothing else. */
_Static_assert(sizeof(lk_glyph_run_t) == 14, "a glyph run is 14 bytes");
_Static_assert(offsetof(lk_glyph_run_t, atlas_index) == 0, "run: atlas_index");
_Static_assert(offsetof(lk_glyph_run_t, x) == 2, "run: x");
_Static_assert(offsetof(lk_glyph_run_t, y) == 4, "run: y");
_Static_assert(offsetof(lk_glyph_run_t, angle_bam16) == 6, "run: angle_bam16");
_Static_assert(offsetof(lk_glyph_run_t, em_q8) == 8, "run: em_q8");
_Static_assert(offsetof(lk_glyph_run_t, color) == 10, "run: color");
_Static_assert(offsetof(lk_glyph_run_t, flags) == 11, "run: flags");
_Static_assert(offsetof(lk_glyph_run_t, frac_x) == 12, "run: frac_x");
_Static_assert(offsetof(lk_glyph_run_t, frac_y) == 13, "run: frac_y");
_Static_assert(sizeof(sepia_glyph_t) == 16, "a glyph record is 16 bytes");
_Static_assert(offsetof(sepia_glyph_t, atlas_x) == 8, "glyph record: atlas_x");
_Static_assert(offsetof(sepia_glyph_t, atlas_index) == 12, "glyph: atlas_index");
_Static_assert(sizeof(sepia_kern_t) == 6, "a kern record is 6 bytes");

/* The run's fraction is Q8 of a pixel, so 1/256 px; the pen grid below is
 * 1/256 FONT UNIT. Both are "256", they are not the same 256 — the names say
 * which. */
#define LK_TEXT_ONE_Q16 ((int64_t)65536)

/* The pen is accumulated in 1/256 FONT UNIT (see pen_to_q16 below): an exact
 * integer grid that can hold a tracking step in 1/256 em for any upm the core
 * accepts. These are the saturation bounds of that accumulator:
 *
 *  - LK_TEXT_PEN_U_CLAMP: |pen_u| <= 2^38 makes the widest conversion below
 *    (|pen_u| * 255 * 65536) 4.6e18, inside INT64_MAX (9.2e18). 2^38 u is
 *    2^30 font units = ~1e6 em widths of text: only a caller asking for a line
 *    it could never see reaches it, and it SATURATES rather than wrapping. */
#define LK_TEXT_PEN_U_CLAMP ((int64_t)1 << 38)
#define LK_TEXT_U_PER_FU ((int64_t)256)

/* Sentinel for "this byte sequence is not a codepoint". Not a valid scalar
 * value, so it can never collide with a glyph's codepoint. */
#define LK_TEXT_CP_INVALID 0xFFFFFFFFu

/* Clamp applied to an origin-relative Q16.16 pixel offset before the rotation
 * multiply, so `dx * cos` cannot overflow int64 (|dx|,|cos| <= 2^30 * 2^16).
 * 2^30 Q16 px is 16,384 panel widths: ten thousand times further out than the
 * int16 run field can carry, so the clamp can only ever be reached by a caller
 * asking for text it could not see. Deterministic, and it is a saturation, not
 * a wrap — the contract's "no negative x that wraps" holds by construction. */
#define LK_TEXT_ROT_CLAMP ((int64_t)1 << 30)

/* ── lookups (sorted binary search, miss == 0) ─────────────────────────── */

static const sepia_glyph_t *find_glyph(const sepia_font_t *m, uint32_t cp) {
  uint32_t lo = 0;
  uint32_t hi;
  if (m->glyphs == 0 || m->glyph_count == 0)
    return 0;
  hi = m->glyph_count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2u;
    uint32_t gc = (uint32_t)m->glyphs[mid].codepoint;
    if (gc == cp)
      return &m->glyphs[mid];
    if (gc < cp)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return 0; /* the font does not carry this glyph: no run, no substitution */
}

/* Signed pen adjustment for the pair (left, right), in font units. A miss is
 * 0 — an unkerned pair advances by the plain sum, which is the definition the
 * gate checks. */
static int32_t find_kern(const sepia_font_t *m, uint16_t left, uint16_t right) {
  uint32_t key;
  uint32_t lo = 0;
  uint32_t hi;
  /* GUARD nkern == 0: the array may be NULL, and a font with no kerning table
   * at all is the common case, not an error. */
  if (m->kerns == 0 || m->kern_count == 0)
    return 0;
  key = ((uint32_t)left << 16) | (uint32_t)right;
  hi = m->kern_count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2u;
    uint32_t k = ((uint32_t)m->kerns[mid].left_cp << 16) |
                 (uint32_t)m->kerns[mid].right_cp;
    if (k == key)
      return (int32_t)m->kerns[mid].kern_fu;
    if (k < key)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return 0;
}

/* ── font units -> Q16.16 panel pixels (GLYPH_RUN §3) ────────────────────
 *
 * `pen_u` is an exact integer pen offset in 1/256 FONT UNITS, accumulated as
 * such (never as truncated pixels, so a long line cannot drift); `em_px` and
 * `upm` are validated positive by both callers. One 64-bit multiply, one
 * division, truncating toward zero (C99, for signed operands) — the single
 * rounding rule this file has.
 *
 * THE FORMULA, why the *256 exists, and why it is harmless:
 *
 *   pen_px_q16 = pen_u * em_px * 65536 / (upm * 256)
 *
 * A whole font unit is 256 pen_u, so for a pen that is a whole number of font
 * units the 256 cancels and this is EXACTLY the old `fu * em_px * 65536 / upm`
 * — same numerator, same denominator, same truncation, same byte. What the
 * 1/256 grid buys is that a tracking/word step, which is defined in 1/256 em
 * and is therefore FRACTIONAL in font units (tracking_q8 * upm / 256 values of
 * one font unit), is accumulated EXACTLY instead of being rounded once per
 * glyph: rounding the pen after each glyph is the bug that produced a visibly
 * uneven letter-spacing. The truncation happens once, at the end, on the
 * pixel — and the remainder lands in frac_x/frac_y instead of being dropped.
 *
 * Worst case magnitude: |pen_u| <= 2^38 (clamped) x 255 x 65536 = 4.6e18,
 * inside int64.
 */
static int64_t pen_to_q16(int64_t pen_u, int32_t em_px, int32_t upm) {
  return (pen_u * (int64_t)em_px * LK_TEXT_ONE_Q16) /
         ((int64_t)upm * LK_TEXT_U_PER_FU);
}

/* Whole font units (advances, kerns) -> the pen's 1/256 unit grid. */
static int64_t fu_to_pen_u(int64_t fu) { return fu * LK_TEXT_U_PER_FU; }

/* floor for a signed 64-bit value divided by a POSITIVE divisor (C division
 * truncates toward zero, which for a negative pen would round the wrong way
 * and make the fraction negative — see the run's sign convention). */
static int64_t floor_div(int64_t v, int64_t d) {
  int64_t q = v / d;
  if (v < 0 && q * d != v)
    q -= 1;
  return q;
}

/* Clamp the exact pen to LK_TEXT_PEN_U_CLAMP: saturation, never wrap. */
static int64_t clamp_pen_u(int64_t v) {
  if (v > LK_TEXT_PEN_U_CLAMP)
    return LK_TEXT_PEN_U_CLAMP;
  if (v < -LK_TEXT_PEN_U_CLAMP)
    return -LK_TEXT_PEN_U_CLAMP;
  return v;
}

/* int16 field, saturated not wrapped. A run may legitimately sit off-panel
 * (the BACKEND clips it — layout must never silently drop one), but a
 * position outside int16 is not a position: it saturates. */
static int16_t sat_i16(int64_t v) {
  if (v > (int64_t)INT16_MAX)
    return INT16_MAX;
  if (v < (int64_t)INT16_MIN)
    return INT16_MIN;
  return (int16_t)v;
}

/* Decode one UTF-8 scalar from s[*i..len), advancing *i past it.
 * Returns LK_TEXT_CP_INVALID for a malformed, truncated, overlong, surrogate
 * or out-of-range sequence; the caller then skips (one byte for a bad lead
 * byte, the whole sequence for a bad continuation) and emits no run. The
 * string is UTF-8 because the catalog stores canonical UTF-8 (docs/CATALOG.md
 * §3.3) and a layout engine that assumed one byte per glyph would mangle every
 * string outside ASCII. */
static uint32_t utf8_next(const uint8_t *s, int len, int *i) {
  uint8_t b0 = s[*i];
  uint32_t cp;
  int need;
  int k;
  if (b0 < 0x80u) {
    *i += 1;
    return (uint32_t)b0;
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
    *i += 1; /* continuation byte or 5/6-byte lead: not UTF-8 */
    return LK_TEXT_CP_INVALID;
  }
  if (*i + need >= len) {
    *i += 1; /* truncated sequence: consume the lead byte only */
    return LK_TEXT_CP_INVALID;
  }
  for (k = 1; k <= need; k++) {
    uint8_t b = s[*i + k];
    if ((b & 0xC0u) != 0x80u) {
      *i += 1; /* a bad continuation disqualifies only the lead byte */
      return LK_TEXT_CP_INVALID;
    }
    cp = (cp << 6) | (uint32_t)(b & 0x3Fu);
  }
  *i += need + 1;
  if ((need == 1 && cp < 0x80u) || (need == 2 && cp < 0x800u) ||
      (need == 3 && cp < 0x10000u))
    return LK_TEXT_CP_INVALID; /* overlong: not a legal encoding */
  if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
    return LK_TEXT_CP_INVALID; /* outside Unicode, or a surrogate half */
  return cp;
}

/* Count the runs a string WILL produce, so a layout that cannot fit the array
 * can refuse before writing a single byte (all-or-nothing). */
static int count_runs(const sepia_font_t *m, const uint8_t *s, int len) {
  int i = 0;
  int n = 0;
  while (i < len) {
    uint32_t cp = utf8_next(s, len, &i);
    if (cp == LK_TEXT_CP_INVALID)
      continue;
    if (find_glyph(m, cp) == 0)
      continue;
    n += 1;
    if (n > LK_TEXT_MAX_RUNS)
      return n; /* already over: the caller only compares it */
  }
  return n;
}

/* ── bind ──────────────────────────────────────────────────────────────── */

void lk_text_bind_metrics(lk_core *c, const sepia_font_t *m) {
  if (c == 0)
    return;
  if (m != 0) {
    /* Validate the arithmetic before storing the pointer. REFUSE, never
     * clamp: a clamped upm would lay text out against metrics the compiler
     * never emitted.
     *   - upm is the one divisor (§3): 0 or negative is refused outright;
     *   - upm > LK_TEXT_UPM_MAX would make one font unit finer than the Q16
     *     intermediate can represent (see the macro's arithmetic), i.e. the
     *     conversion would drop real advance instead of reporting it;
     *   - a count without its array would be binary-searched against NULL. */
    if (m->upm < LK_TEXT_UPM_MIN || m->upm > LK_TEXT_UPM_MAX)
      return;
    if (m->glyph_count > 0 && m->glyphs == 0)
      return;
    if (m->kern_count > 0 && m->kerns == 0)
      return;
  }
  c->text_metrics = m;
  /* Runs laid out with the previous table are stale the instant the table
   * changes (or unbinds), so the array empties and the generation moves. */
  c->text_run_count = 0;
  c->text_gen += 1u;
}

/* ── the pen (ONE rule, two callers) ────────────────────────────────────
 *
 * The measuring pass and the placing pass must agree about the pen or the
 * width an alignment is computed from is a different number than the line it
 * shifts. So the rule lives here, once, and both passes call it.
 *
 *   gap before a glyph  : kerning closes it, tracking opens it.
 *   after a glyph       : its advance, plus the word extra if it IS U+0020.
 *
 * UNITS: pen units, 1/256 font unit. tracking_u = tracking_q8 * upm, because
 * (tracking_q8 / 256) em x upm font-units/em = tracking_q8 * upm / 256 font
 * units = tracking_q8 * upm pen units — exact for every upm the core accepts,
 * which is why a 1/256 em step never rounds on the way into the pen. Same for
 * word_u (it rides on the space's own advance, so a line ending in a space
 * carries that space's extra width).
 */
static int64_t pen_gap(int64_t pen, const sepia_font_t *m, uint32_t prev_cp,
                       uint32_t cp, int64_t tracking_u) {
  /* A `sepia_kern_t` addresses a pair with two u16 codepoints, so an astral
   * scalar (above U+FFFF) cannot be named by a pair at all: it kerns by 0
   * rather than by whatever its low 16 bits truncate to, which would be a
   * different character's adjustment. */
  if (prev_cp <= 0xFFFFu && cp <= 0xFFFFu)
    pen += fu_to_pen_u((int64_t)find_kern(m, (uint16_t)prev_cp, (uint16_t)cp));
  pen += tracking_u;
  return clamp_pen_u(pen);
}

static int64_t pen_after(int64_t pen, const sepia_glyph_t *g, uint32_t cp,
                         int64_t word_u) {
  pen += fu_to_pen_u((int64_t)g->adv_fu);
  /* WORD SPACING IS U+0020 AND NOTHING ELSE. Not U+00A0 (no-break space), not
   * U+2003 (em space), not a tab: those are ordinary glyphs here, and a face
   * with no glyph for one emits no run at all, so there is nothing to widen.
   * A space-like scalar that IS in the table keeps its own advance — which is
   * what a font designer drew. */
  if (cp == 0x0020u)
    pen += word_u;
  return clamp_pen_u(pen);
}

/* Walk the string and return the pen after the LAST glyph — the measured line
 * width — plus the FIRST glyph's left bearing (the optical-margin trim), in
 * pen units. Mutates nothing; the placing pass repeats the same walk through
 * the same two helpers. */
typedef struct {
  int64_t width_u;
  int64_t lead_u;
  int have_lead;
} line_measure_t;

static void measure_line(const sepia_font_t *m, const uint8_t *str, int len,
                         int n, int64_t tracking_u, int64_t word_u,
                         line_measure_t *out) {
  int64_t pen = 0;
  uint32_t prev_cp = 0;
  int have_prev = 0;
  int emitted = 0;
  int i = 0;
  out->width_u = 0;
  out->lead_u = 0;
  out->have_lead = 0;
  while (i < len && emitted < n) {
    uint32_t cp = utf8_next(str, len, &i);
    const sepia_glyph_t *g;
    if (cp == LK_TEXT_CP_INVALID)
      continue;
    g = find_glyph(m, cp);
    if (g == 0)
      continue;
    if (have_prev)
      pen = pen_gap(pen, m, prev_cp, cp, tracking_u);
    if (!out->have_lead) {
      out->lead_u = fu_to_pen_u((int64_t)g->bear_x_fu);
      out->have_lead = 1;
    }
    pen = pen_after(pen, g, cp, word_u);
    prev_cp = cp;
    have_prev = 1;
    emitted += 1;
  }
  out->width_u = pen;
}

/* ── layout ────────────────────────────────────────────────────────────── */

/* Place one run: the exact pen in pen units -> the panel pixel AND its Q8
 * sub-pixel remainder. THE SIGN CONVENTION (§2.1): `x` is the FLOOR of the
 * pen, never the truncation toward zero, so `frac_x` is always in [0, 256)
 * and `x + frac_x/256` reconstructs the pen. A pen at -0.25 px is
 * x = -1, frac_x = 192 — floor(-0.25) = -1 with a remainder of +0.75 — and
 * never x = 0, frac_x = 192, which would put the glyph 0.75 px too far right.
 * For a non-negative pen this is exactly the truncation §3 always had, so an
 * upright integral line is byte-identical to the pre-fraction engine.
 *
 * A position that saturates (a pen the int16 field cannot carry) takes
 * frac = 0: the fraction of a clamped position is not a position. */
static void place_axis(int64_t origin, int64_t r_q16, int16_t *whole,
                       uint8_t *frac) {
  int64_t px_q16 = origin * LK_TEXT_ONE_Q16 + r_q16;
  int64_t pix = floor_div(px_q16, LK_TEXT_ONE_Q16);
  if (pix > (int64_t)INT16_MAX || pix < (int64_t)INT16_MIN) {
    *whole = sat_i16(pix);
    *frac = 0u;
    return;
  }
  *whole = (int16_t)pix;
  *frac = (uint8_t)((px_q16 - pix * LK_TEXT_ONE_Q16) >> 8);
}

/* The wrapper: a zero style is EXACTLY the old layout (every existing caller
 * and gate goes through here). */
int lk_text_layout(lk_core *c, const char *s, int len, int x, int y,
                   int em_px, uint16_t angle_bam16, uint8_t color) {
  return lk_text_layout_styled(c, s, len, x, y, em_px, angle_bam16, color, 0);
}

int lk_text_layout_styled(lk_core *c, const char *s, int len, int x, int y,
                          int em_px, uint16_t angle_bam16, uint8_t color,
                          const lk_text_style_t *st) {
  const sepia_font_t *m;
  const uint8_t *str;
  int32_t sin_q16 = 0;
  int32_t cos_q16 = 0;
  int64_t em_q8;
  int64_t pen_u = 0;
  int64_t tracking_u = 0;
  int64_t word_u = 0;
  int64_t shift_q16 = 0;
  uint8_t run_flags = 0u;
  uint8_t align = LK_TEXT_ALIGN_LEFT;
  uint32_t prev_cp = 0;
  int have_prev = 0;
  int rotate;
  int i;
  int n;
  int wrote = 0;

  if (c == 0)
    return 0;

  /* Reaching here at all means a relayout was REQUESTED, so the generation
   * moves first, before any refusal below. A backend that keys a cache on the
   * counter therefore sees a refused layout as a change (to "no runs"), which
   * is exactly what it drew: stale runs can never survive an unbind, an empty
   * string, an oversized string or an out-of-range em. */
  c->text_gen += 1u;
  c->text_run_count = 0;

  m = c->text_metrics;
  if (m == 0 || s == 0 || len < 0)
    return 0; /* no metrics == nothing to lay out. Never a guess. */
  if (m->glyphs == 0 || m->glyph_count == 0)
    return 0; /* a table with no glyph to place */
  if (m->upm < LK_TEXT_UPM_MIN || m->upm > LK_TEXT_UPM_MAX)
    return 0; /* the divisor, re-checked: a struct written by hand, not bound */
  if (em_px < 1 || em_px > LK_TEXT_EM_PX_MAX)
    return 0; /* em_q8 is the authority for size; out of range is not a size */
  if (len == 0)
    return 0; /* an empty string is a valid, empty layout */
  if (st != 0) {
    /* An alignment this core does not know is a REFUSAL, never a fallback to
     * left: silently drawing centred text as left-aligned is a wrong picture
     * that looks like a right one. The two flag bits are the only ones with a
     * meaning; unknown bits are ignored (they are reserved, not an error). */
    if (st->align > LK_TEXT_ALIGN_RIGHT)
      return 0;
    align = st->align;
    /* tracking/word in 1/256 em -> pen units: (q8/256) em * upm fu/em * 256 u
     * /fu = q8 * upm. EXACT for every upm, no rounding at all. */
    tracking_u = (int64_t)st->tracking_q8 * (int64_t)m->upm;
    word_u = (int64_t)st->word_q8 * (int64_t)m->upm;
    run_flags = (uint8_t)(st->flags & LK_TEXT_STYLE_NO_OPTICAL);
  }

  str = (const uint8_t *)s;

  n = count_runs(m, str, len);
  if (n <= 0 || n > LK_TEXT_MAX_RUNS)
    return 0; /* ALL OR NOTHING: a truncated line is a wrong line */

  /* The core's one BAM16 trig authority. `lk_bam_sincos` walks gyrfalcon's
   * committed `gfx_bam_sin_q15` (index (ang>>8)&0xFF, cos = sin(idx+64)), so
   * text rotation and the CD face and the polar ring cannot drift apart.
   * Angle 0 is the exact identity and skips the walk entirely: a rotation of
   * nothing must not move anything, and the table's Q15 rounding would. */
  rotate = (angle_bam16 & 0xFFFFu) != 0u;
  if (rotate)
    lk_bam_sincos((int)angle_bam16, &sin_q16, &cos_q16);

  em_q8 = (int64_t)em_px * 256;

  /* MEASURE, then place. The width an alignment needs is the pen after the
   * last glyph: advances + kerning + tracking + word spacing, and NO trailing
   * tracking (tracking is only ever added in `pen_gap`, i.e. between two
   * glyphs, so there is no gap after the last one to subtract). With the
   * optical-margin trim the line's visible width is the pen minus the first
   * glyph's left bearing, because the whole line is shifted left by it. */
  {
    line_measure_t lm;
    int64_t width_q16;
    int64_t lead_q16 = 0;
    int64_t align_q16 = 0;
    measure_line(m, str, len, n, tracking_u, word_u, &lm);
    width_q16 = pen_to_q16(lm.width_u, em_px, m->upm);
    if (st != 0 && (st->flags & LK_TEXT_STYLE_TRIM_LEFT) != 0u) {
      lead_q16 = pen_to_q16(lm.lead_u, em_px, m->upm);
      width_q16 -= lead_q16;
    }
    if (align == LK_TEXT_ALIGN_CENTRE) {
      /* FLOORED half width, stated: floor(width_q16 / 2) in Q16, so a 17 px
       * line shifts by 8.5 px and not 9 — and the fraction of that shift
       * survives in frac_x instead of being rounded. (Rounded half was the
       * alternative; flooring is the rule here because it is the same
       * truncation §3 uses everywhere else. The gate derives this exact
       * number, so it is a pinned decision, not a slogan.) */
      align_q16 = -floor_div(width_q16, 2);
    } else if (align == LK_TEXT_ALIGN_RIGHT) {
      align_q16 = -width_q16;
    }
    shift_q16 = align_q16 - lead_q16;
  }

  i = 0;
  while (i < len && wrote < n) {
    uint32_t cp = utf8_next(str, len, &i);
    const sepia_glyph_t *g;
    int64_t dx_q16;
    int64_t rx_q16;
    int64_t ry_q16;
    lk_glyph_run_t *r;

    if (cp == LK_TEXT_CP_INVALID)
      continue;
    g = find_glyph(m, cp);
    if (g == 0)
      continue;

    /* Kerning closes the gap BEFORE this glyph and tracking opens it, so both
     * move this glyph's pen and every pen after it — which is why the advance
     * gate can read a kern off the second run's pen. */
    if (have_prev)
      pen_u = pen_gap(pen_u, m, prev_cp, cp, tracking_u);

    dx_q16 = pen_to_q16(pen_u, em_px, m->upm) + shift_q16;
    if (dx_q16 > LK_TEXT_ROT_CLAMP)
      dx_q16 = LK_TEXT_ROT_CLAMP;
    else if (dx_q16 < -LK_TEXT_ROT_CLAMP)
      dx_q16 = -LK_TEXT_ROT_CLAMP;

    if (rotate) {
      /* Rotate the PLACEMENT about the text origin, in Q16.16 pixels, in the
       * panel's y-down frame: a positive BAM16 angle takes +x towards +y, the
       * same direction `gfx_bam_sin_q15` documents and `lk_bam_sincos`
       * implements. (GLYPH_RUN §2.2 annotates BAM16 as "CCW +y up"; that
       * wording and this table disagree, and the TABLE is the single
       * authority — see the note in this file's header.) The run carries the
       * raw angle so a backend applies its own glyph convention on top. */
      int64_t dy_q16 = 0; /* one baseline: this is a single-line layout */
      rx_q16 = (dx_q16 * (int64_t)cos_q16 - dy_q16 * (int64_t)sin_q16) /
               LK_TEXT_ONE_Q16;
      ry_q16 = (dx_q16 * (int64_t)sin_q16 + dy_q16 * (int64_t)cos_q16) /
               LK_TEXT_ONE_Q16;
    } else {
      rx_q16 = dx_q16;
      ry_q16 = 0;
    }

    r = &c->text_runs[wrote];
    r->atlas_index = g->atlas_index;
    /* FLOOR, not truncation toward zero (§2.1): the whole pixel goes in x/y,
     * the remainder goes in frac_x/frac_y so the pen survives at Q8. The
     * truncation-toward-zero rule of §3 is now the FLOOR of the same value for
     * every non-negative pen — the only case the goldens pin — and the
     * negative case is the one the fraction makes unambiguous. */
    place_axis((int64_t)x, rx_q16, &r->x, &r->frac_x);
    place_axis((int64_t)y, ry_q16, &r->y, &r->frac_y);
    r->angle_bam16 = angle_bam16;
    r->em_q8 = (uint16_t)em_q8;
    r->color = color;
    r->flags = run_flags;
    wrote += 1;

    pen_u = pen_after(pen_u, g, cp, word_u);
    prev_cp = cp;
    have_prev = 1;
  }

  c->text_run_count = (uint16_t)wrote;
  return wrote;
}

const lk_glyph_run_t *lk_text_runs(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->text_runs;
}

int lk_text_run_count(const lk_core *c) {
  if (c == 0)
    return 0;
  return (int)c->text_run_count;
}

uint32_t lk_text_generation(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->text_gen;
}
