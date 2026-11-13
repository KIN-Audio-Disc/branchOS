/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * THIS FILE IS NOT A HEADER AND IS NOT #INCLUDED BY ANYTHING.
 *
 * It is the hand-written source block that tools/check_generated.py splices
 * into platform/wasm/player_api.h, immediately before that file's final
 * `#endif`. Everything above the splice in the generated header is the pinned
 * kin-engines `gyrfalcon/ops/generated/ops_abi.h` verbatim; everything below
 * is this template's own, and it is deliberately a small, separately reviewable
 * file rather than a hand-edit of a generated one:
 *
 *   python3 tools/check_generated.py --write   # re-splice
 *   python3 tools/check_generated.py           # CI: fails by name on drift
 *
 * The pinned ABI header publishes the import list ops/ops.json names -- clear,
 * fill_rect, log_i32, blit, resource_register -- and nothing else. The two
 * additions here are (a) the export macro and export documentation the touch
 * ring needs, which is a SKETCH-side surface the import list cannot express,
 * and (b) player_circle, which the pin's ABI list has never published while
 * this template's renderer registers it and its sketches call it.
 */

/* Declare a sketch-side input handler: an export the sketch implements,
 * never an import it calls (see below). */
#define PLAYER_EXPORT(name) __attribute__((export_name(name)))

/*
 * Optional Touch Ring input handlers. A sketch implements any of these as
 * plain C functions annotated with PLAYER_EXPORT; the host looks each one
 * up BY NAME and skips it when absent — the same optionality the loader
 * already gives setup — so a sketch implementing none of them still loads
 * and runs. This direction (exports, not imports) is load-bearing: the
 * device resolves the `player` module's imports at instantiation, so a
 * new import would break every sketch until the firmware registers it.
 * New exports need no firmware registration to be ignorable, and a future
 * touch driver can adopt them without an ABI change.
 *
 *   void on_rotate(int32_t steps);  signed steps on the 96-steps-per-turn
 *       wheel grid, clockwise positive; pre-unwrapped across the 0/360
 *       seam, so crossing 12 o'clock yields small deltas, never a jump.
 *   void on_tap(void);              press released before the hold
 *       threshold (HOLD_THRESHOLD_MS in platform/web/input.js).
 *   void on_hold(void);             press held at or past the hold
 *       threshold, fired once — while held when the threshold is crossed,
 *       otherwise at release.
 *   void on_swipe(int32_t dx, int32_t dy);  RESERVED, do not implement
 *       yet: no host synthesises it. What counts as a flick and what a
 *       flick means is undecided owner design; the name and signature are
 *       reserved so that decision needs no ABI change either.
 *
 * Units are integers throughout: steps, never degrees or pixels. Pending
 * events drain in order immediately before each draw() call.
 */

/*
 * Filled circle, colour inline. The device registers ("player"."circle",
 * "(iiii)") in src/wasm_engine.c and platform/web/host.test.mjs compiles a
 * sketch that calls it, so the declaration is this template's, not the pin's:
 * the pinned ops/ops.json `abi.ops` list does not publish it. If upstream ever
 * adds `circle` to that list this declaration must be deleted here rather than
 * kept alongside theirs.
 */
PLAYER_IMPORT("player", "circle")
void player_circle(int32_t centre_x, int32_t centre_y, int32_t radius, uint32_t rgba);

/*
 * text is deliberately NOT declared here. The engine registers it as
 * ("player"."text", "(iiiii*~)"), but that form leaks a raw guest offset
 * whose ownership and lifetime have no settled contract, so baking it into
 * the public sketch API would freeze an internal detail. TEXT is a
 * display-list op for a connected viewer (KDP TEXT, docs/KDP.md); declare it
 * only once the wasm-level signature is decided.
 *
 * blit IS declared above, by the pinned header, with the exact signature the
 * engine registers ("(iiiiii)") — the two lines of the template agreed on the
 * import and disagreed only on whether to publish it, and the pin publishes it.
 */
