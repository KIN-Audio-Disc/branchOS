/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_as_bridge.h — instantiate the pinned AS module in WAMR and feed its
 * ops stream to the ONE native leafOS core.
 *
 * The bridge is an INPUT DOOR. It does not own a canvas, a palette, a frame
 * buffer or a rasteriser: the AS module emits KDP-wire segments, the bridge
 * copies them to a bounded native buffer and calls the vendored
 * lk_sketch_replay() on the caller's core. The core's own gyrfalcon canvas is
 * the only pixel destination. The legacy player-symbol imports in
 * src/wasm_engine.c are untouched; this module has zero imports.
 */
#ifndef AP510_CREATIVE_AS_BRIDGE_H
#define AP510_CREATIVE_AS_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <wasm_export.h>

struct lk_core;

/* The AS module's bounded ops arena (as/entry.ts OPS_CAP) plus its u16 length
 * framing headroom. A larger stream is refused, never clipped. */
/* The size is restated here only to size the caller-owned buffer; bridge.c
 * static-asserts it against CREATIVE_WASM_BYTES from the generated pin. */
#define CREATIVE_AS_MODULE_BYTES 45989U
#define CREATIVE_AS_OPS_CAP (131072U + 2U)
#define CREATIVE_AS_WAMR_STACK_BYTES (12U * 1024U)
#define CREATIVE_AS_WAMR_HEAP_BYTES (32U * 1024U)

typedef enum {
    CREATIVE_AS_OK = 0,
    CREATIVE_AS_NOT_PRESENT,    /* odd logical tick: the module refused it */
    CREATIVE_AS_REFUSED_REPEAT, /* tick already presented (or older) */
    CREATIVE_AS_ERR_ARG,
    CREATIVE_AS_ERR_MODULE,
    CREATIVE_AS_ERR_INSTANTIATE,
    CREATIVE_AS_ERR_EXPORT,
    CREATIVE_AS_ERR_WASM,
    CREATIVE_AS_ERR_OPS,
    CREATIVE_AS_ERR_REPLAY,
} creative_as_status_t;

typedef struct {
    bool ready;
    wasm_module_t module;
    wasm_module_inst_t instance;
    wasm_exec_env_t env;
    wasm_function_inst_t world_ptr;
    wasm_function_inst_t world_cap;
    wasm_function_inst_t draw_world;
    wasm_function_inst_t present;
    wasm_function_inst_t ops_ptr;
    wasm_function_inst_t ops_len_fn;
    uint32_t last_presented;
    uint32_t presented;
    size_t stream_len;
    /* Cumulative microseconds since init: WAMR World/draw/ops-copy, replay,
     * and the bridge's own frame quantise + cost fill. Read via getters. */
    uint32_t draw_us;
    uint32_t op_us;
    uint32_t quant_us;
    /* WAMR's loader writes into the load buffer: the generated C array is
     * const, so the bridge keeps its own writable copy for the module's life. */
    uint8_t module_bytes[CREATIVE_AS_MODULE_BYTES];
    uint8_t ops[CREATIVE_AS_OPS_CAP];
} creative_as_bridge_t;

/* Call once, before any tick. `core` is only read, to seed the World block. */
bool creative_as_bridge_init(creative_as_bridge_t *bridge, const struct lk_core *core);

/*
 * One logical 60 Hz tick. Writes the World block first. Even ticks call the
 * AS present(), copy its segment stream and replay it into `core`; odd ticks
 * call drawWorld() (which the AS loop refuses to present) and return
 * CREATIVE_AS_NOT_PRESENT. A repeated or backwards tick is refused before any
 * WASM call, so the module's presented counter cannot be double-driven.
 */
creative_as_status_t creative_as_bridge_tick(creative_as_bridge_t *bridge, struct lk_core *core,
                                             uint32_t tick);

/* Diagnostics for logs and host tests; all are pure reads. */
size_t creative_as_bridge_ops_len(const creative_as_bridge_t *bridge);
uint32_t creative_as_bridge_presented(const creative_as_bridge_t *bridge);
uint32_t creative_as_bridge_draw_us(const creative_as_bridge_t *bridge);
uint32_t creative_as_bridge_op_us(const creative_as_bridge_t *bridge);
uint32_t creative_as_bridge_quant_us(const creative_as_bridge_t *bridge);

#endif /* AP510_CREATIVE_AS_BRIDGE_H */
