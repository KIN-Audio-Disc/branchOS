/*
 * scroll-index-dwell — index mode is a hysteresis + dwell STATE MACHINE, not a
 * threshold test, and a short list never collapses to a letter.
 *
 * The three properties §4 claims, each measured rather than restated:
 *
 *   ENTRY      needs stage >= INDEX_STAGE AND remaining_items >= INDEX_MIN_ITEMS.
 *              A menu one item short of the minimum must never enter, however
 *              hard it is spun — there is nothing to index.
 *   DWELL      leaving needs NT_SCROLL_INDEX_DWELL pushes whose RESULTING stage
 *              is below INDEX_STAGE - 1. The gate counts those pushes, so the
 *              transcript shows DWELL-1 held / the DWELL-th leaving, not "it
 *              left eventually".
 *   BAND       a speed inside the hysteresis band (stage == INDEX_STAGE - 1)
 *              resets the exit counter, so the view cannot flicker back to a
 *              list between two fast flicks.
 *
 * NOTE ON THE DWELL'S TWO READINGS. §4 says the mode holds "for at least
 * NT_SCROLL_INDEX_DWELL pushes once entered, regardless of speed" and also that
 * it exits after DWELL pushes at a low stage. Those are the same rule seen from
 * two ends, because the ladder moves one gear per push: the fastest possible
 * collapse from stage 3 to stage 0 costs three pushes, so accumulating DWELL low
 * pushes cannot take fewer than DWELL pushes. The gate therefore counts LOW
 * PUSHES (the exit rule's own unit) and prints the total pushes too, so the
 * reader can see both numbers agree. See the report for the wording clash.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

#define DIVISOR 8

/* Enter index mode the honest way: spin hard on a long list. */
static void enter(nt_scroll_t *s, int remaining)
{
	nt_scroll_init(s, DIVISOR, NT_SCROLL_MODEL_STAGES);
	SC_CHECK(sc_climb(s, NT_SCROLL_INDEX_STAGE, remaining) ==
		 NT_SCROLL_INDEX_STAGE);
}

int main(void)
{
	nt_scroll_t s;

	printf("scroll-index-dwell:\n");

	/* ── 1. A short list never enters, however hard it is spun ───────── */
	{
		static const int short_lists[] = { 0, 1, 5,
						   NT_SCROLL_INDEX_MIN_ITEMS - 1 };
		int entered_short = 0;

		for (size_t i = 0;
		     i < sizeof(short_lists) / sizeof(short_lists[0]); i++) {
			nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
			SC_CHECK(sc_settle_stage(&s, SC_V_HUGE,
						 short_lists[i]) ==
				 NT_SCROLL_STAGE_MAX);
			if (nt_scroll_fast(&s))
				entered_short++;
			SC_CHECK(nt_scroll_fast(&s) == 0);
		}
		/* A negative count is "unknown", not "empty": still no entry. */
		nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_settle_stage(&s, SC_V_HUGE, -1) ==
			 NT_SCROLL_STAGE_MAX);
		SC_CHECK(nt_scroll_fast(&s) == 0);
		printf("  a list of 0/1/5/%d items at the top gear: %d entry "
		       "into index mode\n",
		       NT_SCROLL_INDEX_MIN_ITEMS - 1, entered_short);
		SC_CHECK(entered_short == 0);
	}

	/* ── 2. Entry: the minimum length exactly, and the right gear ────── */
	{
		/* Exactly the minimum enters... */
		enter(&s, NT_SCROLL_INDEX_MIN_ITEMS);
		SC_CHECK(nt_scroll_fast(&s) == 1);
		SC_CHECK(nt_scroll_stage(&s) == NT_SCROLL_INDEX_STAGE);

		/* ... one item short does not (checked above), and gear
		 * INDEX_STAGE - 1 does not enter even with a long list. */
		nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_settle_stage(&s, 16, 1000) == NT_SCROLL_INDEX_STAGE - 1);
		SC_CHECK(nt_scroll_fast(&s) == 0);
		printf("  entry at stage %d with >= %d items: accepted; "
		       "stage %d with 1000 items: refused\n",
		       NT_SCROLL_INDEX_STAGE, NT_SCROLL_INDEX_MIN_ITEMS,
		       NT_SCROLL_INDEX_STAGE - 1);
	}

	/* ── 3. Dwell: DWELL-1 low pushes hold, the DWELL-th leaves ──────── */
	{
		int low = 0, pushes = 0, left_at = -1;

		enter(&s, 1000);
		SC_CHECK(nt_scroll_fast(&s) == 1);
		while (nt_scroll_fast(&s) && pushes < 4 * NT_SCROLL_INDEX_DWELL) {
			/* v_pm 1: a real push at almost no speed, so the ladder
			 * falls one gear per push and the decay timer never runs. */
			nt_scroll_push(&s, 0, 1, 1000, 1);
			pushes++;
			if (nt_scroll_stage(&s) < NT_SCROLL_INDEX_STAGE - 1)
				low++;
			if (low < NT_SCROLL_INDEX_DWELL) {
				/* Still inside the dwell: the view must not have
				 * flickered back to a list. */
				SC_CHECK(nt_scroll_fast(&s) == 1);
			} else {
				left_at = low;
			}
		}
		SC_CHECK(low == NT_SCROLL_INDEX_DWELL);
		SC_CHECK(left_at == NT_SCROLL_INDEX_DWELL);
		SC_CHECK(nt_scroll_fast(&s) == 0);
		/* The collapse to stage 0 costs its own pushes, so the mode was held
		 * for longer than the dwell — the "at least" half of the rule. */
		SC_CHECK(pushes == NT_SCROLL_INDEX_DWELL + 1);
		printf("  entered at stage %d, then pushed at v_pm 1: %d low-stage "
		       "push(es) held it, the %d-th left it (%d push(es) total)\n",
		       NT_SCROLL_INDEX_STAGE, low - 1, low, pushes);
	}

	/* ── 4. The band holds it indefinitely, and re-entry works ───────── */
	{
		enter(&s, 1000);
		nt_scroll_push(&s, 0, 1, 1000, 1); /* 3 -> 2, inside the band */
		SC_CHECK(nt_scroll_stage(&s) == NT_SCROLL_INDEX_STAGE - 1);
		SC_CHECK(nt_scroll_fast(&s) == 1);
		for (int i = 0; i < 100; i++) {
			/* v_pm 13: above the band's exit (12) and below the next
			 * gear's entry (32), so the gear cannot move either way. */
			nt_scroll_push(&s, 0, 13, 1000, 1);
			SC_CHECK(nt_scroll_stage(&s) ==
				 NT_SCROLL_INDEX_STAGE - 1);
			SC_CHECK(nt_scroll_fast(&s) == 1);
		}
		SC_CHECK(s.hold == 0); /* the counter keeps being reset */
		printf("  100 pushes at v_pm 13 in the band (stage %d): still in "
		       "index mode\n",
		       NT_SCROLL_INDEX_STAGE - 1);

		/* Back to a low stage: the count restarts from zero, not from where
		 * the earlier near-miss left it. */
		SC_CHECK(nt_scroll_push(&s, 0, 1, 1000, 1) == 0);
		SC_CHECK(nt_scroll_fast(&s) == 1);
		SC_CHECK(s.hold == 1);

		/* Out, then in again on the next fast push. */
		for (int i = 0; i < NT_SCROLL_INDEX_DWELL; i++)
			nt_scroll_push(&s, 0, 1, 1000, 1);
		SC_CHECK(nt_scroll_fast(&s) == 0);
		nt_scroll_push(&s, 0, SC_V_HUGE, 1000, 1);
		SC_CHECK(nt_scroll_fast(&s) == 0); /* stage 1 is not enough */
		SC_CHECK(sc_climb(&s, NT_SCROLL_INDEX_STAGE, 1000) == 2);
		SC_CHECK(nt_scroll_fast(&s) == 1);
		printf("  after leaving, one fast push re-enters index mode\n");
	}

	printf("scroll-index-dwell ok (%lu assertions live)\n", g_checks);
	return 0;
}
