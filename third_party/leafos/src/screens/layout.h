/* layout.h — the screen facts read by name. The C-page chrome verbs were
 * retired with their painters; only the facts below remain. */
#ifndef LK_LAYOUT_H
#define LK_LAYOUT_H

#include "leafos_core.h"

/* The row's own facts, read by name — never a screen test. NULL or an unknown
 * id declares NOTHING, so every reader answers 0. */
int lk_screen_arc_value(const lk_core *c);    /* LK_ARC_VOLUME -> volume, else 0 */
int lk_screen_declares_arc(const lk_core *c); /* owns the band's ring at all? */
int lk_screen_wheel_volume(const lk_core *c); /* one predicate per LK_PARAM_* */
int lk_screen_wheel_seek(const lk_core *c);
int lk_screen_wheel_cursor(const lk_core *c);
int lk_screen_steps_rows(const lk_core *c);   /* LK_CAP_LIST: the wheel steps rows */
int lk_screen_has_transport(const lk_core *c); /* LK_CAP_TRANSPORT: legacy tap toggles play/pause */

/* The cursor readback: the unit that writes an encoding decodes it, as stored. */
int32_t lk_screen_cursor(const lk_core *c);

/* The C page hook is gone; there is no row `draw` to call and no host-only
 * frame-proof seam. lk_draw quantizes the AS/ops path instead. */

#endif /* LK_LAYOUT_H */
