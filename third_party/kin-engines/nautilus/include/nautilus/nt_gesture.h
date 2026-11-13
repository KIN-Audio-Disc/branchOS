#pragma once

/*
 * nt_gesture.h — tap / long-press / drag / flick classification for the
 * 96-grid Touch Ring.
 *
 * WHAT THIS OBSERVES. Not a 2-D touch point: the ring is a single-contact
 * circular slider, so there is no x/y and no second contact. The host input
 * shim owns the 0°/360° seam and already produces signed, unwrapped wheel
 * deltas in 96 steps per turn. This module consumes exactly that stream: one
 * sample per logical tick, carrying the delta since the previous tick and the
 * contact bit. It never re-reads a raw sample, never unwraps a seam, and
 * never converts pixels or degrees.
 *
 * WHY NOT THE CURSOR / RING / POLAR STATE. None of the existing models
 * carries the press lifecycle (down/up) that tap and long-press are defined
 * by; the cursor is a pixel-fed scroll model that gates its first step; and
 * the polar menu is a consumer of touch motion, not an input to it. Attaching
 * the recognizer to any of them would duplicate it per surface and break the
 * module seam in README.md ("touch decode does not know about menus").
 *
 * TIME IS TICKS. Every call advances the machine by dt_ticks logical ticks.
 * AGENTS.md §2 fixes the tick at 60 Hz, so the defaults are expressed in
 * ticks: 30 ticks is 500 ms. There is no wall clock and no milliseconds in
 * this API; a port that changes the tick rate must retune, deliberately.
 *
 * INTEGER ONLY. Every quantity on this path is an integer: no libm, no heap,
 * no globals, and no fractional type anywhere in nt_gesture.c or this header
 * (grep-checkable, and test_gesture_no_alloc gates the heap half at runtime).
 * The module therefore does not depend on the numeric-representation decision
 * that still governs ring decode and polar settle (README.md, "Open
 * decision").
 *
 * ONE CONTACT. A context tracks one contact. Routing contacts is the host's
 * job; the ring has one today. Two contexts are independent and may be
 * interleaved in one process.
 */

#include <stdint.h>

#include "nt_cursor.h" /* NT_WHEEL_RANGE: the shared 96-steps-per-turn grid */

/* Flick velocity window, in press samples: 6 ticks = 100 ms at 60 Hz. */
#define NT_GESTURE_FLICK_WINDOW 6

/*
 * A per-tick delta beyond half a turn is direction-ambiguous on a circular
 * grid. The host owns the seam fold; this clamp is the defence against a
 * seam-unaware caller fabricating a flick.
 */
#define NT_GESTURE_MAX_DSTEPS (NT_WHEEL_RANGE / 2)

/*
 * Default a press duration of 30 ticks = 500 ms, the platform's long-press
 * spec. The boundary is `held_ticks >= hold_ticks`, i.e. the 30th held tick
 * fires LONG_PRESS exactly on 500 ms, not one tick later.
 */
#define NT_GESTURE_DEFAULT_HOLD_TICKS 30u
#define NT_GESTURE_DEFAULT_SLOP_STEPS 2

/*
 * SHIPPED DISABLED. FLICK is fully implemented and covered by the test
 * suite, but its threshold is a UX policy, not a derivation, and the owner
 * has not supplied a number yet (docs/GYRFALCON_NAUTILUS.md O-N2: "flick
 * thresholds: named tunables, default off; owner supplies numbers"). So the
 * default is 0, which is the disable sentinel: releases emit DRAG_END and
 * never FLICK. A caller that has signed off on a number assigns
 * flick_min_steps explicitly (see the tunable comment on nt_gesture_t);
 * the tuning table in README.md documents 8 over the 6-tick window (300
 * degrees/s at 60 Hz) as the proposed value, not as the shipped one.
 */
#define NT_GESTURE_DEFAULT_FLICK_MIN_STEPS 0

typedef enum {
	NT_GESTURE_NONE = 0,	/* no event this tick; the zero value */
	NT_GESTURE_TAP = 1,	/* press released before hold_ticks, within slop */
	NT_GESTURE_LONG_PRESS = 2,	/* hold_ticks reached while still down */
	NT_GESTURE_DRAG = 3,	/* motion while down, past slop */
	NT_GESTURE_DRAG_END = 4,	/* release after a drag, not a flick */
	NT_GESTURE_FLICK = 5	/* release after a drag, velocity over threshold */
} nt_gesture_type_t;

typedef enum {
	NT_GESTURE_STATE_IDLE = 0,
	NT_GESTURE_STATE_PRESS = 1,	/* down, within slop, before hold */
	NT_GESTURE_STATE_DRAG = 2,	/* down, slop exceeded */
	NT_GESTURE_STATE_LONG_PRESS = 3	/* hold fired; latched until release */
} nt_gesture_state_t;

/*
 * One tick's transport sample.
 *
 *   dsteps — signed, host-unwrapped wheel steps since the previous tick.
 *            Meaningful only when valid && down; on the rising edge it is
 *            ignored (the press anchors at that point). Values outside
 *            ±NT_GESTURE_MAX_DSTEPS are clamped.
 *   down   — 1 while the ring reports contact.
 *   valid  — 0 when no sample was read this tick. The machine holds state and
 *            does not advance gesture time, so a bus gap can neither
 *            fabricate a release nor a long-press. On resync, call
 *            nt_gesture_reset().
 */
typedef struct {
	int16_t dsteps;
	uint8_t down;
	uint8_t valid;
} nt_gesture_sample_t;

/*
 * One gesture edge. NT_GESTURE_NONE is the zero value, so a zeroed event is
 * a valid "nothing happened".
 *
 *   dsteps        DRAG: this sample's clamped delta.
 *                 FLICK: signed sum over the velocity window.
 *                 TAP / LONG_PRESS / DRAG_END: 0.
 *   total_steps   Net signed displacement since the press anchored,
 *                 saturating at INT16_MIN/INT16_MAX.
 *   window_ticks  FLICK: number of ticks the velocity window covers
 *                 (sum of the stored per-sample dt); 0 otherwise.
 *   held_ticks    Ticks held at the moment of the event, saturating.
 *
 * Events classify; they do not replay motion. The caller already owns the
 * per-tick deltas and must not apply DRAG/FLICK dsteps as a second copy.
 */
typedef struct {
	uint8_t type;		/* nt_gesture_type_t */
	uint8_t reserved;	/* always 0 */
	int16_t dsteps;
	int16_t total_steps;
	uint16_t window_ticks;
	uint16_t held_ticks;
} nt_gesture_event_t;

/*
 * Caller-owned state and tuning. 26 bytes on the tested ABIs.
 *
 * Tunables are set by nt_gesture_init() and may be assigned between ticks.
 * Set them before a press; changing them mid-press is allowed but the next
 * tick sees the new value.
 *
 *   hold_ticks      Press duration at which LONG_PRESS fires, in 60 Hz ticks.
 *                   30 = 500 ms. The comparison is `held >= hold_ticks`: a
 *                   release before it is a TAP, and the 30th held tick fires.
 *   slop_steps      Tap tolerance / drag threshold, in 96-grid steps. A press
 *                   whose net displacement exceeds it becomes a DRAG and can
 *                   never become a LONG_PRESS. 2 steps = 7.5 degrees.
 *   flick_min_steps Minimum motion over NT_GESTURE_FLICK_WINDOW ticks.
 *                   PROPOSED 8 over 6 ticks = 1.33 steps/tick = 300
 *                   degrees/s at 60 Hz. SHIPPED 0 = FLICK disabled
 *                   (releases emit DRAG_END). See the default's comment.
 *
 * A release is a FLICK iff flick_min_steps != 0, at least two press samples
 * exist, and
 *     |sum_d| * NT_GESTURE_FLICK_WINDOW >= flick_min_steps * sum_dt
 * where sum_d is the signed window sum and sum_dt the ticks it covers. This
 * is exact integer arithmetic: no division and no fractional step.
 *
 * Flick history is a fixed ring of NT_GESTURE_FLICK_WINDOW press samples.
 * Each sample stores the clamped delta (int8: ±48 fits) and the ticks it
 * covered (uint8, saturated at 255). RAM: 12 bytes. No heap. The rising-edge
 * sample is in the window with d = 0, so its dt dilutes the first-sample
 * velocity slightly — conservative, and pinned by test_gesture.
 */
typedef struct {
	uint8_t state;		/* nt_gesture_state_t */
	uint8_t hist_count;	/* 0..NT_GESTURE_FLICK_WINDOW */
	uint8_t hist_pos;	/* next history slot */
	uint8_t reserved;	/* always 0 */
	uint16_t held_ticks;
	int16_t total_steps;
	int8_t hist_d[NT_GESTURE_FLICK_WINDOW];
	uint8_t hist_dt[NT_GESTURE_FLICK_WINDOW];
	uint16_t hold_ticks;
	uint16_t slop_steps;
	uint16_t flick_min_steps;
} nt_gesture_t;

/*
 * Initialise state and tunables to the defaults above. The context is IDLE.
 */
void nt_gesture_init(nt_gesture_t *g);

/*
 * Abandon any in-flight gesture and return to IDLE, preserving the three
 * tunables. Emits no event: the caller initiated the reset. Use on transport
 * resync; use nt_gesture_init() to restore defaults too.
 */
void nt_gesture_reset(nt_gesture_t *g);

/* Current state (IDLE / PRESS / DRAG / LONG_PRESS). */
nt_gesture_state_t nt_gesture_state(const nt_gesture_t *g);

/*
 * Advance one transport sample by dt_ticks logical ticks (normally 1; a
 * 30 Hz host passes 2, or calls twice). dt_ticks == 0 is treated as 1.
 * valid == 0 freezes the machine and ignores dt_ticks.
 *
 * Returns the event produced by this sample, at most one per call.
 * NT_GESTURE_NONE means no event. Call once per tick, not once per event.
 */
nt_gesture_event_t nt_gesture_tick(nt_gesture_t *g,
				   const nt_gesture_sample_t *s,
				   uint16_t dt_ticks);

/* ABI/RAM tripwires. Actual sizes on the host: 26 bytes, 10 bytes, 4 bytes. */
_Static_assert(sizeof(nt_gesture_t) <= 32,
	       "nt_gesture_t must stay within the 32-byte gesture budget");
_Static_assert(sizeof(nt_gesture_event_t) <= 12,
	       "nt_gesture_event_t must stay within the 12-byte event budget");
_Static_assert(sizeof(nt_gesture_sample_t) <= 4,
	       "nt_gesture_sample_t must stay within 4 bytes");
