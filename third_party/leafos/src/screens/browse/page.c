/* screens/browse/page.c — BROWSE's whole screen in one translation unit:
 *   the cursor model (leafos_browse.h), the CoverFlow geometry and face
 *   (leafos_coverflow.h), and the frame sequence wash -> cover -> face ->
 *   scrim -> status band.
 * The model is pure cursor arithmetic; the face is immediate canvas paint.
 * Both are defined here because they are one screen's picture, and their
 * exported names (lk_browse_*, lk_coverflow_*) keep their ABI for callers.
 * No flush is taken between the face and the scrim: the carousel opens no
 * segment. docs/SCREEN.md, "BROWSE is the third row on `draw`", owns the
 * frame order.
 */
#include "leafos_core.h"

#include "leafos_browse.h"    /* the cursor model: defined below */
#include "leafos_coverflow.h" /* the carousel contract and face: defined below */
#include "leafos_image.h"     /* the reflection blit's raster handle */
#include "../layout.h"        /* wash, cover site, scrim — called in this page's order */

/* ── the cursor model (leafos_browse.h) ────────────────────────────────
 *
 * Pure cursor arithmetic: row-major index, wrap at the row end, unbounded
 * rows, liked-only filter. The face painted below owns lk_browse_draw and
 * reads these functions (the exported name is unchanged). The carousel's
 * geometry contract (centre = cursor, sides tilted/scaled, shadow ellipse,
 * wrap mod count) is leafos_coverflow.h's; this page keeps the model and the
 * pointer rule (lk_browse_cell_at resolves a panel pixel to a carousel slot).
 *
 * Integer only, no heap, no float, no RNG, no clock. No model entry point
 * writes a pixel, only the cursor, the filter and their readback.
 */

/* LIKED is the USER IMAGE's bitset over RECORD index (leafos_user.h) since
 * v0.16.1, and this carousel's liked-only FILTER is keyed by cover. A cover
 * is a crate row — a RELEASE when a catalog is mounted — and "is this RELEASE liked"
 * is "does any of its records carry a bit", which needs the record -> cell map
 * that lives behind pica's reader (src/pack.c, docs/RADIAL_OS.md §13 gap 2).
 *
 * SO THE MASK IS 0, NOT `lk_liked_mask(c, 0)`. Feeding the image's first 32
 * RECORD bits to a function that reads each bit as a CELL would cross exactly
 * the nouns this release exists to separate, and it would not be cosmetic:
 * input.c also consults this predicate as a GUARD before entering a cell, so a
 * like on record N would decide whether RELEASE N can be opened. Zero says the
 * true thing available here — "no cell is known to be liked" — and the armed
 * filter therefore hides every cell instead of naming the wrong one. The close
 * is the same accessor as gap 2: a cell mask over the mounted catalog's
 * releases. (No include is needed for that zero: this file no longer names a
 * liked bit at all, which is the point — the store is the image's, and the
 * image says nothing about a cell.) */


void lk_browse_init(lk_browse_t *b) {
  if (b == 0)
    return;
  b->cursor = 0;
  b->filter = 0;
}

void lk_browse_move(lk_browse_t *b, int32_t dx, int32_t dy) {
  int32_t row, col;
  if (b == 0)
    return;
  if (b->cursor < 0)
    b->cursor = 0;
  row = b->cursor / (int32_t)LK_BROWSE_COLS;
  col = b->cursor % (int32_t)LK_BROWSE_COLS;
  /* Wrap at the row end, both directions: the row is a ring of
   * LK_BROWSE_COLS cells, so (2,r)+1 is (0,r) and (0,r)-1 is (2,r). */
  col = (col + dx) % (int32_t)LK_BROWSE_COLS;
  if (col < 0)
    col += (int32_t)LK_BROWSE_COLS;
  /* Rows are virtual: down is unbounded, up floors at row 0. */
  row += dy;
  if (row < 0)
    row = 0;
  b->cursor = row * (int32_t)LK_BROWSE_COLS + col;
}

/* ONE DETENT IS ONE CELL, IN ROW-MAJOR ORDER (v0.12.5, GROUNDWORK §10
 * candidate 1, wrap added for the CoverFlow's infinite strip). The wheel is
 * a ONE-AXIS control, so it walks the LINEAR index rather than an axis:
 * k + 1 is k + 1 across a row boundary, and the sum WRAPS modulo count.
 * Both halves are load-bearing and neither is cosmetic:
 *   - LINEAR, because the row-wrap above is a RING of three. Calling it with
 *     `dy = 0` (the shipped call site before this) makes the cursor orbit
 *     cells 0,1,2 forever, which is the defect this function exists to fix.
 *   - WRAPPED, because the carousel's strip is infinite (every side index
 *     is mod count, leafos_coverflow.h): a wheel that CLAMPED at count-1
 *     would stop dead on the last track while the strip behind it still
 *     showed covers past the end, so the finger's strip and the wheel's
 *     stop would disagree. Wrapping the cursor modulo count makes the
 *     wheel scroll the same infinite strip the draw paints, and stepping
 *     back from cell 0 lands on the last cover instead of refusing.
 *
 * count <= 0 = no items: nothing to step onto, so nothing moves and the
 * caller refuses by name (LK_REASON_EMPTY_CRATE). A cursor that is already
 * past the end (an unmount under a parked cursor) is wrapped back into
 * range by the same modulo instead of being left stranded there. */
int32_t lk_browse_step(lk_browse_t *b, int32_t steps, int32_t count) {
  int64_t v;
  if (b == 0)
    return 0;
  if (count <= 0)
    return lk_browse_cursor(b);
  /* int64 on the sum: steps is a signed grid count and the modulo must
   * see the true sum, exactly as the coverflow draw's wrap does
   * (lk_coverflow_wrap). */
  v = (int64_t)lk_browse_cursor(b) + (int64_t)steps;
  v %= (int64_t)count;
  if (v < 0)
    v += (int64_t)count;
  b->cursor = (int32_t)v;
  return b->cursor;
}

/* ── BROWSE's own cursor readback (docs/SCREEN.md, 'The cursor') ───────────
 *
 * The cursor is an INDEX into the catalogue —
 * `row * LK_BROWSE_COLS + col`, exactly as lk_browse_move writes it — and it
 * lives in `c->browse.cursor`, not in `c->selection`. That is the second of the
 * three encodings of the one int the shared readback carries, and this page
 * owns it: the decode is one call to the model's own reader, lk_browse_cursor,
 * and NO re-encoding happens here (the cell index is returned as it is stored;
 * lk_browse_row/_col are the two-axis view, not a second encoding).
 *
 * This replaces the shared readback's capability test ('a LK_PARAM_CURSOR row
 * without LK_CAP_LIST is the grid'), which answered the same value for
 * BROWSE: the reader now asks the page instead of inferring the page from two
 * declared flags. Readback only: this function writes nothing. */
int32_t lk_browse_cursor_readback(const lk_core *c) {
  if (c == 0)
    return 0;
  return lk_browse_cursor(&c->browse);
}

void lk_browse_set(lk_browse_t *b, int32_t cursor) {
  if (b == 0)
    return;
  b->cursor = cursor < 0 ? 0 : cursor;
}

int32_t lk_browse_cursor(const lk_browse_t *b) {
  if (b == 0)
    return 0;
  return b->cursor < 0 ? 0 : b->cursor;
}

int32_t lk_browse_col(const lk_browse_t *b) {
  int32_t c;
  if (b == 0)
    return 0;
  c = lk_browse_cursor(b) % (int32_t)LK_BROWSE_COLS;
  return c < 0 ? c + (int32_t)LK_BROWSE_COLS : c;
}

int32_t lk_browse_row(const lk_browse_t *b) {
  if (b == 0)
    return 0;
  return lk_browse_cursor(b) / (int32_t)LK_BROWSE_COLS;
}

void lk_browse_filter_set(lk_browse_t *b, int32_t on) {
  if (b == 0)
    return;
  b->filter = on != 0 ? 1 : 0;
}

int32_t lk_browse_filter(const lk_browse_t *b) {
  if (b == 0)
    return 0;
  return b->filter != 0 ? 1 : 0;
}

int lk_browse_visible(const lk_browse_t *b, int32_t idx, int32_t count,
                      uint32_t liked_mask) {
  if (b == 0)
    return 0;
  if (idx < 0 || idx >= count)
    return 0;
  if (b->filter == 0)
    return 1;
  if (idx >= 32)
    return 0;
  return ((liked_mask >> idx) & 1u) != 0u ? 1 : 0;
}

/* The carousel's anchor: the CENTRED cover is the cursor itself, so the
 * "viewport" the pointer rule needs is the cursor, not a row window.
 * The name is kept because input.c calls this to obtain the value it
 * hands lk_browse_cell_at (src/input.c, the BROWSE tap path): the grid's
 * row-window meaning (row - 1 past row 2) retired with the grid, and the
 * carousel has no window to follow — every cover is drawn, wrapped. */
int32_t lk_browse_view_row(const lk_browse_t *b) {
  return lk_browse_cursor(b);
}

/* A panel pixel's cover, for the tap path (src/input.c). The carousel
 * replaced the grid's cell square, so the rule is the carousel's own:
 * lk_coverflow_offset_at answers the slot (0 at the centre medallion
 * circle, +-1..+-5 on the side cover rects — the same table the draw
 * paints from, so a tap addresses what was painted), and the cell index
 * is the centred index plus that slot. `view_row` is the centred index
 * (lk_browse_view_row's value: the cursor). The result is UNWRAPPED —
 * slot +5 at the last item is count + 5, which the caller's bounds check
 * (input.c: cell >= count refuses) turns away. A tap cannot wrap because
 * it carries no count. The draw wraps (leafos_coverflow.h); the finger
 * slots do not. */
int32_t lk_browse_cell_at(int px, int py, int32_t view_row) {
  int32_t off;
  if (lk_coverflow_offset_at(px, py, &off) == 0)
    return -1;
  return view_row + off;
}

/* ── the carousel face (leafos_coverflow.h) ─────────────────────────────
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
