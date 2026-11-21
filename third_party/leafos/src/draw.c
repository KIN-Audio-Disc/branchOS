/* draw.c — the frame bracket (LEAFOS S2).
 *
 * lk_draw resets the per-frame counters, then has no C page to call: the six
 * pages and their table hook were retired after the AS World cutover. Host
 * builds compile the frame-proof seam so the committed C-frame gates still
 * measure the same pixels; the shipped core accepts ops through
 * lk_sketch_replay / lk_wasm_replay_ops. Alpha never survives quantise.
 */
#include "leafos_core.h"

#include "layout.h" /* the host-only frame-proof seam, when compiled in */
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

  /* No C page in the shipped core. A host build that opts into the frame
   * proof composes the retired frame through frame_proof.c and flushes its
   * segment here; an unknown id is refused with no pixels touched. */
#ifdef LEAFOS_HOST_FRAME_PROOF
  if (lk_frame_proof_draw(c) != 0)
    (void)lk_sketch_flush(c);
#endif

  /* Dither 0: art blits pre-quantize with the ordered dither, so exact levels
   * pass through and ring/text/chrome snap crisp. reg.tokens.dither is
   * host storage only — it changes no frame. */
  c_quantize_frame(&c->cc, 0);
}
