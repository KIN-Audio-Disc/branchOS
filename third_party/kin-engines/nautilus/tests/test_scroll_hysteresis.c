/*
 * scroll-hysteresis — the exit threshold is THREE QUARTERS of the entry
 * threshold, and the band is load-bearing rather than decorative.
 *
 * THE GATE PRINTS BOTH NUMBERS. A test that only asserted "zero churn with
 * hysteresis" would pass on a module that had no ladder at all, and a test that
 * only asserted "churn without it" would pass on a module that churned with it.
 * So the same 200-push input — v_pm alternating 7, 9 across the stage-1 entry
 * threshold of 8 — is run twice: once with the shipped 3/4 band (must produce
 * ZERO stage changes) and once with the band disabled by writing hyst_num =
 * hyst_den = 4 (the same input must churn). The second run is the positive
 * control: it proves the first number came from the band and not from an inert
 * ladder.
 *
 * WHY DISABLING IS A FIELD WRITE. hyst_num/hyst_den are public fields precisely
 * so this control exists at run time, in the same binary, on the same code
 * path — no #ifdef, no second copy of the rule to drift.
 *
 * PART B probes the 3/4 arithmetic itself at every gear: at exactly three
 * quarters of a gear's entry threshold the gear must HOLD, and one v_pm below
 * it the gear must FALL. A band at the entry threshold (the bug this gate
 * exists for) fails at the "holds" line for every gear.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

#define DIVISOR 8

/*
 * One churn run: settle on gear 1 at v_pm 9, then push 200 times alternating
 * 7 and 9 with the given hysteresis ratio. Returns the number of pushes whose
 * resulting stage differed from the previous one, and reports the gain changes
 * too (a gain change is what the user actually sees and hears).
 */
static int churn_run(int32_t num, int32_t den, int *gain_changes, int *final)
{
	nt_scroll_t s;
	int changes = 0, gchanges = 0, prev, prev_gain;

	nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
	s.hyst_num = num;
	s.hyst_den = den;

	SC_CHECK(sc_settle_stage(&s, 9, 0) == 1); /* established in gear 1 */

	prev = nt_scroll_stage(&s);
	prev_gain = nt_scroll_gain(&s);
	for (int i = 0; i < 200; i++) {
		const int32_t v = (i & 1) ? 9 : 7; /* the finger hovering on 8 */

		nt_scroll_push(&s, 1, v, 0, 1);
		if (nt_scroll_stage(&s) != prev) {
			changes++;
			prev = nt_scroll_stage(&s);
		}
		if (nt_scroll_gain(&s) != prev_gain) {
			gchanges++;
			prev_gain = nt_scroll_gain(&s);
		}
	}
	*gain_changes = gchanges;
	*final = nt_scroll_stage(&s);
	return changes;
}

/* At gear `k`: push at `v` and report the gear that produced. */
static int gear_after(int k, int32_t v)
{
	nt_scroll_t s;

	nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
	SC_CHECK(sc_climb(&s, k, 0) == k);
	SC_CHECK(nt_scroll_stage(&s) == k);
	nt_scroll_push(&s, 0, v, 0, 1); /* velocity, no travel */
	return nt_scroll_stage(&s);
}

int main(void)
{
	int on_changes, on_gains, on_final;
	int off_changes, off_gains, off_final;

	printf("scroll-hysteresis:\n");

	/* ── Part A: the two numbers, same input ─────────────────────────── */
	on_changes = churn_run(NT_SCROLL_HYST_NUM, NT_SCROLL_HYST_DEN, &on_gains,
			       &on_final);
	off_changes = churn_run(4, 4, &off_gains, &off_final);

	printf("  v_pm alternating 7/9 across the stage-1 threshold (8), "
	       "200 pushes:\n");
	printf("    hysteresis 3/4 (shipped): %3d stage change(s), "
	       "%3d gain change(s), final stage %d\n",
	       on_changes, on_gains, on_final);
	printf("    hysteresis 4/4 (disabled): %3d stage change(s), "
	       "%3d gain change(s), final stage %d\n",
	       off_changes, off_gains, off_final);

	SC_CHECK(on_changes == 0);  /* the band swallows the hover entirely */
	SC_CHECK(on_gains == 0);    /* ... so the content speed never moves */
	SC_CHECK(off_changes > 0);  /* positive control: the rule is live */
	SC_CHECK(off_changes >= 100);
	SC_CHECK(off_gains > 0);

	/* ── Part B: three quarters, gear by gear ────────────────────────── */
	{
		int held = 0, fell = 0;

		printf("  the exit boundary, measured per gear "
		       "(threshold, holds at, falls at):\n");
		for (int k = 1; k <= NT_SCROLL_STAGE_MAX; k++) {
			const int32_t enter = 8 << (k - 1);
			const int32_t three_q = enter / 4 * 3; /* 6, 12, 24, 48, 96 */

			SC_CHECK(gear_after(k, three_q) == k);
			SC_CHECK(gear_after(k, three_q - 1) == k - 1);
			if (k > 1)
				SC_CHECK(three_q == (8 << (k - 2)) / 4 * 3 * 2);
			held++;
			fell++;
			printf("    stage %d: enter >= %3d, holds at %3d, "
			       "falls at %3d\n",
			       k, (int)enter, (int)three_q, (int)(three_q - 1));
		}
		SC_CHECK(held == NT_SCROLL_STAGE_MAX);
		SC_CHECK(fell == NT_SCROLL_STAGE_MAX);
	}

	/* ── Part C: inside the band the gear cannot move in EITHER direction,
	 * and outside it the ladder is not sticky at all ─────────────────── */
	{
		nt_scroll_t s;

		nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_climb(&s, 2, 0) == 2);
		/* 15 sits inside gear 2's band [12, 16): above the 3/4 exit (12) so the
		 * gear cannot fall, below the next entry (16) so it cannot rise. */
		for (int i = 0; i < 50; i++)
			nt_scroll_push(&s, 0, 15, 0, 1);
		SC_CHECK(nt_scroll_stage(&s) == 2); /* neither direction moved */
		/* Crossing the entry threshold is still immediate: the band only
		 * delays LEAVING a gear, never entering the next one. */
		nt_scroll_push(&s, 0, 32, 0, 1); /* gear 3 opens at 32 */
		SC_CHECK(nt_scroll_stage(&s) == 3);
	}

	printf("scroll-hysteresis ok (%lu assertions live)\n", g_checks);
	return 0;
}
