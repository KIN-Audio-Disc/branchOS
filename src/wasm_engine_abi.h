/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * WASM resource-LOD descriptor ABI — shared definition.
 *
 * The guest sketch (platform/wasm/player_api.h) declares this same struct;
 * the host (src/wasm_engine.c) used to carry a private copy guarded by a
 * "layout must match" comment (audit F-15 class — comment-pinned parity).
 * Now there is one host-side definition included by the engine, and
 * tests/test_wasm_abi.c compiles THIS header together with player_api.h and
 * _Static_asserts the layouts are identical (size 16, 4-byte aligned,
 * offsets 0/4/8/12) — a hand-edit drift between the two sides fails the
 * host suite instead of producing a memory-corrupting descriptor walk.
 *
 * Layout is also pinned against the byte-wise reader in wasm_engine.c
 * (wasm_resource_lod_read copies fields at offsets 0/4/8/12).
 */
#ifndef AP510_WASM_ENGINE_ABI_H
#define AP510_WASM_ENGINE_ABI_H

#include <stdint.h>

typedef struct {
    int32_t width;   /* this LOD's pixel width */
    int32_t height;  /* this LOD's pixel height */
    uint32_t offset; /* guest linear-memory offset of this LOD's payload */
    int32_t length;  /* payload bytes */
} player_resource_lod_t;

#endif /* AP510_WASM_ENGINE_ABI_H */
