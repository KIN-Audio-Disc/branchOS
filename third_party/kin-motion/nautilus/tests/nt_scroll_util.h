/*
 * nt_scroll_util.h — the three helpers every nt_scroll gate needs, and nothing
 * else.
 *
 * Headers in this suite are not a mechanism, they are a shortcut: SC_CHECK is
 * test_wheel's CHECK with a different prefix, so a gate's transcript still says
 * how many assertions were live; sc_settle_stage/sc_climb exist because every
 * gate has to put the ladder into a known gear before it can measure anything,
 * and doing that by hand in nine files is nine chances to do it differently.
 *
 * THE SETTLE IS NOT DECORATION. A ladder that moves one gear per push means the
 * stage a push produces depends on where the ladder already was, so a gate that
 * measured the FIRST push at a velocity would be measuring the previous stage,
 * not the velocity. sc_settle_stage pushes at the target velocity until the gear
 * stops moving (bounded by 3 * STAGE_MAX pushes, which is more than the one per
 * push rule can ever need), and sc_items_at measures the push AFTER that.
 */

#ifndef NAUTILUS_TESTS_NT_SCROLL_UTIL_H
#define NAUTILUS_TESTS_NT_SCROLL_UTIL_H

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_scroll.h"

/* A velocity far above the top rung (stage 5 opens at 128): used to drive the
 * ladder to a known gear in as few pushes as the one-gear-per-push rule
 * allows. Not a threshold, so it is a test constant, not a module one. */
#define SC_V_HUGE 1000000

static unsigned long g_checks;

#define SC_CHECK(cond)                                                         \
	do {                                                                   \
		g_checks++;                                                    \
		assert(cond);                                                  \
	} while (0)

/* Push at `vel_pm` until the gear stops moving; return the settled stage. */
static inline int sc_settle_stage(nt_scroll_t *s, int32_t vel_pm, int remaining)
{
	int prev = -1, stage = nt_scroll_stage(s);

	for (int i = 0; i < 3 * NT_SCROLL_STAGE_MAX && stage != prev; i++) {
		prev = stage;
		nt_scroll_push(s, 0, vel_pm, remaining, 1);
		stage = nt_scroll_stage(s);
	}
	return stage;
}

/* Settle at `vel_pm`, then report the items ONE more push of `steps` moves. */
static inline int sc_items_at(nt_scroll_t *s, int steps, int32_t vel_pm,
		       int remaining)
{
	(void)sc_settle_stage(s, vel_pm, remaining);
	return nt_scroll_push(s, steps, vel_pm, remaining, 1);
}

/* Drive the ladder up to `stage` from wherever it is, one gear per push.
 * Returns the pushes used, or -1 if the gear was not reached. */
static inline int sc_climb(nt_scroll_t *s, int stage, int remaining)
{
	int used = 0;

	while (nt_scroll_stage(s) < stage && used <= NT_SCROLL_STAGE_MAX + 1) {
		nt_scroll_push(s, 1, SC_V_HUGE, remaining, 1);
		used++;
	}
	return nt_scroll_stage(s) == stage ? used : -1;
}

/* The same climb with NO travel (steps 0), so the carry accumulator is left
 * exactly as it was — which is what a gate that measures the carry needs. */
static inline int sc_climb_quiet(nt_scroll_t *s, int stage, int remaining)
{
	int used = 0;

	while (nt_scroll_stage(s) < stage && used <= NT_SCROLL_STAGE_MAX + 1) {
		nt_scroll_push(s, 0, SC_V_HUGE, remaining, 1);
		used++;
	}
	return nt_scroll_stage(s) == stage ? used : -1;
}

#endif /* NAUTILUS_TESTS_NT_SCROLL_UTIL_H */
