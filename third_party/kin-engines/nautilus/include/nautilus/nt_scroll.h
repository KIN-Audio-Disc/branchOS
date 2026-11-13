#pragma once

/*
 * nt_scroll.h — velocity staging: how far the CONTENT should move for a given
 * finger speed. INTEGER ONLY.
 *
 * THE GAP THIS FILLS. nt_wheel.h answers "how far did the finger turn, and how
 * fast" and stops there. nt_polar_i.h / nt_polar.h answer "which item is
 * selected". Neither answers "how far should the list move", and putting that
 * in either one makes the wrong module own the wrong noun: a cursor that
 * accelerates is a cursor that has to know about catalogues, and a menu that
 * accelerates cannot be shared by two consumers with different feels. This
 * module is the layer between them, and it knows about NONE of them: no items,
 * no sectors, no screens, no cursor. It takes a push and a speed and returns a
 * signed item count. The contract is docs/NT_SCROLL.md; this header is the
 * reasoning behind it.
 *
 * THREE BEHAVIOURS, from the 2001 device this input is modelled on:
 *
 *   1. a slow, light turn moves one item at a time — no acceleration, no
 *      smoothing, no minimum delta;
 *   2. a fast turn accelerates FASTER than the finger does: content speed is
 *      the finger's speed times a gain that itself rises with speed, so the
 *      response is quadratic in finger velocity, not linear (see "WHY
 *      SUPER-LINEAR" below);
 *   3. past a threshold the view stops being a list and collapses to a single
 *      index glyph. This module reports WHEN that happens (nt_scroll_fast) and
 *      how far one push moved (nt_scroll_out); what it looks like is the
 *      renderer's problem.
 *
 *
 * ── UNITS, AND WHY THEY ARE NOT DETENTS ─────────────────────────────────
 *
 * nt_wheel_velocity() is in SLIDER POSITION UNITS PER TICK, which depends on
 * the chip's Slider Resolution. A threshold written in those units would be a
 * different threshold on a different panel for the same finger, so a ladder
 * tuned on one panel would be wrong on the next. Velocity therefore enters
 * here as a RATE IN PERMILLE OF A REVOLUTION PER TICK:
 *
 *     v_pm = velocity * 1000 / period
 *
 * 1000 means one full turn per tick. The caller owns that division because it
 * already knows `period` (it read it from the sensor configuration — see
 * nt_wheel.h, NT_WHEEL_PERIOD_DEFAULT); this module never sees a hardware
 * constant, and the same v_pm means the same finger on any slider resolution.
 *
 * TICKS ARE THE CALLER'S TICK. Nothing here reads a clock; time enters as
 * dt_ticks so the module is deterministic on any host (AGENTS.md §2).
 *
 *
 * ── THE LADDER, AND WHY IT DOUBLES ──────────────────────────────────────
 *
 *     stage   opens at v_pm >=   gain
 *       0          —               1
 *       1          8               2
 *       2         16               4
 *       3         32               8
 *       4         64              16
 *       5        128              32
 *
 * WHY SUPER-LINEAR, AND NOT MERELY FASTER. A module that returned
 * `steps * k` for a constant k would make content speed linear in finger
 * speed: double the finger and the list moves twice as fast, so crossing a
 * 10 000-item catalogue takes exactly half the time, and a finger already at
 * its comfortable maximum gains nothing more. That is the failure mode of
 * every "fast scroll" that still takes a minute to reach Z. Here the gain
 * rises WITH the speed: gain doubles on the same ladder the entry thresholds
 * double on, so at velocity v the content moves ~v^2 while the finger moves
 * ~v. Doubling the finger's speed multiplies travel by ~4 (one gear up), and
 * the *increment* between successive speeds grows too — that second difference
 * is the whole claim, and `scroll-superlinear` asserts it rather than merely
 * asserting "faster moves more". The quadratic is a property of the two
 * ladders multiplying, NOT a fudge factor applied to the output.
 *
 * WHY ONE GEAR PER PUSH. A velocity spike must not jump stage 0 -> 5. Each
 * gear is a ~2x change in content speed, so a skip is a visible lurch; going
 * through the gears costs 4 more pushes (67 ms at 60 Hz) and is invisible,
 * while a skip is the kind of jump that reads as a dropped frame. Skipping
 * also makes the reached stage depend on the sampling rate, which would make
 * the feel different on a 30 Hz host.
 *
 * WHY THE EXIT IS AT THREE QUARTERS, NOT AT THE ENTRY (hysteresis). A finger
 * resting near a threshold puts v_pm on both sides of it every tick. With a
 * single threshold the stage oscillates at the tick rate and the user hears
 * and sees stutter — the audible click cadence changes twice per second for no
 * reason. So entering stage k needs v_pm >= enter(k) (`v_pm * 4 >= enter * 4`)
 * while leaving it needs `v_pm * 4 < enter(k) * 3`: the band between 3/4 and
 * 1 of the threshold is sticky, and a finger hovering on the boundary produces
 * ZERO stage changes. This is the same reasoning as nt_wheel's
 * direction-reversal hysteresis, and it is equally load-bearing:
 * `scroll-hysteresis` prints the change count with hysteresis (0) and with it
 * disabled (churn) over the same 200-push input, so the band is proven live
 * rather than decorative. hyst_num/hyst_den are public fields precisely so
 * that positive control is a field write (set both to 4 = no band) and not a
 * #ifdef in the module.
 *
 * WHY DECAY IS THE CALLER'S TICKS. Stage is sticky on purpose, so something
 * has to bring it back down without a push that reports motion. After
 * NT_SCROLL_DECAY_TICKS of no activity (no steps AND no velocity) the stage
 * falls one gear per push until 0 — one per push, not one per tick, so a
 * coalesced frame cannot drop four gears at once. A push of (steps 0, vel 0)
 * still counts as time passing, which is what lets a caller whose finger has
 * stopped keep ticking without inventing motion.
 *
 *
 * ── THE CARRY: NO MOTION IS LOST ────────────────────────────────────────
 *
 *     acc += steps * gain        where gain = 1 << stage
 *     out  = acc / divisor       truncating toward zero
 *     acc -= out * divisor
 *
 * `divisor` is the caller's steps-per-item (a 96-detent wheel driving a
 * 12-item ring is divisor = 8). Truncating `steps * gain` per push instead —
 * the obvious implementation — is the defect this module exists to prevent:
 * at divisor 8, a slow turn of one step per push would emit 1/8 of an item as
 * 0 and lose it, so a full detent of travel moves the list not at all. The
 * carried remainder makes the map exact: after T steps of gain-weighted travel
 * the emitted count is exactly trunc(T / divisor), whatever the push size and
 * whatever gear boundary the finger crossed mid-turn.
 *
 * THE CARRY IS SCALED, NOT PLAIN. The CONTINUOUS model needs a fractional gain
 * (see below), and a fractional gain multiplied into whole-item arithmetic
 * would round away a little on every push. So the accumulator is held in
 * Q8-of-an-item units: gain is `gain_q8` (256 = 1.0) and the divisor is 256 *
 * divisor, which is the same fraction on both sides of the division. In the
 * STAGES model gain_q8 is exactly (1 << stage) * 256, so the two formulations
 * produce the same `out` and the same carry; the printed formula above is the
 * Q8 one divided through by 256, and it is what a reviewer should check.
 *
 *
 * ── INDEX MODE: ENTER, DWELL, EXIT ──────────────────────────────────────
 *
 * Past an index threshold the view stops being a list. `fast` is a hysteresis
 * + dwell state machine, not a threshold test, because a bare `stage >= 3`
 * flickers:
 *
 *   enter  stage >= NT_SCROLL_INDEX_STAGE AND remaining_items >=
 *          NT_SCROLL_INDEX_MIN_ITEMS. A five-item menu must never collapse to
 *          a letter index — there is nothing to index, and the glyph would be
 *          a lie about how much content is off-screen.
 *   hold   leaving needs NT_SCROLL_INDEX_DWELL pushes whose RESULTING stage is
 *          below NT_SCROLL_INDEX_STAGE - 1. There is deliberately no separate
 *          "minimum hold" counter: because the ladder moves one gear per push,
 *          reaching a low stage at all costs pushes, so the dwell is already
 *          guaranteed by the gear rule. A second counter would be a second
 *          mechanism for one guarantee, and the two would eventually disagree.
 *          Speeds inside the hysteresis band (stage == INDEX_STAGE - 1) reset
 *          the counter, so a mid-speed finger holds the index indefinitely —
 *          the view must not flicker back to a list between two fast flicks.
 *   exit   after NT_SCROLL_INDEX_DWELL such pushes.
 *
 * EDGE CASE, STATED RATHER THAN GUESSED: a list that SHRINKS below
 * INDEX_MIN_ITEMS while `fast` is latched does NOT evict index mode. Only the
 * speed does. `remaining_items` is the caller's belief, and the module will not
 * tear the view down on a belief that changes per frame; a caller that knows
 * the list really ended can re-init. See docs/NT_SCROLL.md §4.
 *
 * The glyph to display is the caller's function of nt_scroll_out() — the module
 * reports the DISTANCE crossed, never the character (fonts are renderer work).
 *
 *
 * ── CLICK CADENCE (reported, never played) ──────────────────────────────
 *
 * The audible detent click is a platform concern (decision 17, nt_wheel.h), so
 * nothing here plays anything. But the cadence is model state, because a click
 * that does not shorten with the gear makes the device sound broken:
 *
 *     click_ticks = max(NT_SCROLL_CLICK_MIN, NT_SCROLL_CLICK_BASE >> stage)
 *     gap_pm      = click_ticks * 1000 / NT_SCROLL_CLICK_BASE
 *
 * gap_pm lets a platform sharpen or brighten the sample as the cadence
 * shortens without re-deriving the ladder. At the top stage the shift falls
 * below CLICK_MIN and the clamp binds — which the gate checks by proving the
 * clamp is reached, not merely by stating it.
 *
 *
 * ── TWO MODELS, ONE BEHAVIOUR ───────────────────────────────────────────
 *
 * `model` selects the gain SHAPE inside a stage, never the stage ladder:
 *
 *   NT_SCROLL_MODEL_STAGES      gain is 1 << stage, constant within a gear.
 *                               The discrete ladder, with an audible click on
 *                               each gear change to mask it.
 *   NT_SCROLL_MODEL_CONTINUOUS  gain is interpolated linearly in v_pm between
 *                               3/4 of the current stage's entry threshold
 *                               (gain = 1 << (stage-1)) and the threshold
 *                               itself (gain = 1 << stage), in Q8. For a device
 *                               with no click to mask the transition: content
 *                               speed then has no steps in it at all (it is
 *                               still piecewise-linear, not smooth, because the
 *                               stage ladder is still discrete).
 *
 * Both are recorded because the 2001 patents covered both "distinct stages or
 * continuous increments"; the choice is a FEEL decision, not a correctness one,
 * so both are shipped and both are gated.
 *
 *
 * ── EVERY NUMBER HERE IS PROVISIONAL AND NOT MEASURED ───────────────────
 *
 * The thresholds (8, 16, 32, 64, 128), the 3/4 hysteresis, the 12-push dwell,
 * the 30-tick decay, CLICK_BASE 32 and CLICK_MIN 2 are set from the SHAPE of
 * the response — doubling, hysteresis at three quarters, one gear per push —
 * NOT from a finger on the IQS7222A. None of them may be quoted as tuned. That
 * is exactly why the ladder base (enter_pm) and the hysteresis ratio
 * (hyst_num/hyst_den) are public fields: retuning is a field write between
 * pushes, and the shape survives any retune because the rungs are a shift of
 * the base, not a table. See docs/NT_SCROLL.md §8.
 *
 *
 * ── WHAT THIS MODULE DOES NOT DO ─────────────────────────────────────────
 *
 * No items, no sectors, no screens, no selection (that is nt_polar_i's noun).
 * No audio. No inertia after release: the original device was direct, and if
 * momentum is ever added it belongs HERE, not in the caller, or the two will
 * disagree about where the list is (docs/NT_SCROLL.md §8).
 *
 * INTEGER ONLY: no float, no double, no math.h, no libm, no heap, no file-scope
 * mutable state, no RNG. Widen to int64_t where a product can exceed 32 bits —
 * the carry accumulator and steps * gain are the two, and both stay local
 * temporaries: every STORED field is an int32_t, so the context is a plain
 * int32_t word array a caller can overlay. test_scroll_no_alloc executes the
 * heap half of that claim; test_scroll_determinism executes the "state is the
 * whole input" half.
 */

#include <stdint.h>

/* ── THE LADDER — PROVISIONAL, NOT MEASURED ───────────────────────────── */

/*
 * Top gear. Gain at the top is 1 << 5 = 32x, i.e. one detent covers 32 items.
 * Six gears is what the 2001 device had room for on one menu; it is not a
 * derived number.
 */
#define NT_SCROLL_STAGE_MAX 5

/*
 * v_pm at which stage 1 opens. Stage k (k >= 1) opens at
 * `NT_SCROLL_ENTER_BASE_PM << (k - 1)`, so the thresholds double by
 * construction: 8, 16, 32, 64, 128. The doubling is the point (see WHY
 * SUPER-LINEAR); a linear ladder would make the response merely faster.
 */
#define NT_SCROLL_ENTER_BASE_PM 8

/*
 * Hysteresis, as a ratio: leaving stage k needs
 * `v_pm * hyst_den < enter(k) * hyst_num`, i.e. v_pm below 3/4 of the entry
 * threshold by default. Public fields, so the band is retunable per screen and
 * so `scroll-hysteresis` can disable it by writing 4/4 — a positive control,
 * not a compile-time switch.
 */
#define NT_SCROLL_HYST_NUM 3
#define NT_SCROLL_HYST_DEN 4

/*
 * Ticks of no activity before the stage starts falling, and one gear per push
 * after that. 30 ticks = 500 ms at the 60 Hz tick fixed by AGENTS.md §2.
 */
#define NT_SCROLL_DECAY_TICKS 30

/* ── INDEX MODE — PROVISIONAL, NOT MEASURED ───────────────────────────── */

/* Stage at which the view MAY collapse to an index glyph (gain 8). */
#define NT_SCROLL_INDEX_STAGE 3
/* Below this many remaining items there is nothing to index, so never enter. */
#define NT_SCROLL_INDEX_MIN_ITEMS 32
/* Pushes at a low stage before index mode leaves. 12 ticks = 200 ms at 60 Hz. */
#define NT_SCROLL_INDEX_DWELL 12

/* ── CLICK CADENCE — PROVISIONAL, NOT MEASURED ────────────────────────── */

/* Click period at stage 0, in ticks (32 ticks = 533 ms at 60 Hz). */
#define NT_SCROLL_CLICK_BASE 32
/* Never click faster than this, however high the gear (2 ticks = 33 ms). */
#define NT_SCROLL_CLICK_MIN 2

/* ── FIXED-POINT AND INPUT BOUNDS ─────────────────────────────────────── */

/* Q8 gain scale: 256 = gain 1.0. The carry accumulator lives in these units. */
#define NT_SCROLL_GAIN_Q8_ONE 256

/*
 * Largest divisor accepted. `divisor` is the caller's steps-per-item, so a
 * plausible one is 1 .. 96 (a whole revolution of detents per item); 4096 is
 * two orders of magnitude of headroom and exists only so the scaled carry
 * (divisor * 256) provably stays inside int32 instead of being argued about.
 */
#define NT_SCROLL_DIVISOR_MAX 4096

/*
 * Largest |steps| credited from one push. nt_wheel_push() reports at most
 * NT_WHEEL_RANGE (96) steps per sample, so a push beyond this is a transport
 * error or a caller bug, not a finger. Clamping (rather than wrapping) keeps
 * `steps * gain_q8` and the emitted count bounded, which is what makes "no
 * wrap" a fact instead of a hope: 1024 * 8192 = 2^23, and the scaled carry is
 * below 2^20.
 */
#define NT_SCROLL_STEPS_MAX 1024

/*
 * Largest dt_ticks credited. dt only feeds the inactivity counter, which
 * saturates at NT_SCROLL_DECAY_TICKS, so an absurd value (a coalesced frame, a
 * resumed scheduler) can only mean "long enough" — 240 ticks = 4 s at 60 Hz.
 */
#define NT_SCROLL_DT_MAX 240

/* ── MODEL SELECTOR ───────────────────────────────────────────────────── */

#define NT_SCROLL_MODEL_STAGES 0     /* discrete gears, gain = 1 << stage */
#define NT_SCROLL_MODEL_CONTINUOUS 1 /* gain interpolated within a stage, Q8 */

/*
 * Caller-owned state: 13 int32_t words, 52 bytes on every tested ABI, no
 * pointers, no float, every member 4 bytes so the word overlay of the
 * caller's arena is exact. 13 words rather than 8 on purpose: NT_POLAR_I is
 * 8 because every field there is load-bearing arithmetic; here four of the
 * fields (enter_pm, hyst_num, hyst_den, model) are the FEEL knobs, and a feel
 * knob has to be in the context to be retunable per screen without a rebuild.
 *
 *   divisor    Steps per item, 1 .. NT_SCROLL_DIVISOR_MAX. Never 0: a push
 *              with divisor 0 would divide by zero, so init clamps it to 1.
 *              Changing it live is NOT supported — the carry is a remainder of
 *              the old divisor and would have to be rebased, exactly the
 *              "rebase, not snap" dance nt_wheel_set_detents documents. Re-init
 *              for a new screen instead (docs/NT_SCROLL.md §3, flagged as
 *              underspecified).
 *   stage      Current gear, 0 .. NT_SCROLL_STAGE_MAX.
 *   gain_q8    Q8 gain in force for the push just processed, 256 .. 16384.
 *              The exact value; nt_scroll_gain() floors it to an integer.
 *   carry_q8   Remainder of the last division, in Q8 of an item:
 *              |carry_q8| < 256 * divisor. This is the field that makes a slow
 *              turn exact.
 *   out        Items emitted by the LAST push. nt_scroll_out() reads it, so
 *              the accessor cannot disagree with what push returned.
 *   idle_ticks Ticks of no activity since the last push that moved or had
 *              velocity, saturating at NT_SCROLL_DECAY_TICKS.
 *   enter_pm   v_pm at which stage 1 opens (the ladder's base). Feel knob.
 *   hyst_num   Hysteresis ratio numerator (3 = leave at 3/4). Feel knob.
 *   hyst_den   Hysteresis ratio denominator (4). Feel knob; hyst_num ==
 *              hyst_den disables the band, which is the gate's positive
 *              control. Both are clamped to >= 1 at init so the comparison
 *              cannot be degenerate.
 *   fast       1 while index mode is latched, else 0.
 *   hold       Consecutive pushes whose RESULTING stage was below
 *              NT_SCROLL_INDEX_STAGE - 1 while fast, 0 ..
 *              NT_SCROLL_INDEX_DWELL.
 *   model      NT_SCROLL_MODEL_STAGES or NT_SCROLL_MODEL_CONTINUOUS. Anything
 *              else is clamped to STAGES at init.
 *   reserved   Always 0. Present so a later field does not silently change the
 *              size of a type a consumer overlaid onto an arena.
 */
typedef struct {
	int32_t divisor;
	int32_t stage;
	int32_t gain_q8;
	int32_t carry_q8;
	int32_t out;
	int32_t idle_ticks;
	int32_t enter_pm;
	int32_t hyst_num;
	int32_t hyst_den;
	int32_t fast;
	int32_t hold;
	int32_t model;
	int32_t reserved;
} nt_scroll_t;

/*
 * Configure a context.
 *
 *   divisor  Steps per item, 1 .. NT_SCROLL_DIVISOR_MAX. Clamped, because init
 *            cannot report failure (the nt_wheel_init precedent): 0 and
 *            negatives become 1, which is the identity mapping, so a bad
 *            divisor produces a working module rather than a division by zero.
 *            Too large is clamped to the bound. See "contradiction bounds".
 *   model    NT_SCROLL_MODEL_STAGES or NT_SCROLL_MODEL_CONTINUOUS; anything
 *            else is clamped to STAGES.
 *
 * The ladder, the hysteresis ratio and the dwell are set to the PROVISIONAL
 * defaults above; retune them by field write (they are public on purpose).
 */
void nt_scroll_init(nt_scroll_t *s, int divisor, int model);

/*
 * One push.
 *
 *   steps            Signed grid steps the wheel reported this push (what
 *                    nt_wheel_push returned). Clamped to +-NT_SCROLL_STEPS_MAX.
 *                    Its SIGN is preserved: turning back moves the content
 *                    back. Its magnitude and vel_pm's magnitude are what stage
 *                    the ladder.
 *   vel_pm           Finger velocity in permille of a revolution per tick,
 *                    `nt_wheel_velocity(w) * 1000 / period`. Only the MAGNITUDE
 *                    is used: a fast turn backwards accelerates exactly like a
 *                    fast turn forwards, because the user is spinning just as
 *                    hard and expects the list to cover just as much ground.
 *                    INT32_MIN is handled without negating it in int32.
 *   remaining_items  The caller's count of items still in the list. Below
 *                    NT_SCROLL_INDEX_MIN_ITEMS index mode cannot be entered, so
 *                    a short menu never collapses to a letter. Negative is
 *                    treated as 0 (inert), never as "unknown" and never as a
 *                    reason to fail.
 *   dt_ticks         Ticks since the previous push. Used only for the inactivity
 *                    decay, saturated at NT_SCROLL_DT_MAX; 0 means "no time
 *                    passed", the same as a caller that does not track a clock
 *                    at all.
 *
 * Returns the SIGNED number of ITEMS the content should move this push: 0 when
 * the carry has not filled yet, negative when the finger went back. At
 * divisor 1, stage 0 and one step per push this is exactly +-1 — the slow turn
 * that moves one item — and it is the same value nt_scroll_out() reports.
 *
 * Feed it straight to the consumer of the list (leafos applies it to its own
 * scroll position); this module does not hold an item index, so two callers
 * cannot disagree about where the list is.
 */
int nt_scroll_push(nt_scroll_t *s, int steps, int32_t vel_pm,
		   int remaining_items, unsigned dt_ticks);

/* Items the last push emitted (s->out). The value push returned. */
int nt_scroll_out(const nt_scroll_t *s);

/* Current gear, 0 .. NT_SCROLL_STAGE_MAX. */
int nt_scroll_stage(const nt_scroll_t *s);

/*
 * Gain in force for the last push, as an integer: 1 << stage in the STAGES
 * model. In CONTINUOUS it is the interpolated Q8 gain FLOORED, never rounded:
 * a gain of 1.5 must not read as 2, because 2 is the gain of the next gear and
 * the caller's threshold tests would see a gear that does not exist. The exact
 * value is s->gain_q8.
 */
int nt_scroll_gain(const nt_scroll_t *s);

/* 1 while index mode is latched (the view may collapse to a glyph), else 0. */
int nt_scroll_fast(const nt_scroll_t *s);

/* Ticks between detent clicks at the current gear (see CLICK CADENCE above). */
int nt_scroll_click_ticks(const nt_scroll_t *s);

/* click_ticks * 1000 / CLICK_BASE, so a platform can scale pitch or gain. */
int32_t nt_scroll_gap_pm(const nt_scroll_t *s);

/* ── ABI / contract tripwires ─────────────────────────────────────────── */

/* The word overlay is exact only if every field is one int32_t wide. */
#define NT_SCROLL_CTX_WORDS (sizeof(nt_scroll_t) / sizeof(int32_t))

_Static_assert(sizeof(nt_scroll_t) % sizeof(int32_t) == 0,
	       "nt_scroll_t must be a whole number of int32_t words");
_Static_assert(_Alignof(nt_scroll_t) <= _Alignof(int32_t),
	       "nt_scroll_t needs stronger alignment than its word storage");
_Static_assert(sizeof(nt_scroll_t) == 13 * sizeof(int32_t),
	       "nt_scroll_t is 13 int32_t words (52 bytes on the tested ABIs)");

/* The ladder's top rung must be expressible and the shift must be defined. */
_Static_assert(NT_SCROLL_STAGE_MAX >= 1 && NT_SCROLL_STAGE_MAX < 30,
	       "the gear count must leave a defined shift");
_Static_assert((int64_t)NT_SCROLL_ENTER_BASE_PM << (NT_SCROLL_STAGE_MAX - 1) <
		       (int64_t)INT32_MAX,
	       "the top entry threshold must fit int32");

/* Hysteresis must be a real band by default (num < den) or it is not
 * hysteresis; the gate disables it by writing 4/4 at run time. */
_Static_assert(NT_SCROLL_HYST_NUM > 0 && NT_SCROLL_HYST_DEN > 0,
	       "the hysteresis ratio must be positive");
_Static_assert(NT_SCROLL_HYST_NUM < NT_SCROLL_HYST_DEN,
	       "the default band must be wide (leaving must be harder than entering)");

/* The scaled carry must stay inside int32: divisor * 256 + the largest
 * numerator is what the accumulator holds, and its remainder is what is
 * stored. */
_Static_assert((int64_t)NT_SCROLL_DIVISOR_MAX * NT_SCROLL_GAIN_Q8_ONE +
			       (int64_t)NT_SCROLL_STEPS_MAX *
				       ((1 << NT_SCROLL_STAGE_MAX) * 2) *
				       NT_SCROLL_GAIN_Q8_ONE <
		       (int64_t)INT64_MAX / 2,
	       "the widest carry computation must fit int64 with room to spare");
_Static_assert((int64_t)NT_SCROLL_DIVISOR_MAX * NT_SCROLL_GAIN_Q8_ONE <
		       (int64_t)INT32_MAX,
	       "the stored carry remainder must fit int32");

/* Index mode must be reachable: its stage is a real gear, and its dwell fits
 * the counter that holds it. */
_Static_assert(NT_SCROLL_INDEX_STAGE >= 1 &&
		       NT_SCROLL_INDEX_STAGE <= NT_SCROLL_STAGE_MAX,
	       "index mode must open on a stage that exists");
_Static_assert(NT_SCROLL_INDEX_DWELL > 0,
	       "a zero dwell would defeat the anti-flicker point of the dwell");

/* CLICK_BASE >> STAGE_MAX may fall below CLICK_MIN (the clamp then binds, which
 * is intended and gated); it may never be zero, and CLICK_MIN may never be
 * below one tick. */
_Static_assert(NT_SCROLL_CLICK_BASE >= 1 && NT_SCROLL_CLICK_MIN >= 1,
	       "a click period of zero ticks is not a cadence");

/* The inactivity counter saturates at DECAY_TICKS, so DT_MAX only has to be
 * non-zero; assert the saturation cannot overflow before it happens. */
_Static_assert(NT_SCROLL_DT_MAX > 0 && NT_SCROLL_DECAY_TICKS > 0,
	       "decay and dt bounds must be positive");
_Static_assert((int64_t)NT_SCROLL_DECAY_TICKS + NT_SCROLL_DT_MAX <
		       (int64_t)INT32_MAX,
	       "the saturating inactivity sum must not overflow");
