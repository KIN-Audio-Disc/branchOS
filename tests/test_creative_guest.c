/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * test_creative_guest.c — the v4 creative GUEST against an ADOPTED core.
 *
 * What this proves, in the order it proves it:
 *
 *   1. the pinned guest (assets/creative/leafos-adopt.wasm, leafOS b0a703c)
 *      loads, passes the refused-door scan, instantiates, attaches to
 *      the caller's core and answers the handshake; its import table is exactly
 *      33 leafos doors plus the six named albatross doors — no third module;
 *   1b. the six albatross doors answer NO_AUTHORITY / UNKNOWN (-1) while
 *       unbound, and project one bound authority snapshot through the leafOS
 *       seam callbacks into the core; an unresolved pair, UNKNOWN time and an
 *       unbound authority each name a refusal without writing media bytes;
 *   2. the guest's linear memory is 2/2 pages FIXED — read from the running
 *      instance, not from the pin's claim about it;
 *   3. drawing through the guest changes the CALLER's core: after a caller
 *      lk_tick and one guest tick the frame hash differs from the tick's and
 *      the ops the guest drew are the ones lk_cost reports — which is also the
 *      proof that the frame bracket closed (a bracket that did not close would
 *      leave lk_cost describing the tick BEFORE the guest drew);
 *   4. the shell's state_host lane landed, which is what gives the page its
 *      inks (an absent host lane reads as opaque black and the guest would
 *      paint a black frame on a black panel);
 *   5. a module that imports a REFUSED door is refused BY NAME before it is
 *      instantiated, and the core is never bound;
 *   6. a module whose abi() disagrees with lk_wasm_abi() is refused BY NAME,
 *      and the one-slot binder is released again.
 *
 * The two probe modules are hand-built wasm below, so both refusals are
 * exercised without a compiler and without a second binary fixture.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <wasm_export.h>

#include <leafos/leafos_core.h>
#include <leafos/leafos_wasm.h>

#include "creative_guest.h"
#include "generated/guest_wasm.inc"

/* A wasm module that imports ONE door from module "leafos" and does nothing
 * else:
 *
 *   00 61 73 6d 01 00 00 00            magic, version 1
 *   01 05 01 60 00 01 7f               type 0: () -> i32
 *   02 1d 01 06 "leafos" 12 "lk_wasm_cover_bind" 00 00
 *                                      one import, kind func, type 0
 *
 * It is never instantiated: the refused-door scan runs on the LOADED module.
 */
static const uint8_t k_imports_refused_door[] = {
    0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, /* \0asm, version 1 */
    0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7F,       /* type 0: () -> i32 */
    0x02, 0x1D, 0x01,                               /* import section, 29 B, 1 */
    0x06, 0x6C, 0x65, 0x61, 0x66, 0x6F, 0x73,       /* "leafos" */
    0x12, 0x6C, 0x6B, 0x5F, 0x77, 0x61, 0x73, 0x6D, /* "lk_wasm_cover_bind" */
    0x5F, 0x63, 0x6F, 0x76, 0x65, 0x72, 0x5F, 0x62, 0x69, 0x6E, 0x64, 0x00, /* kind: function */
    0x00,                                                                   /* type 0 */
};

/* A wasm module that exports abi() -> i32 returning 1 (not the pinned ABI)
 * present() that never draws. Both exports exist so the probe reaches the
 * HANDSHAKE rather than failing on a missing export: the point of this fixture
 * is the abi refusal and the detach that follows it.
 *
 *   00 61 73 6d 01 00 00 00                  magic, version 1
 *   01 0a 02 60 00 01 7f 60 01 7f 01 7f      type 0: () -> i32, type 1: (i32) -> i32
 *   03 03 02 00 01                           two functions, types 0 and 1
 *   07 11 02 03 "abi" 00 00 07 "present" 00 01   export abi=0, present=1
 *   0a 0b 02 04 00 41 01 0b 04 00 41 7f 0b   abi: i32.const 1; present: i32.const -1
 */
static const uint8_t k_abi_mismatch[] = {
    0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00,                   /* \0asm, version 1 */
    0x01, 0x0A, 0x02, 0x60, 0x00, 0x01, 0x7F, 0x60,                   /* type 0, type 1 */
    0x01, 0x7F, 0x01, 0x7F, 0x03, 0x03, 0x02, 0x00, 0x01,             /* two functions */
    0x07, 0x11, 0x02, 0x03, 0x61, 0x62, 0x69, 0x00,                   /* export "abi" */
    0x00, 0x07, 0x70, 0x72, 0x65, 0x73, 0x65, 0x6E,                   /* export "present" */
    0x74, 0x00, 0x01, 0x0A, 0x0B, 0x02, 0x04, 0x00, 0x41, 0x01, 0x0B, /* abi: i32.const 1 */
    0x04, 0x00, 0x41, 0x7F, 0x0B,                                     /* present: i32.const -1 */
};

static uint8_t s_arena[LK_CORE_ARENA_BYTES];
/* The guest keeps a writable copy of the module bytes, so it is static here
 * rather than 19 KiB of test stack. */
static creative_guest_t s_guest;

/* The template's vendored leafOS copy predates the uncommitted lk_alb_* seam,
 * so these three TEST callbacks mirror that seam's contract against the pinned
 * public core API. No product code converts or projects a second time. */
static int s_projection_calls;
static int32_t s_authority_status = LK_ALB_PAUSED;

static int test_ms_to_s(int64_t ms) {
    return ms < 0 || ms > (int64_t)INT64_C(2147483647) * 1000 ? -1 : (int)(ms / 1000);
}

static int test_bind(struct lk_core *core, const lk_alb_facts_t *facts) {
    int duration_s;
    int position_s;

    if (core == NULL || facts == NULL || !facts->has_track) {
        return LK_ALB_ARG_REFUSED;
    }
    if (facts->status == LK_ALB_IDLE || facts->status == LK_ALB_UNAVAILABLE) {
        return LK_ALB_NO_AUTHORITY;
    }
    if (facts->release_id == 0U || facts->track_no == 0U) {
        return LK_ALB_UNRESOLVED_PAIR;
    }
    position_s = test_ms_to_s(facts->position_ms);
    if (position_s < 0) {
        return LK_ALB_UNKNOWN_TIME;
    }
    duration_s = test_ms_to_s(facts->duration_ms);
    lk_media_set(core, duration_s, position_s);
    return LK_ALB_OK;
}

static int test_project_playing(struct lk_core *core, int status) {
    int want;

    ++s_projection_calls;
    if (core == NULL) {
        return LK_ALB_ARG_REFUSED;
    }
    if (status == LK_ALB_PLAYING) {
        want = 1;
    } else if (status == LK_ALB_PAUSED) {
        want = 0;
    } else {
        return LK_ALB_NO_AUTHORITY;
    }
    if (lk_wasm_playing() != want) {
        (void)lk_wasm_toggle_play();
    }
    return want;
}

static const char *test_refusal_name(int code) {
    switch (code) {
    case LK_ALB_UNRESOLVED_PAIR:
        return "UNRESOLVED_PAIR";
    case LK_ALB_NO_AUTHORITY:
        return "NO_AUTHORITY";
    case LK_ALB_UNKNOWN_TIME:
        return "UNKNOWN_TIME";
    default:
        return "ARG_REFUSED";
    }
}

static int32_t test_toggle(void) {
    return s_authority_status;
}

static bool bind_test_albatross(uint32_t release_id, uint16_t track_no, int64_t position_ms,
                                uint8_t status) {
    lk_alb_facts_t facts;
    facts.status = status;
    facts.has_track = 1U;
    facts.release_id = release_id;
    facts.track_no = track_no;
    facts.position_ms = position_ms;
    facts.duration_ms = 65000;
    return creative_guest_bind_albatross(&facts, test_bind, test_project_playing, test_refusal_name,
                                         test_toggle);
}

/* The INSTANCE's own memory: current and maximum pages. 2/2 means the guest
 * cannot grow its linear memory, which is the fact the refused-door list rests
 * on (a door that retains a guest offset is only unsafe if memory can MOVE). */
static void assert_memory_is_fixed(const creative_guest_t *guest) {
    wasm_memory_inst_t memory;

    assert(guest->instance != NULL);
    memory = wasm_runtime_get_default_memory(guest->instance);
    assert(memory != NULL);
    assert(wasm_memory_get_bytes_per_page(memory) == 65536U);
    assert(wasm_memory_get_cur_page_count(memory) == (uint64_t)LEAFOS_ADOPT_MEMORY_PAGES);
    assert(wasm_memory_get_max_page_count(memory) == (uint64_t)LEAFOS_ADOPT_MEMORY_MAX_PAGES);
    /* The pin's own numbers, so a re-pin that grows the module fails here. */
    assert(wasm_memory_get_cur_page_count(memory) == 2U);
    assert(wasm_memory_get_max_page_count(memory) == 2U);
}

int main(void) {
    lk_core *core;
    uint64_t hash_before_guest;
    uint64_t hash_after_guest;
    gfx_stats stats;
    const lk_cost *cost;
    creative_guest_status_t status;
    size_t door_count = 0U;
    size_t albatross_count = 0U;
    NativeSymbol *doors;
    NativeSymbol *albatross_doors;
    const char *const expected_albatross[6] = {"alb_as_media_duration", "alb_as_media_position",
                                               "alb_as_toggle",         "alb_as_pingpong_start",
                                               "alb_as_pingpong_stop",  "alb_as_pingpong_status"};
    int32_t import_count;
    int32_t i;
    size_t slot;
    size_t leafos_imports = 0U;
    size_t albatross_imports = 0U;
    int seen_albatross[6] = {0, 0, 0, 0, 0, 0};

    /* ---- the pinned bytes, by the numbers the derivation emits ---------- */
    assert(strcmp(LEAFOS_ADOPT_WASM_SHA256,
                  "7d70ea0d190a453159b5deeb4916422ec93dae4c09dc760feed6c6b32ec6bf6c") == 0);
    assert(LEAFOS_ADOPT_WASM_BYTES == 47871U);
    assert(LEAFOS_ADOPT_ABI == 524373U);
    assert(LEAFOS_ADOPT_MEMORY_PAGES == 2U && LEAFOS_ADOPT_MEMORY_MAX_PAGES == 2U);
    assert(LEAFOS_ADOPT_IMPORT_COUNT == 39U);
    assert(g_leafos_adopt_wasm[0] == 0x00U && g_leafos_adopt_wasm[1] == 0x61U);

    /* The leafos table is the pin's FULL surface (85), not the 33 the guest
     * imports, and its abi is the pin's. The albatross table is the exact six
     * doors the shipped player imports, kept outside the handshake surface. */
    doors = leafos_door_table(&door_count);
    assert(doors != NULL);
    assert(door_count == 85U);
    assert(strcmp(leafos_door_module(), "leafos") == 0);
    assert(leafos_door_abi() == (int32_t)LEAFOS_ADOPT_ABI);
    /* v0.34.3 adds the four retired v6 style doors to the refused surface:
     * a guest must call style() instead of fill/no_fill/stroke/no_stroke. */
    assert(leafos_refused_count() == 9U);
    assert(leafos_door_refused("lk_wasm_cover_bind"));
    assert(leafos_door_refused("lk_wasm_sketch_capture_set"));
    assert(leafos_door_refused("lk_wasm_fill"));
    assert(leafos_door_refused("lk_wasm_no_fill"));
    assert(leafos_door_refused("lk_wasm_stroke"));
    assert(leafos_door_refused("lk_wasm_no_stroke"));
    albatross_doors = albatross_door_table(&albatross_count);
    assert(albatross_doors != NULL);
    assert(albatross_count == 6U);
    assert(strcmp(albatross_door_module(), "albatross") == 0);
    for (slot = 0U; slot < albatross_count; ++slot) {
        assert(albatross_door_named(expected_albatross[slot]));
    }
    assert(!albatross_door_named("alb_as_load"));
    assert(!albatross_door_named("lk_wasm_fill"));
    /* The honest unbound answers: no device playback is claimed here. */
    assert(alb_as_media_duration() == ALB_UNKNOWN_MS);
    assert(alb_as_media_duration() == -1);
    assert(alb_as_media_position() == ALB_UNKNOWN_POSITION);
    assert(alb_as_media_position() == -1);
    assert(alb_as_toggle() == ALB_NO_AUTHORITY);
    assert(alb_as_toggle() == -1);
    assert(alb_as_pingpong_start(0, 100) == ALB_NO_AUTHORITY);
    assert(alb_as_pingpong_stop() == ALB_NO_AUTHORITY);
    assert(alb_as_pingpong_status() == ALB_NO_AUTHORITY);
    assert(strcmp(creative_guest_albatross_refusal(), "NO_AUTHORITY") == 0);

    core = lk_init(s_arena, sizeof(s_arena), &LK_PROFILE_KIN_BASE);
    assert(core != NULL);
    assert(lk_wasm_bound() == (int32_t)LK_WASM_OWNER_NONE);

    /* ---- 1. instantiate against the adopted core ------------------------ */
    assert(creative_guest_init(&s_guest, core));
    assert(s_guest.ready);
    assert(creative_guest_status(&s_guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_refusal(&s_guest)[0] == '\0');
    assert(creative_guest_presented(&s_guest) == 0U);
    /* The handshake: the guest's abi(), the table's and the core's are one
     * number. */
    assert(creative_guest_abi(&s_guest) == LEAFOS_ADOPT_ABI);
    assert(creative_guest_abi(&s_guest) == (uint32_t)lk_wasm_abi());
    assert(lk_wasm_bound() == (int32_t)LK_WASM_OWNER_ATTACH);

    /* ---- 1b. the bound product projection, then its named refusals ------- */
    assert(strcmp(creative_guest_albatross_refusal(), "NO_AUTHORITY") == 0);
    assert(bind_test_albatross(0x4B494E55U, 7U, 26000, LK_ALB_PLAYING));
    assert(alb_as_media_duration() == 65);
    assert(alb_as_media_position() == 26);
    assert(lk_wasm_media_duration() == 65 && lk_wasm_media_position() == 26);
    assert(creative_guest_albatross_refusal()[0] == '\0');
    s_authority_status = LK_ALB_PAUSED;
    assert(alb_as_toggle() == 0 && lk_wasm_playing() == 0);
    s_authority_status = LK_ALB_PLAYING;
    assert(alb_as_toggle() == 1 && lk_wasm_playing() == 1);
    assert(s_projection_calls == 2);

    /* A refused verb names NO_AUTHORITY and leaves the core's bit alone. */
    s_authority_status = LK_ALB_UNAVAILABLE;
    assert(alb_as_toggle() == -1 && lk_wasm_playing() == 1);
    assert(strcmp(creative_guest_albatross_refusal(), "NO_AUTHORITY") == 0);

    creative_guest_unbind_albatross();
    assert(alb_as_media_duration() == -1 && alb_as_media_position() == -1);
    assert(alb_as_toggle() == -1);
    assert(strcmp(creative_guest_albatross_refusal(), "NO_AUTHORITY") == 0);

    assert(bind_test_albatross(0U, 7U, 26000, LK_ALB_PLAYING));
    assert(alb_as_media_duration() == -1);
    assert(strcmp(creative_guest_albatross_refusal(), "UNRESOLVED_PAIR") == 0);

    assert(bind_test_albatross(0x4B494E55U, 7U, -1, LK_ALB_PLAYING));
    assert(alb_as_media_duration() == -1);
    assert(strcmp(creative_guest_albatross_refusal(), "UNKNOWN_TIME") == 0);

    assert(bind_test_albatross(0x4B494E55U, 7U, 26000, LK_ALB_UNAVAILABLE));
    assert(alb_as_media_duration() == -1);
    assert(strcmp(creative_guest_albatross_refusal(), "NO_AUTHORITY") == 0);
    creative_guest_unbind_albatross();

    /* ---- 1b2. the MODULE's import table, read from the loaded module ----- */
    /* The generated count is checked against WAMR's own view of the bytes, so
     * a pin edited to say 39 without a 39-import module cannot pass. */
    import_count = wasm_runtime_get_import_count(s_guest.module);
    assert(import_count == (int32_t)LEAFOS_ADOPT_IMPORT_COUNT);
    for (i = 0; i < import_count; ++i) {
        wasm_import_t import_type;
        const char *module;

        memset(&import_type, 0, sizeof(import_type));
        wasm_runtime_get_import_type(s_guest.module, i, &import_type);
        module = import_type.module_name;
        assert(module != NULL && import_type.name != NULL);
        assert(import_type.kind == WASM_IMPORT_EXPORT_KIND_FUNC);
        if (strcmp(module, leafos_door_module()) == 0) {
            assert(!leafos_door_refused(import_type.name));
            ++leafos_imports;
        } else if (strcmp(module, albatross_door_module()) == 0) {
            int found = 0;

            for (slot = 0U; slot < 6U; ++slot) {
                if (strcmp(import_type.name, expected_albatross[slot]) == 0) {
                    assert(seen_albatross[slot] == 0);
                    seen_albatross[slot] = 1;
                    found = 1;
                    break;
                }
            }
            assert(found); /* no seventh albatross door, and no duplicate */
            ++albatross_imports;
        } else {
            /* There is no third import module: fail by name, not silently. */
            fprintf(stderr, "creative_guest: unexpected import module %s\n", module);
            assert(0);
        }
    }
    assert(leafos_imports == 33U);
    assert(albatross_imports == 6U);
    for (slot = 0U; slot < 6U; ++slot) {
        assert(seen_albatross[slot] == 1);
    }

    /* ---- 2. the guest's memory is 2/2 and fixed ------------------------- */
    assert_memory_is_fixed(&s_guest);

    /* ---- 3. drawing through the guest changes the CALLER's core --------- */
    /* The caller ticks first: the guest reads the state lane the tick built. */
    lk_tick(core, NULL, 0);
    hash_before_guest = lk_frame_hash(core);
    cost = lk_cost_get(core);
    assert(cost != NULL);

    status = creative_guest_tick(&s_guest, 0U);
    assert(status == CREATIVE_GUEST_OK);
    assert(creative_guest_presented(&s_guest) == 1U);

    hash_after_guest = lk_frame_hash(core);
    assert(hash_after_guest != hash_before_guest);

    /* THE BRACKET: without c_quantize_frame + lk_cost_fill after the guest,
     * these would still describe the tick before it — the pixels would be
     * right and the numbers would be an empty tick. The ops counted are the
     * guest's own (c_dirty_reset zeroed the tick's). */
    stats = lk_frame_stats(core);
    assert(stats.gfx_ops > 0);
    assert(stats.dirty_lines > 0);
    assert(cost->gfx_ops > 0);
    assert(cost->dirty_lines > 0);
    assert(cost->touched_pixels > 0);

    /* ---- 4. the shell's lane landed -------------------------------------- */
    /* The guest's inks are the SHELL's: the core emits state_core only, and an
     * absent state_host ink reads as opaque black. A host lane of zero length
     * here means the page drew black on black. */
    assert(lk_state_host_len(core) > 0U);

    /* An odd logical tick is the guest's own 30 Hz gate, not a failure: the
     * bridge reports it as NOT PRESENT and no frame was presented. */
    status = creative_guest_tick(&s_guest, 1U);
    assert(status == CREATIVE_GUEST_NOT_PRESENT);
    assert(creative_guest_presented(&s_guest) == 1U);

    /* A repeated (or older) tick is refused before any WASM call. */
    assert(creative_guest_tick(&s_guest, 1U) == CREATIVE_GUEST_REFUSED_REPEAT);
    assert(creative_guest_tick(&s_guest, 0U) == CREATIVE_GUEST_REFUSED_REPEAT);

    /* The next even tick presents again and still draws into the same core:
     * the bracket reset the op count, so a non-zero one is the guest's. */
    lk_tick(core, NULL, 0);
    status = creative_guest_tick(&s_guest, 2U);
    assert(status == CREATIVE_GUEST_OK);
    assert(creative_guest_presented(&s_guest) == 2U);
    assert(lk_frame_stats(core).gfx_ops > 0);

    creative_guest_shutdown(&s_guest);
    assert(!s_guest.ready);
    assert(lk_wasm_bound() == (int32_t)LK_WASM_OWNER_NONE);

    /* ---- 5. a refused door is refused BY NAME, before instantiate ------- */
    assert(!creative_guest_init_bytes(&s_guest, core, k_imports_refused_door,
                                      (uint32_t)sizeof(k_imports_refused_door)));
    assert(creative_guest_status(&s_guest) == CREATIVE_GUEST_REFUSED_DOOR);
    assert(strcmp(creative_guest_refusal(&s_guest), "lk_wasm_cover_bind") == 0);
    /* Nothing was bound: the refusal happened before the attach. */
    assert(lk_wasm_bound() == (int32_t)LK_WASM_OWNER_NONE);

    /* ---- 6. an abi mismatch is refused BY NAME, and the slot released --- */
    assert(!creative_guest_init_bytes(&s_guest, core, k_abi_mismatch,
                                      (uint32_t)sizeof(k_abi_mismatch)));
    assert(creative_guest_status(&s_guest) == CREATIVE_GUEST_REFUSED_ABI);
    char abi_mismatch[64];
    (void)snprintf(abi_mismatch, sizeof abi_mismatch, "ABI 1 != %u", (unsigned)LEAFOS_ADOPT_ABI);
    assert(strcmp(creative_guest_refusal(&s_guest), abi_mismatch) == 0);
    /* The mismatch detaches: the core is the caller's and a half-bound guest
     * must not keep the one slot. */
    assert(lk_wasm_bound() == (int32_t)LK_WASM_OWNER_NONE);

    /* ---- 7. the shipped guest still loads after those refusals ---------- */
    assert(creative_guest_init(&s_guest, core));
    assert(s_guest.ready);
    assert(creative_guest_abi(&s_guest) == LEAFOS_ADOPT_ABI);
    creative_guest_shutdown(&s_guest);
    assert(lk_wasm_bound() == (int32_t)LK_WASM_OWNER_NONE);

    printf("creative_guest: %u leafos doors + %u albatross doors, abi %u, "
           "guest %u B, %u/%u pages fixed\n",
           (unsigned)door_count, (unsigned)albatross_count, (unsigned)LEAFOS_ADOPT_ABI,
           (unsigned)LEAFOS_ADOPT_WASM_BYTES, (unsigned)LEAFOS_ADOPT_MEMORY_PAGES,
           (unsigned)LEAFOS_ADOPT_MEMORY_MAX_PAGES);
    return 0;
}
