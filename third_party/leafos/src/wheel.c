/* wheel.c — IQS7222A absolute-slider glue into lk_core (LEAFOS S3).
 *
 * The pin owns the model: nt_wheel has seam unwrap, detents and hysteresis;
 * nt_scroll turns velocity into content travel (docs/RADIAL_OS.md §11).
 * This TU owns only the per-core context, the shared odometer, detent edges,
 * and the slider-units -> permille conversion. No second low-pass: the sensor
 * filters on-chip; no radius test: one dimension; no audible click: a host
 * concern. Integer only, no heap/libm/clock.
 *
 * Storage is a type pun over int32_t words in lk_core so leafos_core.h stays
 * compilable without the nautilus include path; the static asserts and
 * -fno-strict-aliasing are its tripwires. period == 0 is inert everywhere:
 * no model push and no division. */
#include "leafos_core.h"

/* src/input.c: the context-parameter switch, minus the odometer. */
void lk_apply_param(lk_core *c, int32_t steps);

#include <stddef.h>

#include "nautilus/nt_scroll.h"
#include "nautilus/nt_wheel.h"

/* Size catches a context that grows; alignment catches one the words cannot hold. */
_Static_assert(sizeof(nt_wheel_t) == (size_t)LK_WHEEL_CTX_WORDS * sizeof(int32_t),
               "LK_WHEEL_CTX_WORDS no longer matches sizeof(nt_wheel_t)");
_Static_assert(_Alignof(nt_wheel_t) <= _Alignof(int32_t),
               "nt_wheel_t needs stronger alignment than its word storage");

/* Same two tripwires for the scroll context. */
_Static_assert(sizeof(nt_scroll_t) ==
                   (size_t)LK_SCROLL_CTX_WORDS * sizeof(int32_t),
               "LK_SCROLL_CTX_WORDS no longer matches sizeof(nt_scroll_t)");
_Static_assert(_Alignof(nt_scroll_t) <= _Alignof(int32_t),
               "nt_scroll_t needs stronger alignment than its word storage");

/* One detent is one item; divisor 1 keeps stage 0 exact. */
#define LK_SCROLL_STEPS_PER_ITEM 1

/* The overlay: identical address, the nautilus type on top. */
static nt_wheel_t *wheel(lk_core *c) {
  return (nt_wheel_t *)(void *)c->wheel_ctx;
}

static const nt_wheel_t *wheel_const(const lk_core *c) {
  return (const nt_wheel_t *)(const void *)c->wheel_ctx;
}

/* The scroll overlay, identical pattern and identical reason. */
static nt_scroll_t *scroll(lk_core *c) {
  return (nt_scroll_t *)(void *)c->scroll_ctx;
}

static const nt_scroll_t *scroll_const(const lk_core *c) {
  return (const nt_scroll_t *)(const void *)c->scroll_ctx;
}

/* Inverse of nt_wheel's quantise, with FLOOR division: travelling backwards
 * counts each click instead of stalling one short. Overflow needs ~22M turns
 * in one session and wraps rather than corrupting memory. */
static int32_t detent_index_of(int32_t odometer, int32_t detents) {
  int32_t num = odometer * detents;
  int32_t q = num / LK_WHEEL_RANGE;

  if (num % LK_WHEEL_RANGE < 0)
    q -= 1; /* floor, not truncation */
  return q;
}

void lk_wheel_config(lk_core *c, int32_t period, int32_t detents,
                     int32_t reversal) {
  int32_t d;
  int32_t r;
  if (c == 0)
    return;
  /* Mirror nautilus's clamp: the edge counter must not divide by a value
   * the library never accepted. */
  d = detents;
  if (d < 1)
    d = 1;
  else if (d > LK_WHEEL_RANGE)
    d = LK_WHEEL_RANGE;
  /* Mirror nt_wheel_init's reversal clamp so readback names the value in use. */
  r = reversal;
  if (r < 0)
    r = 0;
  else if (r > NT_WHEEL_UNITS)
    r = NT_WHEEL_UNITS;

  /* Replaces the context: old position, velocity window and carry are in
   * old units, so a reconfiguration is a clean arm, not a live retune. */
  nt_wheel_init(wheel(c), period, (int)d, r);
  /* Re-arm the staged model too: its carry is measured against THIS wheel's
   * detents. STAGES is the discrete gear ladder a clicky device wants. */
  nt_scroll_init(scroll(c), LK_SCROLL_STEPS_PER_ITEM, NT_SCROLL_MODEL_STAGES);
  c->wheel_detents = d;
  c->wheel_reversal = r;
  c->wheel_detent_pos = 0;
  c->wheel_detent_last = 0;
  c->wheel_detent_pending = 0;
}

int32_t lk_wheel_sample(lk_core *c, int32_t pos, int32_t touching) {
  int32_t steps;
  if (c == 0)
    return 0;
  /* Reject, do not clamp: an out-of-range register value is a transport
   * error, and clamping it would invent up to half a turn of phantom travel. */
  if (pos < 0 || pos > LK_WHEEL_POS_MAX)
    return 0;

  /* One tick per sample: LK_TICK_HZ is the model's only clock. */
  steps = nt_wheel_push(wheel(c), pos, touching != 0, 1u);
  if (steps == 0)
    return 0;

  /* The same odometer LK_EV_ROTATE feeds: no wheel-specific consumer path. */
  c->reg.motion.pos_steps += steps;

  /* Tap selects, turn changes the parameter (owner directive). The web host
   * never sends LK_EV_ROTATE, so this line is its only route to volume/seek.
   * lk_apply_param must not touch pos_steps, advanced above. */
  lk_apply_param(c, steps);

  /* Detent edges bank until the bridge reads and clears them, so a page
   * that never reads loses nothing mid-frame. */
  c->wheel_detent_pos += steps;
  {
    const int32_t idx =
        detent_index_of(c->wheel_detent_pos, c->wheel_detents);
    c->wheel_detent_pending += idx - c->wheel_detent_last;
    c->wheel_detent_last = idx;
  }
  return steps;
}

int32_t lk_wheel_velocity(const lk_core *c) {
  if (c == 0)
    return 0;
  return nt_wheel_velocity(wheel_const(c));
}

int32_t lk_wheel_take_detents(lk_core *c) {
  int32_t n;
  if (c == 0)
    return 0;
  n = c->wheel_detent_pending;
  c->wheel_detent_pending = 0;
  return n;
}

/* ── The staged path: velocity -> items (nt_scroll) ─────────────────────── */

int32_t lk_wheel_period(const lk_core *c) {
  if (c == 0)
    return 0;
  return wheel_const(c)->period;
}

/* Readback is the CLAMPED value the library runs with, not the raw argument. */
int32_t lk_wheel_detents_cfg(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->wheel_detents;
}

int32_t lk_wheel_reversal(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->wheel_reversal;
}

int32_t lk_wheel_vel_pm(const lk_core *c) {
  const int32_t period = lk_wheel_period(c);
  int64_t v;
  /* No period means no revolution to measure against: 0, not a guess. */
  if (period <= 0)
    return 0;
  v = (int64_t)nt_wheel_velocity(wheel_const(c));
  /* vel_pm = velocity * 1000 / period; truncate toward zero, symmetric in +/-. */
  return (int32_t)((v * 1000) / (int64_t)period);
}

int32_t lk_wheel_scroll(lk_core *c, int remaining_items, unsigned dt_ticks) {
  int32_t steps;
  if (c == 0)
    return 0;
  /* Drain the edge bank in both branches: a mid-session reconfiguration
   * must not leave a stale edge to spend on the first push. */
  steps = lk_wheel_take_detents(c);
  if (lk_wheel_period(c) <= 0)
    return 0; /* inert: no push, no division; an inert nautilus emitted no steps. */
  return nt_scroll_push(scroll(c), (int)steps, lk_wheel_vel_pm(c),
                        remaining_items, dt_ticks);
}

int lk_wheel_scroll_stage(const lk_core *c) {
  if (c == 0)
    return 0;
  return nt_scroll_stage(scroll_const(c));
}

int lk_wheel_scroll_fast(const lk_core *c) {
  if (c == 0)
    return 0;
  return nt_scroll_fast(scroll_const(c));
}

int lk_wheel_scroll_out(const lk_core *c) {
  if (c == 0)
    return 0;
  return nt_scroll_out(scroll_const(c));
}

int lk_wheel_scroll_click_ticks(const lk_core *c) {
  if (c == 0)
    return NT_SCROLL_CLICK_BASE;
  return nt_scroll_click_ticks(scroll_const(c));
}

int32_t lk_wheel_scroll_gap_pm(const lk_core *c) {
  if (c == 0)
    return 0;
  return nt_scroll_gap_pm(scroll_const(c));
}
