/* screens/playlist/page.c — PLAYLIST's whole frame in one hook:
 *   wash -> cover -> the list face -> the scrim -> the status band
 * The order, the c_line cursor bar and the packed cursor encoding are
 * docs/SCREEN.md, "PLAYLIST is the fourth row on `draw`". No flush is taken
 * between the face and the scrim: the list is immediate canvas paint. */
#include "leafos_core.h"

#include "../layout.h" /* wash, cover site, scrim — called in this page's order */

void lk_playlist_page_draw(lk_core *c) {
  int face_on;
  if (c == 0)
    return;
  /* The two gates lk_layer_menu applied, in its order: the menu layer's
   * visibility, then the polar-menu switch. */
  face_on = c->reg.layers[2].visible != 0 && c->menu_polar != 0;

  lk_layout_wash(c);
  lk_layout_cover(c);

  if (face_on)
    lk_playlist_draw(c);

  lk_layout_scrim(c);

  lk_layer_ind(c);
}
