/* screens/playing/page.c — PLAYING's page: the whole picture, in ONE draw():
 *   wash -> rim + centre -> scrim -> dividers, glyphs, pip -> the state row ->
 *   the status band (which carries the unified elapsed/total time)
 *
 * The order, what the port changed substrate and what it deliberately left on the
 * canvas are docs/SCREEN.md, "PLAYING is the second row on `draw`" — including the
 * measured cost of migrating the 1-px strokes (252 work-buffer positions and 22
 * panel bytes on a resting frame), which is why the divider lines still use
 * the chrome component's exact-ink helper: `line` (5) carries a frozen RGB565
 * word and no alpha.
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

/* KIN transport icons (src/kin_icons.c): the second MSDF face, embedded so wasm
 * and device need no host change. kin_icon() binds it temporarily. */
#include "../../kin_icons.h"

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
 * carries an RGB565 word with no `pen_rgb888` companion and no alpha: the
 * SELECTION token (80,140,255) lands as (82,142,255) and the RGB222 diffusion
 * flips the dither decision at one Bayer cell in four rows — 22 panel bytes of
 * every frame. The page therefore calls lk_chrome_line (chrome.c) for the exact
 * paint. The measurement that classified those bytes lived in the old
 * parity row; it is gone with the frame pins. */
static void lk_playing_dividers(lk_core *c) {
  static const int8_t k_dir[4][2] = {{1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
  const lk_rgba ink = tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA);
  int q;
  int w;
  for (q = 0; q < 4; q++) {
    int dx = (int)k_dir[q][0];
    int dy = (int)k_dir[q][1];
    for (w = 0; w < 3; w++)
      lk_chrome_line(c, LK_RADIAL_CX + dx * 63 + w, LK_RADIAL_CY + dy * 63,
                     LK_RADIAL_CX + dx * 83 + w, LK_RADIAL_CY + dy * 83,
                     ink);
  }
}

/* ── A FILLED RECT ─────────────────────────────────────────────────────────
 * The pip is a RECTANGLE, and a rectangle is one of the two shapes
 * the wire carries in EXACT 8-bit ink: `pen_rect` (81) in the fill pen, op 83
 * putting the exact triple back over `stroke`'s lossy 565 word. */
static void playing_rect(lk_core *c, int x, int y, int w, int h, lk_rgba ink) {
  (void)lk_fill(c, ink);
  (void)lk_box(c, (int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h);
}

/* KIN transport icon: one centred MSDF run of the second face.
 * Saves the PP binding, binds KIN, draws, restores by assignment. Baseline =
 * cy + 350*em/1000 (glyph ink 150..550, centre 350fu). */
static void kin_icon(lk_core *c, int cx, int cy, int em, uint8_t token,
                     const char *utf8) {
  const sepia_font_t *old_m = c->text_metrics;
  const uint8_t *old_a = c->text_atlas;
  int old_w = c->text_atlas_w;
  int old_h = c->text_atlas_h;
  lk_text_style_t st;
  int baseline = cy + (350 * em) / 1000;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  lk_text_bind_metrics(c, &sepia_font_kinfont_regular);
  (void)lk_text_bind_atlas(c, kin_icons_atlas_rgb, KIN_ICONS_ATLAS_W,
                           KIN_ICONS_ATLAS_H);
  (void)lk_text_draw_styled(c, cx, baseline, utf8, 3, em, 0, token, &st);
  c->text_metrics = old_m;
  c->text_atlas = old_a;
  c->text_atlas_w = old_w;
  c->text_atlas_h = old_h;
}

/* The four quadrant glyphs: KIN MSDF icons (second face). Touch still tints:
 * the touched quadrant carries SELECTION, others TEXT. */
static void lk_playing_glyphs(lk_core *c, int active) {
  uint8_t bottom = active == (int)LK_PLAYING_PLAY
                       ? (uint8_t)LK_TOKEN_SELECTION
                       : (uint8_t)LK_TOKEN_TEXT;
  uint8_t right = active == (int)LK_PLAYING_NEXT ? (uint8_t)LK_TOKEN_SELECTION
                                                 : (uint8_t)LK_TOKEN_TEXT;
  uint8_t left = active == (int)LK_PLAYING_PREV ? (uint8_t)LK_TOKEN_SELECTION
                                                : (uint8_t)LK_TOKEN_TEXT;
  uint8_t loop = lk_queue_repeat(c) != 0 ? (uint8_t)LK_TOKEN_SELECTION
                                         : (uint8_t)LK_TOKEN_TEXT;
  /* BOTTOM: transport (120,222) — pause while playing, play while paused. */
  kin_icon(c, 120, 222, 48, bottom,
           c->playing != 0 ? "\xEE\x80\x82" : "\xEE\x80\x81");
  /* LEFT/RIGHT: rewind / fastforward. */
  kin_icon(c, 20, 120, 48, left, "\xEE\x80\x83");
  kin_icon(c, 220, 120, 48, right, "\xEE\x80\x86");
  /* TOP: shuffle (no leafos shuffle getter — always TEXT) + loop. */
  kin_icon(c, 90, 22, 32, (uint8_t)LK_TOKEN_TEXT, "\xEE\x80\x84");
  kin_icon(c, 150, 22, 32, loop, "\xEE\x80\x85");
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

/* NO TIME ROW HERE, BY DESIGN. The elapsed/total time is the status
 * band's ONE string (src/components/chrome.c lk_layer_ind, docs/SCREEN.md
 * "The status band's placement policy"): X:XX/X:XX upright at
 * (CX, CY + 50), angle 0, 11 px, CENTRE, on every screen. PLAYING used
 * to carry a second copy
 * in the bottom-right lobe -- `m:ss / m:ss` on a translucent tab at
 * label-small LEFT -- while the band printed a bare tick mm:ss: two
 * clocks, two formats, two positions. The tab is deleted, not moved:
 * the band's string carries the same elapsed/total, and lk_layer_ind
 * is called below, so PLAYING shows it at the unified slot with the
 * same em and align as HOME and every other screen. */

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
 *   rows          the transport state (the façade); the time is the band's
 *   status band   lk_layer_ind: elapsed/total time/refusal, the battery arc and the seek arc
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

  /* The one text row: the transport state. The elapsed/total time is
   * drawn by lk_layer_ind below, upright at (CX, CY + 50). */
  if (rows_on) {
    lk_playing_text_state(c);
  }

  lk_layer_ind(c);
}
