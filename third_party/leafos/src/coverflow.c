/* coverflow.c — BROWSE's carousel paint (leafos_coverflow.h).
 *
 * The gist's CoverFlowFlowLayout, quantized to integers: side covers at
 * offsets +-1..+-5 with a table-driven scale/tilt/offset falloff (no log,
 * no float — five rows, because the panel has room for five peeks behind
 * a 128 px centre), drawn far -> near so nearer covers paint over the
 * ones behind them (the gist's zIndex: closer to the centre is on top),
 * the centre drawn LAST so it covers the inner edges of the side covers
 * it overlaps. The centred index is the cursor reduced mod count (the
 * gist's snappedToIndex: rawIndex % count), and every side index wraps
 * the same way, so the catalogue reads as an infinite strip — the gist
 * duplicates the collection 100x to get the same sight; a modulo is the
 * same fact without the array.
 *
 * The centre is the medallion (lk_pack_draw_medallion) when the centred
 * release's snapshot is ready; otherwise the 52 px TILE alone at the
 * centre — placeholder ink, tile art over it when the release has one, the
 * SELECTION frame, the folded-title caption. The side covers are TILE
 * art peeks: lk_pack_art fills the scratch below (one 52x52 RGB444 tile,
 * pack.c's scratch discipline — a buffer, never state, filled immediately
 * before the draw that reads it) and lk_image_draw scales it into the
 * table's rect at the table's opacity. A release with no tile art (or no
 * pack at all) draws its placeholder rect instead: no art is a value,
 * not a blank.
 *
 * One shadow ellipse under the centre (the gist's `.shadow`), drawn
 * before the centre, inside the aperture. It is the ground role, not a
 * fourth colour. Each cover additionally casts a real FLOOR REFLECTION
 * below it (lk_image_draw_reflect, LK_COVERFLOW_REFLECT_H tall): the same
 * raster flipped top-to-bottom with a linear alpha fade to 0, so the
 * carousel sits ON a surface instead of floating over the wash. Side
 * reflections trail their covers (drawn far -> near with them, so a
 * nearer cover occludes a farther reflection); the centre's reflection
 * is the medallion footprint or the centre tile, drawn last.
 *
 * Integer only, no heap, no float, no RNG, no clock. Writes no model
 * state; the only per-frame work is per-cover rect paint.
 */
#include "leafos_coverflow.h"

#include "leafos_core.h"
#include "leafos_image.h"

/* The one tile scratch: one 52x52 RGB444 TILE, 2 B/px. A module buffer, not
 * state (pack.c's g_art is the same animal): lk_pack_art fills it
 * immediately before the lk_image_draw that reads it, it is never read
 * after a refusal, and no entry point returns a pointer into it. */
static uint8_t g_cover_art[2u * 52u * 52u];

_Static_assert(sizeof(g_cover_art) ==
                   (size_t)(2u * (unsigned)LK_BROWSE_TILE_PX *
                            (unsigned)LK_BROWSE_TILE_PX),
               "g_cover_art is exactly one tile");

/* ── the falloff table ───────────────────────────────────────────────────
 *
 * One row per |dist| (1..5): drawn size, outer-edge (absolute panel px),
 * vertical rise, opacity. The X is anchored at the outer edge (mirrored
 * for the left) so the visible sliver is what sticks out past the nearer
 * cover's edge: right edges 195 / 206 / 217 / 228 / 240 give slivers of
 * 11 / 11 / 11 / 11 / 12 px (the centre's edge is 184; 11+11+11+11+12 is
 * the 56 px strip a 128 centre leaves beside itself on a 240 panel). A
 * row's left edge steps outward too — nearer covers are wider, so each
 * row's far sliver is the only part of it the nearer cover in front of it
 * does not paint over (draw order is far -> near). Width shrinks faster
 * than height, which is the tilt: w/h = 0.85, 0.76, 0.70, 0.65, 0.61.
 * Height centres on the panel centre, rising 4 px a step toward the
 * horizon. */
static const struct {
  int32_t right_edge; /* absolute panel px: the cover's outer edge */
  int32_t w;
  int32_t h;
  int32_t rise;   /* -(this) px above the panel centre (toward the horizon) */
  int32_t alpha;  /* draw opacity, 0..255 */
} k_cf_geom[LK_COVERFLOW_SIDE_MAX] = {
    {195, 44, 52, 0, 210},  /* dist 1: the inner peek, sliver 11 px */
    {206, 35, 46, 4, 180},  /* dist 2: sliver 11 px (206 - 195) */
    {217, 28, 40, 8, 150},  /* dist 3: sliver 11 px (217 - 206) */
    {228, 22, 34, 12, 120}, /* dist 4: sliver 11 px (228 - 217) */
    {240, 17, 28, 16, 90},  /* dist 5: sliver 12 px, the panel edge */
};

int32_t lk_coverflow_wrap(int32_t index, int32_t count) {
  int64_t v;
  if (count <= 0)
    return -1;
  v = (int64_t)index % (int64_t)count;
  if (v < 0)
    v += (int64_t)count;
  return (int32_t)v;
}

int32_t lk_coverflow_index_at(int32_t cursor, int32_t offset, int32_t count) {
  return lk_coverflow_wrap(cursor + offset, count);
}

int lk_coverflow_cover_geom(int32_t dist, int32_t *w, int32_t *h,
                            int32_t *xoff, int32_t *yoff, int32_t *alpha) {
  int32_t a;
  const int32_t dir = dist < 0 ? -1 : 1;
  if (dist == 0)
    return 0;
  a = dist < 0 ? -dist : dist;
  if (a < 1 || a > (int32_t)LK_COVERFLOW_SIDE_MAX)
    return 0;
  if (w != 0)
    *w = k_cf_geom[a - 1].w;
  if (h != 0)
    *h = k_cf_geom[a - 1].h;
  if (xoff != 0) {
    /* Centre offset from the panel centre: the outer edge (absolute panel
     * px, from the table) minus half the width, mirrored for the left. */
    const int32_t edge_off = dir * (k_cf_geom[a - 1].right_edge - LK_COVERFLOW_CX);
    *xoff = edge_off - dir * (k_cf_geom[a - 1].w / 2);
  }
  if (yoff != 0)
    *yoff = -k_cf_geom[a - 1].rise;
  if (alpha != 0)
    *alpha = k_cf_geom[a - 1].alpha;
  return 1;
}

int lk_coverflow_offset_at(int px, int py, int32_t *offset_out) {
  int32_t dist;
  const int dx = px - LK_COVERFLOW_CX;
  const int dy = py - LK_COVERFLOW_CY;
  /* The centre circle first: inside the medallion is the centred cover.
   * The corners of the 128 square are not a cover (the medallion is a
   * circle) — and the shadow below it is not one either. */
  if (dx * dx + dy * dy <= LK_COVERFLOW_CENTER_R * LK_COVERFLOW_CENTER_R) {
    if (offset_out != 0)
      *offset_out = 0;
    return 1;
  }
  for (dist = 1; dist <= (int32_t)LK_COVERFLOW_SIDE_MAX; dist++) {
    int32_t w, h, xo, yo, al;
    int32_t x, y;
    (void)al;
    /* The same table the draw reads, so the tap rect and the paint rect
     * cannot disagree (one fact, two callers). */
    if (lk_coverflow_cover_geom(dist, &w, &h, &xo, &yo, 0) == 0)
      continue;
    x = LK_COVERFLOW_CX + xo - w / 2;
    y = LK_COVERFLOW_CY + yo - h / 2;
    if (px >= x && px < x + w && py >= y && py < y + h) {
      if (offset_out != 0)
        *offset_out = dist;
      return 1;
    }
    if (lk_coverflow_cover_geom(-dist, &w, &h, &xo, &yo, 0) == 0)
      continue;
    x = LK_COVERFLOW_CX + xo - w / 2;
    y = LK_COVERFLOW_CY + yo - h / 2;
    if (px >= x && px < x + w && py >= y && py < y + h) {
      if (offset_out != 0)
        *offset_out = -dist;
      return 1;
    }
  }
  return 0;
}

/* One tile's ink — the same two-ink discipline the grid kept (SELECTION
 * token for the cursor cover, dimmed for the rest). k_cf_geom's alpha
 * feathers the side covers down on top of this: a far cover is dimmed ink
 * AND dimmer paint. */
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

/* The caption byte budget (moved verbatim from browse.c's grid cell): the
 * label-small advance at the Book's ~0.53 em lowercase ratio, rounded
 * down so the last glyph cannot cross the tile edge. */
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
  c_rect(&c->cc, x + 1, y + 1, inner, inner,
         lk_cpaint_solid(cover_ink(c, is_cursor)));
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
      lk_rgba sel = cover_ink(c, 1);
      c_rect_outline(&c->cc, x, y, (int)LK_BROWSE_TILE_PX,
                     (int)LK_BROWSE_TILE_PX, 1, lk_cpaint_solid(sel));
    }
    {
      lk_rgba ground;
      ground.r = c->reg.tokens.bg_r;
      ground.g = c->reg.tokens.bg_g;
      ground.b = c->reg.tokens.bg_b;
      ground.a = (uint8_t)LEAFOS_STYLE_GROUND_ALPHA;
      c_rect(&c->cc, x + 1, y + (int)LK_BROWSE_TILE_PX - 16, inner, 15,
             lk_cpaint_solid(ground));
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
  c_rect(&c->cc, x, y, (int)w, (int)h,
         lk_cpaint_solid(cover_ink(c, 0)));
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
  c_ellipse(&c->cc, LK_COVERFLOW_CX, 191, 62, 7,
            lk_cpaint_solid(cover_ink(c, 0)));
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
