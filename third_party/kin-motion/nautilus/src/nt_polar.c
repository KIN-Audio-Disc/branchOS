#include "nautilus/nt_polar.h"

#include <math.h>

void nt_polar_init(nt_polar_t *m, int count, float spacing_deg)
{
	m->count = count;
	m->spacing_deg = spacing_deg;
	m->phi_cmd = spacing_deg;
	m->phi = spacing_deg;
	m->sel = 0;
	m->gain_wheel = 0.04f;
	m->gain_drag = 0.06f;
	m->stiff = 22.0f;
	m->settle_deg = 0.1f;
}

float nt_polar_cycle(const nt_polar_t *m)
{
	return (float)m->count * m->spacing_deg;
}

float nt_polar_wrap_cycle(const nt_polar_t *m, float phi)
{
	float c = nt_polar_cycle(m);
	float w = phi + c * 0.5f;
	while (w < 0.0f)
		w += c;
	while (w >= c)
		w -= c;
	return w - c * 0.5f;
}

int nt_polar_copy_id(const nt_polar_t *m, int copy)
{
	int id = copy % m->count;
	if (id < 0)
		id += m->count;
	return id;
}

float nt_polar_screen(const nt_polar_t *m, int copy, float phi_deg, float base_deg)
{
	return base_deg + (float)copy * m->spacing_deg + phi_deg;
}

int nt_polar_nearest(const nt_polar_t *m, float phi_deg)
{
	/* Screen offset of copy i from the slot: with base ≡ rho − spacing
	 * (the rig convention) the anchor cancels, leaving (i−1)·sp + phi. */
	int best = 0;
	float best_dist = 1e30f;
	for (int i = -2; i <= m->count + 2; i++) {
		float d = (float)(i - 1) * m->spacing_deg + phi_deg;
		if (d < 0.0f)
			d = -d;
		if (d < best_dist) {
			best_dist = d;
			best = i;
		}
	}
	return best;
}

void nt_polar_push(nt_polar_t *m, float delta_deg)
{
	m->phi_cmd = nt_polar_wrap_cycle(m, m->phi_cmd + delta_deg);
	m->sel = nt_polar_copy_id(m, nt_polar_nearest(m, m->phi_cmd));
}

float nt_polar_track_target(const nt_polar_t *m)
{
	return m->phi + nt_polar_wrap_cycle(m, m->phi_cmd - m->phi);
}

float nt_polar_park_target(const nt_polar_t *m)
{
	int copy = nt_polar_nearest(m, m->phi_cmd);
	float t = m->spacing_deg * (1.0f - (float)copy);
	return m->phi + nt_polar_wrap_cycle(m, t - m->phi);
}

int nt_polar_step(nt_polar_t *m, float target, float dt_ms)
{
	if (dt_ms < 0.0f)
		dt_ms = 0.0f;
	if (dt_ms > 50.0f)
		dt_ms = 50.0f;
	float c = nt_polar_cycle(m);
	float t = target;
	while (t - m->phi > c * 0.5f)
		t -= c;
	while (t - m->phi < -c * 0.5f)
		t += c;
	float k = 1.0f - expf(-(dt_ms / 1000.0f) * m->stiff);
	m->phi = nt_polar_wrap_cycle(m, m->phi + (t - m->phi) * k);
	float d = t - m->phi;
	if (d < 0.0f)
		d = -d;
	if (d < m->settle_deg) {
		m->phi = nt_polar_wrap_cycle(m, t);
		return 1;
	}
	return 0;
}
