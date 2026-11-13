/* screens/history/page.c — HISTORY's whole frame in one hook:
 *   wash -> cover -> the timeline face -> the scrim -> the status band
 * The order, and why the hook is `lk_history_page_draw` and not the painter
 * `lk_history_draw`, are docs/SCREEN.md, "HISTORY is the fifth row on `draw`".
 * No flush between the face and the scrim: the timeline is immediate paint. */
#include "leafos_core.h"

#include "../layout.h" /* wash, cover site, scrim — called in this page's order */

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
