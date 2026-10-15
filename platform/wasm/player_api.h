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

PLAYER_IMPORT("player", "blit")
void player_blit(int32_t x, int32_t y, int32_t width, int32_t height, int32_t resource_id,
                 int32_t alpha);

/*
 * Resource streaming (KDP RES_DECLARE/CHUNK/COMMIT). `lods` points at
 * `lod_count` descriptors, LOD 0 first; each descriptor's payload lives in
 * this module's linear memory and is copied out by the host, so the table
 * only needs to stay valid for the duration of the call.
 *
 * `kind`/`format` are the KDP wire constants (kind: image=0, glyph_atlas=1;
 * format: rgb565=0, rgb565a=1, jpeg=2, png=3).
 *
 *   static uint16_t thumb[16 * 16], full[32 * 32];
 *   static player_resource_lod_t lods[2];
 *   ...
 *   lods[0].width = 16; lods[0].height = 16;
 *   lods[0].offset = (uint32_t)(uintptr_t)thumb;
 *   lods[0].length = sizeof(thumb);
 *   lods[1].width = 32; lods[1].height = 32;
 *   lods[1].offset = (uint32_t)(uintptr_t)full;
 *   lods[1].length = sizeof(full);
 *   player_resource_register(1, 0, 0, 2, lods);  // id=1, image, rgb565
 * (The table is filled at runtime, not as a static initializer: clang rejects
 * pointer-to-integer casts in constant expressions.)
 */
typedef struct {
    int32_t width;   /* this LOD's pixel width */
    int32_t height;  /* this LOD's pixel height */
    uint32_t offset; /* guest linear-memory offset of this LOD's payload */
    int32_t length;  /* payload bytes */
} player_resource_lod_t;

PLAYER_IMPORT("player", "resource_register")
void player_resource_register(int32_t resource_id, int32_t kind, int32_t format, int32_t lod_count,
                              const player_resource_lod_t *lods);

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


#endif
