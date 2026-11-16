/* browse.c — BROWSE: the cursor model (leafos_browse.h) + the carousel draw.
 *
 * The model is pure cursor arithmetic (leafos_browse.h): row-major index,
 * wrap at the row end, unbounded rows, liked-only filter. The DRAW was a
 * 3x3 grid (LK_BROWSE_ROWS_SHOWN rows of LK_BROWSE_COLS 52 px tiles in the
 * inscribed square at (42,42)); it is now the iPod CoverFlow carousel —
 * the painter lives in src/coverflow.c (leafos_coverflow.h) and
 * lk_browse_draw below delegates to it, so the page
 * (src/screens/browse/page.c) and the screen table keep naming
 * lk_browse_draw unchanged. The carousel's geometry contract (centre =
 * cursor, sides tilted/scaled, shadow ellipse, wrap mod count) is
 * leafos_coverflow.h's; this file keeps the model and the pointer rule
 * (lk_browse_cell_at resolves a panel pixel to a carousel slot).
 *
 * Integer only, no heap, no float, no RNG, no clock. The render reads the
 * crate (count, ids) and the liked mask for the filter; it writes no model
 * state.
 */
#include "leafos_browse.h"

#include "leafos_core.h"
#include "leafos_coverflow.h"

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

/* The face. The grid's painter (tile_ink, pack_cell, the 3x3 loop below)
 * moved out with the grid: its helpers live in src/coverflow.c now — the
 * centre tile is the grid's single cell, alone at the centre — and this
 * entry point is the delegation: BROWSE's page
 * (src/screens/browse/page.c) and the screen table keep calling
 * lk_browse_draw, and the carousel is what answers. */
void lk_browse_draw(lk_core *c) {
  lk_coverflow_draw(c);
}
