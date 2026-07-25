/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_WASM_ENGINE_H
#define AP510_WASM_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WASM_MODULE_MAX_BYTES (128U * 1024U)

typedef enum {
    WASM_ENGINE_OK = 0,
    WASM_ENGINE_NOT_READY,
    WASM_ENGINE_BAD_ARGUMENT,
    WASM_ENGINE_TOO_LARGE,
    WASM_ENGINE_BAD_CHUNK,
    WASM_ENGINE_BAD_HEADER,
    WASM_ENGINE_BAD_CHECKSUM,
    WASM_ENGINE_LOAD_FAILED,
    WASM_ENGINE_INSTANTIATE_FAILED,
    WASM_ENGINE_MISSING_DRAW,
    WASM_ENGINE_TRAP,
} wasm_engine_status_t;

typedef struct {
    volatile uint32_t state;
    volatile uint32_t size;
    volatile uint32_t crc32;
    volatile uint32_t result;
    uint8_t bytes[WASM_MODULE_MAX_BYTES];
} wasm_debug_mailbox_t;

extern wasm_debug_mailbox_t g_wasm_debug_mailbox;

bool wasm_engine_init(void);
wasm_engine_status_t wasm_engine_reload_begin(size_t size, uint32_t crc32);
wasm_engine_status_t wasm_engine_reload_write(size_t offset, const uint8_t *data, size_t size);
wasm_engine_status_t wasm_engine_reload_commit(void);
wasm_engine_status_t wasm_engine_load(const uint8_t *data, size_t size);
void wasm_engine_poll_debug_mailbox(void);
wasm_engine_status_t wasm_engine_tick(uint32_t elapsed_ms);
bool wasm_engine_has_module(void);
const char *wasm_engine_last_error(void);
uint32_t wasm_engine_crc32(const uint8_t *data, size_t size);

#endif
