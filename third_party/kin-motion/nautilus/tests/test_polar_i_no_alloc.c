/*
 * test_polar_i_no_alloc — the runtime half of the "no heap in the polar path"
 * claim, for the integer twin.
 *
 * nt_polar_i.h claims "no heap, no file-scope mutable state, no RNG". A grep can
 * check the source text; this executes it. nt_alloc_hook.c interposes a
 * counting allocator and this test asserts:
 *
 *   1. the hook is LIVE — a deliberate malloc(16) inside the gated window is
 *      counted exactly once. Without it a broken hook would make the zero
 *      count below vacuous (the same false green the release lane had before
 *      -UNDEBUG);
 *   2. a full polar script — 200 ticks of pushes, a caller-side hold window,
 *      a walk across the window seam, a full-turn spin, a re-target mid-settle
 *      and four complete settles — allocates ZERO times.
 *
 * Nothing is printed inside the gated window: printf itself allocates, and a
 * false positive that has to be explained away is worse than no gate.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "nautilus/nt_polar_i.h"

#include "nt_alloc_hook.h"

#define SPACING ((int32_t)((65536 * 12) / 360)) /* 2184 */
#define TICKS 200
#define HOLD 6u /* the consumer's policy, deliberately NOT in the library */

/* The script is a deterministic pattern, not a random one: a gate must be
 * reproducible, and the library never sees a number this file did not choose. */
static int32_t push_pattern(int i)
{
	/* 0 = no input this tick; otherwise a wheel delta in grid steps. */
	static const int32_t pat[8] = { 0, 1, 0, 3, -2, 0, 7, -1 };

	return pat[i % 8];
}

int main(void)
{
	nt_polar_i_t m;
	size_t allocs, probe_allocs;
	uint32_t last_input = 0;
	uint32_t tick = 0;
	int settled_edges = 0, pushed = 0, sel_min = 99, sel_max = -1;

	printf("test_polar_i_no_alloc:\n");

	if (!nta_alloc_hook_available()) {
		printf("NAUTILUS_ALLOC_GATE_SKIPPED: %s\n",
		       nta_alloc_hook_mechanism());
		return 77; /* CTest SKIP_RETURN_CODE */
	}
	nta_alloc_hook_install();
	printf("  allocator hook: %s\n", nta_alloc_hook_mechanism());

	/* ── Positive control: the hook must see a deliberate allocation ── */
	nta_alloc_hook_enable(1);
	nta_alloc_hook_reset();
	{
		void *probe = malloc(16);
		/* The sink is volatile so an optimising build cannot delete the
		 * unused malloc/free pair and turn this into a false failure. */
		static void *volatile sink;

		sink = probe;
		if (sink)
			((volatile unsigned char *)sink)[0] = 0xA5;
		free(probe);
	}
	probe_allocs = nta_alloc_hook_allocs();
	nta_alloc_hook_enable(0);
	if (probe_allocs != 1) {
		printf("  FAILED: malloc(16) inside the gated window counted %zu "
		       "allocation(s), expected 1 — the hook is not intercepting, "
		       "so a zero count below would prove nothing\n",
		       probe_allocs);
		return 1;
	}
	printf("  positive control: malloc(16) counted %zu allocation\n",
	       probe_allocs);

	/* ── The gated run ──────────────────────────────────────────────── */
	nta_alloc_hook_enable(1);
	nta_alloc_hook_reset();

	nt_polar_i_init(&m, 3, SPACING);
	assert(m.phi_cmd == SPACING && m.phi == SPACING && m.sel == 0);

	for (int i = 0; i < TICKS; i++) {
		const int32_t steps = push_pattern(i);
		int32_t target;

		tick++;
		if (steps != 0) {
			nt_polar_i_push_steps(&m, steps);
			last_input = tick;
			pushed++;
		}
		/* The hold window lives HERE, not in the library: the finger angle
		 * for 6 ticks after the last input, the parked slot after that. Same
		 * rule the float twin's host applies, and the same 100 ms. */
		if ((tick - last_input) < HOLD)
			target = m.phi_cmd;
		else
			target = nt_polar_i_park_target(&m);

		if (nt_polar_i_tick(&m, target))
			settled_edges++;

		if (m.sel < sel_min)
			sel_min = (int)m.sel;
		if (m.sel > sel_max)
			sel_max = (int)m.sel;
	}

	/* A wrap-aware command-angle move and an off-window rendered angle, to be
	 * sure the seam path is inside the gate too. */
	nt_polar_i_push(&m, -3 * SPACING);
	nt_polar_i_push(&m, 5 * SPACING);
	m.phi = -3000;
	for (int i = 0; i < 40; i++)
		(void)nt_polar_i_tick(&m, SPACING);
	(void)nt_polar_i_nearest(&m, m.phi_cmd);
	(void)nt_polar_i_cycle(&m);
	(void)nt_polar_i_wrap(&m, m.phi_cmd * 3);

	allocs = nta_alloc_hook_allocs();
	nta_alloc_hook_enable(0);

	if (allocs != 0) {
		printf("  FAILED: a %d-tick polar script allocated %zu time(s) "
		       "(%zu byte(s) still live) — the polar path must be "
		       "heap-free\n",
		       TICKS, allocs, nta_alloc_hook_bytes_live());
		return 1;
	}
	printf("  %d ticks, %d push(es), %d settle(s), sel %d..%d: %zu "
	       "allocation(s)\n",
	       TICKS, pushed, settled_edges, sel_min, sel_max, allocs);

	/* Shape, asserted outside the gated window: the gate ran on a live model,
	 * not on an inert one. */
	assert(pushed > 0);
	assert(settled_edges > 0); /* it reached the snap band, exactly */
	assert(sel_min >= 0 && sel_max < 3);
	assert(m.count == 3);
	assert(m.alpha_q16 == NT_POLAR_I_ALPHA_Q16_DEFAULT);
	assert(m.phi >= -SPACING && m.phi <= SPACING);

	printf("NAUTILUS_ALLOC_GATE_OK mechanism=\"%s\" polar_i_allocs=0\n",
	       nta_alloc_hook_mechanism());
	printf("  All passed.\n");
	return 0;
}
