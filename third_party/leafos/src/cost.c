/* cost.c — the per-tick cost report (LEAFOS §5).
 *
 * Filled from the gfx stats of the frame just drawn: dirty_lines and
 * the line transfer model (panel_bytes = lines x stride — one MSB+LSB
 * line-pair per changed line per O13) come straight from c_stats_get;
 * gfx_ops / touched_pixels are that one canvas's (the 1-bit mono canvas
 * that used to be summed in here left with gyrfalcon's mono rasteriser, so
 * these numbers are now the colour frame's alone). cycles_est is an integer
 * per-pixel + per-op estimate scaled by profile; audio_margin is the
 * sketch headroom before the DMA deadline; power_est stays a RELATIVE
 * score (KIN_SPEC §7) until bench coefficients exist. */
#include "leafos_core.h"

void lk_cost_fill(lk_core *c) {
  int per_px, per_op, base;
  if (c == 0)
    return;
  c->last_cstats = c_stats_get(&c->cc);
  c->cost.dirty_lines = c->last_cstats.dirty_lines;
  c->cost.panel_bytes = c->last_cstats.dirty_lines * c->cc.stride;
  c->cost.gfx_ops = c->last_cstats.gfx_ops;
  c->cost.touched_pixels = c->last_cstats.touched_pixels;
  /* kin-base (240 MHz M33, no hot-path FP unit) budgets tighter. */
  if (c->prof == &LK_PROFILE_KIN_PRO) {
    per_px = 4;
    per_op = 60;
    base = 2000;
  } else {
    per_px = 6;
    per_op = 90;
    base = 4000;
  }
  c->cost.cycles_est =
      base + c->cost.touched_pixels * per_px + c->cost.gfx_ops * per_op;
  /* Sketch currency is 64-px working-set blocks. The 2048 constant predated
   * full-frame colour (it was one 128x128 mono framebuffer in bytes); any
   * V1 scene breaches it, so the budget is two full V1 work buffers
   * (2 x 172800 px = 5400 blocks) — a scene passing with margin touches at
   * most ~2x overdraw. O9 bench coefficients replace this sketch. */
  c->cost.audio_margin = 5400 - (c->cost.touched_pixels / 64);
  c->cost.power_est = 10 + c->cost.dirty_lines * 2 + (c->playing != 0 ? 5 : 0);
}

const lk_cost *lk_cost_get(const lk_core *c) {
  if (c == 0)
    return 0;
  return &c->cost;
}
