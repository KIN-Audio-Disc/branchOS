/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_guest.c — the v4 creative GUEST (leafos 2b46d7d) instantiated under
 * WAMR, drawing through DOORS into the caller's lk_core.
 *
 * WHAT THIS IS. The pinned adopted v4 guest module of the committed leafOS tree
 * imports twenty-three doors from wasm module "leafos" and draws by CALLING
 * them. No byte stream is replayed here: leafos exposes lk_wasm_attach(lk_core
 * *) — the doors bind to the CALLER's core, one slot, a second bind refused by
 * name — and lk_wasm_abi(), the handshake number the guest answers from abi().
 * The same module imports three more doors from module "albatross" (two time
 * reads and one play/pause flip); this image has no noctilio transport, so
 * those three answer with the authority's own UNKNOWN/NO_AUTHORITY sentinels.
 * Since E6 this file IS the default UI's renderer (src/ui_source_as.c); the v2
 * module and its replay bridge are gone.
 *
 * THE FRAME BRACKET IS A NAMED OBLIGATION OF THIS FILE, not an implementation
 * detail. lk_tick closes a frame with c_quantize_frame + lk_cost_fill. A guest
 * that draws AFTER that tick writes cc.work and marks dirty lines, so without
 * closing the bracket again the pixels are right and lk_cost / lk_frame_stats /
 * lk_frame_hash still describe the tick BEFORE the guest drew — an empty tick,
 * reported silently. Every tick here is therefore
 *
 *     caller:    lk_tick(core, events, n)          (the caller's, not this file's)
 *     this file: c_dirty_reset(&core->cc)          before the guest
 *     the guest: present(tick)                     draws through the doors
 *     this file: c_quantize_frame + lk_cost_fill   the bracket closes
 *
 * NOT BOUND, AND THEREFORE BLANK ON THE DEVICE: text metrics and the atlas. No
 * sepia metrics table is vendored in this repository and the reference atlas is
 * 161,472 B, so lk_wasm_text_bind and lk_wasm_atlas_bind are refused doors and
 * this guest cannot call them. Text runs it draws are EMPTY on the device. That
 * is the status quo, stated rather than discovered on a panel.
 *
 * ONE BINDING, ONE INSTANCE. The doors are a static in leafos (g_core) and the
 * copy-out doors below are statics here (g_active), so a second guest would be
 * a second core behind one set of doors — refused by lk_wasm_attach's own
 * one-slot rule and by this file's g_active.
 */
#include "creative_guest.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <leafos/leafos_core.h>
#include <leafos/leafos_sketch.h>
#include <leafos/leafos_wasm.h>

/* The pin's state_host record (ids, widths and the walk) — the same generated
 * table every other KDP producer here uses, so this file spells no record id. */
#include "kdp_protocol_table.inc"

/*
 * THE WAMR ALLOCATOR POOL.
 *
 * wasm_runtime_full_init takes ONE allocator for the life of the process (it is
 * refcounted; a later caller's arguments are ignored), so the bounded pool
 * belongs beside the code that starts the runtime. On the device it is 224 KiB
 * of Shared SRAM, not DTCM: DTCM is already spent on the core arena and the
 * panel's RGB565 frame. It lived in the deleted v2 bridge (E6) and moved here,
 * where the one remaining runtime user is — the number did not move with it.
 *
 * The host test uses the system allocator: this guest instantiates two 64 KiB
 * pages and a fixed host pool is not a host constraint.
 */
#define CREATIVE_GUEST_WAMR_POOL_BYTES (224U * 1024U)

#if defined(AP510_AS_UI_FIRMWARE)
#include "nsx_mem.h"
static NSX_MEM_SRAM_BSS _Alignas(8) uint8_t g_guest_wamr_pool[CREATIVE_GUEST_WAMR_POOL_BYTES];
#endif

/*
 * THE SHELL'S HALF OF THE STATE CHANNEL, appended after the caller's lk_tick.
 *
 * The guest draws the page, but the INKS are the shell's: the core emits only
 * its own `state_core` lane, and a page whose `state_host` lane is absent reads
 * an ABSENT ink as opaque BLACK (as/world.ts setInk). With no host lane this
 * guest therefore paints a black frame on a black panel — pixels written,
 * nothing visible — which is why this is part of the tick and not a feature.
 *
 * The three inks and the four layer gates are the SAME facts the shell owns:
 * lk_tokens_get's three system colours and lk_layer_visible_get. Nothing is
 * invented here, and the record is the pin's own `state_host` walk, encoded with
 * the pin's own table (KDP_RECORD_STATE_HOST_ID_*), never with hand-typed ids.
 *
 * Deliberately ABSENT fields, each a named zero rather than a guess:
 *   label  no release title is bound on this path yet, and an absent str8 is
 *          "no label" — the guest's own documented default.
 *   cover  no resource handle is bound, so a page blits nothing (its default).
 */
static void append_state_host(creative_guest_t *guest) {
    uint8_t record[LK_STATE_ARENA_BYTES];
    kdp_record_writer writer;
    const kdp_record_field *fields;
    size_t field_count = 0U;
    uint32_t layers = 0U;
    int32_t slot;

    if (guest == NULL || guest->core == NULL) {
        return;
    }
    fields = kdp_record_table(KDP_OP_STATE_HOST, &field_count);
    if (fields == NULL || kdp_record_init(&writer, record, sizeof(record), fields, field_count) !=
                              (int)KDP_RECORD_OK) {
        return;
    }
    (void)kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_FG, lk_tokens_get(guest->core, 0));
    (void)kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_BG, lk_tokens_get(guest->core, 1));
    (void)kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_ACCENT,
                             lk_tokens_get(guest->core, 2));
    /* One byte per layer gate, in draw order (gfx, text, menu, ind). */
    for (slot = 0; slot < 4; ++slot) {
        if (lk_layer_visible_get(guest->core, slot) > 0) {
            layers |= (uint32_t)1U << (8U * (uint32_t)slot);
        }
    }
    (void)kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_LAYERS, layers);
    /* A refusal is already a named answer from the core (LK_STATE_*); the tick
     * does not fail on it, because a page can still draw its own defaults. */
    (void)lk_state_host_append(guest->core, record, kdp_record_len(&writer));
}

/* The guest's 30 Hz presentation gate: present() answers -5 for a tick the
 * loop did not present (odd, negative or repeated). It is the module's own
 * number, named here rather than compared as a literal. */
#define CREATIVE_GUEST_REFUSED_TICK (-5)

/* The one guest the copy-out doors can reach. leafos's doors answer for one
 * core (g_core); these five answer for one INSTANCE, and init refuses a second
 * live guest for the same reason the binder does. */
static creative_guest_t *g_active;
static bool g_runtime_ready;
static bool g_doors_registered;

/* THE ONE BOUND ALBATROSS SNAPSHOT. The authority and the three leafOS seam
 * projections are supplied by the host that owns the transport; this file
 * holds no state machine, no clock and no second identity. */
static lk_alb_facts_t g_alb_facts;
static creative_alb_bind_fn g_alb_bind;
static creative_alb_playing_fn g_alb_playing;
static creative_alb_name_fn g_alb_refusal_name;
static creative_alb_toggle_fn g_alb_toggle;
static bool g_alb_bound;
static bool g_alb_projected;
static int g_alb_code = LK_ALB_NO_AUTHORITY;
static const char *g_alb_refusal = "NO_AUTHORITY";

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

bool creative_guest_bind_albatross(const lk_alb_facts_t *facts, creative_alb_bind_fn bind,
                                   creative_alb_playing_fn project_playing,
                                   creative_alb_name_fn refusal_name,
                                   creative_alb_toggle_fn toggle) {
    creative_guest_unbind_albatross();
    if (facts == NULL || bind == NULL || project_playing == NULL || refusal_name == NULL ||
        toggle == NULL) {
        return false;
    }
    g_alb_facts = *facts;
    g_alb_bind = bind;
    g_alb_playing = project_playing;
    g_alb_refusal_name = refusal_name;
    g_alb_toggle = toggle;
    g_alb_bound = true;
    g_alb_code = LK_ALB_OK;
    g_alb_refusal = "";
    return true;
}

void creative_guest_unbind_albatross(void) {
    memset(&g_alb_facts, 0, sizeof(g_alb_facts));
    g_alb_bind = NULL;
    g_alb_playing = NULL;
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
 * named before any core byte is written; the leafOS seam owns conversion and
 * the result code, so no second conversion lives in this host. */
static int project_albatross(void) {
    lk_core *core;

    if (!g_alb_bound) {
        g_alb_refusal = "NO_AUTHORITY";
        return LK_ALB_NO_AUTHORITY;
    }
    if (g_alb_projected) {
        return g_alb_code;
    }
    if (!g_alb_facts.has_track || g_alb_facts.release_id == 0U || g_alb_facts.track_no == 0U) {
        g_alb_code = LK_ALB_UNRESOLVED_PAIR;
    } else if (g_alb_facts.status == LK_ALB_IDLE || g_alb_facts.status == LK_ALB_UNAVAILABLE) {
        g_alb_code = LK_ALB_NO_AUTHORITY;
    } else {
        core = g_active != NULL ? g_active->core : NULL;
        g_alb_code = g_alb_bind(core, &g_alb_facts);
        if (g_alb_code == LK_ALB_OK) {
            g_alb_projected = true;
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
 * zero. A measured pair is read back from the core the seam projected into,
 * and one ring tap is one authority verb plus ONE status projection.
 */
int32_t alb_as_media_duration(void) {
    return project_albatross() == LK_ALB_OK ? lk_wasm_media_duration() : ALB_UNKNOWN_MS;
}

int32_t alb_as_media_position(void) {
    if (project_albatross() != LK_ALB_OK || lk_wasm_media_duration() < 0) {
        return ALB_UNKNOWN_POSITION;
    }
    return lk_wasm_media_position();
}

int32_t alb_as_toggle(void) {
    int32_t status;
    int result;

    if (project_albatross() != LK_ALB_OK) {
        return ALB_NO_AUTHORITY;
    }
    status = g_alb_toggle();
    if (status != LK_ALB_PLAYING && status != LK_ALB_PAUSED) {
        g_alb_refusal = "NO_AUTHORITY";
        return ALB_NO_AUTHORITY;
    }
    result = g_alb_playing(g_active != NULL ? g_active->core : NULL, (int)status);
    if (result < 0) {
        g_alb_refusal = g_alb_refusal_name(result);
        return ALB_NO_AUTHORITY;
    }
    g_alb_refusal = "";
    return (int32_t)result;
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
 * Start WAMR and register the door table, ONCE.
 *
 * wasm_runtime_full_init is REFCOUNTED: a second call only increments the
 * count and its arguments are IGNORED, so whoever initialises first owns the
 * allocator. On the device that is this file with the bounded pool above; the
 * system allocator named here is the host test's, and a device that reached
 * this line first would use the NSX heap rather than a second 224 KiB pool in
 * SRAM. The door table is registered exactly once, after the runtime exists,
 * because wasm_runtime_register_natives sorts the array in place and keeps the
 * pointer for the life of the process.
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
    if (guest->attached) {
        (void)lk_wasm_detach();
        guest->attached = false;
    }
    guest->present = NULL;
    guest->abi = NULL;
    guest->ready = false;
}

/*
 * Refuse a device-incompatible guest BEFORE instantiate, by name.
 *
 * A REFUSED DOOR is one whose C implementation RETAINS a guest-supplied offset
 * (cover_bind, text_bind, atlas_bind, pack_bind) or stages into bridge statics
 * with no device consumer (sketch_capture_set). WAMR may move linear memory on
 * growth, so a retained offset can go stale and the door would draw from the
 * wrong bytes — a wrong picture instead of a refusal. The list is the pin's
 * (sketch-api.json refusedDoors) and reaches this file through the generated
 * table, so it cannot drift from the door surface.
 *
 * An import from any module other than "leafos", or one that is not a
 * function, is refused by name too. The ONE exception is the named trio from
 * module "albatross", bound by src/generated/albatross_symbols.c to the
 * honest unbound answers above. A fourth name or a second foreign module is
 * still a refusal — there is no generic env shim on this device.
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

bool creative_guest_init(creative_guest_t *guest, struct lk_core *core) {
    return creative_guest_init_bytes(guest, core, g_leafos_adopt_wasm, LEAFOS_ADOPT_WASM_BYTES);
}

bool creative_guest_init_bytes(creative_guest_t *guest, struct lk_core *core, const uint8_t *bytes,
                               uint32_t size) {
    char error[CREATIVE_GUEST_ERROR_BYTES];
    int32_t result = 0;
    int32_t bound;

    if (guest == NULL || core == NULL) {
        return false;
    }
    memset(guest, 0, sizeof(*guest));
    guest->core = core;
    if (bytes == NULL || size == 0U || size > LEAFOS_ADOPT_WASM_BYTES) {
        /* The load buffer is the pinned module's size: a larger candidate is a
         * re-pin, not a probe. */
        set_refusal(guest, "MODULE SIZE");
        guest->status = CREATIVE_GUEST_ERR_ARG;
        return false;
    }
    if (g_active != NULL && g_active != guest) {
        /* One core behind one set of doors: a second live guest would have to
         * share leafos's static binding, and the guest already bound owns it. */
        set_refusal(guest, "GUEST ALREADY ACTIVE");
        guest->status = CREATIVE_GUEST_ERR_ARG;
        return false;
    }
    if (!runtime_init()) {
        set_refusal(guest, "WAMR RUNTIME");
        guest->status = CREATIVE_GUEST_ERR_MODULE;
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

    /* The doors bind to the CALLER's core. A second bind is refused by name by
     * leafos itself (LK_WASM_BIND_BY_ATTACH / _BY_INIT), so this is the one
     * place the adopted core is named. */
    bound = lk_wasm_attach(core);
    if (bound != (int32_t)LK_WASM_BIND_OK) {
        set_refusal(guest, lk_wasm_bind_reason(bound));
        guest->status = CREATIVE_GUEST_REFUSED_BIND;
        release(guest);
        return false;
    }
    guest->attached = true;

    /* THE HANDSHAKE: the guest's abi() and lk_wasm_abi() answer one number, so a
     * guest built against another door surface is refused before one door call
     * can disagree about it. A mismatch detaches again (in release): the core is
     * the caller's and a half-bound guest must not keep the slot. */
    if (!call_i32(guest, guest->abi, 0U, &result)) {
        set_refusal(guest, "ABI CALL");
        guest->status = CREATIVE_GUEST_ERR_WASM;
        release(guest);
        return false;
    }
    guest->guest_abi = (uint32_t)result;
    if (result != lk_wasm_abi()) {
        set_abi_refusal(guest, guest->guest_abi, (uint32_t)lk_wasm_abi());
        guest->status = CREATIVE_GUEST_REFUSED_ABI;
        release(guest);
        return false;
    }

    g_active = guest;
    guest->status = CREATIVE_GUEST_OK;
    guest->ready = true;
    return true;
}

creative_guest_status_t creative_guest_tick(creative_guest_t *guest, uint32_t tick) {
    int32_t result;

    if (guest == NULL || !guest->ready || guest->core == NULL) {
        return CREATIVE_GUEST_ERR_ARG;
    }
    /* A repeated or backwards tick is refused before any WASM call, so the
     * guest's own presented counter cannot be double-driven. Tick 0 is a real
     * tick, so the first-tick test is has_ticked, not last_presented. */
    if (guest->has_ticked && tick <= guest->last_presented) {
        return CREATIVE_GUEST_REFUSED_REPEAT;
    }

    /* THE BRACKET, opening half: the guest marks what it draws, and it must
     * start from a clean dirty set or lk_frame_stats reports the tick's lines
     * as if the guest had drawn them. */
    c_dirty_reset(&guest->core->cc);

    /* The shell's lane, after the caller's lk_tick built the core's: the inks
     * a page draws with are the SHELL's, not the core's (see
     * append_state_host). */
    append_state_host(guest);

    result = (int32_t)tick;
    if (!call_i32(guest, guest->present, 1U, &result)) {
        /* Even a failed call may have drawn through a door, so the bracket is
         * closed here too: an open frame is a wrong frame hash, silently. */
        c_quantize_frame(&guest->core->cc, 0);
        lk_cost_fill(guest->core);
        return CREATIVE_GUEST_ERR_WASM;
    }

    /* THE BRACKET, closing half. The guest wrote cc.work; the panel and the
     * cost readbacks are published by the same two calls lk_draw ends with. */
    c_quantize_frame(&guest->core->cc, 0);
    lk_cost_fill(guest->core);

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
    guest->core = NULL;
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
    case CREATIVE_GUEST_REFUSED_BIND:
        return "REFUSED BIND";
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

/* ---- the five host helpers --------------------------------------------- */

/* Install the whole-frame recorder in the bridge's OWN capture buffer.
 *
 * Never the blob scratch: text and resourceChunk staging write into that
 * mid-frame and would cut a recorded segment's length field. The flush first is
 * what makes the install legal — lk_sketch_capture_set refuses mid-segment, and
 * the segment lk_init leaves open is EMPTY, so closing it paints and records
 * nothing. An installed recorder also rewinds the frame sequence to 0, which is
 * the one public seq rewind a page's frames are numbered by.
 */
static int32_t install_capture(creative_guest_t *guest) {
    int32_t cap = 0;
    uint8_t *buf;

    if (guest == NULL || guest->core == NULL) {
        return -1;
    }
    (void)lk_sketch_flush(guest->core);
    buf = lk_wasm_data_write(LK_WASM_DATA_CAPTURE, &cap);
    if (buf == NULL || cap < 2) {
        return -1;
    }
    return (int32_t)lk_sketch_capture_set(guest->core, buf, (size_t)cap);
}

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
    if (!wasm_runtime_validate_app_addr(guest->instance, (uint32_t)ptr, (uint32_t)len)) {
        return -(len + 1);
    }
    dst = wasm_runtime_addr_app_to_native(guest->instance, (uint32_t)ptr);
    if (dst == NULL) {
        return -(len + 1);
    }
    memcpy(dst, src, (size_t)len);
    return len;
}

int32_t lk_wasm_sketch_begin(void) {
    return install_capture(g_active);
}

int32_t lk_wasm_sketch_capture_open(void) {
    return install_capture(g_active);
}

int32_t lk_wasm_sketch_stream(int32_t ptr, int32_t cap) {
    creative_guest_t *guest = g_active;
    int32_t region = 0;
    int32_t len;
    uint8_t *buf;

    if (guest == NULL || guest->core == NULL) {
        return 0;
    }
    /* A sticky overflow refuses the copy instead of handing back a prefix. */
    if (lk_sketch_capture_overflow(guest->core) != 0) {
        return -1;
    }
    len = (int32_t)lk_sketch_capture_len(guest->core);
    if (len <= 0) {
        return 0;
    }
    buf = lk_wasm_data_write(LK_WASM_DATA_CAPTURE, &region);
    if (buf == NULL || len > region) {
        return -(len + 1);
    }
    return copy_to_guest(guest, ptr, cap, buf, len);
}

int32_t lk_wasm_state_read(int32_t ptr, int32_t cap) {
    creative_guest_t *guest = g_active;
    const uint8_t *buf;
    int32_t region = 0;
    int32_t len;

    if (guest == NULL || guest->core == NULL) {
        return 0;
    }
    /* What is PRESENT in this tick: the core's own lane, rebuilt by lk_tick.
     * The doors answer for the bound core, so the length comes from the door
     * and the base from the native region table. */
    len = lk_wasm_state_len();
    if (len <= 0) {
        return 0;
    }
    buf = lk_wasm_data(LK_WASM_DATA_STATE, &region);
    if (buf == NULL || len > region) {
        return -(len + 1);
    }
    return copy_to_guest(guest, ptr, cap, buf, len);
}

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

/* The lane-selective copy door added at leafos bbcde32. Only the two shapes a
 * generated reader can walk are accepted: CORE|HOST from offset zero, or the
 * MOTION lane alone at the tail. Zero, unknown bits and a skipped host lane
 * are REFUSED (-1), never handed back as a buffer no reader can parse. */
int32_t lk_wasm_state_read_lane(uint32_t ptr, int32_t cap, int32_t lane_mask) {
    creative_guest_t *guest = g_active;
    const uint8_t *buf;
    int32_t region = 0;
    int32_t total;
    int32_t core_len;
    int32_t host_len;
    int32_t at = 0;
    int32_t need;
    const int32_t pair = LK_WASM_STATE_LANE_CORE | LK_WASM_STATE_LANE_HOST;

    if (lane_mask != pair && lane_mask != LK_WASM_STATE_LANE_MOTION) {
        return -1;
    }
    if (guest == NULL || guest->core == NULL) {
        return 0;
    }
    total = lk_wasm_state_len();
    if (total <= 0) {
        return 0;
    }
    buf = lk_wasm_data(LK_WASM_DATA_STATE, &region);
    if (buf == NULL || total > region) {
        return -(total + 1);
    }
    core_len = lk_wasm_state_core_len();
    host_len = lane_len(buf, total, core_len, (uint8_t)LK_STATE_HOST_LANE);
    if (core_len <= 0 || host_len <= 0 || core_len + host_len > total) {
        return 0;
    }
    need = core_len + host_len;
    if (lane_mask == LK_WASM_STATE_LANE_MOTION) {
        at = need;
        need = lane_len(buf, total, at, (uint8_t)LK_STATE_MOTION_LANE);
    }
    if (need <= 0 || at + need > total) {
        return 0;
    }
    return copy_to_guest(guest, (int32_t)ptr, cap, buf + at, need);
}

int32_t lk_wasm_sketch_frame(int32_t ptr, int32_t cap) {
    creative_guest_t *guest = g_active;
    const uint8_t *segment;
    size_t len = 0U;
    int32_t wire;
    uint8_t *dst;

    if (guest == NULL || guest->core == NULL || guest->instance == NULL) {
        return 0;
    }
    segment = lk_sketch_frame(guest->core, &len);
    if (segment == NULL || len == 0U) {
        return 0;
    }
    if (len > 0xFFFFU) {
        return -1;
    }
    /* The segment door carries the little-endian u16 size that
     * lk_sketch_replay expects, so a mirror built from it is byte-identical to
     * the stream the retired AS writer emitted. */
    wire = (int32_t)len + 2;
    if (ptr < 0 || cap < wire) {
        return -(wire + 1);
    }
    if (!wasm_runtime_validate_app_addr(guest->instance, (uint32_t)ptr, (uint32_t)wire)) {
        return -(wire + 1);
    }
    dst = wasm_runtime_addr_app_to_native(guest->instance, (uint32_t)ptr);
    if (dst == NULL) {
        return -(wire + 1);
    }
    dst[0] = (uint8_t)(len & 0xFFU);
    dst[1] = (uint8_t)((len >> 8) & 0xFFU);
    memcpy(dst + 2, segment, len);
    return wire;
}
