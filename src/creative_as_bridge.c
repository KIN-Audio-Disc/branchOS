/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_as_bridge.c — the pinned AS module as an INPUT DOOR to one core.
 *
 * The module exports memory, world_ptr/world_cap, drawWorld, present and the
 * ops stream. It imports NOTHING, so the runtime is started here with no
 * native symbols; the legacy player imports in src/wasm_engine.c stay exactly
 * as they are and are not linked into this path's call graph. WAMR 2.4.6 is
 * built with bulk memory ON (cmake/WAMR.cmake), which the data-count section
 * in this module requires.
 *
 * The only renderer is the caller's lk_core. The AS output is a sequence of
 * [u16 length][wire frame] segments; the bridge copies that bounded stream
 * out of linear memory and calls the vendored lk_sketch_replay(). No pixel is
 * decoded here and no second canvas is allocated.
 */
#include "creative_as_bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <leafos/leafos_core.h>
#include <leafos/leafos_sketch.h>

#include "as_timing.h"
#include "creative_world.h"
#include "generated/creative_wasm.inc"

#define CREATIVE_AS_WAMR_POOL_BYTES (224U * 1024U)
#define CREATIVE_AS_ERROR_BYTES 160U

_Static_assert(CREATIVE_AS_MODULE_BYTES == CREATIVE_WASM_BYTES,
               "creative bridge buffer disagrees with the generated pin");

#if defined(AP510_AS_BRIDGE_FIRMWARE)
#include "nsx_mem.h"
/* Shared SRAM, not DTCM: DTCM is already spent on the core arena and the
 * panel's RGB565 frame. This is the WAMR allocator pool, not a second
 * renderer or frame buffer. */
static NSX_MEM_SRAM_BSS _Alignas(8) uint8_t g_creative_wamr_pool[CREATIVE_AS_WAMR_POOL_BYTES];
#else
static _Alignas(8) uint8_t g_creative_wamr_pool[CREATIVE_AS_WAMR_POOL_BYTES];
#endif

static bool g_runtime_ready;

static bool runtime_init(void) {
    RuntimeInitArgs args;

    if (g_runtime_ready) {
        return true;
    }
    memset(&args, 0, sizeof(args));
#if defined(AP510_AS_BRIDGE_FIRMWARE)
    args.mem_alloc_type = Alloc_With_Pool;
    args.mem_alloc_option.pool.heap_buf = g_creative_wamr_pool;
    args.mem_alloc_option.pool.heap_size = (uint32_t)sizeof(g_creative_wamr_pool);
#else
    /* The host test uses the system allocator: the pinned module instantiates
     * four 64 KiB pages, and the firmware's bounded SRAM pool is not a host
     * constraint. The device pool is sized by the target build, not here. */
    args.mem_alloc_type = Alloc_With_System_Allocator;
#endif
    args.native_symbols = NULL; /* the pinned module has zero imports */
    args.n_native_symbols = 0U;
    if (!wasm_runtime_full_init(&args)) {
        return false;
    }
    g_runtime_ready = true;
    return true;
}

static bool call_i32(creative_as_bridge_t *bridge, wasm_function_inst_t function, uint32_t argc,
                     int32_t *value) {
    uint32_t argv[3] = {0U, 0U, 0U};
    uint32_t i;

    if (function == NULL || argc > 3U) {
        return false;
    }
    for (i = 0U; i < argc; ++i) {
        argv[i] = (uint32_t)value[i];
    }
    if (!wasm_runtime_call_wasm(bridge->env, function, argc, argv)) {
        return false;
    }
    *value = (int32_t)argv[0];
    return true;
}

static bool export_i32(creative_as_bridge_t *bridge, wasm_function_inst_t function,
                       int32_t *value) {
    return call_i32(bridge, function, 0U, value);
}

static bool write_world(creative_as_bridge_t *bridge, const struct lk_core *core, uint32_t tick) {
    int32_t ptr = 0;
    int32_t cap = 0;
    uint8_t *native;

    if (!export_i32(bridge, bridge->world_ptr, &ptr) ||
        !export_i32(bridge, bridge->world_cap, &cap)) {
        return false;
    }
    if (cap < (int32_t)CREATIVE_WORLD_BYTES || ptr < 0 ||
        !wasm_runtime_validate_app_addr(bridge->instance, (uint32_t)ptr, CREATIVE_WORLD_BYTES)) {
        return false;
    }
    native = (uint8_t *)wasm_runtime_addr_app_to_native(bridge->instance, (uint32_t)ptr);
    if (native == NULL) {
        return false;
    }
    creative_world_write(native, core, tick);
    return true;
}

static creative_as_status_t take_ops(creative_as_bridge_t *bridge) {
    int32_t ptr = 0;
    int32_t len = 0;
    const uint8_t *native;

    bridge->stream_len = 0U;
    if (!export_i32(bridge, bridge->ops_ptr, &ptr) ||
        !export_i32(bridge, bridge->ops_len_fn, &len)) {
        return CREATIVE_AS_ERR_WASM;
    }
    if (len < 0 || (size_t)len > CREATIVE_AS_OPS_CAP) {
        return CREATIVE_AS_ERR_OPS;
    }
    if (len == 0) {
        return CREATIVE_AS_OK;
    }
    if (ptr < 0 ||
        !wasm_runtime_validate_app_addr(bridge->instance, (uint32_t)ptr, (uint32_t)len)) {
        return CREATIVE_AS_ERR_OPS;
    }
    native = (const uint8_t *)wasm_runtime_addr_app_to_native(bridge->instance, (uint32_t)ptr);
    if (native == NULL) {
        return CREATIVE_AS_ERR_OPS;
    }
    memcpy(bridge->ops, native, (size_t)len);
    bridge->stream_len = (size_t)len;
    return CREATIVE_AS_OK;
}

bool creative_as_bridge_init(creative_as_bridge_t *bridge, const struct lk_core *core) {
    char error[CREATIVE_AS_ERROR_BYTES];
    int32_t result = 0;

    if (bridge == NULL || core == NULL) {
        return false;
    }
    memset(bridge, 0, sizeof(*bridge));
    if (!runtime_init()) {
        return false;
    }

    /* WAMR's loader writes endian/patch bytes into the load buffer; the
     * generated C array is const and must never be handed to it directly. */
    memcpy(bridge->module_bytes, g_creative_wasm, CREATIVE_WASM_BYTES);
    memset(error, 0, sizeof(error));
    bridge->module =
        wasm_runtime_load(bridge->module_bytes, CREATIVE_WASM_BYTES, error, sizeof(error));
    if (bridge->module == NULL) {
        return false;
    }
    if (wasm_runtime_get_import_count(bridge->module) != 0) {
        /* There are no native symbols registered on this runtime; a module
         * that imports anything could only trap, never draw. */
        return false;
    }

    memset(error, 0, sizeof(error));
    bridge->instance = wasm_runtime_instantiate(bridge->module, CREATIVE_AS_WAMR_STACK_BYTES,
                                                CREATIVE_AS_WAMR_HEAP_BYTES, error, sizeof(error));
    if (bridge->instance == NULL) {
        return false;
    }
    bridge->env = wasm_runtime_create_exec_env(bridge->instance, CREATIVE_AS_WAMR_STACK_BYTES);
    if (bridge->env == NULL) {
        return false;
    }

    bridge->world_ptr = wasm_runtime_lookup_function(bridge->instance, "world_ptr");
    bridge->world_cap = wasm_runtime_lookup_function(bridge->instance, "world_cap");
    bridge->draw_world = wasm_runtime_lookup_function(bridge->instance, "drawWorld");
    bridge->present = wasm_runtime_lookup_function(bridge->instance, "present");
    bridge->ops_ptr = wasm_runtime_lookup_function(bridge->instance, "ops_ptr");
    bridge->ops_len_fn = wasm_runtime_lookup_function(bridge->instance, "ops_len");
    if (bridge->world_ptr == NULL || bridge->world_cap == NULL || bridge->draw_world == NULL ||
        bridge->present == NULL || bridge->ops_ptr == NULL || bridge->ops_len_fn == NULL) {
        return false;
    }

    /* Seed the World and arm the AS presentation loop at tick 0. drawWorld
     * draws that tick through the module's own 30 Hz gate; the first bridge
     * tick is therefore 2, the next even logical tick. */
    if (!write_world(bridge, core, 0U)) {
        return false;
    }
    result = (int32_t)CREATIVE_WORLD_BYTES;
    if (!call_i32(bridge, bridge->draw_world, 1U, &result) || result < 0) {
        return false;
    }
    bridge->last_presented = 0U;
    bridge->presented = 1U;
    bridge->ready = true;
    return true;
}

creative_as_status_t creative_as_bridge_tick(creative_as_bridge_t *bridge, struct lk_core *core,
                                             uint32_t tick) {
    int32_t result;
    creative_as_status_t status;
    uint32_t wasm_start;
    uint32_t wasm_end;
    uint32_t phase_start;
    uint32_t phase_end;

    if (bridge == NULL || !bridge->ready || core == NULL) {
        return CREATIVE_AS_ERR_ARG;
    }
    if (tick <= bridge->last_presented) {
        return CREATIVE_AS_REFUSED_REPEAT;
    }

    /* World write, WAMR call and bounded ops copy are one timing phase. The
     * replay and the core's own quantise/cost fill are separate phases below,
     * so the boot line can say where a slow frame spent its budget. */
    wasm_start = ap510_as_timing_now_cycles();
    if (!write_world(bridge, core, tick)) {
        bridge->draw_us += ap510_as_timing_elapsed_us(wasm_start, ap510_as_timing_now_cycles());
        return CREATIVE_AS_ERR_WASM;
    }

    if ((tick & 1U) != 0U) {
        /* drawWorld re-parses the refreshed World but the AS loop refuses an
         * odd tick, so no segment reaches the core. -5 is that named refusal. */
        result = (int32_t)CREATIVE_WORLD_BYTES;
        if (!call_i32(bridge, bridge->draw_world, 1U, &result) || result >= 0) {
            bridge->draw_us += ap510_as_timing_elapsed_us(wasm_start, ap510_as_timing_now_cycles());
            return CREATIVE_AS_ERR_WASM;
        }
        status = take_ops(bridge);
        bridge->draw_us += ap510_as_timing_elapsed_us(wasm_start, ap510_as_timing_now_cycles());
        return status == CREATIVE_AS_OK ? CREATIVE_AS_NOT_PRESENT : status;
    }

    result = (int32_t)tick;
    if (!call_i32(bridge, bridge->present, 1U, &result) || result < 0) {
        bridge->draw_us += ap510_as_timing_elapsed_us(wasm_start, ap510_as_timing_now_cycles());
        return CREATIVE_AS_ERR_WASM;
    }
    status = take_ops(bridge);
    wasm_end = ap510_as_timing_now_cycles();
    bridge->draw_us += ap510_as_timing_elapsed_us(wasm_start, wasm_end);
    if (status != CREATIVE_AS_OK) {
        return status;
    }
    if (bridge->stream_len != 0U) {
        c_dirty_reset(&core->cc);
        phase_start = ap510_as_timing_now_cycles();
        if (lk_sketch_replay(core, bridge->ops, bridge->stream_len) != 0) {
            return CREATIVE_AS_ERR_REPLAY;
        }
        phase_end = ap510_as_timing_now_cycles();
        bridge->op_us += ap510_as_timing_elapsed_us(phase_start, phase_end);
        /* The replay writes cc.work; the panel and the cost readbacks are
         * published by the SAME closing bracket lk_draw uses. */
        phase_start = ap510_as_timing_now_cycles();
        c_quantize_frame(&core->cc, 0);
        lk_cost_fill(core);
        phase_end = ap510_as_timing_now_cycles();
        bridge->quant_us += ap510_as_timing_elapsed_us(phase_start, phase_end);
    }
    bridge->last_presented = tick;
    ++bridge->presented;
    return CREATIVE_AS_OK;
}

size_t creative_as_bridge_ops_len(const creative_as_bridge_t *bridge) {
    return bridge == NULL ? 0U : bridge->stream_len;
}

uint32_t creative_as_bridge_presented(const creative_as_bridge_t *bridge) {
    return bridge == NULL ? 0U : bridge->presented;
}

uint32_t creative_as_bridge_draw_us(const creative_as_bridge_t *bridge) {
    return bridge == NULL ? 0U : bridge->draw_us;
}

uint32_t creative_as_bridge_op_us(const creative_as_bridge_t *bridge) {
    return bridge == NULL ? 0U : bridge->op_us;
}

uint32_t creative_as_bridge_quant_us(const creative_as_bridge_t *bridge) {
    return bridge == NULL ? 0U : bridge->quant_us;
}
