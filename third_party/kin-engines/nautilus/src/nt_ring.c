#include "nautilus/nt_ring.h"

#include <math.h>

static float wrap180(float d)
{
	while (d > 180.0f)
		d -= 360.0f;
	while (d <= -180.0f)
		d += 360.0f;
	return d;
}

float nt_ring_channel(float notch_deg, float theta_deg, float sweep_deg)
{
	float d = wrap180(theta_deg - notch_deg);
	if (d >= 0.0f && d <= 90.0f)
		return 1.0f;
	if (d < 0.0f && d >= -sweep_deg)
		return 1.0f + d / sweep_deg;
	return 0.0f;
}

float nt_ring_estimate(const float ch[4], float rot_deg, float *out_deg)
{
	float x = 0.0f, y = 0.0f, sum = 0.0f;
	for (int k = 0; k < 4; k++) {
		float h = (rot_deg + (float)(k * 90) + 45.0f) * (float)M_PI / 180.0f;
		x += ch[k] * cosf(h);
		y += ch[k] * sinf(h);
		sum += ch[k];
	}
	if (sum < 1e-6f)
		return 0.0f;
	float a = atan2f(y, x) * 180.0f / (float)M_PI;
	if (a < 0.0f)
		a += 360.0f;
	*out_deg = a;
	return sum;
}
