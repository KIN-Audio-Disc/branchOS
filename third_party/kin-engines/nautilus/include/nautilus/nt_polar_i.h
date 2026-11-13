#pragma once

/*
 * nt_polar_i.h — polar menu model, INTEGER twin: BAM16 angles, Q16 damp, no
 * float, no libm, no heap.
 *
 * WHAT THIS IS. The same model as nt_polar.h — one item-set window, an
 * invisible wrap on the seam, a command angle that the finger moves, a
 * rendered angle that damps toward a target, a snap-exact settle — expressed
 * in integers. nt_polar.h is the float representation (degrees, libm expf);
 * this header is the integer representation (BAM16, a Q16 per-tick alpha).
 * They are not two models: same verbs, same tie-breaks, same snap test, same
 * init state. Decision 19 in docs/NAUTILUS_ARCHITECTURE.md records why both
 * exist instead of one.
 *
 * WHY IT EXISTS. A consumer whose core is integer-only by invariant — leafos,
 * AGENTS.md §2: integer math, no heap, no RNG, byte-identical frames — could
 * not use the float model, so it derived this one in BAM16 inside its own
 * core. Four polar scenes pinned frame hashes on that derivation. This module
 * is a LIFT of that code, not a redesign: the consumer deletes its copy and
 * calls this one, and the hashes must not move by a single bit. Consequences
 * that are therefore NOT accidents and must not be "fixed":
 *
 *   - wrap folds into [-half, +half) — half a window, not half a turn, with
 *     `half = cycle/2` truncating exactly as `count * spacing / 2` does;
 *   - the nearest-item search keeps the LOWEST index on a tie (strict `<`, so
 *     a command angle exactly between two items does not advance);
 *   - the settle snaps only when |delta| < snap (strict, so |delta| == snap
 *     takes one more damp step) and then assigns the target EXACTLY;
 *   - the damp step is `(int64)delta * alpha >> 16`, an arithmetic shift, so a
 *     negative delta floors instead of truncating toward zero. `/ 65536`
 *     would move the curve by one LSB on every negative step and is wrong;
 *   - steps→BAM is `steps * 65536 / 96`, truncating toward zero (C integer
 *     division), so +1 step is +682 BAM and -1 step is -682 BAM;
 *   - init parks the command and rendered angles on +spacing with sel = 0, the
 *     same state nt_polar_init produces, and sel only moves when the caller
 *     pushes.
 *
 * THE HOLD WINDOW IS NOT HERE. The float twin feeds itself a live target from
 * its own fingering state; the integer twin is TOLD the target
 * (nt_polar_i_tick takes one). The "finger angle for 6 ticks after the last
 * input, then the parked slot" rule is 100 ms of consumer POLICY at a 60 Hz
 * tick, so it belongs to the caller and there is deliberately NO tick counter
 * in this context — two callers with different hold windows can share one
 * model. A caller that wants the reference behaviour keeps `last_tick` beside
 * this context and passes `phi_cmd` or `nt_polar_i_park_target()`.
 *
 * INTEGER ONLY, and the claim is checkable: no float, no double, no math.h, no
 * libm in nt_polar_i.c (grep), no heap and no file-scope mutable state
 * (test_polar_i_no_alloc executes it), no RNG. Angles are BAM16: 65536 per
 * turn, 182 per degree, which is the domain gyrfalcon already uses for
 * rotation and the domain the consumer's frames were pinned in.
 *
 * STORAGE. Opaque-storable: caller-owned, no pointers, no float members, every
 * field int32_t, so `sizeof` is a multiple of 4 and the alignment is 4. A
 * consumer may hold it as NT_POLAR_I_CTX_WORDS int32_t words in an arena it
 * already has and overlay the type (the pattern leafos uses for nt_wheel_t);
 * the _Static_asserts at the bottom are the tripwire that turns a layout change
 * into a build error instead of silent corruption.
 */

#include <stdint.h>

#include "nt_cursor.h" /* NT_WHEEL_RANGE: the shared 96-steps-per-turn grid */

/*
 * One full turn in BAM16. The angle domain of this whole module, and the unit
 * gyrfalcon renders in — not a tuning value.
 */
#define NT_POLAR_I_TURN 65536

/*
 * Damp alpha per tick, Q16: the fraction of the remaining distance covered in
 * one 60 Hz tick, `1 - exp(-22/60)` = 0.3069, host-folded once. This is the
 * same stiffness 22/s the float twin carries in `stiff`, pre-folded because
 * there is no libm here to call exp on every tick. 6 ticks = 100 ms.
 *
 * Public field, so a caller may retune per screen; changing the default is a
 * feel change and moves the settle curve, not the model.
 */
#define NT_POLAR_I_ALPHA_Q16_DEFAULT 20116

/*
 * Snap-exact threshold in BAM16: 0.1 degree (65536/3600 = 18.2, truncated),
 * the float twin's `settle_deg = 0.1`. STRICT: a delta of exactly 18 takes one
 * more damp step, and only |delta| < 18 snaps. Public field for the same reason
 * as the alpha.
 */
#define NT_POLAR_I_SNAP_BAM_DEFAULT 18

/*
 * Item-count ceiling. Not a tuning value: the wrap works in int32 and its
 * window `count * spacing` (plus the half-window offset it adds, plus the int64
 * numerator in the damp) must stay well inside the type, so the count is
 * bounded rather than trusted. With spacing clamped to one turn this puts the
 * largest window at 16 * 65536 = 2^20, i.e. three orders of magnitude of headroom
 * under INT32_MAX for any angle a caller can hand over. 16 is far above any
 * menu on a 128 px ring — the home menu has 3.
 */
#define NT_POLAR_I_COUNT_MAX 16

/*
 * Caller-owned state — 32 bytes, 8 int32 words on every ABI (pinned below).
 *
 *   count        Items per item set, 1 .. NT_POLAR_I_COUNT_MAX. 3 on the home
 *                menu. The wrap window is count * spacing_bam, so this is the
 *                only place the pattern length enters.
 *   spacing_bam  Grid spacing in BAM16 (12 degrees = 2184). Item i sits at
 *                screen offset (i-1) * spacing_bam + phi from the fixed reading
 *                slot, so phi == +spacing_bam parks item 0.
 *   phi_cmd      Finger / command angle, always inside one wrap window. What
 *                the caller pushes; the target while the finger is live.
 *   phi          Rendered angle, always inside one wrap window. Damped toward
 *                whatever target nt_polar_i_tick is given, snapped exact on
 *                arrival.
 *   sel          Selected item id, 0 .. count-1. Moved only by a push (and by
 *                nt_polar_i_nearest, if a caller reselects explicitly).
 *   alpha_q16    Damp alpha per tick, Q16 (NT_POLAR_I_ALPHA_Q16_DEFAULT).
 *   snap_bam     Snap-exact threshold in BAM16
 *                (NT_POLAR_I_SNAP_BAM_DEFAULT).
 *   reserved     Always 0.
 */
typedef struct {
	int32_t count;
	int32_t spacing_bam;
	int32_t phi_cmd;
	int32_t phi;
	int32_t sel;
	int32_t alpha_q16;
	int32_t snap_bam;
	int32_t reserved;
} nt_polar_i_t;

/*
 * Configure a context: count items per set, `spacing_bam` BAM16 between
 * neighbours, command and rendered angles parked on +spacing_bam, sel 0, damp
 * and snap at their defaults. The float twin's nt_polar_init leaves exactly
 * the same state, which is what lets one consumer swap representations without
 * moving a frame.
 *
 * `count` is CLAMPED to 1 .. NT_POLAR_I_COUNT_MAX and `spacing_bam` to
 * 0 .. NT_POLAR_I_TURN because init cannot report failure; a count of 0 or a
 * non-positive spacing has no window to wrap in, and a spacing longer than a
 * turn is not a grid. In the consumer's own configuration (3 items, 2184 BAM)
 * neither clamp is reachable, so this is a guard, not a policy.
 */
void nt_polar_i_init(nt_polar_i_t *m, int count, int32_t spacing_bam);

/* One full item set in BAM16: count * spacing_bam. The period of the wrap. */
int32_t nt_polar_i_cycle(const nt_polar_i_t *m);

/*
 * Fold any BAM16 angle into [-cycle/2, +cycle/2) — the window centred on 0,
 * NOT the range [-32768, 32768). Both ends are deliberate:
 *
 *   - +half folds to -half (the window excludes +half), so the seam sits
 *     half a window above zero and the two labels either side of it are one
 *     item apart, which is what makes the jump invisible;
 *   - the negative side is closed, so a value already in the window is
 *     returned unchanged.
 *
 * The modulo is done in int64 so a caller-supplied angle near INT32_MAX cannot
 * overflow the `a + half` intermediate. That is the only difference from the
 * consumer's original expression and it is unobservable: for every input the
 * original computes without signed overflow the result is the same integer.
 *
 * Returns 0 for a context whose cycle is not positive (nothing to wrap in).
 */
int32_t nt_polar_i_wrap(const nt_polar_i_t *m, int32_t a);

/*
 * Move the command angle by `delta_bam` and reselect. The sum is wrapped into
 * the window first, then the nearest item is chosen — the order matters: the
 * selection is a function of the wrapped command angle, never of the raw sum.
 *
 * Reselection keeps the LOWEST index on a tie (strict `<` against a running
 * best), so a command angle exactly halfway between two items stays on the
 * lower one instead of flickering with the last bit of jitter. That is a
 * documented tie-break, not an accident: it is one of the things the consumer's
 * frame hashes pin.
 *
 * `delta_bam` is a wrapped-magnitude-scale value: the caller converts from its
 * own unit (steps, pixels, degrees) before calling. nt_polar_i_push_steps does
 * the conversion on the shared 96-grid.
 */
void nt_polar_i_push(nt_polar_i_t *m, int32_t delta_bam);

/*
 * Move the command angle by `steps` grid steps (the shared
 * NT_WHEEL_RANGE = 96 steps per turn that nt_cursor and nt_wheel use) and
 * reselect — the verb a rotation event calls.
 *
 * The conversion is `steps * 65536 / 96` with a 64-bit intermediate: exact,
 * and truncating toward zero (C division), so one step is 682 BAM forward and
 * -682 BAM backward (682.67 truncated), and the two directions are symmetric
 * about zero rather than floor-rounded apart. Do not replace it with a shift:
 * 96 is not a power of two, and re-deriving the step angle elsewhere is how two
 * parts of a system end up disagreeing by a BAM.
 *
 * Valid for any |steps| whose product fits the 64-bit intermediate
 * (|steps| <= 3145728); a host delta of that size is already many windows and
 * would be folded by nt_polar_i_wrap anyway.
 */
void nt_polar_i_push_steps(nt_polar_i_t *m, int32_t steps);

/*
 * The item whose screen offset `(i-1) * spacing_bam + phi_bam` is nearest the
 * reading slot, for i in 0 .. count-1, wrap-aware and tie-broken to the lowest
 * index. Returns 0 .. count-1.
 *
 * This is the query form of the reselect a push performs, exposed because a
 * caller that reconstructs a context (or probes a hypothetical angle) must be
 * able to get the same answer. It does NOT mutate the context: pass
 * nt_polar_i_push / nt_polar_i_push_steps to move the selection.
 */
int32_t nt_polar_i_nearest(const nt_polar_i_t *m, int32_t phi_bam);

/*
 * The angle the selection parks on: `(1 - sel) * spacing_bam`. sel 1 parks at
 * 0 (its item already sits in the slot), sel 0 at +spacing and sel 2 at
 * -spacing — the same mapping the float twin's nt_polar_park_target uses for
 * the 3-item home menu. Returned unwrapped-but-centered: the formula is the one
 * the consumer pinned, so it is not normalised into the window here.
 *
 * The caller decides WHEN to park (that is the hold window, see the top of this
 * header) and passes the result to nt_polar_i_tick.
 */
int32_t nt_polar_i_park_target(const nt_polar_i_t *m);

/*
 * One damp tick toward `target_bam`. Returns 1 when settled (phi snapped exact
 * onto the target, so a further tick with the same target leaves phi
 * identical), 0 while still moving.
 *
 * The caller picks the target every tick — the command angle while the finger
 * is live, the parked slot once it is not. Timeline:
 *
 *   delta = wrap(target - phi);
 *   if (delta > -snap && delta < snap) { phi = wrap(target); return 1; }
 *   phi = wrap(phi + ((int64)delta * alpha >> 16));
 *
 * Two things in there are load-bearing and are pinned by the suite rather than
 * left to the reader: the snap test is STRICT on both sides (|delta| == snap
 * still moves), and the damp is an arithmetic shift, i.e. FLOOR for a negative
 * delta — the last BAM of a leftward settle is one unit larger than a
 * truncating divide would give. The alpha never reaches 1.0 (a Q16 value of
 * 65536 is the caller's problem, not a legal tuning), so the sequence converges
 * to the snap band from any distance and always terminates.
 *
 * phi stays inside one wrap window on every path, including the snap, because
 * the target is wrapped on assignment rather than trusted.
 */
int nt_polar_i_tick(nt_polar_i_t *m, int32_t target_bam);

/* ── ABI / storage tripwires ──────────────────────────────────────────── */

/*
 * Opaque-word storage: a consumer holds this context as int32_t words it
 * already has (leafos overlays it exactly as it overlays nt_wheel_t), so the
 * type must be pointer-free, float-free, a whole number of words and no more
 * aligned than a word. A field that breaks any of those turns into a build
 * error here instead of a corrupt menu on device.
 */
#define NT_POLAR_I_CTX_WORDS (sizeof(nt_polar_i_t) / sizeof(int32_t))

_Static_assert(sizeof(nt_polar_i_t) % sizeof(int32_t) == 0,
	       "nt_polar_i_t must be a whole number of int32_t words");
_Static_assert(_Alignof(nt_polar_i_t) <= _Alignof(int32_t),
	       "nt_polar_i_t needs stronger alignment than its word storage");
/* Every field is documented as int32_t; a narrower one would need padding and
 * the word overlay would depend on its position. */
_Static_assert(sizeof(nt_polar_i_t) == 8 * sizeof(int32_t),
	       "nt_polar_i_t is 8 int32_t words (32 bytes on the tested ABIs)");
/* The step→BAM conversion divides by the shared grid, not by a literal 96. */
_Static_assert(NT_POLAR_I_TURN == 65536, "BAM16: 65536 per turn");
_Static_assert(NT_WHEEL_RANGE == 96, "the shared grid must be 96 steps/turn");
