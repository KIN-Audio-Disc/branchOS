/*
 * scroll-click-cadence — the click period shortens with the gear, and the
 * clamp at the top is REACHED rather than merely declared.
 *
 * A click whose cadence does not follow the gain makes the device sound broken:
 * the list flies past at 32x while the detent click ticks at walking pace. The
 * module does not play anything (decision 17 — audio is a platform concern), it
 * reports the cadence the platform should use, and gap_pm so the platform can
 * sharpen or brighten the sample as the cadence shortens without re-deriving
 * the ladder.
 *
 * THE CLAMP MUST BIND. `max(CLICK_MIN, CLICK_BASE >> stage)` has a branch that
 * never executes if the constants are chosen so that BASE >> STAGE_MAX is still
 * above MIN — and a branch that never executes is not gated, however nicely it
 * is asserted. At the shipped 32 >> 5 = 1 with MIN 2 the clamp BINDS at the top
 * gear, so the transcript shows the same value twice and the two stages are
 * still monotone (non-increasing, not strictly decreasing).
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

#define DIVISOR 8

int main(void)
{
	int click[NT_SCROLL_STAGE_MAX + 1];
	int32_t gap[NT_SCROLL_STAGE_MAX + 1];
	int clamps = 0;

	printf("scroll-click-cadence:\n");

	for (int k = 0; k <= NT_SCROLL_STAGE_MAX; k++) {
		nt_scroll_t s;

		nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_climb(&s, k, 0) == k);
		SC_CHECK(nt_scroll_stage(&s) == k);

		click[k] = nt_scroll_click_ticks(&s);
		gap[k] = nt_scroll_gap_pm(&s);

		/* Never below the floor, whatever the gear. */
		SC_CHECK(click[k] >= NT_SCROLL_CLICK_MIN);
		/* The unclamped shift, to show where the floor takes over. */
		{
			const int raw = NT_SCROLL_CLICK_BASE >> k;

			SC_CHECK(click[k] == (raw < NT_SCROLL_CLICK_MIN
						      ? NT_SCROLL_CLICK_MIN
						      : raw));
			if (raw < NT_SCROLL_CLICK_MIN)
				clamps++;
		}
		/* gap_pm is consistent with click_ticks by construction, and is the
		 * number a platform scales: 1000 at the base cadence, smaller as the
		 * click shortens. */
		SC_CHECK(gap[k] ==
			 (int32_t)((int64_t)click[k] * 1000 / NT_SCROLL_CLICK_BASE));
		SC_CHECK(gap[k] > 0 && gap[k] <= 1000);

		if (k > 0) {
			/* Monotone NON-increasing: it may flatten at the floor. */
			SC_CHECK(click[k] <= click[k - 1]);
			SC_CHECK(gap[k] <= gap[k - 1]);
		}
		printf("  stage %d: click_ticks %2d (raw %2d), gap_pm %4d\n", k,
		       click[k], NT_SCROLL_CLICK_BASE >> k, (int)gap[k]);
	}

	/* The bottom of the ladder is the base cadence exactly. */
	SC_CHECK(click[0] == NT_SCROLL_CLICK_BASE);
	SC_CHECK(gap[0] == 1000);
	/* The floor binds somewhere on the ladder, and only at the top. */
	SC_CHECK(clamps == 1);
	SC_CHECK(click[NT_SCROLL_STAGE_MAX] == NT_SCROLL_CLICK_MIN);
	/* Below the floor the cadence halves with the gear; AT the floor it repeats,
	 * which is the clamp doing its job. Either way it is the same doubling
	 * ladder read downwards, not a second curve to tune. */
	for (int k = 1; k <= NT_SCROLL_STAGE_MAX; k++) {
		const int raw = NT_SCROLL_CLICK_BASE >> k;

		if (raw >= NT_SCROLL_CLICK_MIN)
			SC_CHECK(click[k] * 2 == click[k - 1]);
		else
			SC_CHECK(click[k] == NT_SCROLL_CLICK_MIN);
	}

	printf("  the floor (CLICK_MIN %d) binds at stage %d: it would be %d, "
	       "clamped to %d\n",
	       NT_SCROLL_CLICK_MIN, NT_SCROLL_STAGE_MAX,
	       NT_SCROLL_CLICK_BASE >> NT_SCROLL_STAGE_MAX,
	       click[NT_SCROLL_STAGE_MAX]);
	printf("scroll-click-cadence ok (%lu assertions live)\n", g_checks);
	return 0;
}
