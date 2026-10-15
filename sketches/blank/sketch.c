/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Blank KIN sketch: setup() + draw() that paint nothing at all.
 *
 * Available imports (declared in platform/wasm/player_api.h, implemented by
 * the device in src/wasm_engine.c and by the browser host in
 * platform/web/host.js). Colours are 0xRRGGBBAA everywhere.
 *
 *   void player_clear(uint32_t rgba);
 *   void player_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgba);
 *   void player_circle(int32_t cx, int32_t cy, int32_t r, uint32_t rgba);
 *   void player_log_i32(int32_t value);
 *
 * text/blit are display-list ops for a connected viewer (KDP TEXT/BLIT in
 * docs/KDP.md): the panel never rasterises them, so they draw nothing
 * locally. They have no stable import declared yet — see player_api.h.
 *
 * Optional Touch Ring input exports (documented in player_api.h and
 * platform/web/README.md): on_rotate, on_tap, on_hold — implement any or
 * none. This sketch implements none, and still loads and runs.
 */
#include <stdint.h>

#include "player_api.h"

__attribute__((export_name("setup"))) void setup(void) {
    /* Nothing to initialise. */
}

__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {
    (void)elapsed_ms;
    /* Paint nothing: the frame stays unpainted black until this sketch calls
     * player_clear. The host never clears on the sketch's behalf. */
}
