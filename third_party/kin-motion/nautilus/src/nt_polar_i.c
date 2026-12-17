/*
 * nt_polar_i.c — polar menu model, integer twin: BAM16 angles, Q16 damp,
 * integer only.
 *
 * No float, no double, no libm, no heap, no file-scope mutable state, no RNG.
 * The contract is in nt_polar_i.h; the reasoning for having two
 * representations of one model is decision 19 in
 * docs/NAUTILUS_ARCHITECTURE.md.
 *
 * This file used to live in the consumer (leafos src/tick.c, as four
 * lk_polar_* functions) because that core is integer-only by invariant. It is
 * lifted here so nautilus owns the polar noun in both representations, and it
 * is deliberately a LIFT: the expressions, the tie-breaks, the shift direction
 * and the init state are the ones four pinned frame hashes were computed with.
 * Do not "improve" the arithmetic — a cleaner formula that moves one BAM moves
 * all four hashes.
 *
 * Five verbs and three helpers, nothing else:
 *
 *   1. wrap      — fold into [-cycle/2, +cycle/2), the invisible seam;
 *   2. nearest   — nearest item to a command angle, lowest index on a tie;
 *   3. push      — move the command angle, then reselect;
 *   4. park      — the angle the selection parks on;
 *   5. tick      — one exponential damp toward a caller-chosen target, with a
 *                  strict snap-exact arrival.
 *
 * The order inside push is the one thing not to reorder: wrap first, select
 * second. Selecting on the unwrapped sum would pick a different item for the
 * same physical angle every time the sum crossed the seam.
 */

#include "nautilus/nt_polar_i.h"

/*
 * The damp and the truncating division below are only exact on a target where
 * a signed right shift is arithmetic (floor), which is what every compiler this
 * library ships on does. An implementation that shifted logically would move
 * the settle curve, so say the requirement out loud and let the build fail
 * rather than produce different frames on one toolchain.
 */
_Static_assert((-1 >> 1) == -1, "the damp needs an arithmetic right shift");
_Static_assert((-7 / 2) == -3, "the step conversion truncates toward zero");

/* ── Small helpers ────────────────────────────────────────────────────── */

/* |v| for a value already folded into [-cycle/2, cycle/2), so a 32-bit
 * negation cannot overflow. */
static int32_t abs_i32(int32_t v)
{
	return v < 0 ? -v : v;
}

/*
 * The damp: one tick's worth of the remaining distance, `delta * alpha >> 16`.
 *
 * The shift is FLOOR, not truncation. For a negative delta — the rendered angle
 * settling down, i.e. half of every settle — `delta / 65536` would round toward
 * zero and land one BAM higher than the model's curve, which is a different
 * frame at the end of a settle. The 64-bit product is what keeps a full-window
 * delta (tens of thousands of BAM) times a Q16 alpha from overflowing.
 */
static int32_t damp(int32_t delta, int32_t alpha_q16)
{
	return (int32_t)(((int64_t)delta * (int64_t)alpha_q16) >> 16);
}

/*
 * Reselect after a command-angle change: nearest item to the wrapped command
 * angle, strict `<` against the running best so a tie keeps the LOWEST index.
 *
 * The first candidate is item 0, whose offset is `-spacing + cmd`, evaluated
 * before the loop; the loop then walks items 1..count-1 with offset
 * `(i-1) * spacing + cmd`. Every candidate is wrapped before its distance is
 * taken, so an item sitting across the seam is measured the short way round.
 */
static void reselect(nt_polar_i_t *m)
{
	int32_t best = 0;
	int32_t ad = abs_i32(nt_polar_i_wrap(
		m, (int32_t)(0 - m->spacing_bam) + m->phi_cmd));

	for (int32_t i = 1; i < m->count; i++) {
		const int32_t off = (i - 1) * m->spacing_bam + m->phi_cmd;
		const int32_t aw = abs_i32(nt_polar_i_wrap(m, off));

		if (aw < ad) { /* strict: a tie never advances the selection */
			ad = aw;
			best = i;
		}
	}
	m->sel = best;
}

/* ── Public API ───────────────────────────────────────────────────────── */

void nt_polar_i_init(nt_polar_i_t *m, int count, int32_t spacing_bam)
{
	/* init cannot report failure, so it clamps to the domain the wrap and
	 * the damp are safe in; a caller that got this wrong gets a degenerate
	 * grid, never a division by zero or a signed overflow. */
	if (count < 1)
		count = 1;
	if (count > NT_POLAR_I_COUNT_MAX)
		count = NT_POLAR_I_COUNT_MAX;
	if (spacing_bam < 0)
		spacing_bam = 0;
	if (spacing_bam > NT_POLAR_I_TURN)
		spacing_bam = NT_POLAR_I_TURN;

	m->count = (int32_t)count;
	m->spacing_bam = spacing_bam;
	/* Parked on +spacing with sel 0: the same state nt_polar_init leaves, so
	 * the two representations start a scene identically. A push is what moves
	 * the selection. */
	m->phi_cmd = spacing_bam;
	m->phi = spacing_bam;
	m->sel = 0;
	m->alpha_q16 = NT_POLAR_I_ALPHA_Q16_DEFAULT;
	m->snap_bam = NT_POLAR_I_SNAP_BAM_DEFAULT;
	m->reserved = 0;
}

int32_t nt_polar_i_cycle(const nt_polar_i_t *m)
{
	return m->count * m->spacing_bam;
}

int32_t nt_polar_i_wrap(const nt_polar_i_t *m, int32_t a)
{
	const int32_t w = nt_polar_i_cycle(m);
	int32_t half, r;

	if (w <= 0)
		return 0; /* no window: degenerate context, nothing to fold into */

	/* `half = w / 2` truncates, exactly as `count * spacing / 2` does in the
	 * float twin — for the 3 x 2184 window it is 3276 either way. */
	half = w / 2;

	/* int64 intermediate: identical result to the int32 form wherever that is
	 * defined, and defined where it would have overflowed. */
	r = (int32_t)(((int64_t)a + (int64_t)half) % (int64_t)w);
	if (r < 0)
		r += w;
	return r - half;
}

void nt_polar_i_push(nt_polar_i_t *m, int32_t delta_bam)
{
	/* Wrap first, select second — see the file header. */
	m->phi_cmd = nt_polar_i_wrap(m, m->phi_cmd + delta_bam);
	reselect(m);
}

void nt_polar_i_push_steps(nt_polar_i_t *m, int32_t steps)
{
	/* steps * (65536 / 96): 64-bit intermediate so a large host delta cannot
	 * overflow, then truncating toward zero (C division) — +682 / -682 BAM. */
	const int32_t d = (int32_t)(((int64_t)steps * (int64_t)NT_POLAR_I_TURN) /
				    (int64_t)NT_WHEEL_RANGE);

	nt_polar_i_push(m, d);
}

int32_t nt_polar_i_nearest(const nt_polar_i_t *m, int32_t phi_bam)
{
	int32_t best = 0;
	int32_t ad = abs_i32(nt_polar_i_wrap(
		m, (int32_t)(0 - m->spacing_bam) + phi_bam));

	for (int32_t i = 1; i < m->count; i++) {
		const int32_t off = (i - 1) * m->spacing_bam + phi_bam;
		const int32_t aw = abs_i32(nt_polar_i_wrap(m, off));

		if (aw < ad) {
			ad = aw;
			best = i;
		}
	}
	return best;
}

int32_t nt_polar_i_park_target(const nt_polar_i_t *m)
{
	/* sel 1 sits in the slot already; 0 and 2 are one spacing either side. */
	return (int32_t)(1 - m->sel) * m->spacing_bam;
}

int nt_polar_i_tick(nt_polar_i_t *m, int32_t target_bam)
{
	const int32_t delta = nt_polar_i_wrap(m, target_bam - m->phi);

	/* STRICT on both sides: |delta| == snap_bam takes one more damp step. An
	 * arrival must be exact, so this assigns the wrapped target rather than
	 * keeping the damped value and calling it close enough. */
	if (delta > (int32_t)(0 - m->snap_bam) && delta < (int32_t)m->snap_bam) {
		m->phi = nt_polar_i_wrap(m, target_bam);
		return 1;
	}
	m->phi = nt_polar_i_wrap(m, m->phi + damp(delta, m->alpha_q16));
	return 0;
}
