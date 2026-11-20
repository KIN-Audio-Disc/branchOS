/* layers.c — the page table's fact readers and the whole-frame seam.
 *
 * What a screen IS lives in src/screens/table.h; its body and the frame's
 * order live in src/screens/<dir>/page.c (docs/SCREEN.md). The centre composer
 * lives in src/components/medallion.c; src/draw.c is the bracket around the
 * seam at the bottom of this file. Nothing here names a screen or paints a
 * pixel: a seventh screen is one row in the table, not an edit here.
 */
#include "leafos_core.h"
#include "leafos_user.h"
#include "cd.h"
#include "radial.h"
#include "layout.h" /* the bezel + status band, hoisted to screens/layout.c */
#include "screens/table.h" /* the row type + `lk_page`, the table's one reader */

#include "kestrel/kestrel.h"
#include "views.h"

#include "leafos_math.h"
#include "leafos_sketch.h"

/* Every fact below is read from the row through lk_page, so a capability
 * question never becomes a screen test. The arc's VALUE is resolved here
 * (not in the painter): layout.c paints what this returns and chooses no
 * parameter of its own — the old `param > 0` guard painted a phantom volume
 * arc on every row that declares LK_ARC_NONE. */
static const lk_screen_page *page_of(const lk_core *c) {
  if (c == 0)
    return 0;
  return lk_page(c->screen);
}

int lk_screen_arc_value(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  if (p == 0)
    return 0;
  if (p->arc == (uint8_t)LK_ARC_VOLUME)
    return (int)c->volume;
  if (p->arc == (uint8_t)LK_ARC_SEEK)
    return (int)c->seek;
  return 0; /* LK_ARC_NONE: this screen owns no continuous parameter */
}

/* Ownership is a different question from arc_value's 0: a volume of 0 is not
 * a missing capability. The band paints two arcs in one annulus and only the
 * parameter is a declaration, so a row with none lends no part of the ring
 * to the battery (src/screens/layout.c). */
int lk_screen_declares_arc(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && p->arc != (uint8_t)LK_ARC_NONE;
}

int lk_screen_wheel_volume(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && p->param == (uint8_t)LK_PARAM_VOLUME;
}

int lk_screen_wheel_seek(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && p->param == (uint8_t)LK_PARAM_SEEK;
}

int lk_screen_wheel_cursor(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && p->param == (uint8_t)LK_PARAM_CURSOR;
}

int lk_screen_steps_rows(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && (p->caps & (uint16_t)LK_CAP_LIST) != 0u;
}

int lk_screen_draws_wedges(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && (p->caps & (uint16_t)LK_CAP_WEDGES) != 0u;
}

/* The reader asks the page that owns the cursor encoding instead of decoding
 * all three here. The fallback is the OLD fall-through: 0 for a NULL core, the
 * legacy field for a row with no reader or no row at all — no new default. */
int32_t lk_screen_cursor(const lk_core *c) {
  const lk_screen_page *p;
  if (c == 0)
    return 0;
  p = page_of(c);
  if (p != 0 && p->cursor != 0)
    return p->cursor(c);
  return c->selection;
}

/* `draw` is the row's only frame slot: this seam runs it and reports whether
 * the row had one. 1 = the hook ran (possibly to no visible effect); 0 = no
 * row or no hook, so the screen draws nothing. The flush stays in draw.c's
 * bracket, so a page cannot leave ops unexecuted. `lk_page` is the table's
 * one reader: lk_draw cannot read page->draw without a second table. */
int lk_screen_draw_whole(lk_core *c) {
  const lk_screen_page *page;
  if (c == 0)
    return 0;
  page = lk_page(c->screen);
  if (page == 0 || page->draw == 0)
    return 0;
  page->draw(c);
  return 1;
}
