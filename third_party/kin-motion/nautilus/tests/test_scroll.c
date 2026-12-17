/*
 * test_scroll — nt_scroll's module gate: storage, init, the slow-turn promise,
 * the decay timer and the accessor contract. The eight behaviour gates of
 * docs/NT_SCROLL.md §7 are their own binaries (scroll-gain-ladder,
 * scroll-hysteresis, scroll-carries, scroll-superlinear, scroll-index-dwell,
 * scroll-one-gear-per-push, scroll-click-cadence, scroll-determinism) plus
 * scroll-no-alloc and scroll-contradiction-bounds; this file is what
 * test_wheel is to the wheel — the shape of the context and the promises that
 * are not a whole gate on their own.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nautilus/nt_scroll.h"

#define CHECK(cond)                                                            \
	do {                                                                   \
		g_checks++;                                                    \
		assert(cond);                                                  \
	} while (0)

static unsigned long g_checks;

int main(void)
{
	nt_scroll_t s;

	printf("test_scroll:\n");

	/* ── 1. Storage: 13 int32_t words, no pointers, no float ─────────── */
	CHECK(sizeof(nt_scroll_t) == 52u);
	CHECK(NT_SCROLL_CTX_WORDS == 13u);
	CHECK(sizeof(nt_scroll_t) % sizeof(int32_t) == 0);
	/* A consumer overlays this type onto an int32_t arena, which is only
	 * legal if the type does not need stronger alignment than a word. */
	CHECK(_Alignof(nt_scroll_t) <= _Alignof(int32_t));
	printf("  sizeof(nt_scroll_t) = %u bytes, %u int32_t word(s), "
	       "align %u\n",
	       (unsigned)sizeof(nt_scroll_t), (unsigned)NT_SCROLL_CTX_WORDS,
	       (unsigned)_Alignof(nt_scroll_t));

	/* ── 2. init leaves a fully known state ─────────────────────────── */
	memset(&s, 0xA5, sizeof(s));
	nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
	CHECK(s.divisor == 8);
	CHECK(s.stage == 0);
	CHECK(s.gain_q8 == NT_SCROLL_GAIN_Q8_ONE);
	CHECK(s.carry_q8 == 0);
	CHECK(s.out == 0);
	CHECK(s.idle_ticks == 0);
	CHECK(s.enter_pm == NT_SCROLL_ENTER_BASE_PM);
	CHECK(s.hyst_num == NT_SCROLL_HYST_NUM);
	CHECK(s.hyst_den == NT_SCROLL_HYST_DEN);
	CHECK(s.fast == 0);
	CHECK(s.hold == 0);
	CHECK(s.model == NT_SCROLL_MODEL_STAGES);
	CHECK(s.reserved == 0);
	CHECK(nt_scroll_stage(&s) == 0);
	CHECK(nt_scroll_gain(&s) == 1);
	CHECK(nt_scroll_fast(&s) == 0);
	CHECK(nt_scroll_out(&s) == 0);

	/* The PROVISIONAL defaults, quoted here so that changing one is a visible
	 * diff in a gate rather than a silent feel change. They are NOT tuned: see
	 * docs/NT_SCROLL.md §8. */
	CHECK(NT_SCROLL_STAGE_MAX == 5);
	CHECK(NT_SCROLL_ENTER_BASE_PM == 8);
	CHECK(NT_SCROLL_HYST_NUM == 3);
	CHECK(NT_SCROLL_HYST_DEN == 4);
	CHECK(NT_SCROLL_INDEX_STAGE == 3);
	CHECK(NT_SCROLL_INDEX_MIN_ITEMS == 32);
	CHECK(NT_SCROLL_INDEX_DWELL == 12);
	CHECK(NT_SCROLL_DECAY_TICKS == 30);
	CHECK(NT_SCROLL_CLICK_BASE == 32);
	CHECK(NT_SCROLL_CLICK_MIN == 2);
	CHECK(NT_SCROLL_GAIN_Q8_ONE == 256);

	/* ── 3. The slow turn: one detent is one item, from the FIRST push ── */
	{
		int total = 0;

		nt_scroll_init(&s, 1, NT_SCROLL_MODEL_STAGES);
		for (int i = 0; i < 20; i++) {
			const int out = nt_scroll_push(&s, 1, 0, 0, 1);

			/* No acceleration, no smoothing, no minimum delta: the very
			 * first push already moves one item, and each later one moves
			 * exactly one. */
			CHECK(out == 1);
			total += out;
		}
		CHECK(total == 20);
		CHECK(nt_scroll_stage(&s) == 0); /* no velocity, no gear */
		CHECK(nt_scroll_gain(&s) == 1);

		/* Backwards is the mirrored one item. */
		CHECK(nt_scroll_push(&s, -1, 0, 0, 1) == -1);
		printf("  20 pushes of 1 step at v_pm 0 (divisor 1): %d item(s), "
		       "stage %d\n",
		       total, nt_scroll_stage(&s));
	}

	/* ── 4. Accessors agree with what push returned, always ─────────── */
	{
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		for (int i = 0; i < 40; i++) {
			const int out = nt_scroll_push(&s, i % 7 - 3, (i * 37) % 200,
						       i * 11, 1);

			CHECK(nt_scroll_out(&s) == out);
			CHECK(nt_scroll_stage(&s) >= 0 &&
			      nt_scroll_stage(&s) <= NT_SCROLL_STAGE_MAX);
			CHECK(nt_scroll_gain(&s) >= 1);
			CHECK(nt_scroll_gain(&s) <= (1 << NT_SCROLL_STAGE_MAX));
			CHECK(nt_scroll_click_ticks(&s) >= NT_SCROLL_CLICK_MIN);
			CHECK(nt_scroll_gap_pm(&s) >= 0);
			CHECK(nt_scroll_gap_pm(&s) <= 1000);
			CHECK(nt_scroll_fast(&s) == 0 || nt_scroll_fast(&s) == 1);
		}
		printf("  40 mixed pushes: out/stage/gain/click/gap stay in "
		       "range and out matches push()\n");
	}

	/* ── 5. Decay: DECAY_TICKS of no activity, then one gear per push ── */
	{
		static const int expect[] = { 2, 1, 0, 0, 0, 0, 0 };

		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		/* Drive the ladder to 3 the honest way. */
		for (int i = 0; i < 3; i++)
			nt_scroll_push(&s, 1, 1000000, 0, 1);
		CHECK(nt_scroll_stage(&s) == 3);

		/* DC-1 pushes of one tick: nothing happens yet. */
		for (int i = 0; i < NT_SCROLL_DECAY_TICKS - 1; i++)
			nt_scroll_push(&s, 0, 0, 0, 1);
		CHECK(nt_scroll_stage(&s) == 3);
		CHECK(s.idle_ticks == NT_SCROLL_DECAY_TICKS - 1);

		/* The DECAY_TICKS-th push drops one gear; each one after drops one
		 * more until 0, then stops. */
		for (size_t i = 0; i < sizeof(expect) / sizeof(expect[0]); i++) {
			nt_scroll_push(&s, 0, 0, 0, 1);
			CHECK(nt_scroll_stage(&s) == expect[i]);
		}
		printf("  after %d idle ticks: stage fell 3 -> 2 -> 1 -> 0, one "
		       "gear per push\n",
		       NT_SCROLL_DECAY_TICKS);

		/* Activity resets the timer: a push that moved something is not
		 * idleness, however slow — and at v_pm 32 it is inside gear 3's band,
		 * so the gear neither rises nor falls. */
		nt_scroll_init(&s, 8, NT_SCROLL_MODEL_STAGES);
		for (int i = 0; i < 3; i++)
			nt_scroll_push(&s, 1, 1000000, 0, 1);
		CHECK(nt_scroll_stage(&s) == 3);
		for (int i = 0; i < NT_SCROLL_DECAY_TICKS - 1; i++)
			nt_scroll_push(&s, 0, 0, 0, 1);
		CHECK(s.idle_ticks == NT_SCROLL_DECAY_TICKS - 1);
		nt_scroll_push(&s, 1, 32, 0, 1); /* one step, gear 3's band */
		CHECK(s.idle_ticks == 0);
		CHECK(nt_scroll_stage(&s) == 3);
		for (int i = 0; i < NT_SCROLL_DECAY_TICKS - 1; i++)
			nt_scroll_push(&s, 0, 0, 0, 1);
		CHECK(nt_scroll_stage(&s) == 3); /* the timer restarted */
		/* A push with velocity but no travel is activity too. */
		nt_scroll_push(&s, 0, 32, 0, 1);
		CHECK(s.idle_ticks == 0);
		CHECK(nt_scroll_stage(&s) == 3);
		printf("  a moving push resets the timer; a velocity-only push "
		       "does too\n");
	}

	/* ── 6. Two contexts in one process do not interfere ───────────── */
	{
		nt_scroll_t a, b;

		nt_scroll_init(&a, 8, NT_SCROLL_MODEL_STAGES);
		nt_scroll_init(&b, 3, NT_SCROLL_MODEL_CONTINUOUS);
		CHECK(nt_scroll_push(&a, 8, 0, 0, 1) == 1);
		CHECK(nt_scroll_push(&b, 6, 0, 0, 1) == 2);
		CHECK(a.divisor == 8 && b.divisor == 3);
		CHECK(nt_scroll_out(&a) == 1 && nt_scroll_out(&b) == 2);
		printf("  two independent contexts: no file-scope state\n");
	}

	printf("test_scroll ok (%lu assertions live)\n", g_checks);
	return 0;
}
