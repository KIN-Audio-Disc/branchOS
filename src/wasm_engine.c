/* SPDX-License-Identifier: BSD-3-Clause */
#include "wasm_engine.h"
#include "wasm_engine_abi.h"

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
/*
 * Guest ints arrive as int32 but the panel/wire types are narrower
 * (int16 coordinates, u16 resource ids, u8 font/size/alpha): a bare C cast
 * would wrap (e.g. (int16_t)70000), so saturate at this boundary instead.
 * Display-service takes int32 coordinates and narrows them to int16 for the
 * wire itself, so clamping here to the int16 range makes that narrowing exact.
 */
static int32_t saturate_to_i16(int32_t value) {
    if (value > 32767) {
        return 32767;
    }
    if (value < -32768) {
        return -32768;
    }
    return value;
}

static uint16_t saturate_to_u16(int32_t value) {
    if (value > 65535) {
        return 65535U;
    }
    if (value < 0) {
        return 0U;
    }
    return (uint16_t)value;
}

static uint8_t saturate_to_u8(int32_t value) {
    if (value > 255) {
        return 255U;
    }
    if (value < 0) {
        return 0U;
    }
    return (uint8_t)value;
}

static void player_text(wasm_exec_env_t execution_environment, int32_t x, int32_t y,
                        int32_t font_id, int32_t size_px, int32_t rgba, const char *text,
                        int32_t bytes) {
    (void)execution_environment;

    if (bytes <= 0 || text == NULL) {
        return;
    }
    /*
     * WAMR's wasm_runtime_invoke_native() already translated the '*' pointer
     * parameter from a guest linear-memory offset to a native address and
     * bounds-checked it against the sandbox (the trailing '~' supplies the
     * length). Do NOT call validate_app_addr()/addr_app_to_native() again
     * here - that would validate a host address as a guest offset and always
     * fail.
     */
    display_service_text(saturate_to_i16(x), saturate_to_i16(y), saturate_to_u8(font_id),
                         saturate_to_u8(size_px), (uint32_t)rgba, text, (size_t)bytes);
}

static void player_blit(wasm_exec_env_t execution_environment, int32_t x, int32_t y, int32_t width,
                        int32_t height, int32_t resource_id, int32_t alpha) {
    (void)execution_environment;
    if (width <= 0 || height <= 0) {
        return;
    }
    display_service_blit(saturate_to_i16(x), saturate_to_i16(y), saturate_to_i16(width),
                         saturate_to_i16(height), saturate_to_u16(resource_id),
                         saturate_to_u8(alpha));
}

/*
 * Gyrfalcon v2 sketch ops (docs/GYRFALCON.md section 6), added on the P2
 * WASM surface. Each import routes to the matching display_service op, which
 * records the op to the KDP wire stream on every renderer and rasterises it
 * locally only on the Gyrfalcon path (AP510_RENDERER_GYRFALCON). On the
 * NemaGFX/software path the wire op is still encoded, so the mirror keeps
 * receiving the op while the panel skips it - existing sketches keep their
 * byte-compatible behaviour either way.
 *
 * Pointer parameters are declared with WAMR's '*~' suffix: the runtime
 * translates the guest linear-memory offset to a native pointer AFTER
 * bounds-checking [offset, offset+length) with wasm_runtime_validate_app_addr
 * (see wasm_runtime_invoke_native in core/iwasm/common/wasm_runtime_common.c
 * and the comment on player_text below - do NOT validate a translated pointer
 * as a guest offset again). Gradient stops arrive in the wire layout
 * (u8 pos, u16 colour LE, 3 bytes per stop); the byte length is validated by
 * the runtime and we additionally require count*3 <= stops_bytes before
 * unpacking.
 */

/* The prim layer rasterises at most GFX_PRIM_MAX_STOPS stops per gradient. */
#define GFX_WASM_MAX_STOPS 16U

static void player_fill_rounded_rect(wasm_exec_env_t execution_environment, int32_t x, int32_t y,
                                     int32_t width, int32_t height, int32_t radius, int32_t rgba) {
    (void)execution_environment;
    display_service_round_rect(x, y, width, height, (uint32_t)rgba, radius);
}

static void player_line(wasm_exec_env_t execution_environment, int32_t x0, int32_t y0, int32_t x1,
                        int32_t y1, int32_t width, int32_t rgba) {
    (void)execution_environment;
    if (width < 1) {
        return;
    }
    display_service_line(x0, y0, x1, y1, width, (uint32_t)rgba);
}

static void player_triangle(wasm_exec_env_t execution_environment, int32_t x0, int32_t y0,
                            int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t rgba) {
    (void)execution_environment;
    display_service_triangle(x0, y0, x1, y1, x2, y2, (uint32_t)rgba);
}

/* Unpack `count` wire stops (u8 pos, u16 colour LE, 3 bytes each) from a
 * WAMR-bounds-checked guest buffer into firmware-owned stop structs. Returns
 * false on a malformed/oversized gradient so the op is dropped whole. */
static bool player_gradient_stops(const uint8_t *stops, int32_t stops_bytes, int32_t count,
                                  kdp_gradient_stop_t *out) {
    int32_t i;

    if (stops == NULL || count <= 0 || count > (int32_t)GFX_WASM_MAX_STOPS) {
        return false;
    }
    if (stops_bytes < count * 3) {
        return false;
    }
    for (i = 0; i < count; ++i) {
        out[i].pos = stops[(size_t)i * 3U];
        out[i].colour = (uint16_t)((uint16_t)stops[(size_t)i * 3U + 1U] |
                                   ((uint16_t)stops[(size_t)i * 3U + 2U] << 8));
    }
    return true;
}

static void player_linear_gradient(wasm_exec_env_t execution_environment, int32_t x0, int32_t y0,
                                   int32_t x1, int32_t y1, int32_t count, const uint8_t *stops,
                                   int32_t stops_bytes) {
    kdp_gradient_stop_t local[GFX_WASM_MAX_STOPS];

    (void)execution_environment;
    if (!player_gradient_stops(stops, stops_bytes, count, local)) {
        return;
    }
    display_service_gradient_linear(x0, y0, x1, y1, local, (size_t)count);
}

static void player_radial_gradient(wasm_exec_env_t execution_environment, int32_t cx, int32_t cy,
                                   int32_t r, int32_t count, const uint8_t *stops,
                                   int32_t stops_bytes) {
    kdp_gradient_stop_t local[GFX_WASM_MAX_STOPS];

    (void)execution_environment;
    if (!player_gradient_stops(stops, stops_bytes, count, local)) {
        return;
    }
    display_service_gradient_radial(cx, cy, r, local, (size_t)count);
}

static void player_clip(wasm_exec_env_t execution_environment, int32_t x, int32_t y, int32_t w,
                        int32_t h) {
    (void)execution_environment;
    display_service_clip(x, y, w, h);
}

static void player_clip_reset(wasm_exec_env_t execution_environment) {
    (void)execution_environment;
    display_service_clip_reset();
}

static void player_blend_mode(wasm_exec_env_t execution_environment, int32_t mode) {
    (void)execution_environment;
    display_service_blend_mode(mode);
}

static void player_transform(wasm_exec_env_t execution_environment, const int32_t *matrix,
                             int32_t matrix_bytes) {
    int32_t local[9];

    (void)execution_environment;
    if (matrix == NULL || matrix_bytes < (int32_t)sizeof(local)) {
        return;
    }
    (void)memcpy(local, matrix, sizeof(local));
    display_service_transform(local);
}

static void player_transform_reset(wasm_exec_env_t execution_environment) {
    (void)execution_environment;
    display_service_transform_reset();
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

/* Descriptor ABI — the shared definition now lives in wasm_engine_abi.h and
 * is _Static_assert-pinned against platform/wasm/player_api.h by
 * tests/test_wasm_abi.c (16 bytes, offsets 0/4/8/12). */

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
                                     const player_resource_lod_t *descs) {
    wasm_module_inst_t instance = wasm_runtime_get_module_inst(execution_environment);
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
    if (descs == NULL) {
        return;
    }

    /*
     * WAMR's wasm_runtime_invoke_native() already translated the '*' pointer
     * parameter (the descriptor table) from a guest linear-memory offset to a
     * native address before calling us - do NOT validate/translate `descs`
     * again. The per-LOD payload_offset fields inside each descriptor are
     * guest offsets the sketch stored via (uintptr_t) casts, so those ARE
     * validated and translated below.
     */

    /* Pass 1: validate every descriptor and guest payload range up front, so
     * a bad chain is rejected whole and the manager never sees a partial job. */
    for (i = 0U; i < (uint8_t)lod_count; ++i) {
        int32_t width;
        int32_t height;
        uint32_t payload_offset;
        int32_t length;

        wasm_resource_lod_read((const uint8_t *)&descs[(size_t)i], &width, &height, &payload_offset,
                               &length);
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
        const uint8_t *desc = (const uint8_t *)&descs[(size_t)i];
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
    /* Gyrfalcon v2 sketch ops (docs/GYRFALCON.md section 6). Pointer params
     * use WAMR's '*~' form: the runtime bounds-checks the guest buffer
     * against the trailing byte-length argument before translating it. */
    {"fill_rounded_rect", (void *)player_fill_rounded_rect, "(iiiiii)", NULL},
    {"line", (void *)player_line, "(iiiiii)", NULL},
    {"triangle", (void *)player_triangle, "(iiiiiii)", NULL},
    {"linear_gradient", (void *)player_linear_gradient, "(iiiii*~)", NULL},
    {"radial_gradient", (void *)player_radial_gradient, "(iiii*~)", NULL},
    {"clip", (void *)player_clip, "(iiii)", NULL},
    {"clip_reset", (void *)player_clip_reset, "()", NULL},
    {"blend_mode", (void *)player_blend_mode, "(i)", NULL},
    {"transform", (void *)player_transform, "(*~)", NULL},
    {"transform_reset", (void *)player_transform_reset, "()", NULL},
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
