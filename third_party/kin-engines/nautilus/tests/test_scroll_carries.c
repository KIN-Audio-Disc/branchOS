/*
 * scroll-carries — the accumulator carries the remainder, so no motion is lost
 * and no fraction is dropped at a gear boundary.
 *
 * THE DEFECT THIS GATE IS BUILT AGAINST. The obvious implementation is
 *
 *     out = steps * gain / divisor;   -- and the remainder is thrown away
 *
 * At divisor 8 that maps one step per push to 1/8 = 0 EVERY TIME: a slow turn
 * of a full detent moves the list not at all, and the user's first impression
 * is that the wheel is dead. So this gate runs the same 960-push slow turn
 * through the module and through that naive rule and prints both totals: the
 * module must produce 120 items, the naive rule 0. The module's number is then
 * checked against an independent exact model, not against a literal, so a
 * change to the carry shows up as an arithmetic disagreement rather than as a
 * magic number that someone "fixed" by editing the expectation.
 *
 * The gear-boundary case is the second half: crossing a rung mid-turn must
 * neither jump nor drop the fraction that was already in flight.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

/*
 * The test-side model of the exact map, in item units scaled by 25600 (256 for
 * the Q8 gain * 100 for nothing — kept as one integer so a fractional item is
 * visible in the transcript). Independently derived from the documented
 * formula: emitted = trunc(acc / (divisor * 256)).
 */
static int32_t model_emit(int64_t acc_q8, int32_t divisor)
{
	return (int32_t)(acc_q8 / ((int64_t)divisor * NT_SCROLL_GAIN_Q8_ONE));
}

int main(void)
{
	nt_scroll_t s;
	int slow_total, naive_total;

	printf("scroll-carries:\n");

	/* ── 1. One full detent at stage 0 is exactly one item ────────────── */
	nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
	{
		const int out = nt_scroll_push(&s, 8, 0, 0, 1);

		SC_CHECK(out == 1);
		SC_CHECK(nt_scroll_out(&s) == 1);
		SC_CHECK(s.carry_q8 == 0); /* 8 steps is 8 items-worth: no remainder */
		printf("  8 steps at divisor 8, stage 0: %d item, carry %d\n", out,
		       (int)s.carry_q8);
	}

	/* ── 2. 1 step x divisor times is exactly one item: the slow turn ─── */
	{
		int ones = 0, total = 0, carry_ok = 1;

		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		for (int i = 0; i < 8; i++) {
			const int out = nt_scroll_push(&s, 1, 0, 0, 1);

			SC_CHECK(out == 0 || out == 1); /* never a jump */
			if (out)
				ones++;
			total += out;
		}
		SC_CHECK(total == 1);
		SC_CHECK(ones == 1); /* exactly one emission, not eight */
		SC_CHECK(s.carry_q8 == 0);
		printf("  1 step x 8 pushes at divisor 8: %d item (%d push(es) "
		       "emitted, carry %d)\n",
		       total, ones, (int)s.carry_q8);

		/* ── 3. No drift over 960 pushes ──────────────────────────────── */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		total = 0;
		naive_total = 0;
		for (int i = 0; i < 960; i++) {
			const int out = nt_scroll_push(&s, 1, 0, 0, 1);

			total += out;
			/* The defect, side by side: round this push on its own. */
			naive_total += (1 * 1) / 8;
			if (s.carry_q8 <= -(8 * NT_SCROLL_GAIN_Q8_ONE) ||
			    s.carry_q8 >= 8 * NT_SCROLL_GAIN_Q8_ONE)
				carry_ok = 0;
			SC_CHECK(total == model_emit((int64_t)(i + 1) * 1 *
							     NT_SCROLL_GAIN_Q8_ONE,
						     8));
		}
		SC_CHECK(total == 120); /* 960 steps at divisor 8 */
		SC_CHECK(naive_total == 0); /* the defect: a dead wheel */
		SC_CHECK(carry_ok);	 /* the carry never leaves its band */
		SC_CHECK(s.carry_q8 == 0);
		slow_total = total;
		printf("  960 pushes of 1 step at divisor 8: module %d item(s), "
		       "per-push rounding %d item(s)\n",
		       slow_total, naive_total);
		SC_CHECK(slow_total != naive_total);
	}

	/* ── 4. A gear boundary neither jumps nor drops the fraction ─────── */
	{
		nt_scroll_t t;

		nt_scroll_init(&t, 8, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_climb_quiet(&t, 2, 0) == 2); /* gain 4, no travel */
		/* 3 steps at gain 4 is 12 items-worth: 1 item, 4 in the carry. v_pm 16
		 * sits inside gear 2's band, so the gear does not move while the steps
		 * are applied — the gain is exactly 4 for the whole case. */
		SC_CHECK(nt_scroll_push(&t, 3, 16, 0, 1) == 1);
		SC_CHECK(t.carry_q8 == 4 * NT_SCROLL_GAIN_Q8_ONE);
		/* 1 more step at gain 4 is 4 more: 8 total, the item arrives. */
		SC_CHECK(nt_scroll_push(&t, 1, 16, 0, 1) == 1);
		SC_CHECK(t.carry_q8 == 0);
		printf("  3 + 1 steps at gain 4, divisor 8: 1 + 1 item(s), "
		       "carry 4 then 0\n");

		/* The same travel without the carry loses an item: 12 + 4 = 16
		 * items-worth is 2 items, and rounding each push separately gives
		 * 1 + 0. */
		SC_CHECK((12 / 8) + (4 / 8) == 1);
		SC_CHECK((12 + 4) / 8 == 2);
	}

	/* ── 5. A non-divisor combination stays exact over many pushes ───── */
	{
		nt_scroll_t t;
		int total = 0;
		int64_t acc = 0;

		nt_scroll_init(&t, 5, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(sc_climb_quiet(&t, 2, 0) == 2); /* gain 4, no travel */
		for (int i = 0; i < 300; i++) {
			const int out = nt_scroll_push(&t, 3, 16, 0, 1);

			acc += 3 * 4 * NT_SCROLL_GAIN_Q8_ONE;
			total += out;
			SC_CHECK(total == model_emit(acc, 5));
		}
		/* 900 steps at gain 4 = 3600 items-worth over divisor 5 = 720 items
		 * exactly, with no drift and no remainder left over. */
		SC_CHECK(total == 720);
		SC_CHECK(t.carry_q8 == 0);
		printf("  300 pushes of 3 steps at gain 4, divisor 5: %d item(s), "
		       "carry %d\n",
		       total, (int)t.carry_q8);
	}

	/* ── 6. Backwards is the mirror image (truncation toward zero) ───── */
	{
		nt_scroll_t t;
		int total = 0;

		nt_scroll_init(&t, 8, NT_SCROLL_MODEL_STAGES);
		SC_CHECK(nt_scroll_push(&t, -8, 0, 0, 1) == -1);
		SC_CHECK(t.carry_q8 == 0);
		for (int i = 0; i < 16; i++) {
			const int out = nt_scroll_push(&t, -1, 0, 0, 1);

			SC_CHECK(out == 0 || out == -1);
			total += out;
		}
		SC_CHECK(total == -2);
		SC_CHECK(t.carry_q8 == 0);
		/* A partial backward fraction is held, and released by more travel
		 * in the same direction — never silently promoted to a full item. */
		SC_CHECK(nt_scroll_push(&t, -3, 0, 0, 1) == 0);
		SC_CHECK(t.carry_q8 == -3 * NT_SCROLL_GAIN_Q8_ONE);
		SC_CHECK(nt_scroll_push(&t, -5, 0, 0, 1) == -1);
		SC_CHECK(t.carry_q8 == 0);
		printf("  backwards: -8 -> -1, -1 x 16 -> -2, -3 then -5 -> 0 then "
		       "-1 (carry held, not promoted)\n");
	}

	/* ── 7. CONTINUOUS: the Q8 gain keeps the carry exact too ────────── */
	{
		nt_scroll_t t;
		int total = 0;

		nt_scroll_init(&t, 8, NT_SCROLL_MODEL_CONTINUOUS);
		SC_CHECK(sc_climb_quiet(&t, 3, 0) == 3);
		/* Hover inside gear 3's band: gain is fractional there, so this is
		 * the case a whole-number carry would round away. */
		for (int i = 0; i < 96; i++) {
			total += nt_scroll_push(&t, 1, 28, 0, 1);
			SC_CHECK(t.carry_q8 < 8 * NT_SCROLL_GAIN_Q8_ONE);
			SC_CHECK(t.carry_q8 > -(8 * NT_SCROLL_GAIN_Q8_ONE));
		}
		/* 96 steps at a gain between 4 and 8 must move strictly more than 48
		 * items (gain 4) and strictly fewer than 96 (gain 8): the fraction is
		 * neither lost nor doubled. */
		SC_CHECK(total > 48);
		SC_CHECK(total < 96);
		printf("  96 pushes of 1 step at a fractional gain (v_pm 28, gear 3):"
		       " %d item(s) — between 48 (gain 4) and 96 (gain 8)\n",
		       total);
	}

	printf("scroll-carries ok (%lu assertions live)\n", g_checks);
	return 0;
}
