/* transition.c — entry transitions on Q16.16 progress (LEAFOS S2).
 *
 * fade / rise / zoom run a 30-tick (0.5 s at 60 Hz) 0..ONE sweep;
 * visible (LK_TR_VISIBLE) is instant — no sweep, no blend. The draw
 * stage reads prog_q16 + kind and offsets geometry / dither density;
 * nothing here touches a pixel. */
#include "leafos_core.h"

#define TR_TICKS 30

void lk_transition_start(lk_core *c, uint8_t from, uint8_t to, uint8_t kind) {
  if (c == 0)
    return;
  c->tr.kind = kind;
  c->tr.from = from;
  c->tr.to = to;
  if (kind == (uint8_t)LK_TR_VISIBLE) {
    c->tr.active = 0;
    c->tr.prog_q16 = LK_Q16_ONE;
    c->tr.step_q16 = 0;
    return;
  }
  c->tr.active = 1;
  c->tr.prog_q16 = 0;
  c->tr.step_q16 = LK_Q16_ONE / TR_TICKS;
}

void lk_transition_tick(lk_core *c) {
  if (c == 0)
    return;
  if (c->tr.active == 0)
    return;
  c->tr.prog_q16 += c->tr.step_q16;
  if (c->tr.prog_q16 >= LK_Q16_ONE) {
    c->tr.prog_q16 = LK_Q16_ONE;
    c->tr.active = 0;
  }
}

/* The entry transition as state (contract in leafos_core.h): one field by
 * index, so a host reads the sweep without a struct layout crossing the wasm
 * boundary. Fields the record does not have answer -1 (unknown), never a
 * plausible-looking zero. Pure read: no render, no tick, no allocation. */
int32_t lk_transition_field(const lk_core *c, int32_t field) {
  if (c == 0)
    return -1;
  switch (field) {
  case 0:
    return c->tr.active != 0 ? 1 : 0;
  case 1:
    return (int32_t)c->tr.kind;
  case 2:
    return (int32_t)c->tr.from;
  case 3:
    return (int32_t)c->tr.to;
  case 4:
    return c->tr.prog_q16;
  default:
    return -1;
  }
}
