/*
 * test_gesture_no_alloc — the runtime half of the "no heap in the gesture
 * path" claim.
 *
 * nt_gesture.h says "No float, no libm, no heap, no globals". A grep can
 * check the source text; this executes it. nt_alloc_hook.c interposes a
 * counting allocator and this test asserts:
 *
 *   1. the hook is LIVE — a deliberate malloc(16) inside the gated window is
 *      counted exactly once. Without this, a broken hook would make the
 *      zero-count assertion below vacuous (the same false green the release
 *      lane had before -UNDEBUG);
 *   2. a full gesture script — tap, long press, drag, flick, a transport gap,
 *      a mid-gesture reset and a back-to-back press — allocates ZERO times.
 *
 * Nothing is printed inside the gated window: printf itself allocates, and a
 * false positive that has to be explained away is worse than no gate.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nautilus/nt_gesture.h"

#include "nt_alloc_hook.h"

/* ── The script: one struct per transport sample ──────────────────────── */

typedef struct {
	int16_t dsteps;
	uint8_t down;
	uint8_t valid;
	uint8_t reset_before; /* 1 = call nt_gesture_reset() before this sample */
} step_t;

/* Motionless down tick, the filler for the hold. */
#define S_DOWN { 0, 1, 1, 0 }
/* Transport gap. */
#define S_GAP { 0, 0, 0, 0 }

static const step_t k_script[] = {
	/* Tap: down, release. */
	{ 0, 1, 1, 0 },
	{ 0, 0, 1, 0 },
	/* Long press: the 30th held tick fires, then the latch must ignore a
	 * 5-step move and release silently. */
	S_DOWN, S_DOWN, S_DOWN, S_DOWN, S_DOWN,
	S_DOWN, S_DOWN, S_DOWN, S_DOWN, S_DOWN,
	S_DOWN, S_DOWN, S_DOWN, S_DOWN, S_DOWN,
	S_DOWN, S_DOWN, S_DOWN, S_DOWN, S_DOWN,
	S_DOWN, S_DOWN, S_DOWN, S_DOWN, S_DOWN,
	S_DOWN, S_DOWN, S_DOWN, S_DOWN, S_DOWN, /* held = 30 */
	{ 5, 1, 1, 0 }, /* latched: no DRAG */
	{ 0, 0, 1, 0 },
	/* Drag -> flick (flick_min_steps = 8 is set by the test). */
	{ 0, 1, 1, 0 },
	{ 2, 1, 1, 0 },
	{ 2, 1, 1, 0 }, { 2, 1, 1, 0 }, { 2, 1, 1, 0 }, { 2, 1, 1, 0 },
	{ 2, 1, 1, 0 },
	{ 0, 0, 1, 0 }, /* FLICK */
	/* A transport gap mid-press: frozen, then released. */
	{ 0, 1, 1, 0 },
	{ 99, 1, 0, 0 },
	{ 99, 1, 0, 0 },
	S_GAP, /* a gap cannot fabricate a release */
	{ 0, 0, 1, 0 }, /* TAP */
	/* A mid-gesture reset: no event, and the next press starts clean. */
	{ 0, 1, 1, 1 },
	{ 0, 0, 1, 0 }, /* TAP */
};

#define SCRIPT_LEN (sizeof(k_script) / sizeof(k_script[0]))

/* The events the script must produce, in order. A miscounted script shows up
 * here as a mismatch rather than as a silently weaker gate. */
static const uint8_t k_expected[] = {
	NT_GESTURE_TAP,
	NT_GESTURE_LONG_PRESS,
	NT_GESTURE_DRAG, NT_GESTURE_DRAG, NT_GESTURE_DRAG, NT_GESTURE_DRAG,
	NT_GESTURE_DRAG,
	NT_GESTURE_FLICK,
	NT_GESTURE_TAP,
	NT_GESTURE_TAP,
};

#define EXPECTED_LEN (sizeof(k_expected) / sizeof(k_expected[0]))

/* Collects the event types the gated run produced, so every assertion can
 * happen after the counters are read. */
static size_t run_script(nt_gesture_t *g, uint8_t *types, size_t cap)
{
	size_t n = 0;

	for (size_t i = 0; i < SCRIPT_LEN; i++) {
		nt_gesture_sample_t s;
		nt_gesture_event_t ev;

		if (k_script[i].reset_before)
			nt_gesture_reset(g);
		s.dsteps = k_script[i].dsteps;
		s.down = k_script[i].down;
		s.valid = k_script[i].valid;
		ev = nt_gesture_tick(g, &s, 1);
		if (ev.type != NT_GESTURE_NONE) {
			if (n < cap)
				types[n] = ev.type;
			n++;
		}
	}
	return n;
}

int main(void)
{
	nt_gesture_t g;
	uint8_t types[EXPECTED_LEN + 4];
	size_t n_types;
	size_t allocs;
	size_t probe_allocs;

	printf("test_gesture_no_alloc:\n");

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
	nt_gesture_init(&g);
	g.flick_min_steps = 8; /* FLICK ships disabled; opt in for the script */
	nta_alloc_hook_enable(1);
	nta_alloc_hook_reset();
	n_types = run_script(&g, types, EXPECTED_LEN + 4);
	allocs = nta_alloc_hook_allocs();
	nta_alloc_hook_enable(0);

	if (allocs != 0) {
		printf("  FAILED: a %zu-sample gesture script allocated %zu time(s) "
		       "(%zu byte(s) still live) — the gesture path must be "
		       "heap-free\n",
		       (size_t)SCRIPT_LEN, allocs, nta_alloc_hook_bytes_live());
		return 1;
	}
	printf("  %u samples, %u event(s): %u allocation(s)\n",
	       (unsigned)SCRIPT_LEN, (unsigned)n_types, (unsigned)allocs);

	/* Event shape, asserted outside the gated window. */
	assert(n_types == EXPECTED_LEN);
	for (size_t i = 0; i < EXPECTED_LEN && i < n_types; i++)
		assert(types[i] == k_expected[i]);
	assert(nt_gesture_state(&g) == NT_GESTURE_STATE_IDLE);

	printf("NAUTILUS_ALLOC_GATE_OK mechanism=\"%s\" gesture_allocs=0\n",
	       nta_alloc_hook_mechanism());
	printf("  All passed.\n");
	return 0;
}
