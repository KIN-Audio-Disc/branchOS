/* test_polar — detent loop, targets, damped settle. */
#include <assert.h>
#include <stdio.h>

#include "nautilus/nt_polar.h"

static int approx(float a, float b, float eps)
{
	float d = a - b;
	if (d < 0.0f)
		d = -d;
	return d <= eps;
}

int main(void)
{
	nt_polar_t m;
	nt_polar_init(&m, 3, 12.0f);
	assert(approx(nt_polar_cycle(&m), 36.0f, 1e-6f));
	assert(approx(m.phi_cmd, 12.0f, 1e-6f));
	assert(approx(m.phi, 12.0f, 1e-6f));
	assert(m.sel == 0);
	/* Wrap stays in one window: no full turns, ever. */
	assert(approx(nt_polar_wrap_cycle(&m, 30.0f), -6.0f, 1e-4f));
	assert(approx(nt_polar_wrap_cycle(&m, -30.0f), 6.0f, 1e-4f));
	/* Copy ids repeat 1-2-3. */
	assert(nt_polar_copy_id(&m, 0) == 0);
	assert(nt_polar_copy_id(&m, 3) == 0);
	assert(nt_polar_copy_id(&m, -1) == 2);
	assert(nt_polar_copy_id(&m, 5) == 2);
	/* Parked start: copy 0 sits in the slot, park target is exact. */
	assert(nt_polar_nearest(&m, m.phi_cmd) == 0);
	assert(approx(nt_polar_park_target(&m), 12.0f, 1e-4f));
	/* Push across the loop seam stays in-window with a valid selection. */
	for (int i = 0; i < 40; i++)
		nt_polar_push(&m, 2.0f);
	assert(m.phi_cmd >= -18.0f && m.phi_cmd <= 18.0f);
	assert(m.sel >= 0 && m.sel < 3);
	/* Track target follows the finger with no seam jump. */
	nt_polar_init(&m, 3, 12.0f);
	nt_polar_push(&m, -30.0f); /* cmd wraps 12 -> -18 */
	assert(approx(m.phi_cmd, -18.0f, 1e-4f));
	float tt = nt_polar_track_target(&m);
	assert(tt >= m.phi - 18.0f && tt <= m.phi + 18.0f);
	/* Settle: an 18deg hop parks exactly within ~30 frames at 60Hz. */
	nt_polar_init(&m, 3, 12.0f);
	nt_polar_push(&m, 18.0f); /* cmd 12 -> -6 (wrapped), sel moves on */
	float pt = nt_polar_park_target(&m);
	int settled = 0;
	for (int i = 0; i < 60; i++) {
		if (nt_polar_step(&m, pt, 16.7f)) {
			settled = 1;
			break;
		}
	}
	assert(settled);
	assert(m.phi >= -18.0f && m.phi <= 18.0f);
	/* Step is exact on arrival, never asymptotically late. */
	assert(approx(m.phi, pt, 0.11f));
	printf("test_polar ok\n");
	return 0;
}
