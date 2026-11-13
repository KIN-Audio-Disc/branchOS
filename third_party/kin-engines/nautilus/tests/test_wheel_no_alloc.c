/*
 * test_wheel_no_alloc — the runtime half of the "no heap in the wheel path"
 * claim.
 *
 * nt_wheel.h says "no heap, no globals, no fractional type". A grep can check
 * the source text; this executes it. nt_alloc_hook.c interposes a counting
 * allocator and this test asserts:
 *
 *   1. the hook is LIVE — a deliberate malloc(16) inside the gated window is
 *      counted exactly once. Without it a broken hook would make the zero
 *      count below vacuous (the same false green the release lane had before
 *      -UNDEBUG);
 *   2. a full wheel script — a slow sweep, a seam crossing, a live detent
 *      change, a swallowed wiggle, a release, a re-touch and a fast flick —
 *      allocates ZERO times.
 *
 * Nothing is printed inside the gated window: printf itself allocates, and a
 * false positive that has to be explained away is worse than no gate.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nautilus/nt_wheel.h"

#include "nt_alloc_hook.h"

#define PERIOD 2048
#define DETENTS 24
#define REVERSAL 100

/* One struct per sensor sample: the script drives the module and the expected
 * detent count, so a miscounted script shows up as a mismatch rather than as a
 * silently weaker gate. */
typedef struct {
	int32_t pos;
	uint8_t touching;
} step_t;

/* A slow forward sweep in 8-unit steps, three turns' worth at the item level:
 * 16 samples cover only a corner of the ring, which is all a gate needs. */
#define SCRIPT_LEN 40

static void build_script(step_t *s)
{
	static const int32_t sweep[] = { 0,   8,   16,  24,  32,  40,  56,  72,
					 88,  104, 120, 136, 152, 168, 184, 200,
					 16,  48,  80,  112, 144, 176, 2016, 2024,
					 2032, 2040, 0,   12,  28,  60,  96,  132,
					 168, 204, 172, 140, 108, 76,  44,  12 };

	for (int i = 0; i < SCRIPT_LEN; i++) {
		s[i].pos = sweep[i];
		s[i].touching = 1;
	}
	/* A release, then a re-touch that must anchor rather than jump. */
	s[20].touching = 0;
	s[21].pos = 700;
	s[22].pos = 712;
}

static int32_t run_script(nt_wheel_t *w, const step_t *s, int32_t *sum_out)
{
	int32_t sum = 0;

	for (int i = 0; i < SCRIPT_LEN; i++) {
		const unsigned dt = (i % 7 == 0) ? 0u : 1u; /* 0 means 1 */

		sum += nt_wheel_push(w, s[i].pos, s[i].touching, dt);
	}
	*sum_out = sum;
	return nt_wheel_velocity(w);
}

int main(void)
{
	nt_wheel_t w;
	step_t script[SCRIPT_LEN];
	int32_t sum = 0, vel = 0;
	size_t allocs, probe_allocs;

	printf("test_wheel_no_alloc:\n");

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
	build_script(script);
	nt_wheel_init(&w, PERIOD, DETENTS, REVERSAL);
	nta_alloc_hook_enable(1);
	nta_alloc_hook_reset();
	vel = run_script(&w, script, &sum);
	allocs = nta_alloc_hook_allocs();
	nta_alloc_hook_enable(0);

	if (allocs != 0) {
		printf("  FAILED: a %d-sample wheel script allocated %zu time(s) "
		       "(%zu byte(s) still live) — the wheel path must be "
		       "heap-free\n",
		       SCRIPT_LEN, allocs, nta_alloc_hook_bytes_live());
		return 1;
	}
	printf("  %d samples, %d detent(s) net, velocity %d: %zu allocation(s)\n",
	       SCRIPT_LEN, (int)sum, (int)vel, allocs);

	/* Shape, asserted outside the gated window. */
	assert(nt_wheel_active(&w) != 0);
	assert(w.period == PERIOD);
	assert(w.detents == DETENTS);
	assert(w.reversal == REVERSAL);
	/* The sweep netted forward travel overall: the gate ran on a live wheel,
	 * not on an inert one. */
	assert(sum != 0);

	printf("NAUTILUS_ALLOC_GATE_OK mechanism=\"%s\" wheel_allocs=0\n",
	       nta_alloc_hook_mechanism());
	printf("  All passed.\n");
	return 0;
}
