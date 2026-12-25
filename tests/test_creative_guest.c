/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * test_creative_guest.c — the pure-WAMR host: the pinned leafOS CORE wasm and
 * the pinned creative GUEST wasm, both instantiated in WAMR, bridged at doors.
 *
 * What this proves, in the order it proves it:
 *
 *   1. the pinned core wasm (175,937 B, 0 imports, 57 pages) and the pinned
 *      guest wasm (104,960 B, ABI 524374, 2/2 fixed pages) instantiate from the
 *      generated arrays the firmware flashes, and the guest's abi() answers the
 *      generated handshake number (524374);
 *   1b. the six albatross doors answer NO_AUTHORITY / UNKNOWN (-1) while
 *      unbound, and project one bound authority snapshot through the core's own
 *      media/toggle doors; an unresolved pair, UNKNOWN time and an unavailable
 *      authority each name a refusal;
 *   1c. the guest's import table is exactly 34 leafos doors + 6 albatross
 *      doors, with no third module, and its linear memory is 2/2 FIXED;
 *   2. the 60/30 ordering: two core ticks per panel frame, the guest presents
 *      only on even ticks and refuses a repeated/older tick before any WASM
 *      call;
 *   3. the frame bracket closes: after the guest's present the core's own fb,
 *      the core's hash exports (lk_wasm_hash_lo/_hi) and the host's readbacks
 *      (creative_guest_frame/_frame_hash/_cost) all describe the frame the
 *      guest drew — not the empty core tick before it;
 *   4. the extended 21-field state_host lane (ids 64..84): with no authored
 *      publish the lane carries 13 fields (shell facts + host-fact defaults);
 *      the guest's own worldAuthored publish makes it 21; a staged publish is
 *      mirrored verbatim and follows a change; a bound Albatross snapshot
 *      supplies pos/dur (73/74); an old reader that knows only ids 64..69
 *      skips the 15 appended ids by their declared width;
 *   5. worldAuthored copies the guest's TLV+CRC bytes VERBATIM, refuses bad
 *      present/len/ptr with the leafOS names, leaves the last record alone on
 *      a refusal, and omits the authored ids on a corrupt CRC or present=0;
 *   6. a module that imports a REFUSED door is refused BY NAME before it is
 *      instantiated; a module whose abi() disagrees with the pin is refused BY
 *      NAME; the shipped guest still loads after both refusals.
 *
 * The two probe modules are hand-built wasm below, so both refusals are
 * exercised without a compiler and without a second binary fixture.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <wasm_export.h>

#include <gyrfalcon.h>
#include <leafos/leafos_abi.generated.h>
#include <leafos/leafos_core.h>
#include <leafos/leafos_wire.h>

#include "audio_player.h"
#include "creative_guest.h"
#include "device_seek_sink.h"
#include "generated/guest_wasm.inc"
#include "kdp_protocol_table.inc"

/* Counting fakes for the device host's one audio_player_seek sink: this test
 * owns the core's motion lane, not an audible decoder or codec. */
static uint32_t s_device_seeks;
static uint32_t s_device_last_seek_ms;
static uint32_t s_device_duration_ms = 65000U;
static audio_player_state_t s_device_state = AUDIO_PLAYER_PAUSED;

bool audio_player_seek(uint32_t position_ms) {
    s_device_seeks++;
    s_device_last_seek_ms = position_ms;
    return true;
}

bool audio_player_info(audio_player_info_t *info) {
    if (info == NULL || s_device_duration_ms == 0U) {
        return false;
    }
    info->duration_ms = s_device_duration_ms;
    info->sample_rate = AUDIO_PLAYER_SAMPLE_RATE;
    info->channels = AUDIO_PLAYER_CHANNELS;
    return true;
}

audio_player_state_t audio_player_state(void) {
    return s_device_state;
}

/* A wasm module that imports ONE refused door from module "leafos" and does
 * nothing else. It is never instantiated: the refused-door scan runs on the
 * LOADED module. */
static const uint8_t k_imports_refused_door[] = {
    0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, /* \0asm, version 1 */
    0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7F,       /* type 0: () -> i32 */
    0x02, 0x1D, 0x01,                               /* import section, 29 B, 1 */
    0x06, 0x6C, 0x65, 0x61, 0x66, 0x6F, 0x73,       /* "leafos" */
    0x12, 0x6C, 0x6B, 0x5F, 0x77, 0x61, 0x73, 0x6D, /* "lk_wasm_cover_bind" */
    0x5F, 0x63, 0x6F, 0x76, 0x65, 0x72, 0x5F, 0x62, 0x69, 0x6E, 0x64, 0x00, 0x00,
};

/* A wasm module that exports abi() -> i32 returning 1 (not the pinned ABI) and
 * present() that never draws. Both exports exist so the probe reaches the
 * HANDSHAKE rather than failing on a missing export. */
static const uint8_t k_abi_mismatch[] = {
    0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00,                   /* \0asm, version 1 */
    0x01, 0x0A, 0x02, 0x60, 0x00, 0x01, 0x7F, 0x60,                   /* type 0, type 1 */
    0x01, 0x7F, 0x01, 0x7F, 0x03, 0x03, 0x02, 0x00, 0x01,             /* two functions */
    0x07, 0x11, 0x02, 0x03, 0x61, 0x62, 0x69, 0x00,                   /* export "abi" */
    0x00, 0x07, 0x70, 0x72, 0x65, 0x73, 0x65, 0x6E,                   /* export "present" */
    0x74, 0x00, 0x01, 0x0A, 0x0B, 0x02, 0x04, 0x00, 0x41, 0x01, 0x0B, /* abi: i32.const 1 */
    0x04, 0x00, 0x41, 0x7F, 0x0B,                                     /* present: i32.const -1 */
};

/* The guest keeps writable copies of the module bytes, so it is static here
 * rather than ~230 KiB of test stack. */
static creative_guest_t s_guest;

/* ---- small WAMR call helpers ------------------------------------------- */

static int32_t core_call0(creative_guest_t *guest, const char *name) {
    wasm_function_inst_t fn;
    uint32_t argv[1] = {0U};

    assert(guest->core_instance != NULL);
    fn = wasm_runtime_lookup_function(guest->core_instance, name);
    assert(fn != NULL);
    assert(wasm_runtime_call_wasm(guest->core_env, fn, 0U, argv));
    return (int32_t)argv[0];
}

static int32_t core_call1(creative_guest_t *guest, const char *name, int32_t a0) {
    wasm_function_inst_t fn;
    uint32_t argv[1];

    argv[0] = (uint32_t)a0;
    fn = wasm_runtime_lookup_function(guest->core_instance, name);
    assert(fn != NULL);
    assert(wasm_runtime_call_wasm(guest->core_env, fn, 1U, argv));
    return (int32_t)argv[0];
}

static void core_call2(creative_guest_t *guest, const char *name, int32_t a0, int32_t a1) {
    wasm_function_inst_t fn;
    uint32_t argv[2];

    argv[0] = (uint32_t)a0;
    argv[1] = (uint32_t)a1;
    fn = wasm_runtime_lookup_function(guest->core_instance, name);
    assert(fn != NULL);
    assert(wasm_runtime_call_wasm(guest->core_env, fn, 2U, argv));
}

static int32_t guest_export0(creative_guest_t *guest, const char *name) {
    wasm_function_inst_t fn;
    uint32_t argv[1] = {0U};

    fn = wasm_runtime_lookup_function(guest->instance, name);
    assert(fn != NULL);
    assert(wasm_runtime_call_wasm(guest->env, fn, 0U, argv));
    return (int32_t)argv[0];
}

static uint8_t *guest_memory(creative_guest_t *guest, uint32_t offset, uint32_t len) {
    wasm_memory_inst_t memory = wasm_runtime_get_default_memory(guest->instance);
    uint64_t bytes;

    assert(memory != NULL);
    bytes = wasm_memory_get_cur_page_count(memory) * wasm_memory_get_bytes_per_page(memory);
    if ((uint64_t)offset + (uint64_t)len > bytes) {
        return NULL;
    }
    return wasm_runtime_addr_app_to_native(guest->instance, offset);
}

/* ---- albatross test authority ------------------------------------------ */

static int s_toggle_calls;
static int32_t s_authority_status = LK_ALB_PAUSED;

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
    ++s_toggle_calls;
    return s_authority_status;
}

static bool bind_test_albatross(uint32_t release_id, uint16_t track_no, int64_t position_ms,
                                uint8_t status) {
    lk_alb_facts_t facts;

    memset(&facts, 0, sizeof(facts));
    facts.status = status;
    facts.has_track = 1U;
    facts.release_id = release_id;
    facts.track_no = track_no;
    facts.position_ms = position_ms;
    facts.duration_ms = 65000;
    return creative_guest_bind_albatross(&facts, test_refusal_name, test_toggle);
}

/* ---- the state_host lane helpers --------------------------------------- */

/* Copy CORE|HOST through the real host helper (lk_wasm_state_read_lane) into
 * the guest's own state buffer, skip the state_core lane and return the
 * state_host record payload length (0 on refusal). */
static size_t state_host_record(creative_guest_t *guest, uint8_t *out, size_t cap) {
    int32_t ptr = guest_export0(guest, "state_ptr");
    int32_t state_cap = guest_export0(guest, "state_cap");
    int32_t total;
    uint8_t *src;
    size_t at;
    size_t payload;

    assert(ptr > 0 && state_cap > 0);
    total = lk_wasm_state_read_lane(ptr, state_cap,
                                    (int32_t)(LK_WASM_STATE_LANE_CORE | LK_WASM_STATE_LANE_HOST));
    assert(total > 0 && (size_t)total <= cap);
    src = guest_memory(guest, (uint32_t)ptr, (uint32_t)total);
    assert(src != NULL);
    memcpy(out, src, (size_t)total);
    assert(out[0] == (uint8_t)KDP_OP_STATE_CORE);
    at = 2U + (size_t)out[1];
    assert(at + 2U <= (size_t)total);
    assert(out[at] == (uint8_t)KDP_OP_STATE_HOST);
    payload = (size_t)out[at + 1U];
    assert(at + 2U + payload <= (size_t)total);
    memmove(out, out + at + 2U, payload);
    return payload;
}

/* Walk the whole record with the PIN'S table and collect its ids in order. */
static size_t state_host_ids(const uint8_t *record, size_t len, uint8_t *ids, size_t cap) {
    const kdp_record_field *fields;
    size_t field_count = 0U;
    kdp_record_reader reader;
    uint8_t id;
    uint8_t width;
    const uint8_t *value;
    size_t count = 0U;
    int rc;

    fields = kdp_record_table(KDP_OP_STATE_HOST, &field_count);
    assert(fields != NULL);
    assert(kdp_record_open(&reader, record, len, fields, field_count) == (int)KDP_RECORD_OK);
    while ((rc = kdp_record_next(&reader, fields, field_count, &id, &width, &value)) == 1) {
        assert(width > 0U || id == KDP_RECORD_STATE_HOST_ID_LABEL);
        if (ids != NULL && count < cap) {
            ids[count] = id;
        }
        ++count;
    }
    assert(rc == 0);
    assert(reader.at == len);
    return count;
}

/* Read one id's value from the record, or false when the id is absent. */
static bool state_host_value(const uint8_t *record, size_t len, uint8_t id, uint32_t *value) {
    const kdp_record_field *fields;
    size_t field_count = 0U;
    kdp_record_reader reader;
    uint8_t found_id;
    uint8_t width;
    const uint8_t *raw;
    int rc;

    fields = kdp_record_table(KDP_OP_STATE_HOST, &field_count);
    assert(fields != NULL);
    assert(kdp_record_open(&reader, record, len, fields, field_count) == (int)KDP_RECORD_OK);
    while ((rc = kdp_record_next(&reader, fields, field_count, &found_id, &width, &raw)) == 1) {
        if (found_id == id) {
            *value = kdp_record_get_u(raw, width);
            return true;
        }
    }
    assert(rc == 0);
    return false;
}

/* Build the leafOS Shape A authored-world record: a few state_core fields,
 * then the eight leafOS-authored state_host fields, then the trailing
 * little-endian CRC-32 (the leafos_wire helper, not a second CRC here). */
static size_t build_authored_record(uint8_t *out, size_t cap, uint8_t status, uint32_t release_id,
                                    uint16_t track_no, uint16_t queue_index, uint16_t queue_count,
                                    uint8_t queue_repeat, uint8_t queue_context, uint8_t refusal) {
    kdp_record_writer writer;
    size_t at = 0U;
    uint32_t crc;

    assert(cap >= (size_t)CREATIVE_GUEST_AUTHORED_BYTES);
    assert(kdp_record_begin_state_core(&writer, out, cap) == (int)KDP_RECORD_OK);
    assert(kdp_record_put_u8(&writer, KDP_RECORD_STATE_CORE_ID_SCREEN, 4U) == (int)KDP_RECORD_OK);
    assert(kdp_record_put_u8(&writer, KDP_RECORD_STATE_CORE_ID_PLAYING, 1U) == (int)KDP_RECORD_OK);
    assert(kdp_record_put_i16(&writer, KDP_RECORD_STATE_CORE_ID_SELECTION, 7) ==
           (int)KDP_RECORD_OK);
    at = kdp_record_len(&writer);
    assert(kdp_record_begin_state_host(&writer, out + at, cap - at) == (int)KDP_RECORD_OK);
    assert(kdp_record_put_u8(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS, status) ==
           (int)KDP_RECORD_OK);
    assert(kdp_record_put_u32(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_RELEASE_ID, release_id) ==
           (int)KDP_RECORD_OK);
    assert(kdp_record_put_u16(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_TRACK_NO, track_no) ==
           (int)KDP_RECORD_OK);
    assert(kdp_record_put_u16(&writer, KDP_RECORD_STATE_HOST_ID_QUEUE_INDEX, queue_index) ==
           (int)KDP_RECORD_OK);
    assert(kdp_record_put_u16(&writer, KDP_RECORD_STATE_HOST_ID_QUEUE_COUNT, queue_count) ==
           (int)KDP_RECORD_OK);
    assert(kdp_record_put_u8(&writer, KDP_RECORD_STATE_HOST_ID_QUEUE_REPEAT, queue_repeat) ==
           (int)KDP_RECORD_OK);
    assert(kdp_record_put_u8(&writer, KDP_RECORD_STATE_HOST_ID_QUEUE_CONTEXT, queue_context) ==
           (int)KDP_RECORD_OK);
    assert(kdp_record_put_u8(&writer, KDP_RECORD_STATE_HOST_ID_MEDIA_REFUSAL, refusal) ==
           (int)KDP_RECORD_OK);
    at += kdp_record_len(&writer);
    assert(at + 4U <= cap);
    crc = lk_wire_crc32(out, at);
    lk_wire_put_u32(out + at, crc);
    return at + 4U;
}

/* Stage the record in the guest's own linear memory and call the worldAuthored
 * door the way the guest does: the host copies those bytes verbatim. */
static void publish_authored(creative_guest_t *guest, const uint8_t *record, size_t len,
                             int32_t present) {
    int32_t ptr = guest_export0(guest, "input_ptr");
    uint8_t *dst;

    assert(ptr > 0);
    assert(len <= (size_t)CREATIVE_GUEST_AUTHORED_BYTES);
    dst = guest_memory(guest, (uint32_t)ptr, (uint32_t)len);
    assert(dst != NULL);
    memcpy(dst, record, len);
    assert(lk_wasm_world_authored(ptr, (int32_t)len, present) == (int32_t)len);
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
    creative_guest_t *guest = &s_guest;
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
    int32_t tick;
    uint64_t hash_before_guest;
    uint64_t hash_after_guest;
    const uint8_t *frame;
    uint32_t frame_len = 0U;
    creative_guest_cost_t cost;
    uint8_t lane[CREATIVE_STATE_ARENA_BYTES];
    size_t lane_len;
    uint8_t host_ids[KDP_OP_STATE_HOST_FIELD_COUNT];
    uint32_t field_value = 0U;
    uint8_t authored[CREATIVE_GUEST_AUTHORED_BYTES];
    size_t authored_len;
    size_t p;

    /* ---- the pinned bytes, by the numbers the derivation emits ---------- */
    assert(strcmp(LEAFOS_ADOPT_WASM_SHA256,
                  "c8d4f11d3fc50361810758d3b6c2e578da71041e9b8fe7c0b1de1b62aaf7634e") == 0);
    assert(LEAFOS_ADOPT_WASM_BYTES == 104960U);
    assert(LEAFOS_ADOPT_ABI == 524374U);
    assert(LEAFOS_ADOPT_ABI == (unsigned)LK_WASM_ABI);
    assert(LEAFOS_ADOPT_MEMORY_PAGES == 2U && LEAFOS_ADOPT_MEMORY_MAX_PAGES == 2U);
    assert(LEAFOS_ADOPT_IMPORT_COUNT == 40U);
    assert(g_leafos_adopt_wasm[0] == 0x00U && g_leafos_adopt_wasm[1] == 0x61U);
    assert(strcmp(LEAFOS_CORE_WASM_SHA256,
                  "117abed7b66ebde71b995352a39cba88b124f0ffc2ad20feb0eb74326a874be6") == 0);
    assert(LEAFOS_CORE_WASM_BYTES == 175937U);
    assert(LEAFOS_CORE_ABI == 524374U);
    assert(LEAFOS_CORE_WASM_IMPORT_COUNT == 0U);
    assert(LEAFOS_CORE_WASM_EXPORT_COUNT == 221U);
    assert(LEAFOS_CORE_WASM_MEMORY_PAGES == 57U);
    assert(g_leafos_core_wasm[0] == 0x00U && g_leafos_core_wasm[1] == 0x61U);

    /* The leafos table is the pin's FULL surface (86), not the 34 the guest
     * imports, and its abi is the pin's. The albatross table is the exact six
     * doors the shipped player imports, kept outside the handshake surface. */
    doors = leafos_door_table(&door_count);
    assert(doors != NULL);
    assert(door_count == 86U);
    assert(strcmp(leafos_door_module(), "leafos") == 0);
    assert(leafos_door_abi() == (int32_t)LEAFOS_ADOPT_ABI);
    assert(leafos_refused_count() == 9U);
    assert(leafos_door_refused("lk_wasm_cover_bind"));
    assert(leafos_door_refused("lk_wasm_text_bind"));
    assert(leafos_door_refused("lk_wasm_atlas_bind"));
    assert(leafos_door_refused("lk_wasm_pack_bind"));
    assert(leafos_door_refused("lk_wasm_sketch_capture_set"));
    assert(leafos_door_refused("lk_wasm_fill"));
    assert(leafos_door_refused("lk_wasm_no_fill"));
    assert(leafos_door_refused("lk_wasm_stroke"));
    assert(leafos_door_refused("lk_wasm_no_stroke"));
    assert(!leafos_door_refused("lk_wasm_style"));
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

    /* Nothing published an authored record before the first tick: the two
     * views answer ABSENT rather than handing back a zero-length record. */
    assert(lk_wasm_world_authored_present() == 0);
    {
        int32_t view_len = 7;

        assert(lk_wasm_world_authored_bytes(&view_len) == NULL);
        assert(view_len == 0);
    }

    /* ---- 1. instantiate the pinned core wasm + pinned guest wasm --------- */
    if (!creative_guest_init(guest)) {
        fprintf(stderr, "creative_guest_init refused: status=%d refusal=%s\n",
                (int)creative_guest_status(guest), creative_guest_refusal(guest));
    }
    assert(guest->ready);
    assert(creative_guest_status(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_refusal(guest)[0] == '\0');
    assert(creative_guest_presented(guest) == 0U);
    assert(guest->core_instance != NULL && guest->core_module != NULL);
    /* The core wasm is freestanding: zero imports, the pinned page count. */
    assert(wasm_runtime_get_import_count(guest->core_module) == 0);
    {
        wasm_memory_inst_t core_mem = wasm_runtime_get_default_memory(guest->core_instance);

        assert(core_mem != NULL);
        /* WAMR reports the no-max core memory as one page of its whole size on
         * this build; the byte count is the module's declared 57 pages. */
        assert(wasm_memory_get_cur_page_count(core_mem) *
                   wasm_memory_get_bytes_per_page(core_mem) ==
               (uint64_t)LEAFOS_CORE_WASM_MEMORY_PAGES * 65536ULL);
    }
    /* The handshake: the guest's abi() and the generated pin's ABI are one
     * number (the core wasm exports no lk_wasm_abi; the generated table and
     * leafos_abi.generated.h are the authority). */
    assert(creative_guest_abi(guest) == LEAFOS_ADOPT_ABI);
    assert(creative_guest_abi(guest) == (uint32_t)leafos_door_abi());
    assert(creative_guest_abi(guest) == (uint32_t)LK_WASM_ABI);
    assert(core_call0(guest, "lk_wasm_init") == 1); /* re-init keeps the one core */

    /* ---- 1b. the bound product projection, then its named refusals ------- */
    assert(strcmp(creative_guest_albatross_refusal(), "NO_AUTHORITY") == 0);
    assert(bind_test_albatross(0x4B494E55U, 7U, 26000, LK_ALB_PLAYING));
    assert(alb_as_media_duration() == 65);
    assert(alb_as_media_position() == 26);
    assert(core_call0(guest, "lk_wasm_media_duration") == 65);
    assert(core_call0(guest, "lk_wasm_media_position") == 26);
    assert(creative_guest_albatross_refusal()[0] == '\0');
    s_authority_status = LK_ALB_PAUSED;
    assert(alb_as_toggle() == 0 && core_call0(guest, "lk_wasm_playing") == 0);
    s_authority_status = LK_ALB_PLAYING;
    assert(alb_as_toggle() == 1 && core_call0(guest, "lk_wasm_playing") == 1);
    assert(s_toggle_calls == 2);

    /* A refused verb names NO_AUTHORITY and leaves the core's bit alone. */
    s_authority_status = LK_ALB_UNAVAILABLE;
    assert(alb_as_toggle() == -1 && core_call0(guest, "lk_wasm_playing") == 1);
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

    /* ---- 1c. the MODULE's import table, read from the loaded module ----- */
    import_count = wasm_runtime_get_import_count(guest->module);
    assert(import_count == (int32_t)LEAFOS_ADOPT_IMPORT_COUNT);
    for (i = 0; i < import_count; ++i) {
        wasm_import_t import_type;
        const char *module;

        memset(&import_type, 0, sizeof(import_type));
        wasm_runtime_get_import_type(guest->module, i, &import_type);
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
    assert(leafos_imports == 34U);
    assert(albatross_imports == 6U);
    for (slot = 0U; slot < 6U; ++slot) {
        assert(seen_albatross[slot] == 1);
    }

    /* ---- 2. the guest's memory is 2/2 and fixed ------------------------- */
    assert_memory_is_fixed(guest);

    /* ---- 3. the 60/30 ordering and the closed frame bracket -------------- */
    assert(creative_guest_event(guest, 1, 0, 0, 0) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    tick = creative_guest_tick_index(guest);
    assert(tick == 2);
    hash_before_guest = creative_guest_frame_hash(guest);
    frame = creative_guest_frame(guest, &frame_len);
    assert(frame != NULL && frame_len == 240U * 240U);
    assert(gfx_hash_frame(frame, frame_len) == hash_before_guest);

    status = creative_guest_tick(guest, (uint32_t)tick);
    assert(status == CREATIVE_GUEST_OK);
    assert(creative_guest_presented(guest) == 1U);
    hash_after_guest = creative_guest_frame_hash(guest);
    assert(hash_after_guest != hash_before_guest);

    /* THE BRACKET: the core's OWN fb buffer and its hash exports describe the
     * guest's frame, and the host's cost readbacks carry the guest's ops. */
    {
        uint32_t lo = (uint32_t)core_call0(guest, "lk_wasm_hash_lo");
        uint32_t hi = (uint32_t)core_call0(guest, "lk_wasm_hash_hi");

        assert((((uint64_t)hi << 32) | (uint64_t)lo) == hash_after_guest);
    }
    assert(creative_guest_cost(guest, &cost));
    assert(cost.gfx_ops > 0);
    assert(cost.dirty_lines > 0);
    assert(cost.touched_pixels > 0);
    assert(cost.cycles_est > 0);
    assert(core_call0(guest, "lk_wasm_gfx_ops") == cost.gfx_ops);
    assert(core_call0(guest, "lk_wasm_touched_pixels") == cost.touched_pixels);
    assert(core_call0(guest, "lk_wasm_dirty_lines") == cost.dirty_lines);
    assert(core_call0(guest, "lk_wasm_cycles") == cost.cycles_est);
    assert(core_call0(guest, "lk_wasm_audio_margin") == cost.audio_margin);
    assert(core_call0(guest, "lk_wasm_power") == cost.power_est);

    /* ---- 4a. the state_host lane with no authored publish yet ------------ */
    /* The shell's append ran BEFORE present(), when nothing had published:
     * 13 fields — ids 64..69 and the host facts 73,74,80..84 — and every
     * leafOS-authored id OMITTED rather than invented. */
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_ids(lane, lane_len, host_ids, KDP_OP_STATE_HOST_FIELD_COUNT) == 13U);
    {
        const uint8_t expected13[13] = {
            (uint8_t)KDP_RECORD_STATE_HOST_ID_FG,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_BG,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_ACCENT,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_LAYERS,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_LABEL,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_COVER,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_MEDIA_POS_MS,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_MEDIA_DUR_MS,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_MEDIA_AUDIO_ASSET,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_MEDIA_CODEC,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_MEDIA_BITS,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_MEDIA_CHANNELS,
            (uint8_t)KDP_RECORD_STATE_HOST_ID_MEDIA_RATE,
        };

        assert(memcmp(host_ids, expected13, sizeof(expected13)) == 0);
    }
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_FG, &field_value) &&
           field_value == (uint32_t)core_call1(guest, "lk_wasm_token_get", 0));
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_BG, &field_value) &&
           field_value == (uint32_t)core_call1(guest, "lk_wasm_token_get", 1));
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_ACCENT, &field_value) &&
           field_value == (uint32_t)core_call1(guest, "lk_wasm_token_get", 2));
    {
        uint32_t layers = 0U;

        for (i = 0; i < 4; ++i) {
            if (core_call1(guest, "lk_wasm_layer_visible_get", i) > 0) {
                layers |= 1U << (8U * (uint32_t)i);
            }
        }
        assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_LAYERS, &field_value) &&
               field_value == layers);
    }
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_LABEL, &field_value) &&
           field_value == 0U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_COVER, &field_value) &&
           field_value == 0U);
    /* Host facts unbound: pos 0, dur -1, asset -1, codec/bits/channels/rate 0. */
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_POS_MS, &field_value) &&
           field_value == 0U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_DUR_MS, &field_value) &&
           field_value == (uint32_t)-1);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_AUDIO_ASSET,
                            &field_value) &&
           field_value == (uint32_t)-1);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_CODEC, &field_value) &&
           field_value == 0U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_BITS, &field_value) &&
           field_value == 0U);
    assert(
        state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_CHANNELS, &field_value) &&
        field_value == 0U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_RATE, &field_value) &&
           field_value == 0U);

    /* ---- 4b. the guest's OWN authored publish lands on the next lane ----- */
    /* The shipped guest published its own TLV+CRC record at the end of its
     * first present. The next frame's append mirrors all 21 fields in pin
     * order (64..84). */
    {
        int32_t view_len = -1;
        const uint8_t *view = lk_wasm_world_authored_bytes(&view_len);

        assert(lk_wasm_world_authored_present() == 1);
        assert(view != NULL && view_len > 4);
        assert(lk_wire_crc32(view, (size_t)view_len - 4U) == lk_wire_get_u32(view + view_len - 4));
    }
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_tick_index(guest) == 4);
    status = creative_guest_tick(guest, 4U);
    assert(status == CREATIVE_GUEST_OK);
    assert(creative_guest_presented(guest) == 2U);
    { /* the guest's published values: default idle, no pair, cursor none */
        int32_t view_len = 0;
        const uint8_t *view = lk_wasm_world_authored_bytes(&view_len);
        kdp_record_reader r;
        const kdp_record_field *hfields;
        size_t hcount = 0U;
        uint8_t id, width;
        const uint8_t *raw;
        uint32_t status_value = 999U, release_value = 999U;

        assert(view != NULL);
        hfields = kdp_record_table(KDP_OP_STATE_HOST, &hcount);
        assert(hfields != NULL);
        assert(kdp_record_open(&r, view, (size_t)view_len - 4U, hfields, hcount) ==
               (int)KDP_RECORD_OK);
        while (kdp_record_next(&r, hfields, hcount, &id, &width, &raw) == 1) {
            if (id == KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS) {
                status_value = kdp_record_get_u(raw, width);
            }
            if (id == KDP_RECORD_STATE_HOST_ID_MEDIA_RELEASE_ID) {
                release_value = kdp_record_get_u(raw, width);
            }
        }
        lane_len = state_host_record(guest, lane, sizeof(lane));
        assert(state_host_ids(lane, lane_len, host_ids, KDP_OP_STATE_HOST_FIELD_COUNT) == 21U);
        for (p = 0U; p < 21U; ++p) {
            assert(host_ids[p] == (uint8_t)(KDP_RECORD_STATE_HOST_ID_FG + p));
        }
        assert(
            state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS, &field_value) &&
            field_value == status_value);
        assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_RELEASE_ID,
                                &field_value) &&
               field_value == release_value);
    }

    /* An odd logical tick is the guest's own 30 Hz gate, not a failure: the
     * bridge reports it as NOT PRESENT and no frame was presented. The lane
     * is still appended (it is the shell's half of THAT tick). */
    status = creative_guest_tick(guest, 5U);
    assert(status == CREATIVE_GUEST_NOT_PRESENT);
    assert(creative_guest_presented(guest) == 2U);
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_ids(lane, lane_len, NULL, 0U) == 21U);

    /* ---- 4c. a staged authored publish is mirrored verbatim ------------- */
    authored_len =
        build_authored_record(authored, sizeof(authored), 2U, 0x4B494E55U, 7U, 3U, 12U, 1U, 2U, 0U);
    publish_authored(guest, authored, authored_len, 1);
    assert(lk_wasm_world_authored_present() == 1);
    {
        int32_t view_len = -1;
        const uint8_t *view = lk_wasm_world_authored_bytes(&view_len);

        assert(view != NULL && view_len == (int32_t)authored_len);
        assert(memcmp(view, authored, authored_len) == 0); /* VERBATIM */
    }
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_tick_index(guest) == 6);
    status = creative_guest_tick(guest, 6U);
    assert(status == CREATIVE_GUEST_OK);
    assert(creative_guest_presented(guest) == 3U);
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_ids(lane, lane_len, host_ids, KDP_OP_STATE_HOST_FIELD_COUNT) == 21U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS, &field_value) &&
           field_value == 2U);
    assert(
        state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_RELEASE_ID, &field_value) &&
        field_value == 0x4B494E55U);
    assert(
        state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_TRACK_NO, &field_value) &&
        field_value == 7U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_QUEUE_INDEX, &field_value) &&
           field_value == 3U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_QUEUE_COUNT, &field_value) &&
           field_value == 12U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_QUEUE_REPEAT, &field_value) &&
           field_value == 1U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_QUEUE_CONTEXT, &field_value) &&
           field_value == 2U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_REFUSAL, &field_value) &&
           field_value == 0U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_POS_MS, &field_value) &&
           field_value == 0U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_DUR_MS, &field_value) &&
           field_value == (uint32_t)-1);

    /* Change the published authored fields: the lane follows them verbatim. */
    authored_len = build_authored_record(authored, sizeof(authored), 3U, 0x4B494E55U, 7U, 0xFFFFU,
                                         12U, 2U, 4U, 5U);
    publish_authored(guest, authored, authored_len, 1);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_tick_index(guest) == 8);
    assert(creative_guest_tick(guest, 8U) == CREATIVE_GUEST_OK);
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_ids(lane, lane_len, NULL, 0U) == 21U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS, &field_value) &&
           field_value == 3U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_QUEUE_INDEX, &field_value) &&
           field_value == 0xFFFFU);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_QUEUE_REPEAT, &field_value) &&
           field_value == 2U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_QUEUE_CONTEXT, &field_value) &&
           field_value == 4U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_REFUSAL, &field_value) &&
           field_value == 5U);

    /* An OLD reader that knows only the pin's first six fields (ids 64..69)
     * still reads fg..cover, skips the 15 appended ids by their declared
     * widths and lands exactly at the record's end. */
    {
        const kdp_record_field *fields;
        size_t field_count = 0U;
        kdp_record_reader old_reader;
        uint8_t old_id;
        uint8_t old_width;
        const uint8_t *old_value;
        uint32_t old_fg = 0U;
        uint32_t old_bg = 0U;
        uint32_t old_accent = 0U;
        uint32_t old_layers = 0U;
        uint32_t old_cover = 0U;
        bool seen_label = false;
        bool seen_cover = false;
        size_t old_count = 6U; /* the first six rows of the pin's table */
        size_t skipped_appended = 0U;
        int rc;

        fields = kdp_record_table(KDP_OP_STATE_HOST, &field_count);
        assert(fields != NULL && field_count == KDP_OP_STATE_HOST_FIELD_COUNT);
        assert(kdp_record_open(&old_reader, lane, lane_len, fields, old_count) ==
               (int)KDP_RECORD_OK);
        while ((rc = kdp_record_next(&old_reader, fields, old_count, &old_id, &old_width,
                                     &old_value)) == 1) {
            if (old_id == KDP_RECORD_STATE_HOST_ID_FG) {
                old_fg = kdp_record_get_u(old_value, old_width);
            } else if (old_id == KDP_RECORD_STATE_HOST_ID_BG) {
                old_bg = kdp_record_get_u(old_value, old_width);
            } else if (old_id == KDP_RECORD_STATE_HOST_ID_ACCENT) {
                old_accent = kdp_record_get_u(old_value, old_width);
            } else if (old_id == KDP_RECORD_STATE_HOST_ID_LAYERS) {
                old_layers = kdp_record_get_u(old_value, old_width);
            } else if (old_id == KDP_RECORD_STATE_HOST_ID_LABEL) {
                seen_label = true;
                assert(old_width == 0U);
            } else if (old_id == KDP_RECORD_STATE_HOST_ID_COVER) {
                seen_cover = true;
                old_cover = kdp_record_get_u(old_value, old_width);
            } else {
                assert(old_id >= KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS);
                assert(old_width == 1U || old_width == 2U || old_width == 4U || old_width == 0U);
                ++skipped_appended;
            }
        }
        assert(rc == 0);
        assert(old_reader.at == lane_len);
        assert(old_fg == (uint32_t)core_call1(guest, "lk_wasm_token_get", 0));
        assert(old_bg == (uint32_t)core_call1(guest, "lk_wasm_token_get", 1));
        assert(old_accent == (uint32_t)core_call1(guest, "lk_wasm_token_get", 2));
        assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_LAYERS, &field_value) &&
               old_layers == field_value);
        assert(seen_label && seen_cover && old_cover == 0U);
        assert(skipped_appended == 15U);
    }

    /* ---- 4d. host facts from a bound Albatross snapshot ----------------- */
    assert(bind_test_albatross(0x4B494E55U, 7U, 26000, LK_ALB_PLAYING));
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_tick_index(guest) == 10);
    assert(creative_guest_tick(guest, 10U) == CREATIVE_GUEST_OK);
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_POS_MS, &field_value) &&
           field_value == 26000U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_DUR_MS, &field_value) &&
           field_value == 65000U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_AUDIO_ASSET,
                            &field_value) &&
           field_value == (uint32_t)-1);
    creative_guest_unbind_albatross();
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_tick_index(guest) == 12);
    assert(creative_guest_tick(guest, 12U) == CREATIVE_GUEST_OK);
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_ids(lane, lane_len, NULL, 0U) == 21U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_POS_MS, &field_value) &&
           field_value == 0U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_DUR_MS, &field_value) &&
           field_value == (uint32_t)-1);

    /* ---- 5. worldAuthored refusals leave the last record alone ----------- */
    /* Re-publish the staged record B (the guest's own publish at the end of
     * tick 12 replaced it); a refused call must leave THIS record alone. */
    publish_authored(guest, authored, authored_len, 1);
    {
        int32_t ptr = guest_export0(guest, "input_ptr");

        assert(ptr > 0);
        assert(lk_wasm_world_authored(ptr, (int32_t)authored_len, 2) ==
               CREATIVE_GUEST_AUTHORED_REFUSED_PRESENT);
        assert(lk_wasm_world_authored(ptr, 129, 1) == CREATIVE_GUEST_AUTHORED_REFUSED_LEN);
        assert(lk_wasm_world_authored(ptr, -1, 1) == CREATIVE_GUEST_AUTHORED_REFUSED_LEN);
        assert(lk_wasm_world_authored(-1, 8, 1) == CREATIVE_GUEST_AUTHORED_REFUSED_PTR);
        assert(lk_wasm_world_authored(0x7FFFFFF0, 8, 1) == CREATIVE_GUEST_AUTHORED_REFUSED_PTR);
    }
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_tick_index(guest) == 14);
    assert(creative_guest_tick(guest, 14U) == CREATIVE_GUEST_OK);
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS, &field_value) &&
           field_value == 3U);
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_REFUSAL, &field_value) &&
           field_value == 5U);

    /* A corrupt CRC is refused whole: the leafOS-authored ids are omitted, the
     * shell's own fields and host facts still land. */
    authored[authored_len - 1U] ^= 0xFFU;
    publish_authored(guest, authored, authored_len, 1);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_tick_index(guest) == 16);
    assert(creative_guest_tick(guest, 16U) == CREATIVE_GUEST_OK);
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_ids(lane, lane_len, NULL, 0U) == 13U);
    assert(!state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS, &field_value));
    assert(state_host_value(lane, lane_len, KDP_RECORD_STATE_HOST_ID_MEDIA_DUR_MS, &field_value) &&
           field_value == (uint32_t)-1);

    /* present = 0 names an ABSENT authored world, so the mirror omits again. */
    publish_authored(guest, authored, authored_len, 0);
    assert(lk_wasm_world_authored_present() == 0);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
    assert(creative_guest_tick_index(guest) == 18);
    assert(creative_guest_tick(guest, 18U) == CREATIVE_GUEST_OK);
    lane_len = state_host_record(guest, lane, sizeof(lane));
    assert(state_host_ids(lane, lane_len, NULL, 0U) == 13U);

    /* A repeated (or older) tick is refused before any WASM call. */
    assert(creative_guest_tick(guest, 18U) == CREATIVE_GUEST_REFUSED_REPEAT);
    assert(creative_guest_tick(guest, 16U) == CREATIVE_GUEST_REFUSED_REPEAT);

    creative_guest_shutdown(guest);
    assert(!guest->ready);
    assert(guest->core_instance == NULL && guest->instance == NULL);

    /* ---- 6. a refused door is refused BY NAME, before instantiate ------- */
    assert(!creative_guest_init_bytes(guest, k_imports_refused_door,
                                      (uint32_t)sizeof(k_imports_refused_door)));
    assert(creative_guest_status(guest) == CREATIVE_GUEST_REFUSED_DOOR);
    assert(strcmp(creative_guest_refusal(guest), "lk_wasm_cover_bind") == 0);
    assert(!guest->ready && guest->instance == NULL && guest->core_instance == NULL);

    /* ---- 7. an abi mismatch is refused BY NAME, and nothing stays live -- */
    assert(!creative_guest_init_bytes(guest, k_abi_mismatch, (uint32_t)sizeof(k_abi_mismatch)));
    assert(creative_guest_status(guest) == CREATIVE_GUEST_REFUSED_ABI);
    {
        char abi_mismatch[CREATIVE_GUEST_REFUSAL_BYTES];

        (void)snprintf(abi_mismatch, sizeof abi_mismatch, "ABI 1 != %u",
                       (unsigned)LEAFOS_ADOPT_ABI);
        assert(strcmp(creative_guest_refusal(guest), abi_mismatch) == 0);
    }
    assert(!guest->ready && guest->instance == NULL && guest->core_instance == NULL);

    /* ---- 8. the shipped guest still loads after those refusals ---------- */
    assert(creative_guest_init(guest));
    assert(guest->ready);
    assert(creative_guest_abi(guest) == LEAFOS_ADOPT_ABI);
    creative_guest_shutdown(guest);
    assert(!guest->ready);

    /* ---- 9. end-to-end device seek from the pinned core's motion lane ---
     * The core publishes generation/target together at ids 48/49 on an
     * accepted FF jump; creative_guest_motion_record() reads that lane from
     * core memory and device_seek_sink_observe()/dispatch() turns ONE
     * generation into ONE audio_player_seek() without touching transport
     * state. Hidden/crossfade/pause pages are not modelled here: the sink
     * observes every presentation regardless of what the guest painted. */
    {
        device_seek_sink_t sink;
        uint8_t motion[256];
        uint8_t lane[1024];
        size_t lane_len;
        int32_t len;
        int32_t seek_before;
        uint32_t degrees;
        uint32_t expected_ms;

        s_device_seeks = 0U;
        s_device_last_seek_ms = 0U;
        s_device_duration_ms = 65000U;
        s_device_state = AUDIO_PLAYER_PAUSED;
        device_seek_sink_reset(&sink);
        assert(creative_guest_init(guest));
        assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
        assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
        assert(creative_guest_tick(guest, 0U) == CREATIVE_GUEST_OK);
        assert(core_call1(guest, "lk_wasm_screen_req", (int32_t)LK_SCREEN_PLAYING) == 0);
        core_call2(guest, "lk_wasm_media_set", 65, 26);
        for (int i = 0; i < 31; ++i) {
            core_call0(guest, "lk_wasm_tick");
        }
        assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
        assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
        assert(creative_guest_tick(guest, 2U) == CREATIVE_GUEST_OK);

        /* The host lane must be read once to publish state_ptr/state_len
         * before creative_guest_motion_record() can walk MOTION_STATE. */
        lane_len = state_host_record(guest, lane, sizeof(lane));
        assert(lane_len > 0U);
        len = creative_guest_motion_record(guest, motion, sizeof(motion));
        assert(len > 0);
        assert(device_seek_sink_observe(&sink, motion, (size_t)len));
        assert(sink.observed && !sink.pending && s_device_seeks == 0U);

        /* The FF command moves the tab and bumps generation 1 on this frame. */
        seek_before = core_call0(guest, "lk_wasm_seek");
        core_call1(guest, "lk_wasm_seek_set", seek_before + 32);
        core_call0(guest, "lk_wasm_tick");
        /* A presentation tick publishes the new CORE|HOST|MOTION lanes. */
        assert(creative_guest_core_tick(guest) == CREATIVE_GUEST_OK);
        assert(creative_guest_tick(guest, 4U) == CREATIVE_GUEST_OK);
        lane_len = state_host_record(guest, lane, sizeof(lane));
        assert(lane_len > 0U);
        len = creative_guest_motion_record(guest, motion, sizeof(motion));
        assert(len > 0);
        assert(device_seek_sink_observe(&sink, motion, (size_t)len));
        assert(sink.pending && sink.generation == 1U);
        degrees = (uint32_t)(sink.target_q16 >> 16);
        assert(degrees > 0U && degrees <= (uint32_t)DEVICE_SEEK_MAX_DEGREES);
        expected_ms = (degrees * s_device_duration_ms) / (uint32_t)DEVICE_SEEK_FULL_TURN_DEGREES;
        assert(device_seek_sink_dispatch(&sink, s_device_duration_ms));
        assert(s_device_seeks == 1U && s_device_last_seek_ms == expected_ms);
        assert(sink.seeks == 1U && !sink.pending);

        /* Re-observing the same generation on later ticks never seeks twice. */
        assert(device_seek_sink_observe(&sink, motion, (size_t)len));
        assert(!device_seek_sink_dispatch(&sink, s_device_duration_ms));
        assert(s_device_seeks == 1U);
        assert(audio_player_state() == AUDIO_PLAYER_PAUSED);
        creative_guest_shutdown(guest);
        assert(!guest->ready);
    }

    printf("creative_guest: %u leafos doors + %u albatross doors, abi %u, "
           "guest %u B, core %u B (0 imports, %u pages), guest %u/%u pages fixed\n",
           (unsigned)door_count, (unsigned)albatross_count, (unsigned)LEAFOS_ADOPT_ABI,
           (unsigned)LEAFOS_ADOPT_WASM_BYTES, (unsigned)LEAFOS_CORE_WASM_BYTES,
           (unsigned)LEAFOS_CORE_WASM_MEMORY_PAGES, (unsigned)LEAFOS_ADOPT_MEMORY_PAGES,
           (unsigned)LEAFOS_ADOPT_MEMORY_MAX_PAGES);
    return 0;
}
