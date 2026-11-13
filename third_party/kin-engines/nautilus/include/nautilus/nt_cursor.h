#pragma once

/*
 * nt_cursor.h — 96-grid wheel cursor with seam unwrap.
 *
 * Scroll pixels and ring-drag arc pixels both feed nt_cursor_push_px; the
 * cursor is the single source of truth for artwork rotation AND firmware
 * input (mirrors lk_wheel_cursor on the LeafOS side and WheelCursor on the
 * web side). No heap, no float accumulation drift (fraction only).
 */

#define NT_WHEEL_RANGE 96
#define NT_WHEEL_PX_PER_STEP 8.0f /* power of two: see nt_cursor_push_steps */

typedef struct {
	int raw; /* absolute grid position, 0..NT_WHEEL_RANGE-1 */
	int ready;
	float frac; /* sub-step pixel fraction */
} nt_cursor_t;

void nt_cursor_init(nt_cursor_t *c);

/*
 * Feed pixels (signed). Returns the unwrapped step delta to emit to the
 * core (0 when no whole step accumulated). The absolute position
 * (nt_cursor_position) updates even when the emitted delta is gated, so
 * artwork rotation never drifts from firmware input.
 */
int nt_cursor_push_px(nt_cursor_t *c, float dx_px);

/*
 * Feed whole grid steps (signed) — the nt_wheel path. One detent from
 * nt_wheel_push is exactly one step here, so the ring drives the grid without
 * a pixel round-trip and the cursor stays the single source of truth for grid
 * position. A trivial wrapper over nt_cursor_push_px: the multiply by
 * NT_WHEEL_PX_PER_STEP is a power of two, so the conversion is exact for any
 * |steps| below 2^21 and nothing is lost or gained by going through it.
 * Gating and the shortest-path unwrap are push_px's, unchanged.
 */
int nt_cursor_push_steps(nt_cursor_t *c, int steps);

/* Absolute grid position, 0..NT_WHEEL_RANGE-1. */
int nt_cursor_position(const nt_cursor_t *c);
