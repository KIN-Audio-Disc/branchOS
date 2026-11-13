/*
 * scroll-contradiction-bounds — nonsense in, no undefined behaviour out.
 *
 * Every input to nt_scroll_push is a number a caller can get wrong: a divisor
 * of 0, a negative item count, INT32_MIN velocity, a dt of four billion ticks,
 * a step count of INT32_MAX. The contract has to say what happens to each, and
 * this gate says it in the only way that counts — by executing it and printing
 * the choice.
 *
 * THE CHOICES, one per input (the module never fails, it refuses or goes inert,
 * because a scroll model that can return an error mid-gesture is a scroll model
 * whose caller has to invent a policy for the error):
 *
 *   divisor <= 0        CLAMPED to 1 at init (init cannot report failure) and
 *                       CLAMPED again on read, so a zeroed or scribbled context
 *                       divides by 1 instead of by zero. Identity mapping: the
 *                       caller gets a working module with the wrong feel, never
 *                       a crash.
 *   divisor > MAX       CLAMPED to NT_SCROLL_DIVISOR_MAX, which is what keeps
 *                       the scaled carry inside int32.
 *   remaining < 0       INERT for index mode (treated as 0): index mode simply
 *                       cannot be entered. The scroll itself still works —
 *                       "unknown length" is not "no list".
 *   vel_pm < 0          MAGNITUDE is used: a fast backward turn accelerates
 *                       exactly like a fast forward one. INT32_MIN does not
 *                       overflow because the magnitude is taken in int64.
 *   dt_ticks absurd     SATURATED at NT_SCROLL_DT_MAX, and the inactivity
 *                       counter itself saturates at NT_SCROLL_DECAY_TICKS, so
 *                       the worst case is one gear of decay per push.
 *   dt_ticks == 0       NO time passed: no decay credit. (Not "1 tick": the
 *                       caller that passes 0 is the caller that is not
 *                       tracking ticks, and inventing one would make the
 *                       decay depend on how often it was called.)
 *   |steps| > MAX       CLAMPED to +-NT_SCROLL_STEPS_MAX, which bounds the
 *                       emitted count so nothing wraps.
 *   model out of range  CLAMPED to NT_SCROLL_MODEL_STAGES at init.
 *   stage field garbage CLAMPED on read (0 .. STAGE_MAX), so `1 << stage` can
 *                       never be a wild shift.
 *   enter_pm garbage    CLAMPED so the ladder's shift cannot overflow.
 *   hyst_den <= 0       READ AS 1, so the CONTINUOUS interpolation cannot
 *                       divide by zero.
 *
 * The last group matters because the feel knobs are PUBLIC fields: "the caller
 * writes a field" is an input path, and a field write is how the hysteresis
 * positive control works, so it cannot be dismissed as programmer error.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

/* The widest item count any accepted input can produce: STEPS_MAX * top gain,
 * with the divisor clamped to its minimum of 1. */
#define OUT_BOUND (NT_SCROLL_STEPS_MAX * (1 << NT_SCROLL_STAGE_MAX))

int main(void)
{
	nt_scroll_t s;

	printf("scroll-contradiction-bounds:\n");

	/* ── divisor 0 and negative: clamped, never divided by ───────────── */
	{
		nt_scroll_init(&s, 0, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(s.divisor == 1);
		/* Identity mapping at stage 0: 1 step is 1 item, no division that
		 * could trap. */
		SC_CHECK(nt_scroll_push(&s, 1, 0, 0, 1) == 1);
		SC_CHECK(nt_scroll_push(&s, -1, 0, 0, 1) == -1);

		nt_scroll_init(&s, -100, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(s.divisor == 1);
		SC_CHECK(nt_scroll_push(&s, 5, 0, 0, 1) == 5);

		nt_scroll_init(&s, INT32_MAX, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(s.divisor == NT_SCROLL_DIVISOR_MAX);
		SC_CHECK(nt_scroll_push(&s, 1, SC_V_HUGE, 0, 1) >= 0);

		/* ... and a DIVISOR SCRIBBLED TO 0 after init is caught on read. */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		s.divisor = 0;
		SC_CHECK(nt_scroll_push(&s, 1, 0, 0, 1) == 1); /* read as 1 */

		printf("  divisor 0 / -100 / INT32_MAX -> %d / %d / %d "
		       "(clamped); divisor scribbled to 0 -> read as 1, "
		       "no division by zero\n",
		       1, 1, NT_SCROLL_DIVISOR_MAX);
	}

	/* ── remaining_items < 0: inert for index mode only ──────────────── */
	{
		for (int bad = -1; bad > -3; bad--) {
			nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
			SC_CHECK(sc_settle_stage(&s, SC_V_HUGE, bad) ==
				 NT_SCROLL_STAGE_MAX);
			SC_CHECK(nt_scroll_fast(&s) == 0);
		}
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_settle_stage(&s, SC_V_HUGE, INT32_MIN) ==
			 NT_SCROLL_STAGE_MAX);
		SC_CHECK(nt_scroll_fast(&s) == 0);
		/* The scroll is unaffected: items still come out. One push of 8 steps at
		 * v_pm 0 drops the gear to 4 (gain 16) and emits 8 * 16 / 8 items. */
		SC_CHECK(nt_scroll_push(&s, 8, 0, -1, 1) == 16);
		printf("  remaining_items -1 / -2 / INT32_MIN at the top gear: no "
		       "index entry, scrolling still emits items\n");
	}

	/* ── vel_pm negative and INT32_MIN: magnitude, no overflow ───────── */
	{
		int prev_sym = 1;

		/* A fast BACKWARD turn stages the ladder like a fast forward one. */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_settle_stage(&s, -SC_V_HUGE, 0) ==
			 NT_SCROLL_STAGE_MAX);
		/* INT32_MIN: the magnitude is 2^31, which does not fit int32. The
		 * module takes it in int64, so this must simply reach the top gear
		 * rather than wrap to a negative and fall to stage 0. */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		for (int i = 0; i < 2 * NT_SCROLL_STAGE_MAX; i++) {
			nt_scroll_push(&s, -1, INT32_MIN, 0, 1);
			if (nt_scroll_stage(&s) < 0 ||
			    nt_scroll_stage(&s) > NT_SCROLL_STAGE_MAX)
				prev_sym = 0;
		}
		SC_CHECK(prev_sym == 1);
		SC_CHECK(nt_scroll_stage(&s) == NT_SCROLL_STAGE_MAX);
		SC_CHECK(nt_scroll_gain(&s) == (1 << NT_SCROLL_STAGE_MAX));
		printf("  vel_pm -1000000 reaches stage %d (speed is a "
		       "magnitude); vel_pm INT32_MIN does not wrap (stage %d)\n",
		       NT_SCROLL_STAGE_MAX, nt_scroll_stage(&s));
	}

	/* ── dt_ticks: absurd saturates, 0 is no time ────────────────────── */
	{
		/* 0xFFFFFFFF ticks must decay exactly ONE gear, not four: the
		 * counter saturates at DECAY_TICKS and the drop is one per push. */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_climb(&s, NT_SCROLL_STAGE_MAX, 0) ==
			 NT_SCROLL_STAGE_MAX);
		SC_CHECK(nt_scroll_push(&s, 0, 0, 0, 0xFFFFFFFFu) == 0);
		SC_CHECK(nt_scroll_stage(&s) == NT_SCROLL_STAGE_MAX - 1);
		SC_CHECK(s.idle_ticks == NT_SCROLL_DECAY_TICKS);

		/* dt 0: no time passes, so nothing decays however often it is
		 * called. */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_climb(&s, 2, 0) == 2);
		for (int i = 0; i < 10 * NT_SCROLL_DECAY_TICKS; i++)
			nt_scroll_push(&s, 0, 0, 0, 0);
		SC_CHECK(nt_scroll_stage(&s) == 2);
		SC_CHECK(s.idle_ticks == 0);
		printf("  dt 0xFFFFFFFF: one gear of decay, idle saturates at %d; "
		       "dt 0 x %d pushes: no decay at all\n",
		       NT_SCROLL_DECAY_TICKS, 10 * NT_SCROLL_DECAY_TICKS);
	}

	/* ── |steps| absurd: clamped, bounded output, no wrap ────────────── */
	{
		int32_t outs[6];

		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		/* Quiet climb: no travel, so the carry is 0 and the two pushes below
		 * are a clean mirror of each other. */
		SC_CHECK(sc_climb_quiet(&s, NT_SCROLL_STAGE_MAX, 0) ==
			 NT_SCROLL_STAGE_MAX);
		outs[0] = nt_scroll_push(&s, INT32_MAX, SC_V_HUGE, 0, 1);
		/* Mirrored, from the same gear: the clamp is symmetric. */
		outs[1] = nt_scroll_push(&s, INT32_MIN, SC_V_HUGE, 0, 1);
		SC_CHECK(outs[0] <= OUT_BOUND);
		SC_CHECK(outs[1] >= -OUT_BOUND);
		SC_CHECK(outs[0] == -outs[1]); /* symmetric: no wrap on negation */
		SC_CHECK(s.carry_q8 > -(8 * NT_SCROLL_GAIN_Q8_ONE));
		SC_CHECK(s.carry_q8 < 8 * NT_SCROLL_GAIN_Q8_ONE);

		/* Repeated abuse must not accumulate a wrap either. */
		for (int i = 0; i < 1000; i++) {
			const int o = nt_scroll_push(&s, INT32_MAX, INT32_MIN, 0,
						     0xFFFFFFFFu);

			SC_CHECK(o <= OUT_BOUND && o >= -OUT_BOUND);
		}
		printf("  steps INT32_MAX at the top gear: %d item(s) "
		       "(bound %d), INT32_MIN: %d — symmetric, no wrap "
		       "after 1000 more abuses\n",
		       outs[0], OUT_BOUND, outs[1]);
	}

	/* ── model and the public feel knobs ─────────────────────────────── */
	{
		nt_scroll_init(&s, 8, 42);
		SC_CHECK(s.model == NT_SCROLL_MODEL_STAGES);
		nt_scroll_init(&s, 8, -7);
		SC_CHECK(s.model == NT_SCROLL_MODEL_STAGES);
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_CONTINUOUS);
		SC_CHECK(s.model == NT_SCROLL_MODEL_CONTINUOUS);

		/* A scribbled STAGE must not reach a shift. */
		s.stage = 9999;
		SC_CHECK(nt_scroll_stage(&s) == NT_SCROLL_STAGE_MAX);
		SC_CHECK(nt_scroll_gain(&s) <= (1 << NT_SCROLL_STAGE_MAX));
		SC_CHECK(nt_scroll_click_ticks(&s) == NT_SCROLL_CLICK_MIN);
		nt_scroll_push(&s, 1, 0, 0, 1); /* no wild shift, no trap */
		s.stage = -9999;
		SC_CHECK(nt_scroll_stage(&s) == 0);

		/* A scribbled ladder base must not overflow the shift. */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		s.enter_pm = INT32_MAX;
		nt_scroll_push(&s, 1, INT32_MAX, 0, 1);
		SC_CHECK(nt_scroll_stage(&s) >= 0 &&
			 nt_scroll_stage(&s) <= NT_SCROLL_STAGE_MAX);
		s.enter_pm = -5; /* treated as the smallest sensible base */
		nt_scroll_push(&s, 1, SC_V_HUGE, 0, 1);
		SC_CHECK(nt_scroll_stage(&s) >= 0);

		/* A zero hysteresis denominator must not divide by zero in the
		 * CONTINUOUS interpolation. */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_CONTINUOUS);
		s.hyst_den = 0;
		s.hyst_num = 3;
		nt_scroll_push(&s, 1, SC_V_HUGE, 0, 1);
		SC_CHECK(nt_scroll_stage(&s) >= 0);

		printf("  model 42 / -7 -> STAGES (clamped); stage/int32 and "
		       "enter_pm/hyst_den garbage: clamped on read, no wild "
		       "shift, no divide by zero\n");
	}

	/* ── A ZEROED context is inert-safe rather than a trap ───────────── */
	{
		memset(&s, 0, sizeof(s));
		/* No init at all: divisor 0, stage 0, gain 0. It must still not
		 * divide by zero or shift by a wild amount. */
		SC_CHECK(nt_scroll_push(&s, 4, 0, 0, 1) == 4);
		SC_CHECK(nt_scroll_out(&s) == 4);
		SC_CHECK(nt_scroll_gain(&s) == 1); /* reports the base gain */
		SC_CHECK(nt_scroll_fast(&s) == 0);
		SC_CHECK(nt_scroll_click_ticks(&s) >= NT_SCROLL_CLICK_MIN);
		SC_CHECK(nt_scroll_gap_pm(&s) > 0);
		printf("  a fully zeroed context (no init): push returns %d, "
		       "gain %d, no trap\n",
		       4, nt_scroll_gain(&s));
	}

	printf("scroll-contradiction-bounds ok (%lu assertions live)\n",
	       g_checks);
	return 0;
}
