/* wheel.c — the IQS7222A absolute slider, wired into the core (LEAFOS S3).
 *
 * WHAT THIS FILE IS. glue, and only glue. The ring is a 4-fang capacitive
 * slider that reports an ABSOLUTE position (0..Slider Resolution); the whole
 * model — circular seam unwrap, detent quantisation, direction-reversal
 * hysteresis, velocity — lives in nautilus/nt_wheel.c (the pin, read-only,
 * shared with the device firmware). Three things are genuinely this file's
 * job and nothing else is:
 *
 *   1. the CONTEXT lives in the caller's arena (lk_core), not in a
 *      file-scope static, so two cores in one process cannot share a wheel
 *      and two runs of the same sample sequence are identical (AGENTS.md §2);
 *   2. the ODOMETER: the steps nt_wheel emits feed the same
 *      reg.motion.pos_steps counter LK_EV_ROTATE feeds, so every consumer of
 *      the rotation odometer works unchanged;
 *   3. the CLICK EDGES: nautilus reports grid steps, the page wants "a
 *      detent was crossed, this way". Edge counting is a division away, but
 *      it is the kind of division that drifts if it is done twice in two
 *      places, so it is done once, here, against the same grid nautilus
 *      quantised to.
 *
 * NO SMOOTHING, NO RADIUS, NO CLICK. The IQS7222A filters the position
 * on-chip by movement speed (datasheet 6.1), so a second low-pass here would
 * fight it and add lag; a slider has one dimension, so there is no annulus
 * hit test to invent (nt_wheel.h, decisions 16-17); and whether a click is
 * audible is a platform concern, so this file reports the edge and plays
 * nothing.
 *
 * STORAGE. lk_core holds the nt_wheel_t as LK_WHEEL_CTX_WORDS int32_t words,
 * because include/leafos/leafos_core.h must stay compilable without the
 * nautilus include path (the wasm parity gate syntax-checks a TU that
 * includes it with only the gfx include dir). The overlay below is therefore
 * a type pun; the two _Static_asserts are the tripwire that makes a nautilus
 * layout change a build error instead of silent corruption, and CMakeLists
 * builds THIS file with -fno-strict-aliasing so the pun is not an
 * optimisation gamble. nt_wheel_t has no pointer members and no float, so the
 * bytes are plain integers on every ABI.
 *
 * Integer-only, no heap, no libm, no RNG, no wall clock: position in, steps
 * out, ticks in. That is what lets the module link under -nostdlib with no
 * math symbols in it at all.
 *
 * ── THE STAGED PATH (nt_scroll) ─────────────────────────────────────────
 *
 * nt_wheel answers "how far did the finger turn and how fast"; it does NOT
 * answer "how far should the CONTENT move". That is nautilus/nt_scroll
 * (docs/NT_SCROLL.md in the pin, RADIAL_OS.md §5 gives it the noun), and this
 * file is its one call site: lk_wheel_scroll() drains the detent edges, converts
 * the wheel's velocity into the model's unit, and returns the signed item
 * count the consumer should move.
 *
 * THE CONVERSION IS THE PART THAT IS EASY TO GET WRONG, so it is stated once
 * here and nowhere else:
 *
 *   nt_wheel_velocity()  slider position units per tick  (hardware-scaled)
 *   nt_scroll wants      permille of a revolution per tick
 *
 *   vel_pm = velocity * 1000 / period
 *
 * `period` is the sensor's Slider Resolution (nt_wheel_t.period, the
 * IQS7222A's "Slider Resolution" field) — the only place one full turn is
 * measured in slider units, which is exactly why this division lives in the
 * TU that owns the hardware constant and not in the model. The product is
 * int64: `velocity * 1000` is a product of two int32 quantities and is not
 * assumed to fit int32 (RADIAL_OS.md / AGENTS.md §2: widen, never guess).
 *
 * PASSING SLIDER UNITS WOULD BE WRONG AND WOULD LOOK ALMOST RIGHT: a rung of
 * the model's ladder (8 permille) is 33 slider units at period 4080 and 2 at
 * period 240, so an unconverted threshold is a different feel on every panel.
 *
 * INERT WHEN UNCONFIGURED. period == 0 means the page never read the sensor's
 * configuration, and nautilus is inert there too (never divides by it). The
 * staged path inherits that exactly: no model push, no division, out = 0.
 */
#include "leafos_core.h"

/* src/input.c: the context-parameter switch, minus the odometer. */
void lk_apply_param(lk_core *c, int32_t steps);

#include <stddef.h>

#include "nautilus/nt_scroll.h"
#include "nautilus/nt_wheel.h"

/* The storage contract (see "STORAGE" above). Size catches a context that
 * grows; alignment catches a context that would need more than the int32_t
 * words give it. */
_Static_assert(sizeof(nt_wheel_t) == (size_t)LK_WHEEL_CTX_WORDS * sizeof(int32_t),
               "LK_WHEEL_CTX_WORDS no longer matches sizeof(nt_wheel_t)");
_Static_assert(_Alignof(nt_wheel_t) <= _Alignof(int32_t),
               "nt_wheel_t needs stronger alignment than its word storage");

/* The scroll context's two tripwires, same rule (see LK_SCROLL_CTX_WORDS). */
_Static_assert(sizeof(nt_scroll_t) ==
                   (size_t)LK_SCROLL_CTX_WORDS * sizeof(int32_t),
               "LK_SCROLL_CTX_WORDS no longer matches sizeof(nt_scroll_t)");
_Static_assert(_Alignof(nt_scroll_t) <= _Alignof(int32_t),
               "nt_scroll_t needs stronger alignment than its word storage");

/* STEPS PER ITEM. One detent is one item (RADIAL_OS.md §4: "a detent is a step
 * in the GRID"); the ring's item count is what the ring owns and it never
 * enters this division. divisor 1 also makes the slow path exact rather than
 * merely close: out == steps at stage 0, with no carry to lose. */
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

/* Detent index for the grid odometer: floor(odometer * detents / grid), with
 * FLOOR division so travelling backwards counts one click at a time instead
 * of rounding towards zero and stalling a click short (the same convention
 * nt_wheel's own detent_index uses, which is what keeps the two agreeing).
 *
 * This is the inverse of the mapping nt_wheel used to quantise: it emits
 * floor(detent_index * RANGE / detents) grid steps, so re-deriving the index
 * from an accumulated grid position gives back the click that was crossed,
 * for a dividing count exactly and for a non-dividing count (7, 10, 20 …)
 * at the same 13-or-14-step schedule the library documents.
 *
 * Overflow: the odometer is a signed grid position (96 per turn), so an
 * int32 overflow needs ~22 million turns of continuous rotation in one
 * session; not a reachable state, and it wraps rather than corrupts memory. */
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
  /* nautilus clamps instead of failing (init cannot report), so the mirror
   * has to clamp on the same boundaries or the edge counter would divide by
   * a number the library never accepted. */
  d = detents;
  if (d < 1)
    d = 1;
  else if (d > LK_WHEEL_RANGE)
    d = LK_WHEEL_RANGE;
  /* The hysteresis the library will actually run with: 0 = OFF, and more
   * than a turn of dead band is a stuck wheel, not a configuration, so
   * nt_wheel_init clamps it to NT_WHEEL_UNITS. Mirror the SAME rule, or a
   * host reading it back would tune against a number the wheel never had. */
  r = reversal;
  if (r < 0)
    r = 0;
  else if (r > NT_WHEEL_UNITS)
    r = NT_WHEEL_UNITS;

  /* REPLACES the context: the accumulated position, the velocity window and
   * the carry are all in old units (or meaningless), so a reconfiguration is
   * a clean arm rather than a live retune. A page configures from the sensor
   * configuration it just read, before the first sample. */
  nt_wheel_init(wheel(c), period, (int)d, r);
  /* The staged model is armed with the wheel and for the same reason: its
   * carry is a remainder measured against THIS wheel's detents, so keeping it
   * across a reconfiguration would credit travel from a different device. A
   * re-init is the module's own documented answer (NT_SCROLL.md §3/§8: "no
   * spelling for a live divisor change" — re-init per screen). Model: STAGES,
   * the discrete gear ladder, which is what a device with an audible detent
   * click wants (NT_SCROLL.md §6). */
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
  /* Reject, do not clamp: a position outside the register's range is a
   * transport error or a saturated wire value, not a reading. nautilus would
   * clamp it to the slider's end-points and turn the difference into travel
   * the finger never made (up to half a turn, via the shortest-arc unwrap),
   * which is a phantom click. Rejecting costs one sample; clamping invents
   * motion. (In-range-but-past-period values are nautilus's business and it
   * clamps those itself, by contract.) */
  if (pos < 0 || pos > LK_WHEEL_POS_MAX)
    return 0;

  /* One tick per sample: the core's fixed logical rate (LK_TICK_HZ) is the
   * only clock the model has, and the wheel path is sampled once per tick by
   * both hosts. */
  steps = nt_wheel_push(wheel(c), pos, touching != 0, 1u);
  if (steps == 0)
    return 0;

  /* The odometer: the very counter LK_EV_ROTATE feeds, so selection, menus
   * and lk_motion_pos keep working with no wheel-specific branch. */
  c->reg.motion.pos_steps += steps;

  /* AND THE PARAMETER (v0.12.0). The wheel is the only physical control that
   * reports an absolute angle, so on the device "turn the ring" and "rotate" are
   * the same gesture — a TAP selects a sector, a TURN moves the number (owner
   * directive: "tap the ring and rotating it is just for actions like volume /
   * seek"). Without this line a web drag could never change volume at all: the
   * page feeds the wheel for cadence, and `LK_EV_ROTATE` is a host-only event it
   * never sends. `lk_apply_param` deliberately does NOT touch pos_steps, which
   * was just advanced above. */
  lk_apply_param(c, steps);

  /* Detent edges: the difference of the detent index over the accumulated
   * grid position. Read-and-clear at the bridge (lk_wheel_take_detents), so a
   * page that never reads it simply accumulates edges instead of losing them
   * mid-frame. */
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

/* The other two configured fields, read from the core's own mirrors (contracts
 * in leafos_core.h). Both are the CLAMPED values lk_wheel_config armed, not the
 * raw arguments, because those are what the library is running with. */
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
  /* UNCONFIGURED: there is no "one revolution" to express a rate against, and
   * the rung a caller compares against would be a different capability on
   * every panel. 0, not a guess, and no division. */
  if (period <= 0)
    return 0;
  v = (int64_t)nt_wheel_velocity(wheel_const(c));
  /* vel_pm = velocity * 1000 / period (NT_SCROLL.md §1). Truncating toward
   * zero, so a given speed gives +/- the same magnitude in both directions. */
  return (int32_t)((v * 1000) / (int64_t)period);
}

int32_t lk_wheel_scroll(lk_core *c, int remaining_items, unsigned dt_ticks) {
  int32_t steps;
  if (c == 0)
    return 0;
  /* Read-and-clear whatever the click edges are, in BOTH branches, so a page
   * that configures the wheel mid-session cannot leave a stale edge banked and
   * spend it on the first staged push. */
  steps = lk_wheel_take_detents(c);
  if (lk_wheel_period(c) <= 0)
    return 0; /* UNCONFIGURED: inert. No push, no division (see "THE STAGED
               * PATH" above). The edges are always 0 here too: an inert
               * nautilus emits no steps, so nothing was lost. */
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
