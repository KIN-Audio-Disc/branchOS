/* frame_proof.c — HOST-ONLY frame proof, not a sketch path in the product.
 *
 * The six C pages were retired after the AS World cutover. Their painting
 * bodies are kept here, out of the shipped core, for one reason only: the
 * committed C-frame gates must stay byte-identical — no pixel re-baseline.
 * CMake adds this unit to the host core only; the wasm/device core compiles
 * no page painter and lk_draw refuses a C frame. The model these painters
 * read lives in state.c and is shared with the product path.
 */
#include "leafos_core.h"
#include "leafos_browse.h"
#include "leafos_coverflow.h"
#include "leafos_user.h"
#include "leafos_sketch.h"
#include "leafos_math.h"
#include "../radial.h"
#include "layout.h"
#include "../kin_icons.h"
#include "kestrel/kestrel.h"
#include "views.h"


/* ── retired browse painter ───────────────────────────────────── */
static uint8_t g_cover_art[2u * 52u * 52u];

_Static_assert(sizeof(g_cover_art) ==
                   (size_t)(2u * (unsigned)LK_BROWSE_TILE_PX *
                            (unsigned)LK_BROWSE_TILE_PX),
               "g_cover_art is exactly one tile");

/* The coverfall geometry lives in src/screens/state.c with the cursor model;
 * this host-only proof file only replays painters and owns no duplicate table. */

/* ── retired browse painter ───────────────────────────────────── */
static lk_rgba cover_ink(const lk_core *c, int is_cursor) {
  lk_rgba o;
  if (is_cursor) {
    o.a = LEAFOS_STYLE_ACCENT_ALPHA;
  } else {
    o.a = (uint8_t)LEAFOS_STYLE_ACCENT_DIM_ALPHA;
  }
  o.r = c->reg.tokens.ac_r;
  o.g = c->reg.tokens.ac_g;
  o.b = c->reg.tokens.ac_b;
  return o;
}

#define LK_COVERFLOW_CAPTION_MARGIN_PX 4

/* The caption byte budget: the label-small advance at the Book's ~0.53 em
 * lowercase ratio, rounded down so the last glyph cannot cross the tile edge. */
static int caption_bytes(int em_px, int width_px) {
  int adv;
  if (em_px <= 0)
    return 0;
  adv = (em_px * 53 + 99) / 100;
  if (adv <= 0)
    return 0;
  return width_px / adv;
}

/* The centre tile (the fallback when the centred release has no
 * medallion): the grid's single 52 px tile, alone at the centre —
 * placeholder first (it is the base a release with no art falls back to),
 * tile art over it, the SELECTION frame so the accent still says where
 * the finger is, the folded-title caption, and the tile's vertical
 * reflection on the floor (LK_COVERFLOW_REFLECT_H tall, fading to 0).
 * Unmounted, the crate identity handle stands where the caption stood. */
static void center_tile(lk_core *c, int32_t idx, int is_cursor) {
  const int x = LK_COVERFLOW_CX - (int)LK_BROWSE_TILE_PX / 2;
  const int y = LK_COVERFLOW_CY - (int)LK_BROWSE_TILE_PX / 2;
  const int inner = (int)LK_BROWSE_TILE_PX - 2;
  lk_chrome_rect(c, x + 1, y + 1, inner, inner, cover_ink(c, is_cursor));
  if (lk_pack_mounted(c) != 0) {
    uint8_t title[LK_PACK_TITLE_MAX];
    uint32_t tlen = 0;
    int em = LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX;
    int room;
    int i;
    (void)lk_pack_draw_tile(c, idx, x, y);
    {
      uint16_t aw = 0;
      uint16_t ah = 0;
      uint16_t fmt = 0;
      if (lk_pack_art(c, idx, LK_PACK_ART_TILE, g_cover_art,
                      sizeof(g_cover_art), &aw, &ah, &fmt) == LK_PACK_OK &&
          aw > 0 && ah > 0) {
        lk_image img = lk_image_new(g_cover_art, (int)aw, (int)ah,
                                    (uint8_t)LK_FMT_RGB444, 0);
        (void)lk_image_draw_reflect(c, img, x, y + (int)LK_BROWSE_TILE_PX,
                                    (int)LK_BROWSE_TILE_PX,
                                    LK_COVERFLOW_REFLECT_H, 255);
      }
    }
    if (is_cursor) {
      lk_chrome_rect_outline(c, x, y, (int)LK_BROWSE_TILE_PX,
                             (int)LK_BROWSE_TILE_PX, 1, cover_ink(c, 1));
    }
    {
      lk_rgba ground;
      ground.r = c->reg.tokens.bg_r;
      ground.g = c->reg.tokens.bg_g;
      ground.b = c->reg.tokens.bg_b;
      ground.a = (uint8_t)LEAFOS_STYLE_GROUND_ALPHA;
      lk_chrome_rect(c, x + 1, y + (int)LK_BROWSE_TILE_PX - 16, inner, 15,
                     ground);
    }
    room = caption_bytes(em, (int)LK_BROWSE_TILE_PX - 2 * LK_COVERFLOW_CAPTION_MARGIN_PX);
    if (lk_pack_release_title(c, idx, title, sizeof(title), &tlen) ==
        LK_PACK_OK) {
      lk_text_style_t st;
      int n = (int)tlen;
      if (n > room)
        n = room;
      while (n > 0 && title[n - 1] == (uint8_t)' ')
        n--;
      for (i = 0; i < n; i++) {
        char ch = (char)title[i];
        if ((unsigned char)ch < 0x20u || (unsigned char)ch > 0x7Eu)
          n = i;
      }
      st.tracking_q8 = 0;
      st.word_q8 = 0;
      st.align = LK_TEXT_ALIGN_LEFT;
      st.flags = 0;
      if (n > 0)
        (void)lk_text_draw_styled(c, x + LK_COVERFLOW_CAPTION_MARGIN_PX,
                                  y + (int)LK_BROWSE_TILE_PX - 5,
                                  (const char *)title, n, em, 0,
                                  (uint8_t)LK_TOKEN_TEXT, &st);
    }
  } else {
    /* The unmounted centre: the crate identity handle, TEXT ink. The
     * index is a wrapped catalogue row, so it names the centred crate
     * row (the same row the grid labelled). */
    const char *id = c->reg.crate.ids[idx];
    int len = 0;
    lk_text_style_t st;
    while (len < LK_ARTID_LEN && id[len] != '\0')
      len += 1;
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_LEFT;
    st.flags = 0;
    (void)lk_text_draw_styled(c, x + 6, y + 32, id, len,
                              LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, 0,
                              (uint8_t)LK_TOKEN_TEXT, &st);
  }
}

/* One side cover at `dist` (+-1..+-5): the TILE art scaled into the
 * table's rect at the table's opacity, then its vertical reflection on the
 * floor below it (lk_image_draw_reflect, LK_COVERFLOW_REFLECT_H tall,
 * fading 255->0, clipped to the panel). No tile art (or no pack) draws
 * the placeholder rect instead — dim ink, and no caption: at 17-44 px a
 * caption is a smear, and the centre already names the catalogue. A
 * placeholder draws no reflection: there is no raster to flip. */
static void side_cover(lk_core *c, int32_t idx, int32_t dist) {
  int32_t w, h, xo, yo, alpha;
  int x, y;
  if (lk_coverflow_cover_geom(dist, &w, &h, &xo, &yo, &alpha) == 0)
    return;
  x = LK_COVERFLOW_CX + (int)xo - (int)w / 2;
  y = LK_COVERFLOW_CY + (int)yo - (int)h / 2;
  if (lk_pack_mounted(c) != 0) {
    uint16_t aw = 0;
    uint16_t ah = 0;
    uint16_t fmt = 0;
    if (lk_pack_art(c, idx, LK_PACK_ART_TILE, g_cover_art,
                    sizeof(g_cover_art), &aw, &ah, &fmt) == LK_PACK_OK &&
        aw > 0 && ah > 0) {
      lk_image img = lk_image_new(g_cover_art, (int)aw, (int)ah,
                                  (uint8_t)LK_FMT_RGB444, 0);
      if (lk_image_draw(c, img, x, y, (int)w, (int)h, (int)alpha) >= 0) {
        const int rh = (int)h < LK_COVERFLOW_REFLECT_H ? (int)h
                                                       : LK_COVERFLOW_REFLECT_H;
        (void)lk_image_draw_reflect(c, img, x, y + (int)h, (int)w, rh,
                                    (int)alpha);
        return;
      }
    }
  }
  lk_chrome_rect(c, x, y, (int)w, (int)h, cover_ink(c, 0));
}

void lk_coverflow_draw(lk_core *c) {
  int32_t n;
  int32_t cursor;
  int32_t a;
  int32_t dir;
  if (c == 0)
    return;
  /* The item source: the mounted catalog's release list when there is one
   * (the carousel enumerates RELEASES), else the crate. */
  n = lk_pack_mounted(c) ? lk_pack_release_count(c)
                         : (int32_t)c->reg.crate.count;
  if (n <= 0)
    return; /* no items: the wash is the honest frame */
  cursor = lk_browse_cursor(&c->browse);
  /* Sides far -> near (the gist's zIndex: closer to the centre is on
   * top), so a nearer cover paints over the edges of the farther ones
   * behind it. Every index wraps mod n: the same release is drawn again
   * past the end, which is the gist's duplication without the array. */
  for (a = (int32_t)LK_COVERFLOW_SIDE_MAX; a >= 1; a--) {
    for (dir = -1; dir <= 1; dir += 2) {
      const int32_t idx = lk_coverflow_index_at(cursor, dir * a, n);
      if (idx < 0)
        continue;
      if (lk_browse_visible(&c->browse, idx, n, 0u) == 0)
        continue; /* filtered out: an honest hole, not a cover */
      side_cover(c, idx, dir * a);
    }
  }
  /* The shadow under the centre: in the DIM accent ink (a ground fill
   * would be the wash itself, an invisible ellipse), before the centre,
   * so the centre covers its top. Centred (120, 191), rx 62, ry 7: below
   * the 128 circle's bottom edge (184) and inside the aperture. */
  lk_chrome_ellipse(c, LK_COVERFLOW_CX, 191, 62, 7, cover_ink(c, 0));
  /* The centre LAST (the gist's closest-on-top): the medallion when the
   * centred release's snapshot is ready, else the tile — each with its
   * vertical reflection on the floor below it (the tile's in center_tile;
   * the medallion's here, from the centred release's TILE art squashed
   * into the medallion's footprint: lk_pack_art's tile is the same art at
   * 52x52, and the medallion rotates, so an exact mirror of the disc
   * would be a lie about which way it faces). */
  {
    const int32_t centred = lk_coverflow_index_at(cursor, 0, n);
    if (lk_pack_mounted(c) != 0 && centred >= 0 &&
        lk_pack_draw_medallion(c, LK_COVERFLOW_CX, LK_COVERFLOW_CY,
                               LK_COVERFLOW_CENTER_R) != 0) {
      /* the medallion paints nothing of its own caption: the 128 circle
       * is the cover, whole. Its reflection is the circle's footprint,
       * mirrored (image.c's medallion-reflection clip) and faded. */
      uint16_t aw = 0;
      uint16_t ah = 0;
      uint16_t fmt = 0;
      if (lk_pack_art(c, centred, LK_PACK_ART_TILE, g_cover_art,
                      sizeof(g_cover_art), &aw, &ah, &fmt) == LK_PACK_OK &&
          aw > 0 && ah > 0) {
        lk_image img = lk_image_new(g_cover_art, (int)aw, (int)ah,
                                    (uint8_t)LK_FMT_RGB444, 0);
        (void)lk_image_draw_reflect(c, img, LK_COVERFLOW_CX - LK_COVERFLOW_CENTER_R,
                                    LK_COVERFLOW_CY + LK_COVERFLOW_CENTER_R,
                                    LK_COVERFLOW_CENTER_D,
                                    LK_COVERFLOW_REFLECT_H,
                                    LK_COVERFLOW_REFLECT_ALPHA);
      }
    } else if (centred >= 0 &&
               lk_browse_visible(&c->browse, centred, n, 0u) != 0) {
      center_tile(c, centred, 1);
    }
  }
}

/* The exported face. The carousel's geometry and tile art live above, in
 * this page; the exported name is unchanged — the host can still call it —
 * and its picture is the one the frame below asks for. */
void lk_browse_draw(lk_core *c) {
  lk_coverflow_draw(c);
}

void lk_browse_page_draw(lk_core *c) {
  int face_on;
  if (c == 0)
    return;
  /* The two gates lk_layer_menu applied, in its order: the menu layer's
   * visibility, then the polar-menu switch. */
  face_on = c->reg.layers[2].visible != 0 && c->menu_polar != 0;

  lk_layout_wash(c);
  lk_layout_cover(c);

  if (face_on)
    lk_browse_draw(c);

  lk_layout_scrim(c);

  lk_layer_ind(c);
}

/* ── retired history painter ───────────────────────────────────── */
#define HI_ROW_TOP 48
#define HI_ROW_STEP 30
#define HI_ROWS_SHOWN 4
#define HI_RULE_X0 26
#define HI_RULE_X1 214
#define HI_STAMP_X 32
#define HI_BAR_X 20

/* The cursor mark's ink: the SELECTION token at full alpha, read from the ONE
 * registry row (browse.c's tile_ink is the same four lines — there is still one
 * palette, and no renderer copies it into a constant). */

/* ── retired history painter ───────────────────────────────────── */
static lk_rgba hi_sel_ink(const lk_core *c) {
  lk_rgba o;
  o.r = c->reg.tokens.ac_r;
  o.g = c->reg.tokens.ac_g;
  o.b = c->reg.tokens.ac_b;
  o.a = (uint8_t)LEAFOS_STYLE_ACCENT_ALPHA;
  return o;
}

static void hi_text(lk_core *c, int x, int baseline, const char *s, int32_t len,
                    int em, int align, uint8_t slot) {
  lk_text_style_t st;
  if (len <= 0)
    return;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = (uint8_t)align;
  st.flags = 0;
  (void)lk_text_draw_styled(c, x, baseline, s, (int)len, em, 0, slot, &st);
}

/* "R<id>T<n>" — the entry handle the user image stores (a reference, not a
 * title: the wire has no title for an entry, leafos_user.h). */
static int32_t entry_text(const lk_user_entry_t *e, char *out, int32_t cap) {
  char digits[11];
  int32_t n = 0, k;
  uint32_t v;
  if (out == 0 || cap < 6)
    return 0;
  out[n++] = 'R';
  v = e->release_id;
  k = 0;
  if (v == 0u)
    digits[k++] = '0';
  while (v > 0u && k < (int32_t)sizeof(digits)) {
    digits[k++] = (char)('0' + (int)(v % 10u));
    v /= 10u;
  }
  while (k > 0 && n < cap - 4)
    out[n++] = digits[--k];
  out[n++] = 'T';
  v = e->track_no;
  k = 0;
  if (v == 0u)
    digits[k++] = '0';
  while (v > 0u && k < (int32_t)sizeof(digits)) {
    digits[k++] = (char)('0' + (int)(v % 10u));
    v /= 10u;
  }
  while (k > 0 && n < cap - 1)
    out[n++] = digits[--k];
  out[n] = '\0';
  return n;
}

/* ── retired history painter ───────────────────────────────────── */
void lk_history_draw(lk_core *c) {
  int32_t rows, cursor, first, i;
  lk_rgba rule_ink;
  if (c == 0)
    return;
  rows = lk_history_rows(c);
  cursor = lk_history_cursor(c);
  hi_text(c, 59, 30, "HISTORY", 7, (int)LEAFOS_STYLE_TYPE_LABEL_EM_PX,
          (int)LK_TEXT_ALIGN_LEFT, (uint8_t)LK_TOKEN_TEXT);
  first = 0;
  if (cursor >= HI_ROWS_SHOWN)
    first = cursor - (HI_ROWS_SHOWN - 1);
  for (i = 0; i < HI_ROWS_SHOWN && first + i < rows; i++) {
    int32_t row = first + i;
    int top = HI_ROW_TOP + i * HI_ROW_STEP;
    int selected = row == cursor;
    int slot = selected ? (int)LK_TOKEN_SELECTION : (int)LK_TOKEN_TEXT;
    lk_user_session_t s;
    char stamp[17];
    int32_t slen;
    if (lk_history_get_recent(c, row, &s) != LK_USER_OK)
      continue;
    /* THE RULE between sessions. TEXT at the hairline alpha: a weight, not a
     * fourth colour. */
    rule_ink.r = c->reg.tokens.fg_r;
    rule_ink.g = c->reg.tokens.fg_g;
    rule_ink.b = c->reg.tokens.fg_b;
    rule_ink.a = (uint8_t)LEAFOS_STYLE_HAIRLINE_ALPHA;
    lk_chrome_line(c, HI_RULE_X0, top, HI_RULE_X1, top, rule_ink);
    if (selected != 0) {
      int yy;
      for (yy = 0; yy < 11; yy++)
        lk_chrome_line(c, HI_BAR_X, top + 5 + yy, HI_BAR_X + 2, top + 5 + yy,
                       hi_sel_ink(c));
    }
    slen = lk_history_stamp(&s, stamp, (int32_t)sizeof(stamp));
    hi_text(c, HI_STAMP_X, top + 12, stamp, slen,
            (int)LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, (int)LK_TEXT_ALIGN_LEFT,
            (uint8_t)slot);
    {
      char line[24];
      int32_t n = entry_text(&s.first, line, (int32_t)sizeof(line));
      if (n > 0 && n < (int32_t)sizeof(line) - 1) {
        line[n++] = '>';
        n += entry_text(&s.last, line + n, (int32_t)sizeof(line) - n);
      }
      hi_text(c, HI_RULE_X1, top + 12, line, n,
              (int)LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, (int)LK_TEXT_ALIGN_RIGHT,
              (uint8_t)slot);
    }
  }
}

/* The ROW a panel y lands on: a 30 px band per session, 14 px of it the row's
 * own (rule + stamp), so the gap between sessions is not a target. One layout.
 */

/* ── retired history painter ───────────────────────────────────── */
void lk_history_page_draw(lk_core *c) {
  int face_on;
  if (c == 0)
    return;
  /* The two gates lk_layer_menu applied, in its order: the menu layer's
   * visibility, then the polar-menu switch. */
  face_on = c->reg.layers[2].visible != 0 && c->menu_polar != 0;

  lk_layout_wash(c);
  lk_layout_cover(c);

  if (face_on)
    lk_history_draw(c);

  lk_layout_scrim(c);

  lk_layer_ind(c);
}

/* ── retired home painter ───────────────────────────────────── */
static int str_len(const char *s) {
  int n = 0;
  while (s != 0 && s[n] != '\0')
    n += 1;
  return n;
}

/* The HOME cursor readback lives in src/screens/state.c with the other model
 * verbs; this host-only proof file owns painters, not state. */

/* ── the ring's geometry, as ANGLE and THICKNESS ──────────────────────────
 * The ring is kestrel's and its boundaries are DERIVED (lk_kestrel_bounds), the
 * point a tap resolves on, so there is no second copy. A kestrel angle is CLOCK
 * BAM, an arc angle PANEL BAM:
 *     arc = clock + 270 deg  (mod one turn)   ->   clock + 49152
 * arithmetic on the table's numbers, not a second table. */
#define HOME_ARC_QUARTER_BAM ((uint16_t)((3 * (uint32_t)(LK_TURN / 4)) & 0xFFFFu))

#define HOME_RING_T                                                           \
  ((uint8_t)(LK_RADIAL_RING_OUT - LK_RADIAL_SLICE_IN + 1)) /* 116-91+1 = 26 */

/* ── THE BOUNDARY GAP IS BACK (docs/RADIAL_OS.md §10's sp_rays ornament) ───
 * A thick stroked arc spans `a0..a1` INCLUSIVE, so a wedge carried a
 * full-thickness hairline of its own ink at each boundary: six bright spokes where
 * §10 puts a 0.6-degree wash gap and a dim spike. Inset both ends by
 * LK_RADIAL_GAP_HALF_BAM (109 BAM = 0.6 deg) and draw the separators afterwards in
 * the spike ink; tests/test_home_band_parity.c measures it. */
#define HOME_GAP_HALF_BAM ((uint16_t)LK_RADIAL_GAP_HALF_BAM)

static uint16_t home_arc_angle(uint16_t clock_bam) {
  return (uint16_t)(((uint32_t)clock_bam + (uint32_t)HOME_ARC_QUARTER_BAM) &
                    0xFFFFu);
}


/* 1 when a run at panel-BAM `ang` would read upside down: the reading direction
 * points into the left half exactly when cos < 0 — an angle comparison. */
static int label_backwards(int32_t ang) {
  const int32_t a =
      (ang % (int32_t)LK_TURN + (int32_t)LK_TURN) % (int32_t)LK_TURN;
  return a > (int32_t)(LK_TURN / 4) && a < (int32_t)(3 * (LK_TURN / 4));
}

/* One sector label: tangential at the band's mid radius, flipped by half a turn
 * in the lower half, in the TABLE's vocabulary (kestrel_sector_names, lowercase).
 * Selected reads BASE on the accent, the rest TEXT. */
static int home_label(lk_core *c, int sector, int sel) {
  const char *s;
  int ax, ay, px, py, cap, em;
  int32_t ang, rs, rc;
  lk_text_style_t st;
  if (sector < 0 || sector >= (int)KESTREL_SECTOR_COUNT)
    return 0;
  s = kestrel_sector_names[sector];
  if (s == 0)
    return 0;
  em = LEAFOS_STYLE_TYPE_LABEL_EM_PX;
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  lk_kestrel_point(kestrel_sector_angles[sector], LK_RADIAL_MID_R, &ax, &ay);
  ang = (int32_t)kestrel_sector_angles[sector];
  if (label_backwards(ang) != 0)
    ang = (ang + (int32_t)(LK_TURN / 2)) % (int32_t)LK_TURN;
  /* The pen sits ON the baseline and caps sit ABOVE it, so the baseline is
   * `cap` on the glyph side of the anchor, rotated by the run angle. */
  lk_radial_sincos_q16(ang, &rs, &rc);
  px = ax - (int)lk_q16_mul(cap, rs);
  py = ay + (int)lk_q16_mul(cap, rc);
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  return lk_text_draw_shadowed(
      c, px, py, s, str_len(s), em, (uint16_t)(ang & 0xFFFF),
      (uint8_t)(sector == sel ? LK_TOKEN_BASE : LK_TOKEN_TEXT), &st,
      &c->ring_shadow);
}

/* The hub's second-purpose line: the selected sector's name, upright, em capped
 * at 14 so it fits the 92 px hub, drawn only when the art is not showing. */
static void home_hub_label(lk_core *c, int sel) {
  const char *s;
  int em, cap;
  lk_text_style_t st;
  if (c->cover_src != 0 && c->cover_stride >= LK_COLOR_W && c->cover_h > 0)
    return;
  if (sel < 0 || sel >= (int)KESTREL_SECTOR_COUNT)
    return;
  s = kestrel_sector_names[sel];
  if (s == 0)
    return;
  em = LEAFOS_STYLE_TYPE_LABEL_EM_PX;
  if (em > 14)
    em = 14;
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  (void)lk_text_draw_styled(c, LK_RADIAL_CX, LK_RADIAL_CY + cap, s,
                            str_len(s), em, 0, (uint8_t)LK_TOKEN_TEXT, &st);
}

/* ── THE RING'S TWELVE OPS: ONE function, so the parity test drives THIS ──
 * Named rather than inlined into lk_home_draw, because
 * tests/test_home_band_parity.c diffs this code against radial.c's reference walk
 * over the same model. It emits ops and nothing else. */
void lk_home_ring(lk_core *c) {
  uint16_t bounds[6];
  uint16_t edge[6];
  int sel;
  int i;

  if (c == 0)
    return;
  sel = (int)c->home_sel;
  if (sel < 0 || sel >= (int)KESTREL_SECTOR_COUNT)
    sel = 0;

  lk_kestrel_bounds(bounds);
  edge[0] = bounds[(int)KESTREL_SECTOR_COUNT - 1];
  for (i = 1; i < (int)KESTREL_SECTOR_COUNT; i++)
    edge[i] = bounds[i - 1];

  /* THE SIX SECTORS: one thick stroked arc each, in the sector's own ink, INSET
   * by the boundary gap at both ends — unsigned BAM16 on the table's numbers. */
  for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++) {
    const uint16_t a0 =
        (uint16_t)(home_arc_angle(edge[i]) + HOME_GAP_HALF_BAM);
    const uint16_t a1 = (uint16_t)(home_arc_angle(edge[(i + 1) %
                                                       (int)KESTREL_SECTOR_COUNT]) -
                                   HOME_GAP_HALF_BAM);
    (void)lk_wedge(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                   (uint16_t)LK_RADIAL_RING_OUT, HOME_RING_T, a0, a1,
                   lk_radial_sector_ink(c, i, sel, 255));
  }
  /* THE SIX SEPARATORS: ang0 == ang1 is ONE radial spoke, drawn AFTER every
   * wedge so the gap each wedge leaves is not filled by its neighbour. */
  for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++) {
    const uint16_t spoke = home_arc_angle(edge[i]);
    (void)lk_stroke(c, lk_radial_spike_ink(c, 255), HOME_RING_T);
    (void)lk_arc(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                 (uint16_t)LK_RADIAL_RING_OUT, spoke, spoke);
  }
}

/* The aperture edge carries NO outline: nothing draws in the rim. */

/* ── HOME's ONE draw: the whole picture, top to bottom ─────────────────────
 *
 *   wash -> cover (a no-op on HOME, CALLED so the sequence is the frame's) ->
 *   twelve ops (six FILLED WEDGES + six STROKED SPOKES, inset by the 0.6-degree
 *   gap, RADIAL_OS §10) -> FLUSH -> medallion -> scrim -> labels -> lk_layer_ind
 *
 * ORDER IS THE CONTRACT, NOT A PREFERENCE: the scrim dims what a touch is about
 * to change and never the labels that name it (INTERACTION.md §4c), so the flush
 * lands BEFORE lk_layout_scrim. The ring (r 91..116) and the medallion (r <= 90)
 * cannot overlap, so their order is free and stated anyway.
 *
 * A FILLED SECTOR IS A THICK STROKED ARC: one op in exact 8-bit ink where the old
 * face walked the annulus one c_point per pixel. The ink authority is radial.c's
 * two ink functions; no palette literal appears here.
 *
 * THE GATES ARE THE LAYER'S: `layers[2].visible` and `menu_polar` own the ring,
 * its labels AND the medallion. Off either, HOME is the wash and the band — the
 * two committed menu-off frames (save_roundtrip, polar_roundtrip). */
void lk_home_draw(lk_core *c) {
  int sel;
  int ring_on;
  int i;

  if (c == 0)
    return;
  sel = (int)c->home_sel;
  if (sel < 0 || sel >= (int)KESTREL_SECTOR_COUNT)
    sel = 0;
  /* The two gates the menu layer carried, kept in one place: the layer's
   * visibility and the polar-menu switch. */
  ring_on = c->reg.layers[2].visible != 0 && c->menu_polar != 0;

  lk_layout_wash(c);
  lk_layout_cover(c);

  if (ring_on) {
    /* The twelve ops, one seam: the wedges (gapped) and their separators. */
    lk_home_ring(c);
    /* Before the scrim, by the interaction contract: the ring becomes pixels
     * here, and the scrim composites OVER them. */
    (void)lk_sketch_flush(c);

    /* The one centre composer, gated with the ring as the menu face gated it. */
    (void)lk_medallion_draw(c);
  }

  lk_layout_scrim(c);

  if (ring_on) {
    home_hub_label(c, sel);
    for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++)
      (void)home_label(c, i, sel);
  }

  /* 4/5 + 5/5: the band — the unified elapsed/total time (X:XX/X:XX at the
   * band pen, 11 px CENTRE, src/screens/layout.c), pip, battery arc and the
   * value arc this row declares (LK_ARC_VOLUME). HOME paints no hub-local
   * time row of its own: the hub's time IS the band's string, the same
   * string PLAYING shows. The bezel block inside it draws nothing here (the
   * back bar belongs to the five non-HOME screens), and the page paints no second
   * value arc: the declaration owns it. */
  lk_layer_ind(c);
}

/* ── retired playing painter ───────────────────────────────────── */
/* token() is a local copy, on src/layers.c's precedent: exporting radial.c's
 * token() would put a renderer internal on the library surface for a struct
 * fill. */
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

/* ── retired playlist painter ───────────────────────────────────── */
#define PL_ROW_TOP 52
#define PL_ROW_STEP 16
#define PL_ROWS_SHOWN 6
#define PL_NAME_X 34
#define PL_COUNT_RIGHT 206
#define PL_BAR_X 22

/* ── retired playlist painter ───────────────────────────────────── */
void lk_playlist_page_draw(lk_core *c) {
  lk_rgba palette[3];
  lk_rgba bar;
  const lk_tokens *tok;
  int32_t rows, slot, cursor, first, i;
  int face_on, edit;
  uint8_t ink;

  if (c == 0)
    return;

  lk_layout_wash(c);
  lk_layout_cover(c);

  /* The three registry tokens become generic wire slots 0/1/2 in row order.
   * The bar takes the same accent as a full RGBA; alpha is dropped only by
   * palette_set, which has no alpha field. */
  tok = &c->reg.tokens;
  palette[0].r = tok->fg_r; palette[0].g = tok->fg_g; palette[0].b = tok->fg_b; palette[0].a = 255u;
  palette[1].r = tok->bg_r; palette[1].g = tok->bg_g; palette[1].b = tok->bg_b; palette[1].a = 255u;
  palette[2].r = tok->ac_r; palette[2].g = tok->ac_g; palette[2].b = tok->ac_b; palette[2].a = 255u;
  bar.r = tok->ac_r; bar.g = tok->ac_g; bar.b = tok->ac_b;
  bar.a = (uint8_t)LEAFOS_STYLE_ACCENT_ALPHA;
  (void)lk_sketch_palette_set(c, palette);

  /* The two gates the deleted menu pass applied, in its order. */
  face_on = c->reg.layers[2].visible != 0 && c->menu_polar != 0;
  if (face_on) {
    slot = lk_playlist_open_slot(c);
    edit = slot >= 0;
    rows = edit ? lk_playlist_edit_rows(c) : lk_playlist_rows(c);
    cursor = lk_playlist_cursor(c);

    first = 0;
    if (cursor >= PL_ROWS_SHOWN)
      first = cursor - (PL_ROWS_SHOWN - 1);
    for (i = 0; i < PL_ROWS_SHOWN && first + i < rows; i++) {
      int32_t row = first + i;
      int baseline = PL_ROW_TOP + i * PL_ROW_STEP;
      if (row == cursor) {
        (void)lk_fill(c, bar);
        (void)lk_box(c, PL_BAR_X, (int16_t)(baseline - 10), 3, 11);
      }
    }
  }
  /* The accent bar is a fill draw, committed before the text so the glyphs
   * sit over it. The text below opens the next segment, and palette state is
   * FRAME-scoped in gyrfalcon — a flush ends a frame — so it is declared again
   * here rather than borrowed from the bar's segment. */
  (void)lk_sketch_flush(c);

  if (face_on) {
    (void)lk_sketch_palette_set(c, palette);
    (void)lk_sketch_text_styled(c, 59, 30, 1u, LK_TEXT_ALIGN_LEFT,
                                (uint8_t)LK_TOKEN_TEXT, 0u,
                                (const uint8_t *)"PLAYLIST", 8u);
    for (i = 0; i < PL_ROWS_SHOWN && first + i < rows; i++) {
      int32_t row = first + i;
      int baseline = PL_ROW_TOP + i * PL_ROW_STEP;
      char label[24];
      int32_t len = lk_playlist_row_label(c, row, label, (int32_t)sizeof(label));
      int32_t n = lk_playlist_row_len(c, row);
      ink = (uint8_t)(row == cursor ? LK_TOKEN_SELECTION : LK_TOKEN_TEXT);

      if (len > 0 && len <= 255) {
        (void)lk_sketch_text_styled(c, PL_NAME_X, (int16_t)baseline, 1u,
                                    LK_TEXT_ALIGN_LEFT, ink, 0u,
                                    (const uint8_t *)label, (uint8_t)len);
      }
      if (n >= 0) {
        char num[8];
        char digits[8];
        int32_t k = 0, nl = 0;
        uint32_t v = (uint32_t)n;
        if (v == 0u)
          digits[k++] = '0';
        while (v > 0u && k < (int32_t)sizeof(digits)) {
          digits[k++] = (char)('0' + (v % 10u));
          v /= 10u;
        }
        while (k > 0 && nl < (int32_t)sizeof(num) - 1)
          num[nl++] = digits[--k];
        num[nl] = '\0';
        /* RIGHT is the wire's job: x is the column's right edge, never a
         * width the page measured. */
        (void)lk_sketch_text_styled(c, PL_COUNT_RIGHT, (int16_t)baseline, 1u,
                                    LK_TEXT_ALIGN_RIGHT, ink, 0u,
                                    (const uint8_t *)num, (uint8_t)nl);
      }
    }
  }

  lk_layout_scrim(c);
  lk_layer_ind(c);
}


/* ── retired settings painter ───────────────────────────────────── */
/* The stub screen's face: the one centre composer and nothing else. The medallion
 * IS the album-art surface, so a stub with a bound cover still shows the record.
 * No glyphs, ring or grid: no affordance the router does not dispatch. */
void lk_settings_menu(lk_core *c) { (void)lk_medallion_draw(c); }

/* The name line: the registry row's own name, uppercased (the table is lowercase
 * vocabulary; case is presentation), centred in the hub at the label step capped
 * at 14 — the cap the HOME hub keeps. Drawn only when the art is not showing,
 * because the composer owns those pixels. */
void lk_settings_ctrl(lk_core *c) {
  const char *src;
  char name[LK_SCREEN_NAME];
  int i, em, cap;
  lk_text_style_t st;
  if (c->screen >= c->reg.n_screens)
    return;
  if (c->cover_src != 0 && c->cover_stride >= LK_COLOR_W && c->cover_h > 0)
    return;
  src = c->reg.screens[c->screen].name;
  for (i = 0; i < (int)LK_SCREEN_NAME - 1 && src[i] != '\0'; i++) {
    char ch = src[i];
    name[i] = (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch;
  }
  name[i] = '\0';
  if (i == 0)
    return;
  em = LEAFOS_STYLE_TYPE_LABEL_EM_PX;
  if (em > 14)
    em = 14;
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  (void)lk_text_draw_styled(c, LK_RADIAL_CX, LK_RADIAL_CY + cap, name, i, em,
                            0, (uint8_t)LK_TOKEN_TEXT, &st);
}

/* SETTINGS' ONE draw, in the header's order. The two gates are the deleted
 * lk_layer_menu's and lk_layer_ctrl's — `layers[2].visible` AND `menu_polar`,
 * both required — read ONCE into one expression so the composer and the name
 * line cannot disagree about whether this frame has a face. */
void lk_settings_page_draw(lk_core *c) {
  int halves_on;
  if (c == 0)
    return;
  /* The two gates, in their order: the menu layer's visibility, then the
   * polar-menu switch. */
  halves_on = c->reg.layers[2].visible != 0 && c->menu_polar != 0;

  lk_layout_wash(c);
  lk_layout_cover(c);

  if (halves_on)
    lk_settings_menu(c); /* the composer: BELOW the scrim */

  lk_layout_scrim(c);

  if (halves_on)
    lk_settings_ctrl(c); /* the name line: ABOVE the scrim */

  lk_layer_ind(c);
}

/* The one host seam: six retired painters, chosen by the wire-visible screen
 * id. No table hook, no page dispatch; lk_draw calls this only in a host
 * build that defines LEAFOS_HOST_FRAME_PROOF. */
int lk_frame_proof_draw(lk_core *c) {
  if (c == 0)
    return 0;
  switch (c->screen) {
  case LK_SCREEN_HOME: lk_home_draw(c); break;
  case LK_SCREEN_BROWSE: lk_browse_page_draw(c); break;
  case LK_SCREEN_PLAYING: lk_playing_draw(c); break;
  case LK_SCREEN_PLAYLIST: lk_playlist_page_draw(c); break;
  case LK_SCREEN_HISTORY: lk_history_page_draw(c); break;
  case LK_SCREEN_SETTINGS: lk_settings_page_draw(c); break;
  default: return 0;
  }
  return 1;
}
