/* layout.c — the chrome every screen gets, drawn once, and the status band.
 * LEAFOS S2, docs/SCREEN.md.
 *
 * A verb here is a WHAT; the WHEN is the page's. Every argument — each verb, the
 * hoist that put it here, the band's placement policy and arc arithmetic — is
 * docs/SCREEN.md ("The chrome, verb by verb"; "The status band's placement
 * policy"). Integer only, no clock in the draw path (AGENTS.md §2). */
#include "leafos_core.h"

#include "layout.h"
#include "leafos_sketch.h" /* the band's ops + lk_sketch_flush, its seam */
#include "leafos_coverflow.h" /* LK_COVERFLOW_*: the BROWSE centre is r64 */
#include "../radial.h" /* LK_RADIAL_*, LK_STATUS_*_BAM, lk_status_band_pen */

void lk_layout_wash(lk_core *c) {
  lk_rgba bgwash;
  if (c == 0)
    return;
  /* One flat BASE rect, by directive: a gradient is not a palette entry a
   * 64-colour panel can express (LEAFOS no gradient, 2026-10-31). */
  bgwash.r = c->reg.tokens.bg_r;
  bgwash.g = c->reg.tokens.bg_g;
  bgwash.b = c->reg.tokens.bg_b;
  bgwash.a = 255;
  c_rect(&c->cc, 0, 0, 240, 240, lk_cpaint_solid(bgwash));
}

/* Which screens carry FULL-frame cover art — a committed data row, so the site
 * reads a policy instead of an id. All zeroes since v0.12.0: art reaches every
 * screen as the centre medallion (docs/SCREEN.md, "The chrome, verb by verb"). */
static const uint8_t k_screen_cover[6] = {0u, 0u, 0u, 0u, 0u, 0u};

static int screen_shows_cover(uint8_t id) {
  return (size_t)id < sizeof(k_screen_cover) && k_screen_cover[id] != 0u;
}

void lk_layout_cover(lk_core *c) {
  if (c == 0)
    return;
  /* NO canvas operation when nothing is bound or the row says no cover, so every
   * unbound frame is byte-identical to one from before cover art existed. */
  if (c->cover_src != 0 && screen_shows_cover(c->screen))
    (void)lk_cover_blit_rows(c, 0, 0, 0, c->cover_h);
}

/* The scrim's alpha curve — public, and still the reader the tests pin. Its
 * POSITION is the page's decision (INTERACTION.md §4c). Alpha 0 paints nothing. */
int lk_scrim_alpha(const lk_core *c) {
  uint32_t age;
  if (c == 0 || c->scrim_touch == 0u)
    return 0;
  /* Ticks since the touch, in the tick's own wrapping u32 arithmetic: the touch
   * stamps tick+1, so a real touch at tick 0 reads as age 0, not as "never". */
  age = (c->tick + 1u) - c->scrim_touch;
  if (age >= (uint32_t)LK_SCRIM_IDLE_TICKS)
    return 0;
  /* Fade IN over four ticks; hold; then fade OUT over the last 32. */
  if (age <= 3u)
    return (int)((age + 1u) * 32u);
  if (age > (uint32_t)(LK_SCRIM_IDLE_TICKS - 32))
    return (int)(128u * ((uint32_t)LK_SCRIM_IDLE_TICKS - age) / 32u);
  return LK_SCRIM_MAX;
}

void lk_layout_scrim(lk_core *c) {
  int a;
  lk_rgba ink;
  if (c == 0)
    return;
  a = lk_scrim_alpha(c);
  if (a <= 0)
    return;
  ink.r = 0u;
  ink.g = 0u;
  ink.b = 0u;
  ink.a = (uint8_t)a;
  /* The overlay covers the CENTRAL MEDALLION ONLY, never the whole
   * screen: one unified path for every page (each page calls this one
   * verb), one disc op. The medallion is r88 at (120,120) on every
   * screen except BROWSE, whose CoverFlow centre is the r64 circle at
   * (120,120) (leafos_coverflow.h). c_disc's lattice is the medallion's
   * own (dx*dx + dy*dy <= r*r, draw.c lk_medallion_inside), so the disc
   * and the art it dims agree to the pixel. Integer only. */
  if (c->screen == (uint8_t)LK_SCREEN_BROWSE) {
    c_disc(&c->cc, LK_COVERFLOW_CX, LK_COVERFLOW_CY, LK_COVERFLOW_CENTER_R,
           lk_cpaint_solid(ink));
  } else {
    c_disc(&c->cc, LK_RADIAL_CX, LK_RADIAL_CY, LK_MEDALLION_R,
           lk_cpaint_solid(ink));
  }
}

/* One system colour (LK_TOKEN_*) at `alpha`, read from the registry row. This
 * unit's own reader: exporting radial.c's `token()` would put a renderer internal
 * on the library surface for a four-line struct fill. Two readers, ONE row. */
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

/* The back bar: 12 o'clock, every non-HOME screen, geometry and never tint,
 * called from lk_layer_ind at its original position so its verb cannot reorder
 * two overlapping strokes. THREE ROWS because that is the bar's shape. */
void lk_layout_bezel(lk_core *c) {
  const int CX = LK_RADIAL_CX;
  const int CY = LK_RADIAL_CY;
  const int R_ARC = LK_RADIAL_BEZEL_OUT - 1; /* 117 */
  if (c == 0)
    return;
  /* ---- back control: 12 o'clock, every non-HOME screen ----
   * The visible half of lk_screen_back: one 13x3 bar on the reading slot. */
  if (c->screen != (uint8_t)LK_SCREEN_HOME) {
    const int x = CX - 6;
    const int y = CY - (R_ARC + 1);
    const lk_rgba bar = tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA);
    /* One fill state for three boxes: `pen_rect` draws in the FILL pen. */
    (void)lk_fill(c, bar);
    (void)lk_box(c, (int16_t)x, (int16_t)y, 13u, 1u);
    (void)lk_box(c, (int16_t)x, (int16_t)(y + 1), 13u, 1u);
    (void)lk_box(c, (int16_t)x, (int16_t)(y + 2), 13u, 1u);
  }
}

/* ── 5/5  STATUS BAND ───────────────────────────────────────────────────── */
/* ── The status line's free arc, per screen: the transient overlays
 * (refusal, hint) ride the item band TANGENTIALLY at the mid radius
 * (lk_status_band_pen, src/radial.c), never across the medallion. The
 * media time does not: it is upright, centred at (CX, CY + 50). */
int32_t lk_status_arc_bam(const lk_core *c) {
  if (c != 0 && c->screen == (uint8_t)LK_SCREEN_HOME)
    return (int32_t)LK_STATUS_HOME_BAM;
  if (c != 0 && c->screen == (uint8_t)LK_SCREEN_PLAYING)
    return (int32_t)LK_STATUS_PLAYING_BAM;
  return (int32_t)LK_STATUS_BOTTOM_BAM;
}

int lk_status_refusal_centre(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->screen == (uint8_t)LK_SCREEN_HOME ||
         c->screen == (uint8_t)LK_SCREEN_PLAYING;
}

void lk_layer_ind(lk_core *c) {
  /* The always-available status band (owner directive 2026-11-01). The panel is
   * a DISC, so the band is a RING at r 116..117 and its status line rides the
   * free arc rather than printing across the hub. */
  const int CX = LK_RADIAL_CX;
  const int CY = LK_RADIAL_CY;
  /* 2 px thick, IN the bezel band: thickness is a WEIGHT, not a colour. */
  const int R_ARC = LK_RADIAL_BEZEL_OUT - 1; /* 117 */
  const int ARC_T = 2;
  const int32_t SLOT = (int32_t)LK_RADIAL_SLOT_BAM; /* 12 o'clock, y-down */
  int32_t span;
  int pct = 0;
  int charging = 0;
  int known;

  if (c == 0)
    return;
  if (c->reg.layers[3].visible == 0)
    return;

  /* ---- THE STATUS LINE, by priority ---- *
   * A REFUSAL, then the HOLD HINT, then the TIME: by urgency, not preference. */
  /* ---- REFUSAL LINE: it REPLACES the time while it lives ---- *
   * On the band where there is room, in the centre where no free arc fits the
   * longest refusal: a transient over art beats an invisible one. */
  if (c->reason_ticks > 0u && c->reason != (uint8_t)LK_REASON_NONE) {
    const char *why = lk_reason_text((int)c->reason);
    int len = 0;
    int px, py;
    uint16_t ang = 0;
    lk_text_style_t st;
    while (why[len] != '\0' && len < 31)
      len += 1;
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
  }
  /* ---- BACK HINT: the 12 o'clock control, announced on the band ---- */
  else if (c->hint_ticks > 0u) {
    /* "BACK HIGH": every character is in the fixture's A..P + space set, so the
     * gate can prove this line reaches pixels. HIGH is the top bezel. */
    static const char k_hint[] = "BACK HIGH";
    int px, py;
    uint16_t ang = 0;
    lk_text_style_t st;
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_CENTRE;
    st.flags = 0;
    /* Dim: 128 alpha reads as a hint, not content — alpha is a WEIGHT, not a
     * fourth colour. */
    lk_status_band_pen(lk_status_arc_bam(c),
                       LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, &px, &py, &ang);
    (void)lk_text_draw_styled(c, px, py, k_hint, 9,
                              LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, ang,
                              (uint8_t)LK_TOKEN_TEXT, &st);
  }
  /* ---- media time: elapsed/total X:XX/X:XX, the ONE time string ---- */
  /* Suppressed wherever a cover owns the centre: the medallion IS the album, and
   * a timestamp over artwork is noise. A transient above still draws. */
  else if (c->cover_src == 0) {
    /* The unified time (docs/SCREEN.md, "The status band's placement
     * policy"): elapsed MM:SS / total MM:SS as ONE string -- `0:00/--:--`
     * at rest, `3:45/4:12` on a track -- upright (angle 0, no polar
     * rotation) at (CX, CY + 50) = (120, 170), 11 px, CENTRE, on every
     * screen. PLAYING's old bottom-right tab and the old
     * bare tick mm:ss clock are GONE: a second time row is a second clock
     * to disagree with this one. Elapsed/total, not elapsed/remaining:
     * the total is the element's own fact, the remainder is derived, and
     * elapsed/total is what PLAYING's row already printed. An UNKNOWN
     * total is `--:--`, never an invented `0:00` total. Hand-rolled,
     * integer only, no snprintf: this is firmware and the core has no
     * libc. Minutes saturate at 99, so the longest line is `99:59/99:59`
     * (11 glyphs) and the arc budget never grows with the track. */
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
        if (mm > 99)
          mm = 99;
        if (mm < 0)
          mm = 0;
        if (ss < 0)
          ss = 0;
        if (mm >= 10)
          buf[n++] = (char)('0' + (mm / 10) % 10);
        buf[n++] = (char)('0' + mm % 10);
        buf[n++] = ':';
        buf[n++] = (char)('0' + (ss / 10) % 10);
        buf[n++] = (char)('0' + ss % 10);
      }
      if (part == 0)
        buf[n++] = '/';
    }
    buf[n] = '\0';
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_CENTRE;
    st.flags = 0;
    /* 11 px is the time's own row: no type step is 11, so it stays a literal
     * pinned by style-allowlist.json. Same em and CENTRE align on every
     * screen, at the one unified position (CX, CY + 50): upright, angle 0,
     * never the polar band pen - that pen stays for the refusal/hint above. */
    (void)lk_text_draw_styled(c, CX, CY + 50, buf, n, 11, 0,
                              (uint8_t)LK_TOKEN_TEXT, &st);
  }

  /* ---- play-state: a marker in the hub ----
   * It used to be a bezel segment at 12 o'clock, which was invisible: the bezel
   * paints one tick per item at the bisectors and a two-sector ring's item 0
   * bisector IS 12 o'clock (531 px of arc, measured). PLAYING is exempt — its
   * transport state is the bottom quadrant's own glyph. */
  if (c->playing != 0 && c->screen != (uint8_t)LK_SCREEN_PLAYING) {
    /* One box in the FILL pen: `lk_fill` states the ink, `lk_box` (81) draws. */
    (void)lk_fill(c, tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA));
    (void)lk_box(c, (int16_t)(CX - 22), (int16_t)(CY + 19), 5u, 5u);
  }

  /* ---- battery: 12 o'clock counter-clockwise, a quarter turn at 100% ----
   *
   * DRAWN ONLY WHERE THE ROW DECLARES AN ARC (lk_screen_declares_arc): it shares
   * this annulus and has nowhere else to live, so a row that owns no part of the
   * ring owns none of it. It used to be unconditional and read as the phantom
   * volume arc surviving the fix.
   *
   * AN UNKNOWN LEVEL DRAWS NOTHING: a hollow placeholder asserts a reading nobody
   * has. Consequently unknown is pixel-identical to a KNOWN 0%, whose arc has a
   * zero span too (measured: HOME, no LK_EV_POWER and pct=0 hash alike).
   *
   * PAINTED FIRST, UNDER THE VALUE RING: that arc used to be capped at a half
   * turn, and now that it spans the turn the two overlap by a quarter above 75%,
   * so an overlay on top would cut a dim 90-degree notch out of a full ring. */
  known = lk_battery(c, &pct, &charging);
  if (lk_screen_declares_arc(c) == 0) {
    /* LK_ARC_NONE: time and pip only, no value arc of any kind. */
  } else if (known != 0) {
    span = (int32_t)((int64_t)LK_TURN * (int64_t)pct) / (100 * 4);
    /* A "counter-clockwise" arc is two angles in ASCENDING order: `arc` sweeps
     * forward from ang0 to ang1 (prims_ring.c), so passing (SLOT, SLOT - span)
     * draws (TURN - span) — a 270 deg sweep for a full battery, measured. */
    (void)lk_stroke(c, tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA),
                    (uint8_t)ARC_T);
    (void)lk_arc(c, (int16_t)CX, (int16_t)CY, (uint16_t)R_ARC,
                 (uint16_t)(SLOT - span), (uint16_t)SLOT);
    if (charging != 0) {
      /* Charging: one INNER stub, same token and width — a weight difference,
       * not a fourth colour. It is the frame's ONE `lk_line` (op 5), which is
       * colour-bearing with no alpha, so this is the one chrome pixel without the
       * pen's exact triple. An `arc` is not a substitute: a straight two-point
       * run, not a sweep on a ring. */
      (void)lk_line(c, (int16_t)(CX - 3), (int16_t)(CY - (R_ARC - 2)),
                    (int16_t)CX, (int16_t)(CY - (R_ARC + 1)), 1u,
                    tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA));
    }
  }

  /* ---- the CONTEXT PARAMETER: 12 o'clock clockwise, a FULL turn at full ----
   *
   * Whatever the row declares: the same gesture, the same place, a different
   * number — HOME volume, PLAYING seek, BROWSE nothing, because the grid already
   * IS the position display.
   *
   * THE SPAN IS THE RING, NOT HALF OF IT: `LK_TURN * param / 255`, so 255 closes
   * it and 128 fills exactly half. It was `/(255 * 2)`, and the ring then stopped
   * at 6 o'clock at the top of the range and could never close — nothing clipped
   * it and nothing painted over it: the divisor computed the missing half away.
   * Measured on the wasm module: volume 255 went 12 -> 6 o'clock (90.0 deg) to
   * 12 -> 12 (359.99 deg, all 24 buckets). Why, and the order it forces:
   * docs/SCREEN.md, "The status band's placement policy". */
  {
    /* THE ARC FOLLOWS THE DECLARATION through lk_screen_arc_value: it used to
     * start at `c->volume` guarded only by `param > 0`, so every LK_ARC_NONE row
     * painted it. The default is NONE, not the volume. */
    int param = lk_screen_arc_value(c);
    if (param > 0) {
      span = (int32_t)((int64_t)LK_TURN * (int64_t)param) / 255;
      /* ONE BAM LESS THAN A WHOLE TURN, so "full" is a CLOSED ring and not an
       * empty one: `arc` sweeps (ang1 - ang0) mod a turn, so SLOT + LK_TURN at
       * 255 would wrap to a span of ZERO and a full ring would disappear. */
      if (span >= (int32_t)LK_TURN)
        span = (int32_t)LK_TURN - 1;
      (void)lk_stroke(c, tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA),
                      (uint8_t)ARC_T);
      (void)lk_arc(c, (int16_t)CX, (int16_t)CY, (uint16_t)R_ARC,
                   (uint16_t)SLOT, (uint16_t)(SLOT + span));
    }
  }

  /* ---- the BEZEL (4/5), at the point it was always drawn ----
   * LAST, above both arcs, so it stays legible where the value ring starts. */
  lk_layout_bezel(c);

  /* ── THE BAND'S SEAM ────────────────────────────────────────────────────
   * Every shape above is a sketch op, so closing the segment here executes them
   * where the canvas calls they replaced did. A band with nothing to draw closes
   * and does not execute (src/sketch.c's empty-segment rule). */
  (void)lk_sketch_flush(c);
}
