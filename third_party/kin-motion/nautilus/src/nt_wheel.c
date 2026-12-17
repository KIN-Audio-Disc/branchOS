/*
 * nt_wheel.c — absolute slider position to signed grid steps at a runtime
 * detent count, integer only.
 *
 * No heap, no file-scope mutable state, no libm, no float, no RNG. The
 * contract (what a sample is, what the return value means) is in nt_wheel.h;
 * the hardware reasoning is in docs/NAUTILUS_ARCHITECTURE.md decisions 14-18.
 *
 * The pipeline is four steps and nothing else:
 *
 *   1. shortest-arc unwrap — a raw delta beyond half a turn is folded by one
 *      turn, so the 0/period seam is not a full-turn jump;
 *   2. hysteresis — travel against the last accepted direction is swallowed
 *      until it exceeds `reversal`, which is what stops a resting finger from
 *      ratcheting the menu;
 *   3. exact conversion — credited slider units become grid-anchored wheel
 *      units with the division remainder carried in the context, so a period
 *      that does not divide NT_WHEEL_UNITS cannot drift;
 *   4. quantisation — the position is floored onto the DETENT grid (a runtime
 *      count), that detent index is mapped back onto the fixed grid, and the
 *      return value is its difference against the last reported grid step.
 *
 * The detent count only ever enters at step 4, and only through the rebase
 * helper, so a live change of the count cannot disturb the accumulated
 * position.
 *
 * There is deliberately NO smoothing. The IQS7222A filters the slider position
 * on-chip by speed (datasheet 6.1); a second filter here would fight it and
 * add lag. See the header.
 */

#include "nautilus/nt_wheel.h"

/* ── Small helpers ────────────────────────────────────────────────────── */

/* Bounded by period/2 <= NT_WHEEL_MAX_PERIOD/2, so a 32-bit negation cannot
 * overflow. */
static int32_t abs_i32(int32_t v)
{
	return v < 0 ? -v : v;
}

static void vel_reset(nt_wheel_t *w)
{
	for (uint8_t i = 0; i < NT_WHEEL_VEL_WINDOW; i++) {
		w->vel_d[i] = 0;
		w->vel_dt[i] = 0;
	}
	w->vel_pos = 0;
	w->vel_count = 0;
	w->vel_sum_pos = 0;
	w->vel_sum_dt = 0;
}

/*
 * Push one sample into the velocity ring. Every touching sample enters, a
 * zero-delta one included: a stopped finger must fill the window with zeros
 * and decay the velocity to 0, exactly as nt_gesture's flick window does.
 */
static void vel_push(nt_wheel_t *w, int32_t credited, unsigned dt)
{
	const uint8_t t = (uint8_t)(dt > 255u ? 255u : dt);

	if (w->vel_count >= NT_WHEEL_VEL_WINDOW) {
		w->vel_sum_pos -= w->vel_d[w->vel_pos];
		w->vel_sum_dt -= w->vel_dt[w->vel_pos];
	} else {
		w->vel_count++;
	}
	/* |credited| <= period/2 <= 10922 fits int16 (see the header). */
	w->vel_d[w->vel_pos] = (int16_t)credited;
	w->vel_dt[w->vel_pos] = t;
	w->vel_sum_pos += credited;
	w->vel_sum_dt += t;
	w->vel_pos++;
	if (w->vel_pos >= NT_WHEEL_VEL_WINDOW)
		w->vel_pos = 0;
}

/*
 * Exact slider-units -> wheel-units conversion with the division remainder
 * carried in the context.
 *
 * The naive `credited * NT_WHEEL_UNITS / period` truncates per sample, and the
 * truncation is lost: at the datasheet's maximum resolution of 4080 units per
 * turn the ratio is 24.094, so a full turn of one-unit steps would credit
 * 95.6 steps' worth of travel and the last step would never arrive. Carrying
 * the remainder makes the accumulator exact — after T slider units of credited
 * travel, unit_pos is exactly floor(T * NT_WHEEL_UNITS / period) — with no
 * drift and no fractional type.
 *
 * Floor division, not C truncation: negative travel must borrow a unit rather
 * than lose the sign.
 */
static int32_t units_from_delta(nt_wheel_t *w, int32_t dpos)
{
	int32_t num = dpos * NT_WHEEL_UNITS + w->carry;
	int32_t q = num / w->period;
	int32_t r = num % w->period;

	if (r < 0) { /* period is always positive here */
		q -= 1;
		r += w->period;
	}
	w->carry = r;
	return q;
}

/*
 * Detent index inside the current turn: floor(unit_pos * detents /
 * NT_WHEEL_UNITS). Multiply first, divide once — exact, no fractional type.
 *
 * For a detent count that divides the grid this is exactly
 * floor(unit_pos / (NT_WHEEL_UNITS / detents)), i.e. every detent is the same
 * width. For one that does not (7, 10, 20, ...) the detent widths differ by a
 * unit and the clicks land a grid step apart, which the header documents as
 * non-uniform rather than pretending otherwise (decision 18 is the open
 * question of whether to change the grid to fix it).
 *
 * Overflow: unit_pos < 98304 and detents <= 96, so the product is < 2^24.
 */
static int32_t detent_index(const nt_wheel_t *w)
{
	return (w->unit_pos * w->detents) / NT_WHEEL_UNITS;
}

/*
 * Emitted grid-step position inside the current turn: the detent index mapped
 * onto the fixed NT_WHEEL_RANGE grid and floored. This is the only place the
 * detent count reaches the output, and flooring is what keeps a non-divisor
 * count monotone and drift-free: at 7 detents the steps come out
 * 13,14,14,13,14,14,14 and still total 96 over a turn.
 */
static int32_t step_index(const nt_wheel_t *w)
{
	return (detent_index(w) * NT_WHEEL_RANGE) / w->detents;
}

/* Absolute emitted position: whole turns plus the quantised step inside this
 * one. Recomputed rather than accumulated, so it cannot drift. */
static int32_t emitted_pos(const nt_wheel_t *w)
{
	return w->turn * NT_WHEEL_RANGE + step_index(w);
}

/*
 * Re-anchor the quantiser to the emitted position for the CURRENT grid,
 * without emitting anything. This is the whole of "rebase, not snap": the
 * physical position (unit_pos / turn) is untouched, only the reference the next
 * delta is measured against moves. The difference between the old and new
 * grids' floors — at most NT_WHEEL_RANGE/detents - 1 steps — is absorbed here
 * rather than emitted, because emitting it would be a phantom step and keeping
 * the stale reference would emit the same jump on the next sample.
 */
static void quantiser_rebase(nt_wheel_t *w)
{
	w->last_step = emitted_pos(w);
}

/* ── Public API ───────────────────────────────────────────────────────── */

void nt_wheel_init(nt_wheel_t *w, int32_t period, int detents, int32_t reversal)
{
	/* init cannot report failure, so it clamps; the setters reject. */
	if (period > NT_WHEEL_MAX_PERIOD)
		period = NT_WHEEL_MAX_PERIOD;
	if (period < 0)
		period = 0; /* unconfigured: inert, never a division by zero */

	if (detents < 1)
		detents = 1;
	if (detents > NT_WHEEL_RANGE)
		detents = NT_WHEEL_RANGE;

	if (reversal < 0)
		reversal = 0;
	/* More than a turn of hysteresis is not a configuration, it is a stuck
	 * wheel, so clamp rather than carry an accumulator that could overflow. */
	if (reversal > NT_WHEEL_UNITS)
		reversal = NT_WHEEL_UNITS;

	w->period = period;
	w->detents = detents;
	w->reversal = reversal;
	w->anchor_pos = 0;
	w->unit_pos = 0;
	w->turn = 0;
	w->last_step = 0;
	w->carry = 0;
	w->rev_acc = 0;
	w->dir = 0;
	w->touching = 0;
	w->fresh = 1; /* the first touching sample anchors, it does not move */
	w->reserved = 0;
	vel_reset(w);
}

void nt_wheel_init_defaults(nt_wheel_t *w)
{
	nt_wheel_init(w, NT_WHEEL_PERIOD_DEFAULT, NT_WHEEL_DETENTS_DEFAULT,
		      NT_WHEEL_REVERSAL_DEFAULT);
}

int nt_wheel_set_detents(nt_wheel_t *w, int detents)
{
	if (detents < 1 || detents > NT_WHEEL_RANGE)
		return 0; /* bad value: the context is untouched */
	if (detents == w->detents)
		return 1;

	w->detents = detents;
	/* Rebasing is the whole point: keep the physical position, move the
	 * reference, emit nothing. Direction and hysteresis survive because they
	 * describe the finger, not the grid. */
	quantiser_rebase(w);
	return 1;
}

int nt_wheel_set_period(nt_wheel_t *w, int32_t period)
{
	if (period < 0 || period > NT_WHEEL_MAX_PERIOD)
		return 0; /* bad value: the context is untouched */
	if (period == w->period)
		return 1;

	w->period = period;
	/* The carry is a remainder of the old scale, and dir / rev_acc / the
	 * velocity window were all measured in old position units: none of them
	 * survives a rescale, and none of them may leak into the new one. */
	w->carry = 0;
	w->dir = 0;
	w->rev_acc = 0;
	vel_reset(w);
	/* Re-anchor: the reported position scale just changed under us, so the
	 * next sample credits nothing instead of subtracting positions measured
	 * on two different scales. unit_pos / turn / last_step are kept: the
	 * physical position and the grid are unchanged, so the caller's cursor
	 * must not move. */
	w->anchor_pos = 0;
	w->fresh = 1;
	return 1;
}

void nt_wheel_set_reversal(nt_wheel_t *w, int32_t reversal)
{
	if (reversal < 0)
		reversal = 0;
	if (reversal > NT_WHEEL_UNITS)
		reversal = NT_WHEEL_UNITS;
	w->reversal = reversal;
}

int nt_wheel_push(nt_wheel_t *w, int32_t pos, int touching, unsigned dt_ticks)
{
	const unsigned dt = (dt_ticks == 0u) ? 1u : dt_ticks;
	int32_t dpos, credited, dunits;
	int sgn;

	if (w->period <= 0)
		return 0; /* unconfigured sensor: not a wheel yet, not a div-by-0 */

	if (!touching) {
		/* Release. Direction, hysteresis and velocity are stale; the
		 * accumulated position is not — turn and unit_pos survive, so the
		 * next touch resumes on the same grid step instead of jumping. */
		w->touching = 0;
		w->fresh = 1;
		w->dir = 0;
		w->rev_acc = 0;
		vel_reset(w);
		return 0;
	}

	/* The register is 0 .. period by contract. Clamping keeps a transport
	 * error from overflowing the subtraction below. */
	if (pos < 0)
		pos = 0;
	else if (pos > w->period)
		pos = w->period;

	w->touching = 1;

	if (w->fresh) {
		/* Rising edge: anchor here and credit nothing. A finger that lifted
		 * at one position and landed at another must not fabricate a turn
		 * out of the distance between the two. */
		w->fresh = 0;
		w->anchor_pos = pos;
		vel_reset(w);
		return 0;
	}

	/* ── 1. Shortest arc on the seam ─────────────────────────────────── */
	dpos = pos - w->anchor_pos;
	if (dpos > w->period / 2)
		dpos -= w->period;
	else if (dpos < -(w->period / 2))
		dpos += w->period;
	w->anchor_pos = pos;

	sgn = (dpos > 0) - (dpos < 0);
	if (sgn == 0) {
		/* Motionless sample: no step, but it occupies the velocity window
		 * so that a stopped finger reports 0. */
		vel_push(w, 0, dt);
		/* Nothing moved, so emitted_pos(w) == last_step by construction;
		 * say it as 0 rather than depend on the subtraction. */
		return 0;
	}

	/* ── 2. Direction-reversal hysteresis ────────────────────────────── */
	if (w->reversal > 0 && w->dir != 0 && sgn != (int)w->dir) {
		/* Travel against the accepted direction: swallow it until it
		 * exceeds `reversal`, then flip and credit only the part beyond
		 * the threshold. Crediting the whole excursion would make the flip
		 * a jump of `reversal` units, and crediting nothing ever would
		 * make a genuine reversal impossible. */
		w->rev_acc += abs_i32(dpos);
		if (w->rev_acc <= w->reversal) {
			vel_push(w, 0, dt);
			return 0;
		}
		credited = (w->rev_acc - w->reversal) * sgn;
		w->rev_acc = 0;
	} else if (w->rev_acc > 0) {
		/* The finger came back the way it went. The dead-band excursion it
		 * has to repay is swallowed, so a symmetric wiggle cannot creep the
		 * menu forward one step at a time — which is the ratchet this whole
		 * branch exists to prevent. */
		const int32_t mag = abs_i32(dpos);

		if (mag <= w->rev_acc) {
			w->rev_acc -= mag;
			vel_push(w, 0, dt);
			return 0;
		}
		credited = (mag - w->rev_acc) * sgn;
		w->rev_acc = 0;
	} else {
		/* reversal == 0 (hysteresis disabled) also lands here, so the
		 * positive control in test_wheel sees this path's behaviour. */
		credited = dpos;
	}
	w->dir = (int8_t)sgn;

	/* ── 3. Exact conversion to wheel units ──────────────────────────── */
	dunits = units_from_delta(w, credited);
	w->unit_pos += dunits;
	/* One shortest-arc delta is at most half a turn, so at most one wrap;
	 * loops rather than an if because the invariant matters more than the
	 * instruction count. */
	while (w->unit_pos >= NT_WHEEL_UNITS) {
		w->unit_pos -= NT_WHEEL_UNITS;
		w->turn++;
	}
	while (w->unit_pos < 0) {
		w->unit_pos += NT_WHEEL_UNITS;
		w->turn--;
	}

	vel_push(w, credited, dt);

	/* ── 4. Quantise onto the runtime detent grid, emit grid steps ───── */
	{
		const int32_t idx = emitted_pos(w);
		const int steps = (int)(idx - w->last_step);

		w->last_step = idx;
		return steps;
	}
}

int32_t nt_wheel_velocity(const nt_wheel_t *w)
{
	/* One guarded division per query over the accumulated window, never one
	 * per sample. Truncation toward zero keeps the sign symmetric. */
	if (!w->touching || w->vel_sum_dt <= 0)
		return 0;
	return w->vel_sum_pos / w->vel_sum_dt;
}

int nt_wheel_active(const nt_wheel_t *w)
{
	return w->touching != 0;
}
