/*
 * scroll-gain-ladder — the ladder is a DOUBLING ladder, and the gain is exactly
 * 1 << stage at every gear.
 *
 * The gate is black-box on purpose. It does not read enter_pm out of the module
 * and compare it to a macro (that would be a test of the header, not of the
 * behaviour); it measures the settled gear for every velocity in 0..150 by
 * pushing at it until the ladder stops moving, then RECOVERS the thresholds
 * from that table. The two claims are then checkable without knowing how the
 * ladder is coded:
 *
 *   1. the measured threshold of gear k+1 is exactly twice the measured
 *      threshold of gear k (a LINEAR ladder — enter(k) = base * k — passes the
 *      first three rungs and then diverges at k >= 3, and this gate goes red);
 *   2. the gain reported at the settled gear is exactly 1 << stage, so content
 *      speed is the product of two ladders rather than one of them.
 *
 * The full-range comparison is what makes the recovery trustworthy: every one
 * of the 151 velocities must land on the gear the recovered thresholds predict,
 * including just below and just above each rung.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

#define V_MAX 150 /* above the top rung (128), so the top gear is measured too */
#define DIVISOR 8 /* 96-detent wheel driving a 12-item ring */

/* The gear an nt_scroll context settles on at a velocity, measured. */
static int measure(int32_t vel_pm)
{
	nt_scroll_t s;

	nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
	return sc_settle_stage(&s, vel_pm, 0);
}

int main(void)
{
	int settled[V_MAX + 1];
	int threshold[NT_SCROLL_STAGE_MAX + 1];
	nt_scroll_t s;

	printf("scroll-gain-ladder:\n");

	/* ── 1. Measure the whole ladder ──────────────────────────────────── */
	for (int v = 0; v <= V_MAX; v++)
		settled[v] = measure(v);

	/* Recover the threshold of each gear: the lowest velocity that lands on it
	 * or above. threshold[0] is 0 by definition — stage 0 is where you start,
	 * not a threshold. */
	threshold[0] = 0;
	for (int k = 1; k <= NT_SCROLL_STAGE_MAX; k++) {
		threshold[k] = -1;
		for (int v = 0; v <= V_MAX; v++) {
			if (settled[v] >= k) {
				threshold[k] = v;
				break;
			}
		}
		SC_CHECK(threshold[k] > 0); /* the gear is reachable at all */
	}

	printf("  measured ladder (v_pm -> stage, gain):\n");
	for (int k = 0; k <= NT_SCROLL_STAGE_MAX; k++) {
		/* The gain at the gear, measured at its own threshold (or at v = 0 for
		 * stage 0, which has no threshold). */
		const int32_t v = k == 0 ? 0 : threshold[k];

		nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_settle_stage(&s, v, 0) == k);
		SC_CHECK(nt_scroll_gain(&s) == (1 << k));
		printf("    stage %d: opens at v_pm %3d (measured), gain %2d\n", k,
		       (int)v, nt_scroll_gain(&s));
	}

	/* ── 2. The thresholds double, measured against each other ────────── */
	SC_CHECK(threshold[1] == NT_SCROLL_ENTER_BASE_PM);
	for (int k = 2; k <= NT_SCROLL_STAGE_MAX; k++) {
		/* This is the claim, in one line: rung k+1 is at exactly twice rung
		 * k. A linear ladder gives threshold[k] = base * k and fails here at
		 * k = 3 (24 instead of 32) — see the report's mutation proof. */
		SC_CHECK(threshold[k] == 2 * threshold[k - 1]);
	}

	/* ── 3. Every velocity lands where the recovered ladder says ──────── */
	{
		int mismatches = 0;

		for (int v = 0; v <= V_MAX; v++) {
			int expect = 0;

			for (int k = 1; k <= NT_SCROLL_STAGE_MAX; k++)
				if (v >= threshold[k])
					expect = k;
			if (settled[v] != expect)
				mismatches++;
			SC_CHECK(settled[v] == expect);
		}
		SC_CHECK(mismatches == 0); /* monotone, no gaps, no islands */
	}

	/* ── 4. The gain is 1 << stage at EVERY gear, not just at the rungs ── */
	{
		int32_t prev_gain = 0;

		for (int k = 0; k <= NT_SCROLL_STAGE_MAX; k++) {
			/* Mid-gear velocity, so the measurement is not a boundary case:
			 * for the last gear use its threshold, since it has no next one. */
			int32_t v = k == NT_SCROLL_STAGE_MAX
					    ? threshold[k]
					    : threshold[k] + (threshold[k + 1] -
							      threshold[k]) /
							     2;

			nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
			SC_CHECK(sc_settle_stage(&s, v, 0) == k);
			SC_CHECK(nt_scroll_gain(&s) == (1 << k));
			SC_CHECK(s.gain_q8 == (1 << k) * NT_SCROLL_GAIN_Q8_ONE);
			if (k > 0)
				SC_CHECK(nt_scroll_gain(&s) == 2 * prev_gain);
			prev_gain = nt_scroll_gain(&s);
		}
	}

	/* Stage 0's gain is 1, i.e. the identity: one detent is one item. That is
	 * the "slow turn moves one item at a time" promise, and it is the bottom of
	 * the ladder, not a special case in the code. */
	nt_scroll_init(&s, 1, NT_SCROLL_MODEL_STAGES);
	SC_CHECK(nt_scroll_gain(&s) == 1);
	SC_CHECK(nt_scroll_push(&s, 1, 0, 0, 1) == 1);

	/* The CONTINUOUS model shares the ladder exactly: the gain SHAPE changes,
	 * the gears do not. Measured at each threshold, where interpolation is at
	 * its top and therefore equals the discrete gain. */
	for (int k = 1; k <= NT_SCROLL_STAGE_MAX; k++) {
		nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_CONTINUOUS);
		SC_CHECK(sc_settle_stage(&s, threshold[k], 0) == k);
		SC_CHECK(nt_scroll_gain(&s) == (1 << k));
	}

	printf("  thresholds: %d %d %d %d %d  (each exactly 2x the previous)\n",
	       threshold[1], threshold[2], threshold[3], threshold[4],
	       threshold[5]);
	printf("  gains:      1 2 4 8 16 32  (1 << stage at every gear)\n");
	printf("scroll-gain-ladder ok (%lu assertions live)\n", g_checks);
	return 0;
}
