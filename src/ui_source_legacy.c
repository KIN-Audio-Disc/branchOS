/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ui_source_legacy.c — the shipping UI source: the WASM sketch runtime.
 *
 * This is ui_task's body, moved out of src/creative_runtime.c behind
 * ui_source.h and changed in no other way. Same mailbox poll, same clear
 * colour, same "a module draws, otherwise the fallback scene draws", same
 * [ERROR] line, same present. The only thing that stayed behind is the frame
 * pacing and the frame counter, because those are the task loop's (see
 * ui_source.h, "PACING IS NOT HERE EITHER").
 *
 * The WASM engine init and the default sketch load moved here from
 * creative_runtime_start(): they are this source's runtime, and a build whose
 * UI is leafOS links no sketch at all (AP510_UI_SOURCE=leafos does not compile
 * this file). The [INFO] lines are the ones creative_runtime_start() printed,
 * in the order it printed them, so the boot log of the default image reads the
 * same as it did.
 */
#include "ui_source.h"

#include <stdint.h>
#include <stdio.h>

#include "default_sketch.h"
#include "display_service.h"
#include "wasm_engine.h"

#define UI_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)

/* The scene a build with no WASM module shows, moved verbatim. */
static void draw_fallback(uint32_t frame_number) {
    const int32_t x = (int32_t)(frame_number % (DISPLAY_WIDTH - 48U));
    const int32_t y = (int32_t)((frame_number * 2U) % (DISPLAY_HEIGHT - 48U));
    display_service_fill_rect(x, y, 48, 48, 0x36D6FFFFU);
    display_service_fill_rect((int32_t)DISPLAY_WIDTH - x - 24, (int32_t)DISPLAY_HEIGHT - y - 24, 24,
                              24, 0xFF4F8BFFU);
}

bool ui_source_init(void) {
    if (!wasm_engine_init()) {
        printf("[ERROR] WAMR initialization failed: %s\r\n", wasm_engine_last_error());
        return false;
    }
    const wasm_engine_status_t default_status =
        wasm_engine_load(g_default_sketch_wasm, g_default_sketch_wasm_size);
    if (default_status != WASM_ENGINE_OK) {
        printf("[ERROR] default WASM sketch failed: %s\r\n", wasm_engine_last_error());
        return false;
    }

    printf("[INFO] WASM hot reload ready (two %u KiB module slots)\r\n",
           (unsigned int)(WASM_MODULE_MAX_BYTES / 1024U));
    return true;
}

void ui_source_tick(uint32_t frame_number) {
    wasm_engine_poll_debug_mailbox();
    display_service_begin_frame(0x10141CFFU);
    if (wasm_engine_has_module()) {
        const wasm_engine_status_t status = wasm_engine_tick(UI_FRAME_PERIOD_MS);
        if (status != WASM_ENGINE_OK) {
            printf("[ERROR] WASM draw failed: %s\r\n", wasm_engine_last_error());
        }
    } else {
        draw_fallback(frame_number);
    }
    display_service_present();
}
