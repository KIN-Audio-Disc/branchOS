/* screens/settings/page.c — SETTINGS' whole frame in one hook, and the one page
 * whose picture IS the scrim's position: the centre composer sits BELOW the
 * scrim and the screen's name line ABOVE it, both under the same two gates —
 *   wash -> cover -> composer -> scrim -> name line -> band
 * Both halves are FROZEN bodies this page calls rather than re-spells, and the
 * sequence is the argument in docs/SCREEN.md, "SETTINGS is the SIXTH and last
 * row on `draw`". No flush between the halves: the composer flushes its own
 * ground and disc, the name line is immediate, the band closes the segment. */
#include "leafos_core.h"

#include "../../radial.h" /* LK_RADIAL_CX/CY, LK_RADIAL_LABEL_CAP_Q8 */
#include "../layout.h"    /* wash, cover site, scrim — called in this page's order */

/* The page's own cursor readback: SETTINGS declares LK_PARAM_NONE, so its answer
 * was always the fall-through `c->selection`, returned as stored — no encoding
 * moves, so the save blob and every frame hash are unmoved. */
int32_t lk_settings_cursor_readback(const lk_core *c) {
  return c == 0 ? 0 : c->selection;
}

/* The stub screen's face: the one centre composer and nothing else. The medallion
 * IS the album-art surface, so a stub with a bound cover still shows the record.
 * No glyphs, ring or grid: no affordance the router does not dispatch. */
void lk_settings_menu(lk_core *c) { (void)lk_medallion_draw(c); }

/* The name line: the registry row's own name, uppercased (the table is lowercase
 * vocabulary; case is presentation), centred in the hub at the label step capped
 * at 14 — the cap the HOME hub keeps. Drawn only when the art is not showing,
 * because the composer owns those pixels. */
void lk_settings_ctrl(lk_core *c) {
  const char *src;
  char name[LK_SCREEN_NAME];
  int i, em, cap;
  lk_text_style_t st;
  if (c->screen >= c->reg.n_screens)
    return;
  if (c->cover_src != 0 && c->cover_stride >= LK_COLOR_W && c->cover_h > 0)
    return;
  src = c->reg.screens[c->screen].name;
  for (i = 0; i < (int)LK_SCREEN_NAME - 1 && src[i] != '\0'; i++) {
    char ch = src[i];
    name[i] = (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch;
  }
  name[i] = '\0';
  if (i == 0)
    return;
  em = LEAFOS_STYLE_TYPE_LABEL_EM_PX;
  if (em > 14)
    em = 14;
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  (void)lk_text_draw_styled(c, LK_RADIAL_CX, LK_RADIAL_CY + cap, name, i, em,
                            0, (uint8_t)LK_TOKEN_TEXT, &st);
}

/* SETTINGS' ONE draw, in the header's order. The two gates are the deleted
 * lk_layer_menu's and lk_layer_ctrl's — `layers[2].visible` AND `menu_polar`,
 * both required — read ONCE into one expression so the composer and the name
 * line cannot disagree about whether this frame has a face. */
void lk_settings_page_draw(lk_core *c) {
  int halves_on;
  if (c == 0)
    return;
  /* The two gates, in their order: the menu layer's visibility, then the
   * polar-menu switch. */
  halves_on = c->reg.layers[2].visible != 0 && c->menu_polar != 0;

  lk_layout_wash(c);
  lk_layout_cover(c);

  if (halves_on)
    lk_settings_menu(c); /* the composer: BELOW the scrim */

  lk_layout_scrim(c);

  if (halves_on)
    lk_settings_ctrl(c); /* the name line: ABOVE the scrim */

  lk_layer_ind(c);
}
