/*
 * scroll-superlinear — the response is SUPER-linear, i.e. quadratic in the
 * finger's velocity, not merely faster than a linear one.
 *
 * WHAT IS BEING MEASURED, AND WHY IT NEEDS care. Velocity is a rate: at a fixed
 * tick, a finger moving twice as fast also moves twice as many grid steps per
 * push. So the module's output per push has TWO velocity-dependent factors —
 * `steps` (the finger) and `gain` (the ladder) — and the claim in
 * docs/NT_SCROLL.md §0 is about their product:
 *
 *     content per tick  ~  v * gain(v)  ~  v * v        (gain doubles with v)
 *
 * A gate that held `steps` fixed and only swept `vel_pm` would measure the
 * gain ladder alone (linear in v) and would be asserting the wrong claim. So
 * every measurement here pushes `steps` proportional to the velocity, which is
 * what a finger at 60 Hz actually does.
 *
 * THE THREE ASSERTIONS, in increasing strength:
 *   1. MORE: f is strictly increasing in v (the weak claim nobody disputes);
 *   2. AT LEAST TRIPLES: f(2v) >= 3 f(v) at every rung of the ladder. A linear
 *      module gives exactly 2x here, so this line alone turns the gate red for
 *      `gain = 1` or for `out = steps * k`;
 *   3. THE SECOND DIFFERENCE, normalised. With geometric spacing the discrete
 *      second difference f(4v) - 2 f(2v) + f(v) is > 0 for ANY increasing
 *      function, so the raw sign proves nothing; the discriminator is the
 *      MAGNITUDE, compared against the linear model's own value of the same
 *      expression, which is exactly f(v). We assert
 *      f(4v) - 2 f(2v) + f(v) >= 3 f(v): the curvature is at least as large as
 *      the value it is curving away from, which a linear response never is.
 *      (A quadratic gives exactly 9 f(v).)
 *
 * Both models are gated: CONTINUOUS changes the gain SHAPE inside a gear, not
 * the velocity response, and a reader is entitled to see that asserted rather
 * than asserted-by-comment.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "nautilus/nt_scroll.h"

#include "nt_scroll_util.h"

#define DIVISOR 1 /* items == steps * gain, so the two factors are visible */

/* One measurement: settle at `vel_pm`, then measure the items a push of
 * `vel_pm / 4` steps moves. steps and velocity move together, as they do on a
 * fixed tick. */
static int f_at(nt_scroll_t *s, int32_t vel_pm)
{
	return sc_items_at(s, vel_pm / 4, vel_pm, 0);
}

static void run_model(int model, const char *name)
{
	nt_scroll_t s;
	int f[6]; /* v_pm = 8, 16, 32, 64, 128 by index 0..4 */
	static const int32_t vpm[] = { 8, 16, 32, 64, 128 };

	printf("  %s model (divisor 1):\n", name);
	for (int i = 0; i < 5; i++) {
		nt_scroll_init(&s, DIVISOR, model);
		f[i] = f_at(&s, vpm[i]);
		SC_CHECK(f[i] > 0);
		if (i > 0) {
			/* MORE, and at least TRIPLES. */
			SC_CHECK(f[i] > f[i - 1]);
			SC_CHECK(f[i] >= 3 * f[i - 1]);
			/* The ratio is what a linear response cannot produce. */
			SC_CHECK(f[i] / f[i - 1] > 2);
			printf("    v_pm %3d: %2d step(s) -> %4d item(s) "
			       "(x%d of the previous rung)\n",
			       (int)vpm[i], (int)(vpm[i] / 4), f[i],
			       f[i] / f[i - 1]);
		} else {
			printf("    v_pm %3d: %2d step(s) -> %4d item(s)\n",
			       (int)vpm[0], (int)(vpm[0] / 4), f[0]);
		}
	}

	/* THE SECOND DIFFERENCE, normalised against the linear baseline. */
	for (int i = 0; i + 2 < 5; i++) {
		const int second = f[i + 2] - 2 * f[i + 1] + f[i];

		printf("    second difference at v_pm %d: %d "
		       "(linear model would give %d)\n",
		       (int)vpm[i], second, f[i]);
		SC_CHECK(second >= 3 * f[i]);
		SC_CHECK(second > f[i]); /* strictly beyond linear */
	}

	/* The linear model this gate rejects, computed in the test, so the
	 * transcript carries the contrast rather than the claim. */
	for (int i = 0; i < 5; i++) {
		const int linear = (int)vpm[i] / 4; /* gain 1 forever */

		SC_CHECK(linear < f[i] || i == 0);
	}
	printf("    (a gain-free module would move %d %d %d %d %d item(s) — "
	       "each doubling exactly 2x, second difference 0 after "
	       "normalisation)\n",
	       (int)vpm[0] / 4, (int)vpm[1] / 4, (int)vpm[2] / 4,
	       (int)vpm[3] / 4, (int)vpm[4] / 4);
}

int main(void)
{
	printf("scroll-superlinear:\n");
	run_model(NT_SCROLL_MODEL_STAGES, "STAGES");
	run_model(NT_SCROLL_MODEL_CONTINUOUS, "CONTINUOUS");
	printf("scroll-superlinear ok (%lu assertions live)\n", g_checks);
	return 0;
}
