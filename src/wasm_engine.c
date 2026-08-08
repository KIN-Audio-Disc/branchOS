/* SPDX-License-Identifier: BSD-3-Clause */
#include "wasm_engine.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "display_service.h"
#include "kdp_images.h"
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
static void player_clear(wasm_exec_env_t execution_environment, int32_t rgba) {
    (void)execution_environment;
    display_service_begin_frame((uint32_t)rgba);
}

static void player_fill_rect(wasm_exec_env_t execution_environment, int32_t x, int32_t y,
                             int32_t width, int32_t height, int32_t rgba) {
    (void)execution_environment;
    display_service_fill_rect(x, y, width, height, (uint32_t)rgba);
}

static void player_circle(wasm_exec_env_t execution_environment, int32_t centre_x, int32_t centre_y,
                          int32_t radius, int32_t rgba) {
    (void)execution_environment;
    display_service_circle(centre_x, centre_y, radius, (uint32_t)rgba);
}

/*
 * Text and blit are rasterised on the panel AND mirrored: display_service
 * draws the text run / image into the framebuffer and records the same op to
 * the KDP stream, so the mirror shows exactly what the panel paints.
 */
static void player_text(wasm_exec_env_t execution_environment, int32_t x, int32_t y,
                        int32_t font_id, int32_t size_px, int32_t rgba, uint32_t utf8_offset,
                        int32_t bytes) {
    wasm_module_inst_t instance = wasm_runtime_get_module_inst(execution_environment);
    const char *text;

    if (bytes <= 0) {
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

    display_service_text(x, y, (uint8_t)font_id, (uint8_t)size_px, (uint32_t)rgba, text,
                         (size_t)bytes);
}

static void player_blit(wasm_exec_env_t execution_environment, int32_t x, int32_t y, int32_t width,
                        int32_t height, int32_t resource_id, int32_t alpha) {
    (void)execution_environment;
    if (width <= 0 || height <= 0) {
        return;
    }
    display_service_blit(x, y, width, height, (uint16_t)resource_id, (uint8_t)alpha);
}

static void player_log_i32(wasm_exec_env_t execution_environment, int32_t value) {
    (void)execution_environment;
    printf("[WASM] %ld\r\n", (long)value);
}

/*
 * resource_register: declare a multi-LOD resource for streaming to connected
 * clients (the RES_DECLARE -> RES_CHUNK* -> RES_COMMIT sequence, paced one op
 * per frame behind the live display) and make it drawable on the panel.
 *
 * Sketch side (platform/wasm/player_api.h):
 *   typedef struct {
 *       int32_t  width;   // this LOD's pixel width
 *       int32_t  height;  // this LOD's pixel height
 *       uint32_t offset;  // guest linear-memory offset of this LOD's payload
 *       int32_t  length;  // payload bytes
 *   } player_resource_lod_t;
 *
 *   player_resource_register(resource_id, kind, format, lod_count, lods);
 *
 * `kind` and `format` are the KDP wire constants from src/kdp_protocol.h
 * (kind: image=0, glyph_atlas=1; format: rgb565=0, rgb565a=1, jpeg=2,
 * png=3). `lods` points at `lod_count` descriptors, LOD 0 first; each
 * descriptor's payload lives in the sketch's own WASM linear memory.
 *
 * The payloads are COPIED into firmware-owned static storage before this
 * returns: the resource manager keeps its job pointers for its whole
 * lifetime and a hot reload destroys the WASM module (and its linear
 * memory), so a guest pointer would dangle after the first reload. LOD 0 is
 * streamed first and the chain escalates as the link allows
 * (src/kdp_resource_sender.h). The highest LOD whose format the panel can
 * decode is also registered in the on-device image store, so a later blit()
 * of this resource id draws on the panel.
 *
 * Example (a 16x16 thumbnail and a 32x32 full LOD of an RGB565 disc):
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
#define WASM_RESOURCE_MAX_LOD_BYTES 4096U

/* The chain the manager keeps (no copy), pointing into the payload arena. */
static kdp_resource_job_t g_wasm_resource_jobs[KDP_RESOURCE_SENDER_MAX_LODS];
static NSX_MEM_SRAM_BSS uint8_t
    g_wasm_resource_payloads[KDP_RESOURCE_SENDER_MAX_LODS][WASM_RESOURCE_MAX_LOD_BYTES];

/* Descriptor ABI. Layout must match platform/wasm/player_api.h
 * player_resource_lod_t (16 bytes, 4-byte aligned). */
typedef struct {
    int32_t width;
    int32_t height;
    uint32_t offset;
    int32_t length;
} player_resource_lod_t;

/* Read one 16-byte descriptor byte-wise (strict-alignment safe). */
static void wasm_resource_lod_read(const uint8_t *desc, int32_t *width, int32_t *height,
                                   uint32_t *payload_offset, int32_t *length) {
    (void)memcpy(width, desc + 0, 4U);
    (void)memcpy(height, desc + 4U, 4U);
    (void)memcpy(payload_offset, desc + 8U, 4U);
    (void)memcpy(length, desc + 12U, 4U);
}

/* Payload bytes a job's declared format requires - mirrors the length check
 * in kdp_images_blit() so the panel never keeps a payload that would fail at
 * draw time. */
static uint64_t wasm_resource_payload_bytes(const kdp_resource_job_t *job) {
    const uint64_t pixels = (uint64_t)job->width * (uint64_t)job->height;
    return pixels * 2U + (job->format == (uint8_t)KDP_RES_FMT_RGB565A ? pixels : 0U);
}

/* Pick the highest LOD the panel can draw: decodable format and a payload at
 * least as long as the format requires. Returns false when no LOD qualifies -
 * blit() then draws nothing, the documented behaviour for an undecodable
 * resource. */
static bool wasm_resource_panel_image(const kdp_resource_job_t *jobs, uint8_t lod_count,
                                      kdp_image_t *out) {
    uint8_t i;

    for (i = lod_count; i > 0U; --i) {
        const kdp_resource_job_t *job = &jobs[i - 1U];

        if (!kdp_image_format_supported(job->format)) {
            continue;
        }
        if ((uint64_t)job->byte_length < wasm_resource_payload_bytes(job)) {
            continue;
        }
        if (out != NULL) {
            out->resource_id = job->resource_id;
            out->width = job->width;
            out->height = job->height;
            out->format = job->format;
            out->data = job->data;
            out->byte_length = job->byte_length;
            out->in_use = false; /* the store owns this flag */
        }
        return true;
    }
    return false;
}

static void player_resource_register(wasm_exec_env_t execution_environment, int32_t resource_id,
                                     int32_t kind, int32_t format, int32_t lod_count,
                                     uint32_t lods_offset) {
    wasm_module_inst_t instance = wasm_runtime_get_module_inst(execution_environment);
    const uint8_t *descs;
    uint8_t i;

    if (lod_count < 1 || lod_count > (int32_t)KDP_RESOURCE_SENDER_MAX_LODS) {
        return;
    }
    if (resource_id < 0 || resource_id > 0xFFFF) {
        return;
    }
    if (kind != (int32_t)KDP_RES_KIND_IMAGE && kind != (int32_t)KDP_RES_KIND_GLYPH_ATLAS) {
        return;
    }
    if (format != (int32_t)KDP_RES_FMT_RGB565 && format != (int32_t)KDP_RES_FMT_RGB565A &&
        format != (int32_t)KDP_RES_FMT_JPEG && format != (int32_t)KDP_RES_FMT_PNG) {
        return;
    }

    /*
     * Bounds-check the descriptor table against the sandbox before touching
     * it, exactly like player_text does for its string: the guest could point
     * anywhere in (or out of) linear memory.
     */
    if (!wasm_runtime_validate_app_addr(
            instance, lods_offset, (uint64_t)lod_count * (uint64_t)sizeof(player_resource_lod_t))) {
        return;
    }
    descs = (const uint8_t *)wasm_runtime_addr_app_to_native(instance, lods_offset);
    if (descs == NULL) {
        return;
    }

    /* Pass 1: validate every descriptor and guest payload range up front, so
     * a bad chain is rejected whole and the manager never sees a partial job. */
    for (i = 0U; i < (uint8_t)lod_count; ++i) {
        int32_t width;
        int32_t height;
        uint32_t payload_offset;
        int32_t length;

        wasm_resource_lod_read(&descs[(size_t)i * sizeof(player_resource_lod_t)], &width, &height,
                               &payload_offset, &length);
        if (width <= 0 || height <= 0 || width > 0xFFFF || height > 0xFFFF || length <= 0 ||
            length > (int32_t)WASM_RESOURCE_MAX_LOD_BYTES) {
            return;
        }
        if (!wasm_runtime_validate_app_addr(instance, payload_offset, (uint32_t)length)) {
            return;
        }
    }

    /* Pass 2: copy each payload into firmware-owned static storage and build
     * the job chain the resource manager will stream. */
    for (i = 0U; i < (uint8_t)lod_count; ++i) {
        const uint8_t *desc = &descs[(size_t)i * sizeof(player_resource_lod_t)];
        const uint8_t *src;
        int32_t width;
        int32_t height;
        uint32_t payload_offset;
        int32_t length;

        wasm_resource_lod_read(desc, &width, &height, &payload_offset, &length);
        src = (const uint8_t *)wasm_runtime_addr_app_to_native(instance, payload_offset);
        if (src == NULL) {
            return; /* cannot happen: the range was validated in pass 1 */
        }
        (void)memcpy(g_wasm_resource_payloads[i], src, (size_t)length);

        g_wasm_resource_jobs[i].resource_id = (uint16_t)resource_id;
        g_wasm_resource_jobs[i].kind = (uint8_t)kind;
        g_wasm_resource_jobs[i].lod = i;
        g_wasm_resource_jobs[i].width = (uint16_t)width;
        g_wasm_resource_jobs[i].height = (uint16_t)height;
        g_wasm_resource_jobs[i].format = (uint8_t)format;
        g_wasm_resource_jobs[i].data = g_wasm_resource_payloads[i];
        g_wasm_resource_jobs[i].byte_length = (uint32_t)length;
        g_wasm_resource_jobs[i].crc32 = 0U; /* computed by the sender on start */
    }

    /* Replace any previously declared chain (a hot reload re-runs setup()). */
    display_service_resource_clear();
    if (!display_service_resource_register(g_wasm_resource_jobs, (uint8_t)lod_count)) {
        return;
    }

    /* Panel: register the highest decodable LOD so blit() draws it. */
    {
        kdp_image_t image;

        if (wasm_resource_panel_image(g_wasm_resource_jobs, (uint8_t)lod_count, &image)) {
            (void)kdp_image_store_register(&image);
        }
    }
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
    {"resource_register", (void *)player_resource_register, "(iiii*)", NULL},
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
