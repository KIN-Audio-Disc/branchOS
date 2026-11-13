/* leafos_browse.h — BROWSE: the cursor grid (leafos navigation, kestrel era).
 *
 * BROWSE is the crate as a grid, not a ring: a row-major cursor over
 * LK_BROWSE_COLS columns with wrap at the row end, virtual (unbounded)
 * rows, and a liked-only filter mode. The model is pure arithmetic over
 * the cursor cell index — no pixels, no angles, no second navigation
 * table: pointer resolution on this screen is cell geometry
 * (lk_browse_cell_at), sector/wedge resolution everywhere else is
 * kestrel's (kestrel_resolve, input.c).
 *
 * TWO MOVES, TWO AXES, ONE OF THEM SHIPPED (v0.12.5). lk_browse_move is the
 * two-axis model: dx steps across a row of LK_BROWSE_COLS (wrapping inside
 * it), dy steps down virtual rows. It still exists and its gates still hold.
 * The INPUT path does not use it: a wheel detent on BROWSE advances the
 * LINEAR cell in row-major order and clamps to the item count
 * (lk_browse_step). The reason is a measured defect, not a preference — with
 * only the two-axis move and a `dy = 0` call site (src/input.c), an
 * unbounded cursor over a finite catalogue is a cell NO INPUT CAN REACH:
 * three columns wrapped forever, so with a ten-release pack cell 9 was
 * unreachable by wheel and by finger (the grid is three visible rows, and
 * the viewport only follows a cursor that can leave row 0). GROUNDWORK §10
 * candidate 1, chosen because it needs no new event and the same change
 * fixes the website's wheel.
 *
 * THE GRID GEOMETRY (render contract, browse.c lk_browse_draw): 52 px
 * tiles in the inscribed square of the r120 aperture — 3 columns x 3
 * visible rows = 156 px, centred at (120,120), so tile (col,row) covers
 * [42 + 52*col, 42 + 52*col + 52) x [42 + 52*row, ...). The cursor tile
 * carries the SELECTION token at full alpha; every other visible tile
 * carries it dimmed. A viewport of LK_BROWSE_ROWS_SHOWN rows follows the
 * cursor (lk_browse_view_row); rows past the item count draw empty.
 *
 * Integer only, no heap, no float, no RNG, no clock: the cursor is one
 * int32, the filter one int32, and every entry point no-ops on a NULL
 * context.
 */
#ifndef LEAFOS_BROWSE_H
#define LEAFOS_BROWSE_H

#include <stdint.h>

/* The grid is 3 columns of 52 px tiles: 156 px in a 240 px panel, centred
 * so the square sits inside the r120 aperture with room for the bezel
 * chrome (status arcs, back bar) around it. */
#define LK_BROWSE_COLS 3
#define LK_BROWSE_TILE_PX 52
#define LK_BROWSE_X0 42
#define LK_BROWSE_Y0 42
#define LK_BROWSE_ROWS_SHOWN 3

typedef struct {
  int32_t cursor; /* linear cell index, row-major; row >= 0, unbounded above */
  int32_t filter; /* 0 = every row; nonzero = liked rows only */
} lk_browse_t;

/* Park the cursor on cell 0 with the filter off. */
void lk_browse_init(lk_browse_t *b);

/* Move the cursor: dx steps across columns (wraps at the row end, both
 * directions — cell (2,r) + 1 is (0,r)), dy steps down rows (row 0 is the
 * floor: moving up from row 0 stays). Rows above 0 are unbounded — the grid
 * is virtual, so a move never refuses, it only relocates.
 *
 * The row-end WRAP IS PRESERVED, and deliberately: it is the correct rule for
 * HORIZONTAL movement (a row is a ring of three), and this is the function a
 * future two-axis input or a drag would use. What changed in v0.12.5 is the
 * CALLER: BROWSE's wheel no longer reaches this with `dy = 0`, because a
 * one-axis control walking a ring cannot leave the row. Use lk_browse_step
 * for it. */
void lk_browse_move(lk_browse_t *b, int32_t dx, int32_t dy);

/* Step the cursor by `steps` LINEAR cells in row-major order: cell k + 1 is
 * cell k + 1, crossing the row boundary (2 + 1 = 3, NOT the row-wrap's 0).
 * This is the WHEEL's move on BROWSE (src/input.c lk_apply_param: one detent
 * is one cell, the same rule the PLAYLIST and HISTORY cursors keep), so a
 * detent walks the grid the way it walks a list — and there is no second axis
 * for a one-axis control to be stuck on.
 *
 * CLAMPED to [0, count-1] whenever count > 0, which is what makes every cell
 * reachable and none past the end reachable: the cursor stops on the last
 * item instead of wrapping (a cursor that wraps under the finger is a cursor
 * nobody can stop on — the same reason volume clamps). count <= 0 means "no
 * items": the cursor does NOT move and the caller owns the refusal
 * (LK_REASON_EMPTY_CRATE, src/input.c). A cursor already outside the range
 * (a catalogue unmounted under it) is clamped into it by the same sum.
 *
 * Integer only, no heap, no float, no RNG, no clock, one int64 intermediate
 * for an overflow-proof sum. Returns the cursor after the step; a NULL
 * context reads 0. */
int32_t lk_browse_step(lk_browse_t *b, int32_t steps, int32_t count);

/* Set the cursor absolutely (negative clamps to 0); read it back. A NULL
 * context reads 0. */
void lk_browse_set(lk_browse_t *b, int32_t cursor);
int32_t lk_browse_cursor(const lk_browse_t *b);
int32_t lk_browse_col(const lk_browse_t *b);
int32_t lk_browse_row(const lk_browse_t *b);

/* The liked-only filter: nonzero shows liked rows, 0 shows every row. */
void lk_browse_filter_set(lk_browse_t *b, int32_t on);
int32_t lk_browse_filter(const lk_browse_t *b);

/* Visibility of item idx: 1 when 0 <= idx < count and (filter off or the
 * liked bit for idx is set in liked_mask, one bit per crate row), else 0.
 * A NULL context reports nothing visible. */
int lk_browse_visible(const lk_browse_t *b, int32_t idx, int32_t count,
                      uint32_t liked_mask);

/* The viewport: the first of the LK_BROWSE_ROWS_SHOWN rows the render
 * draws. Rows 0..2 while the cursor lives in them; once it leaves, the
 * window follows with one row of context above
 * (view = row - 1, never negative). */
int32_t lk_browse_view_row(const lk_browse_t *b);

/* The cell under a panel pixel, or -1 outside the drawn square. view_row
 * is the viewport lk_browse_view_row reported; a cell past any item count
 * is still a cell (empty tiles draw hollow) — the caller decides what an
 * empty cell means. */
int32_t lk_browse_cell_at(int px, int py, int32_t view_row);

/* The grid render (browse.c): LK_BROWSE_ROWS_SHOWN rows of tiles from the
 * viewport, labelled with the crate's identity handles, cursor accented.
 * Forward-declared on the core to keep this header free of the core's own
 * include (browse.c includes both). */
struct lk_core;
void lk_browse_draw(struct lk_core *c);

#endif /* LEAFOS_BROWSE_H */
