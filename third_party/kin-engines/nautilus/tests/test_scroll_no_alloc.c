/*
 * scroll-no-alloc — the runtime half of the "no heap in the scroll path" claim.
 *
 * nt_scroll.h says "no heap, no globals". A grep can check the source text;
 * this executes it. nt_alloc_hook.c interposes a counting allocator (the same
 * mechanism test_gesture_no_alloc and test_wheel_no_alloc use — no new
 * mechanism is invented here) and this test asserts:
 *
 *   1. the hook is LIVE — a deliberate malloc(16) inside the gated window is
 *      counted exactly once. Without that, a broken hook would make the zero
 *      count below vacuous, which is the same false green the release lane had
 *      before -UNDEBUG;
 *   2. a full scroll script — a slow turn, a hard climb, index mode entering
 *      and leaving, the decay timer, a fractional gain in CONTINUOUS, and the
 *      nonsense inputs the bounds gate covers — allocates ZERO times.
 *
 * Nothing is printed inside the gated window: printf itself allocates, and a
 * false positive that has to be explained away is worse than no gate.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "nautilus/nt_scroll.h"

#include "nt_alloc_hook.h"

/* One recorded push. The script drives every branch of push(): both directions,
 * every gear, index mode, decay, and the clamped edges. */
typedef struct {
	int steps;
	int32_t vel_pm;
	int remaining;
	unsigned dt;
} move_t;

#define SCRIPT_LEN 64

static void build_script(move_t *m)
{
	int i = 0;

	/* A slow turn: one step a push, no velocity. */
	for (int k = 0; k < 6; k++, i++)
		m[i] = (move_t){ 1, 0, 40, 1 };
	/* A hard climb: the ladder walks up one gear per push. */
	for (int k = 0; k < 8; k++, i++)
		m[i] = (move_t){ 3, 2000, 4000, 1 };
	/* Hover inside a band, then fall out of it. */
	for (int k = 0; k < 6; k++, i++)
		m[i] = (move_t){ 0, 30, 4000, 1 };
	/* A list that shrinks under index mode, then grows again. */
	for (int k = 0; k < 4; k++, i++)
		m[i] = (move_t){ 2, 400, 8, 1 };
	for (int k = 0; k < 4; k++, i++)
		m[i] = (move_t){ 2, 400, 4096, 1 };
	/* A collapse to stage 0 through the dwell, then idle decay. */
	for (int k = 0; k < 14; k++, i++)
		m[i] = (move_t){ 1, 1, 4000, 1 };
	for (int k = 0; k < 6; k++, i++)
		m[i] = (move_t){ 0, 0, 4000, 1 };
	/* Backwards, then the clamped edges: huge steps, huge dt, INT32_MIN
	 * velocity, negative remaining. */
	for (int k = 0; k < 4 && i < SCRIPT_LEN; k++, i++)
		m[i] = (move_t){ -50, 900, -1, 1 };
	for (; i < SCRIPT_LEN; i++)
		m[i] = (move_t){ INT32_MAX, INT32_MIN, -7, 0xFFFFFFFFu };
}

static int run_script(nt_scroll_t *s, const move_t *m, int model)
{
	int out = 0;

	nt_scroll_init(s, 8, model);
	for (int i = 0; i < SCRIPT_LEN; i++)
		out += nt_scroll_push(s, m[i].steps, m[i].vel_pm, m[i].remaining,
				      m[i].dt);
	return out;
}

int main(void)
{
	static move_t script[SCRIPT_LEN];
	nt_scroll_t s;
	int out = 0;
	size_t allocs, probe_allocs;

	printf("scroll-no-alloc:\n");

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

	/* ── The gated run: every path, both models ─────────────────────── */
	build_script(script);
	nta_alloc_hook_enable(1);
	nta_alloc_hook_reset();
	out += run_script(&s, script, NT_SCROLL_MODEL_STAGES);
	out += run_script(&s, script, NT_SCROLL_MODEL_CONTINUOUS);
	allocs = nta_alloc_hook_allocs();
	nta_alloc_hook_enable(0);

	if (allocs != 0) {
		printf("  FAILED: two %d-push scroll scripts allocated %zu time(s) "
		       "(%zu byte(s) still live) — the scroll path must be "
		       "heap-free\n",
		       SCRIPT_LEN, allocs, nta_alloc_hook_bytes_live());
		return 1;
	}
	printf("  %d pushes x 2 models, %d item(s) net: %zu allocation(s)\n",
	       SCRIPT_LEN, out, allocs);

	/* Shape, asserted outside the gated window: the gate ran on a live
	 * context, not on an inert one. */
	assert(out != 0);
	assert(s.carry_q8 > -(8 * NT_SCROLL_GAIN_Q8_ONE));
	assert(s.carry_q8 < 8 * NT_SCROLL_GAIN_Q8_ONE);
	assert(nt_scroll_stage(&s) >= 0 &&
	       nt_scroll_stage(&s) <= NT_SCROLL_STAGE_MAX);

	printf("NAUTILUS_ALLOC_GATE_OK mechanism=\"%s\" scroll_allocs=0\n",
	       nta_alloc_hook_mechanism());
	printf("  All passed.\n");
	return 0;
}
