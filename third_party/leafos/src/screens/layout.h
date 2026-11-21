/* layout.h — the chrome every screen gets, drawn once, plus the page table's
 * facts read by name. Arguments: docs/SCREEN.md, "The chrome, verb by verb".
 * Bodies: src/components/chrome.c (the shared-chrome component). */
#ifndef LK_LAYOUT_H
#define LK_LAYOUT_H

#include "leafos_core.h"

void lk_layout_wash(lk_core *c);  /* 1/5 the backdrop: one flat BASE rect */
void lk_layout_cover(lk_core *c); /* 2/5 the 1:1 art site; a no-op on every row */
void lk_layout_scrim(lk_core *c); /* 3/5 the touch scrim; alpha 0 paints nothing */
void lk_layout_bezel(lk_core *c); /* 4/5 the 13x3 back bar, 12 o'clock, non-HOME */
/* 5/5 is lk_layer_ind, published surface, declared in leafos_core.h. */

/* The row's own facts, read by name — never a screen test. NULL or an unknown
 * id declares NOTHING, so every reader answers 0. */
int lk_screen_arc_value(const lk_core *c);    /* LK_ARC_VOLUME -> volume, else 0 */
int lk_screen_declares_arc(const lk_core *c); /* owns the band's ring at all? */
int lk_screen_wheel_volume(const lk_core *c); /* one predicate per LK_PARAM_* */
int lk_screen_wheel_seek(const lk_core *c);
int lk_screen_wheel_cursor(const lk_core *c);
int lk_screen_steps_rows(const lk_core *c);   /* LK_CAP_LIST: the wheel steps rows */
int lk_screen_draws_wedges(const lk_core *c); /* LK_CAP_WEDGES: a drawn control */

/* The cursor readback: the unit that writes an encoding decodes it, as stored. */
int32_t lk_screen_cursor(const lk_core *c);

/* The abandoned C page hook is gone; there is no row `draw` to call.
 * lk_frame_proof_draw is the HOST-ONLY frame-proof seam (frame_proof.c):
 * the shipped core never compiles it, so lk_draw has no C page path. */
#ifdef LEAFOS_HOST_FRAME_PROOF
int lk_frame_proof_draw(lk_core *c);
#endif

#endif /* LK_LAYOUT_H */
