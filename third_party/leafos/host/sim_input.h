/* sim_input.h — header-only host input shim (LEAFOS S2).
 *
 * Both input maps live here, never in the core:
 *   (a) browser simulator: wheel steps / click / P / 1 / 2 -> lk_event;
 *   (b) IQS7222C slider outputs (position regs 0x14 / 0x15, gesture-
 *       status regs 0x16 / 0x17) -> the same lk_events.
 *
 * SEAM UNWRAP LIVES HERE. The IQS slider reports a raw position on a
 * circular grid (0 .. range-1); crossing 0 wraps the reading. unwrap
 * folds that wrap into a signed delta, and the accumulator turns a run
 * of raw readings into the pre-unwrapped totals the core adds verbatim.
 * The core never sees a raw angle and owns no range constant.
 */
#ifndef LEAFOS_SIM_INPUT_H
#define LEAFOS_SIM_INPUT_H

#include <stdint.h>

#include "leafos_core_events.h"

/* ---- seam unwrap (host-owned, O7) ---- */

/* Signed shortest-path delta from prev_raw to cur_raw on a circular grid
 * of `range` steps: adding it to prev_raw (mod range) gives cur_raw.
 * Deltas past half a turn are direction-ambiguous on any wheel; hosts
 * poll fast enough that a real gesture never jumps that far per poll. */
static inline int16_t lk_host_unwrap(int prev_raw, int cur_raw, int range) {
  int d;
  if (range <= 0)
    return 0;
  d = cur_raw - prev_raw;
  while (d > range / 2)
    d -= range;
  while (d < -(range / 2))
    d += range;
  return (int16_t)d;
}

/* Running host-side wheel cursor: feed raw readings, read unwrapped
 * deltas for LK_EV_ROTATE. `acc` gathers sub-detent motion the host
 * has not emitted yet (hosts may emit every poll or per detent). */
typedef struct {
  int raw;
  int acc;
  int range;
  int ready;
} lk_wheel_cursor;

static inline void lk_wheel_cursor_init(lk_wheel_cursor *w, int range) {
  if (w == 0)
    return;
  w->raw = 0;
  w->acc = 0;
  w->range = range <= 0 ? 96 : range;
  w->ready = 0;
}

/* Observe one raw reading; returns the unwrapped delta since the last
 * reading (0 on the very first observation — there is no past yet). */
static inline int16_t lk_wheel_observe(lk_wheel_cursor *w, int cur_raw) {
  int16_t d;
  int norm;
  if (w == 0)
    return 0;
  norm = cur_raw % w->range;
  if (norm < 0)
    norm += w->range;
  if (w->ready == 0) {
    w->raw = norm;
    w->ready = 1;
    return 0;
  }
  d = lk_host_unwrap(w->raw, norm, w->range);
  w->raw = norm;
  w->acc += d;
  return d;
}

/* ---- (a) browser-sim maps ---- */

/* Mouse-wheel steps (already signed by the browser) -> ROTATE. */
static inline lk_event lk_sim_wheel(int16_t delta_steps, int16_t vel) {
  lk_event e;
  e.type = (uint16_t)LK_EV_ROTATE;
  e.a = delta_steps;
  e.b = vel;
  e.c = 0;
  return e;
}

/* Click on the stage -> TAP play / pause (the default target). */
static inline lk_event lk_sim_click(void) {
  lk_event e;
  e.type = (uint16_t)LK_EV_TAP;
  e.a = 0;
  e.b = 0;
  e.c = 0;
  return e;
}

/* P -> play / pause; 1 -> next screen; 2 -> previous screen. */
static inline lk_event lk_sim_key(char key) {
  lk_event e;
  e.type = (uint16_t)LK_EV_TAP;
  e.b = 0;
  e.c = 0;
  if (key == '1')
    e.a = 1;
  else if (key == '2')
    e.a = 2;
  else
    e.a = 0;
  return e;
}

/* ---- (b) IQS7222C maps (slider position + gesture status) ---- */

/* Owner part is the IQS7222C: 12 touch channels, two sliders of up to
 * 4 channels each. NOTE: the register-level details below (position /
 * gesture-status reg numbers, Table A.x + section refs, the
 * resolution-register shape, and the NO-wheel-enable reading) were
 * derived from the A datasheet rev v1.7 and need re-deriving from C's
 * documentation before firmware depends on them — C's slider UI
 * documents a wheel-enable option, which would change the ring model
 * (wheel mode vs circular slider; owner decision pending, see KIN_SPEC
 * O7). Grid + unwrap machinery unchanged. The KIN ring is one circular
 * slider layout
 * on slider 0; position -> angle is a host job done below.
 *
 * Slider 0 Position is reg 0x14 (Slider 1 Position is 0x15): a 16-bit
 * position word ranging 0 .. Slider Resolution, where Resolution is
 * bits 8-15 of the Top Speed/Resolution register (0xB002 for slider 0,
 * 0xB102 for slider 1; an 8-bit value x16 pixels — §6.1, Table A.29).
 * The host scales that range onto the shared 96-step grid and feeds
 * the EXISTING lk_wheel_cursor unwrap machinery above: the part has
 * zero wrap / angle-counter semantics, so the seam stays host-owned.
 *
 * Slider 0 Gesture Status is reg 0x16 (slider 1 is 0x17; Table A.6):
 *   bit 0 Tap | bit 1 Swipe | bit 2 Flick | bit 5 Negative (direction:
 *   0 positive / 1 negative) | bit 6 Gesture Event | bit 7 Busy.
 * Gestures are enabled per bit in Gesture Setup 0 (0xB009 / 0xB109:
 * bit 0 Tap, bit 1 Swipe, bit 2 Flick; Table A.33, §6.2) — Single Tap /
 * Swipe / Flick detection is on-chip. Tap + Swipe can report together
 * on release (App. B.2), so one status word drains to up to two events.
 * LONGPRESS is NOT on-chip: it stays host-derived from held level
 * (Busy / hold ticks), same threshold shape as before. */

/* Register addresses (memory map, §9 / App. A). */
#define LK_IQS_REG_POS0 0x14u
#define LK_IQS_REG_POS1 0x15u
#define LK_IQS_REG_GEST0 0x16u
#define LK_IQS_REG_GEST1 0x17u

/* Gesture-status bits (Table A.6, regs 0x16 / 0x17). */
#define LK_IQS_GEST_TAP (1u << 0)
#define LK_IQS_GEST_SWIPE (1u << 1)
#define LK_IQS_GEST_FLICK (1u << 2)
#define LK_IQS_GEST_NEG (1u << 5)
#define LK_IQS_GEST_EVENT (1u << 6)
#define LK_IQS_GEST_BUSY (1u << 7)

/* Slider position word (regs 0x14 / 0x15, 0 .. resolution) scaled onto
 * the shared 96-step grid, then unwrapped -> ROTATE. `resolution` is
 * the live Slider Resolution value (0xB002 / 0xB102 bits 8-15, x16); a
 * zero (unprogrammed setup) falls back to 96 so a raw grid passes
 * through. The ring endpoint (pos == resolution) clamps to grid 95,
 * adjacent to 0 across the host-owned seam. */
static inline lk_event lk_iqs_slider(lk_wheel_cursor *w, uint16_t pos,
                                     uint16_t resolution) {
  uint32_t grid;
  int16_t d;
  lk_event e;
  if (resolution == 0u)
    resolution = 96u;
  if (pos > resolution)
    pos = resolution;
  grid = ((uint32_t)pos * 96u) / (uint32_t)resolution;
  if (grid > 95u)
    grid = 95u;
  d = lk_wheel_observe(w, (int)grid);
  e.type = (uint16_t)LK_EV_ROTATE;
  e.a = d;
  e.b = d;
  e.c = 0;
  return e;
}

/* Direction of an on-chip swipe / flick from the Negative bit (+1 steps
 * for positive, -1 for negative). The part reports occurrence plus
 * direction, not distance; one step per report is the host contract —
 * the core switches screen on the sign (see lk_apply_event). */
static inline int16_t lk_iqs_gest_dir(uint16_t gest) {
  return (gest & LK_IQS_GEST_NEG) != 0u ? (int16_t)-1 : (int16_t)1;
}

/* Drain one gesture-status word (regs 0x16 / 0x17) into lk_events.
 * At most two events: flick (bit 2) else swipe (bit 1) first — the two
 * are the same motion reported once (§6.2: flick on release before the
 * Maximum Swipe Time, otherwise swipe) — then tap (bit 0) last, so the
 * App. B.2 tap-during-swipe pair arrives as SWIPE, TAP in order.
 * FLICK has no core event of its own (see leafos_core_events.h): it
 * rides as SWIPE with c = LK_EV_SWIPE_FLICK. Returns events written. */
static inline int lk_iqs_gesture(uint16_t gest, lk_event *out, int cap) {
  int n = 0;
  if (out == 0 || cap <= 0)
    return 0;
  if ((gest & (uint16_t)LK_IQS_GEST_FLICK) != 0u) {
    if (n >= cap)
      return n;
    out[n].type = (uint16_t)LK_EV_SWIPE;
    out[n].a = lk_iqs_gest_dir(gest);
    out[n].b = 0;
    out[n].c = (int16_t)LK_EV_SWIPE_FLICK;
    n++;
  } else if ((gest & (uint16_t)LK_IQS_GEST_SWIPE) != 0u) {
    if (n >= cap)
      return n;
    out[n].type = (uint16_t)LK_EV_SWIPE;
    out[n].a = lk_iqs_gest_dir(gest);
    out[n].b = 0;
    out[n].c = 0;
    n++;
  }
  if ((gest & (uint16_t)LK_IQS_GEST_TAP) != 0u) {
    if (n >= cap)
      return n;
    out[n].type = (uint16_t)LK_EV_TAP;
    out[n].a = 0;
    out[n].b = 0;
    out[n].c = 0;
    n++;
  }
  return n;
}

/* Held level -> LONGPRESS (host-derived: the part reports no long-press
 * gesture, so the host counts ticks while Busy, Table A.6 bit 7, stays
 * set). Past LK_IQS_HOLD_TICKS the host emits LONGPRESS; otherwise a
 * TICK_HOLD marker so the core records held_ticks. Tap comes from the
 * gesture-status word above, never from here. */
#define LK_IQS_HOLD_TICKS 30

static inline lk_event lk_iqs_hold(int16_t hold_ticks) {
  lk_event e;
  e.c = 0;
  if (hold_ticks > LK_IQS_HOLD_TICKS) {
    e.type = (uint16_t)LK_EV_LONGPRESS;
    e.a = 0;
    e.b = hold_ticks;
  } else {
    e.type = (uint16_t)LK_EV_TICK_HOLD;
    e.a = hold_ticks;
    e.b = 0;
  }
  return e;
}

#endif /* LEAFOS_SIM_INPUT_H */
