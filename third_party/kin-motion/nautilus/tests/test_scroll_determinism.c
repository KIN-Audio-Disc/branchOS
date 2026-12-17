/*
 * scroll-determinism — the context is the WHOLE state: two runs of the same
 * (steps, vel_pm, remaining_items, dt_ticks) sequence produce byte-identical
 * contexts and identical outputs, in both models.
 *
 * This is the runtime half of AGENTS.md §2 for this module (the source half is
 * a grep for clock/time/rand/heap symbols, which a reader can do; this executes
 * it). What it rules out, specifically:
 *
 *   - a wall clock: nothing could make two runs differ, but if the module kept
 *     time itself, a script with dt_ticks = 0 would have behaved differently on
 *     a busy host;
 *   - an RNG: the same sequence would diverge;
 *   - file-scope mutable state: two contexts in one process would interfere;
 *   - uninitialised memory: init() writes every field, so a context overlaid
 *     onto 0xA5 garbage must be byte-identical to one overlaid onto zeros.
 *     That last one is why the test memcmp()s whole structs rather than
 *     selected fields: a field init() forgot is exactly what the compiler will
 *     not tell you about.
 *
 * The script exercises every branch: slow turns, gear climbs both ways, a
 * fractional gain (CONTINUOUS), index mode entry/dwell/exit, decay, negative
 * steps, dt 0/1/large, and absurd remaining_items.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

#define SCRIPT_LEN 600

typedef struct {
	int steps;
	int32_t vel_pm;
	int remaining;
	unsigned dt;
} move_t;

/* The module's own small LCG (never rand(), whose sequence differs per libc),
 * here only to make the script varied; the script itself is fixed at compile
 * time by the seed, so the gate's input is reproducible everywhere. */
static uint32_t lcg(uint32_t *s)
{
	*s = *s * 1664525u + 1013904223u;
	return *s >> 16;
}

static void build_script(move_t *m)
{
	uint32_t rng = 0x5c0017u;
	int32_t drift = 0;

	for (int i = 0; i < SCRIPT_LEN; i++) {
		const uint32_t r = lcg(&rng);

		/* A hand that is mostly going one way, with spikes and pauses. */
		if (r % 53u == 0u)
			drift = (int32_t)(r % 2001u) - 1000;
		m[i].steps = (int)((r % 97u) - 48) + drift / 8;
		m[i].vel_pm = (int32_t)(r % 401u) - 20; /* includes negatives */
		m[i].remaining = (r % 7u == 0u) ? -1 : (int)(r % 3000u);
		m[i].dt = (r % 11u == 0u) ? 0u : ((r % 17u == 0u) ? 500u : 1u);
	}
}

static void run(nt_scroll_t *s, int model, int *outs, int freshen)
{
	move_t script[SCRIPT_LEN];

	build_script(script);
	if (freshen)
		memset(s, 0xA5, sizeof(*s)); /* init must not leave junk behind */
	nt_scroll_init(s, 12, model);
	for (int i = 0; i < SCRIPT_LEN; i++)
		outs[i] = nt_scroll_push(s, script[i].steps, script[i].vel_pm,
					 script[i].remaining, script[i].dt);
}

int main(void)
{
	static int out_a[SCRIPT_LEN], out_b[SCRIPT_LEN], out_c[SCRIPT_LEN];
	nt_scroll_t a, b, c;
	int nonzero = 0, gears = 0, fast_seen = 0, prev_stage = 0;

	printf("scroll-determinism:\n");
	printf("  sizeof(nt_scroll_t) = %u byte(s), %u int32_t word(s)\n",
	       (unsigned)sizeof(nt_scroll_t), (unsigned)NT_SCROLL_CTX_WORDS);
	SC_CHECK(sizeof(nt_scroll_t) == 13 * sizeof(int32_t));

	/* ── Same script, two contexts, garbage-initialised ──────────────── */
	run(&a, NT_SCROLL_MODEL_STAGES, out_a, 1);
	run(&b, NT_SCROLL_MODEL_STAGES, out_b, 1);

	SC_CHECK(memcmp(&a, &b, sizeof(a)) == 0); /* the whole context, bytes */
	for (int i = 0; i < SCRIPT_LEN; i++) {
		SC_CHECK(out_a[i] == out_b[i]);
		if (out_a[i] != 0)
			nonzero++;
	}
	SC_CHECK(nonzero > 100);

	/* The script must have exercised the ladder and index mode, or the
	 * identity above is a claim about an inert context. */
	SC_CHECK(a.stage >= 0 && a.stage <= NT_SCROLL_STAGE_MAX);
	SC_CHECK(a.carry_q8 > -(12 * NT_SCROLL_GAIN_Q8_ONE) &&
		 a.carry_q8 < 12 * NT_SCROLL_GAIN_Q8_ONE);

	/* Re-derive the visited states from a third run, so the transcript
	 * reports them rather than assuming them. */
	{
		move_t script[SCRIPT_LEN];
		nt_scroll_t trace;

		build_script(script);
		nt_scroll_init(&trace, 12, NT_SCROLL_MODEL_STAGES);
		prev_stage = 0;
		for (int i = 0; i < SCRIPT_LEN; i++) {
			nt_scroll_push(&trace, script[i].steps, script[i].vel_pm,
				       script[i].remaining, script[i].dt);
			if (nt_scroll_stage(&trace) != prev_stage) {
				gears++;
				prev_stage = nt_scroll_stage(&trace);
			}
			if (nt_scroll_fast(&trace))
				fast_seen++;
		}
		SC_CHECK(gears > 20);     /* the ladder really moved */
		SC_CHECK(fast_seen > 0);  /* index mode really latched */
		SC_CHECK(trace.reserved == 0); /* the pad word is never written */
	}

	/* ── A zeroed context and a 0xA5 context init identically ────────── */
	{
		nt_scroll_t x, y;

		memset(&x, 0xA5, sizeof(x));
		nt_scroll_init(&x, 12, NT_SCROLL_MODEL_STAGES);
		memset(&y, 0, sizeof(y));
		nt_scroll_init(&y, 12, NT_SCROLL_MODEL_STAGES);
		/* init() writes every field, so nothing the caller's memory held can
		 * survive into a run — not a field, not a pad byte. */
		SC_CHECK(memcmp(&x, &y, sizeof(x)) == 0);
	}

	/* ── CONTINUOUS is deterministic too, and different from STAGES ──── */
	run(&c, NT_SCROLL_MODEL_CONTINUOUS, out_c, 0);
	{
		nt_scroll_t d;
		int out_d[SCRIPT_LEN];

		run(&d, NT_SCROLL_MODEL_CONTINUOUS, out_d, 1);
		SC_CHECK(memcmp(&c, &d, sizeof(c)) == 0);
		for (int i = 0; i < SCRIPT_LEN; i++)
			SC_CHECK(out_c[i] == out_d[i]);
		/* The models differ in the gain shape, so the accumulated output must
		 * differ somewhere — otherwise the model selector is dead code. */
		{
			int differs = 0;

			for (int i = 0; i < SCRIPT_LEN; i++)
				if (out_a[i] != out_c[i])
					differs++;
			SC_CHECK(differs > 0);
			printf("  CONTINUOUS differs from STAGES on %d of %d pushes "
			       "(the gain shape is live)\n",
			       differs, SCRIPT_LEN);
		}
	}

	printf("  %d pushes, %d non-zero, %d gear change(s): contexts "
	       "byte-identical (%u bytes)\n",
	       SCRIPT_LEN, nonzero, gears, (unsigned)sizeof(nt_scroll_t));
	SC_CHECK(memcmp(&a, &b, sizeof(a)) == 0);
	printf("scroll-determinism ok (%lu assertions live)\n", g_checks);
	return 0;
}
