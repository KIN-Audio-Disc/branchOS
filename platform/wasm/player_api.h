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

#endif
