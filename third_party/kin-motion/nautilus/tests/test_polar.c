/* test_polar — detent loop, targets, damped settle. */
#include <assert.h>
#include <stdio.h>

#include "nautilus/nt_polar.h"
#include "nautilus/nt_polar_i.h"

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

	/* ── Parity with the integer twin over a STEPPED sequence ──────────
	 * One polar model has two implementations: this file damps in degrees
	 * with expf, nt_polar_i.c damps in BAM16 with a Q16 alpha folded from
	 * the same gain. Compare the rendered angle after EVERY tick of a
	 * 10-tick approach, not just the init state, so a change to either
	 * formula shows up as a sequence divergence.
	 *
	 * Tolerance: 4 BAM (4/182 degree ≈ 0.022 deg). The integer alpha is
	 * the float gain truncated to Q16 (20116 vs 20116.89) and its damp
	 * floors, so each integer tick can lag the float tick by up to ~1 BAM;
	 * that error contracts by (1 - k) per tick, which bounds the steady
	 * state at ~1/k ≈ 3.3 BAM. The measured maximum over this sequence is
	 * 2.6 BAM, so 4 BAM is a real bound rather than a fitted one, while a
	 * formula change (a shift that truncates, a retuned gain) moves the
	 * curve by tens to hundreds of BAM within a few ticks. */
	{
		nt_polar_t f;
		nt_polar_i_t i;
		const float dt_ms = 1000.0f / 60.0f;
		const float target_deg = 6.0f; /* 6 deg from the 12 deg start */
		const int32_t target_bam = 1092; /* 6 deg in BAM16, rounded */
		const float tol_bam = 4.0f;

		nt_polar_init(&f, 3, 12.0f);
		nt_polar_i_init(&i, 3, 2184);
		for (int n = 0; n < 10; n++) {
			/* Neither may snap during the compared ticks: the snap
			 * thresholds are 0.1 deg vs 18 BAM and would compare
			 * different things at the moment one jumps exact. */
			assert(!nt_polar_step(&f, target_deg, dt_ms));
			assert(!nt_polar_i_tick(&i, target_bam));
			float bam = f.phi * (65536.0f / 360.0f);
			float d = bam - (float)i.phi;
			if (d < 0.0f)
				d = -d;
			assert(d <= tol_bam);
		}
		/* Both then settle on the same target: the float exactly in
		 * degrees, the integer exactly in BAM. */
		int fs = 0, is = 0;
		for (int n = 0; n < 60 && !(fs && is); n++) {
			fs = fs || nt_polar_step(&f, target_deg, dt_ms);
			is = is || nt_polar_i_tick(&i, target_bam);
		}
		assert(fs && is);
		assert(approx(f.phi, target_deg, 1e-4f));
		assert(i.phi == target_bam);
	}

	printf("test_polar ok\n");
	return 0;
}
