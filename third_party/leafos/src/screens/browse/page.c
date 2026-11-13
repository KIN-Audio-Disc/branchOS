/* screens/browse/page.c — BROWSE's whole frame in one hook:
 *   wash -> cover -> the grid face -> the scrim -> the status band
 * The order, and why the grid stays src/browse.c's painter, are docs/SCREEN.md,
 * "BROWSE is the third row on `draw`". No flush is taken between the face and
 * the scrim: the grid is immediate canvas paint and opens no segment. */
#include "leafos_core.h"

#include "leafos_browse.h" /* the grid's painter: exported, called, not owned */
#include "../layout.h"     /* wash, cover site, scrim — called in this page's order */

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
