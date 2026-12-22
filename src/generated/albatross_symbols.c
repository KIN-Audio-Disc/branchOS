/* SPDX-License-Identifier: BSD-3-Clause */
/* GENERATED from tools/check_generated.py - do not edit by hand.
 *
 * Provenance: third_party/leafos/dist/leafos-creative.pin.json, the adopted guest
 * of two1zero3/leafOS v0.41.0; sha256 18afdfdffa80de88d91c4f2b41acaa7f08ee79da6fd25c6eee124f818a0969bf.
 * The doors below are the guest's ONLY imports outside module
 * "leafos". Their C answers are declared in src/creative_guest.h and
 * implemented there as named refusals, not as a device transport.
 *
 * ONE WRAPPER PER DOOR: WAMR passes exec_env first, while the signature
 * string describes only the wasm parameters. The wrapper is that shift.
 *
 * Regenerate: python3 tools/check_generated.py --write
 * Verify:     python3 tools/check_generated.py
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <wasm_export.h>

#include "creative_guest.h"

#define ALBATROSS_DOOR_MODULE "albatross"
#define ALBATROSS_DOOR_COUNT 6U

/* src/creative_guest.c: honest unbound answer */
static int32_t wasm_door_alb_as_media_duration(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return alb_as_media_duration();
}

/* src/creative_guest.c: honest unbound answer */
static int32_t wasm_door_alb_as_media_position(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return alb_as_media_position();
}

/* src/creative_guest.c: honest unbound answer */
static int32_t wasm_door_alb_as_pingpong_start(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return alb_as_pingpong_start((int32_t)arg0, (int32_t)arg1);
}

/* src/creative_guest.c: honest unbound answer */
static int32_t wasm_door_alb_as_pingpong_status(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return alb_as_pingpong_status();
}

/* src/creative_guest.c: honest unbound answer */
static int32_t wasm_door_alb_as_pingpong_stop(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return alb_as_pingpong_stop();
}

/* src/creative_guest.c: honest unbound answer */
static int32_t wasm_door_alb_as_toggle(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return alb_as_toggle();
}

/* One row per import, in the pin's sorted order. WAMR sorts this array. */
/*
 * NOLINTBEGIN(performance-no-int-to-ptr): NativeSymbol.func_ptr is a void *
 * and a function pointer reaches it through uintptr_t, because a direct
 * function-to-object pointer cast is not ISO C and the device build compiles
 * with -Wpedantic -Werror.
 */
static NativeSymbol g_albatross_doors[ALBATROSS_DOOR_COUNT] = {
    {"alb_as_media_duration", (void *)(uintptr_t)wasm_door_alb_as_media_duration, "()i", NULL},
    {"alb_as_media_position", (void *)(uintptr_t)wasm_door_alb_as_media_position, "()i", NULL},
    {"alb_as_pingpong_start", (void *)(uintptr_t)wasm_door_alb_as_pingpong_start, "(ii)i", NULL},
    {"alb_as_pingpong_status", (void *)(uintptr_t)wasm_door_alb_as_pingpong_status, "()i", NULL},
    {"alb_as_pingpong_stop", (void *)(uintptr_t)wasm_door_alb_as_pingpong_stop, "()i", NULL},
    {"alb_as_toggle", (void *)(uintptr_t)wasm_door_alb_as_toggle, "()i", NULL},
};
/* NOLINTEND(performance-no-int-to-ptr) */

NativeSymbol *albatross_door_table(size_t *count) {
    if (count != NULL) {
        *count = (size_t)ALBATROSS_DOOR_COUNT;
    }
    return g_albatross_doors;
}

const char *albatross_door_module(void) { return ALBATROSS_DOOR_MODULE; }

bool albatross_door_named(const char *name) {
    size_t i;

    if (name == NULL) {
        return false;
    }
    for (i = 0U; i < (size_t)ALBATROSS_DOOR_COUNT; ++i) {
        if (strcmp(g_albatross_doors[i].symbol, name) == 0) {
            return true;
        }
    }
    return false;
}
