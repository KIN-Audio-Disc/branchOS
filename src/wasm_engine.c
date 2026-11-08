/* SPDX-License-Identifier: BSD-3-Clause */
#include "wasm_engine.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "display_service.h"
#include "kdp_stream.h"
#include "nsx_mem.h"

#if defined(AP510_ENABLE_WASM)
#include "wasm_export.h"
#endif

#define WAMR_POOL_BYTES (224U * 1024U)
#define WAMR_STACK_BYTES (12U * 1024U)
#define WAMR_APP_HEAP_BYTES (32U * 1024U)
#define WAMR_ERROR_BYTES 160U

typedef struct {
    bool initialized;
    bool reload_open;
    uint8_t active_slot;
    uint8_t staging_slot;
    size_t staging_size;
    size_t staging_received;
    uint32_t staging_crc32;
    char last_error[WAMR_ERROR_BYTES];
#if defined(AP510_ENABLE_WASM)
    wasm_module_t module;
    wasm_module_inst_t module_instance;
    wasm_exec_env_t execution_environment;
    wasm_function_inst_t setup_function;
    wasm_function_inst_t draw_function;
#endif
} wasm_engine_state_t;

static wasm_engine_state_t g_wasm;
static NSX_MEM_SRAM_BSS _Alignas(8) uint8_t g_wamr_pool[WAMR_POOL_BYTES];
static NSX_MEM_SRAM_BSS _Alignas(8) uint8_t g_module_slots[2][WASM_MODULE_MAX_BYTES];
NSX_MEM_SRAM_BSS _Alignas(8) wasm_debug_mailbox_t g_wasm_debug_mailbox;

_Static_assert(offsetof(wasm_debug_mailbox_t, bytes) == 16U,
               "J-Link hot-reload mailbox ABI changed");

static void set_error(const char *message) {
    if (message == NULL) {
        g_wasm.last_error[0] = '\0';
        return;
    }
    (void)snprintf(g_wasm.last_error, sizeof(g_wasm.last_error), "%s", message);
}

#if defined(AP510_ENABLE_WASM)
/* Guest ints are wider than the wire: saturate at this boundary so the panel
 * and the KDP mirror agree. A bare cast wraps ((int16_t)70000, (uint8_t)-1)
 * and the two sides would rasterise different values. */
static int16_t saturate_i16(int32_t value) {
    if (value > 32767) {
        return 32767;
    }
    if (value < -32768) {
        return -32768;
    }
    return (int16_t)value;
}

static uint16_t saturate_u16(int32_t value) {
    if (value > 65535) {
        return 65535;
    }
    if (value < 0) {
        return 0;
    }
    return (uint16_t)value;
}

static uint8_t saturate_u8(int32_t value) {
    if (value > 255) {
        return 255;
    }
    if (value < 0) {
        return 0;
    }
    return (uint8_t)value;
}

static void player_clear(wasm_exec_env_t execution_environment, int32_t rgba) {
    (void)execution_environment;
    display_service_begin_frame((uint32_t)rgba);
}

static void player_fill_rect(wasm_exec_env_t execution_environment, int32_t x, int32_t y,
                             int32_t width, int32_t height, int32_t rgba) {
    (void)execution_environment;
    display_service_fill_rect(saturate_i16(x), saturate_i16(y), saturate_u16(width),
                              saturate_u16(height), (uint32_t)rgba);
}

static void player_circle(wasm_exec_env_t execution_environment, int32_t centre_x, int32_t centre_y,
                          int32_t radius, int32_t rgba) {
    (void)execution_environment;
    display_service_circle(saturate_i16(centre_x), saturate_i16(centre_y), saturate_u16(radius),
                           (uint32_t)rgba);
}

/*
 * Primitives below are mirrored to the KDP stream but are not yet rasterised on
 * the device panel: text needs a glyph store and blit needs an image decoder,
 * both of which are their own projects. A sketch using them renders correctly
 * on a connected client and simply omits them locally, which is why they go
 * straight to the encoder rather than through display_service.
 */
static void player_text(wasm_exec_env_t execution_environment, int32_t x, int32_t y,
                        int32_t font_id, int32_t size_px, int32_t rgba, uint32_t utf8_offset,
                        int32_t bytes) {
    wasm_module_inst_t instance = wasm_runtime_get_module_inst(execution_environment);
    kdp_encoder_t *stream = kdp_stream_encoder();
    const char *text;

    if (stream == NULL || bytes <= 0) {
        return;
    }
    /*
     * The offset comes from untrusted guest code, so it must be bounds-checked
     * against the sandbox before it is turned into a native pointer. Without
     * this a sketch could read arbitrary firmware memory straight onto the wire.
     */
    if (!wasm_runtime_validate_app_addr(instance, utf8_offset, (uint32_t)bytes)) {
        return;
    }
    text = (const char *)wasm_runtime_addr_app_to_native(instance, utf8_offset);
    if (text == NULL) {
        return;
    }

    (void)kdp_encode_text(stream, saturate_i16(x), saturate_i16(y), saturate_u8(font_id),
                          saturate_u8(size_px), kdp_rgb565_from_rgba8888((uint32_t)rgba), text,
                          (size_t)bytes);
}

static void player_blit(wasm_exec_env_t execution_environment, int32_t x, int32_t y, int32_t width,
                        int32_t height, int32_t resource_id, int32_t alpha) {
    (void)execution_environment;
    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream == NULL || width <= 0 || height <= 0) {
        return;
    }
    (void)kdp_encode_blit(stream, saturate_i16(x), saturate_i16(y), saturate_u16(width),
                          saturate_u16(height), saturate_u16(resource_id), saturate_u8(alpha));
}

static void player_log_i32(wasm_exec_env_t execution_environment, int32_t value) {
    (void)execution_environment;
    printf("[WASM] %ld\r\n", (long)value);
}

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
static NativeSymbol g_player_symbols[] = {
    {"clear", (void *)player_clear, "(i)", NULL},
    {"fill_rect", (void *)player_fill_rect, "(iiiii)", NULL},
    {"circle", (void *)player_circle, "(iiii)", NULL},
    {"text", (void *)player_text, "(iiiii*~)", NULL},
    {"blit", (void *)player_blit, "(iiiiii)", NULL},
    {"log_i32", (void *)player_log_i32, "(i)", NULL},
};
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static void destroy_module(wasm_exec_env_t execution_environment,
                           wasm_module_inst_t module_instance, wasm_module_t module) {
    if (execution_environment != NULL) {
        wasm_runtime_destroy_exec_env(execution_environment);
    }
    if (module_instance != NULL) {
        wasm_runtime_deinstantiate(module_instance);
    }
    if (module != NULL) {
        wasm_runtime_unload(module);
    }
}
#endif

uint32_t wasm_engine_crc32(const uint8_t *data, size_t size) {
    if (data == NULL && size != 0U) {
        return 0U;
    }

    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (uint32_t bit = 0; bit < 8U; ++bit) {
            const uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

bool wasm_engine_init(void) {
    memset(&g_wasm, 0, sizeof(g_wasm));
    g_wasm.active_slot = 0U;
    g_wasm.staging_slot = 1U;

#if defined(AP510_ENABLE_WASM)
    RuntimeInitArgs arguments;
    memset(&arguments, 0, sizeof(arguments));
    arguments.mem_alloc_type = Alloc_With_Pool;
    arguments.mem_alloc_option.pool.heap_buf = g_wamr_pool;
    arguments.mem_alloc_option.pool.heap_size = sizeof(g_wamr_pool);
    arguments.native_module_name = "player";
    arguments.native_symbols = g_player_symbols;
    arguments.n_native_symbols = (uint32_t)(sizeof(g_player_symbols) / sizeof(g_player_symbols[0]));

    if (!wasm_runtime_full_init(&arguments)) {
        set_error("wasm_runtime_full_init failed");
        return false;
    }
#endif

    g_wasm.initialized = true;
    set_error("");
    return true;
}

wasm_engine_status_t wasm_engine_reload_begin(size_t size, uint32_t crc32) {
    if (!g_wasm.initialized) {
        return WASM_ENGINE_NOT_READY;
    }
    if (size == 0U) {
        return WASM_ENGINE_BAD_ARGUMENT;
    }
    if (size > WASM_MODULE_MAX_BYTES) {
        return WASM_ENGINE_TOO_LARGE;
    }

    g_wasm.staging_slot = (uint8_t)(g_wasm.active_slot ^ 1U);
    g_wasm.staging_size = size;
    g_wasm.staging_received = 0U;
    g_wasm.staging_crc32 = crc32;
    g_wasm.reload_open = true;
    set_error("");
    return WASM_ENGINE_OK;
}

wasm_engine_status_t wasm_engine_reload_write(size_t offset, const uint8_t *data, size_t size) {
    if (!g_wasm.reload_open) {
        return WASM_ENGINE_NOT_READY;
    }
    if (data == NULL || size == 0U || offset != g_wasm.staging_received ||
        size > (g_wasm.staging_size - g_wasm.staging_received)) {
        return WASM_ENGINE_BAD_CHUNK;
    }

    memcpy(&g_module_slots[g_wasm.staging_slot][offset], data, size);
    g_wasm.staging_received += size;
    return WASM_ENGINE_OK;
}

wasm_engine_status_t wasm_engine_reload_commit(void) {
    if (!g_wasm.reload_open || g_wasm.staging_received != g_wasm.staging_size) {
        return WASM_ENGINE_BAD_CHUNK;
    }

    uint8_t *bytes = g_module_slots[g_wasm.staging_slot];
    if (g_wasm.staging_size < 8U || bytes[0] != 0x00U || bytes[1] != 0x61U || bytes[2] != 0x73U ||
        bytes[3] != 0x6dU || bytes[4] != 0x01U || bytes[5] != 0x00U || bytes[6] != 0x00U ||
        bytes[7] != 0x00U) {
        set_error("invalid WebAssembly magic/version");
        return WASM_ENGINE_BAD_HEADER;
    }

    const uint32_t actual_crc = wasm_engine_crc32(bytes, g_wasm.staging_size);
    if (g_wasm.staging_crc32 != 0U && actual_crc != g_wasm.staging_crc32) {
        set_error("WebAssembly upload CRC mismatch");
        return WASM_ENGINE_BAD_CHECKSUM;
    }

#if defined(AP510_ENABLE_WASM)
    char error[WAMR_ERROR_BYTES] = {0};
    wasm_module_t new_module =
        wasm_runtime_load(bytes, (uint32_t)g_wasm.staging_size, error, sizeof(error));
    if (new_module == NULL) {
        set_error(error);
        return WASM_ENGINE_LOAD_FAILED;
    }

    wasm_module_inst_t new_instance = wasm_runtime_instantiate(
        new_module, WAMR_STACK_BYTES, WAMR_APP_HEAP_BYTES, error, sizeof(error));
    if (new_instance == NULL) {
        wasm_runtime_unload(new_module);
        set_error(error);
        return WASM_ENGINE_INSTANTIATE_FAILED;
    }

    wasm_exec_env_t new_environment = wasm_runtime_create_exec_env(new_instance, WAMR_STACK_BYTES);
    wasm_function_inst_t new_setup = wasm_runtime_lookup_function(new_instance, "setup");
    wasm_function_inst_t new_draw = wasm_runtime_lookup_function(new_instance, "draw");
    if (new_environment == NULL || new_draw == NULL) {
        destroy_module(new_environment, new_instance, new_module);
        set_error("module must export draw(i32 elapsed_ms)");
        return WASM_ENGINE_MISSING_DRAW;
    }

    if (new_setup != NULL && !wasm_runtime_call_wasm(new_environment, new_setup, 0U, NULL)) {
        const char *exception = wasm_runtime_get_exception(new_instance);
        set_error(exception == NULL ? "setup trapped" : exception);
        destroy_module(new_environment, new_instance, new_module);
        return WASM_ENGINE_TRAP;
    }

    destroy_module(g_wasm.execution_environment, g_wasm.module_instance, g_wasm.module);
    g_wasm.module = new_module;
    g_wasm.module_instance = new_instance;
    g_wasm.execution_environment = new_environment;
    g_wasm.setup_function = new_setup;
    g_wasm.draw_function = new_draw;
#endif

    g_wasm.active_slot = g_wasm.staging_slot;
    g_wasm.reload_open = false;
    set_error("");
    return WASM_ENGINE_OK;
}

wasm_engine_status_t wasm_engine_load(const uint8_t *data, size_t size) {
    wasm_engine_status_t status = wasm_engine_reload_begin(size, 0U);
    if (status == WASM_ENGINE_OK) {
        status = wasm_engine_reload_write(0U, data, size);
    }
    if (status == WASM_ENGINE_OK) {
        status = wasm_engine_reload_commit();
    }
    return status;
}

void wasm_engine_poll_debug_mailbox(void) {
    if (g_wasm_debug_mailbox.state != 1U) {
        return;
    }

    g_wasm_debug_mailbox.state = 2U;
    wasm_engine_status_t status = WASM_ENGINE_TOO_LARGE;
    if (g_wasm_debug_mailbox.size <= WASM_MODULE_MAX_BYTES) {
        status = wasm_engine_reload_begin(g_wasm_debug_mailbox.size, g_wasm_debug_mailbox.crc32);
        if (status == WASM_ENGINE_OK) {
            status =
                wasm_engine_reload_write(0U, g_wasm_debug_mailbox.bytes, g_wasm_debug_mailbox.size);
        }
        if (status == WASM_ENGINE_OK) {
            status = wasm_engine_reload_commit();
        }
    }
    g_wasm_debug_mailbox.result = (uint32_t)status;
    g_wasm_debug_mailbox.state = status == WASM_ENGINE_OK ? 3U : 0x80000000U;
}

wasm_engine_status_t wasm_engine_tick(uint32_t elapsed_ms) {
    if (!g_wasm.initialized) {
        return WASM_ENGINE_NOT_READY;
    }
#if defined(AP510_ENABLE_WASM)
    if (g_wasm.draw_function == NULL) {
        return WASM_ENGINE_NOT_READY;
    }

    uint32_t arguments[] = {elapsed_ms};
    if (!wasm_runtime_call_wasm(g_wasm.execution_environment, g_wasm.draw_function, 1U,
                                arguments)) {
        const char *exception = wasm_runtime_get_exception(g_wasm.module_instance);
        set_error(exception == NULL ? "draw trapped" : exception);
        return WASM_ENGINE_TRAP;
    }
#else
    (void)elapsed_ms;
#endif
    return WASM_ENGINE_OK;
}

bool wasm_engine_has_module(void) {
#if defined(AP510_ENABLE_WASM)
    return g_wasm.draw_function != NULL;
#else
    return false;
#endif
}

const char *wasm_engine_last_error(void) {
    return g_wasm.last_error;
}
