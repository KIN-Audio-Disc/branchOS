/* leafos_browse.h — BROWSE: the catalogue cursor (leafos navigation).
 *
 * BROWSE is the crate as a carousel, not a grid and not a ring: one linear
 * cursor over the items, and the DRAW (src/screens/browse/page.c,
 * leafos_coverflow.h) centres that cursor in a horizontal CoverFlow. The
 * model and the face are defined together in that page. The model is pure
 * arithmetic over the cursor index — no pixels, no angles, no second
 * navigation table; pointer resolution inside the medallion on this screen
 * is the carousel's own geometry (lk_browse_cell_at), ring-sector resolution
 * everywhere else is the generated view (lk_nav_resolve, input.c).
 *
 * THE MODEL AND THE FACE SHARE ONE CURSOR. lk_browse_move / lk_browse_step
 * keep their v0.12.5 semantics (two axes, one shipped — see below); the
 * carousel is a view over the same linear cursor. lk_browse_col/_row are
 * the two-axis readback of that linear index and stay for the input layer's
 * reachability accounting; the carousel itself reads the linear index only.
 *
 * TWO MOVES, TWO AXES, ONE OF THEM SHIPPED (v0.12.5). lk_browse_move is the
 * two-axis model: dx steps across a row of LK_BROWSE_COLS (wrapping inside
 * it), dy steps down virtual rows. It still exists and its gates still hold.
 * The INPUT path does not use it: a wheel detent on BROWSE advances the
 * LINEAR item in catalogue order and wraps modulo the item count
 * (lk_browse_step). The reason is a measured defect, not a preference — with
 * only the two-axis move and a `dy = 0` call site (src/input.c), an
 * unbounded cursor over a finite catalogue is an item NO INPUT CAN REACH:
 * three columns wrapped forever, so with a ten-release pack item 9 was
 * unreachable by wheel and by finger (the grid was three visible rows, and
 * the viewport only followed a cursor that could leave row 0). GROUNDWORK
 * §10 candidate 1, chosen because it needs no new event and the same change
 * fixes the website's wheel. The cursor wraps modulo count, so the wheel
 * scrolls the same infinite strip the draw paints; and a step back from
 * cell 0 lands on the last cover. What wraps is the cursor (and, at draw
 * time, the side-cover indices mod count, leafos_coverflow.h).
 *
 * THE CAROUSEL GEOMETRY (render contract, the page's lk_coverflow_draw,
 * which lk_browse_draw delegates to): the centred cursor cover is the
 * 128x128 medallion circle at (120,120), or the 52 px tile when there is no
 * medallion; the side covers are tiles at +-1..+-5, smaller, horizontally
 * foreshortened and risen with distance (lk_coverflow_cover_geom's table),
 * drawn far -> near behind the centre; a shadow ellipse sits under the
 * centre. Every side index and the cursor itself wrap mod count
 * (lk_coverflow_wrap / lk_browse_step), so the strip is infinite. Pointer:
 * lk_browse_cell_at resolves a panel pixel to its carousel slot
 * (lk_coverflow_offset_at's rects/circle), which cannot wrap because it
 * carries no count.
 *
 * Integer only, no heap, no float, no RNG, no clock: the cursor is one
 * int32, the filter one int32, and every entry point no-ops on a NULL
 * context.
 */
#ifndef LEAFOS_BROWSE_H
#define LEAFOS_BROWSE_H

#include <stdint.h>

/* LK_BROWSE_COLS is the two-axis move's row width (lk_browse_move wraps
 * inside it); it is a MODEL constant, not a layout: the carousel draws no
 * columns. LK_BROWSE_TILE_PX is the tile art's size (the centre fallback
 * and the side-cover source). LK_BROWSE_X0/Y0 and LK_BROWSE_ROWS_SHOWN are
 * the retired grid's geometry — kept defined so any stale reference fails
 * loudly in a test rather than inventing a number, and documented so no
 * new code reaches for them. */
#define LK_BROWSE_COLS 3
#define LK_BROWSE_TILE_PX 52
#define LK_BROWSE_X0 42
#define LK_BROWSE_Y0 42
#define LK_BROWSE_ROWS_SHOWN 3

typedef struct {
  int32_t cursor; /* linear item index; 0 <= cursor, unbounded above */
  int32_t filter; /* 0 = every item; nonzero = liked items only */
} lk_browse_t;

/* Park the cursor on item 0 with the filter off. */
void lk_browse_init(lk_browse_t *b);

/* Move the cursor: dx steps across columns (wraps at the row end, both
 * directions — cell (2,r) + 1 is (0,r)), dy steps down rows (row 0 is the
 * floor: moving up from row 0 stays). Rows above 0 are unbounded — the
 * model is virtual, so a move never refuses, it only relocates.
 *
 * The row-end WRAP IS PRESERVED, and deliberately: it is the correct rule for
 * HORIZONTAL movement (a row is a ring of three), and this is the function a
 * future two-axis input or a drag would use. What changed in v0.12.5 is the
 * CALLER: BROWSE's wheel no longer reaches this with `dy = 0`, because a
 * one-axis control walking a ring cannot leave the row. Use lk_browse_step
 * for it. */
void lk_browse_move(lk_browse_t *b, int32_t dx, int32_t dy);

/* Step the cursor by `steps` LINEAR items in catalogue order: item k + 1 is
 * item k + 1, crossing the row boundary (2 + 1 = 3, NOT the row-wrap's 0).
 * This is the WHEEL's move on BROWSE (src/input.c lk_apply_param: one detent
 * is one item, the same rule the PLAYLIST and HISTORY cursors keep), so a
 * detent walks the carousel the way it walks a list — and there is no second
 * axis for a one-axis control to be stuck on.
 *
 * WRAPPED modulo count whenever count > 0, so the wheel scrolls the same
 * infinite strip the draw paints: stepping past the last item lands on
 * item 0, and stepping back from item 0 lands on the last item. count <= 0
 * means "no items": the cursor does NOT move and the caller owns the refusal
 * (LK_REASON_EMPTY_CRATE, src/input.c). A cursor already outside the range
 * (a catalogue unmounted under it) is wrapped into it by the same modulo.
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

/* The liked-only filter: nonzero shows liked items, 0 shows every item. */
void lk_browse_filter_set(lk_browse_t *b, int32_t on);
int32_t lk_browse_filter(const lk_browse_t *b);

/* Visibility of item idx: 1 when 0 <= idx < count and (filter off or the
 * liked bit for idx is set in liked_mask, one bit per crate row), else 0.
 * A NULL context reports nothing visible. */
int lk_browse_visible(const lk_browse_t *b, int32_t idx, int32_t count,
                      uint32_t liked_mask);

/* The carousel's anchor: the CENTRED item is the cursor itself, so this
 * returns the cursor. The name is kept because input.c calls it to obtain
 * the value it hands lk_browse_cell_at (src/input.c, the BROWSE tap path):
 * the grid's row-window meaning (view = row - 1 past row 2) retired with
 * the grid, and the carousel draws every item wrapped, so there is no
 * window to follow. */
int32_t lk_browse_view_row(const lk_browse_t *b);

/* The item under a panel pixel, or -1 outside the carousel. view_row is
 * the centred index lk_browse_view_row reported (the cursor); the pixel's
 * slot (0 at the centre circle, +-1..+-5 on the side covers) is added to
 * it. The result is UNWRAPPED: a side slot past the catalogue end is an
 * index the caller's bounds check turns away (a tap carries no count, so
 * it cannot wrap). Pixels on the shadow or the wash are -1. */
int32_t lk_browse_cell_at(int px, int py, int32_t view_row);

/* The carousel render: defined by BROWSE's page (src/screens/browse/page.c),
 * which also defines lk_coverflow_draw behind this exported entry point. The
 * exported name is unchanged, so a host calling lk_browse_draw still gets the
 * same picture. Forward-declared here to keep this header free of the core's
 * own include (the page includes leafos_core.h). */
struct lk_core;
void lk_browse_draw(struct lk_core *c);

#endif /* LEAFOS_BROWSE_H */
