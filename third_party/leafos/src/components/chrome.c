/* chrome.c — the shared-chrome component: wash, cover site, scrim, bezel,
 * status band, and the paint helpers pages and the ring use when the wire
 * cannot carry their exact ink. Moved from screens/layout.c with every
 * exported name and signature unchanged. The arguments live in
 * docs/SCREEN.md ("The chrome, verb by verb"; "The status band's placement
 * policy"); a verb here is a WHAT and the page owns the WHEN. Integer only,
 * no clock in the draw path (AGENTS.md §2).
 */
#include "leafos_core.h"

#include "layout.h"
#include "leafos_sketch.h"     /* band ops + lk_sketch_flush */
#include "leafos_coverflow.h"  /* LK_COVERFLOW_*: BROWSE's centre is r64 */
#include "../radial.h"         /* LK_RADIAL_*, lk_status_band_pen */

/* Every paint here goes on the wire: the four native 8-bit ops carry exact
 * RGB888 and alpha, and closing here keeps the page's next paint above it.
 * The ring is the pen's stroke + ring: lk_stroke restores the 8-bit channels
 * over the enable's 565 half, so the tap flash reaches c_ring with the same
 * ink the direct call had. */
void lk_chrome_rect(lk_core *c, int x, int y, int w, int h, lk_rgba ink) {
  if (c == 0) return;
  (void)lk_fill(c, ink);
  (void)lk_box(c, (int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h);
  (void)lk_sketch_flush(c);
}

void lk_chrome_ellipse(lk_core *c, int cx, int cy, int rx, int ry,
                       lk_rgba ink) {
  if (c == 0) return;
  (void)lk_fill(c, ink);
  (void)lk_ellipse(c, (int16_t)cx, (int16_t)cy, (uint16_t)rx, (uint16_t)ry);
  (void)lk_sketch_flush(c);
}

void lk_chrome_line(lk_core *c, int x0, int y0, int x1, int y1, lk_rgba ink) {
  if (c == 0) return;
  (void)lk_line_rgba(c, (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1,
                     ink);
  (void)lk_sketch_flush(c);
}

void lk_chrome_rect_outline(lk_core *c, int x, int y, int w, int h, int t,
                            lk_rgba ink) {
  if (c == 0) return;
  (void)lk_rect_outline_rgba(c, (int16_t)x, (int16_t)y, (uint16_t)w,
                             (uint16_t)h, (uint8_t)t, ink);
  (void)lk_sketch_flush(c);
}

void lk_chrome_point(lk_core *c, int x, int y, lk_rgba ink) {
  if (c == 0) return;
  (void)lk_point_rgba(c, (int16_t)x, (int16_t)y, ink);
  (void)lk_sketch_flush(c);
}

void lk_chrome_ring(lk_core *c, int cx, int cy, int r, int t, lk_rgba ink) {
  if (c == 0) return;
  (void)lk_stroke(c, ink, (uint8_t)t);
  (void)lk_ring(c, (int16_t)cx, (int16_t)cy, (uint16_t)r);
  (void)lk_sketch_flush(c);
}

/* 1/5: one flat BASE rect — a gradient is not a 64-colour palette entry
 * (LEAFOS no gradient, 2026-10-31). */
void lk_layout_wash(lk_core *c) {
  lk_rgba bgwash;
  if (c == 0) return;
  bgwash.r = c->reg.tokens.bg_r;
  bgwash.g = c->reg.tokens.bg_g;
  bgwash.b = c->reg.tokens.bg_b;
  bgwash.a = 255;
  lk_chrome_rect(c, 0, 0, 240, 240, bgwash);
}

/* 2/5: the full-frame cover row, all zeroes since v0.12.0 — art reaches every
 * screen as the centre medallion. No paint for an unbound frame. */
static const uint8_t k_screen_cover[6] = {0u, 0u, 0u, 0u, 0u, 0u};

static int screen_shows_cover(uint8_t id) {
  return (size_t)id < sizeof(k_screen_cover) && k_screen_cover[id] != 0u;
}

void lk_layout_cover(lk_core *c) {
  if (c == 0) return;
  if (c->cover_src != 0 && screen_shows_cover(c->screen))
    (void)lk_cover_blit_rows(c, 0, 0, 0, c->cover_h);
}

/* 3/5: the scrim's public alpha curve (INTERACTION.md §4c owns its position).
 * Tick arithmetic wraps; the touch stamps tick+1, so a tick-0 touch reads 0. */
int lk_scrim_alpha(const lk_core *c) {
  uint32_t age;
  if (c == 0 || c->scrim_touch == 0u) return 0;
  age = (c->tick + 1u) - c->scrim_touch;
  if (age >= (uint32_t)LK_SCRIM_IDLE_TICKS) return 0;
  if (age <= 3u) return (int)((age + 1u) * 32u); /* fade in */
  if (age > (uint32_t)(LK_SCRIM_IDLE_TICKS - 32))
    return (int)(128u * ((uint32_t)LK_SCRIM_IDLE_TICKS - age) / 32u);
  return LK_SCRIM_MAX;
}

void lk_layout_scrim(lk_core *c) {
  int a;
  lk_rgba ink;
  if (c == 0) return;
  a = lk_scrim_alpha(c);
  if (a <= 0) return;
  ink.r = 0u;
  ink.g = 0u;
  ink.b = 0u;
  ink.a = (uint8_t)a;
  /* The central medallion only, never the whole screen: r88 at (120,120),
   * BROWSE's r64 CoverFlow centre. One disc, dimming exactly its own art. */
  if (c->screen == (uint8_t)LK_SCREEN_BROWSE) {
    (void)lk_fill(c, ink);
    (void)lk_circle(c, (int16_t)LK_COVERFLOW_CX, (int16_t)LK_COVERFLOW_CY,
                    (uint16_t)LK_COVERFLOW_CENTER_R);
  } else {
    (void)lk_fill(c, ink);
    (void)lk_circle(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                    (uint16_t)LK_MEDALLION_R);
  }
  (void)lk_sketch_flush(c);
}

/* One token at `alpha`, read from the registry row; a local reader rather than
 * an exported renderer internal. Two readers, ONE palette row. */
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

/* 4/5: the 13x3 back bar at 12 o'clock on non-HOME screens, called at its old
 * position so it cannot reorder two overlapping strokes. */
void lk_layout_bezel(lk_core *c) {
  const int CX = LK_RADIAL_CX;
  const int CY = LK_RADIAL_CY;
  const int R_ARC = LK_RADIAL_BEZEL_OUT - 1; /* 117 */
  if (c == 0) return;
  if (c->screen != (uint8_t)LK_SCREEN_HOME) {
    const int x = CX - 6;
    const int y = CY - (R_ARC + 1);
    const lk_rgba bar = tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA);
    (void)lk_fill(c, bar); /* one FILL pen for three boxes */
    (void)lk_box(c, (int16_t)x, (int16_t)y, 13u, 1u);
    (void)lk_box(c, (int16_t)x, (int16_t)(y + 1), 13u, 1u);
    (void)lk_box(c, (int16_t)x, (int16_t)(y + 2), 13u, 1u);
  }
}

/* 5/5: the status line's free arc per screen. Refusal and hint ride the band
 * tangentially; media time is upright at (CX, CY + 50). */
int32_t lk_status_arc_bam(const lk_core *c) {
  if (c != 0 && c->screen == (uint8_t)LK_SCREEN_HOME)
    return (int32_t)LK_STATUS_HOME_BAM;
  if (c != 0 && c->screen == (uint8_t)LK_SCREEN_PLAYING)
    return (int32_t)LK_STATUS_PLAYING_BAM;
  return (int32_t)LK_STATUS_BOTTOM_BAM;
}

int lk_status_refusal_centre(const lk_core *c) {
  if (c == 0) return 0;
  return c->screen == (uint8_t)LK_SCREEN_HOME ||
         c->screen == (uint8_t)LK_SCREEN_PLAYING;
}

void lk_layer_ind(lk_core *c) {
  /* A DISC panel means a 2 px RING at r 116..117; the line rides the free arc.
   * Always available by owner directive 2026-11-01. */
  const int CX = LK_RADIAL_CX;
  const int CY = LK_RADIAL_CY;
  const int R_ARC = LK_RADIAL_BEZEL_OUT - 1; /* 117 */
  const int ARC_T = 2;
  const int32_t SLOT = (int32_t)LK_RADIAL_SLOT_BAM; /* 12 o'clock, y-down */
  int32_t span;
  int pct = 0;
  int charging = 0;
  int known;

  if (c == 0) return;
  if (c->reg.layers[3].visible == 0) return;

  /* Refusal replaces the time; the hold hint outranks it; time is last. */
  if (c->reason_ticks > 0u && c->reason != (uint8_t)LK_REASON_NONE) {
    const char *why = lk_reason_text((int)c->reason);
    int len = 0;
    int px, py;
    uint16_t ang = 0;
    lk_text_style_t st;
    while (why[len] != '\0' && len < 31) len += 1;
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_CENTRE;
    st.flags = 0;
    if (lk_status_refusal_centre(c) != 0) {
      (void)lk_text_draw_styled(c, CX, CY + 22, why, len,
                                LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, 0,
                                (uint8_t)LK_TOKEN_TEXT, &st);
    } else {
      lk_status_band_pen(lk_status_arc_bam(c),
                         LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, &px, &py, &ang);
      (void)lk_text_draw_styled(c, px, py, why, len,
                                LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, ang,
                                (uint8_t)LK_TOKEN_TEXT, &st);
    }
  } else if (c->hint_ticks > 0u) {
    /* "BACK HIGH": all glyphs are in the fixture's A..P + space set. */
    static const char k_hint[] = "BACK HIGH";
    int px, py;
    uint16_t ang = 0;
    lk_text_style_t st;
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_CENTRE;
    st.flags = 0;
    lk_status_band_pen(lk_status_arc_bam(c),
                       LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, &px, &py, &ang);
    (void)lk_text_draw_styled(c, px, py, k_hint, 9,
                              LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, ang,
                              (uint8_t)LK_TOKEN_TEXT, &st);
  } else if (c->cover_src == 0) {
    /* The ONE time, hand-rolled (no libc): elapsed MM:SS / total MM:SS,
     * `--:--` when unknown, minutes saturated at 99, upright at (120,170),
     * 11 px CENTRE, never the polar pen. A cover suppresses it. */
    char buf[16];
    int elapsed = lk_media_position(c);
    int total = lk_media_duration(c);
    int n = 0;
    int part;
    lk_text_style_t st;
    for (part = 0; part < 2; part++) {
      int secs = part == 0 ? elapsed : total;
      if (part == 1 && total < 0) {
        buf[n++] = '-';
        buf[n++] = '-';
        buf[n++] = ':';
        buf[n++] = '-';
        buf[n++] = '-';
      } else {
        int mm = secs / 60;
        int ss = secs % 60;
        if (mm > 99) mm = 99;
        if (mm < 0) mm = 0;
        if (ss < 0) ss = 0;
        if (mm >= 10) buf[n++] = (char)('0' + (mm / 10) % 10);
        buf[n++] = (char)('0' + mm % 10);
        buf[n++] = ':';
        buf[n++] = (char)('0' + (ss / 10) % 10);
        buf[n++] = (char)('0' + ss % 10);
      }
      if (part == 0) buf[n++] = '/';
    }
    buf[n] = '\0';
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_CENTRE;
    st.flags = 0;
    (void)lk_text_draw_styled(c, CX, CY + 50, buf, n, 11, 0,
                              (uint8_t)LK_TOKEN_TEXT, &st);
  }

  /* Play-state pip: one 5x5 box in the hub, except on PLAYING (its glyph). */
  if (c->playing != 0 && c->screen != (uint8_t)LK_SCREEN_PLAYING) {
    (void)lk_fill(c, tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA));
    (void)lk_box(c, (int16_t)(CX - 22), (int16_t)(CY + 19), 5u, 5u);
  }

  /* Battery: only where the row declares an arc; unknown draws nothing and is
   * pixel-identical to a known 0%. Painted under the value ring. The arc sweeps
   * from SLOT to SLOT-span ascending, i.e. a 270 deg sweep when full. */
  known = lk_battery(c, &pct, &charging);
  if (lk_screen_declares_arc(c) == 0) {
    /* LK_ARC_NONE: time and pip only. */
  } else if (known != 0) {
    span = (int32_t)((int64_t)LK_TURN * (int64_t)pct) / (100 * 4);
    (void)lk_stroke(c, tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA),
                    (uint8_t)ARC_T);
    (void)lk_arc(c, (int16_t)CX, (int16_t)CY, (uint16_t)R_ARC,
                 (uint16_t)(SLOT - span), (uint16_t)SLOT);
    if (charging != 0) {
      /* The frame's one colour-bearing line, with no alpha on the wire. */
      (void)lk_line(c, (int16_t)(CX - 3), (int16_t)(CY - (R_ARC - 2)),
                    (int16_t)CX, (int16_t)(CY - (R_ARC + 1)), 1u,
                    tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA));
    }
  }

  /* Context parameter: the row's value, clockwise from 12 o'clock; 255 closes
   * the ring, so clamp a whole turn by one BAM to avoid a zero-span wrap. */
  {
    int param = lk_screen_arc_value(c);
    if (param > 0) {
      span = (int32_t)((int64_t)LK_TURN * (int64_t)param) / 255;
      if (span >= (int32_t)LK_TURN) span = (int32_t)LK_TURN - 1;
      (void)lk_stroke(c, tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA),
                      (uint8_t)ARC_T);
      (void)lk_arc(c, (int16_t)CX, (int16_t)CY, (uint16_t)R_ARC,
                   (uint16_t)SLOT, (uint16_t)(SLOT + span));
    }
  }

  /* The bezel stays last, above both arcs. Closing the segment executes these
   * ops where the canvas calls they replaced did (empty segments do not run). */
  lk_layout_bezel(c);
  (void)lk_sketch_flush(c);
}
