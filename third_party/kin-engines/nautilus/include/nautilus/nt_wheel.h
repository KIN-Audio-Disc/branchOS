#pragma once

/*
 * nt_wheel.h — absolute slider position to signed grid steps, at a runtime
 * detent count.
 *
 * WHAT THIS OBSERVES. The Touch Ring is a 4-fang capacitive ring driven by an
 * Azoteq IQS7222A, configured as a 4-element self-capacitive slider. The chip
 * reports a single 1-dimensional "Slider Position" (0 .. Slider Resolution),
 * not an angle and not an (x, y). This module turns that absolute position
 * into signed steps on the shared grid so that nt_cursor stays the single
 * source of truth for grid position and no second cursor exists in the
 * library.
 *
 * TWO GRIDS, ONE OUTPUT. The ARTWORK grid is fixed and is NT_WHEEL_RANGE (96
 * steps per turn, 3.75 degrees per step, from nt_cursor.h): it is what the
 * cursor and the renderer agree on, and this module never parameterises it.
 * The DETENT grid is the physical click count per revolution and is a runtime
 * value (`detents`), because the owner wants the feel to change per screen and
 * live. One detent therefore spans NT_WHEEL_RANGE/detents grid steps — 1 step
 * at 96 detents, 4 steps at 24, 48 steps at 2 — and this module emits GRID
 * STEPS, so it composes with an unchanged nt_cursor.
 *
 * A detent count that does not divide NT_WHEEL_RANGE gives NON-UNIFORM
 * detents: at 7 detents per turn the clicks land 13 or 14 grid steps apart
 * (13,14,14,13,14,14,14 — still 96 over a full turn, still monotone, still
 * drift-free). That is reported, not smoothed away: pretending 96/7 is uniform
 * would be inventing motion the finger did not make. Making arbitrary counts
 * uniform needs a divisor-rich grid (96 -> 1440), which is decision 18: OPEN,
 * owner, and deliberately not done here.
 *
 * THERE IS NO RADIUS. A slider has one dimension. "Touching the centre hole"
 * is simply an absence of touch, so there is no annulus hit test here and
 * there never will be: `withinWheel`-style geometry would be invented, not
 * measured. See docs/NAUTILUS_ARCHITECTURE.md decision 16.
 *
 * THE CHIP ALREADY FILTERS, SO THIS DOES NOT. IQS7222A datasheet section 6.1
 * ("The slider output position is dynamically filtered based on the
 * Slow/Static Beta ... the Bottom Speed ... and the value in the Slider Top
 * Speed register"): the position is speed-dependently smoothed on-chip, more
 * when moving slowly, not at all above the top speed. A low-pass here would
 * fight that curve and add a tick of lag on top of it. So this module applies
 * NO smoothing whatsoever. What is missing from the chip is the layer below,
 * and that is all this file is: circular seam unwrap, detent quantisation,
 * direction-reversal hysteresis, and velocity.
 *
 * THE CLICK IS NOT HERE. A detent edge is the moment a click happens, but
 * whether a click is audible — and which sample it plays — is a platform
 * concern, not a model concern (decision 17: Apple's web player fetches a
 * sample and plays it at gain 0.3 with a 50 ms minimum gap between clicks).
 * This module reports the step; it never plays anything.
 *
 * INTEGER ONLY. Every quantity on this path is an integer: no libm, no trig,
 * no heap, no globals, no fractional type (test_wheel_no_alloc gates the heap
 * half at runtime). So this module does not depend on the open float/integer
 * decision that still governs ring decode and polar settle (README.md, "Open
 * decision") — it needs no trig at all.
 *
 * INDEPENDENT OF nt_ring. nt_ring decodes 4 channel levels with a circular
 * centroid; the IQS7222A already does that on-chip and hands over a finished
 * position, so this module consumes the chip's number and never looks at
 * channels. Whether nt_ring should be deleted is an owner question, not this
 * file's (decision 15).
 *
 * Determinism (AGENTS.md §2): position in, steps out, time in ticks. No wall
 * clock, no RNG, caller-owned state, so two runs of the same sample sequence
 * produce the same step sequence on any host.
 */

#include <stdint.h>

#include "nt_cursor.h" /* NT_WHEEL_RANGE: the fixed 96-steps-per-turn grid */

/*
 * ── SYSTEM-WIDE CONSTANTS — THE OWNER'S THREE NUMBERS ───────────────────
 *
 * Single lines on purpose: these are the values a panel is brought up on, and
 * the owner edits them here. NONE of them is a measurement.
 *
 *   NT_WHEEL_DETENTS_DEFAULT  Detents per revolution, system-wide default.
 *                             Pinned to the fixed grid (96), so out of the box
 *                             one detent is one grid step. Change this line to
 *                             change the default feel; nt_wheel_set_detents
 *                             changes one wheel live, per screen.
 *   NT_WHEEL_PERIOD_DEFAULT   Slider position units for ONE FULL TURN. This
 *                             is NOT a number this library gets to choose: per
 *                             datasheet section 6, `period` IS the sensor's
 *                             Slider Resolution — the value programmed into the
 *                             IQS7222A (Table A.29: Resolution = 8-bit value *
 *                             16 pixels), whose Upper/Lower Calibration Values
 *                             already offset the reported range onto the
 *                             physical slider's end-points. The single source
 *                             of truth is that sensor configuration; a caller
 *                             passes the resolution it read back from the chip,
 *                             and this library must never hold an independent
 *                             copy of it. Hence 0: UNCONFIGURED, no plausible
 *                             placeholder. A wheel initialised from defaults is
 *                             INERT, every push returns 0, until
 *                             nt_wheel_set_period() is given the real
 *                             resolution. 0 is never divided by.
 *   NT_WHEEL_REVERSAL_DEFAULT Hysteresis in the same position units: how far
 *                             the finger must travel backwards before the turn
 *                             direction may flip. 0 = OFF, following the flick
 *                             precedent (a policy number ships off until the
 *                             owner supplies one) rather than shipping a
 *                             guessed 7.5 degrees of dead band.
 */
#define NT_WHEEL_DETENTS_DEFAULT NT_WHEEL_RANGE /* detents per revolution, system-wide default */
#define NT_WHEEL_PERIOD_DEFAULT 0               /* slider position units per turn; owner supplies */
#define NT_WHEEL_REVERSAL_DEFAULT 0             /* hysteresis in position units; 0 = OFF (flick precedent) */

/*
 * Fixed-point domain, grid-anchored: a full turn is NT_WHEEL_RANGE grid steps
 * of NT_WHEEL_SUB sub-step units each, 96 * 1024 = 98304 units per turn. It
 * does NOT depend on the detent count, so changing detents can never move the
 * artwork grid.
 *
 * NT_WHEEL_SUB is a power of two on purpose: the grid-step position inside a
 * turn is `unit_pos >> NT_WHEEL_SUB_SHIFT`, a signed arithmetic shift (floor
 * for negatives too), never a float floor. 1024 is high enough that every
 * divisor of the grid (96, 48, 32, 24, 16, 12, 8, 6, 4, 3, 2) has an integral
 * detent width in units as well as in steps, so the common counts quantise
 * exactly.
 */
#define NT_WHEEL_SUB 1024
#define NT_WHEEL_SUB_SHIFT 10 /* log2(NT_WHEEL_SUB) */
#define NT_WHEEL_UNITS (NT_WHEEL_RANGE * NT_WHEEL_SUB) /* 98304 per turn */

/*
 * Velocity window: 6 samples = 100 ms at the 60 Hz tick fixed by AGENTS.md §2,
 * the same window NT_GESTURE_FLICK_WINDOW uses. Long enough to average out one
 * tick of quantisation, short enough that a stopped finger reports 0.
 */
#define NT_WHEEL_VEL_WINDOW 6

/*
 * Largest period the exact position conversion can carry without a 32-bit
 * overflow: a shortest-arc delta is at most period/2 slider units, and
 * (period/2) * NT_WHEEL_UNITS + period must stay inside int32. The datasheet's
 * maximum resolution is 255 * 16 = 4080 pixels (Table A.29), so there is more
 * than 5x headroom and no real configuration gets near this.
 */
#define NT_WHEEL_MAX_PERIOD 21845

/*
 * Caller-owned state. 68 bytes on the tested ABIs; every field is documented
 * because the exact-conversion carry and the reversal accumulator are the
 * parts a reviewer needs to check.
 *
 *   period       The sensor's Slider Resolution: slider position units for one
 *                full turn, 0 .. NT_WHEEL_MAX_PERIOD. Provenance is the chip
 *                configuration, not this header (see
 *                NT_WHEEL_PERIOD_DEFAULT). 0 is UNCONFIGURED: the context is
 *                inert (every push returns 0) and the value is never divided
 *                by.
 *   detents      Detents per revolution, 1 .. NT_WHEEL_RANGE. RUNTIME: see
 *                nt_wheel_set_detents, which rebases the quantiser.
 *   reversal     Hysteresis in slider position units, 0 .. NT_WHEEL_UNITS.
 *                0 disables hysteresis entirely.
 *   anchor_pos   Last raw Slider Position seen while touching. The next
 *                sample's delta is taken against it.
 *   unit_pos     Accumulated position within the current turn, in wheel units,
 *                always normalised to 0 .. NT_WHEEL_UNITS-1 — including the
 *                sub-step fraction, which is what keeps a slow sweep from
 *                losing the part of a step it has already travelled.
 *   turn         Absolute turn counter, signed. unit_pos + turn survive a
 *                release, so re-touching resumes on the same grid position.
 *   last_step    Emitted grid-step position last reported (turn *
 *                NT_WHEEL_RANGE + the detent-quantised step index). The return
 *                value of a push is the difference against this. Rebasing on a
 *                detent or period change rewrites it WITHOUT emitting, which
 *                is what makes a live change free of phantom steps.
 *   carry        Remainder of the exact slider-units -> wheel-units division,
 *                0 .. period-1. Carrying it means a period that is not a
 *                divisor of NT_WHEEL_UNITS (4080, say) credits exactly
 *                NT_WHEEL_UNITS over a full turn instead of drifting.
 *   rev_acc      Reverse travel accumulated inside the hysteresis dead band,
 *                in slider position units, 0 .. reversal + period/2.
 *   vel_sum_pos  Velocity window accumulator: credited slider units.
 *   vel_sum_dt   Velocity window accumulator: ticks.
 *   vel_d        Fixed ring of per-sample credited deltas (int16: a
 *                shortest-arc delta is at most period/2 <= 10922).
 *   vel_dt       Ticks each ring entry covered (saturated at 255).
 *   vel_pos      Next ring slot.
 *   vel_count    Entries in the ring, 0 .. NT_WHEEL_VEL_WINDOW.
 *   dir          Last accepted direction: -1, 0 (none yet) or +1.
 *   touching     1 while the ring reports contact.
 *   fresh        1 = the next touching sample re-anchors and credits nothing
 *                (set at init, on every release and on a period change), so a
 *                re-touch can never fabricate motion out of the position the
 *                finger lifted at.
 *   reserved     Always 0.
 */
typedef struct {
	int32_t period;
	int32_t detents;
	int32_t reversal;
	int32_t anchor_pos;
	int32_t unit_pos;
	int32_t turn;
	int32_t last_step;
	int32_t carry;
	int32_t rev_acc;
	int32_t vel_sum_pos;
	int32_t vel_sum_dt;
	int16_t vel_d[NT_WHEEL_VEL_WINDOW];
	uint8_t vel_dt[NT_WHEEL_VEL_WINDOW];
	uint8_t vel_pos;
	uint8_t vel_count;
	int8_t dir;
	uint8_t touching;
	uint8_t fresh;
	uint8_t reserved;
} nt_wheel_t;

/*
 * Configure a context.
 *
 *   period    The sensor's Slider Resolution in position units for one full
 *             turn, 0 .. NT_WHEEL_MAX_PERIOD — read from the same IQS7222A
 *             configuration that writes it, never restated here (see
 *             NT_WHEEL_PERIOD_DEFAULT). 0 means UNCONFIGURED (inert).
 *             Out-of-range input is CLAMPED because init cannot report
 *             failure; nt_wheel_set_period() rejects instead.
 *   detents   Detents per revolution, 1 .. NT_WHEEL_RANGE. Clamped for the
 *             same reason.
 *   reversal  Hysteresis in slider position units; 0 disables it. Clamped to
 *             0 .. NT_WHEEL_UNITS (more than a turn of dead band is a stuck
 *             wheel, not a configuration).
 */
void nt_wheel_init(nt_wheel_t *w, int32_t period, int detents, int32_t reversal);

/*
 * Initialise from the three system-wide constants above — i.e. the grid's
 * detent count, HYSTERESIS OFF and PERIOD UNCONFIGURED, so the context is
 * INERT until nt_wheel_set_period() supplies what the sensor was programmed
 * with. That is deliberate: period is an owner number, not something this
 * header can invent (the NT_WHEEL_REVERSAL_DEFAULT comment has the same
 * reasoning).
 */
void nt_wheel_init_defaults(nt_wheel_t *w);

/*
 * Change the detent count LIVE.
 *
 * REBASE, NOT SNAP. The current physical position is kept and only the
 * quantiser is re-anchored: the emitted position becomes the new grid's floor
 * for where the finger already is, and the very next returned step is relative
 * to that. Nothing is emitted by the call itself, so the caller's cursor does
 * not jump — rotation continues from the same physical place, now counted in
 * the new steps-per-detent. The two grids can disagree about the current
 * position by up to NT_WHEEL_RANGE/detents - 1 steps (a coarse grid has
 * clicked fewer times than a fine one for the same travel); that difference is
 * ABSORBED by the rebase rather than emitted, because emitting it would be the
 * phantom step this rebase exists to prevent, and keeping the old anchor would
 * emit the same jump on the next sample.
 *
 * Direction and hysteresis survive: they describe the finger, not the grid.
 *
 * Returns 1 on success, 0 if detents is outside 1 .. NT_WHEEL_RANGE (the
 * context is then untouched). A count that does not divide NT_WHEEL_RANGE is
 * accepted and yields non-uniform detents, as documented at the top.
 */
int nt_wheel_set_detents(nt_wheel_t *w, int detents);

/*
 * Change the period (slider position units per full turn) LIVE, e.g. after
 * re-configuring the sensor's Resolution.
 *
 * REBASE, NOT SNAP: the accumulated detent position is kept, the sub-unit
 * carry is dropped (it is a remainder of the old scale) and the context
 * re-anchors, so the next sample credits nothing instead of fabricating a
 * delta out of a position measured on the old scale. Direction, the hysteresis
 * accumulator and the velocity window are reset for the same reason: they were
 * measured in the old units.
 *
 * Returns 1 on success, 0 for a period outside 0 .. NT_WHEEL_MAX_PERIOD or a
 * negative value (the context is then untouched). 0 is accepted and makes the
 * context inert again.
 */
int nt_wheel_set_period(nt_wheel_t *w, int32_t period);

/*
 * Change the hysteresis, in slider position units. Clamped to
 * 0 .. NT_WHEEL_UNITS; 0 disables hysteresis. Safe to call between samples:
 * it takes effect on the next one and never emits anything.
 */
void nt_wheel_set_reversal(nt_wheel_t *w, int32_t reversal);

/*
 * One sensor sample.
 *
 *   pos       Slider Position register: 0 .. period. Values outside that range
 *             are clamped, because a transport error must not wrap the
 *             subtraction into signed overflow.
 *   touching  the Busy / touch flag (non-zero = contact).
 *   dt_ticks  ticks since the previous sample; 0 is treated as 1. Normally 1
 *             at 60 Hz, 2 for a coalesced 30 Hz host.
 *
 * Returns the SIGNED number of GRID STEPS crossed since the previous call: 0
 * when none, negative when the ring was turned the other way. At `detents`
 * detents per turn one detent is NT_WHEEL_RANGE/detents steps, so the count per
 * click follows the configured feel while the grid output stays fixed. (At the
 * extreme of 1 detent per revolution a click is a full turn, i.e.
 * NT_WHEEL_RANGE steps; nt_cursor folds a whole turn to zero, so a caller
 * wanting that much travel per click needs a different consumer.)
 *
 * A seam crossing is shortest-arc unwrapped (a raw delta beyond half a turn is
 * folded by a whole turn), so it never produces a multi-turn jump however
 * slowly or quickly the finger crosses position 0 vs period.
 *
 * The first touching sample after a release, after nt_wheel_init, and after a
 * period change re-anchors and returns 0: the press anchors at that point. A
 * sample with touching == 0 returns 0 and resets direction, hysteresis and
 * velocity, while keeping the accumulated position so the next touch resumes
 * from it.
 *
 * Feed the result straight to the cursor: nt_cursor_push_steps.
 */
int nt_wheel_push(nt_wheel_t *w, int32_t pos, int touching, unsigned dt_ticks);

/*
 * Signed velocity in slider position units per tick, over the last
 * NT_WHEEL_VEL_WINDOW samples — for the caller's flick / acceleration test.
 * 0 when not touching, when stationary, or before the first sample. The
 * division happens once per query over the accumulated window sums (never per
 * sample) and is guarded, so it cannot divide by zero; a caller comparing
 * against a threshold should multiply instead of pre-dividing, in the spirit of
 * NT_GESTURE_FLICK_WINDOW's exact test.
 *
 * Velocity follows CREDITED motion, not raw motion: travel swallowed by the
 * hysteresis dead band counts as 0, so a wiggle that yields no steps also
 * yields no velocity and cannot accelerate a menu it is not moving. It is
 * independent of the detent count, which is a quantiser setting and not a
 * speed.
 */
int32_t nt_wheel_velocity(const nt_wheel_t *w);

/* Non-zero while a touch gesture is in progress (contact seen and not lifted). */
int nt_wheel_active(const nt_wheel_t *w);

/* ── ABI / contract tripwires ─────────────────────────────────────────── */

/* The grid this module emits is nt_cursor's grid, or the composition is a lie. */
_Static_assert(NT_WHEEL_UNITS == NT_WHEEL_RANGE * NT_WHEEL_SUB,
	       "the unit domain must be anchored to the fixed grid");
/* The grid-step position is a shift, so NT_WHEEL_SUB must be a power of two. */
_Static_assert((1 << NT_WHEEL_SUB_SHIFT) == NT_WHEEL_SUB,
	       "NT_WHEEL_SUB_SHIFT must be log2(NT_WHEEL_SUB)");
_Static_assert(NT_WHEEL_UNITS == 98304, "a turn is 96 * 1024 units");
/* (period/2) * NT_WHEEL_UNITS + period must fit int32; see the macro. */
_Static_assert((int64_t)(NT_WHEEL_MAX_PERIOD / 2) * NT_WHEEL_UNITS +
			       NT_WHEEL_MAX_PERIOD <
		       (int64_t)INT32_MAX,
	       "NT_WHEEL_MAX_PERIOD does not fit the exact conversion");
_Static_assert(sizeof(nt_wheel_t) <= 72,
	       "nt_wheel_t must stay within the 72-byte wheel budget");
