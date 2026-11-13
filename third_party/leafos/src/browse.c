/* browse.c — BROWSE: the cursor grid (model + render).
 *
 * The model is pure cursor arithmetic (leafos_browse.h): row-major index,
 * wrap at the row end, unbounded rows, liked-only filter. The render draws
 * LK_BROWSE_ROWS_SHOWN rows of LK_BROWSE_COLS 52 px tiles in the inscribed
 * square (x0 = y0 = 42), labelled with the crate's identity handles, the
 * cursor tile at full SELECTION and the rest dimmed — the same two-ink
 * discipline the kestrel ring keeps (layers.c): geometry separates the
 * tiles, one accent marks the cursor, there is no fourth colour.
 *
 * Integer only, no heap, no float, no RNG, no clock. The render reads the
 * crate (count, ids) and the liked mask for the filter; it writes no model
 * state.
 */
#include "leafos_browse.h"

#include "leafos_core.h"

/* LIKED is the USER IMAGE's bitset over RECORD index (leafos_user.h) since
 * v0.16.1, and this grid's liked-only FILTER is keyed by CELL. A cell is a
 * crate row — a RELEASE when a catalog is mounted — and "is this RELEASE liked"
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

#include "radial.h" /* tile ornament constants only (no angle table) */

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
 * candidate 1). The wheel is a ONE-AXIS control, so it walks the LINEAR
 * index rather than an axis: k + 1 is k + 1 across a row boundary, and the
 * sum CLAMPS to [0, count-1].
 *
 * Both halves are load-bearing and neither is cosmetic:
 *   - LINEAR, because the row-wrap above is a RING of three. Calling it with
 *     `dy = 0` (the shipped call site before this) makes the cursor orbit
 *     cells 0,1,2 forever, which is the defect this function exists to fix.
 *   - CLAMPED, because the model's rows are deliberately unbounded: an
 *     unbounded cursor over a FINITE catalogue is a cell no input can reach.
 *     Clamping is also what makes the last cell a stop rather than a wrap —
 *     the same rule the PLAYLIST / HISTORY cursors keep ("a list that wraps
 *     its cursor under the finger is a list nobody can stop on",
 *     src/input.c), and the same rule volume keeps.
 *
 * count <= 0 = no items: nothing to step onto, so nothing moves and the
 * caller refuses by name (LK_REASON_EMPTY_CRATE). A cursor that is already
 * past the end (an unmount under a parked cursor) is pulled back into range
 * by the same clamp instead of being left stranded there. */
int32_t lk_browse_step(lk_browse_t *b, int32_t steps, int32_t count) {
  int64_t v;
  if (b == 0)
    return 0;
  if (count <= 0)
    return lk_browse_cursor(b);
  /* int64 on the sum: steps is a signed grid count and the clamp must see
   * the true sum, exactly as the volume / seek clamps do. */
  v = (int64_t)lk_browse_cursor(b) + (int64_t)steps;
  if (v < 0)
    v = 0;
  if (v > (int64_t)(count - 1))
    v = (int64_t)(count - 1);
  b->cursor = (int32_t)v;
  return b->cursor;
}

/* ── BROWSE's own cursor readback (docs/SCREEN.md, 'The cursor') ───────────
 *
 * The grid's cursor is an INDEX into a row-major cell grid —
 * `row * LK_BROWSE_COLS + col`, exactly as lk_browse_move writes it
 * (src/browse.c:63) — and it lives in `c->browse.cursor`, not in
 * `c->selection`. That is the second of the three encodings of the one int the
 * shared readback carries, and this page owns it: the decode is one call to
 * the model's own reader, `lk_browse_cursor`, and NO re-encoding happens here
 * (the cell index is returned as it is stored; lk_browse_row/_col are the
 * two-axis view, not a second encoding).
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

int32_t lk_browse_view_row(const lk_browse_t *b) {
  int32_t row = lk_browse_row(b);
  if (row <= (int32_t)(LK_BROWSE_ROWS_SHOWN - 1))
    return 0;
  return row - 1;
}

int32_t lk_browse_cell_at(int px, int py, int32_t view_row) {
  int32_t col, row;
  if (view_row < 0)
    view_row = 0;
  col = (int32_t)((px - LK_BROWSE_X0) / LK_BROWSE_TILE_PX);
  row = (int32_t)((py - LK_BROWSE_Y0) / LK_BROWSE_TILE_PX);
  if (px < LK_BROWSE_X0 || py < LK_BROWSE_Y0)
    return -1;
  if (col < 0 || col >= (int32_t)LK_BROWSE_COLS)
    return -1;
  if (row < 0 || row >= (int32_t)LK_BROWSE_ROWS_SHOWN)
    return -1;
  return (view_row + row) * (int32_t)LK_BROWSE_COLS + col;
}

/* One tile's ink: the cursor tile is the SELECTION token at full alpha,
 * every other VISIBLE tile the same token at the accent-dim role. The
 * ring's slice dim (44) is NOT reused here: measured, 44/255 of the accent
 * over the black wash lands at work (14,24,44), which quantises to the wash
 * byte — an invisible tile is a missing tile. The dim role (96) lands at
 * (30,52,96), one step up on two channels: dark, not black, and provably
 * not the cursor (the render gate asserts the order). An empty cell (past
 * the crate count, or filtered out) draws nothing: a hole is honest, a
 * labelled tile for no record would be a lie. */
static lk_rgba tile_ink(const lk_core *c, int is_cursor) {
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

/* ── The mounted catalog's grid (leafos_pack.h) ───────────────────────────
 *
 * When a pack is mounted BROWSE enumerates RELEASES, not records: a pica
 * image has no release table, so the mount already deduplicated album_id into
 * an ascending list (src/pack.c), and this loop is that list. Each cell draws
 * its release's TILE art at 52x52 through the blit dither, its folded title,
 * and — for the cursor cell — the SELECTION frame the placeholder keeps, so
 * the accent is still the one mark that says where the finger is.
 *
 * The caption: a folded title is ASCII by construction (pica §5), and a byte
 * is drawn only if a whole glyph fits inside the tile, so the truncation is a
 * cell measurement rather than a guess — `caption_bytes` divides the tile's
 * inner width (52 px less a 4 px margin each side) by the label-small advance
 * derived from the em at the Book's ~0.53 em lowercase advance, rounded so the
 * last glyph cannot cross the edge. Nothing here re-implements the fold: the
 * bytes come from pica's reader and the truncation is a byte COUNT, which is
 * only sound because the fold is ASCII by contract.
 *
 * A release with no art keeps the placeholder ink underneath (drawn FIRST, so
 * it is the fallback rather than a hole), and the caption still names it: "no
 * art" is a value, not a blank tile. */
#define LK_BROWSE_CAPTION_MARGIN_PX 4

static int caption_bytes(int em_px, int width_px) {
  int adv;
  if (em_px <= 0)
    return 0;
  /* The Book's lowercase advance is ~0.53 em (font units 530/1000) and this
   * render cannot see a bound metrics table (a tile draw has no font of its
   * own), so the byte budget is derived from the EM at that ratio and rounded
   * down: erring narrow loses a glyph, erring wide overruns the cell. */
  adv = (em_px * 53 + 99) / 100;
  if (adv <= 0)
    return 0;
  return width_px / adv;
}

static void pack_cell(lk_core *c, int32_t rel, int x, int y, int is_cursor) {
  const int inner = (int)LK_BROWSE_TILE_PX - 2;
  uint8_t title[LK_PACK_TITLE_MAX];
  uint32_t tlen = 0;
  int em = LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX;
  int room;
  int i;

  /* The placeholder tile FIRST: it is the base a release with no art falls
   * back to, and the ink the cursor accent is made of. */
  c_rect(&c->cc, x + 1, y + 1, inner, inner,
         lk_cpaint_solid(tile_ink(c, is_cursor)));
  /* The art over it, one pixel per pixel, dithered at the blit. Returns 0 for
   * "this release carries none", which leaves the placeholder showing. */
  (void)lk_pack_draw_tile(c, rel, x, y);
  /* The cursor keeps its mark even with art on top: a 1 px SELECTION frame
   * on the cell edge — geometry, not a fourth colour, and it cannot be
   * confused with a neighbouring tile. */
  if (is_cursor) {
    lk_rgba sel = tile_ink(c, 1);
    c_rect_outline(&c->cc, x, y, (int)LK_BROWSE_TILE_PX,
                   (int)LK_BROWSE_TILE_PX, 1, lk_cpaint_solid(sel));
  }
  /* The caption band: BASE, the same "ground" role the unbound disc and the
   * status band use, so a title over photographic art is readable and the
   * ink stays inside the three system colours. */
  {
    lk_rgba ground;
    ground.r = c->reg.tokens.bg_r;
    ground.g = c->reg.tokens.bg_g;
    ground.b = c->reg.tokens.bg_b;
    ground.a = (uint8_t)LEAFOS_STYLE_GROUND_ALPHA;
    c_rect(&c->cc, x + 1, y + (int)LK_BROWSE_TILE_PX - 16, inner, 15,
           lk_cpaint_solid(ground));
  }
  room = caption_bytes(em, (int)LK_BROWSE_TILE_PX - 2 * LK_BROWSE_CAPTION_MARGIN_PX);
  if (lk_pack_release_title(c, rel, title, sizeof(title), &tlen) == LK_PACK_OK) {
    lk_text_style_t st;
    int n = (int)tlen;
    if (n > room)
      n = room;
    /* Drop a trailing space a truncation would leave behind. */
    while (n > 0 && title[n - 1] == (uint8_t)' ')
      n--;
    for (i = 0; i < n; i++) {
      char ch = (char)title[i];
      /* The fold is ASCII (pica §5); anything else would be a byte the fold
       * contract forbids, so it is not drawn. */
      if ((unsigned char)ch < 0x20u || (unsigned char)ch > 0x7Eu)
        n = i;
    }
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_LEFT;
    st.flags = 0;
    if (n > 0)
      (void)lk_text_draw_styled(c, x + LK_BROWSE_CAPTION_MARGIN_PX,
                                y + (int)LK_BROWSE_TILE_PX - 5, (const char *)title,
                                n, em, 0, (uint8_t)LK_TOKEN_TEXT, &st);
  }
}

void lk_browse_draw(lk_core *c) {
  int32_t view;
  int32_t cursor;
  int32_t n;
  int r, col;
  if (c == 0)
    return;
  view = lk_browse_view_row(&c->browse);
  cursor = lk_browse_cursor(&c->browse);
  /* The item source: the mounted catalog's release list when there is one
   * (BROWSE enumerates RELEASES), else the crate — which is the same number
   * the mount armed, so the pointer path and this render cannot disagree. */
  n = lk_pack_mounted(c) ? lk_pack_release_count(c) : (int32_t)c->reg.crate.count;
  for (r = 0; r < (int)LK_BROWSE_ROWS_SHOWN; r++) {
    for (col = 0; col < (int)LK_BROWSE_COLS; col++) {
      int32_t cell = (view + (int32_t)r) * (int32_t)LK_BROWSE_COLS + (int32_t)col;
      int x = LK_BROWSE_X0 + col * (int)LK_BROWSE_TILE_PX;
      int y = LK_BROWSE_Y0 + r * (int)LK_BROWSE_TILE_PX;
      if (cell < 0 || cell >= n)
        continue; /* past the items: an honest hole, not a tile */
      if (lk_browse_visible(&c->browse, cell, (int)n, 0u) == 0)
        continue; /* filtered out: the same honest hole */
      if (lk_pack_mounted(c)) {
        pack_cell(c, cell, x, y, cell == cursor ? 1 : 0);
        continue;
      }
      c_rect(&c->cc, x + 1, y + 1, (int)LK_BROWSE_TILE_PX - 2,
             (int)LK_BROWSE_TILE_PX - 2,
             lk_cpaint_solid(tile_ink(c, cell == cursor ? 1 : 0)));
      /* The identity handle, TEXT ink at the label-small step: 6 glyphs at
       * em 9 sit ~30 px wide in a 52 px tile with a 6 px left margin and a
       * mid-tile baseline. */
      {
        const char *id = c->reg.crate.ids[cell];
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
  }
}
