/*
 * test_polar_i — the integer polar model, pinned by VALUE, not by tolerance.
 *
 * Every assertion here is an exact integer (or a pinned exact integer), which
 * is the whole point of the twin: there is no epsilon anywhere in this file, so
 * any change to the arithmetic — a shift that becomes a divide, a tie-break
 * that flips, a snap that becomes `<=` — fails here instead of silently moving
 * a consumer's frame hashes.
 *
 * The numbers are not derived from this implementation. They were produced by
 * the four lk_polar_* functions that lived in leafos src/tick.c, whose frame
 * hashes four polar scenes were computed with, and they are quoted here as
 * literals so this suite disagrees with that code loudly if either side ever
 * changes. A differential run of 800 000 (cmd, phi, sel) states against that
 * code was identical at the port; these literals are the part that stays.
 *
 * WHAT IS PINNED, in order:
 *   1. init state and the tunable defaults (count, spacing, cmd, phi, sel,
 *      alpha, snap) plus the opaque-word storage contract;
 *   2. wrap: the closed negative end, the half-open positive end, the seam;
 *   3. the step→BAM conversion (truncating toward zero, both signs);
 *   4. reselection, including BOTH tie-breaks to the lowest index;
 *   5. park target per selection;
 *   6. the window-vs-turn artefact of a full-turn push (a property of the
 *      model, not a bug: 65536 mod 6552 is 16);
 *   7. snap: exact arrival, idempotent, and |delta| == snap_bam NOT snapping;
 *   8. the damp: floor for a negative delta, and the tick counts that follow
 *      from it (14 ticks to settle up, 13 to settle down — an asymmetry that
 *      only exists because the shift floors);
 *   9. a seam-crossing tick and a long push loop that never leaves the window.
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_polar.h" /* the float twin: alpha is folded from it */
#include "nautilus/nt_polar_i.h"

/* The consumer's grid: 3 items, 12 degrees apart, in BAM16. */
#define SPACING ((int32_t)((65536 * 12) / 360)) /* 2184 */
#define WINDOW ((int32_t)(SPACING * 3)) /* 6552 */
#define HALF ((int32_t)(WINDOW / 2)) /* 3276 */

int main(void)
{
	nt_polar_i_t m;

	/* ── 1. Init state and tunables ─────────────────────────────────── */
	printf("test_polar_i:\n");
	assert(SPACING == 2184);
	assert(WINDOW == 6552);
	assert(HALF == 3276);

	nt_polar_i_init(&m, 3, SPACING);
	assert(m.count == 3);
	assert(m.spacing_bam == SPACING);
	/* Both angles park on +spacing with sel 0 — the same state
	 * nt_polar_init leaves, so the two representations start identically. */
	assert(m.phi_cmd == SPACING);
	assert(m.phi == SPACING);
	assert(m.sel == 0);
	assert(m.alpha_q16 == NT_POLAR_I_ALPHA_Q16_DEFAULT);
	/* alpha is not a number of its own: it is the float twin's one-tick
	 * gain, 1 - exp(-(dt/1000) * stiff), folded to Q16 by truncation.
	 * Fold it here from the float model's own `stiff` and the fixed 60 Hz
	 * tick, so retuning either representation cannot leave this stale. */
	{
		nt_polar_t f;
		const float dt_ms = 1000.0f / 60.0f; /* one tick at 60 Hz */

		nt_polar_init(&f, 3, 12.0f);
		assert(m.alpha_q16 ==
		       (int32_t)((1.0f - expf(-(dt_ms / 1000.0f) * f.stiff)) *
				 65536.0f));
	}
	assert(m.snap_bam == NT_POLAR_I_SNAP_BAM_DEFAULT);
	assert(m.snap_bam == 18); /* 0.1 degree, truncated */
	assert(m.reserved == 0);
	assert(nt_polar_i_cycle(&m) == WINDOW);

	/* Opaque-word storage: the consumer overlays this type on int32_t words
	 * it already owns, so the layout must stay 8 words with word alignment
	 * (the header's _Static_asserts pin the same two facts at compile time;
	 * asserting them here means a reviewer reads them once, in a test). */
	assert(sizeof(nt_polar_i_t) == 32);
	assert(sizeof(nt_polar_i_t) % sizeof(int32_t) == 0);
	assert(NT_POLAR_I_CTX_WORDS == 8);

	/* init cannot fail, so out-of-domain configuration is clamped rather than
	 * carried into a wrap with no window or a signed overflow. */
	nt_polar_i_init(&m, 0, SPACING);
	assert(m.count == 1);
	nt_polar_i_init(&m, 99, SPACING);
	assert(m.count == NT_POLAR_I_COUNT_MAX);
	nt_polar_i_init(&m, 3, -5);
	assert(m.spacing_bam == 0);
	assert(nt_polar_i_cycle(&m) == 0);
	assert(nt_polar_i_wrap(&m, 1234) == 0); /* no window: nothing to fold */

	/* ── 2. Wrap: closed negative end, open positive end ─────────────── */
	nt_polar_i_init(&m, 3, SPACING);
	assert(nt_polar_i_wrap(&m, 0) == 0);
	assert(nt_polar_i_wrap(&m, HALF - 1) == HALF - 1); /* 3275 in */
	assert(nt_polar_i_wrap(&m, -HALF) == -HALF); /* closed: -3276 stays */
	assert(nt_polar_i_wrap(&m, -HALF - 1) == HALF - 1); /* 3275 */
	/* +half is the seam and lands on the far side: the window excludes it. */
	assert(nt_polar_i_wrap(&m, HALF) == -HALF);
	assert(nt_polar_i_wrap(&m, HALF + 1) == -HALF + 1);
	/* Whole windows fold away; a window is not a turn (6552, not 65536). */
	assert(nt_polar_i_wrap(&m, WINDOW) == 0);
	assert(nt_polar_i_wrap(&m, -WINDOW) == 0);
	assert(nt_polar_i_wrap(&m, 3 * HALF) == -HALF);
	assert(nt_polar_i_wrap(&m, NT_POLAR_I_TURN) == 16); /* 65536 - 10*6552 */
	/* An angle near INT32_MAX still folds instead of overflowing its
	 * intermediate: (2147483647 + 3276) mod 6552 - 3276 = 127. */
	assert(nt_polar_i_wrap(&m, INT32_MAX) == 127);
	assert(nt_polar_i_wrap(&m, INT32_MIN) == -128);

	/* ── 3. Step → BAM: 65536/96 = 682.67, truncated toward zero ─────── */
	nt_polar_i_init(&m, 3, SPACING);
	nt_polar_i_push_steps(&m, 1); /* +682, not +683 and not +682.67 */
	assert(m.phi_cmd == 2866);
	assert(m.sel == 0);
	nt_polar_i_init(&m, 3, SPACING);
	nt_polar_i_push_steps(&m, -1); /* symmetric: -682, not -683 */
	assert(m.phi_cmd == 1502);
	assert(m.sel == 0);
	/* Three steps wrap the command angle (2184 + 2046 = 4230 → -2320) and
	 * the selection follows it. */
	nt_polar_i_init(&m, 3, SPACING);
	nt_polar_i_push_steps(&m, 3);
	assert(m.phi_cmd == -2320);
	assert(m.sel == 2);
	nt_polar_i_init(&m, 3, SPACING);
	nt_polar_i_push_steps(&m, -3);
	assert(m.phi_cmd == 136);
	assert(m.sel == 1);
	/* A direct BAM delta is the same verb underneath. */
	nt_polar_i_init(&m, 3, SPACING);
	nt_polar_i_push(&m, 682);
	assert(m.phi_cmd == 2866);
	assert(m.sel == 0);

	/* ── 4. Reselection and its tie-breaks ──────────────────────────── */
	/* Nearest wins outright when it is nearer. */
	nt_polar_i_init(&m, 3, SPACING);
	nt_polar_i_push(&m, 800 - SPACING); /* cmd = 800 */
	assert(m.phi_cmd == 800);
	assert(m.sel == 1); /* item 1 sits at offset 0 */
	assert(nt_polar_i_nearest(&m, 800) == 1);
	/* TIE 1: exactly between item 0 (-spacing) and item 1 (0). Strict `<`
	 * keeps the LOWEST index, so the selection does not advance. */
	nt_polar_i_init(&m, 3, SPACING);
	nt_polar_i_push(&m, -1092); /* cmd = 1092, half a spacing from each */
	assert(m.phi_cmd == 1092);
	assert(m.sel == 0);
	assert(nt_polar_i_nearest(&m, 1092) == 0);
	/* One BAM further and the tie is broken the other way, so the tie-break
	 * is the only thing holding it at 0. */
	assert(nt_polar_i_nearest(&m, 1091) == 1);
	/* TIE 2: exactly between item 1 (0) and item 2 (+spacing). */
	assert(nt_polar_i_nearest(&m, -1092) == 1);
	assert(nt_polar_i_nearest(&m, -1093) == 2);
	/* The sweep either side of the window: every selection is reachable and
	 * the mapping is the wrap-aware one, not an unwrapped distance. */
	assert(nt_polar_i_nearest(&m, 3275) == 0);
	assert(nt_polar_i_nearest(&m, -3275) == 2);
	/* And the closed end of the window is itself a tie: -half is exactly
	 * between item 0 (1092 away) and item 2 (1092 away), so the lowest index
	 * wins there too. */
	assert(nt_polar_i_nearest(&m, -HALF) == 0);

	/* ── 5. Park target per selection: (1 - sel) * spacing ──────────── */
	nt_polar_i_init(&m, 3, SPACING);
	assert(m.sel == 0);
	assert(nt_polar_i_park_target(&m) == SPACING); /* item 0 parks high */
	nt_polar_i_push(&m, -1200); /* cmd = 984 → sel 1 */
	assert(m.phi_cmd == 984);
	assert(m.sel == 1);
	assert(nt_polar_i_park_target(&m) == 0); /* item 1 is already in place */
	nt_polar_i_push(&m, -3000); /* cmd = -2016 → sel 2 */
	assert(m.phi_cmd == -2016);
	assert(m.sel == 2);
	assert(nt_polar_i_park_target(&m) == -SPACING);

	/* ── 6. A full turn of the finger is not a full turn of the window ── */
	/* push_steps converts the WHOLE product, so 96 steps is exactly
	 * 96 * 65536 / 96 = 65536 BAM — a full turn, with no per-step truncation
	 * accumulating. But the window is 6552, not 65536: 65536 = 10 * 6552 +
	 * 16, so the command angle lands 16 BAM past where it started. That is the
	 * model (the labels repeat every window; there is no full turn), it is what
	 * the consumer's hashes were computed with, and it is pinned so nobody
	 * "fixes" it into a different frame. */
	nt_polar_i_init(&m, 3, SPACING);
	nt_polar_i_push_steps(&m, NT_WHEEL_RANGE);
	assert(m.phi_cmd == 2200);
	assert(m.sel == 0);

	/* ── 7. Snap is strict, exact and idempotent ────────────────────── */
	nt_polar_i_init(&m, 3, SPACING);
	m.phi = 2167; /* |delta| = 17 < 18: settles */
	assert(nt_polar_i_tick(&m, SPACING) == 1);
	assert(m.phi == SPACING); /* EXACT, not "within a band" */
	/* Idempotent: a settled phi does not creep on a further tick. */
	assert(nt_polar_i_tick(&m, SPACING) == 1);
	assert(m.phi == SPACING);
	assert(nt_polar_i_tick(&m, SPACING) == 1);
	assert(m.phi == SPACING);

	/* |delta| == snap_bam does NOT snap — one more damp step happens, and it
	 * is a damp step with the real alpha, so the value is a specific integer.
	 * Both directions, because the two are computed differently. */
	nt_polar_i_init(&m, 3, SPACING);
	m.phi = 2184 - 18; /* delta = +18 */
	assert(nt_polar_i_tick(&m, SPACING) == 0);
	assert(m.phi == 2171); /* 2166 + (18 * 20116 >> 16) = 2166 + 5 */
	nt_polar_i_init(&m, 3, SPACING);
	m.phi = 2184 + 18; /* delta = -18 */
	assert(nt_polar_i_tick(&m, SPACING) == 0);
	assert(m.phi == 2196); /* 2202 + (-18 * 20116 >> 16) = 2202 - 6 */

	/* ── 8. The damp floors a negative delta ────────────────────────── */
	/* -362088 >> 16 is -6 (floor), where / 65536 would be -5 (truncation).
	 * This single BAM is the difference between the port and a "tidier"
	 * division, so it is asserted directly. */
	assert((int32_t)(((int64_t)(-18) * 20116) >> 16) == -6);
	assert((int32_t)(((int64_t)(-18) * 20116) / 65536) == -5);
	/* A big negative delta from an off-window phi. */
	nt_polar_i_init(&m, 3, SPACING);
	m.phi = 5000;
	assert(nt_polar_i_tick(&m, SPACING) == 0);
	assert(m.phi == -2417); /* delta -2816 → -865 → 4135 → wrapped */
	nt_polar_i_init(&m, 3, SPACING);
	m.phi = 2184;
	assert(nt_polar_i_tick(&m, 5000) == 0);
	assert(m.phi == 3048); /* delta +2816 → +864 */

	/* The tick counts follow from the floor: settling UP takes one tick more
	 * than settling DOWN over the same distance, because every downward step
	 * is one BAM longer. A truncating divide would make both 14. */
	{
		int up = 0, down = 0;

		nt_polar_i_init(&m, 3, SPACING);
		m.phi = 0;
		while (!nt_polar_i_tick(&m, SPACING) && up < 1000)
			up++;
		assert(m.phi == SPACING);
		assert(up == 14);

		nt_polar_i_init(&m, 3, SPACING);
		m.phi = 0;
		while (!nt_polar_i_tick(&m, -SPACING) && down < 1000)
			down++;
		assert(m.phi == -SPACING);
		assert(down == 13);
	}

	/* ── 9. The seam, and a long loop ───────────────────────────────── */
	/* A target across the seam is approached the short way, not the long one:
	 * -3250 → +3200 is 116 BAM of travel (not 6452), and the wrap lands phi
	 * positive. */
	nt_polar_i_init(&m, 3, SPACING);
	m.phi = -3250;
	assert(nt_polar_i_tick(&m, 3200) == 0);
	assert(m.phi == 3270); /* -3250 + 116*alpha = -3250 + 356 → wrapped */

	/* 40 pushes, forward and back, from the documented start state: the
	 * command angle never leaves the window and the selection is always a
	 * real item. */
	nt_polar_i_init(&m, 3, SPACING);
	for (int i = 0; i < 40; i++) {
		nt_polar_i_push_steps(&m, (i % 3 == 0) ? -2 : 3);
		assert(m.phi_cmd >= -HALF && m.phi_cmd < HALF);
		assert(m.sel >= 0 && m.sel < m.count);
		/* The parked target is always one of the three item angles, so the
		 * settle always has somewhere exact to land. */
		assert(nt_polar_i_park_target(&m) == (1 - m.sel) * SPACING);
	}
	assert(m.sel == 2);
	assert(m.phi_cmd == -2990);
	/* And every settle from that state terminates exactly on the parked
	 * angle, sel = 2 → -2184. */
	{
		int ticks = 0;

		while (!nt_polar_i_tick(&m, nt_polar_i_park_target(&m)) &&
		       ticks < 1000)
			ticks++;
		assert(ticks < 1000);
		assert(m.phi == -SPACING);
	}

	/* The model is count-parameterised, not hardcoded to the home menu: 4
	 * items a quarter-turn apart is one window = one whole turn. */
	nt_polar_i_init(&m, 4, NT_POLAR_I_TURN / 4);
	assert(nt_polar_i_cycle(&m) == NT_POLAR_I_TURN);
	assert(nt_polar_i_nearest(&m, 4000) == 1);
	assert(nt_polar_i_nearest(&m, 12000) == 0);
	assert(nt_polar_i_nearest(&m, -12000) == 2);

	printf("  init/wrap/step/tie/park/snap/damp/seam: all exact\n");
	printf("test_polar_i ok\n");
	return 0;
}
