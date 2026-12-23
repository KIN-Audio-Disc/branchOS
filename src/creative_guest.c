/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_guest.c — the pure-WAMR host: the pinned leafOS CORE wasm and the
 * pinned creative GUEST wasm, both instantiated under WAMR, bridged at the
 * door seam. No native C leafOS translation unit is compiled into this image.
 *
 * WHAT THIS IS. third_party/leafos/dist/leafos-core.wasm is the freestanding
 * core (zero imports; it exports lk_wasm_init/event/tick/frame/state_host and
 * the whole door surface). third_party/leafos/dist/leafos-creative.wasm is the
 * creative guest: it imports 34 doors from module "leafos" and 6 from module
 * "albatross". This file instantiates both in one WAMR runtime:
 *
 *   - each generated core-door wrapper (src/generated/leafos_symbols.c) calls
 *     creative_guest_core_door(), which forwards to the core wasm export of the
 *     same name. A blob door (signature leads with ptr, len) first copies the
 *     guest's bytes into the CORE's own sketch scratch — the core reads only
 *     its own linear memory, so the guest's offset is never handed through;
 *   - the seven host helpers (a guest cannot read the core's memory) are
 *     implemented below against the core's exports: recorder install/stream/
 *     frame, state_read/lane and world_authored;
 *   - the six albatross doors project ONE bound host snapshot through the
 *     core's own media/toggle doors, and answer UNKNOWN / NO_AUTHORITY by name
 *     when nothing is bound.
 *
 * THE FRAME BRACKET. The core's lk_wasm_tick ends its own draw with the core's
 * c_quantize_frame + lk_cost_fill, BEFORE the guest draws. The guest's doors
 * emit into the core's sketch buffer and its present() ends with a flush,
 * which records every closed segment into the core's capture buffer and
 * executes it into the core's RGB888 work plane. The host then closes the
 * bracket with the core's own lk_wasm_replay_ops on that captured whole-frame
 * stream: c_dirty_reset, re-execute (the frame opens with the opaque page
 * clear, so the pixels are identical), c_quantize_frame into the core's own
 * RGB222 fb and lk_cost_fill — so the core's hash exports and cost record
 * describe the frame the guest just drew. If nothing was captured (odd tick,
 * no frame), the pinned gyrfalcon writer packs the core's fb natively as the
 * fallback. The panel pack is gyrfalcon's c_quantize_to(LK_PACK_RGB565) over
 * that work plane (creative_guest_panel_rgb565); frame hash is
 * gfx_hash_frame over the core's fb (identical to lk_wasm_hash_lo/_hi).
 *
 * THE HANDSHAKE. leafos-core.wasm has no lk_wasm_abi export (its pin's export
 * list has none); the handshake number is the generated door table's ABI
 * (tools/sketch-api.json: 524374 = version 8 in the high half, 86 doors in the
 * low half) and the guest's abi() must answer it.
 *
 * ONE BINDING, ONE INSTANCE. WAMR's runtime is refcounted and the door tables
 * are statics registered once, so a second guest would share one set of doors;
 * this file refuses a second live guest (g_active).
 */
#include "creative_guest.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <gyrfalcon.h>
#include <gyrfalcon_color.h>
#include <gyrfalcon_ops.h>

#include <leafos/leafos_abi.generated.h>
#include <leafos/leafos_wire.h>

/* The pin's state_host record (ids, widths and the walk) — the same generated
 * table every other KDP producer here uses, so this file spells no record id. */
#include "kdp_protocol_table.inc"

/*
 * THE WAMR ALLOCATOR POOL.
 *
 * wasm_runtime_full_init takes ONE allocator for the life of the process (it is
 * refcounted; a later caller's arguments are ignored). On the device the pool
 * was 224 KiB of Shared SRAM when the native core owned its own arena outside
 * WAMR. The pure-WAMR host instantiates the pinned core wasm, whose linear
 * memory is 57 pages (3,735,552 B): that does NOT fit a 224 KiB pool.
 * Resizing the device pool is OPEN and blocked on the Apollo510L SDK/linker
 * script (the firmware build cannot be configured while the SDK is absent).
 * The host test uses the system allocator; nothing here hides the gap.
 */
#define CREATIVE_GUEST_WAMR_POOL_BYTES (224U * 1024U)

#if defined(AP510_AS_UI_FIRMWARE)
#include "nsx_mem.h"
static NSX_MEM_SRAM_BSS _Alignas(8) uint8_t g_guest_wamr_pool[CREATIVE_GUEST_WAMR_POOL_BYTES];
#endif

/* The core wasm's framebuffer and work plane geometry (leafos_wasm.h
 * LK_WASM_FRAME_W/H, LK_WASM_FRAME_BYTES, LK_WASM_WORK_BYTES). Checked against
 * the core's own length exports before a pointer is used. */
#define CREATIVE_FRAME_W 240
#define CREATIVE_FRAME_H 240
#define CREATIVE_FRAME_BYTES (CREATIVE_FRAME_W * CREATIVE_FRAME_H)
#define CREATIVE_WORK_BYTES (CREATIVE_FRAME_W * CREATIVE_FRAME_H * 3)

/* The guest's 30 Hz presentation gate: present() answers -5 for a tick the
 * loop did not present (odd, negative or repeated). It is the module's own
 * number, named here rather than compared as a literal. */
#define CREATIVE_GUEST_REFUSED_TICK (-5)

/* A bridged door refusal: gyrfalcon's own GFX_OP_BAD_ARG (a bad guest blob
 * pointer/length, or no usable core), never a silent zero. */
#define CREATIVE_CORE_DOOR_REFUSED GFX_OP_BAD_ARG

/*
 * THE WIRE CRC CONTRACT (leafos_wire.h). The C-free leafOS tree ships the
 * header contract only — the TU that defined these helpers is gone with the C
 * core — so this image implements the same little-endian helpers and the same
 * reflected CRC-32 (poly 0xEDB88320, init/final 0xFFFFFFFF) the authored-world
 * record was encoded with, and checks the record's trailing CRC once.
 */
void lk_wire_put_u16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

void lk_wire_put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

uint32_t lk_wire_get_u16(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

uint32_t lk_wire_get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint32_t lk_wire_crc_step(uint32_t crc, const uint8_t *buf, size_t n) {
    size_t i;
    int bit;

    for (i = 0U; i < n; ++i) {
        crc ^= (uint32_t)buf[i];
        for (bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (LK_WIRE_CRC_POLY & (uint32_t)(-(int32_t)(crc & 1U)));
        }
    }
    return crc;
}

uint32_t lk_wire_crc32(const uint8_t *buf, size_t n) {
    return lk_wire_crc_step(LK_WIRE_CRC_INIT, buf, n) ^ 0xFFFFFFFFU;
}

/*
 * THE AUTHORED-WORLD RECORD the guest publishes through lk_wasm_world_authored.
 *
 * One bounded host-side record, copied VERBATIM from the guest's bytes; the
 * door and its two views answer the ABI 524374 contract. append_state_host
 * mirrors the leafOS-authored state_host ids out of these bytes and never
 * decides their values. The record is reset with the guest instance so a
 * previous guest's facts cannot outlive it.
 */
static uint8_t g_authored_record[CREATIVE_GUEST_AUTHORED_BYTES];
static int32_t g_authored_len;
static int32_t g_authored_present;
static bool g_authored_published;

static void authored_reset(void) {
    memset(g_authored_record, 0, sizeof(g_authored_record));
    g_authored_len = 0;
    g_authored_present = 0;
    g_authored_published = false;
}

/* THE ONE BOUND ALBATROSS SNAPSHOT. The authority and its projection are
 * supplied by the host that owns the transport; this file holds no state
 * machine, no clock and no second identity. */
static lk_alb_facts_t g_alb_facts;
static creative_alb_name_fn g_alb_refusal_name;
static creative_alb_toggle_fn g_alb_toggle;
static bool g_alb_bound;
static bool g_alb_projected;
static int g_alb_code = LK_ALB_NO_AUTHORITY;
static const char *g_alb_refusal = "NO_AUTHORITY";

/* The eight leafOS-authored state_host fields, as parsed from the guest's ONE
 * authored TLV+CRC record. Each `has_*` flag records whether the id was
 * PRESENT in the record: an absent field is omitted from the lane (the guest's
 * documented default), never invented here. */
typedef struct {
    bool has_media_status;
    bool has_media_release_id;
    bool has_media_track_no;
    bool has_queue_index;
    bool has_queue_count;
    bool has_queue_repeat;
    bool has_queue_context;
    bool has_media_refusal;
    uint8_t media_status;
    uint32_t media_release_id;
    uint16_t media_track_no;
    uint16_t queue_index;
    uint16_t queue_count;
    uint8_t queue_repeat;
    uint8_t queue_context;
    uint8_t media_refusal;
} authored_mirror_t;

/* Parse the latest published authored record with the PIN'S OWN walk:
 *   - the record is TLV bytes followed by a little-endian CRC-32; the CRC is
 *     checked with leafos_wire.h's lk_wire_crc32 (the same poly/init/final
 *     leafOS's world_author.ts encodes), so a corrupt record is refused whole;
 *   - each table validates its own known ids/widths across the span: the
 *     state_core table pass validates ids 1..23 and skips the state_host ids
 *     by their wire width, and the state_host pass validates 64..84 and skips
 *     the core ids — together the whole walk is the pin's schema, never a
 *     hand-typed id or width;
 *   - the mirror takes the eight leafOS-authored ids (70,71,72,75,76,77,78,79)
 *     exactly as the guest wrote them. Host-fact ids (73,74,80..84) are never
 *     encoded by leafOS and are ignored if a record somehow carries them. */
static bool authored_mirror_read(authored_mirror_t *out) {
    const kdp_record_field *core_fields;
    const kdp_record_field *host_fields;
    size_t core_count = 0U;
    size_t host_count = 0U;
    size_t record_len;
    kdp_record_reader reader;
    uint8_t id;
    uint8_t width;
    const uint8_t *value;
    int rc;

    memset(out, 0, sizeof(*out));
    if (!g_authored_published || g_authored_present == 0 || g_authored_len < 4) {
        return false;
    }
    record_len = (size_t)g_authored_len - 4U;
    if (lk_wire_crc32(g_authored_record, record_len) !=
        lk_wire_get_u32(g_authored_record + record_len)) {
        return false;
    }
    core_fields = kdp_record_table(KDP_OP_STATE_CORE, &core_count);
    host_fields = kdp_record_table(KDP_OP_STATE_HOST, &host_count);
    if (core_fields == NULL || host_fields == NULL) {
        return false;
    }
    if (kdp_record_span(g_authored_record, record_len, core_fields, core_count, NULL) !=
            (int)KDP_RECORD_OK ||
        kdp_record_span(g_authored_record, record_len, host_fields, host_count, NULL) !=
            (int)KDP_RECORD_OK) {
        return false;
    }
    reader.buf = g_authored_record;
    reader.len = record_len;
    reader.at = 0U;
    while ((rc = kdp_record_next(&reader, host_fields, host_count, &id, &width, &value)) == 1) {
        uint32_t raw = kdp_record_get_u(value, width);

        switch (id) {
        case KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS:
            out->has_media_status = true;
            out->media_status = (uint8_t)raw;
            break;
        case KDP_RECORD_STATE_HOST_ID_MEDIA_RELEASE_ID:
            out->has_media_release_id = true;
            out->media_release_id = raw;
            break;
        case KDP_RECORD_STATE_HOST_ID_MEDIA_TRACK_NO:
            out->has_media_track_no = true;
            out->media_track_no = (uint16_t)raw;
            break;
        case KDP_RECORD_STATE_HOST_ID_QUEUE_INDEX:
            out->has_queue_index = true;
            out->queue_index = (uint16_t)raw;
            break;
        case KDP_RECORD_STATE_HOST_ID_QUEUE_COUNT:
            out->has_queue_count = true;
            out->queue_count = (uint16_t)raw;
            break;
        case KDP_RECORD_STATE_HOST_ID_QUEUE_REPEAT:
            out->has_queue_repeat = true;
            out->queue_repeat = (uint8_t)raw;
            break;
        case KDP_RECORD_STATE_HOST_ID_QUEUE_CONTEXT:
            out->has_queue_context = true;
            out->queue_context = (uint8_t)raw;
            break;
        case KDP_RECORD_STATE_HOST_ID_MEDIA_REFUSAL:
            out->has_media_refusal = true;
            out->media_refusal = (uint8_t)raw;
            break;
        default:
            break;
        }
    }
    return rc == 0;
}

/* Write one mirrored value through its GENERATED width (kdp_protocol_table.inc):
 * the id and the width both come from the pin's table, never hand-typed. */
static int put_record_field(kdp_record_writer *writer, const kdp_record_field *fields, size_t count,
                            uint8_t id, uint32_t value) {
    const kdp_record_field *field = kdp_record_find(fields, count, id);

    if (field == NULL) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    if (field->width == 1U) {
        return kdp_record_put_u8(writer, id, (uint8_t)value);
    }
    if (field->width == 2U) {
        return kdp_record_put_u16(writer, id, (uint16_t)value);
    }
    if (field->width == 4U) {
        return kdp_record_put_u32(writer, id, value);
    }
    return (int)KDP_RECORD_BAD_ARG;
}

/* The one guest the copy-out doors can reach: the door tables are statics
 * registered once with the WAMR runtime, so one instance answers for them. */
static creative_guest_t *g_active;
static bool g_runtime_ready;
static bool g_doors_registered;

static const char *const g_core_fn_names[CREATIVE_CORE_FN_COUNT] = {
    [CREATIVE_CORE_INIT] = "lk_wasm_init",
    [CREATIVE_CORE_EVENT] = "lk_wasm_event",
    [CREATIVE_CORE_TICK] = "lk_wasm_tick",
    [CREATIVE_CORE_TICK_INDEX] = "lk_wasm_tick_index",
    [CREATIVE_CORE_FRAME] = "lk_wasm_frame",
    [CREATIVE_CORE_FRAME_LEN] = "lk_wasm_frame_len",
    [CREATIVE_CORE_WORK] = "lk_wasm_work",
    [CREATIVE_CORE_WORK_LEN] = "lk_wasm_work_len",
    [CREATIVE_CORE_HASH_LO] = "lk_wasm_hash_lo",
    [CREATIVE_CORE_HASH_HI] = "lk_wasm_hash_hi",
    [CREATIVE_CORE_STATE_PTR] = "lk_wasm_state_ptr",
    [CREATIVE_CORE_STATE_LEN] = "lk_wasm_state_len",
    [CREATIVE_CORE_STATE_CORE_LEN] = "lk_wasm_state_core_len",
    [CREATIVE_CORE_STATE_HOST] = "lk_wasm_state_host",
    [CREATIVE_CORE_TOKEN_GET] = "lk_wasm_token_get",
    [CREATIVE_CORE_LAYER_VISIBLE_GET] = "lk_wasm_layer_visible_get",
    [CREATIVE_CORE_HEAP_BASE] = "lk_wasm_heap_base",
    [CREATIVE_CORE_SKETCH_SCRATCH_PTR] = "lk_wasm_sketch_scratch_ptr",
    [CREATIVE_CORE_SKETCH_SCRATCH_CAP] = "lk_wasm_sketch_scratch_cap",
    [CREATIVE_CORE_SKETCH_FLUSH] = "lk_wasm_sketch_flush",
    [CREATIVE_CORE_CAPTURE_PTR] = "lk_wasm_sketch_capture_ptr",
    [CREATIVE_CORE_CAPTURE_CAP] = "lk_wasm_sketch_capture_cap",
    [CREATIVE_CORE_CAPTURE_LEN] = "lk_wasm_sketch_capture_len",
    [CREATIVE_CORE_CAPTURE_OVERFLOW] = "lk_wasm_sketch_capture_overflow",
    [CREATIVE_CORE_CAPTURE_SET] = "lk_wasm_sketch_capture_set",
    [CREATIVE_CORE_SKETCH] = "lk_wasm_sketch",
    [CREATIVE_CORE_SKETCH_LEN] = "lk_wasm_sketch_len",
    [CREATIVE_CORE_SKETCH_SEQ] = "lk_wasm_sketch_seq",
    [CREATIVE_CORE_GFX_OPS] = "lk_wasm_gfx_ops",
    [CREATIVE_CORE_TOUCHED_PIXELS] = "lk_wasm_touched_pixels",
    [CREATIVE_CORE_DIRTY_LINES] = "lk_wasm_dirty_lines",
    [CREATIVE_CORE_PANEL_BYTES] = "lk_wasm_panel_bytes",
    [CREATIVE_CORE_CYCLES] = "lk_wasm_cycles",
    [CREATIVE_CORE_AUDIO_MARGIN] = "lk_wasm_audio_margin",
    [CREATIVE_CORE_POWER] = "lk_wasm_power",
    [CREATIVE_CORE_REPLAY_OPS] = "lk_wasm_replay_ops",
    [CREATIVE_CORE_PLAYING] = "lk_wasm_playing",
    [CREATIVE_CORE_ALB_MS_TO_S] = "lk_wasm_alb_ms_to_s",
    [CREATIVE_CORE_MEDIA_SET] = "lk_wasm_media_set",
    [CREATIVE_CORE_MEDIA_DURATION] = "lk_wasm_media_duration",
    [CREATIVE_CORE_MEDIA_POSITION] = "lk_wasm_media_position",
    [CREATIVE_CORE_TOGGLE_PLAY] = "lk_wasm_toggle_play",
};

static void copy_text(char *dst, size_t cap, const char *src) {
    size_t i = 0U;

    if (dst == NULL || cap == 0U) {
        return;
    }
    if (src != NULL) {
        while (i + 1U < cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

static size_t append_text(char *dst, size_t cap, size_t at, const char *src) {
    if (src == NULL || cap == 0U) {
        return at;
    }
    while (at + 1U < cap && *src != '\0') {
        dst[at] = *src;
        ++at;
        ++src;
    }
    dst[at] = '\0';
    return at;
}

static size_t append_u32(char *dst, size_t cap, size_t at, uint32_t value) {
    char digits[10];
    size_t count = 0U;

    do {
        digits[count] = (char)('0' + (char)(value % 10U));
        value /= 10U;
        ++count;
    } while (value != 0U && count < sizeof(digits));
    while (count > 0U && at + 1U < cap) {
        --count;
        dst[at] = digits[count];
        ++at;
    }
    if (at < cap) {
        dst[at] = '\0';
    }
    return at;
}

static void set_refusal(creative_guest_t *guest, const char *text) {
    if (guest == NULL) {
        return;
    }
    copy_text(guest->refusal, sizeof(guest->refusal), text);
}

static void set_prefixed_refusal(creative_guest_t *guest, const char *prefix, const char *name) {
    size_t at;

    if (guest == NULL) {
        return;
    }
    at = append_text(guest->refusal, sizeof(guest->refusal), 0U, prefix);
    (void)append_text(guest->refusal, sizeof(guest->refusal), at, name);
}

static void set_abi_refusal(creative_guest_t *guest, uint32_t guest_abi, uint32_t core_abi) {
    size_t at;

    if (guest == NULL) {
        return;
    }
    at = append_text(guest->refusal, sizeof(guest->refusal), 0U, "ABI ");
    at = append_u32(guest->refusal, sizeof(guest->refusal), at, guest_abi);
    at = append_text(guest->refusal, sizeof(guest->refusal), at, " != ");
    (void)append_u32(guest->refusal, sizeof(guest->refusal), at, core_abi);
}

/* ---- WAMR memory helpers ------------------------------------------------ */

static uint64_t module_memory_bytes(wasm_module_inst_t instance) {
    wasm_memory_inst_t memory;

    if (instance == NULL) {
        return 0U;
    }
    memory = wasm_runtime_get_default_memory(instance);
    if (memory == NULL) {
        return 0U;
    }
    return wasm_memory_get_cur_page_count(memory) * wasm_memory_get_bytes_per_page(memory);
}

/* A host pointer to `len` bytes at `offset` in one instance's linear memory,
 * or NULL when the range is outside it. This is the bounds check that sets NO
 * WAMR exception (wasm_runtime_validate_app_addr would set one and trap the
 * module's next call). */
static uint8_t *memory_at(wasm_module_inst_t instance, uint32_t offset, uint32_t len) {
    if (instance == NULL || (uint64_t)offset + (uint64_t)len > module_memory_bytes(instance)) {
        return NULL;
    }
    return wasm_runtime_addr_app_to_native(instance, offset);
}

static uint8_t *guest_at(const creative_guest_t *guest, uint32_t offset, uint32_t len) {
    return guest != NULL ? memory_at(guest->instance, offset, len) : NULL;
}

static uint8_t *core_at(const creative_guest_t *guest, uint32_t offset, uint32_t len) {
    return guest != NULL ? memory_at(guest->core_instance, offset, len) : NULL;
}

/* ---- calling the core wasm exports -------------------------------------- */

static bool core_call(creative_guest_t *guest, creative_core_fn_t fn, uint32_t argc,
                      uint32_t *argv) {
    wasm_function_inst_t function;

    if (guest == NULL || guest->core_instance == NULL || guest->core_env == NULL ||
        fn >= CREATIVE_CORE_FN_COUNT) {
        return false;
    }
    function = guest->core_fns[fn];
    if (function == NULL) {
        return false;
    }
    if (!wasm_runtime_call_wasm(guest->core_env, function, argc, argv)) {
        wasm_runtime_clear_exception(guest->core_instance);
        return false;
    }
    return true;
}

/* A core export that takes no arguments and returns one i32/u32 word. */
static bool core_get(creative_guest_t *guest, creative_core_fn_t fn, uint32_t *out) {
    uint32_t argv[1] = {0U};

    if (out == NULL) {
        return false;
    }
    if (!core_call(guest, fn, 0U, argv)) {
        return false;
    }
    *out = argv[0];
    return true;
}

static int32_t core_get_i32(creative_guest_t *guest, creative_core_fn_t fn, int32_t fallback) {
    uint32_t value = 0U;

    return core_get(guest, fn, &value) ? (int32_t)value : fallback;
}

static bool core_call1(creative_guest_t *guest, creative_core_fn_t fn, uint32_t a0, uint32_t *out) {
    uint32_t argv[1];

    argv[0] = a0;
    if (!core_call(guest, fn, 1U, argv)) {
        return false;
    }
    if (out != NULL) {
        *out = argv[0];
    }
    return true;
}

static bool core_call2(creative_guest_t *guest, creative_core_fn_t fn, uint32_t a0, uint32_t a1,
                       uint32_t *out) {
    uint32_t argv[2];

    argv[0] = a0;
    argv[1] = a1;
    if (!core_call(guest, fn, 2U, argv)) {
        return false;
    }
    if (out != NULL) {
        *out = argv[0];
    }
    return true;
}

/* ---- the state lane / frame helpers ------------------------------------- */

/* One lane's byte count, or 0 when the bytes at `at` are not a complete
 * (opcode, length, record) lane. The core emits these headers itself, so the
 * host walks them instead of decoding any field. */
static int32_t lane_len(const uint8_t *buf, int32_t total, int32_t at, uint8_t op) {
    int32_t len;

    if (buf == NULL || at < 0 || at + 2 > total || buf[at] != op) {
        return 0;
    }
    len = (int32_t)buf[at + 1];
    return (at + 2 + len <= total) ? 2 + len : 0;
}

/* ---- the albatross projection ------------------------------------------- */

bool creative_guest_bind_albatross(const lk_alb_facts_t *facts, creative_alb_name_fn refusal_name,
                                   creative_alb_toggle_fn toggle) {
    creative_guest_unbind_albatross();
    if (facts == NULL || refusal_name == NULL || toggle == NULL) {
        return false;
    }
    g_alb_facts = *facts;
    g_alb_refusal_name = refusal_name;
    g_alb_toggle = toggle;
    g_alb_bound = true;
    g_alb_code = LK_ALB_OK;
    g_alb_refusal = "";
    return true;
}

void creative_guest_unbind_albatross(void) {
    memset(&g_alb_facts, 0, sizeof(g_alb_facts));
    g_alb_refusal_name = NULL;
    g_alb_toggle = NULL;
    g_alb_bound = false;
    g_alb_projected = false;
    g_alb_code = LK_ALB_NO_AUTHORITY;
    g_alb_refusal = "NO_AUTHORITY";
}

const char *creative_guest_albatross_refusal(void) {
    return g_alb_refusal;
}

/* Project ONCE per binding. An unresolved pair and an unbound authority are
 * named before any core byte is written; the conversion and the media write
 * are the core's own doors (lk_wasm_alb_ms_to_s, lk_wasm_media_set), so no
 * second conversion lives in this host. */
static int project_albatross(void) {
    creative_guest_t *guest = g_active;
    uint32_t arg[2];
    int32_t position_s;
    int32_t duration_s;

    if (!g_alb_bound) {
        g_alb_refusal = "NO_AUTHORITY";
        return LK_ALB_NO_AUTHORITY;
    }
    if (g_alb_projected) {
        return g_alb_code;
    }
    if (!g_alb_facts.has_track || g_alb_facts.release_id == 0U || g_alb_facts.track_no == 0U) {
        g_alb_code = LK_ALB_UNRESOLVED_PAIR;
    } else if (g_alb_facts.status == LK_ALB_IDLE || g_alb_facts.status == LK_ALB_UNAVAILABLE ||
               guest == NULL || guest->core_instance == NULL) {
        g_alb_code = LK_ALB_NO_AUTHORITY;
    } else {
        /* The core's own ms->s forward needs one i32 millisecond count. A
         * position outside that domain is UNKNOWN_TIME, never a wrapped
         * negative second. */
        if (g_alb_facts.position_ms < 0 || g_alb_facts.position_ms > (int64_t)INT32_MAX) {
            g_alb_code = LK_ALB_UNKNOWN_TIME;
        } else {
            uint32_t ms = (uint32_t)(int32_t)g_alb_facts.position_ms;

            if (!core_call1(guest, CREATIVE_CORE_ALB_MS_TO_S, ms, (uint32_t *)&position_s) ||
                position_s < 0) {
                g_alb_code = LK_ALB_UNKNOWN_TIME;
            } else {
                if (g_alb_facts.duration_ms < 0) {
                    duration_s = -1;
                } else if (g_alb_facts.duration_ms > (int64_t)INT32_MAX) {
                    duration_s = INT32_MAX / 1000;
                } else {
                    uint32_t dms = (uint32_t)(int32_t)g_alb_facts.duration_ms;
                    uint32_t ds = 0U;

                    duration_s =
                        core_call1(guest, CREATIVE_CORE_ALB_MS_TO_S, dms, &ds) ? (int32_t)ds : -1;
                }
                arg[0] = (uint32_t)duration_s;
                arg[1] = (uint32_t)position_s;
                if (core_call(guest, CREATIVE_CORE_MEDIA_SET, 2U, arg)) {
                    g_alb_projected = true;
                    g_alb_code = LK_ALB_OK;
                } else {
                    g_alb_code = LK_ALB_NO_AUTHORITY;
                }
            }
        }
    }
    g_alb_refusal = g_alb_code == LK_ALB_OK ? "" : g_alb_refusal_name(g_alb_code);
    return g_alb_code;
}

/*
 * THE SIX ALBATROSS DOORS: three served by ONE bound projection, and the
 * ping-pong control doors bound as named refusals in an image with no transport.
 *
 * -1 is UNKNOWN (and the control door's NO_AUTHORITY); it is never a fake
 * zero. A measured pair is read back from the core the projection wrote, and
 * one ring tap is one authority verb plus ONE status projection.
 */
int32_t alb_as_media_duration(void) {
    return project_albatross() == LK_ALB_OK
               ? core_get_i32(g_active, CREATIVE_CORE_MEDIA_DURATION, ALB_UNKNOWN_MS)
               : ALB_UNKNOWN_MS;
}

int32_t alb_as_media_position(void) {
    int32_t duration;

    if (project_albatross() != LK_ALB_OK) {
        return ALB_UNKNOWN_POSITION;
    }
    duration = core_get_i32(g_active, CREATIVE_CORE_MEDIA_DURATION, -1);
    if (duration < 0) {
        return ALB_UNKNOWN_POSITION;
    }
    return core_get_i32(g_active, CREATIVE_CORE_MEDIA_POSITION, ALB_UNKNOWN_POSITION);
}

int32_t alb_as_toggle(void) {
    int32_t status;
    int32_t want;
    int32_t current;
    uint32_t toggled = 0U;

    if (project_albatross() != LK_ALB_OK) {
        return ALB_NO_AUTHORITY;
    }
    status = g_alb_toggle();
    if (status != LK_ALB_PLAYING && status != LK_ALB_PAUSED) {
        g_alb_refusal = "NO_AUTHORITY";
        return ALB_NO_AUTHORITY;
    }
    want = status == LK_ALB_PLAYING ? 1 : 0;
    current = core_get_i32(g_active, CREATIVE_CORE_PLAYING, -1);
    if (current < 0) {
        g_alb_refusal = "NO_AUTHORITY";
        return ALB_NO_AUTHORITY;
    }
    if (current != want) {
        if (!core_call1(g_active, CREATIVE_CORE_TOGGLE_PLAY, 0U, &toggled)) {
            g_alb_refusal = "NO_AUTHORITY";
            return ALB_NO_AUTHORITY;
        }
        current = core_get_i32(g_active, CREATIVE_CORE_PLAYING, -1);
    }
    if (current != want) {
        g_alb_refusal = "NO_AUTHORITY";
        return ALB_NO_AUTHORITY;
    }
    g_alb_refusal = "";
    return current;
}

/*
 * PING-PONG DOORS. The guest binds them outside the leafos handshake table;
 * the firmware image compiles no noctilio transport and no ping-pong
 * controller, so each door answers NO_AUTHORITY (-1) by name. A zero here
 * would tell a page a controller was active when none exists — the exact
 * silent-success defect the sentinel exists to prevent.
 */
int32_t alb_as_pingpong_start(int32_t start_track, int32_t fade_ms) {
    (void)start_track;
    (void)fade_ms;
    g_alb_refusal = "NO_AUTHORITY";
    return ALB_NO_AUTHORITY;
}

int32_t alb_as_pingpong_stop(void) {
    g_alb_refusal = "NO_AUTHORITY";
    return ALB_NO_AUTHORITY;
}

int32_t alb_as_pingpong_status(void) {
    g_alb_refusal = "NO_AUTHORITY";
    return ALB_NO_AUTHORITY;
}

/*
 * Start WAMR and register the door tables, ONCE.
 *
 * wasm_runtime_full_init is REFCOUNTED: a second call only increments the
 * count and its arguments are IGNORED, so whoever initialises first owns the
 * allocator. The door tables are registered exactly once, after the runtime
 * exists, because wasm_runtime_register_natives sorts the array in place and
 * keeps the pointer for the life of the process.
 */
static bool runtime_init(void) {
    RuntimeInitArgs args;

    if (g_runtime_ready) {
        return true;
    }
    memset(&args, 0, sizeof(args));
#if defined(AP510_AS_UI_FIRMWARE)
    args.mem_alloc_type = Alloc_With_Pool;
    args.mem_alloc_option.pool.heap_buf = g_guest_wamr_pool;
    args.mem_alloc_option.pool.heap_size = (uint32_t)sizeof(g_guest_wamr_pool);
#else
    args.mem_alloc_type = Alloc_With_System_Allocator;
#endif
    args.native_symbols = NULL;
    args.n_native_symbols = 0U;
    if (!wasm_runtime_full_init(&args)) {
        return false;
    }
    if (!g_doors_registered) {
        size_t count = 0U;
        NativeSymbol *doors = leafos_door_table(&count);
        size_t albatross_count = 0U;
        NativeSymbol *albatross = albatross_door_table(&albatross_count);

        if (doors == NULL || count == 0U) {
            return false;
        }
        if (!wasm_runtime_register_natives(leafos_door_module(), doors, (uint32_t)count)) {
            return false;
        }
        if (albatross == NULL || albatross_count == 0U) {
            return false;
        }
        if (!wasm_runtime_register_natives(albatross_door_module(), albatross,
                                           (uint32_t)albatross_count)) {
            return false;
        }
        g_doors_registered = true;
    }
    g_runtime_ready = true;
    return true;
}

static void release(creative_guest_t *guest) {
    if (guest == NULL) {
        return;
    }
    if (g_active == guest) {
        g_active = NULL;
        authored_reset();
    }
    if (guest->env != NULL) {
        wasm_runtime_destroy_exec_env(guest->env);
        guest->env = NULL;
    }
    if (guest->instance != NULL) {
        wasm_runtime_deinstantiate(guest->instance);
        guest->instance = NULL;
    }
    if (guest->module != NULL) {
        wasm_runtime_unload(guest->module);
        guest->module = NULL;
    }
    if (guest->core_env != NULL) {
        wasm_runtime_destroy_exec_env(guest->core_env);
        guest->core_env = NULL;
    }
    if (guest->core_instance != NULL) {
        wasm_runtime_deinstantiate(guest->core_instance);
        guest->core_instance = NULL;
    }
    if (guest->core_module != NULL) {
        wasm_runtime_unload(guest->core_module);
        guest->core_module = NULL;
    }
    memset((void *)guest->core_fns, 0, sizeof(guest->core_fns));
    memset((void *)guest->core_door_fns, 0, sizeof(guest->core_door_fns));
    guest->core_scratch_ptr = 0U;
    guest->core_scratch_cap = 0;
    guest->present = NULL;
    guest->abi = NULL;
    guest->ready = false;
}

/*
 * Refuse a device-incompatible guest BEFORE instantiate, by name.
 *
 * A REFUSED DOOR is one whose C implementation RETAINS a guest-supplied offset
 * (cover_bind, text_bind, atlas_bind, pack_bind) or stages into bridge statics
 * (sketch_capture_set), plus the retired fill/stroke doors the pin refuses.
 * WAMR may move linear memory on growth, so a retained offset can go stale and
 * the door would draw from the wrong bytes — a wrong picture instead of a
 * refusal. The list is the pin's (sketch-api.json refusedDoors) and reaches
 * this file through the generated table, so it cannot drift from the door
 * surface.
 *
 * An import from any module other than "leafos", or one that is not a
 * function, is refused by name too. The ONE exception is the named six from
 * module "albatross", bound by src/generated/albatross_symbols.c to the honest
 * unbound answers above. A seventh name or a second foreign module is still a
 * refusal — there is no generic env shim on this device.
 */
static bool imports_a_refused_door(creative_guest_t *guest, creative_guest_status_t *status) {
    int32_t count;
    int32_t i;

    count = wasm_runtime_get_import_count(guest->module);
    if (count < 0) {
        set_refusal(guest, "IMPORT LIST");
        *status = CREATIVE_GUEST_ERR_MODULE;
        return true;
    }
    for (i = 0; i < count; ++i) {
        wasm_import_t import_type;
        const char *module;

        memset(&import_type, 0, sizeof(import_type));
        wasm_runtime_get_import_type(guest->module, i, &import_type);
        module = import_type.module_name;
        if (module == NULL || import_type.name == NULL) {
            set_refusal(guest, "IMPORT NAME");
            *status = CREATIVE_GUEST_ERR_MODULE;
            return true;
        }
        if (import_type.kind != WASM_IMPORT_EXPORT_KIND_FUNC) {
            set_prefixed_refusal(guest, "IMPORT KIND ", import_type.name);
            *status = CREATIVE_GUEST_REFUSED_IMPORT;
            return true;
        }
        if (strcmp(module, albatross_door_module()) == 0) {
            if (!albatross_door_named(import_type.name)) {
                set_prefixed_refusal(guest, "ALBATROSS DOOR ", import_type.name);
                *status = CREATIVE_GUEST_REFUSED_IMPORT;
                return true;
            }
            continue;
        }
        if (strcmp(module, leafos_door_module()) != 0) {
            set_prefixed_refusal(guest, "IMPORT MODULE ", module);
            *status = CREATIVE_GUEST_REFUSED_IMPORT;
            return true;
        }
        if (leafos_door_refused(import_type.name)) {
            /* The name, and nothing else: the refusal IS the door. */
            set_refusal(guest, import_type.name);
            *status = CREATIVE_GUEST_REFUSED_DOOR;
            return true;
        }
    }
    return false;
}

static bool call_i32(creative_guest_t *guest, wasm_function_inst_t function, uint32_t argc,
                     int32_t *value) {
    uint32_t argv[2] = {0U, 0U};
    uint32_t i;

    if (function == NULL || argc > 2U || value == NULL) {
        return false;
    }
    argv[0] = (uint32_t)*value;
    for (i = 1U; i < argc; ++i) {
        argv[i] = 0U;
    }
    if (!wasm_runtime_call_wasm(guest->env, function, argc, argv)) {
        return false;
    }
    *value = (int32_t)argv[0];
    return true;
}

/* Load the pinned core wasm, instantiate it (zero imports), look up every
 * export this host calls and run lk_wasm_init. Every refusal names itself. */
static bool load_core(creative_guest_t *guest) {
    char error[CREATIVE_GUEST_ERROR_BYTES];
    int32_t imports;
    int32_t i;
    uint32_t value = 0U;

    memcpy(guest->core_module_bytes, g_leafos_core_wasm, (size_t)LEAFOS_CORE_WASM_BYTES);
    memset(error, 0, sizeof(error));
    guest->core_module =
        wasm_runtime_load(guest->core_module_bytes, LEAFOS_CORE_WASM_BYTES, error, sizeof(error));
    if (guest->core_module == NULL) {
        set_refusal(guest, error[0] != '\0' ? error : "CORE MODULE");
        guest->status = CREATIVE_GUEST_REFUSED_CORE;
        return false;
    }
    imports = wasm_runtime_get_import_count(guest->core_module);
    if (imports != (int32_t)LEAFOS_CORE_WASM_IMPORT_COUNT) {
        set_refusal(guest, "CORE IMPORTS");
        guest->status = CREATIVE_GUEST_REFUSED_CORE;
        return false;
    }
    memset(error, 0, sizeof(error));
    guest->core_instance =
        wasm_runtime_instantiate(guest->core_module, CREATIVE_GUEST_CORE_WAMR_STACK_BYTES,
                                 CREATIVE_GUEST_WAMR_HEAP_BYTES, error, sizeof(error));
    if (guest->core_instance == NULL) {
        set_refusal(guest, error[0] != '\0' ? error : "CORE INSTANTIATE");
        guest->status = CREATIVE_GUEST_REFUSED_CORE;
        return false;
    }
    guest->core_env =
        wasm_runtime_create_exec_env(guest->core_instance, CREATIVE_GUEST_CORE_WAMR_STACK_BYTES);
    if (guest->core_env == NULL) {
        set_refusal(guest, "CORE EXEC ENV");
        guest->status = CREATIVE_GUEST_REFUSED_CORE;
        return false;
    }
    for (i = 0; i < (int32_t)CREATIVE_CORE_FN_COUNT; ++i) {
        guest->core_fns[i] = wasm_runtime_lookup_function(guest->core_instance, g_core_fn_names[i]);
        if (guest->core_fns[i] == NULL) {
            set_prefixed_refusal(guest, "CORE EXPORT ", g_core_fn_names[i]);
            guest->status = CREATIVE_GUEST_REFUSED_CORE;
            return false;
        }
    }
    if (!core_get(guest, CREATIVE_CORE_INIT, &value) || (int32_t)value != 1) {
        set_refusal(guest, "CORE INIT");
        guest->status = CREATIVE_GUEST_REFUSED_CORE;
        return false;
    }
    if (!core_get(guest, CREATIVE_CORE_SKETCH_SCRATCH_PTR, &guest->core_scratch_ptr) ||
        guest->core_scratch_ptr == 0U ||
        !core_get(guest, CREATIVE_CORE_SKETCH_SCRATCH_CAP, &value) || (int32_t)value <= 0) {
        set_refusal(guest, "CORE SCRATCH");
        guest->status = CREATIVE_GUEST_REFUSED_CORE;
        return false;
    }
    guest->core_scratch_cap = (int32_t)value;
    return true;
}

bool creative_guest_init(creative_guest_t *guest) {
    return creative_guest_init_bytes(guest, g_leafos_adopt_wasm, LEAFOS_ADOPT_WASM_BYTES);
}

bool creative_guest_init_bytes(creative_guest_t *guest, const uint8_t *bytes, uint32_t size) {
    char error[CREATIVE_GUEST_ERROR_BYTES];
    int32_t result = 0;

    if (guest == NULL) {
        return false;
    }
    memset(guest, 0, sizeof(*guest));
    if (bytes == NULL || size == 0U || size > LEAFOS_ADOPT_WASM_BYTES) {
        /* The load buffer is the pinned module's size: a larger candidate is a
         * re-pin, not a probe. */
        set_refusal(guest, "MODULE SIZE");
        guest->status = CREATIVE_GUEST_ERR_ARG;
        return false;
    }
    if (g_active != NULL && g_active != guest) {
        /* One guest behind one set of door statics: a second live guest would
         * share the recorder, the state copy and the published authored store. */
        set_refusal(guest, "GUEST ALREADY ACTIVE");
        guest->status = CREATIVE_GUEST_ERR_ARG;
        return false;
    }
    if (!runtime_init()) {
        set_refusal(guest, "WAMR RUNTIME");
        guest->status = CREATIVE_GUEST_ERR_MODULE;
        return false;
    }
    /* A fresh guest starts with no published authored record: the previous
     * instance's record must not outlive the instance that encoded it. */
    authored_reset();
    if (!load_core(guest)) {
        release(guest);
        return false;
    }

    /* WAMR's loader writes endian/patch bytes into the load buffer; the
     * generated C array is const and must never be handed to it directly. */
    memcpy(guest->module_bytes, bytes, (size_t)size);
    memset(error, 0, sizeof(error));
    guest->module = wasm_runtime_load(guest->module_bytes, size, error, sizeof(error));
    if (guest->module == NULL) {
        set_refusal(guest, error[0] != '\0' ? error : "MODULE");
        guest->status = CREATIVE_GUEST_ERR_MODULE;
        release(guest);
        return false;
    }
    if (imports_a_refused_door(guest, &guest->status)) {
        release(guest);
        return false;
    }

    memset(error, 0, sizeof(error));
    /* A ZERO heap: WAMR adds a requested host-managed heap to linear memory,
     * which would grow this guest past its pinned 2/2 FIXED pages (see the
     * header). The guest allocates nothing. */
    guest->instance =
        wasm_runtime_instantiate(guest->module, CREATIVE_GUEST_WAMR_STACK_BYTES,
                                 CREATIVE_GUEST_WAMR_HEAP_BYTES, error, sizeof(error));
    if (guest->instance == NULL) {
        set_refusal(guest, error[0] != '\0' ? error : "INSTANTIATE");
        guest->status = CREATIVE_GUEST_ERR_INSTANTIATE;
        release(guest);
        return false;
    }
    guest->env = wasm_runtime_create_exec_env(guest->instance, CREATIVE_GUEST_WAMR_STACK_BYTES);
    if (guest->env == NULL) {
        set_refusal(guest, "EXEC ENV");
        guest->status = CREATIVE_GUEST_ERR_INSTANTIATE;
        release(guest);
        return false;
    }
    guest->present = wasm_runtime_lookup_function(guest->instance, "present");
    guest->abi = wasm_runtime_lookup_function(guest->instance, "abi");
    if (guest->present == NULL || guest->abi == NULL) {
        set_refusal(guest, guest->abi == NULL ? "EXPORT abi" : "EXPORT present");
        guest->status = CREATIVE_GUEST_ERR_EXPORT;
        release(guest);
        return false;
    }

    /* THE HANDSHAKE: the guest's abi() must answer the pinned door table's ABI
     * (524374). The core wasm has no lk_wasm_abi export; the generated table
     * (tools/sketch-api.json -> leafos_abi.generated.h LK_WASM_ABI) is the
     * authority. A mismatch is refused before one door call. */
    if (!call_i32(guest, guest->abi, 0U, &result)) {
        set_refusal(guest, "ABI CALL");
        guest->status = CREATIVE_GUEST_ERR_WASM;
        release(guest);
        return false;
    }
    guest->guest_abi = (uint32_t)result;
    if (result != leafos_door_abi() || result != (int32_t)LK_WASM_ABI) {
        set_abi_refusal(guest, guest->guest_abi, (uint32_t)leafos_door_abi());
        guest->status = CREATIVE_GUEST_REFUSED_ABI;
        release(guest);
        return false;
    }

    g_active = guest;
    guest->status = CREATIVE_GUEST_OK;
    guest->ready = true;
    return true;
}

/* ---- the shell's state_host lane ---------------------------------------- */

/*
 * THE SHELL'S HALF OF THE STATE CHANNEL, appended after the core tick and
 * BEFORE the guest's present().
 *
 * The guest draws the page, but the INKS are the shell's: the core emits only
 * its own `state_core` lane, and a page whose `state_host` lane is absent reads
 * an ABSENT ink as opaque BLACK. With no host lane this guest therefore paints
 * a black frame on a black panel — which is why this is part of the tick.
 *
 * One writer per field, and the record is the pin's own 21-field `state_host`
 * table (KDP_RECORD_STATE_HOST_ID_*, ids 64..84):
 *   - ids 64..67 are the shell's facts: the core's three system colours
 *     (lk_wasm_token_get) and its four layer gates (lk_wasm_layer_visible_get),
 *     one byte per layer in draw order;
 *   - id 68 label is an EMPTY str8 (no release title is bound on this path yet)
 *     and id 69 cover is the named zero 0 (no resource handle is bound), so a
 *     page blits nothing — carried as fields rather than omitted;
 *   - ids 70,71,72,75,76,77,78,79 are MIRRORED verbatim from the guest's latest
 *     worldAuthored TLV+CRC record (authored_mirror_read above). The shell never
 *     decides them; when the guest has not published, or a field is absent from
 *     its record, the field is OMITTED (absent = the guest's default);
 *   - ids 73,74,80,81,82,83,84 are HOST FACTS. This guest path binds no
 *     audible player or asset store, so when no Albatross authority is bound
 *     they take the documented defaults: pos 0, dur -1, asset -1,
 *     codec/bits/channels/rate 0. When a host has bound an Albatross snapshot,
 *     pos/dur are its position_ms/duration_ms; the asset/format facts stay at
 *     their defaults because this file has no bound player descriptor.
 *
 * The record is written into the core's own linear memory at lk_wasm_heap_base
 * and handed to the core's lk_wasm_state_host(ptr, len) append door (the
 * core validates the walk and inserts the lane before motion_state). A writer
 * refusal aborts the append whole rather than handing the core a truncated
 * record.
 */
static void append_state_host(creative_guest_t *guest) {
    uint8_t record[CREATIVE_STATE_ARENA_BYTES];
    kdp_record_writer writer;
    const kdp_record_field *fields;
    size_t field_count = 0U;
    uint32_t layers = 0U;
    int32_t slot;
    bool ok = true;
    authored_mirror_t mirror;
    uint32_t media_pos_ms = 0U;
    int32_t media_dur_ms = -1;
    int32_t media_audio_asset = -1;
    uint8_t media_codec = 0U;
    uint8_t media_bits = 0U;
    uint8_t media_channels = 0U;
    uint32_t media_rate = 0U;
    uint32_t token[3] = {0U, 0U, 0U};
    uint32_t heap_base = 0U;
    uint8_t *dst;
    size_t len;

    if (guest == NULL || !guest->ready || guest->core_instance == NULL) {
        return;
    }
    fields = kdp_record_table(KDP_OP_STATE_HOST, &field_count);
    if (fields == NULL || kdp_record_init(&writer, record, sizeof(record), fields, field_count) !=
                              (int)KDP_RECORD_OK) {
        return;
    }
    for (slot = 0; slot < 3; ++slot) {
        if (!core_call1(guest, CREATIVE_CORE_TOKEN_GET, (uint32_t)slot, &token[slot])) {
            return;
        }
    }
    ok = ok &&
         (kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_FG, token[0]) == (int)KDP_RECORD_OK);
    ok = ok &&
         (kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_BG, token[1]) == (int)KDP_RECORD_OK);
    ok = ok && (kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_ACCENT, token[2]) ==
                (int)KDP_RECORD_OK);
    /* One byte per layer gate, in draw order (gfx, text, menu, ind). */
    for (slot = 0; slot < 4; ++slot) {
        uint32_t visible = 0U;

        if (!core_call1(guest, CREATIVE_CORE_LAYER_VISIBLE_GET, (uint32_t)slot, &visible)) {
            return;
        }
        if ((int32_t)visible > 0) {
            layers |= (uint32_t)1U << (8U * (uint32_t)slot);
        }
    }
    ok = ok && (kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_LAYERS, layers) ==
                (int)KDP_RECORD_OK);
    /* Named zeros, not guesses: no label bound, no cover handle bound. */
    ok = ok && (kdp_record_put_str8(&writer, KDP_RECORD_STATE_HOST_ID_LABEL, NULL, 0U) ==
                (int)KDP_RECORD_OK);
    ok = ok &&
         (kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_COVER, 0U) == (int)KDP_RECORD_OK);

    (void)authored_mirror_read(&mirror);
    if (mirror.has_media_status) {
        ok = ok &&
             (put_record_field(&writer, fields, field_count, KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS,
                               mirror.media_status) == (int)KDP_RECORD_OK);
    }
    if (mirror.has_media_release_id) {
        ok = ok && (put_record_field(&writer, fields, field_count,
                                     KDP_RECORD_STATE_HOST_ID_MEDIA_RELEASE_ID,
                                     mirror.media_release_id) == (int)KDP_RECORD_OK);
    }
    if (mirror.has_media_track_no) {
        ok = ok && (put_record_field(&writer, fields, field_count,
                                     KDP_RECORD_STATE_HOST_ID_MEDIA_TRACK_NO,
                                     mirror.media_track_no) == (int)KDP_RECORD_OK);
    }

    /* Host facts: the bound authority's ms position/duration when one exists;
     * the documented defaults otherwise (see the comment above). */
    if (g_alb_bound && g_alb_facts.has_track) {
        if (g_alb_facts.position_ms > 0) {
            media_pos_ms = g_alb_facts.position_ms > (int64_t)UINT32_MAX
                               ? UINT32_MAX
                               : (uint32_t)g_alb_facts.position_ms;
        }
        if (g_alb_facts.duration_ms >= 0) {
            media_dur_ms = g_alb_facts.duration_ms > (int64_t)INT32_MAX
                               ? INT32_MAX
                               : (int32_t)g_alb_facts.duration_ms;
        }
    }
    ok = ok && (kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_POS_MS, media_pos_ms) ==
                (int)KDP_RECORD_OK);
    ok = ok && (kdp_record_put_i32(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_DUR_MS, media_dur_ms) ==
                (int)KDP_RECORD_OK);

    if (mirror.has_queue_index) {
        ok = ok &&
             (put_record_field(&writer, fields, field_count, KDP_RECORD_STATE_HOST_ID_QUEUE_INDEX,
                               mirror.queue_index) == (int)KDP_RECORD_OK);
    }
    if (mirror.has_queue_count) {
        ok = ok &&
             (put_record_field(&writer, fields, field_count, KDP_RECORD_STATE_HOST_ID_QUEUE_COUNT,
                               mirror.queue_count) == (int)KDP_RECORD_OK);
    }
    if (mirror.has_queue_repeat) {
        ok = ok &&
             (put_record_field(&writer, fields, field_count, KDP_RECORD_STATE_HOST_ID_QUEUE_REPEAT,
                               mirror.queue_repeat) == (int)KDP_RECORD_OK);
    }
    if (mirror.has_queue_context) {
        ok = ok &&
             (put_record_field(&writer, fields, field_count, KDP_RECORD_STATE_HOST_ID_QUEUE_CONTEXT,
                               mirror.queue_context) == (int)KDP_RECORD_OK);
    }
    if (mirror.has_media_refusal) {
        ok = ok &&
             (put_record_field(&writer, fields, field_count, KDP_RECORD_STATE_HOST_ID_MEDIA_REFUSAL,
                               mirror.media_refusal) == (int)KDP_RECORD_OK);
    }

    /* No player/asset is bound on this guest path, so the asset and format
     * facts are the documented defaults: asset -1 (no descriptor), codec 0
     * (none), bits 0 (unknown), channels 0 (unknown), rate 0 (unknown). */
    ok = ok && (kdp_record_put_i32(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_AUDIO_ASSET,
                                   media_audio_asset) == (int)KDP_RECORD_OK);
    ok = ok && (kdp_record_put_u8(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_CODEC, media_codec) ==
                (int)KDP_RECORD_OK);
    ok = ok && (kdp_record_put_u8(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_BITS, media_bits) ==
                (int)KDP_RECORD_OK);
    ok = ok && (kdp_record_put_u8(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_CHANNELS,
                                  media_channels) == (int)KDP_RECORD_OK);
    ok = ok && (kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_RATE, media_rate) ==
                (int)KDP_RECORD_OK);
    if (!ok) {
        return;
    }
    len = kdp_record_len(&writer);
    if (len == 0U || len > (size_t)INT32_MAX) {
        return;
    }
    if (!core_get(guest, CREATIVE_CORE_HEAP_BASE, &heap_base)) {
        return;
    }
    dst = core_at(guest, heap_base, (uint32_t)len);
    if (dst == NULL) {
        return;
    }
    memcpy(dst, record, len);
    /* A refusal is already a named answer from the core (LK_STATE_*); the tick
     * does not fail on it, because a page can still draw its own defaults. */
    (void)core_call2(guest, CREATIVE_CORE_STATE_HOST, heap_base, (uint32_t)len, NULL);
}

/* ---- the frame bracket, closing half ------------------------------------ */

/* Quantise the core's RGB888 work plane into the core's own RGB222 framebuffer
 * with the pinned gyrfalcon writer (the closing half of the C core's bracket,
 * run natively because the core wasm exports no quantiser door). */
static bool close_frame(creative_guest_t *guest) {
    lk_ccanvas canvas;
    uint32_t frame_off = 0U;
    uint32_t work_off = 0U;
    uint32_t frame_len = 0U;
    uint32_t work_len = 0U;
    uint32_t cap_off = 0U;
    uint32_t cap_len = 0U;
    uint32_t cap_over = 0U;
    uint8_t *work;
    uint8_t *fb;

    if (guest == NULL || !guest->ready || guest->core_instance == NULL) {
        return false;
    }
    if (!core_get(guest, CREATIVE_CORE_FRAME, &frame_off) ||
        !core_get(guest, CREATIVE_CORE_FRAME_LEN, &frame_len) ||
        !core_get(guest, CREATIVE_CORE_WORK, &work_off) ||
        !core_get(guest, CREATIVE_CORE_WORK_LEN, &work_len)) {
        return false;
    }
    if ((int32_t)frame_len != CREATIVE_FRAME_BYTES || (int32_t)work_len != CREATIVE_WORK_BYTES) {
        return false;
    }
    /* THE CLOSING HALF OF THE FRAME BRACKET. The guest's present() ends with a
     * flush, which executes the recorded ops into the core's work plane; the
     * core's own c_quantize_frame + lk_cost_fill ran BEFORE the guest drew
     * (inside lk_wasm_tick), and the core exports no quantiser door. The
     * core's own lk_wasm_replay_ops is the one export that does exactly the
     * closing work: c_dirty_reset, execute every recorded segment of the
     * whole frame, c_quantize_frame, lk_cost_fill. Each recorded frame starts
     * with the page background clear, so re-executing the SAME stream is
     * idempotent in the pixels and makes the core's frame hash, its stats and
     * its cost record describe the frame the guest just drew. */
    if (core_get(guest, CREATIVE_CORE_CAPTURE_OVERFLOW, &cap_over) && (int32_t)cap_over == 0 &&
        core_get(guest, CREATIVE_CORE_CAPTURE_LEN, &cap_len) && (int32_t)cap_len > 0 &&
        core_get(guest, CREATIVE_CORE_CAPTURE_PTR, &cap_off) && cap_off != 0U) {
        uint32_t arg[2];

        arg[0] = cap_off;
        arg[1] = cap_len;
        if (core_call(guest, CREATIVE_CORE_REPLAY_OPS, 2U, arg) && (int32_t)arg[0] == 0) {
            return true;
        }
    }
    /* Fallback (nothing captured, or the replay refused): the pinned gyrfalcon
     * writer packs the core's fb from the core's work plane natively, which is
     * the same quantiser the core would have run. */
    work = core_at(guest, work_off, work_len);
    fb = core_at(guest, frame_off, frame_len);
    if (work == NULL || fb == NULL) {
        return false;
    }
    c_init(&canvas, work, fb, CREATIVE_FRAME_W, CREATIVE_FRAME_H);
    c_quantize_frame(&canvas, 0);
    return true;
}

creative_guest_status_t creative_guest_event(creative_guest_t *guest, int32_t type, int32_t a,
                                             int32_t b, int32_t c) {
    uint32_t argv[4];

    if (guest == NULL || !guest->ready) {
        return CREATIVE_GUEST_ERR_ARG;
    }
    argv[0] = (uint32_t)type;
    argv[1] = (uint32_t)a;
    argv[2] = (uint32_t)b;
    argv[3] = (uint32_t)c;
    return core_call(guest, CREATIVE_CORE_EVENT, 4U, argv) ? CREATIVE_GUEST_OK
                                                           : CREATIVE_GUEST_ERR_WASM;
}

creative_guest_status_t creative_guest_core_tick(creative_guest_t *guest) {
    uint32_t argv[1] = {0U};

    if (guest == NULL || !guest->ready) {
        return CREATIVE_GUEST_ERR_ARG;
    }
    return core_call(guest, CREATIVE_CORE_TICK, 0U, argv) ? CREATIVE_GUEST_OK
                                                          : CREATIVE_GUEST_ERR_WASM;
}

int32_t creative_guest_tick_index(const creative_guest_t *guest) {
    return core_get_i32((creative_guest_t *)guest, CREATIVE_CORE_TICK_INDEX, 0);
}

creative_guest_status_t creative_guest_tick(creative_guest_t *guest, uint32_t tick) {
    int32_t result;

    if (guest == NULL || !guest->ready) {
        return CREATIVE_GUEST_ERR_ARG;
    }
    /* A repeated or backwards tick is refused before any WASM call, so the
     * guest's own presented counter cannot be double-driven. Tick 0 is a real
     * tick, so the first-tick test is has_ticked, not last_presented. */
    if (guest->has_ticked && tick <= guest->last_presented) {
        return CREATIVE_GUEST_REFUSED_REPEAT;
    }

    /* The shell's lane, after the core tick built the core's: the inks a page
     * draws with are the SHELL's, not the core's (see append_state_host). */
    append_state_host(guest);

    result = (int32_t)tick;
    if (!call_i32(guest, guest->present, 1U, &result)) {
        /* Even a failed call may have drawn through a door, so the bracket is
         * closed here too: an open frame is a wrong frame hash, silently. */
        (void)close_frame(guest);
        return CREATIVE_GUEST_ERR_WASM;
    }

    /* THE BRACKET, closing half: the guest's flush executed its ops into the
     * core's work plane; quantise that into the core's fb so the frame hash,
     * the cost readbacks and the panel all describe the frame it drew. */
    (void)close_frame(guest);

    guest->last_presented = tick;
    guest->has_ticked = true;
    if (result < 0) {
        /* The guest's own gate said "not a presentation tick": nothing was
         * presented, so the counter does not move. */
        return result == CREATIVE_GUEST_REFUSED_TICK ? CREATIVE_GUEST_NOT_PRESENT
                                                     : CREATIVE_GUEST_ERR_WASM;
    }
    ++guest->presented;
    return CREATIVE_GUEST_OK;
}

void creative_guest_shutdown(creative_guest_t *guest) {
    if (guest == NULL) {
        return;
    }
    release(guest);
    guest->status = CREATIVE_GUEST_OK;
}

const char *creative_guest_refusal(const creative_guest_t *guest) {
    return guest == NULL ? "" : guest->refusal;
}

creative_guest_status_t creative_guest_status(const creative_guest_t *guest) {
    return guest == NULL ? CREATIVE_GUEST_ERR_ARG : guest->status;
}

uint32_t creative_guest_presented(const creative_guest_t *guest) {
    return guest == NULL ? 0U : guest->presented;
}

uint32_t creative_guest_abi(const creative_guest_t *guest) {
    return guest == NULL ? 0U : guest->guest_abi;
}

const char *creative_guest_status_name(creative_guest_status_t status) {
    switch (status) {
    case CREATIVE_GUEST_OK:
        return "OK";
    case CREATIVE_GUEST_NOT_PRESENT:
        return "NOT PRESENT";
    case CREATIVE_GUEST_REFUSED_REPEAT:
        return "REFUSED REPEAT";
    case CREATIVE_GUEST_ERR_ARG:
        return "ERR ARG";
    case CREATIVE_GUEST_ERR_MODULE:
        return "ERR MODULE";
    case CREATIVE_GUEST_REFUSED_DOOR:
        return "REFUSED DOOR";
    case CREATIVE_GUEST_REFUSED_IMPORT:
        return "REFUSED IMPORT";
    case CREATIVE_GUEST_REFUSED_ABI:
        return "REFUSED ABI";
    case CREATIVE_GUEST_REFUSED_CORE:
        return "REFUSED CORE";
    case CREATIVE_GUEST_ERR_INSTANTIATE:
        return "ERR INSTANTIATE";
    case CREATIVE_GUEST_ERR_EXPORT:
        return "ERR EXPORT";
    case CREATIVE_GUEST_ERR_WASM:
        return "ERR WASM";
    default:
        return "";
    }
}

/* ---- frame / cost readbacks --------------------------------------------- */

const uint8_t *creative_guest_frame(const creative_guest_t *guest, uint32_t *len) {
    uint32_t offset = 0U;
    uint32_t length = 0U;
    creative_guest_t *mutable_guest = (creative_guest_t *)guest;

    if (len != NULL) {
        *len = 0U;
    }
    if (guest == NULL || !guest->ready || guest->core_instance == NULL) {
        return NULL;
    }
    if (!core_get(mutable_guest, CREATIVE_CORE_FRAME, &offset) ||
        !core_get(mutable_guest, CREATIVE_CORE_FRAME_LEN, &length) ||
        (int32_t)length != CREATIVE_FRAME_BYTES) {
        return NULL;
    }
    if (len != NULL) {
        *len = length;
    }
    return core_at(guest, offset, length);
}

uint64_t creative_guest_frame_hash(const creative_guest_t *guest) {
    uint32_t length = 0U;
    const uint8_t *fb = creative_guest_frame(guest, &length);

    if (fb == NULL || length == 0U) {
        return 0U;
    }
    return gfx_hash_frame(fb, (size_t)length);
}

bool creative_guest_cost(const creative_guest_t *guest, creative_guest_cost_t *out) {
    uint32_t value = 0U;
    creative_guest_t *mutable_guest = (creative_guest_t *)guest;

    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (guest == NULL || !guest->ready || guest->core_instance == NULL) {
        return false;
    }
    /* Every number is the core's own (lk_cost_fill): nothing is recomputed
     * here, so the cost readback cannot disagree with the core's exports. */
    if (!core_get(mutable_guest, CREATIVE_CORE_DIRTY_LINES, &value)) {
        return false;
    }
    out->dirty_lines = (int32_t)value;
    if (!core_get(mutable_guest, CREATIVE_CORE_PANEL_BYTES, &value)) {
        return false;
    }
    out->panel_bytes = (int32_t)value;
    if (!core_get(mutable_guest, CREATIVE_CORE_GFX_OPS, &value)) {
        return false;
    }
    out->gfx_ops = (int32_t)value;
    if (!core_get(mutable_guest, CREATIVE_CORE_TOUCHED_PIXELS, &value)) {
        return false;
    }
    out->touched_pixels = (int32_t)value;
    if (!core_get(mutable_guest, CREATIVE_CORE_CYCLES, &value)) {
        return false;
    }
    out->cycles_est = (int32_t)value;
    if (!core_get(mutable_guest, CREATIVE_CORE_AUDIO_MARGIN, &value)) {
        return false;
    }
    out->audio_margin = (int32_t)value;
    if (!core_get(mutable_guest, CREATIVE_CORE_POWER, &value)) {
        return false;
    }
    out->power_est = (int32_t)value;
    return true;
}

bool creative_guest_panel_rgb565(creative_guest_t *guest, uint8_t *dst, size_t dst_stride) {
    lk_ccanvas canvas;
    uint32_t work_off = 0U;
    uint32_t work_len = 0U;
    uint8_t *work;

    if (guest == NULL || !guest->ready || guest->core_instance == NULL || dst == NULL) {
        return false;
    }
    if (!core_get(guest, CREATIVE_CORE_WORK, &work_off) ||
        !core_get(guest, CREATIVE_CORE_WORK_LEN, &work_len) ||
        (int32_t)work_len != CREATIVE_WORK_BYTES) {
        return false;
    }
    work = core_at(guest, work_off, work_len);
    if (work == NULL) {
        return false;
    }
    c_init(&canvas, work, NULL, CREATIVE_FRAME_W, CREATIVE_FRAME_H);
    c_quantize_to(&canvas, LK_PACK_RGB565, dst, dst_stride, 0);
    return true;
}

/* ---- the core-door bridge (called by every generated core wrapper) ------- */

int32_t creative_guest_core_door(uint32_t slot, const char *name, uint32_t argc, uint32_t *argv,
                                 int blob) {
    creative_guest_t *guest = g_active;
    wasm_function_inst_t function;

    if (guest == NULL || !guest->ready || guest->core_instance == NULL || name == NULL ||
        argv == NULL || slot >= CREATIVE_GUEST_CORE_DOOR_SLOTS) {
        return CREATIVE_CORE_DOOR_REFUSED;
    }
    function = guest->core_door_fns[slot];
    if (function == NULL) {
        function = wasm_runtime_lookup_function(guest->core_instance, name);
        if (function == NULL) {
            set_refusal(guest, name);
            return CREATIVE_CORE_DOOR_REFUSED;
        }
        guest->core_door_fns[slot] = function;
    }
    if (blob != 0) {
        uint32_t ptr = argv[0];
        int32_t len = (int32_t)argv[1];
        uint8_t *src;
        uint8_t *dst;

        if (argc < 2U || len < 0 || len > guest->core_scratch_cap ||
            guest->core_scratch_ptr == 0U) {
            return CREATIVE_CORE_DOOR_REFUSED;
        }
        src = guest_at(guest, ptr, (uint32_t)len);
        dst = core_at(guest, guest->core_scratch_ptr, (uint32_t)len);
        if (src == NULL || dst == NULL) {
            return CREATIVE_CORE_DOOR_REFUSED;
        }
        if (len > 0) {
            memcpy(dst, src, (size_t)len);
        }
        /* The core reads only its own linear memory: hand it the absolute
         * scratch offset, never the guest's offset. */
        argv[0] = guest->core_scratch_ptr;
        argv[1] = (uint32_t)len;
    }
    if (!wasm_runtime_call_wasm(guest->core_env, function, argc, argv)) {
        wasm_runtime_clear_exception(guest->core_instance);
        return CREATIVE_CORE_DOOR_REFUSED;
    }
    return (int32_t)argv[0];
}

/* ---- the seven host helpers --------------------------------------------- */

/* Copy `len` bytes of the core's into the GUEST's linear memory at `ptr`.
 * A refusal is -(needed + 1): a prefix no reader could bound is never handed
 * back, which is the pin's own rule for these doors. */
static int32_t copy_to_guest(creative_guest_t *guest, int32_t ptr, int32_t cap, const uint8_t *src,
                             int32_t len) {
    uint8_t *dst;

    if (len <= 0) {
        return 0;
    }
    if (guest == NULL || guest->instance == NULL || src == NULL) {
        return -(len + 1);
    }
    if (ptr < 0 || cap < len) {
        return -(len + 1);
    }
    dst = guest_at(guest, (uint32_t)ptr, (uint32_t)len);
    if (dst == NULL) {
        return -(len + 1);
    }
    memcpy(dst, src, (size_t)len);
    return len;
}

/* Install the whole-frame recorder in the core's OWN capture buffer.
 *
 * Never the blob scratch: text and resourceChunk staging write into that
 * mid-frame and would cut a recorded segment's length field. The flush first
 * is what makes the install legal — lk_sketch_capture_set refuses mid-segment,
 * and the segment lk_init leaves open is EMPTY, so closing it paints and
 * records nothing. An installed recorder also rewinds the frame sequence to 0,
 * which is the one public seq rewind a page's frames are numbered by. */
static int32_t install_capture(creative_guest_t *guest) {
    uint32_t argv[2];
    int32_t cap = 0;

    if (guest == NULL || !guest->ready || guest->core_instance == NULL) {
        return -1;
    }
    if (!core_call(guest, CREATIVE_CORE_SKETCH_FLUSH, 0U, argv) || (int32_t)argv[0] != 0) {
        return -1;
    }
    if (!core_get(guest, CREATIVE_CORE_CAPTURE_CAP, &argv[1])) {
        return -1;
    }
    cap = (int32_t)argv[1];
    if (cap < 2 || !core_get(guest, CREATIVE_CORE_CAPTURE_PTR, &argv[0]) || argv[0] == 0U) {
        return -1;
    }
    argv[1] = (uint32_t)cap;
    if (!core_call(guest, CREATIVE_CORE_CAPTURE_SET, 2U, argv)) {
        return -1;
    }
    return (int32_t)argv[0];
}

int32_t lk_wasm_sketch_begin(void) {
    return install_capture(g_active);
}

int32_t lk_wasm_sketch_capture_open(void) {
    return install_capture(g_active);
}

int32_t lk_wasm_sketch_stream(int32_t ptr, int32_t cap) {
    creative_guest_t *guest = g_active;
    uint32_t value = 0U;
    int32_t len;
    uint32_t src_off;
    uint8_t *src;

    if (guest == NULL || !guest->ready || guest->core_instance == NULL) {
        return 0;
    }
    /* A sticky overflow refuses the copy instead of handing back a prefix. */
    if (!core_get(guest, CREATIVE_CORE_CAPTURE_OVERFLOW, &value) || (int32_t)value != 0) {
        return -1;
    }
    if (!core_get(guest, CREATIVE_CORE_CAPTURE_LEN, &value)) {
        return -1;
    }
    len = (int32_t)value;
    if (len <= 0) {
        return 0;
    }
    if (!core_get(guest, CREATIVE_CORE_CAPTURE_PTR, &src_off)) {
        return -(len + 1);
    }
    src = core_at(guest, src_off, (uint32_t)len);
    if (src == NULL) {
        return -(len + 1);
    }
    return copy_to_guest(guest, ptr, cap, src, len);
}

int32_t lk_wasm_sketch_frame(int32_t ptr, int32_t cap) {
    creative_guest_t *guest = g_active;
    uint32_t value = 0U;
    uint32_t src_off = 0U;
    int32_t len;
    int32_t wire;
    uint8_t *src;
    uint8_t *dst;

    if (guest == NULL || !guest->ready || guest->core_instance == NULL || guest->instance == NULL) {
        return 0;
    }
    if (!core_get(guest, CREATIVE_CORE_SKETCH_LEN, &value)) {
        return 0;
    }
    len = (int32_t)value;
    if (len <= 0) {
        return 0;
    }
    if (len > 0xFFFF) {
        return -1;
    }
    wire = len + 2;
    if (ptr < 0 || cap < wire) {
        return -(wire + 1);
    }
    if (!core_get(guest, CREATIVE_CORE_SKETCH, &src_off)) {
        return -(wire + 1);
    }
    src = core_at(guest, src_off, (uint32_t)len);
    dst = guest_at(guest, (uint32_t)ptr, (uint32_t)wire);
    if (src == NULL || dst == NULL) {
        return -(wire + 1);
    }
    /* The segment door carries the little-endian u16 size that a mirror's
     * replay expects, so a mirror built from it is byte-identical to the
     * recorded stream. */
    dst[0] = (uint8_t)(len & 0xFF);
    dst[1] = (uint8_t)((len >> 8) & 0xFF);
    memcpy(dst + 2, src, (size_t)len);
    return wire;
}

int32_t lk_wasm_state_read(int32_t ptr, int32_t cap) {
    creative_guest_t *guest = g_active;
    uint32_t src_off = 0U;
    uint32_t value = 0U;
    int32_t len;
    uint8_t *src;

    if (guest == NULL || !guest->ready || guest->core_instance == NULL) {
        return 0;
    }
    if (!core_get(guest, CREATIVE_CORE_STATE_PTR, &src_off) || src_off == 0U ||
        !core_get(guest, CREATIVE_CORE_STATE_LEN, &value)) {
        return 0;
    }
    len = (int32_t)value;
    if (len <= 0) {
        return 0;
    }
    src = core_at(guest, src_off, (uint32_t)len);
    if (src == NULL) {
        return -(len + 1);
    }
    return copy_to_guest(guest, ptr, cap, src, len);
}

/* The lane-selective copy door. Only the two shapes a generated reader can
 * walk are accepted: CORE|HOST from offset zero, or the MOTION lane alone at
 * the tail. Zero, unknown bits and a skipped host lane are REFUSED (-1), never
 * handed back as a buffer no reader can parse. */
int32_t lk_wasm_state_read_lane(int32_t ptr, int32_t cap, int32_t lane_mask) {
    creative_guest_t *guest = g_active;
    const int32_t pair = LK_WASM_STATE_LANE_CORE | LK_WASM_STATE_LANE_HOST;
    uint32_t src_off = 0U;
    uint32_t value = 0U;
    const uint8_t *src;
    int32_t total;
    int32_t core_len;
    int32_t host_len;
    int32_t at = 0;
    int32_t need;

    if (lane_mask != pair && lane_mask != LK_WASM_STATE_LANE_MOTION) {
        return -1;
    }
    if (guest == NULL || !guest->ready || guest->core_instance == NULL) {
        return 0;
    }
    if (!core_get(guest, CREATIVE_CORE_STATE_PTR, &src_off) || src_off == 0U ||
        !core_get(guest, CREATIVE_CORE_STATE_LEN, &value)) {
        return 0;
    }
    total = (int32_t)value;
    if (total <= 0) {
        return 0;
    }
    src = core_at(guest, src_off, (uint32_t)total);
    if (src == NULL) {
        return -(total + 1);
    }
    if (!core_get(guest, CREATIVE_CORE_STATE_CORE_LEN, &value)) {
        return 0;
    }
    core_len = (int32_t)value;
    host_len = lane_len(src, total, core_len, (uint8_t)KDP_OP_STATE_HOST);
    if (core_len <= 0 || host_len <= 0 || core_len + host_len > total) {
        return 0;
    }
    need = core_len + host_len;
    if (lane_mask == LK_WASM_STATE_LANE_MOTION) {
        at = need;
        need = lane_len(src, total, at, (uint8_t)KDP_OP_MOTION_STATE);
    }
    if (need <= 0 || at + need > total) {
        return 0;
    }
    return copy_to_guest(guest, ptr, cap, src + at, need);
}

/* The device host's read of the MOTION record itself: walk the same core state
 * channel lk_wasm_state_read_lane walks, skip state_core and state_host by
 * their own lane headers, then copy only the motion TLV payload. No guest
 * memory, no second parser and no reinterpretation of the generated fields. */
int32_t creative_guest_motion_record(creative_guest_t *guest, uint8_t *out, size_t cap) {
    uint32_t src_off = 0U;
    uint32_t value = 0U;
    const uint8_t *src;
    int32_t total;
    int32_t core_len;
    int32_t host_len;
    int32_t at;
    int32_t motion_len;
    int32_t payload;

    if (guest == NULL || out == NULL || !guest->ready || guest->core_instance == NULL) {
        return 0;
    }
    if (!core_get(guest, CREATIVE_CORE_STATE_PTR, &src_off) || src_off == 0U ||
        !core_get(guest, CREATIVE_CORE_STATE_LEN, &value)) {
        return 0;
    }
    total = (int32_t)value;
    if (total <= 0) {
        return 0;
    }
    src = core_at(guest, src_off, (uint32_t)total);
    if (src == NULL || !core_get(guest, CREATIVE_CORE_STATE_CORE_LEN, &value)) {
        return 0;
    }
    core_len = (int32_t)value;
    host_len = lane_len(src, total, core_len, (uint8_t)KDP_OP_STATE_HOST);
    if (core_len <= 0 || host_len <= 0 || core_len + host_len > total) {
        return 0;
    }
    at = core_len + host_len;
    motion_len = lane_len(src, total, at, (uint8_t)KDP_OP_MOTION_STATE);
    payload = motion_len - 2;
    if (payload <= 0 || (size_t)payload > cap) {
        return 0;
    }
    memcpy(out, src + at + 2, (size_t)payload);
    return payload;
}

/* ---- the worldAuthored host helper and its two views -------------------- */

int32_t lk_wasm_world_authored(int32_t ptr, int32_t len, int32_t present) {
    creative_guest_t *guest = g_active;
    const uint8_t *src;

    if (present != 0 && present != 1) {
        return CREATIVE_GUEST_AUTHORED_REFUSED_PRESENT;
    }
    if (len < 0 || len > (int32_t)CREATIVE_GUEST_AUTHORED_BYTES) {
        return CREATIVE_GUEST_AUTHORED_REFUSED_LEN;
    }
    if (guest == NULL || guest->instance == NULL) {
        return CREATIVE_GUEST_AUTHORED_REFUSED_PTR;
    }
    if (ptr < 0) {
        return CREATIVE_GUEST_AUTHORED_REFUSED_PTR;
    }
    /* A named PTR refusal, never a WAMR pending exception: a bad range leaves
     * the last published record alone and the guest's next present() alive. */
    src = guest_at(guest, (uint32_t)ptr, (uint32_t)len);
    if (src == NULL) {
        return CREATIVE_GUEST_AUTHORED_REFUSED_PTR;
    }
    if (len > 0) {
        memcpy(g_authored_record, src, (size_t)len);
    }
    g_authored_len = len;
    g_authored_present = present;
    g_authored_published = true;
    return len;
}

const uint8_t *lk_wasm_world_authored_bytes(int32_t *len) {
    if (len != NULL) {
        *len = g_authored_published ? g_authored_len : 0;
    }
    return g_authored_published ? g_authored_record : NULL;
}

int32_t lk_wasm_world_authored_present(void) {
    return g_authored_published ? g_authored_present : 0;
}
