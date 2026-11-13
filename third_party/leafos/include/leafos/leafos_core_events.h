/* leafos_core_events.h — the S2 input event set (LEAFOS S2 / KIN_SPEC O7).
 *
 * Contract: the core owns this vocabulary; every host maps its own device
 * onto it. The two hosts in tree are the browser simulator (wheel / click /
 * P / 1 / 2) and the IQS7222C slider outputs (position regs 0x14 / 0x15,
 * gesture-status regs 0x16 / 0x17 — NOTE: A-era register detail, needs
 * re-deriving from C's documentation, see KIN_SPEC O7) — both maps live
 * in host/sim_input.h,
 * never here.
 *
 * SEAM RULE (O7): ROTATE deltas are HOST-UNWRAPPED. The host owns the
 * 0-degree / 360-degree seam (see lk_host_unwrap in host/sim_input.h) and
 * hands the core a signed step count that already crosses the seam. The
 * core only ever adds: motion.pos += a. It never wraps, unwraps, or
 * compares against a range, so no seam logic can drift between hosts.
 *
 * Units: ROTATE / SWIPE steps are device steps in the host's own grid
 * (browser sim: 96 steps per wheel turn; IQS7222C path: the same 96-step
 * grid after scaling the 0..Resolution slider range). The core treats them
 * as plain integers.
 */
#ifndef LEAFOS_CORE_EVENTS_H
#define LEAFOS_CORE_EVENTS_H

#include <stdint.h>

typedef enum {
  LK_EV_NONE = 0,
  /* a = signed host-unwrapped delta steps (may exceed one turn);
   * b = signed per-tick velocity hint, 0 when unknown; c = reserved, 0. */
  LK_EV_ROTATE = 1,
  /* TAP defaults to play / pause: a = 0 toggles play state. a = 1 selects
   * the next screen, a = 2 the previous screen. b, c reserved, 0. */
  LK_EV_TAP = 2,
  /* a = target id (same ids as TAP); b = hold length in ticks; c = 0.
   * Host-derived from held level: the IQS7222C reports no long-press
   * gesture (only Tap / Swipe / Flick in regs 0x16 / 0x17 — NOTE: A-era
   * register detail, re-derive from C's docs), so the host
   * counts ticks while Busy stays set (see lk_iqs_hold). */
  LK_EV_LONGPRESS = 3,
  /* a = signed horizontal steps (>0 next screen, <0 previous);
   * b = signed vertical steps (>0 volume up, <0 volume down);
   * c = flick flag: LK_EV_SWIPE_FLICK when the on-chip FLICK bit (not
   * SWIPE) produced this event. The core treats flick as a swipe —
   * there is deliberately no LK_EV_FLICK in this vocabulary. */
  LK_EV_SWIPE = 4,
  /* Host held-state marker: a = ticks held while nothing else changed.
   * The core records it (held_ticks); S2 draws no gesture from it yet. */
  LK_EV_TICK_HOLD = 5,
  /* Battery sample: a = level 0..100, b = charging (nonzero), c = reserved.
   * The PMIC/fuel-gauge reading is the PLATFORM's; the core only renders it, and
   * only when a sample has actually arrived (`battery_known`). An out-of-range
   * level is CLAMPED to 0..100 rather than refused: a gauge that reports 105 is
   * a bad sensor, and a visible full battery beats a blank indicator. c is
   * reserved and ignored so a future "time to empty" cannot break old hosts. */
  LK_EV_POWER = 7, /* APPENDED after WHEEL_POS: renumbering an enum is an ABI break */
  /* Absolute slider sample: a = Slider Position (0..LK_WHEEL_POS_MAX),
   * b = touching flag (nonzero = contact), c = reserved, 0.
   *
   * NOT a delta, and that is the point. The IQS7222A is configured as a
   * 4-element self-capacitive slider and reports an absolute 1-D position
   * (0..Slider Resolution), so the seam rule for THIS event is the opposite
   * of LK_EV_ROTATE's: the host hands the register value through untouched
   * and nautilus/nt_wheel owns the unwrap, the detent quantisation, the
   * hysteresis and the velocity (see leafos_core.h, src/wheel.c). A host that
   * pre-differenced the position would be a second implementation of that
   * maths and the two would drift — exactly the defect the ROTATE seam rule
   * exists to avoid, in the other direction.
   *
   * RANGE LIMIT: lk_wasm_event saturates a/b/c to int16, so this path carries
   * positions 0..32767 and a larger range must use lk_wasm_wheel_pos (int32)
   * instead. The datasheet's maximum Slider Resolution is 255*16 = 4080 and
   * NT_WHEEL_MAX_PERIOD is 21845, so no real configuration is affected. An
   * out-of-range position (negative, or past LK_WHEEL_POS_MAX) is REJECTED by
   * lk_wheel_sample rather than clamped, so a saturated or corrupt sample
   * cannot inject motion the sensor never reported. */
  LK_EV_WHEEL_POS = 6
} lk_evtype;

/* SWIPE c-field: on-chip flick marker (IQS7222C gesture-status bit 2 —
 * NOTE: A-era register detail, re-derive from C's docs — regs 0x16 /
 * 0x17). Flick rides as a swipe so no core switch grows a
 * new case; hosts set it, the core ignores it. */
#define LK_EV_SWIPE_FLICK 1

#endif /* LEAFOS_CORE_EVENTS_H */
