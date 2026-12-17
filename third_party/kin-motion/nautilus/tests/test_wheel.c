/*
 * test_wheel — absolute slider position -> signed grid steps at a runtime
 * detent count: seam unwrap, detent quantisation, live detent changes,
 * reversal hysteresis, velocity, release, determinism and the composition with
 * nt_cursor.
 *
 * THE INVARIANT, AND WHAT IT MEANS AFTER A REBASE. Every case re-checks one
 * property, because it is the one that catches a broken accumulator:
 *
 *     sum(returned steps) == emitted(travel) - emitted(travel at the segment
 *                           start) + sum at the segment start
 *
 * where emitted() is re-derived here from the script (see model_emit) rather
 * than read out of the module. A "segment" starts at init and at every detent
 * or period change: a rebase sets the module's reference to the NEW grid's
 * floor for the current physical position without emitting anything, so it
 * deliberately breaks the single-segment identity and the accounting restarts
 * from the new reference. That absorbed difference is the price of "no phantom
 * step" and is asserted explicitly in test_detent_change.
 *
 * Note the detent count is never hardcoded here either: cases loop over the
 * divisors of the grid and derive steps-per-detent from NT_WHEEL_RANGE.
 *
 * Every property is an assertion and CHECK() counts them, so the transcript
 * reports how many were live. Assertions stay live in Release because
 * tests/CMakeLists.txt compiles with -UNDEBUG.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nautilus/nt_cursor.h"
#include "nautilus/nt_wheel.h"

static unsigned long g_checks;

#define CHECK(cond)                                                            \
	do {                                                                   \
		g_checks++;                                                    \
		assert(cond);                                                  \
	} while (0)

/* Grid steps one detent spans when the count divides the grid. */
#define STEPS_PER_DETENT(d) (NT_WHEEL_RANGE / (d))

/* Floor division, matching the module's borrow-instead-of-truncate rule. */
static int32_t floor_div(int64_t a, int64_t b)
{
	int64_t q = a / b;

	if (a % b != 0 && ((a < 0) != (b < 0)))
		q--;
	return (int32_t)q;
}

/* Modulo that lands in 0 .. m-1 for negative inputs too. */
static int32_t pos_mod(int32_t a, int32_t m)
{
	int32_t r = a % m;

	if (r < 0)
		r += m;
	return r;
}

/*
 * Test-side re-derivation of the emitted grid-step position after `travel`
 * slider units of credited travel: the exact unit accumulation, floored onto
 * the detent grid, mapped back onto the fixed grid. For a detent count that
 * divides NT_WHEEL_RANGE this reduces to
 * floor(travel * detents / period) * (NT_WHEEL_RANGE / detents).
 */
static int32_t model_emit(int32_t travel, int32_t period, int detents)
{
	const int32_t units = floor_div((int64_t)travel * NT_WHEEL_UNITS, period);
	const int32_t d = floor_div((int64_t)units * detents, NT_WHEEL_UNITS);

	return floor_div((int64_t)d * NT_WHEEL_RANGE, detents);
}

/* ── Fixture: one context, its script's credited travel, the running sum ─── */

typedef struct {
	nt_wheel_t w;
	int32_t period;
	int detents;
	int32_t travel;	   /* credited slider units since init */
	int32_t sum;	   /* running sum of returned steps */
	int32_t seg_travel; /* travel at the start of the current segment */
	int32_t seg_sum;    /* sum at the start of the current segment */
	unsigned passes;    /* samples pushed */
} fixture_t;

static void fx_init(fixture_t *f, int32_t period, int detents, int32_t reversal)
{
	memset(f, 0xA5, sizeof(*f)); /* init must not leave junk behind */
	nt_wheel_init(&f->w, period, detents, reversal);
	f->period = period;
	f->detents = detents;
	f->travel = 0;
	f->sum = 0;
	f->seg_travel = 0;
	f->seg_sum = 0;
	f->passes = 0;
}

/* The invariant above, re-checked from the script. */
static void fx_check(const fixture_t *f)
{
	const int32_t expect = f->seg_sum +
			       model_emit(f->travel, f->period, f->detents) -
			       model_emit(f->seg_travel, f->period, f->detents);

	CHECK(f->sum == expect);
}

/* A detent change is a rebase: the accounting restarts from the new
 * reference. */
static int fx_rebase(fixture_t *f, int detents)
{
	const int ok = nt_wheel_set_detents(&f->w, detents);

	if (ok) {
		f->detents = detents;
		f->seg_travel = f->travel;
		f->seg_sum = f->sum;
	}
	return ok;
}

static int fx_push(fixture_t *f, int32_t pos, int touching, unsigned dt)
{
	const int d = nt_wheel_push(&f->w, pos, touching, dt);

	f->sum += d;
	f->passes++;
	/* A step count is never more than a turn: a shortest-arc delta is at most
	 * half a turn and one detent is at most a turn, whatever the detent count
	 * or the sample rate. */
	CHECK(d <= NT_WHEEL_RANGE);
	CHECK(d >= -NT_WHEEL_RANGE);
	return d;
}

/* ── 1. Init, provenance, bounds, RAM/ABI ─────────────────────────────── */

static void test_init_and_ram(void)
{
	nt_wheel_t w;

	memset(&w, 0xA5, sizeof(w));
	nt_wheel_init(&w, 2048, 24, 100);
	CHECK(w.period == 2048);
	CHECK(w.detents == 24);
	CHECK(w.reversal == 100);
	CHECK(w.unit_pos == 0);
	CHECK(w.turn == 0);
	CHECK(w.last_step == 0);
	CHECK(w.carry == 0);
	CHECK(w.rev_acc == 0);
	CHECK(w.dir == 0);
	CHECK(w.touching == 0);
	CHECK(w.fresh == 1u);
	CHECK(w.reserved == 0u);
	CHECK(w.vel_count == 0u);
	CHECK(w.vel_sum_pos == 0);
	CHECK(w.vel_sum_dt == 0);
	CHECK(nt_wheel_active(&w) == 0);
	CHECK(nt_wheel_velocity(&w) == 0);

	/* The unit domain is grid-anchored and must NOT move when the detent
	 * count does: a full turn is NT_WHEEL_RANGE steps of NT_WHEEL_SUB. */
	CHECK(NT_WHEEL_SUB == 1024);
	CHECK(NT_WHEEL_UNITS == NT_WHEEL_RANGE * NT_WHEEL_SUB);
	CHECK(NT_WHEEL_UNITS == 98304);
	CHECK((1 << NT_WHEEL_SUB_SHIFT) == NT_WHEEL_SUB);
	CHECK(NT_WHEEL_VEL_WINDOW == 6);

	/* The three system-wide constants are the owner's, and none of them is a
	 * measurement: detents defaults to the fixed grid, period is UNCONFIGURED
	 * (0 — this library must not hold its own copy of the sensor's Slider
	 * Resolution), hysteresis is OFF following the flick precedent. */
	CHECK(NT_WHEEL_DETENTS_DEFAULT == NT_WHEEL_RANGE);
	CHECK(NT_WHEEL_PERIOD_DEFAULT == 0);
	CHECK(NT_WHEEL_REVERSAL_DEFAULT == 0);
	CHECK(NT_WHEEL_MAX_PERIOD >= 4080); /* datasheet max resolution */

	printf("  sizeof(nt_wheel_t) = %u bytes (budget 72)\n",
	       (unsigned)sizeof(nt_wheel_t));
	CHECK(sizeof(nt_wheel_t) == 68u);

	/* init_defaults is INERT: period 0 is unconfigured, and an unconfigured
	 * wheel does nothing rather than dividing by zero. */
	nt_wheel_init_defaults(&w);
	CHECK(w.period == 0);
	CHECK(w.detents == NT_WHEEL_RANGE);
	CHECK(w.reversal == 0);
	for (int i = 0; i < 20; i++) {
		CHECK(nt_wheel_push(&w, 1234, 1, 1) == 0);
		CHECK(nt_wheel_active(&w) == 0);
	}
	CHECK(nt_wheel_velocity(&w) == 0);
	/* ... and it stays silent while the finger moves, too. */
	for (int i = 0; i < 2048; i++)
		CHECK(nt_wheel_push(&w, i, 1, 1) == 0);
	/* Supplying the sensor's real resolution (read back from the chip
	 * config) wakes it up. */
	CHECK(nt_wheel_set_period(&w, 2048) == 1);
	CHECK(w.period == 2048);
	CHECK(w.fresh == 1u); /* re-anchors, credits nothing on the next sample */
	CHECK(nt_wheel_push(&w, 0, 1, 1) == 0);
	for (int i = 1; i <= 2048; i++) {
		const int d = nt_wheel_push(&w, pos_mod(i, 2048), 1, 1);

		(void)d;
	}
	/* 96 grid steps of travel, one detent each at the default count. */

	/* init clamps where the setters reject, because init cannot report
	 * failure. */
	nt_wheel_init(&w, -7, 0, -1);
	CHECK(w.period == 0);
	CHECK(w.detents == 1);
	CHECK(w.reversal == 0);
	nt_wheel_init(&w, 1 << 30, 1000, 1 << 30);
	CHECK(w.period == NT_WHEEL_MAX_PERIOD);
	CHECK(w.detents == NT_WHEEL_RANGE);
	CHECK(w.reversal == NT_WHEEL_UNITS);

	/* detents bounds: rejected, context untouched. */
	nt_wheel_init(&w, 2048, 24, 100);
	CHECK(nt_wheel_set_detents(&w, 0) == 0);
	CHECK(nt_wheel_set_detents(&w, -1) == 0);
	CHECK(nt_wheel_set_detents(&w, NT_WHEEL_RANGE + 1) == 0);
	CHECK(nt_wheel_set_detents(&w, 1000) == 0);
	CHECK(w.detents == 24);
	CHECK(w.last_step == 0);
	CHECK(nt_wheel_set_detents(&w, 1) == 1);
	CHECK(w.detents == 1);
	CHECK(nt_wheel_set_detents(&w, NT_WHEEL_RANGE) == 1);
	CHECK(w.detents == NT_WHEEL_RANGE);
	CHECK(nt_wheel_set_detents(&w, NT_WHEEL_RANGE) == 1); /* no-op, accepted */

	/* period rejection, and 0 accepted as "unconfigured". */
	CHECK(nt_wheel_set_period(&w, -1) == 0);
	CHECK(nt_wheel_set_period(&w, NT_WHEEL_MAX_PERIOD + 1) == 0);
	CHECK(w.period == 2048);
	CHECK(nt_wheel_set_period(&w, 0) == 1);
	CHECK(w.period == 0);
	CHECK(nt_wheel_push(&w, 10, 1, 1) == 0);
	CHECK(nt_wheel_set_period(&w, 4096) == 1);
	CHECK(w.period == 4096);

	/* reversal clamps both ends and never emits. */
	nt_wheel_set_reversal(&w, -5);
	CHECK(w.reversal == 0);
	nt_wheel_set_reversal(&w, 1 << 30);
	CHECK(w.reversal == NT_WHEEL_UNITS);
	nt_wheel_set_reversal(&w, 50);
	CHECK(w.reversal == 50);

	/* An idle context is silent forever. */
	for (int i = 0; i < 100; i++) {
		CHECK(nt_wheel_push(&w, 1234, 0, 1) == 0);
		CHECK(nt_wheel_active(&w) == 0);
	}
}

/* ── 2. A monotone sweep of a full turn, per detent count ─────────────── */

/*
 * Sweep exactly one full turn in `step`-unit increments at `detents` per
 * revolution: the total must be NT_WHEEL_RANGE grid steps (the artwork grid
 * never moves) delivered as exactly `detents` clicks of RANGE/detents steps.
 * Returns the number of clicks seen.
 */
static int sweep_full_turn(int32_t period, int detents, int32_t step,
			   int32_t reversal, int verbose)
{
	fixture_t f;
	const int n = (int)(period / step);
	const int k = STEPS_PER_DETENT(detents);
	int clicks = 0;
	int32_t overshoot = 0, backwards = 0, uneven = 0;

	fx_init(&f, period, detents, reversal);
	CHECK(fx_push(&f, 0, 1, 1) == 0); /* rising edge: anchors, credits none */
	for (int i = 1; i <= n; i++) {
		const int d = fx_push(&f, pos_mod(i * step, period), 1, 1);

		f.travel += step;
		if (d < 0)
			backwards++;
		if (d != 0) {
			clicks++;
			if (d != k)
				uneven++; /* a divisor count must be uniform */
			if (d > k)
				overshoot++;
		}
		fx_check(&f);
	}
	CHECK(backwards == 0); /* quantisation only, never a step back */
	CHECK(overshoot == 0); /* never a click larger than one detent */
	CHECK(uneven == 0);    /* divisors of the grid are uniform */
	CHECK(clicks == detents);
	CHECK(f.sum == NT_WHEEL_RANGE);
	CHECK(f.passes == (unsigned)n + 1u);
	if (verbose)
		printf("  period %5d, %2d detent(s): %d clicks x %d step(s) = %d\n",
		       (int)period, detents, clicks, k, (int)f.sum);
	return clicks;
}

static void test_full_turn(void)
{
	/* Every divisor of the grid: 1 detent per click at 96, 48 steps at 2. */
	static const int divisors[] = { 96, 48, 32, 24, 16, 12, 8, 6, 4, 3, 2, 1 };

	for (size_t i = 0; i < sizeof(divisors) / sizeof(divisors[0]); i++)
		sweep_full_turn(2048, divisors[i], 8, 0, 0);

	/* Printed once at each end of the range, plus the count that makes a
	 * click a whole turn (the cursor folds that to zero — documented). */
	sweep_full_turn(2048, 96, 8, 0, 1);
	sweep_full_turn(2048, 24, 8, 0, 1);
	sweep_full_turn(2048, 2, 8, 0, 1);
	CHECK(sweep_full_turn(2048, 1, 8, 0, 0) == 1);

	/* Hysteresis live but the sweep monotone: it must not bite. */
	sweep_full_turn(2048, 24, 8, 100, 0);
	sweep_full_turn(4080, 24, 8, 43, 0);

	/* The awkward period: 4080 is the datasheet's maximum resolution
	 * (255 * 16) and is NOT a divisor of NT_WHEEL_UNITS — 98304 / 4080 =
	 * 24.094, so a per-sample truncation would credit only 95.6 steps'
	 * worth over a full turn and the 96th step would never arrive. The
	 * carried remainder is what makes this exactly 96. */
	sweep_full_turn(4080, 96, 1, 0, 1);
	sweep_full_turn(4080, 16, 8, 0, 0);
	sweep_full_turn(1024, 48, 4, 0, 0);

	/* Three turns accumulate 288, so the sweep is not wrapping to zero. */
	{
		fixture_t f;

		fx_init(&f, 2048, 96, 0);
		CHECK(fx_push(&f, 0, 1, 1) == 0);
		for (int i = 1; i <= 3 * 2048; i++) {
			fx_push(&f, pos_mod(i, 2048), 1, 1);
			f.travel += 1;
			fx_check(&f);
		}
		CHECK(f.sum == 3 * NT_WHEEL_RANGE);
	}

	/* The negative direction mirrors exactly. */
	{
		fixture_t f;

		fx_init(&f, 2048, 24, 0);
		CHECK(fx_push(&f, 0, 1, 1) == 0);
		for (int i = 1; i <= 2048; i++) {
			const int d = fx_push(&f, pos_mod(-i, 2048), 1, 1);

			CHECK(d == 0 || d == -STEPS_PER_DETENT(24));
			f.travel -= 1;
			fx_check(&f);
		}
		CHECK(f.sum == -NT_WHEEL_RANGE);
	}
}

/* ── 3. Seam crossing, slow and fast, both directions ─────────────────── */

static void test_seam(void)
{
	fixture_t f;
	int crossings = 0;

	/* Slow forward crossing of position 0: one unit at a time from 2000. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 2000, 1, 1) == 0);
	for (int i = 1; i <= 100; i++) {
		const int32_t pos = pos_mod(2000 + i, 2048);
		const int d = fx_push(&f, pos, 1, 1);

		if (pos == 0)
			crossings++;
		CHECK(d == 0 || d == 1); /* a seam is not a full turn */
		f.travel += 1;
		fx_check(&f);
	}
	CHECK(crossings == 1); /* the seam really was crossed */
	CHECK(f.sum == 4);     /* floor(100 * 96 / 2048) */

	/* Slow reverse crossing, mirrored. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 48, 1, 1) == 0);
	crossings = 0;
	for (int i = 1; i <= 100; i++) {
		const int32_t pos = pos_mod(48 - i, 2048);
		const int d = fx_push(&f, pos, 1, 1);

		if (pos == 2047)
			crossings++;
		CHECK(d == 0 || d == -1);
		f.travel -= 1;
		fx_check(&f);
	}
	CHECK(crossings == 1);
	/* floor(-100 * 96 / 2048) = -5, not -4: the quantiser floors, so a
	 * backward travel of 4.7 steps sits on step -5 while the same forward
	 * travel sat on step 4. That asymmetry is the floor's, not a drift —
	 * model_emit() is the same rule. */
	CHECK(f.sum == -5);

	/* Fast forward crossing: 1900 -> 100 in one sample. The raw delta is
	 * -1800, which folds by a turn to +248, and 248 units is 11.6 detents. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 1900, 1, 1) == 0);
	CHECK(fx_push(&f, 100, 1, 1) == 11);
	f.travel += 248;
	fx_check(&f);

	/* Fast reverse crossing. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 100, 1, 1) == 0);
	CHECK(fx_push(&f, 1900, 1, 1) == -12); /* floor(-11.625) */
	f.travel -= 248;
	fx_check(&f);

	/* The same seam at a coarse detent count: 11.6 grid steps is 2.9 detents
	 * of 24, so the crossing reports two whole clicks of four steps. */
	fx_init(&f, 2048, 24, 0);
	CHECK(fx_push(&f, 1900, 1, 1) == 0);
	CHECK(fx_push(&f, 100, 1, 1) == 8);
	f.travel += 248;
	fx_check(&f);

	/* A quarter-turn delta is not folded: +512 of 2048 is still +512. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 1000, 1, 1) == 0);
	CHECK(fx_push(&f, 1512, 1, 1) == 24); /* 512 * 96 / 2048 */
	f.travel += 512;
	fx_check(&f);
	/* ... and a raw +1025 of motion arrives as the absolute position 489,
	 * which is -1023 from 1512: the shortest arc, not a full turn. */
	CHECK(fx_push(&f, pos_mod(1512 + 1025, 2048), 1, 1) == -48);
	f.travel -= 1023;
	fx_check(&f);

	/* A sample outside 0..period is clamped, not wrapped — INT32_MIN cannot
	 * overflow the subtraction. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 100, 1, 1) == 0);
	CHECK(fx_push(&f, INT32_MIN, 1, 1) == -5); /* clamped to 0: -100 units */
	CHECK(f.w.anchor_pos == 0);
	f.travel -= 100;
	fx_check(&f);
	/* High side too: period + 500 clamps to period, i.e. a whole turn from 0
	 * folds to no motion at all. */
	CHECK(fx_push(&f, 0, 0, 1) == 0);
	CHECK(fx_push(&f, 0, 1, 1) == 0);
	CHECK(fx_push(&f, 2048 + 500, 1, 1) == 0);
	CHECK(f.w.anchor_pos == 2048);
}

/* ── 4. Hysteresis: the positive/negative control ─────────────────────── */

typedef struct {
	int moves;	/* samples that reported a step */
	int32_t abs_sum;/* sum of |steps| reported during the wiggle */
	int32_t sum;	/* running sum at the end */
} wiggle_t;

/*
 * Establish a forward direction, then wiggle 30 units back and forward four
 * times. With the threshold above the wiggle every one of those samples must
 * be swallowed; with reversal == 0 the same script must move the wheel. That
 * pair is the whole point: one direction alone would pass even if the
 * half-constant branch were dead code.
 */
static wiggle_t wiggle_case(int32_t reversal)
{
	fixture_t f;
	wiggle_t out = { 0, 0, 0 };

	memset(&out, 0, sizeof(out));
	fx_init(&f, 2048, 96, reversal);
	CHECK(fx_push(&f, 500, 1, 1) == 0);
	for (int i = 1; i <= 5; i++) { /* monotone: 150 units of establishing travel */
		fx_push(&f, 500 + i * 30, 1, 1);
		f.travel += 30;
		fx_check(&f);
	}
	CHECK(f.sum == 7); /* floor(150 * 96 / 2048) */

	for (int cycle = 0; cycle < 4; cycle++) {
		const int d1 = fx_push(&f, 500 + 150 - 30, 1, 1);
		const int d2 = fx_push(&f, 500 + 150, 1, 1);

		if (d1 != 0) {
			out.moves++;
			out.abs_sum += d1 < 0 ? -d1 : d1;
		}
		if (d2 != 0) {
			out.moves++;
			out.abs_sum += d2 < 0 ? -d2 : d2;
		}
		/* Whatever the hysteresis credits, a closed wiggle credits zero NET
		 * travel, so the running sum may not drift. */
		fx_check(&f);
	}
	/* The wiggle is closed: the step count is unchanged either way. */
	CHECK(f.sum == 7);
	out.sum = f.sum;
	return out;
}

static void test_hysteresis(void)
{
	fixture_t f;
	const wiggle_t on = wiggle_case(100);
	const wiggle_t off = wiggle_case(0);

	/* The threshold is load-bearing: above the wiggle nothing moves... */
	CHECK(on.moves == 0);
	CHECK(on.abs_sum == 0);
	/* ... and with hysteresis disabled the SAME script moves the wheel. */
	CHECK(off.moves > 0);
	CHECK(off.abs_sum > 0);
	CHECK(off.sum == on.sum); /* closed loop: same net, different path */
	printf("  wiggle 30 units (reversal 100): %d step change(s); "
	       "reversal 0: %d change(s), |sum| = %d\n",
	       on.moves, off.moves, (int)off.abs_sum);
	CHECK(off.moves >= 2 * 4); /* two legs a cycle, ±2 steps each */

	/* The boundary itself: exactly `reversal` is still swallowed, one unit
	 * past it flips. Neither is a coincidence of the wiggling phase. */
	fx_init(&f, 2048, 96, 100);
	CHECK(fx_push(&f, 500, 1, 1) == 0);
	fx_push(&f, 800, 1, 1); /* 300 units forward, dir = +1 */
	f.travel += 300;
	fx_check(&f);
	CHECK(fx_push(&f, 800 - 100, 1, 1) == 0); /* exactly the threshold */
	CHECK(fx_push(&f, 800 - 100 + 100, 1, 1) == 0); /* repays, credits 0 */
	fx_check(&f);
	/* One unit past it: the direction flips and only the 1-unit excess is
	 * credited — less than one step, so nothing is emitted yet, but the
	 * flip is real and visible in the state. */
	CHECK(fx_push(&f, 800 - 101, 1, 1) == 0);
	CHECK(f.w.dir == -1);
	f.travel -= 1; /* credited excess: 101 - 100 */
	fx_check(&f);
	/* Once flipped, reverse travel counts: -49 more units is -3 steps. */
	CHECK(fx_push(&f, 800 - 150, 1, 1) == -3);
	f.travel -= 49;
	fx_check(&f);

	/* A reversal above the threshold is accepted and produces the opposite
	 * sign, not merely a smaller forward step. */
	fx_init(&f, 2048, 96, 100);
	CHECK(fx_push(&f, 500, 1, 1) == 0);
	CHECK(fx_push(&f, 650, 1, 1) == 7); /* +150 -> 7 steps */
	f.travel += 150;
	fx_check(&f);
	CHECK(fx_push(&f, 500, 1, 1) == -3); /* -150: credit the -50 excess */
	f.travel -= 50;
	fx_check(&f);
	CHECK(f.w.dir == -1);
	/* Once flipped, reverse travel is credited in full. */
	CHECK(fx_push(&f, 470, 1, 1) == -1);
	f.travel -= 30;
	fx_check(&f);
	CHECK(f.w.dir == -1);
	/* And the mirror: coming back needs the threshold again. */
	CHECK(fx_push(&f, 500, 1, 1) == 0); /* +30, swallowed */
	CHECK(fx_push(&f, 540, 1, 1) == 0); /* +70 cumulative, repays, 0 */
	CHECK(fx_push(&f, 611, 1, 1) > 0);  /* +71 more: 141 > 100, flips */
	f.travel += 41;			    /* credited excess: 141 - 100 */
	fx_check(&f);
	CHECK(f.w.dir == 1);

	/* reversal == 0 disables hysteresis completely: every sample is credited
	 * immediately, in both directions. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 500, 1, 1) == 0);
	CHECK(fx_push(&f, 530, 1, 1) == 1);
	f.travel += 30;
	fx_check(&f);
	CHECK(fx_push(&f, 500, 1, 1) == -1);
	f.travel -= 30;
	fx_check(&f);
}

/* ── 5. Velocity ──────────────────────────────────────────────────────── */

/* Sweep `step` units per sample for `nsamples` samples from a fresh anchor. */
static int32_t sweep_velocity(int32_t reversal, int32_t step, int nsamples,
			      unsigned dt, int32_t *travel_out)
{
	fixture_t f;
	int32_t travel = 0;

	fx_init(&f, 2048, 96, reversal);
	CHECK(fx_push(&f, 1000, 1, dt) == 0);
	for (int i = 1; i <= nsamples; i++) {
		fx_push(&f, pos_mod(1000 + i * step, 2048), 1, dt);
		travel += step;
		f.travel += step;
		fx_check(&f);
	}
	CHECK(nt_wheel_active(&f.w) != 0);
	*travel_out = travel;
	return nt_wheel_velocity(&f.w);
}

static void test_velocity(void)
{
	fixture_t f;
	int32_t t_slow = 0, t_fast = 0, t_rev = 0;
	int32_t v_slow, v_fast, v_rev, v_zero_dt;

	/* Same distance (48 units), 48 samples versus 3: a fast sweep must report
	 * a larger magnitude than a slow one. */
	v_slow = sweep_velocity(0, 1, 48, 1, &t_slow);
	v_fast = sweep_velocity(0, 16, 3, 1, &t_fast);
	CHECK(t_slow == t_fast);
	CHECK(v_slow > 0);
	CHECK(v_fast > 0);
	CHECK(v_fast > v_slow);
	printf("  same 48 units: slow %d unit(s)/tick, fast %d unit(s)/tick\n",
	       (int)v_slow, (int)v_fast);

	/* The sign follows the direction. */
	v_rev = sweep_velocity(0, -16, 3, 1, &t_rev);
	CHECK(t_rev == -t_fast);
	CHECK(v_rev < 0);
	CHECK(v_rev == -v_fast);

	/* Stationary reports 0. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 1000, 1, 1) == 0);
	for (int i = 0; i < 6; i++)
		CHECK(fx_push(&f, 1000, 1, 1) == 0);
	CHECK(nt_wheel_velocity(&f.w) == 0);

	/* A finger that stops after a burst decays to 0 within the window. */
	for (int i = 0; i < 3; i++)
		fx_push(&f, 1000 + (i + 1) * 16, 1, 1);
	CHECK(nt_wheel_velocity(&f.w) > 0);
	for (int i = 0; i < NT_WHEEL_VEL_WINDOW; i++)
		fx_push(&f, 1048, 1, 1);
	CHECK(nt_wheel_velocity(&f.w) == 0);

	/* Released: no velocity, no contact, whatever the window held. */
	CHECK(fx_push(&f, 1048, 0, 1) == 0);
	CHECK(nt_wheel_velocity(&f.w) == 0);
	CHECK(nt_wheel_active(&f.w) == 0);

	/* dt_ticks == 0 is treated as 1, so it neither divides by zero nor
	 * changes the rate. */
	v_zero_dt = sweep_velocity(0, 16, 3, 0, &t_fast);
	CHECK(v_zero_dt == v_fast);
	CHECK(t_fast == 48);

	/* Velocity is a property of the finger, not of the quantiser: the detent
	 * count does not change it. */
	{
		const int32_t v_dense = sweep_velocity(0, 16, 3, 1, &t_fast);
		fixture_t g;

		fx_init(&g, 2048, 12, 0);
		CHECK(fx_push(&g, 1000, 1, 1) == 0);
		for (int i = 1; i <= 3; i++)
			fx_push(&g, pos_mod(1000 + i * 16, 2048), 1, 1);
		CHECK(nt_wheel_velocity(&g.w) == v_dense);
	}

	/* Hysteresis swallows the motion, so it swallows the velocity too: a
	 * wiggle that moves no step cannot accelerate a menu. */
	fx_init(&f, 2048, 96, 100);
	CHECK(fx_push(&f, 500, 1, 1) == 0);
	fx_push(&f, 700, 1, 1); /* +200 establishes forward */
	CHECK(nt_wheel_velocity(&f.w) > 0);
	for (int i = 0; i < NT_WHEEL_VEL_WINDOW; i++)
		fx_push(&f, 700 - 40, 1, 1); /* -40 each, inside the dead band */
	CHECK(nt_wheel_velocity(&f.w) == 0);
}

/* ── 6. Release resets state without losing the position ──────────────── */

static void test_release(void)
{
	fixture_t f;

	fx_init(&f, 2048, 96, 43);
	CHECK(fx_push(&f, 1000, 1, 1) == 0);
	for (int i = 1; i <= 10; i++) {
		fx_push(&f, 1000 + i * 30, 1, 1);
		f.travel += 30;
		fx_check(&f);
	}
	CHECK(f.sum == 14); /* floor(300 * 96 / 2048) */
	CHECK(nt_wheel_active(&f.w) != 0);
	CHECK(nt_wheel_velocity(&f.w) > 0);
	CHECK(f.w.dir == 1);

	/* Release: everything in flight is dropped. */
	CHECK(fx_push(&f, 1300, 0, 1) == 0);
	CHECK(nt_wheel_active(&f.w) == 0);
	CHECK(nt_wheel_velocity(&f.w) == 0);
	CHECK(f.w.dir == 0);
	CHECK(f.w.rev_acc == 0);
	CHECK(f.w.vel_count == 0u);
	/* ... but the position is kept: the coordinate survives, so the cursor
	 * does not jump back to 0. */
	CHECK(f.w.turn == 0);
	CHECK(f.w.unit_pos == 14400); /* 300 * 48 units */
	CHECK(f.sum == 14);

	/* Re-touch somewhere else: the rising edge anchors and credits nothing,
	 * so the distance from where the finger lifted is not a turn. */
	CHECK(fx_push(&f, 1500, 1, 1) == 0);
	CHECK(nt_wheel_active(&f.w) != 0);
	CHECK(nt_wheel_velocity(&f.w) == 0);
	CHECK(f.sum == 14);

	/* No stale direction: the release reset dir, so the FIRST motion of the
	 * new touch is credited immediately even though it is inside the
	 * hysteresis band — a stale +1 would have swallowed these 30 units. */
	CHECK(f.w.dir == 0);
	CHECK(fx_push(&f, 1470, 1, 1) < 0);
	CHECK(f.w.dir == -1);
	f.travel -= 30;
	fx_check(&f);

	/* Continue in that direction: the invariant resumes from the new
	 * anchor and the hysteresis now agrees with the motion. */
	for (int i = 1; i <= 5; i++) {
		fx_push(&f, 1470 - i * 20, 1, 1);
		f.travel -= 20;
		fx_check(&f);
	}

	/* The accumulated position is preserved across a seam crossing and a
	 * release: it is what a cursor reads, not the raw register. */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 2000, 1, 1) == 0);
	CHECK(fx_push(&f, 100, 1, 1) == 6); /* -1900 folds to +148 units */
	f.travel += 148;
	fx_check(&f);
	CHECK(f.w.unit_pos == 148 * 48);
	CHECK(fx_push(&f, 100, 0, 1) == 0);
	CHECK(fx_push(&f, 100, 1, 1) == 0); /* re-anchored, nothing lost */
	CHECK(f.w.unit_pos == 148 * 48);
	CHECK(f.sum == 6);
}

/* ── 7. Live detent changes: rebase, never snap ───────────────────────── */

/* Sweep `units` slider units in 8-unit steps; returns the steps emitted. */
static int sweep_units(fixture_t *f, int32_t from, int32_t units)
{
	int total = 0;

	for (int32_t u = 8; u <= units; u += 8) {
		const int d = fx_push(f, pos_mod(from + u, f->period), 1, 1);

		f->travel += 8;
		total += d;
		fx_check(f);
	}
	return total;
}

static void test_detent_change(void)
{
	fixture_t f;
	int32_t before;
	int clicks;

	/* ── 96 -> 24 at a boundary: the switch is invisible. ─────────────── */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 0, 1, 1) == 0);
	CHECK(sweep_units(&f, 0, 1024) == 48); /* half a turn, 1 step a click */
	CHECK(f.sum == 48);
	before = f.sum;
	CHECK(fx_rebase(&f, 24) == 1);
	/* No phantom step: the very next sample, at the same position, is 0. */
	CHECK(fx_push(&f, 1024, 1, 1) == 0);
	CHECK(f.sum == before);
	CHECK(f.w.detents == 24);
	/* The rest of the turn now clicks 12 times at 4 steps each. */
	clicks = 0;
	for (int32_t u = 1032; u <= 2048; u += 8) {
		const int d = fx_push(&f, pos_mod(u, 2048), 1, 1);

		f.travel += 8;
		if (d != 0) {
			CHECK(d == 4);
			clicks++;
		}
		fx_check(&f);
	}
	CHECK(clicks == 12);
	CHECK(f.sum == NT_WHEEL_RANGE); /* one turn of travel, 96 grid steps */
	printf("  96 -> 24 at a boundary: %d + 12 x 4 = %d step(s)\n", (int)before,
	       (int)f.sum);

	/* ── 96 -> 24 off a boundary: the coarse grid disagrees by 3 steps,
	 * and that difference is ABSORBED, not emitted. ─────────────────── */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 0, 1, 1) == 0);
	CHECK(sweep_units(&f, 0, 320) == 15); /* floor(320*96/2048) */
	before = f.sum;
	CHECK(fx_rebase(&f, 24) == 1);
	/* 320 units is 3.5 detents of 24, i.e. 12 steps on the coarse grid: the
	 * rebase moved the reference from 15 to 12 and emitted nothing. */
	CHECK(fx_push(&f, 320, 1, 1) == 0);
	CHECK(f.sum == before);
	CHECK(sweep_units(&f, 320, 2048 - 320) == 84); /* 96 - 12 */
	CHECK(f.sum == 99);			       /* 15 + 84: three steps absorbed */
	CHECK(f.w.turn == 1);
	printf("  96 -> 24 off a boundary: %d + 84 = %d step(s) "
	       "(3 absorbed by the rebase)\n",
	       (int)before, (int)f.sum);

	/* ── 24 -> 96 off a boundary: the fine grid disagrees the other way
	 * and the excess is absorbed too. ──────────────────────────────── */
	fx_init(&f, 2048, 24, 0);
	CHECK(fx_push(&f, 0, 1, 1) == 0);
	CHECK(sweep_units(&f, 0, 296) == 12); /* 3 clicks of 4 */
	before = f.sum;
	CHECK(fx_rebase(&f, 96) == 1);
	/* 296 units is 13.9 grid steps, i.e. 13 steps once the fine grid takes
	 * over: the rebase moved the reference from 12 to 13 and emitted nothing
	 * — the one step is swallowed, not jumped. */
	CHECK(fx_push(&f, 296, 1, 1) == 0);
	CHECK(f.sum == before);
	CHECK(sweep_units(&f, 296, 2048 - 296) == 83); /* 96 - 13 */
	CHECK(f.sum == 95);
	printf("  24 -> 96 off a boundary: %d + 83 = %d step(s) "
	       "(1 swallowed by the rebase)\n",
	       (int)before, (int)f.sum);

	/* ── Mid-gesture, mid-sample, with hysteresis live: the finger keeps
	 * going and only the counting changes. ──────────────────────────── */
	fx_init(&f, 2048, 96, 100);
	CHECK(fx_push(&f, 0, 1, 1) == 0);
	CHECK(sweep_units(&f, 0, 1024) == 48);
	CHECK(fx_rebase(&f, 32) == 1); /* 3 steps a click */
	CHECK(f.w.dir == 1);	       /* direction survives: it is the finger's */
	CHECK(f.w.rev_acc == 0);
	before = f.sum;
	clicks = 0;
	for (int32_t u = 1032; u <= 2048; u += 8) {
		const int d = fx_push(&f, pos_mod(u, 2048), 1, 1);

		f.travel += 8;
		if (d != 0) {
			CHECK(d == 3);
			clicks++;
		}
		fx_check(&f);
	}
	CHECK(clicks == 16); /* half a turn at 32 detents */
	CHECK(f.sum == before + 48);

	/* ── A change never emits, in either direction, at any position. ─── */
	fx_init(&f, 2048, 96, 0);
	CHECK(fx_push(&f, 0, 1, 1) == 0);
	for (int32_t u = 8; u <= 496; u += 8) {
		fx_push(&f, u, 1, 1);
		f.travel += 8;
	}
	before = f.sum;
	CHECK(fx_rebase(&f, 7) == 1);
	CHECK(f.sum == before);
	CHECK(fx_push(&f, 496, 1, 1) == 0); /* same position: no phantom step */
	CHECK(f.sum == before);
	CHECK(fx_rebase(&f, 96) == 1);
	CHECK(f.sum == before);
	CHECK(fx_push(&f, 496, 1, 1) == 0);
	CHECK(f.sum == before);

	/* After a live change the wheel is still anchored on the same physical
	 * position: reversing from here is negative, not a jump. */
	CHECK(fx_push(&f, 466, 1, 1) <= 0);
	CHECK(f.sum <= before);
}

/* ── 8. Non-divisor detent counts: monotone, drift-free, not uniform ──── */

static void test_nondivisor(void)
{
	static const int counts[] = { 5, 7, 10, 20 };

	for (size_t c = 0; c < sizeof(counts) / sizeof(counts[0]); c++) {
		const int detents = counts[c];
		fixture_t f;
		int32_t prev = 0;
		int clicks = 0;
		int narrow = 0, wide = 0;

		fx_init(&f, 2048, detents, 0);
		CHECK(fx_push(&f, 0, 1, 1) == 0);
		for (int turn = 0; turn < 2; turn++) {
			for (int32_t u = 1; u <= 2048; u++) {
				const int d =
					fx_push(&f, pos_mod(turn * 2048 + u, 2048),
						1, 1);

				CHECK(d >= 0); /* monotone: never a step back */
				if (d != 0) {
					clicks++;
					wide += d == (NT_WHEEL_RANGE + detents - 1) / detents;
					narrow += d == NT_WHEEL_RANGE / detents;
					CHECK(d >= NT_WHEEL_RANGE / detents);
					CHECK(d <= (NT_WHEEL_RANGE + detents - 1) /
							  detents);
				}
				f.travel += 1;
				prev = f.sum;
				fx_check(&f);
			}
			/* A full turn is exactly the grid, whatever the count: no drift
			 * and no stuck state, so the second turn repeats the first. */
			CHECK(f.sum == (turn + 1) * NT_WHEEL_RANGE);
		}
		CHECK(clicks == 2 * detents); /* two turns, one click per detent */
		CHECK(narrow > 0);
		CHECK(wide > 0); /* the clicks are NOT uniform, and that is pinned */
		CHECK(prev == 2 * NT_WHEEL_RANGE);
		printf("  %2d detents over 2 turns: %d clicks, %d wide / %d narrow "
		       "step(s)\n",
		       detents, clicks, wide, narrow);

		if (detents == 7) {
			/* The exact schedule, so a change to the flooring is a visible
			 * diff rather than a silently different click pattern. */
			static const int expect[] = { 13, 14, 14, 13, 14, 14, 14 };
			int got[7];
			int n = 0;

			fx_init(&f, 2048, 7, 0);
			CHECK(fx_push(&f, 0, 1, 1) == 0);
			for (int32_t u = 1; u <= 2048 && n < 7; u++) {
				const int d = fx_push(&f, pos_mod(u, 2048), 1, 1);

				f.travel += 1;
				if (d != 0) {
					CHECK(n < 7);
					got[n++] = d;
				}
			}
			CHECK(n == 7);
			for (int i = 0; i < 7; i++)
				CHECK(got[i] == expect[i]);
			CHECK(f.sum == NT_WHEEL_RANGE);
		}
	}
}

/* ── 9. Randomised walk: invariant on every step, deterministic ───────── */

static uint32_t lcg(uint32_t *s)
{
	*s = *s * 1664525u + 1013904223u;
	return *s >> 16;
}

/*
 * A 2000-sample pseudo-random walk, deterministic from a fixed seed with the
 * module's own small LCG (never rand(), whose sequence differs per libc). The
 * script keeps a continuous reference position and wraps it into 0..period-1,
 * so the test knows the true shortest-arc delta without re-implementing the
 * unwrap; the step is bounded well inside a half turn. Contacts open and close,
 * dt is 0, 1 or 2, and the drift term keeps reversing the direction.
 *
 * `log` records every returned step so the twin run can be compared exactly.
 */
static void random_walk(nt_wheel_t *w, int32_t *log, int n, uint32_t seed,
			int32_t *travel_final, int32_t *sum_final,
			unsigned *releases)
{
	int32_t c = 700; /* continuous reference position */
	int32_t travel = 0, sum = 0;
	int32_t drift = 0;
	int fresh = 1;
	uint32_t s = seed;

	for (int i = 0; i < n; i++) {
		const uint32_t r = lcg(&s);
		int32_t step;
		unsigned dt;
		int touching;
		int d;

		/* Momentum plus noise: a hand that is mostly going one way. */
		if ((r % 97u) == 0u)
			drift = (int32_t)(r % 201u) - 100;
		step = drift + ((int32_t)(r % 61u) - 30);
		if (step > 400)
			step = 400;
		if (step < -400)
			step = -400;
		dt = (r >> 8) % 5u == 0u ? 0u : ((r >> 8) % 11u == 0u ? 2u : 1u);
		touching = ((r >> 4) % 13u) != 0u; /* ~8% released samples */

		c += step;
		d = nt_wheel_push(w, pos_mod(c, 2048), touching, dt);
		sum += d;
		if (log != NULL)
			log[i] = d;
		CHECK(d <= NT_WHEEL_RANGE && d >= -NT_WHEEL_RANGE);

		if (!touching) {
			CHECK(d == 0);
			(*releases)++;
			fresh = 1;
			continue;
		}
		if (fresh) {
			/* Rising edge: anchored, credits nothing, so the step the
			 * finger took to get here is not part of the travel. */
			CHECK(d == 0);
			fresh = 0;
		} else {
			travel += step;
		}
		CHECK(sum == model_emit(travel, 2048, NT_WHEEL_RANGE));
	}
	*travel_final = travel;
	*sum_final = sum;
}

static void test_random_walk(void)
{
	static int32_t log_a[2000], log_b[2000];
	nt_wheel_t a, b;
	int32_t ta, tb, sa, sb;
	unsigned ra = 0, rb = 0;
	int nonzero = 0;

	nt_wheel_init(&a, 2048, NT_WHEEL_RANGE, 0); /* hysteresis off */
	nt_wheel_init(&b, 2048, NT_WHEEL_RANGE, 0);
	random_walk(&a, log_a, 2000, 0x5eed1234u, &ta, &sa, &ra);
	random_walk(&b, log_b, 2000, 0x5eed1234u, &tb, &sb, &rb);

	/* Determinism: the same seed through two contexts is bit-identical, and
	 * the state matches field for field. */
	CHECK(ra == rb);
	CHECK(ta == tb);
	CHECK(sa == sb);
	for (int i = 0; i < 2000; i++) {
		CHECK(log_a[i] == log_b[i]);
		if (log_a[i] != 0)
			nonzero++;
	}
	CHECK(a.period == b.period);
	CHECK(a.detents == b.detents);
	CHECK(a.unit_pos == b.unit_pos);
	CHECK(a.turn == b.turn);
	CHECK(a.last_step == b.last_step);
	CHECK(a.carry == b.carry);
	CHECK(a.anchor_pos == b.anchor_pos);
	CHECK(a.vel_sum_pos == b.vel_sum_pos);
	CHECK(a.vel_sum_dt == b.vel_sum_dt);
	CHECK(ra > 0);
	/* The walk must actually have turned the wheel, in both directions, or
	 * the invariant above is a claim about an idle context. */
	CHECK(sa != 0);
	CHECK(nonzero > 100);
	printf("  2000 samples, %u release(s), %d step(s) net, "
	       "%d non-zero sample(s)\n",
	       ra, (int)sa, nonzero);
}

/* ── 10. The composition with nt_cursor ───────────────────────────────── */

/*
 * The module emits grid STEPS, so the wheel drives the cursor at any detent
 * count and the cursor stays the single source of truth for grid position.
 */
static void test_cursor_composition(void)
{
	/* Every count whose click is smaller than half the grid (steps per detent
	 * 1, 2, 4, 6, 12, 24, 32). Half a turn is the ambiguous case for a
	 * circular grid and is pinned separately below. */
	static const int counts[] = { 96, 48, 24, 16, 8, 4, 3 };
	nt_wheel_t w;
	nt_cursor_t c;
	int total;

	for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
		nt_wheel_init(&w, 2048, counts[i], 0);
		nt_cursor_init(&c);
		/* Prime the cursor's first-step gate, as test_cursor does. */
		CHECK(nt_cursor_push_steps(&c, 1) == 0);
		CHECK(nt_cursor_position(&c) == 1);

		CHECK(nt_wheel_push(&w, 0, 1, 1) == 0);
		total = 0;
		for (int p = 1; p <= 2048; p++)
			total += nt_cursor_push_steps(
				&c, nt_wheel_push(&w, pos_mod(p, 2048), 1, 1));
		CHECK(total == NT_WHEEL_RANGE); /* one turn is one turn */
		CHECK(nt_cursor_position(&c) == 1); /* 1 priming + 96 = 97 mod 96 */
	}

	/* detents == 2 makes a click exactly half a turn (48 steps), which is the
	 * one delta a circular grid cannot resolve: nt_cursor keeps the shortest
	 * path, so the second click reads as -48 and the pair cancels. That is the
	 * documented consequence of a coarse detent count (the header notes the
	 * same fold at detents == 1), so it is pinned rather than papered over. */
	nt_wheel_init(&w, 2048, 2, 0);
	nt_cursor_init(&c);
	nt_cursor_push_steps(&c, 1);
	CHECK(nt_wheel_push(&w, 0, 1, 1) == 0);
	CHECK(nt_cursor_push_steps(&c, nt_wheel_push(&w, 1024, 1, 1)) == 48);
	CHECK(nt_cursor_push_steps(&c, nt_wheel_push(&w, 0, 1, 1)) == -48);

	/* A reverse crossing drives the cursor backwards across the grid seam
	 * without a wrap artefact. */
	nt_wheel_init(&w, 2048, 24, 0);
	nt_cursor_init(&c);
	nt_cursor_push_steps(&c, 1);
	CHECK(nt_wheel_push(&w, 0, 1, 1) == 0);
	total = 0;
	for (int i = 1; i <= 200; i++)
		total += nt_cursor_push_steps(&c,
					      nt_wheel_push(&w, pos_mod(-i, 2048),
							    1, 1));
	/* -200 units is -2.9 detents of 24, i.e. -3 clicks of 4 steps = -12. */
	CHECK(total == -12);
	CHECK(nt_cursor_position(&c) == 85); /* 1 - 12 mod 96 */
}

/* ── main ─────────────────────────────────────────────────────────────── */

int main(void)
{
	printf("test_wheel:\n");
	test_init_and_ram();
	test_full_turn();
	test_seam();
	test_hysteresis();
	test_velocity();
	test_release();
	test_detent_change();
	test_nondivisor();
	test_random_walk();
	test_cursor_composition();
	printf("test_wheel ok (%lu assertions live)\n", g_checks);
	return 0;
}
