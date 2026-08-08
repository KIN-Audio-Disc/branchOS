/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_WASM_PLAYER_API_H
#define AP510_WASM_PLAYER_API_H

#include <stdint.h>

#define PLAYER_IMPORT(module, name) __attribute__((import_module(module), import_name(name)))

PLAYER_IMPORT("player", "clear")
void player_clear(uint32_t rgba);

PLAYER_IMPORT("player", "fill_rect")
void player_fill_rect(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t rgba);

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

#endif
