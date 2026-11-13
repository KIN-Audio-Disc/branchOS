/*
 * test_gesture — tap / long-press / drag / flick: boundaries, cancels,
 * saturation, cross-rate equivalence, two-context independence, determinism
 * and one canonical golden event log.
 *
 * The input contract is the transport stream ({dsteps, down, valid} per
 * tick), so every helper here feeds samples, never points. dt defaults to 1
 * (60 Hz); the cross-rate and coalesced cases pass 2 and 30 deliberately.
 *
 * Every property is an assertion, and CHECK() counts them, so the transcript
 * reports how many were live — a test that silently stopped early would
 * otherwise look exactly like a pass. Assertions stay live in Release because
 * tests/CMakeLists.txt compiles with -UNDEBUG.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nautilus/nt_gesture.h"

static unsigned long g_checks;

#define CHECK(cond)                                                            \
	do {                                                                   \
		g_checks++;                                                    \
		assert(cond);                                                  \
	} while (0)

/* ── Sample helpers ───────────────────────────────────────────────────── */

static nt_gesture_event_t sample(nt_gesture_t *g, int16_t d, int down,
				 int valid, uint16_t dt)
{
	nt_gesture_sample_t s;

	s.dsteps = d;
	s.down = (uint8_t)(down ? 1 : 0);
	s.valid = (uint8_t)(valid ? 1 : 0);
	return nt_gesture_tick(g, &s, dt);
}

static nt_gesture_event_t down(nt_gesture_t *g, int16_t d)
{
	return sample(g, d, 1, 1, 1);
}

static nt_gesture_event_t down_dt(nt_gesture_t *g, int16_t d, uint16_t dt)
{
	return sample(g, d, 1, 1, dt);
}

static nt_gesture_event_t up(nt_gesture_t *g)
{
	return sample(g, 0, 0, 1, 1);
}

static nt_gesture_event_t gap(nt_gesture_t *g)
{
	return sample(g, 0, 0, 0, 1);
}

/* n motionless down ticks; returns the last event so the caller can assert
 * that nothing fired. */
static nt_gesture_event_t idle_down(nt_gesture_t *g, int n)
{
	nt_gesture_event_t ev;

	ev = down(g, 0);
	for (int i = 1; i < n; i++)
		ev = down(g, 0);
	return ev;
}

/* A zeroed event is a valid "nothing happened": assert the whole record, so a
 * stray dsteps/held_ticks on a NONE tick cannot hide. */
static void check_none(nt_gesture_event_t ev)
{
	CHECK(ev.type == NT_GESTURE_NONE);
	CHECK(ev.reserved == 0);
	CHECK(ev.dsteps == 0);
	CHECK(ev.total_steps == 0);
	CHECK(ev.window_ticks == 0);
	CHECK(ev.held_ticks == 0);
}

/* Event record invariants: the type, the net displacement and the hold length
 * are exact, and the reserved byte is never written. */
static void check_event(nt_gesture_event_t ev, int type, int16_t total,
			uint16_t held)
{
	CHECK((int)ev.type == type);
	CHECK(ev.reserved == 0);
	CHECK(ev.total_steps == total);
	CHECK(ev.held_ticks == held);
}

/* ── 1. Init, defaults, RAM/ABI ───────────────────────────────────────── */

static void test_init_and_ram(void)
{
	nt_gesture_t g;

	memset(&g, 0xA5, sizeof(g)); /* init must not leave junk behind */
	nt_gesture_init(&g);

	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);
	CHECK(g.hold_ticks == 30u);
	CHECK(g.slop_steps == 2u);
	/* FLICK ships DISABLED: the threshold is an owner-gated UX number, not a
	 * derivation. If this ever flips to non-zero, so must the README. */
	CHECK(NT_GESTURE_DEFAULT_FLICK_MIN_STEPS == 0);
	CHECK(g.flick_min_steps == 0u);
	CHECK(g.held_ticks == 0u);
	CHECK(g.total_steps == 0);
	CHECK(g.hist_count == 0u);
	CHECK(g.hist_pos == 0u);
	CHECK(g.reserved == 0u);

	/* The header's static asserts cover the budgets; record the measured
	 * values so a padding change is visible in the transcript. */
	printf("  sizeof(nt_gesture_t) = %u bytes (budget 32)\n",
	       (unsigned)sizeof(nt_gesture_t));
	printf("  sizeof(nt_gesture_event_t) = %u bytes (budget 12)\n",
	       (unsigned)sizeof(nt_gesture_event_t));
	printf("  sizeof(nt_gesture_sample_t) = %u bytes (budget 4)\n",
	       (unsigned)sizeof(nt_gesture_sample_t));
	CHECK(sizeof(nt_gesture_t) == 26u);
	CHECK(sizeof(nt_gesture_event_t) == 10u);
	CHECK(sizeof(nt_gesture_sample_t) == 4u);

	/* Ticks, not milliseconds: 30 ticks is 500 ms at 60 Hz. */
	CHECK(NT_GESTURE_FLICK_WINDOW == 6);
	CHECK(NT_GESTURE_MAX_DSTEPS == NT_WHEEL_RANGE / 2);

	/* An idle context emits nothing, forever. */
	for (int i = 0; i < 100; i++)
		check_none(up(&g));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);
}

/* ── 2. TAP, and the rising-edge anchor ───────────────────────────────── */

static void test_tap(void)
{
	nt_gesture_t g;
	nt_gesture_event_t ev;

	/* Case 1: a one-tick press is a TAP. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_PRESS);
	ev = up(&g);
	check_event(ev, NT_GESTURE_TAP, 0, 1);
	CHECK(ev.dsteps == 0);
	CHECK(ev.window_ticks == 0);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);

	/* Case 2: held = 29 ticks is still a TAP (one tick short of the hold). */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	for (int i = 0; i < 28; i++)
		check_none(down(&g, 0));
	ev = up(&g);
	check_event(ev, NT_GESTURE_TAP, 0, 29);

	/* Case 12: the rising edge anchors — its dsteps is ignored. */
	nt_gesture_init(&g);
	check_none(down(&g, 6));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_PRESS);
	CHECK(g.total_steps == 0);
	ev = up(&g);
	check_event(ev, NT_GESTURE_TAP, 0, 1);

	/* Case 20: drift within slop is still a TAP, and the drift is reported.
	 * FLICK is only reachable from a DRAG, so this can never be one. */
	nt_gesture_init(&g);
	g.flick_min_steps = 8;
	check_none(down(&g, 0));
	check_none(down(&g, 2));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_PRESS);
	ev = up(&g);
	check_event(ev, NT_GESTURE_TAP, 2, 2);
	CHECK(ev.dsteps == 0);
}

/* ── 3. LONG_PRESS: boundary, coalesced ticks, latch, slop interaction ── */

static void test_long_press(void)
{
	nt_gesture_t g;
	nt_gesture_event_t ev;

	/* Case 3: held == 30 fires LONG_PRESS; held == 29 does not. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	for (int i = 1; i <= 28; i++)
		check_none(down(&g, 0)); /* held = 29 */
	CHECK(g.held_ticks == 29u);
	ev = down(&g, 0); /* held = 30, the boundary */
	check_event(ev, NT_GESTURE_LONG_PRESS, 0, 30);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_LONG_PRESS);
	/* Release after a long press is silent. */
	check_none(up(&g));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);

	/* Case 4: it fires once, not every tick past the threshold. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	for (int i = 1; i <= 29; i++) {
		ev = down(&g, 0);
		if (i == 29)
			check_event(ev, NT_GESTURE_LONG_PRESS, 0, 30);
		else
			check_none(ev);
	}
	check_none(down(&g, 0)); /* held = 31, no repeat */
	CHECK(g.held_ticks == 31u);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_LONG_PRESS);
	check_none(up(&g));

	/* Case 5: a coalesced 30-tick sample holds long enough on its own. */
	nt_gesture_init(&g);
	ev = down_dt(&g, 0, 30);
	check_event(ev, NT_GESTURE_LONG_PRESS, 0, 30);
	/* ... and 29 is one short, even as one sample. */
	nt_gesture_init(&g);
	check_none(down_dt(&g, 0, 29));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_PRESS);
	ev = up(&g);
	check_event(ev, NT_GESTURE_TAP, 0, 29);

	/* Case 6: cross-rate equivalence. 30 calls at dt=1 and 15 calls at dt=2
	 * reach LONG_PRESS at the same held_ticks, because time is ticks. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	for (int i = 2; i <= 29; i++)
		check_none(down(&g, 0));
	ev = down(&g, 0);
	check_event(ev, NT_GESTURE_LONG_PRESS, 0, 30);

	nt_gesture_init(&g);
	check_none(down_dt(&g, 0, 2));
	for (int call = 2; call <= 14; call++) {
		ev = down_dt(&g, 0, 2);
		if (call == 15 - 1) /* last non-firing call: held = 28 */
			check_none(ev);
	}
	ev = down_dt(&g, 0, 2); /* call 15, held = 30 */
	check_event(ev, NT_GESTURE_LONG_PRESS, 0, 30);

	/* Case 28: dt == 0 is treated as 1, so 30 such calls still hold 30. */
	nt_gesture_init(&g);
	check_none(down_dt(&g, 0, 0));
	for (int i = 1; i <= 28; i++)
		check_none(down_dt(&g, 0, 0));
	CHECK(g.held_ticks == 29u);
	ev = down_dt(&g, 0, 0);
	check_event(ev, NT_GESTURE_LONG_PRESS, 0, 30);

	/* Case 8: movement *within* slop does not cancel the hold. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	for (int i = 1; i <= 28; i++)
		check_none(down(&g, 0)); /* held = 29 */
	ev = down(&g, 2); /* held = 30, |total| == slop, not past it */
	check_event(ev, NT_GESTURE_LONG_PRESS, 2, 30);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_LONG_PRESS);

	/* Latch: after firing, movement produces no DRAG and no FLICK. */
	check_none(down(&g, 40));
	check_none(down(&g, 40));
	check_none(down(&g, -40));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_LONG_PRESS);
	check_none(up(&g));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);
}

/* ── 4. Slop, DRAG and DRAG_END ───────────────────────────────────────── */

static void test_slop_and_drag(void)
{
	nt_gesture_t g;
	nt_gesture_event_t ev;

	/* Slop boundary, positive mirror: 1 and 2 steps stay a press. */
	for (int16_t d = 1; d <= 2; d++) {
		nt_gesture_init(&g);
		check_none(down(&g, 0));
		check_none(down(&g, d));
		CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_PRESS);
		ev = up(&g);
		check_event(ev, NT_GESTURE_TAP, d, 2);
	}
	/* 3 steps crosses it. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	ev = down(&g, 3);
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.dsteps == 3);
	CHECK(ev.total_steps == 3);
	CHECK(ev.held_ticks == 2);
	CHECK(ev.window_ticks == 0);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_DRAG);

	/* Negative mirror: -2 stays a press, -3 is a drag. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	check_none(down(&g, -2));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_PRESS);
	ev = up(&g);
	check_event(ev, NT_GESTURE_TAP, -2, 2);

	nt_gesture_init(&g);
	check_none(down(&g, 0));
	ev = down(&g, -3);
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.dsteps == -3);
	CHECK(ev.total_steps == -3);
	ev = up(&g);
	check_event(ev, NT_GESTURE_DRAG_END, -3, 2);

	/* Case 10: accumulation crosses slop, not one big sample. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	check_none(down(&g, 2)); /* total = 2, still PRESS */
	ev = down(&g, 1);	 /* total = 3 -> DRAG on this sample */
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.dsteps == 1);
	CHECK(ev.total_steps == 3);
	CHECK(ev.held_ticks == 3);

	/* Case 11: DRAG pins. Coming back inside slop does not un-drag, and the
	 * motion in the other direction is still a DRAG edge. */
	ev = down(&g, -1); /* total = 2, back inside slop */
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.dsteps == -1); /* the edge reports this sample, not the net */
	CHECK(ev.total_steps == 2);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_DRAG);
	CHECK(g.total_steps == 2);
	ev = up(&g);
	check_event(ev, NT_GESTURE_DRAG_END, 2, 4);
	CHECK(ev.dsteps == 0);

	/* Case 7: drag, then hold for longer than hold_ticks — never a
	 * LONG_PRESS, because DRAG cannot return to PRESS. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	idle_down(&g, 10);
	ev = down(&g, 3);
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.held_ticks == 12);
	for (int i = 0; i < 30; i++)
		check_none(down(&g, 0));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_DRAG);
	CHECK(g.held_ticks == 42u); /* 1 + 10 + 1, then 30 past the threshold */
	ev = up(&g);
	check_event(ev, NT_GESTURE_DRAG_END, 3, 42);

	/* Case 9: motion beats time. A tick that crosses slop AND reaches the
	 * hold threshold is a DRAG, and no LONG_PRESS follows. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	for (int i = 1; i <= 28; i++)
		check_none(down(&g, 0)); /* held = 29 */
	ev = down(&g, 3);		 /* held = 30 and total = 3 */
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.total_steps == 3);
	CHECK(ev.held_ticks == 30);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_DRAG);
	for (int i = 0; i < 5; i++)
		check_none(down(&g, 0));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_DRAG);
	ev = up(&g);
	check_event(ev, NT_GESTURE_DRAG_END, 3, 35);

	/* A motionless down tick inside a drag emits nothing. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	CHECK(down(&g, 3).type == NT_GESTURE_DRAG);
	check_none(down(&g, 0));
	check_none(down(&g, 0));
}

/* ── 5. FLICK, over the 6-tick velocity window ────────────────────────── */

/* n motion-samples of `d` at `dt` each, after a fresh press. Returns the
 * release event. */
static nt_gesture_event_t scripted_flick(nt_gesture_t *g, int16_t d, int n,
					 uint16_t dt)
{
	nt_gesture_init(g);
	g->flick_min_steps = 8; /* the proposed value; the shipped default is 0 */
	check_none(down_dt(g, 0, dt));
	for (int i = 0; i < n; i++)
		down_dt(g, d, dt);
	return up(g);
}

static void test_flick(void)
{
	nt_gesture_t g;
	nt_gesture_event_t ev;

	/* Case 13: six 2-step samples release as a FLICK over the whole
	 * window; the DRAG edges come first. */
	nt_gesture_init(&g);
	g.flick_min_steps = 8;
	check_none(down(&g, 0));
	check_none(down(&g, 2)); /* total = 2, still PRESS */
	for (int i = 0; i < 5; i++) {
		ev = down(&g, 2);
		CHECK(ev.type == NT_GESTURE_DRAG);
		CHECK(ev.dsteps == 2);
	}
	ev = up(&g);
	check_event(ev, NT_GESTURE_FLICK, 12, 7);
	CHECK(ev.dsteps == 12);
	CHECK(ev.window_ticks == 6);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);

	/* Case 14: the threshold, over a full 6-tick window. sum 7 -> DRAG_END,
	 * 8 -> FLICK, 9 -> FLICK (|sum| * 6 >= 8 * 6). */
	static const int16_t seven[6] = { 2, 2, 1, 1, 1, 0 };
	static const int16_t eight[6] = { 2, 2, 1, 1, 1, 1 };
	static const int16_t nine[6] = { 2, 2, 2, 1, 1, 1 };
	const int16_t *seqs[3] = { seven, eight, nine };
	const int expect_type[3] = { NT_GESTURE_DRAG_END, NT_GESTURE_FLICK,
				     NT_GESTURE_FLICK };
	const int16_t expect_d[3] = { 0, 8, 9 };
	for (int k = 0; k < 3; k++) {
		nt_gesture_init(&g);
		g.flick_min_steps = 8;
		check_none(down(&g, 0));
		for (int i = 0; i < 6; i++)
			down(&g, seqs[k][i]);
		ev = up(&g);
		CHECK((int)ev.type == expect_type[k]);
		CHECK(ev.dsteps == expect_d[k]);
		if (expect_type[k] == NT_GESTURE_FLICK)
			CHECK(ev.window_ticks == 6);
	}

	/* Case 15: normalisation over a short window (count = 3 including the
	 * anchor): sum 3 over 3 ticks -> DRAG_END, sum 4 -> FLICK. A
	 * sample-count threshold would call both flicks. */
	nt_gesture_init(&g);
	g.flick_min_steps = 8;
	check_none(down(&g, 0));
	down(&g, 2);
	down(&g, 1);
	ev = up(&g);
	check_event(ev, NT_GESTURE_DRAG_END, 3, 3);

	nt_gesture_init(&g);
	g.flick_min_steps = 8;
	check_none(down(&g, 0));
	down(&g, 2);
	down(&g, 2);
	ev = up(&g);
	CHECK(ev.type == NT_GESTURE_FLICK);
	CHECK(ev.dsteps == 4);
	CHECK(ev.window_ticks == 3);
	CHECK(ev.total_steps == 4);
	CHECK(ev.held_ticks == 3);

	/* Case 16: the negative direction mirrors. */
	ev = scripted_flick(&g, -2, 6, 1);
	CHECK(ev.type == NT_GESTURE_FLICK);
	CHECK(ev.dsteps == -12);
	CHECK(ev.window_ticks == 6);
	CHECK(ev.total_steps == -12);

	/* Case 17: a motionless tail fills the window with zeros and kills it. */
	nt_gesture_init(&g);
	g.flick_min_steps = 8;
	check_none(down(&g, 0));
	for (int i = 0; i < 6; i++)
		down(&g, 2);
	for (int i = 0; i < 6; i++)
		check_none(down(&g, 0));
	ev = up(&g);
	check_event(ev, NT_GESTURE_DRAG_END, 12, 13);

	/* Case 18: a reversal cancels the window sum. */
	nt_gesture_init(&g);
	g.flick_min_steps = 8;
	check_none(down(&g, 0));
	for (int i = 0; i < 3; i++)
		down(&g, 2);
	for (int i = 0; i < 3; i++)
		down(&g, -2);
	ev = up(&g);
	check_event(ev, NT_GESTURE_DRAG_END, 0, 7);

	/* Case 19: flick_min_steps == 0 is the disable sentinel. A fast drag
	 * still emits DRAG edges and ends in DRAG_END, never FLICK. */
	nt_gesture_init(&g);
	CHECK(g.flick_min_steps == 0u); /* shipped default */
	check_none(down(&g, 0));
	check_none(down(&g, 2)); /* total = 2, still PRESS */
	for (int i = 0; i < 5; i++) {
		ev = down(&g, 2);
		CHECK(ev.type == NT_GESTURE_DRAG);
	}
	ev = up(&g);
	check_event(ev, NT_GESTURE_DRAG_END, 12, 7);

	/* Only 0 disables: the smallest non-zero threshold still gates, and a
	 * slow drag under it is a DRAG_END. */
	ev = scripted_flick(&g, 1, 6, 1); /* |6| * 6 = 36 < 8 * 6 = 48 */
	check_event(ev, NT_GESTURE_DRAG_END, 6, 7);

	nt_gesture_init(&g);
	g.flick_min_steps = 1; /* |6| * 6 = 36 >= 1 * 6 */
	check_none(down(&g, 0));
	for (int i = 0; i < 6; i++)
		down(&g, 1);
	ev = up(&g);
	CHECK(ev.type == NT_GESTURE_FLICK);
	CHECK(ev.dsteps == 6);
	CHECK(ev.window_ticks == 6);

	/* Case 21: two samples can already be a flick (anchor + one move). */
	nt_gesture_init(&g);
	g.flick_min_steps = 8;
	check_none(down(&g, 0));
	CHECK(down(&g, 3).type == NT_GESTURE_DRAG);
	ev = up(&g);
	CHECK(ev.type == NT_GESTURE_FLICK);
	CHECK(ev.dsteps == 3);
	CHECK(ev.window_ticks == 2); /* 3 * 6 = 18 >= 8 * 2 = 16 */
	CHECK(ev.total_steps == 3);
	CHECK(ev.held_ticks == 2);

	/* Cross-rate: the same motion at dt=2 is the same flick, because the
	 * window stores ticks, not samples. window_ticks includes the anchor's
	 * 2 ticks, so it is 8 here against 6 for the six-sample run above; the
	 * motion (dsteps = 12) and the verdict are identical. A sample-count
	 * threshold would have read 3 steps for the same gesture. */
	ev = scripted_flick(&g, 4, 3, 2);
	CHECK(ev.type == NT_GESTURE_FLICK);
	CHECK(ev.dsteps == 12);
	CHECK(ev.window_ticks == 8);
	CHECK(ev.total_steps == 12);
	CHECK(ev.held_ticks == 8);
}

/* ── 6. Transport gaps, reset, clamping, saturation ───────────────────── */

static void test_edges(void)
{
	nt_gesture_t g;
	nt_gesture_event_t ev;

	/* Case 22: a bus gap freezes time and state — no phantom release and no
	 * phantom hold — and the press resumes where it left off. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	idle_down(&g, 10); /* held = 11 */
	for (int i = 0; i < 100; i++)
		check_none(gap(&g));
	CHECK(g.held_ticks == 11u);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_PRESS);
	for (int i = 12; i <= 29; i++)
		check_none(down(&g, 0));
	ev = down(&g, 0); /* held = 30 at the same tick count as without the gap */
	check_event(ev, NT_GESTURE_LONG_PRESS, 0, 30);

	/* Case 23: a gap on the would-be release tick does not release. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	idle_down(&g, 6); /* held = 1 + 6 */
	check_none(gap(&g));
	check_none(gap(&g));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_PRESS);
	CHECK(g.held_ticks == 7u);
	ev = up(&g);
	check_event(ev, NT_GESTURE_TAP, 0, 7);

	/* A gap inside a drag emits nothing and does not end the drag. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	CHECK(down(&g, 4).type == NT_GESTURE_DRAG);
	check_none(gap(&g));
	check_none(gap(&g));
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_DRAG);
	CHECK(g.held_ticks == 2u);

	/* Case 24: reset mid-press abandons the gesture with no event, and keeps
	 * the caller's tunables. */
	nt_gesture_init(&g);
	g.hold_ticks = 45;
	g.slop_steps = 5;
	g.flick_min_steps = 8;
	check_none(down(&g, 0));
	idle_down(&g, 5);
	nt_gesture_reset(&g);
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);
	CHECK(g.held_ticks == 0u);
	CHECK(g.hist_count == 0u);
	CHECK(g.hold_ticks == 45u); /* tunables survive */
	CHECK(g.slop_steps == 5u);
	CHECK(g.flick_min_steps == 8u);
	check_none(up(&g));
	/* ... and init restores the defaults. */
	nt_gesture_init(&g);
	CHECK(g.hold_ticks == 30u);

	/* Case 25: a delta beyond half a turn is clamped, so a seam-unaware
	 * caller cannot fabricate a flick out of a 0°/360° fold. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	ev = down(&g, 1000);
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.dsteps == NT_GESTURE_MAX_DSTEPS);
	CHECK(ev.total_steps == NT_GESTURE_MAX_DSTEPS);
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	ev = down(&g, -1000);
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.dsteps == -NT_GESTURE_MAX_DSTEPS);
	CHECK(g.total_steps == -NT_GESTURE_MAX_DSTEPS);

	/* Case 26: total_steps saturates instead of wrapping. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	for (int i = 0; i < 1000; i++)
		ev = down(&g, NT_GESTURE_MAX_DSTEPS);
	CHECK(ev.type == NT_GESTURE_DRAG);
	CHECK(ev.total_steps == INT16_MAX);
	CHECK(g.total_steps == INT16_MAX);
	/* The negative side saturates too. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	for (int i = 0; i < 1000; i++)
		ev = down(&g, -NT_GESTURE_MAX_DSTEPS);
	CHECK(ev.total_steps == INT16_MIN);

	/* Case 27: held_ticks saturates at UINT16_MAX and does not wrap. */
	nt_gesture_init(&g);
	ev = down_dt(&g, 0, 65535);
	CHECK(ev.type == NT_GESTURE_LONG_PRESS);
	CHECK(ev.held_ticks == UINT16_MAX);
	check_none(down_dt(&g, 0, 65535));
	check_none(down_dt(&g, 0, 65535));
	CHECK(g.held_ticks == UINT16_MAX);
	check_none(up(&g));

	/* A per-tick delta inside the clamp is passed through untouched. */
	nt_gesture_init(&g);
	check_none(down(&g, 0));
	ev = down(&g, NT_GESTURE_MAX_DSTEPS);
	CHECK(ev.dsteps == NT_GESTURE_MAX_DSTEPS);
	ev = down(&g, -NT_GESTURE_MAX_DSTEPS);
	CHECK(ev.dsteps == -NT_GESTURE_MAX_DSTEPS);
}

/* ── 7. Two contexts are independent (no globals) ─────────────────────── */

static void compare_ctx(const nt_gesture_t *a, const nt_gesture_t *b)
{
	CHECK(a->state == b->state);
	CHECK(a->hist_count == b->hist_count);
	CHECK(a->hist_pos == b->hist_pos);
	CHECK(a->reserved == b->reserved);
	CHECK(a->held_ticks == b->held_ticks);
	CHECK(a->total_steps == b->total_steps);
	CHECK(a->hold_ticks == b->hold_ticks);
	CHECK(a->slop_steps == b->slop_steps);
	CHECK(a->flick_min_steps == b->flick_min_steps);
	for (int i = 0; i < NT_GESTURE_FLICK_WINDOW; i++) {
		CHECK(a->hist_d[i] == b->hist_d[i]);
		CHECK(a->hist_dt[i] == b->hist_dt[i]);
	}
}

/* Context A: a drag that turns into a flick. Context B: a long press. Same
 * script run standalone and then interleaved sample-by-sample. */
static void run_a(nt_gesture_t *g, nt_gesture_event_t *log, int n)
{
	int i = 0;

	nt_gesture_init(g);
	g->flick_min_steps = 8;
	log[i++] = down(g, 0);
	for (int k = 0; k < 6; k++)
		log[i++] = down(g, 2);
	log[i++] = up(g);
	assert(i <= n);
}

static void run_b(nt_gesture_t *g, nt_gesture_event_t *log, int n)
{
	int i = 0;

	nt_gesture_init(g);
	log[i++] = down(g, 0);
	for (int k = 0; k < 40; k++)
		log[i++] = down(g, 0);
	log[i++] = up(g);
	assert(i <= n);
}

static void test_two_contexts(void)
{
	nt_gesture_t a, b, a2, b2;
	nt_gesture_event_t solo_a[16], solo_b[64];
	nt_gesture_event_t mix_a[16], mix_b[64];
	const int na = 8, nb = 42;

	run_a(&a, solo_a, 16);
	run_b(&b, solo_b, 64);
	CHECK(solo_a[7].type == NT_GESTURE_FLICK);	  /* anchor + 6 moves + up */
	CHECK(solo_b[29].type == NT_GESTURE_LONG_PRESS); /* held = 30 */

	/* The same two scripts, interleaved into two contexts in one process. */
	nt_gesture_init(&a2);
	a2.flick_min_steps = 8;
	nt_gesture_init(&b2);
	int ia = 0, ib = 0;
	mix_a[ia++] = down(&a2, 0);
	mix_b[ib++] = down(&b2, 0);
	for (int k = 0; k < 6; k++)
		mix_a[ia++] = down(&a2, 2);
	for (int k = 0; k < 6; k++)
		mix_b[ib++] = down(&b2, 0);
	mix_a[ia++] = up(&a2);
	for (int k = 0; k < 34; k++)
		mix_b[ib++] = down(&b2, 0);
	mix_b[ib++] = up(&b2);

	CHECK(ia == na);
	CHECK(ib == nb);
	for (int i = 0; i < na; i++) {
		CHECK(mix_a[i].type == solo_a[i].type);
		CHECK(mix_a[i].dsteps == solo_a[i].dsteps);
		CHECK(mix_a[i].total_steps == solo_a[i].total_steps);
		CHECK(mix_a[i].window_ticks == solo_a[i].window_ticks);
		CHECK(mix_a[i].held_ticks == solo_a[i].held_ticks);
	}
	for (int i = 0; i < nb; i++) {
		CHECK(mix_b[i].type == solo_b[i].type);
		CHECK(mix_b[i].total_steps == solo_b[i].total_steps);
		CHECK(mix_b[i].held_ticks == solo_b[i].held_ticks);
	}
	/* Different tunables per context, and neither leaked into the other. */
	CHECK(a2.flick_min_steps == 8u);
	CHECK(b2.flick_min_steps == 0u);
	CHECK(nt_gesture_state(&a2) == NT_GESTURE_STATE_IDLE);
	CHECK(nt_gesture_state(&b2) == NT_GESTURE_STATE_IDLE);

	/* Reference runs into scratch contexts must match field for field. */
	run_a(&a, solo_a, 16);
	run_b(&b, solo_b, 64);
	compare_ctx(&a, &a2);
	compare_ctx(&b, &b2);
}

/* ── 8. Determinism over a 500-tick pseudo-random script ──────────────── */

static uint32_t lcg(uint32_t *s)
{
	*s = *s * 1664525u + 1013904223u;
	return *s >> 16;
}

/*
 * One scripted tick from a generator state. Contacts open and close, the
 * transport occasionally drops a sample, and every seventh tick coalesces two
 * ticks into one call. The 500-tick script walks through four phases so that
 * every state and every event is actually reached — a reproducibility claim
 * about an idle context would be vacuous:
 *
 *   ticks   0-119  hold: motionless contacts, long enough to reach hold_ticks
 *   ticks 120-239  drag and flick: steady motion with an occasional gap
 *   ticks 240-339  taps and slop wobble: tiny in-slop motion
 *   ticks 340-499  everything mixed at random
 */
static int script_phase(int tick)
{
	if (tick < 120)
		return 0;
	if (tick < 240)
		return 1;
	if (tick < 340)
		return 2;
	return 3;
}

static nt_gesture_sample_t lcg_sample(uint32_t *s, uint16_t *dt, int *down_run,
				      int phase)
{
	nt_gesture_sample_t out;
	uint32_t r = lcg(s);

	/* A contact turns up often, and its length can outlast hold_ticks. */
	if (*down_run <= 0 && (r % 40u) < 16u)
		*down_run = (int)(r % 45u) + 1;
	if (*down_run > 0)
		(*down_run)--;
	out.down = (uint8_t)(*down_run > 0 ? 1 : 0);
	out.valid = (uint8_t)((r % 23u) != 0u); /* ~4% transport gaps */

	switch (phase) {
	case 0: /* no motion: only the hold can fire */
		out.dsteps = 0;
		break;
	case 1: /* steady motion, either direction */
		out.dsteps = (int16_t)((int32_t)(r % 11u) - 5);
		break;
	case 2: /* in-slop wobble: taps, never drags */
		out.dsteps = (int16_t)((int32_t)(r % 3u) - 1);
		break;
	default:
		out.dsteps = (int16_t)((int32_t)(r % 13u) - 6);
		break;
	}
	*dt = (uint16_t)(((r >> 8) % 7u) == 0u ? 2u : 1u);
	return out;
}

static void test_determinism(void)
{
	nt_gesture_t a, b;
	uint32_t sa = 0x1234u, sb = 0x1234u;
	int ra = 0, rb = 0;
	unsigned seen_states = 0;
	unsigned seen_events = 0;

	nt_gesture_init(&a);
	nt_gesture_init(&b);
	a.flick_min_steps = 8;
	b.flick_min_steps = 8;

	for (int tick = 0; tick < 500; tick++) {
		uint16_t dta = 0, dtb = 0;
		int phase = script_phase(tick);
		nt_gesture_sample_t s1 = lcg_sample(&sa, &dta, &ra, phase);
		nt_gesture_sample_t s2 = lcg_sample(&sb, &dtb, &rb, phase);
		nt_gesture_event_t e1, e2;

		CHECK(s1.dsteps == s2.dsteps);
		CHECK(s1.down == s2.down);
		CHECK(s1.valid == s2.valid);
		CHECK(dta == dtb);
		e1 = nt_gesture_tick(&a, &s1, dta);
		e2 = nt_gesture_tick(&b, &s2, dtb);
		CHECK(e1.type == e2.type);
		CHECK(e1.dsteps == e2.dsteps);
		CHECK(e1.total_steps == e2.total_steps);
		CHECK(e1.window_ticks == e2.window_ticks);
		CHECK(e1.held_ticks == e2.held_ticks);
		compare_ctx(&a, &b);
		seen_states |= 1u << (unsigned)nt_gesture_state(&a);
		seen_events |= 1u << (unsigned)e1.type;
	}
	/* The script must actually have exercised every state and every event,
	 * or the determinism claim above is a claim about an idle context. */
	CHECK((seen_states & 0x0Fu) == 0x0Fu);
	CHECK((seen_events & (1u << NT_GESTURE_NONE)) != 0u);
	CHECK((seen_events & (1u << NT_GESTURE_TAP)) != 0u);
	CHECK((seen_events & (1u << NT_GESTURE_LONG_PRESS)) != 0u);
	CHECK((seen_events & (1u << NT_GESTURE_DRAG)) != 0u);
	CHECK((seen_events & (1u << NT_GESTURE_FLICK)) != 0u);
	CHECK(a.hist_count > 0u);
	/* Re-running from a zeroed context reproduces the final state exactly. */
	nt_gesture_t c;
	uint32_t sc = 0x1234u;
	int rc = 0;

	nt_gesture_init(&c);
	c.flick_min_steps = 8;
	for (int tick = 0; tick < 500; tick++) {
		uint16_t dt = 0;
		nt_gesture_sample_t s =
			lcg_sample(&sc, &dt, &rc, script_phase(tick));
		nt_gesture_tick(&c, &s, dt);
	}
	compare_ctx(&a, &c);
}

/* ── 9. Golden event log ──────────────────────────────────────────────── */

/*
 * One canonical script: tap, long press (with latch), drag -> flick, then a
 * tap back-to-back with the flick. Any tuning or transition change moves this
 * array, which is the point: the diff has to be deliberate.
 */
static void test_golden_log(void)
{
	typedef struct {
		int16_t d;
		uint8_t down;
		uint8_t valid;
	} step_t;
	static const step_t script[] = {
		{ 0, 1, 1 }, /*  0 tap: press down */
		{ 0, 0, 1 }, /*  1 TAP, held = 1 */
		{ 0, 1, 1 }, /*  2 long press: down */
		{ 0, 1, 1 }, /*  3 motionless, held = 2 */
		{ 0, 1, 1 }, /*  4 motionless, held = 3 */
		{ 0, 1, 1 }, /*  5 motionless, held = 4 */
		{ 0, 1, 1 }, /*  6 motionless, held = 5 */
		{ 0, 1, 1 }, /*  7 motionless, held = 6 */
		{ 0, 1, 1 }, /*  8 motionless, held = 7 */
		{ 0, 1, 1 }, /*  9 motionless, held = 8 */
		{ 0, 1, 1 }, /* 10 motionless, held = 9 */
		{ 0, 1, 1 }, /* 11 motionless, held = 10 */
		{ 0, 1, 1 }, /* 12 motionless, held = 11 */
		{ 0, 1, 1 }, /* 13 motionless, held = 12 */
		{ 0, 1, 1 }, /* 14 motionless, held = 13 */
		{ 0, 1, 1 }, /* 15 motionless, held = 14 */
		{ 0, 1, 1 }, /* 16 motionless, held = 15 */
		{ 0, 1, 1 }, /* 17 motionless, held = 16 */
		{ 0, 1, 1 }, /* 18 motionless, held = 17 */
		{ 0, 1, 1 }, /* 19 motionless, held = 18 */
		{ 0, 1, 1 }, /* 20 motionless, held = 19 */
		{ 0, 1, 1 }, /* 21 motionless, held = 20 */
		{ 0, 1, 1 }, /* 22 motionless, held = 21 */
		{ 0, 1, 1 }, /* 23 motionless, held = 22 */
		{ 0, 1, 1 }, /* 24 motionless, held = 23 */
		{ 0, 1, 1 }, /* 25 motionless, held = 24 */
		{ 0, 1, 1 }, /* 26 motionless, held = 25 */
		{ 0, 1, 1 }, /* 27 motionless, held = 26 */
		{ 0, 1, 1 }, /* 28 motionless, held = 27 */
		{ 0, 1, 1 }, /* 29 motionless, held = 28 */
		{ 0, 1, 1 }, /* 30 motionless, held = 29 */
		{ 0, 1, 1 }, /* 31 motionless, held = 30 */
		{ 5, 1, 1 }, /* 32 LONG_PRESS fired at 31; latched, no DRAG */
		{ 0, 0, 1 }, /* 33 release after a latch is silent */
		{ 0, 1, 1 }, /* 34 new press, held = 1 */
		{ 3, 1, 1 }, /* 35 DRAG, d = 3, total = 3 */
		{ 2, 1, 1 }, /* 36 DRAG, d = 2, total = 5 */
		{ 0, 0, 1 }, /* 37 FLICK, d = 5, window = 3, total = 5 */
		{ 0, 1, 1 }, /* 38 back-to-back press */
		{ 0, 0, 1 }, /* 39 TAP, held = 1 */
	};
	static const nt_gesture_event_t expected[] = {
		{ NT_GESTURE_TAP, 0, 0, 0, 0, 1 },
		{ NT_GESTURE_LONG_PRESS, 0, 0, 0, 0, 30 },
		{ NT_GESTURE_DRAG, 0, 3, 3, 0, 2 },
		{ NT_GESTURE_DRAG, 0, 2, 5, 0, 3 },
		{ NT_GESTURE_FLICK, 0, 5, 5, 3, 3 },
		{ NT_GESTURE_TAP, 0, 0, 0, 0, 1 },
	};
	const size_t n_steps = sizeof(script) / sizeof(script[0]);
	const size_t n_expected = sizeof(expected) / sizeof(expected[0]);
	nt_gesture_event_t got[8];
	size_t n_got = 0;
	nt_gesture_t g;

	nt_gesture_init(&g);
	g.flick_min_steps = 8; /* the golden log pins the proposed threshold */
	for (size_t i = 0; i < n_steps; i++) {
		nt_gesture_sample_t s;

		s.dsteps = script[i].d;
		s.down = script[i].down;
		s.valid = script[i].valid;
		nt_gesture_event_t ev = nt_gesture_tick(&g, &s, 1);
		if (ev.type != NT_GESTURE_NONE) {
			CHECK(n_got < sizeof(got) / sizeof(got[0]));
			got[n_got++] = ev;
		}
	}
	CHECK(n_steps == 40u); /* if this moves, the log below must be re-derived */
	CHECK(n_got == n_expected);
	for (size_t i = 0; i < n_expected && i < n_got; i++) {
		CHECK(got[i].type == expected[i].type);
		CHECK(got[i].reserved == 0);
		CHECK(got[i].dsteps == expected[i].dsteps);
		CHECK(got[i].total_steps == expected[i].total_steps);
		CHECK(got[i].window_ticks == expected[i].window_ticks);
		CHECK(got[i].held_ticks == expected[i].held_ticks);
	}
	CHECK(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);
	printf("  golden log: %u step(s), %u event(s), all fields exact\n",
	       (unsigned)n_steps, (unsigned)n_got);
}

/* ── main ─────────────────────────────────────────────────────────────── */

int main(void)
{
	printf("test_gesture:\n");
	test_init_and_ram();
	test_tap();
	test_long_press();
	test_slop_and_drag();
	test_flick();
	test_edges();
	test_two_contexts();
	test_determinism();
	test_golden_log();
	printf("test_gesture ok (%lu assertions live)\n", g_checks);
	return 0;
}
