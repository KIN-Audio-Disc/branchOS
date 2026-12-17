/* test_cursor — 96-grid cursor: accumulation, gating, seam unwrap. */
#include <assert.h>
#include <stdio.h>

#include "nautilus/nt_cursor.h"

int main(void)
{
	nt_cursor_t c;
	nt_cursor_init(&c);
	/* Sub-step pixels accumulate silently. */
	assert(nt_cursor_push_px(&c, 4.0f) == 0);
	assert(nt_cursor_push_px(&c, 3.0f) == 0);
	/* First whole step is gated (ready), but position still advances. */
	assert(nt_cursor_push_px(&c, 1.0f) == 0);
	assert(nt_cursor_position(&c) == 1);
	/* 8px per step from here on. */
	assert(nt_cursor_push_px(&c, 8.0f) == 1);
	assert(nt_cursor_position(&c) == 2);
	/* Full turn returns to the same grid position. */
	nt_cursor_init(&c);
	/* prime the gate */
	nt_cursor_push_px(&c, 8.0f);
	int total = 0;
	for (int i = 0; i < 96; i++)
		total += nt_cursor_push_px(&c, 8.0f);
	assert(total == 96);
	assert(nt_cursor_position(&c) == 1); /* 1 priming + 96 = 97 mod 96 */
	/* Seam unwrap: stepping 95 -> 1 emits +2, not -94. */
	nt_cursor_init(&c);
	nt_cursor_push_px(&c, 8.0f); /* pos 1, gate primed */
	/* walk to 95 */
	for (int i = 0; i < 94; i++)
		nt_cursor_push_px(&c, 8.0f);
	assert(nt_cursor_position(&c) == 95);
	assert(nt_cursor_push_px(&c, 16.0f) == 2);
	assert(nt_cursor_position(&c) == 1);
	/* Negative direction mirrors. */
	nt_cursor_init(&c);
	nt_cursor_push_px(&c, -8.0f);
	assert(nt_cursor_position(&c) == 95);
	assert(nt_cursor_push_px(&c, -8.0f) == -1);
	printf("test_cursor ok\n");
	return 0;
}
