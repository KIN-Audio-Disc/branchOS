/* screens/playing/page.c — PLAYING's page: the whole picture, in ONE draw():
 *   wash -> rim + centre -> scrim -> dividers, glyphs, pip -> the two rows ->
 *   the status band
 *
 * The order, what the port changed substrate and what it deliberately left on the
 * canvas are docs/SCREEN.md, "PLAYING is the second row on `draw`" — including the
 * measured cost of migrating the 1-px strokes (252 work-buffer positions and 22
 * panel bytes on a resting frame), which is why the divider lines and the glyph
 * marks are still c_line: `line` (5) carries a frozen RGB565 word and no alpha.
 * Integer only, allocation-free, no clock in the draw path (AGENTS.md §2). */
#include "leafos_core.h"

/* The LIKED store the pip reads: one store, one pip. */
#include "leafos_user.h"

/* The sketch verbs the face and the rects draw with. */
#include "leafos_sketch.h"

/* Two directories up: this file lives in src/screens/playing/ and radial.h is src/. */
#include "../../radial.h" /* LK_RADIAL_CX/CY, LK_RADIAL_BEZEL_OUT */

/* The chrome this page CALLS in its own order: wash, the 1:1 art site, the scrim. */
#include "../layout.h"

/* ── THE PAGE'S OWN CURSOR READBACK (docs/SCREEN.md, 'The cursor') ─────────
 * PLAYING's cursor IS the legacy field (LK_PARAM_SEEK): the answer does not
 * change — `c->selection`, the int the save blob persists as i16. */
int32_t lk_playing_cursor_readback(const lk_core *c) {
  return c == 0 ? 0 : c->selection;
}

/* One system colour (LK_TOKEN_*) at `alpha`, read from the registry row. A local
 * copy, on src/layers.c's precedent: exporting radial.c's `token()` would put a
 * renderer internal on the library surface for a four-line struct fill. */
static lk_rgba tok(const lk_core *c, int which, int alpha) {
  lk_rgba o;
  o.a = (uint8_t)alpha;
  if (which == LK_TOKEN_TEXT) {
    o.r = c->reg.tokens.fg_r;
    o.g = c->reg.tokens.fg_g;
    o.b = c->reg.tokens.fg_b;
  } else if (which == LK_TOKEN_SELECTION) {
    o.r = c->reg.tokens.ac_r;
    o.g = c->reg.tokens.ac_g;
    o.b = c->reg.tokens.ac_b;
  } else {
    o.r = c->reg.tokens.bg_r;
    o.g = c->reg.tokens.bg_g;
    o.b = c->reg.tokens.bg_b;
  }
  return o;
}

/* ── THE FOUR DIVIDERS: STILL ON THE CANVAS, AND THE MEASUREMENT WHY ───────
 *
 * The quadrant boundaries are the diagonals (clock +-45 and +-135 deg, panel
 * directions (+-1,+-1)): inner end just outside the medallion (63 * sqrt(2) ~= 89,
 * > 88), outer end just inside the aperture (83 * sqrt(2) ~= 117). 3 px, as two
 * offset copies, because a 1 px diagonal was reported invisible and 2 px still
 * read as a hairline next to the 6 px glyph bars.
 *
 * THESE LINES ARE THE ONE PART OF THE PICTURE THE WIRE CANNOT CARRY: `line` (5)
 * carries an RGB565 word with no `pen_rgb888` companion and no alpha, so the
 * SELECTION token (80,140,255) lands as (82,142,255) and the RGB222 diffusion
 * flips the dither decision at one Bayer cell in four rows — 22 panel bytes of
 * every frame (tests/test_playing_parity.c's teeth arm classifies every one). */
static void lk_playing_dividers(lk_core *c) {
  static const int8_t k_dir[4][2] = {{1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
  const lk_cpaint ink =
      lk_cpaint_solid(tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA));
  int q;
  int w;
  for (q = 0; q < 4; q++) {
    int dx = (int)k_dir[q][0];
    int dy = (int)k_dir[q][1];
    for (w = 0; w < 3; w++)
      c_line(&c->cc, LK_RADIAL_CX + dx * 63 + w, LK_RADIAL_CY + dy * 63,
             LK_RADIAL_CX + dx * 83 + w, LK_RADIAL_CY + dy * 83, ink);
  }
}

/* One filled triangle from a vertical side: a horizontal c_line per row, so it
 * stays on the canvas with the dividers. */
static void playing_tri(lk_core *c, int xs, int y0, int y1, int w, int flip,
                        lk_cpaint ink) {
  int y;
  int cy = (y0 + y1) / 2;
  int hh = cy - y0; /* > 0: the half height */
  if (hh <= 0)
    return;
  for (y = y0; y <= y1; y++) {
    int ad = y - cy;
    int ww;
    if (ad < 0)
      ad = -ad;
    ww = (w * (hh - ad)) / hh;
    if (flip != 0)
      c_line(&c->cc, xs - ww, y, xs, y, ink);
    else
      c_line(&c->cc, xs, y, xs + ww, y, ink);
  }
}

/* ── A FILLED RECT ─────────────────────────────────────────────────────────
 * The bars and the pip are RECTANGLES, and a rectangle is one of the two shapes
 * the wire carries in EXACT 8-bit ink: `pen_rect` (81) in the fill pen, op 83
 * putting the exact triple back over `stroke`'s lossy 565 word. The parity row is
 * a frame pin now — the pixels did not move. */
static void playing_rect(lk_core *c, int x, int y, int w, int h, lk_rgba ink) {
  (void)lk_fill(c, ink);
  (void)lk_box(c, (int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h);
}

/* The four quadrant glyphs, one ink each: the touched quadrant's glyph carries the
 * SELECTION token while the touch is fresh, the other three stay TEXT — geometry,
 * not tint, separates them. Top is the back chevron, bottom the transport (pause
 * bars while playing, the play triangle while paused), right next, left previous. */
static void lk_playing_glyphs(lk_core *c, int active) {
  const lk_rgba text = tok(c, LK_TOKEN_TEXT, LEAFOS_STYLE_INK_ALPHA);
  const lk_rgba sel =
      tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA);
  const lk_rgba top = active == (int)LK_PLAYING_BACK ? sel : text;
  const lk_rgba bottom = active == (int)LK_PLAYING_PLAY ? sel : text;
  const lk_rgba right = active == (int)LK_PLAYING_NEXT ? sel : text;
  const lk_rgba left = active == (int)LK_PLAYING_PREV ? sel : text;
  /* TOP: the back chevron at 12 o'clock, apex (120,14), wings to
   * (109,25)/(131,25) — tripled one pixel down twice for the bars' weight. */
  c_line(&c->cc, 120, 14, 109, 25, lk_cpaint_solid(top));
  c_line(&c->cc, 120, 14, 131, 25, lk_cpaint_solid(top));
  c_line(&c->cc, 120, 15, 109, 26, lk_cpaint_solid(top));
  c_line(&c->cc, 120, 15, 131, 26, lk_cpaint_solid(top));
  c_line(&c->cc, 120, 16, 109, 27, lk_cpaint_solid(top));
  c_line(&c->cc, 120, 16, 131, 27, lk_cpaint_solid(top));
  /* BOTTOM: the transport on (120,222) — pause bars while playing, the play
   * triangle over the same 110..130 span while paused. */
  if (c->playing != 0) {
    playing_rect(c, 111, 212, 6, 21, bottom);
    playing_rect(c, 123, 212, 6, 21, bottom);
  } else {
    playing_tri(c, 110, 212, 232, 20, 0, lk_cpaint_solid(bottom));
  }
  /* RIGHT: next — bar plus right-pointing triangle, ink 210..230. */
  playing_rect(c, 225, 110, 6, 21, right);
  playing_tri(c, 210, 110, 130, 15, 0, lk_cpaint_solid(right));
  /* LEFT: previous — the mirror, ink 10..30. */
  playing_rect(c, 10, 110, 6, 21, left);
  playing_tri(c, 30, 110, 130, 15, 1, lk_cpaint_solid(left));
}

/* ── THE PANEL RIM: THE DEVICE SILHOUETTE, ON THE PEN ──────────────────────
 * A quiet 2 px SELECTION ring at r 118..119 on every PLAYING frame, so the 240 px
 * circle reads as a device silhouette with the CD plate gone. It was the last
 * paint `draw.pen-migrate` could not move; that blocker is gone (`pen_rgb888` over
 * the enable's 565 half), so the executor hands c_ring exactly the paint
 * lk_cpaint_solid built. */
static void playing_rim(lk_core *c) {
  (void)lk_stroke(c,
                  tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_DIM_ALPHA),
                  2u);
  (void)lk_ring(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                (uint16_t)LK_RADIAL_BEZEL_OUT);
}

/* ── THE CONTROLS PASS: dividers, glyphs and the LIKED pip ─────────────────
 * The accent follows the finger: the held wedge while scrubbing, else the last
 * touched wedge while its flash lives. A stale touch highlights nothing.
 *
 * THE PIP IS ONE STORE, ONE MARK: one 5x5 SELECTION rectangle in the bottom
 * quadrant's outer corner, staying while the record is liked. `lk_record_current`
 * is -1 while no record is NAMED, and then painting "not liked" would be the
 * guess the model refuses. */
static void playing_controls(lk_core *c) {
  int scrub = lk_playing_scrub(c);
  int active = (int)LK_PLAYING_NONE;
  lk_playing_dividers(c);
  if (scrub != 0 || c->flash_ticks > 0u)
    active = (int)c->play_touch;
  lk_playing_glyphs(c, active);
  {
    int32_t rec = lk_record_current(c);
    if (rec >= 0 && lk_liked(c, rec) != 0)
      playing_rect(c, LK_RADIAL_CX - 30, LK_RADIAL_CY + 92, 5, 5,
                   tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA));
  }
}

/* The PLAYING state row: PLAYING while the transport bit is set, PAUSED
 * otherwise, at the label step in the INK role's slot. Pen x 59, baseline y 30,
 * LEFT-aligned: the 48 px line sits in the top-left lobe, left of the top chevron
 * (ink starts at x 109) and above the medallion (r > 88, measured). */
static void lk_playing_text_state(lk_core *c) {
  static const char k_playing[] = "PLAYING";
  static const char k_paused[] = "PAUSED";
  const char *s = c->playing != 0 ? k_playing : k_paused;
  int len = 0;
  lk_text_style_t st;
  while (s[len] != '\0')
    len += 1;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_LEFT;
  st.flags = 0;
  (void)lk_text_draw_styled(c, 59, 30, s, len,
                            LEAFOS_STYLE_TYPE_LABEL_EM_PX, 0,
                            (uint8_t)LK_TOKEN_TEXT, &st);
}

/* Format `secs` as m:ss (no libc): the tens branch stays so a longer platform
 * range cannot print a lie. */
static void fmt_mmss(char *buf, int secs) {
  int mm = secs / 60;
  int ss = secs % 60;
  int n = 0;
  if (mm >= 10)
    buf[n++] = (char)('0' + (mm / 10) % 10);
  buf[n++] = (char)('0' + mm % 10);
  buf[n++] = ':';
  buf[n++] = (char)('0' + (ss / 10) % 10);
  buf[n++] = (char)('0' + ss % 10);
  buf[n] = '\0';
}

/* The PLAYING time row: elapsed / total on the ELEMENT's timeline, on a
 * translucent black tab in the bottom-right lobe, at the label-small step. An
 * UNKNOWN total renders `--:--`: the honest mark, never `0:00`, which would be an
 * invented fact about the track.
 *
 * THE TAB IS THE ROW'S OWN GROUND, so it stays on the canvas with the row: a text
 * run and the plate it sits on are one drawing. It is gated on the TEXT — the
 * layout produces no runs with no font bound, and a box with no words is chrome. */
static void lk_playing_text_time(lk_core *c) {
  /* "59:59 / --:--" is the longest line this row prints (13 + NUL). */
  char buf[15];
  int elapsed = lk_media_position(c);
  int total = lk_media_duration(c);
  int len = 0;
  int runs;
  lk_text_style_t st;
  lk_rgba tab;
  fmt_mmss(buf, elapsed);
  while (buf[len] != '\0')
    len += 1;
  buf[len++] = ' ';
  buf[len++] = '/';
  buf[len++] = ' ';
  if (total < 0) {
    buf[len++] = '-';
    buf[len++] = '-';
    buf[len++] = ':';
    buf[len++] = '-';
    buf[len++] = '-';
    buf[len] = '\0';
  } else {
    fmt_mmss(buf + len, total);
    while (buf[len] != '\0')
      len += 1;
  }
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_LEFT;
  st.flags = 0;
  runs = lk_text_layout_styled(c, buf, len, 136, 216,
                               LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, 0,
                               (uint8_t)LK_TOKEN_TEXT, &st);
  if (runs <= 0)
    return;
  tab.r = 0u;
  tab.g = 0u;
  tab.b = 0u;
  tab.a = 128u;
  c_rect(&c->cc, 132, 203, 52, 17, lk_cpaint_solid(tab));
  (void)lk_text_draw_styled(c, 136, 216, buf, len,
                            LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, 0,
                            (uint8_t)LK_TOKEN_TEXT, &st);
}

/* ── PLAYING's ONE draw: the whole picture, top to bottom ─────────────────
 *
 *   wash          the layout's backdrop (theme BASE, one rect)
 *   cover         the layout's 1:1 art site — a no-op on PLAYING by the layout's
 *                 own row, CALLED so the sequence is the frame's, not a subset
 *   rim           the panel silhouette, one stroked ring
 *   centre        the shared composer: rotating cover, the pack's medallion, the
 *                 CD plate while a hold is live, or the disc + rim + pip. It opens
 *                 and closes its own segments; the last must land BEFORE the scrim
 *   scrim         the layout's touch scrim, OVER the face
 *   controls      the four dividers, the four glyphs and the LIKED pip
 *   rows          the transport state and the element's time (the façade)
 *   status band   lk_layer_ind: clock/refusal, the battery arc and the seek arc
 *                 this row declares, closed by the band's own flush
 *
 * ORDER IS THE INTERACTION CONTRACT: the face's segment closes before the scrim,
 * and the controls' before the rows and the band, because an open op executes on
 * top of the status band at the frame's end.
 *
 * THE LAYER GATES ARE THE PASSES' OWN: `layers[0]` owns the face AND its controls,
 * `layers[1]` the text rows. The menu switch owns nothing here. */
void lk_playing_draw(lk_core *c) {
  int face_on;
  int rows_on;
  if (c == 0)
    return;
  face_on = c->reg.layers[0].visible != 0;
  rows_on = c->reg.layers[1].visible != 0;

  lk_layout_wash(c);
  lk_layout_cover(c);

  if (face_on) {
    playing_rim(c);
    (void)lk_medallion_draw(c);
  }

  lk_layout_scrim(c);

  if (face_on) {
    playing_controls(c);
    /* The controls become pixels here, under the rows and the band. */
    (void)lk_sketch_flush(c);
  }

  /* The two text rows, in their one order: the transport state, then the time. */
  if (rows_on) {
    lk_playing_text_state(c);
    lk_playing_text_time(c);
  }

  lk_layer_ind(c);
}
