/*
 * nt_scroll.c — velocity staging, exponential gain, contextual index mode.
 * INTEGER ONLY.
 *
 * No heap, no file-scope mutable state, no libm, no float, no RNG, no clock.
 * The contract is docs/NT_SCROLL.md; the reasoning for every rule is in
 * nt_scroll.h. This file is the push pipeline and nothing else:
 *
 *   1. clamp the inputs — every one of them has a bound, so no product below
 *      can wrap and no division can see a zero;
 *   2. one ladder move, up or down, at most one gear per push, with the exit
 *      band at 3/4 of the entry threshold and the decay driven by dt_ticks;
 *   3. the gain that move implies (a shift in STAGES, a Q8 interpolation in
 *      CONTINUOUS);
 *   4. the scaled carry: accumulate steps * gain_q8, emit whole items, keep the
 *      remainder, so no motion is lost;
 *   5. the index-mode state machine, which reads the stage this push produced.
 *
 * Every wide product is an int64_t LOCAL. Nothing 64-bit is stored: the
 * context is 13 int32_t words and a consumer may overlay it onto an arena
 * (NT_SCROLL_CTX_WORDS), which is only true because every stored value is
 * provably inside int32 — the tripwires in the header are that proof.
 */

#include "nautilus/nt_scroll.h"

/* ── Guards: the only places a public field is trusted ────────────────── */

/*
 * The stage, clamped. push() only ever moves it by one and init() sets it to
 * 0, so the clamp is for a caller that wrote a field directly (they are
 * public) — `1 << stage` with a garbage stage is undefined behaviour, and a
 * feel knob is not an excuse for UB.
 */
static int stage_of(const nt_scroll_t *s)
{
	if (s->stage < 0)
		return 0;
	if (s->stage > NT_SCROLL_STAGE_MAX)
		return NT_SCROLL_STAGE_MAX;
	return (int)s->stage;
}

/* The hysteresis ratio, clamped to a positive denominator. hyst_num == 0 is
 * legal and means "no band"; hyst_den == 0 would make the comparison
 * meaningless, so it is read as 1. */
static int32_t hyst_num_of(const nt_scroll_t *s)
{
	return s->hyst_num > 0 ? s->hyst_num : 0;
}

static int32_t hyst_den_of(const nt_scroll_t *s)
{
	return s->hyst_den > 0 ? s->hyst_den : 1;
}

/* The divisor, clamped to 1 or more. init() already does this; the read is
 * here so that a zeroed or scribbled context is inert rather than a division
 * by zero (scroll-contradiction-bounds executes exactly that). */
static int32_t divisor_of(const nt_scroll_t *s)
{
	if (s->divisor < 1)
		return 1;
	if (s->divisor > NT_SCROLL_DIVISOR_MAX)
		return NT_SCROLL_DIVISOR_MAX;
	return s->divisor;
}

/*
 * v_pm at which `stage` opens, 0 for stage 0 (a starting point, not a
 * threshold). A SHIFT of the base rather than a table, which is what makes
 * "the thresholds double" structural: there is no table to get out of order
 * and no second array to keep in step with the gain ladder.
 *
 * The base is clamped to [1, INT32_MAX >> STAGE_MAX] so the shift itself
 * cannot overflow, whatever a caller writes into the public enter_pm field.
 */
static int32_t enter_pm(const nt_scroll_t *s, int stage)
{
	int32_t base = s->enter_pm;

	if (stage <= 0)
		return 0;
	if (stage > NT_SCROLL_STAGE_MAX)
		stage = NT_SCROLL_STAGE_MAX;
	if (base < 1)
		base = 1;
	if (base > (INT32_MAX >> NT_SCROLL_STAGE_MAX))
		base = INT32_MAX >> NT_SCROLL_STAGE_MAX;
	return (int32_t)((int64_t)base << (stage - 1));
}

/*
 * The gain in force, Q8 (256 = 1.0). One expression, two shapes:
 *
 *   STAGES      gain_q8 = (1 << stage) * 256, constant inside a gear.
 *   CONTINUOUS  inside stage k >= 1, gain runs from half the gear's gain at the
 *               bottom of the gear (3/4 of its entry threshold, the same place
 *               the hysteresis lets it fall back) to the full gain at the
 *               threshold itself:
 *
 *                   lo   = enter(k) * hyst_num / hyst_den
 *                   frac = (speed - lo) * 256 / (enter(k) - lo), 0 .. 256
 *                   gain_q8 = (1 << (k-1)) * (256 + frac)
 *
 *               At frac 0 that is 1 << (k-1) — exactly the gear below — and at
 *               frac 256 it is 1 << k, so the curve is continuous where the
 *               gears meet and the "continuous increments" claim is arithmetic
 *               rather than a smoothed join. Stage 0 has no lower gear to
 *               interpolate from, so it is the constant 256.
 *
 * Continuous is still piecewise-linear, not smooth: the ladder underneath is
 * still discrete (docs/NT_SCROLL.md §6).
 */
static int32_t gain_q8_of(const nt_scroll_t *s, int64_t speed)
{
	const int stage = stage_of(s);
	const int32_t base = 1 << stage; /* stage is clamped: shift is defined */

	if (s->model != NT_SCROLL_MODEL_CONTINUOUS || stage == 0)
		return base * NT_SCROLL_GAIN_Q8_ONE;

	{
		const int64_t hi = enter_pm(s, stage);
		const int64_t lo = hi * hyst_num_of(s) / hyst_den_of(s);
		int64_t frac = 0;

		if (speed >= hi) {
			frac = NT_SCROLL_GAIN_Q8_ONE;
		} else if (hi > lo && speed > lo) {
			/* Truncating, so the interpolated gain never exceeds the gear's
			 * own gain: an overshoot would make CONTINUOUS briefly faster
			 * than the gear it is inside. */
			frac = (speed - lo) * NT_SCROLL_GAIN_Q8_ONE / (hi - lo);
			if (frac > NT_SCROLL_GAIN_Q8_ONE)
				frac = NT_SCROLL_GAIN_Q8_ONE;
		}
		return (int32_t)((int64_t)(base / 2) *
				 (NT_SCROLL_GAIN_Q8_ONE + frac));
	}
}

/* ── Public API ───────────────────────────────────────────────────────── */

void nt_scroll_init(nt_scroll_t *s, int divisor, int model)
{
	/* init cannot report failure, so it CLAMPS (the nt_wheel_init
	 * precedent). divisor 0 and negatives become 1: the identity mapping, so
	 * a caller that got the divisor wrong still has a working module instead
	 * of a division by zero on the first push. */
	if (divisor < 1)
		divisor = 1;
	if (divisor > NT_SCROLL_DIVISOR_MAX)
		divisor = NT_SCROLL_DIVISOR_MAX;
	if (model != NT_SCROLL_MODEL_CONTINUOUS)
		model = NT_SCROLL_MODEL_STAGES; /* anything else is the default */

	s->divisor = divisor;
	s->stage = 0;
	s->gain_q8 = NT_SCROLL_GAIN_Q8_ONE; /* stage 0: gain 1 */
	s->carry_q8 = 0;
	s->out = 0;
	s->idle_ticks = 0;
	s->enter_pm = NT_SCROLL_ENTER_BASE_PM;
	s->hyst_num = NT_SCROLL_HYST_NUM;
	s->hyst_den = NT_SCROLL_HYST_DEN;
	s->fast = 0;
	s->hold = 0;
	s->model = model;
	s->reserved = 0;
	/* Every field is written, so the context is byte-identical however the
	 * caller's memory was left — scroll-determinism depends on that, and so
	 * does a consumer that overlays the type onto a reused arena. */
}

int nt_scroll_push(nt_scroll_t *s, int steps, int32_t vel_pm,
		   int remaining_items, unsigned dt_ticks)
{
	int64_t speed; /* |vel_pm|; int64 because -INT32_MIN is not an int32 */
	int64_t gain_q8;
	int32_t dt;
	int active;

	/* ── 1. Clamp the inputs ──────────────────────────────────────────── */

	/* A push larger than a whole revolution of grid steps is a transport
	 * error or a caller bug, not a finger; clamping keeps steps * gain_q8
	 * (and therefore the emitted count) inside bounds we can state. */
	if (steps > NT_SCROLL_STEPS_MAX)
		steps = NT_SCROLL_STEPS_MAX;
	else if (steps < -NT_SCROLL_STEPS_MAX)
		steps = -NT_SCROLL_STEPS_MAX;

	/* Speed is a magnitude: turning backwards fast stages the ladder exactly
	 * like turning forwards fast, because the user is spinning just as hard.
	 * Direction stays in `steps`. */
	speed = vel_pm < 0 ? -(int64_t)vel_pm : (int64_t)vel_pm;

	/* A negative remaining_items is a caller that does not know the list
	 * length, not a reason to fail: treat it as "nothing left to index", so
	 * index mode simply cannot be entered. */
	if (remaining_items < 0)
		remaining_items = 0;

	if (dt_ticks > (unsigned)NT_SCROLL_DT_MAX)
		dt_ticks = (unsigned)NT_SCROLL_DT_MAX;
	dt = (int32_t)dt_ticks;

	/* ── 2. One ladder move: up, down, or none ───────────────────────── */
	{
		const int stage = stage_of(s);

		/* A push of nothing, at no speed, is time passing: that is what lets
		 * a caller whose finger has stopped keep the model ticking without
		 * inventing motion. */
		active = (steps != 0) || (speed > 0);

		if (active) {
			s->idle_ticks = 0;
			if (stage < NT_SCROLL_STAGE_MAX &&
			    speed >= enter_pm(s, stage + 1)) {
				/* ENTER at the full threshold of the NEXT gear, one gear
				 * per push: a spike cannot skip a gear. */
				s->stage = stage + 1;
			} else if (stage > 0 &&
				   speed * hyst_den_of(s) <
					   (int64_t)enter_pm(s, stage) *
						   hyst_num_of(s)) {
				/* EXIT at hyst_num/hyst_den of THIS gear's threshold (3/4
				 * by default). The band between that and the threshold is
				 * sticky, which is what stops a finger hovering on the
				 * boundary from chattering between two gears. */
				s->stage = stage - 1;
			}
		} else {
			/* Decay: saturating tick counter, then one gear per push. One
			 * per PUSH, not one per tick, so a coalesced frame cannot drop
			 * four gears at once. */
			s->idle_ticks += dt;
			if (s->idle_ticks > NT_SCROLL_DECAY_TICKS)
				s->idle_ticks = NT_SCROLL_DECAY_TICKS;
			if (s->idle_ticks >= NT_SCROLL_DECAY_TICKS && stage > 0)
				s->stage = stage - 1;
		}
	}

	/* ── 3. The gain that move implies ───────────────────────────────── */
	gain_q8 = gain_q8_of(s, speed);
	s->gain_q8 = (int32_t)gain_q8;

	/* ── 4. The scaled carry: no motion is lost ──────────────────────── */
	{
		/* Both sides of the division are scaled by 256, so this is exactly
		 * the documented `acc / divisor` with a fractional gain allowed:
		 * acc_q8 grows by steps * gain_q8, an item is 256 * divisor of
		 * those, and the remainder is carried in the context. */
		const int64_t gc = (int64_t)divisor_of(s) * NT_SCROLL_GAIN_Q8_ONE;
		const int64_t acc = (int64_t)s->carry_q8 + (int64_t)steps * gain_q8;
		const int64_t out = acc / gc; /* truncates toward zero, sign kept */

		s->carry_q8 = (int32_t)(acc - out * gc); /* |carry| < gc, fits i32 */
		s->out = (int32_t)out;
	}

	/* ── 5. Index mode: hysteresis + dwell ───────────────────────────── */
	{
		const int stage = stage_of(s);

		if (!s->fast) {
			if (stage >= NT_SCROLL_INDEX_STAGE &&
			    remaining_items >= NT_SCROLL_INDEX_MIN_ITEMS) {
				s->fast = 1;
				s->hold = 0;
			}
		} else if (stage < NT_SCROLL_INDEX_STAGE - 1) {
			/* Low enough to leave — but only after the dwell. */
			s->hold++;
			if (s->hold >= NT_SCROLL_INDEX_DWELL) {
				s->fast = 0;
				s->hold = 0;
			}
		} else {
			/* Inside the band (stage == INDEX_STAGE - 1) or above: the view
			 * stays collapsed and the exit counter is reset, so a mid-speed
			 * finger holds the index indefinitely. */
			s->hold = 0;
		}
	}

	return s->out;
}

int nt_scroll_out(const nt_scroll_t *s)
{
	return s->out;
}

int nt_scroll_stage(const nt_scroll_t *s)
{
	return stage_of(s);
}

int nt_scroll_gain(const nt_scroll_t *s)
{
	/* s->gain_q8 is what step 3 produced for the last push, so this cannot
	 * disagree with the carry that was credited. gain_q8 is always positive,
	 * so truncation is floor: a CONTINUOUS 1.5 reads 1, never 2 (2 is the
	 * next gear's gain, and a caller thresholding on it would see a gear that
	 * does not exist). */
	if (s->gain_q8 < NT_SCROLL_GAIN_Q8_ONE)
		return 1; /* a zeroed or scribbled context reports the base gain */
	return s->gain_q8 / NT_SCROLL_GAIN_Q8_ONE;
}

int nt_scroll_fast(const nt_scroll_t *s)
{
	return s->fast != 0;
}

int nt_scroll_click_ticks(const nt_scroll_t *s)
{
	int t = NT_SCROLL_CLICK_BASE >> stage_of(s);

	/* The clamp binds at the top of the ladder (BASE >> 5 < MIN), which is
	 * intended: the click keeps accelerating but never becomes a stutter. */
	if (t < NT_SCROLL_CLICK_MIN)
		t = NT_SCROLL_CLICK_MIN;
	return t;
}

int32_t nt_scroll_gap_pm(const nt_scroll_t *s)
{
	/* click_ticks <= CLICK_BASE, so this is <= 1000 and needs no int64; the
	 * cast is there to keep that a property of the code rather than of the
	 * constants' current values. */
	return (int32_t)((int64_t)nt_scroll_click_ticks(s) * 1000 /
			 NT_SCROLL_CLICK_BASE);
}
