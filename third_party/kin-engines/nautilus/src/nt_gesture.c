/*
 * nt_gesture.c — tap / long-press / drag / flick, integer only.
 *
 * One state machine, four states, no heap, no file-scope mutable state and
 * integer arithmetic throughout. The contract (input sample, tick units,
 * event fields) is in nt_gesture.h; the reasoning is in
 * docs/NAUTILUS_ARCHITECTURE.md decisions 9-13.
 *
 * Exit order inside every state: a sample that is not valid freezes the
 * machine (it neither advances time nor fabricates a release); then a release;
 * then motion, *before* time. Motion-first is what makes a tick that both
 * crosses slop and reaches the hold threshold a DRAG and never a LONG_PRESS.
 *
 * A release sample's dsteps is ignored: motion must be reported on a down
 * sample. A host that coalesces the last move and the release into one
 * down=0 sample loses that motion, which is documented in the header.
 */

#include "nautilus/nt_gesture.h"

/* ── Saturating integer helpers ───────────────────────────────────────── */

static int16_t sat_add_i16(int16_t a, int16_t b)
{
	int32_t s = (int32_t)a + (int32_t)b;

	if (s > INT16_MAX)
		return INT16_MAX;
	if (s < INT16_MIN)
		return INT16_MIN;
	return (int16_t)s;
}

static uint16_t sat_add_u16(uint16_t a, uint16_t b)
{
	uint32_t s = (uint32_t)a + (uint32_t)b;

	if (s > UINT16_MAX)
		return (uint16_t)UINT16_MAX;
	return (uint16_t)s;
}

/* Values here are bounded by NT_GESTURE_FLICK_WINDOW * MAX_DSTEPS, so a
 * 32-bit negation cannot overflow. */
static int32_t abs_i32(int32_t v)
{
	return v < 0 ? -v : v;
}

/*
 * Clamp a per-tick delta to half a turn. Beyond that the direction on a
 * circular grid is ambiguous and the caller's seam fold has failed; clamping
 * is a defence, not a fix (see the header).
 */
static int16_t clamp_dsteps(int16_t raw)
{
	if (raw > NT_GESTURE_MAX_DSTEPS)
		return (int16_t)NT_GESTURE_MAX_DSTEPS;
	if (raw < -NT_GESTURE_MAX_DSTEPS)
		return (int16_t)-NT_GESTURE_MAX_DSTEPS;
	return raw;
}

/* ── Flick history: a fixed ring of (delta, ticks) press samples ──────── */

static void hist_clear(nt_gesture_t *g)
{
	for (uint8_t i = 0; i < NT_GESTURE_FLICK_WINDOW; i++) {
		g->hist_d[i] = 0;
		g->hist_dt[i] = 0;
	}
	g->hist_count = 0;
	g->hist_pos = 0;
}

static void hist_push(nt_gesture_t *g, int16_t d, uint16_t dt)
{
	g->hist_d[g->hist_pos] = (int8_t)d; /* |d| <= 48 fits int8 */
	g->hist_dt[g->hist_pos] = (uint8_t)(dt > 255u ? 255u : dt);
	g->hist_pos++;
	if (g->hist_pos >= NT_GESTURE_FLICK_WINDOW)
		g->hist_pos = 0;
	if (g->hist_count < NT_GESTURE_FLICK_WINDOW)
		g->hist_count++;
}

/*
 * The release velocity test, in exact integer arithmetic:
 *
 *   |sum_d| * NT_GESTURE_FLICK_WINDOW >= flick_min_steps * sum_dt
 *
 * Equivalent to |sum_d| / sum_dt >= flick_min_steps / WINDOW, i.e. the mean
 * velocity over the window clears the threshold, with no division. Requiring
 * two samples keeps a one-sample release from being called a flick on a
 * single quantisation step.
 */
static int flick_fires(const nt_gesture_t *g, int32_t sum_d, int32_t sum_dt)
{
	if (g->flick_min_steps == 0u) /* 0 = FLICK disabled */
		return 0;
	if (g->hist_count < 2u)
		return 0;
	if (sum_dt <= 0)
		return 0;
	return abs_i32(sum_d) * (int32_t)NT_GESTURE_FLICK_WINDOW >=
	       (int32_t)g->flick_min_steps * sum_dt;
}

static void event_clear(nt_gesture_event_t *ev)
{
	ev->type = NT_GESTURE_NONE;
	ev->reserved = 0;
	ev->dsteps = 0;
	ev->total_steps = 0;
	ev->window_ticks = 0;
	ev->held_ticks = 0;
}

/* ── Public API ───────────────────────────────────────────────────────── */

void nt_gesture_reset(nt_gesture_t *g)
{
	g->state = NT_GESTURE_STATE_IDLE;
	g->reserved = 0;
	g->held_ticks = 0;
	g->total_steps = 0;
	hist_clear(g);
}

void nt_gesture_init(nt_gesture_t *g)
{
	g->hold_ticks = NT_GESTURE_DEFAULT_HOLD_TICKS;
	g->slop_steps = NT_GESTURE_DEFAULT_SLOP_STEPS;
	g->flick_min_steps = NT_GESTURE_DEFAULT_FLICK_MIN_STEPS;
	nt_gesture_reset(g);
}

nt_gesture_state_t nt_gesture_state(const nt_gesture_t *g)
{
	return (nt_gesture_state_t)g->state;
}

nt_gesture_event_t nt_gesture_tick(nt_gesture_t *g,
				   const nt_gesture_sample_t *s,
				   uint16_t dt_ticks)
{
	nt_gesture_event_t ev;
	const uint16_t dt = (dt_ticks == 0u) ? 1u : dt_ticks;

	event_clear(&ev);

	/* A transport gap freezes the machine: no time, no state change, no
	 * phantom release and no phantom hold. */
	if (!s->valid)
		return ev;

	switch (g->state) {
	case NT_GESTURE_STATE_IDLE:
		if (!s->down)
			return ev;
		/* Rising edge: the press anchors here, so the sample's dsteps is
		 * ignored and the window opens with a zero-delta entry that still
		 * carries its dt (see the header's anchor-dilution note). */
		g->held_ticks = dt;
		g->total_steps = 0;
		hist_clear(g);
		hist_push(g, 0, dt);
		g->state = NT_GESTURE_STATE_PRESS;
		/* A first sample already at the threshold (a coalesced 30-tick
		 * sample) holds long enough: fire now rather than next tick. */
		if (g->held_ticks >= g->hold_ticks) {
			g->state = NT_GESTURE_STATE_LONG_PRESS;
			ev.type = NT_GESTURE_LONG_PRESS;
			ev.total_steps = g->total_steps;
			ev.held_ticks = g->held_ticks;
		}
		return ev;

	case NT_GESTURE_STATE_PRESS:
		if (!s->down) {
			g->state = NT_GESTURE_STATE_IDLE;
			ev.type = NT_GESTURE_TAP;
			ev.total_steps = g->total_steps;
			ev.held_ticks = g->held_ticks;
			return ev;
		}
		{
			const int16_t d = clamp_dsteps(s->dsteps);

			g->total_steps = sat_add_i16(g->total_steps, d);
			g->held_ticks = sat_add_u16(g->held_ticks, dt);
			hist_push(g, d, dt);
			/* Motion first, then time: a tick that crosses slop is a DRAG
			 * even if it also reaches the hold threshold. */
			if (abs_i32(g->total_steps) > (int32_t)g->slop_steps) {
				g->state = NT_GESTURE_STATE_DRAG;
				ev.type = NT_GESTURE_DRAG;
				ev.dsteps = d;
				ev.total_steps = g->total_steps;
				ev.held_ticks = g->held_ticks;
			} else if (g->held_ticks >= g->hold_ticks) {
				/* The boundary is `>=`, not `>`: hold_ticks = 30 fires on
				 * the 30th held tick, i.e. at exactly 500 ms. Do not copy
				 * the `> threshold` comparison found elsewhere in the
				 * input stack — it is one tick late. Once DRAG exists it
				 * can never come back here, so a moving press never
				 * long-presses. */
				g->state = NT_GESTURE_STATE_LONG_PRESS;
				ev.type = NT_GESTURE_LONG_PRESS;
				ev.total_steps = g->total_steps;
				ev.held_ticks = g->held_ticks;
			}
		}
		return ev;

	case NT_GESTURE_STATE_DRAG:
		if (!s->down) {
			int32_t sum_d = 0;
			int32_t sum_dt = 0;

			g->state = NT_GESTURE_STATE_IDLE;
			for (uint8_t i = 0; i < g->hist_count; i++) {
				sum_d += g->hist_d[i];
				sum_dt += g->hist_dt[i];
			}
			ev.total_steps = g->total_steps;
			ev.held_ticks = g->held_ticks;
			if (flick_fires(g, sum_d, sum_dt)) {
				ev.type = NT_GESTURE_FLICK;
				ev.dsteps = (int16_t)sum_d; /* |sum_d| <= 6 * 48 */
				ev.window_ticks = (uint16_t)sum_dt;
			} else {
				ev.type = NT_GESTURE_DRAG_END;
			}
			return ev;
		}
		{
			const int16_t d = clamp_dsteps(s->dsteps);

			g->total_steps = sat_add_i16(g->total_steps, d);
			g->held_ticks = sat_add_u16(g->held_ticks, dt);
			hist_push(g, d, dt);
			/* A motionless down tick emits nothing but must still occupy
			 * the window, so a stopped finger kills a pending flick. */
			if (d != 0) {
				ev.type = NT_GESTURE_DRAG;
				ev.dsteps = d;
				ev.total_steps = g->total_steps;
				ev.held_ticks = g->held_ticks;
			}
		}
		return ev;

	case NT_GESTURE_STATE_LONG_PRESS:
	default:
		if (!s->down) {
			g->state = NT_GESTURE_STATE_IDLE;
			return ev;
		}
		/* Latched until release: LONG_PRESS fires once, and movement after
		 * it produces no DRAG and no FLICK. Time still advances so the
		 * release can report a truthful total. */
		g->held_ticks = sat_add_u16(g->held_ticks, dt);
		return ev;
	}
}
