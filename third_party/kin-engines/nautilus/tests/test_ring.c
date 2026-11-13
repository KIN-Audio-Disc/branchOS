/* test_ring — triangular channel model + centroid decode. */
#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "nautilus/nt_ring.h"

static int approx(float a, float b, float eps)
{
	float d = a - b;
	if (d < 0.0f)
		d = -d;
	return d <= eps;
}

int main(void)
{
	/* Head quadrant reads full-scale, tail tapers linearly, else zero. */
	assert(approx(nt_ring_channel(0.0f, 45.0f, 90.0f), 1.0f, 1e-6f));
	assert(approx(nt_ring_channel(0.0f, -45.0f, 90.0f), 0.5f, 1e-6f));
	assert(approx(nt_ring_channel(0.0f, -90.0f, 90.0f), 0.0f, 1e-6f));
	assert(approx(nt_ring_channel(0.0f, 100.0f, 90.0f), 0.0f, 1e-6f));
	/*
	 * Touch at a head centre pulls toward the neighbouring tail (centroid
	 * bias — the same nonlinearity the /kin-ring lab readout shows, ~26°).
	 * The contract is bounded error plus monotonic tracking, not exactness.
	 */
	for (int k = 0; k < 4; k++) {
		float notch = (float)(k * 90);
		float ch[4];
		for (int j = 0; j < 4; j++)
			ch[j] = nt_ring_channel((float)(j * 90), notch + 45.0f, 90.0f);
		float est = -1.0f;
		float sum = nt_ring_estimate(ch, 0.0f, &est);
		assert(sum > 0.5f);
		float err = est - (notch + 45.0f);
		if (err < 0.0f)
			err = -err;
		assert(err < 30.0f);
	}
	/* Monotonic across one quadrant sweep (from t=1: t=0 sits exactly on the
	 * blunt head edge where ch3 also fires, so the seam reads 0/360). */
	float prev = -1.0f;
	for (int t = 1; t <= 90; t += 5) {
		float ch[4];
		for (int j = 0; j < 4; j++)
			ch[j] = nt_ring_channel((float)(j * 90), (float)t, 90.0f);
		float est = 0.0f;
		assert(nt_ring_estimate(ch, 0.0f, &est) > 0.0f);
		assert(est >= prev);
		prev = est;
	}
	/* No touch: zero sum, out untouched. */
	float ch0[4] = {0, 0, 0, 0};
	float est = 123.0f;
	assert(nt_ring_estimate(ch0, 0.0f, &est) == 0.0f);
	assert(est == 123.0f);
	printf("test_ring ok\n");
	return 0;
}
