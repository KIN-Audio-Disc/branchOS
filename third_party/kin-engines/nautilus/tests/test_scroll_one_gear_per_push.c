/*
 * scroll-one-gear-per-push — a velocity spike cannot skip a gear.
 *
 * WHY THIS IS THE RULE THAT MATTERS MOST. Each gear is roughly a doubling of
 * content speed. Going 0 -> 5 in one push is a 32x lurch in one tick: the frame
 * after a spike shows the list 32 items away from the frame before it, which
 * reads as a dropped frame or a wrong tap, not as speed. Going through the
 * gears costs four extra pushes (67 ms at 60 Hz) and is invisible. Skipping
 * would also make the reached stage depend on the sample rate — a 30 Hz host
 * samples bigger spikes and would jump further — so the same finger would get
 * a different feel on a different panel.
 *
 * The gate drives the ladder with the largest velocity the type can hold and
 * asserts the stage AFTER EVERY PUSH: 1, 2, 3, 4, 5, 5, ... It also checks the
 * rule is symmetric (down one gear per push) and that it is a property of the
 * ladder rather than of one gain shape, by repeating the climb in both models.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

#define DIVISOR 8

/* Climb from stage 0 at one velocity, recording the stage after each push.
 * Returns the number of pushes needed to reach the top gear. */
static int climb_sequence(int32_t vel_pm, int model, int *seq, int n,
			  int *monotone)
{
	nt_scroll_t s;
	int pushes_to_top = -1;

	nt_scroll_init(&s, DIVISOR, model);
	*monotone = 1;
	for (int i = 0; i < n; i++) {
		const int prev = nt_scroll_stage(&s);

		nt_scroll_push(&s, 1, vel_pm, 0, 1);
		seq[i] = nt_scroll_stage(&s);
		/* One gear per push, in both senses: at most one up... */
		if (seq[i] > prev + 1 || seq[i] < prev - 1)
			*monotone = 0;
		if (pushes_to_top < 0 && seq[i] == NT_SCROLL_STAGE_MAX)
			pushes_to_top = i + 1;
	}
	return pushes_to_top;
}

int main(void)
{
	nt_scroll_t s;
	int seq[8];

	printf("scroll-one-gear-per-push:\n");

	/* ── 1. INT32_MAX v_pm: still one gear per push ──────────────────── */
	{
		int monotone = 0;
		const int pushes = climb_sequence(INT32_MAX, NT_SCROLL_MODEL_STAGES,
						  seq, 8, &monotone);

		SC_CHECK(monotone == 1);
		SC_CHECK(pushes == NT_SCROLL_STAGE_MAX); /* five pushes, not one */
		for (int i = 0; i < NT_SCROLL_STAGE_MAX; i++)
			SC_CHECK(seq[i] == i + 1);
		for (int i = NT_SCROLL_STAGE_MAX; i < 8; i++)
			SC_CHECK(seq[i] == NT_SCROLL_STAGE_MAX);
		printf("  v_pm INT32_MAX, per push: %d %d %d %d %d %d %d %d "
		       "(reached the top in %d pushes)\n",
		       seq[0], seq[1], seq[2], seq[3], seq[4], seq[5], seq[6],
		       seq[7], pushes);
	}

	/* ── 2. The same for a merely enormous velocity, and both models ─── */
	{
		static const int models[] = { NT_SCROLL_MODEL_STAGES,
					      NT_SCROLL_MODEL_CONTINUOUS };
		const char *names[] = { "STAGES", "CONTINUOUS" };

		for (size_t m = 0; m < 2; m++) {
			int monotone = 0;
			const int pushes = climb_sequence(
				SC_V_HUGE, models[m], seq, 8, &monotone);

			SC_CHECK(monotone == 1);
			SC_CHECK(pushes == NT_SCROLL_STAGE_MAX);
			SC_CHECK(seq[0] == 1); /* never a jump on the first push */
			printf("  %-10s model, v_pm %d: reached the top in %d "
			       "pushes\n",
			       names[m], SC_V_HUGE, pushes);
		}
	}

	/* ── 3. Downwards is one gear per push too ──────────────────────── */
	{
		int down[8];

		nt_scroll_init(&s, DIVISOR, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_climb(&s, NT_SCROLL_STAGE_MAX, 0) ==
			 NT_SCROLL_STAGE_MAX);
		for (int i = 0; i < 8; i++) {
			/* No velocity, one step: activity, so the hysteresis drop
			 * runs (not the decay timer). */
			nt_scroll_push(&s, 1, 0, 0, 1);
			down[i] = nt_scroll_stage(&s);
		}
		for (int i = 0; i < NT_SCROLL_STAGE_MAX; i++)
			SC_CHECK(down[i] == NT_SCROLL_STAGE_MAX - 1 - i);
		SC_CHECK(down[NT_SCROLL_STAGE_MAX] == 0);
		printf("  falling with v_pm 0, per push: %d %d %d %d %d %d "
		       "(one gear per push, stops at 0)\n",
		       down[0], down[1], down[2], down[3], down[4], down[5]);
	}

	/* ── 4. A spike mid-turn cannot be worth two gears' output either ── */
	{
		/* The output of the first push after a spike is the gain of the FIRST
		 * gear, not of the gear the velocity earns: the ladder has moved one
		 * step and the carry is multiplied by that step's gain only. */
		nt_scroll_init(&s, 1, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(nt_scroll_push(&s, 1, SC_V_HUGE, 0, 1) == 2); /* gain 2 */
		SC_CHECK(nt_scroll_push(&s, 1, SC_V_HUGE, 0, 1) == 4); /* gain 4 */
		SC_CHECK(nt_scroll_push(&s, 1, SC_V_HUGE, 0, 1) == 8); /* gain 8 */
		SC_CHECK(nt_scroll_push(&s, 1, SC_V_HUGE, 0, 1) == 16);
		SC_CHECK(nt_scroll_push(&s, 1, SC_V_HUGE, 0, 1) == 32);
		printf("  one step per push through the same spike: 2 4 8 16 32 "
		       "item(s) — the gain used is the gear this push reached\n");
	}

	printf("scroll-one-gear-per-push ok (%lu assertions live)\n", g_checks);
	return 0;
}
