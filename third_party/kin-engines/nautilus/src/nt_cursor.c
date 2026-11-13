#include "nautilus/nt_cursor.h"

void nt_cursor_init(nt_cursor_t *c)
{
	c->raw = 0;
	c->ready = 0;
	c->frac = 0.0f;
}

int nt_cursor_push_px(nt_cursor_t *c, float dx_px)
{
	c->frac += dx_px / NT_WHEEL_PX_PER_STEP;
	int steps = (int)c->frac; /* truncates toward zero, like the web rig */
	if (steps == 0)
		return 0;
	c->frac -= (float)steps;
	int cur = (c->raw + steps) % NT_WHEEL_RANGE;
	if (cur < 0)
		cur += NT_WHEEL_RANGE;
	if (!c->ready) {
		c->raw = cur;
		c->ready = 1;
		return 0;
	}
	/* Shortest-path unwrap on the circular grid. */
	int d = cur - c->raw;
	const int half = NT_WHEEL_RANGE / 2;
	while (d > half)
		d -= NT_WHEEL_RANGE;
	while (d < -half)
		d += NT_WHEEL_RANGE;
	c->raw = cur;
	return d;
}

int nt_cursor_position(const nt_cursor_t *c)
{
	return c->raw;
}

int nt_cursor_push_steps(nt_cursor_t *c, int steps)
{
	/* One step is one detent; 8.0f px per step is a power of two, so this
	 * is an exact conversion, not a float round-trip. */
	return nt_cursor_push_px(c, (float)steps * NT_WHEEL_PX_PER_STEP);
}
