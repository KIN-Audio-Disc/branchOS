/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_WASM_PLAYER_API_H
#define AP510_WASM_PLAYER_API_H

#include <stdint.h>

#define PLAYER_IMPORT(module, name) __attribute__((import_module(module), import_name(name)))

PLAYER_IMPORT("player", "clear")
void player_clear(uint32_t rgba);

PLAYER_IMPORT("player", "fill_rect")
void player_fill_rect(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t rgba);

PLAYER_IMPORT("player", "circle")
void player_circle(int32_t centre_x, int32_t centre_y, int32_t radius, uint32_t rgba);

PLAYER_IMPORT("player", "log_i32")
void player_log_i32(int32_t value);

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
 * text and blit are deliberately NOT declared here. The engine registers
 * them as ("player"."text", "(iiiii*~)") and ("player"."blit",
 * "(iiiiii)"), but the text form leaks a raw guest offset whose
 * ownership and lifetime have no settled contract, so baking it into the
 * public sketch API would freeze an internal detail. Both are display-list
 * ops for a connected viewer (KDP TEXT/BLIT, docs/KDP.md): mirrored to
 * clients, never rasterised on the panel — that is the design, not a
 * missing device feature. Declare them only once the wasm-level signature
 * is decided.
 */

#endif
