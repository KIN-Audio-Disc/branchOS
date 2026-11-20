/* draw.c — the frame bracket (LEAFOS S2).
 *
 * lk_draw resets the per-frame counters, calls the page's one `draw` hook,
 * closes the sketch segment the page left open, and writes the panel once.
 * The frame's ORDER lives in the six pages (docs/SCREEN.md); the cover and
 * medallion pixel work lives in src/components/medallion.c. Alpha never
 * survives quantise — it is resolved in work by construction.
 */
#include "leafos_core.h"

#include "layout.h" /* lk_screen_draw_whole — the page table's `draw` seam */
#include "leafos_sketch.h" /* lk_sketch_flush: the segment a page left open */

/* The arena's whole claim as one compile-time fact: lk_core plus the two
 * frame buffers plus the medallion snapshot must fit LK_CORE_ARENA_BYTES,
 * or lk_init returns NULL at runtime. The snapshot is NOT a struct member
 * (leafos_core.h LK_MEDALLION_SMALL_BYTES): it lives in the tail past fb,
 * addressed by lk_med_small, so sizeof(lk_core) — and the headroom gate's
 * exact-size claim — does not move. */
_Static_assert(sizeof(lk_core) + (size_t)LK_COLOR_WORK_BYTES +
                       (size_t)LK_COLOR_FB_BYTES +
                       (size_t)LK_MEDALLION_SMALL_BYTES <=
                   (size_t)LK_CORE_ARENA_BYTES,
               "lk_core + work + fb + medallion snapshot must fit "
               "LK_CORE_ARENA_BYTES");
_Static_assert((size_t)LK_MEDALLION_SMALL_BYTES ==
                   (size_t)LK_MEDALLION_D * (size_t)LK_MEDALLION_D *
                       (size_t)LK_MEDALLION_BPP,
               "the snapshot is the full 2r square at RGB444 (2 B/texel)");

void lk_draw(lk_core *c) {
  if (c == 0)
    return;

  /* Per-frame counters (including the text seam's losses): this tick only. */
  c_dirty_reset(&c->cc);
  (void)lk_sketch_text_reset(c);

  /* The page's whole frame, then one flush. A page may flush mid-picture on
   * purpose; closing an already-empty segment is a no-op (src/sketch.c).
   * lk_screen_draw_whole (src/layers.c) reads the table's one row, so an id
   * with no row draws nothing instead of crashing. */
  if (lk_screen_draw_whole(c) != 0)
    (void)lk_sketch_flush(c);

  /* Dither 0: art blits pre-quantize with the ordered dither, so exact levels
   * pass through and ring/text/chrome snap crisp. reg.tokens.dither is
   * host storage only — it changes no frame. */
  c_quantize_frame(&c->cc, 0);
}
