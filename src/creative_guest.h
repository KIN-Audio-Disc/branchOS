/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_guest.h — the pure-WAMR host: the pinned leafOS CORE wasm and the
 * pinned creative GUEST wasm, both instantiated under WAMR, with no native C
 * leafOS translation unit in the image.
 *
 * WHAT THIS IS. Since the C-free leafOS cutover the vendored tree has no C
 * core to link: third_party/leafos/dist/leafos-core.wasm is the freestanding
 * state machine (zero imports, 57-page linear memory, the published export
 * surface), and third_party/leafos/dist/leafos-creative.wasm is the creative
 * guest (ABI 524374, 40 imports: 34 `leafos` doors + 6 `albatross` doors).
 * This file owns BOTH instances in one WAMR runtime:
 *
 *   - the guest's `leafos` CORE doors are bridged to the core wasm exports
 *     through creative_guest_core_door(); a door whose signature leads with
 *     (ptr, len) has its guest bytes staged into the core's own scratch first,
 *     so the core only ever sees offsets in its own linear memory;
 *   - the seven HOST HELPERS (the guest cannot read another module's memory)
 *     are implemented in src/creative_guest.c against the core's exports:
 *     lk_wasm_sketch_begin / _capture_open / _sketch_frame / _sketch_stream,
 *     lk_wasm_state_read / _state_read_lane and lk_wasm_world_authored;
 *   - the six `albatross` doors answer from ONE bound host snapshot and project
 *     through the core's own media/toggle doors; with no snapshot they answer
 *     UNKNOWN / NO_AUTHORITY by name.
 *
 * THE HANDSHAKE. The core wasm carries no lk_wasm_abi() export (the pin's
 * export list has none). The handshake number is the generated door table's
 * ABI (tools/sketch-api.json, 524374 = version 8 in the high half, 86 doors in
 * the low half), and the guest's abi() must equal it. A mismatch is refused by
 * name before one door is called.
 *
 * THE ORDER IS THE CONTRACT (src/ui_source_as.c drives it):
 *
 *     collect events -> creative_guest_event() per event
 *     creative_guest_core_tick() x2        the core's 60 Hz ticks: state lane,
 *                                          state_host lane, frame
 *     creative_guest_tick(guest, tick)     append state_host, call the guest's
 *                                          present(tick), close the frame
 *                                          bracket (native gyrfalcon quantise
 *                                          of the core's work plane into the
 *                                          core's fb + cost readbacks)
 *     display_service_present()
 *
 * The guest draws AFTER the core tick, and the shell's state_host lane is
 * appended BEFORE the guest's present() so the guest reads the same tick's
 * facts. The panel is packed natively from the core's RGB888 work plane with
 * gyrfalcon's own c_quantize_to(LK_PACK_RGB565) (creative_guest_panel_rgb565).
 *
 * ONE CORE, ONE GUEST, ONE BINDING. WAMR's runtime is refcounted (a second
 * wasm_runtime_full_init ignores its arguments), and the door tables are
 * statics registered once; this file refuses a second live guest for the same
 * reason the old one-slot core binder did.
 */
#ifndef AP510_CREATIVE_GUEST_H
#define AP510_CREATIVE_GUEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <wasm_export.h>

#include "generated/guest_wasm.inc"
#include "generated/leafos_core_wasm.inc"

/* WAMR's per-instance stacks. A host-managed heap of ZERO: wasm_runtime_
 * instantiate ADDS the requested heap to the module's linear memory, so a
 * non-zero heap turns the guest's pinned 2/2 FIXED memory into 3/3 — it breaks
 * the very property the refused doors rest on. Neither module allocates. */
#define CREATIVE_GUEST_WAMR_STACK_BYTES (12U * 1024U)
#define CREATIVE_GUEST_CORE_WAMR_STACK_BYTES (32U * 1024U)
#define CREATIVE_GUEST_WAMR_HEAP_BYTES 0U
/* A refusal is a NAME, never a sentence: a door name (27 B at most) or a short
 * composed phrase, so the same bytes can be printed and compared in a test. */
#define CREATIVE_GUEST_REFUSAL_BYTES 64U
#define CREATIVE_GUEST_ERROR_BYTES 160U
/* The bridged core doors are cached by slot index in the generated table
 * (src/generated/leafos_symbols.c); tools/check_generated.py refuses a table
 * with more core doors than this cache holds. */
#define CREATIVE_GUEST_CORE_DOOR_SLOTS 128U

/* The one published authored-world record (leafOS ABI 524374 contract):
 * LK_WASM_AUTHORED_BYTES and its named refusals (leafos_wasm.h). */
#define CREATIVE_GUEST_AUTHORED_BYTES 128U
#define CREATIVE_GUEST_AUTHORED_REFUSED_PRESENT (-1)
#define CREATIVE_GUEST_AUTHORED_REFUSED_LEN (-2)
#define CREATIVE_GUEST_AUTHORED_REFUSED_PTR (-3)
#define CREATIVE_GUEST_AUTHORED_ABSENT (-4)

/* The state lane arena size (leafos_core.h LK_STATE_ARENA_BYTES) the shell's
 * record is built in; the state lane mask bits live in
 * leafos_abi.generated.h (state_core=1, state_host=2, motion_state=4). */
#define CREATIVE_STATE_ARENA_BYTES 384U

typedef enum {
    CREATIVE_GUEST_OK = 0,
    CREATIVE_GUEST_NOT_PRESENT,    /* odd logical tick: the guest's 30 Hz gate */
    CREATIVE_GUEST_REFUSED_REPEAT, /* tick already presented (or older) */
    CREATIVE_GUEST_ERR_ARG,
    CREATIVE_GUEST_ERR_MODULE,     /* WAMR refused to load the guest bytes */
    CREATIVE_GUEST_REFUSED_DOOR,   /* imports a refused door: named */
    CREATIVE_GUEST_REFUSED_IMPORT, /* imports from another module: named */
    CREATIVE_GUEST_REFUSED_ABI,    /* abi() disagrees with the pin's ABI */
    CREATIVE_GUEST_REFUSED_CORE,   /* the core wasm refused to load/init: named */
    CREATIVE_GUEST_ERR_INSTANTIATE,
    CREATIVE_GUEST_ERR_EXPORT,
    CREATIVE_GUEST_ERR_WASM,
} creative_guest_status_t;

/* The host-called core exports, looked up once at init. */
typedef enum {
    CREATIVE_CORE_INIT = 0,
    CREATIVE_CORE_EVENT,
    CREATIVE_CORE_TICK,
    CREATIVE_CORE_TICK_INDEX,
    CREATIVE_CORE_FRAME,
    CREATIVE_CORE_FRAME_LEN,
    CREATIVE_CORE_WORK,
    CREATIVE_CORE_WORK_LEN,
    CREATIVE_CORE_HASH_LO,
    CREATIVE_CORE_HASH_HI,
    CREATIVE_CORE_STATE_PTR,
    CREATIVE_CORE_STATE_LEN,
    CREATIVE_CORE_STATE_CORE_LEN,
    CREATIVE_CORE_STATE_HOST,
    CREATIVE_CORE_TOKEN_GET,
    CREATIVE_CORE_LAYER_VISIBLE_GET,
    CREATIVE_CORE_HEAP_BASE,
    CREATIVE_CORE_SKETCH_SCRATCH_PTR,
    CREATIVE_CORE_SKETCH_SCRATCH_CAP,
    CREATIVE_CORE_SKETCH_FLUSH,
    CREATIVE_CORE_CAPTURE_PTR,
    CREATIVE_CORE_CAPTURE_CAP,
    CREATIVE_CORE_CAPTURE_LEN,
    CREATIVE_CORE_CAPTURE_OVERFLOW,
    CREATIVE_CORE_CAPTURE_SET,
    CREATIVE_CORE_SKETCH,
    CREATIVE_CORE_SKETCH_LEN,
    CREATIVE_CORE_SKETCH_SEQ,
    CREATIVE_CORE_GFX_OPS,
    CREATIVE_CORE_TOUCHED_PIXELS,
    CREATIVE_CORE_DIRTY_LINES,
    CREATIVE_CORE_PANEL_BYTES,
    CREATIVE_CORE_CYCLES,
    CREATIVE_CORE_AUDIO_MARGIN,
    CREATIVE_CORE_POWER,
    CREATIVE_CORE_REPLAY_OPS,
    CREATIVE_CORE_PLAYING,
    CREATIVE_CORE_ALB_MS_TO_S,
    CREATIVE_CORE_MEDIA_SET,
    CREATIVE_CORE_MEDIA_DURATION,
    CREATIVE_CORE_MEDIA_POSITION,
    CREATIVE_CORE_TOGGLE_PLAY,
    CREATIVE_CORE_FN_COUNT
} creative_core_fn_t;

typedef struct {
    bool ready;
    /* The pinned core wasm instance (zero imports), its env and its exports. */
    wasm_module_t core_module;
    wasm_module_inst_t core_instance;
    wasm_exec_env_t core_env;
    wasm_function_inst_t core_fns[CREATIVE_CORE_FN_COUNT];
    /* Slots of the bridged core doors, looked up on first call. */
    wasm_function_inst_t core_door_fns[CREATIVE_GUEST_CORE_DOOR_SLOTS];
    uint32_t core_scratch_ptr;
    int32_t core_scratch_cap;
    /* The creative guest instance. */
    wasm_module_t module;
    wasm_module_inst_t instance;
    wasm_exec_env_t env;
    wasm_function_inst_t present;
    wasm_function_inst_t abi;
    creative_guest_status_t status; /* OK, or the refusal init ended with */
    bool has_ticked;                /* one tick has been accepted, presented or not */
    uint32_t last_presented;
    uint32_t presented;
    uint32_t guest_abi;
    /* The last refusal, by name. Empty after a successful init. */
    char refusal[CREATIVE_GUEST_REFUSAL_BYTES];
    /* WAMR's loader writes into the load buffers, so the generated const
     * arrays are copied here and these copies live as long as the modules. */
    uint8_t core_module_bytes[LEAFOS_CORE_WASM_BYTES];
    uint8_t module_bytes[LEAFOS_ADOPT_WASM_BYTES];
} creative_guest_t;

/* The words for a status, so a log and a test name the same outcome. */
const char *creative_guest_status_name(creative_guest_status_t status);

/*
 * Load, check, instantiate and handshake — the pinned core wasm and the pinned
 * guest wasm. No caller-owned core exists to hand in any more: the core is
 * itself the pinned module. Every failure returns false and leaves its reason
 * in guest->refusal (and guest->status).
 */
bool creative_guest_init(creative_guest_t *guest);

/*
 * The same load and the same refusals, over CALLER-SUPPLIED guest bytes (the
 * core stays the pinned module). The device always passes the pinned array
 * (creative_guest_init above); this exists so a test can drive the refusals —
 * a refused door, an abi mismatch — with a hand-built module instead of a
 * second compiled fixture, and so a probe build can measure a candidate guest
 * before it is pinned. A guest larger than the pinned one is refused.
 */
bool creative_guest_init_bytes(creative_guest_t *guest, const uint8_t *bytes, uint32_t size);

/* Queue ONE input event on the core (lk_wasm_event semantics: type/a/b/c are
 * the leafOS event vocabulary and are saturated by the core at its drain).
 * Call before creative_guest_core_tick(). */
creative_guest_status_t creative_guest_event(creative_guest_t *guest, int32_t type, int32_t a,
                                             int32_t b, int32_t c);

/* One logical 60 Hz core tick: drains the queued events into lk_tick, rebuilds
 * the state lane this tick and draws the core's own (empty) frame. The caller
 * runs this TWICE per 30 Hz panel frame, as the native source did. */
creative_guest_status_t creative_guest_core_tick(creative_guest_t *guest);

/* The core's tick index (`lk_wasm_tick_index`). */
int32_t creative_guest_tick_index(const creative_guest_t *guest);

/*
 * One logical guest tick, AFTER the core tick(s). Appends the shell's
 * state_host lane (21 fields: shell facts from the core's own tokens/layer
 * gates, leafOS-authored ids mirrored verbatim from the guest's latest
 * worldAuthored publish, host facts from the bound Albatross snapshot or the
 * documented defaults), calls the guest's present(tick), then closes the frame
 * bracket: the core's RGB888 work plane is quantised into the core's own
 * RGB222 fb by the native gyrfalcon writer, so creative_guest_frame_hash /
 * _cost describe the frame the guest just drew.
 *
 * Draws on even ticks (CREATIVE_GUEST_OK) and answers CREATIVE_GUEST_NOT_PRESENT
 * on odd ones — the guest's own 30 Hz presentation gate, not a failure.
 */
creative_guest_status_t creative_guest_tick(creative_guest_t *guest, uint32_t tick);

/* Destroy both instances and unload. Safe on a half-initialised guest, twice. */
void creative_guest_shutdown(creative_guest_t *guest);

const char *creative_guest_refusal(const creative_guest_t *guest);
creative_guest_status_t creative_guest_status(const creative_guest_t *guest);
uint32_t creative_guest_presented(const creative_guest_t *guest);
uint32_t creative_guest_abi(const creative_guest_t *guest);

/* ---- frame / cost readbacks ---------------------------------------------
 *
 * creative_guest_frame: the core's RGB222 framebuffer (lk_wasm_frame /
 * lk_wasm_frame_len, 57,600 B at 240x240), a host pointer into the core's
 * linear memory; NULL before init.
 * creative_guest_frame_hash: the native gyrfalcon FNV-1a of that framebuffer
 * (the same gfx_hash_frame the core exposes as lk_wasm_hash_lo/_hi), valid
 * after creative_guest_tick closed the bracket.
 * creative_guest_cost: the guest frame's cost readbacks, read from the core's
 * own cost record (lk_wasm_dirty_lines, _panel_bytes, _gfx_ops,
 * _touched_pixels, _cycles, _audio_margin, _power), refreshed when the host
 * closes the bracket by replaying the captured frame through the core's
 * lk_wasm_replay_ops (whose own lk_cost_fill publishes those numbers).
 * creative_guest_panel_rgb565: gyrfalcon's own c_quantize_to(LK_PACK_RGB565)
 * over the core's work plane into the caller's panel buffer (row stride in
 * bytes); returns false when the core is not usable.
 */
const uint8_t *creative_guest_frame(const creative_guest_t *guest, uint32_t *len);
uint64_t creative_guest_frame_hash(const creative_guest_t *guest);

typedef struct {
    int32_t dirty_lines;
    int32_t panel_bytes;
    int32_t gfx_ops;
    int32_t touched_pixels;
    int32_t cycles_est;
    int32_t audio_margin;
    int32_t power_est;
} creative_guest_cost_t;

bool creative_guest_cost(const creative_guest_t *guest, creative_guest_cost_t *out);
bool creative_guest_panel_rgb565(creative_guest_t *guest, uint8_t *dst, size_t dst_stride);

/* ---- the generated door tables and the core-door bridge ------------------
 *
 * src/generated/leafos_symbols.c: 86 doors — the 79 core doors the pin
 * publishes (each a thin wrapper forwarding to the core wasm export through
 * creative_guest_core_door) and the 7 host helpers below. The table is the
 * FULL surface; the pinned guest imports 34 of them.
 *
 * src/generated/albatross_symbols.c: exactly the six doors the shipped guest
 * imports from module "albatross". They stay out of the 86-door handshake so
 * a guest that does not use them keeps the same ABI.
 */
NativeSymbol *leafos_door_table(size_t *count);
const char *leafos_door_module(void);
int32_t leafos_door_abi(void);
size_t leafos_refused_count(void);
const char *leafos_refused_name(size_t index);
bool leafos_door_refused(const char *name);

NativeSymbol *albatross_door_table(size_t *count);
const char *albatross_door_module(void);
bool albatross_door_named(const char *name);

/*
 * THE ONE CORE-DOOR BRIDGE (called by every generated core-door wrapper).
 * `slot` is the door's row among the core doors, `name` its wasm field name,
 * `argc`/`argv` the i32 arguments the guest passed and `blob` nonzero when
 * argv[0]/argv[1] are a (ptr, len) pair naming guest bytes that must be
 * staged into the core's own scratch before the core export is called.
 * Returns the core export's i32 result, or GFX_OP_BAD_ARG-backed refusal on a
 * bad guest pointer/length or an unavailable core.
 */
int32_t creative_guest_core_door(uint32_t slot, const char *name, uint32_t argc, uint32_t *argv,
                                 int blob);

/* ---- the seven HOST HELPERS (src/generated/leafos_symbols.c rows) --------
 *
 * A guest has its own linear memory and cannot read the core's, so these
 * doors exist on the HOST side. Their C names ARE the wasm import field names,
 * because that is what the NativeSymbol table has to resolve: `ptr` is an
 * offset into the GUEST's memory, `cap` its size, and a refusal is a negative
 * length (-(needed + 1)), never a truncated copy.
 *
 * The bytes they copy belong to the core: the sketch recorder (what the guest
 * just drew), the state lane (what the tick built) and the last closed
 * segment.
 */
int32_t lk_wasm_sketch_begin(void);                      /* install the whole-frame recorder */
int32_t lk_wasm_sketch_capture_open(void);               /* the same install, named apart */
int32_t lk_wasm_sketch_stream(int32_t ptr, int32_t cap); /* the recorded frame */
int32_t lk_wasm_sketch_frame(int32_t ptr, int32_t cap);  /* the last segment */
int32_t lk_wasm_state_read(int32_t ptr, int32_t cap);    /* the whole channel */
int32_t lk_wasm_state_read_lane(int32_t ptr, int32_t cap, int32_t lane_mask);
/* CORE|HOST or MOTION alone, in the pin's lane order */

/* The host-side read of the core's MOTION record (opcode + u8 length
 * stripped) into caller memory, returning its byte count or 0 when absent or
 * malformed. The same lane lk_wasm_state_read_lane(STATE_LANE_MOTION) hands to
 * the guest, read directly from the core's state channel on every host
 * presentation so a device seek sink can observe generation changes without
 * touching the guest's linear memory. */
int32_t creative_guest_motion_record(creative_guest_t *guest, uint8_t *out, size_t cap);

/* ---- the worldAuthored guest->host door (leafOS ABI 524374) -------------
 *
 * The leafOS Shape A guest publishes its ONE authored-world TLV+CRC record
 * through `lk_wasm_world_authored(ptr, len, present)`; the host copies those
 * bytes VERBATIM into the one bounded published record (never re-encoded,
 * never a second store), and the two views read that record back for the
 * state_host mirror. The contract and the refusal numbers are leafOS's
 * (include/leafos/leafos_wasm.h at 8f2e4fd: LK_WASM_AUTHORED_BYTES = 128,
 * -1 present, -2 len, -3 ptr; a refusal leaves the last published bytes
 * alone; the views answer ABSENT before the first publish).
 */
int32_t lk_wasm_world_authored(int32_t ptr, int32_t len, int32_t present);
const uint8_t *lk_wasm_world_authored_bytes(int32_t *len);
int32_t lk_wasm_world_authored_present(void);

/* ---- the six Albatross doors (src/generated/albatross_symbols.c) -------
 *
 * The shape below is the leafOS seam's lk_alb_facts_t and its stable status /
 * refusal names. This image does NOT compile noctilio: a host binds one
 * snapshot and the authority's own toggle verb; the doors project the answer
 * through the core's own media/toggle doors (LK_WASM core doors
 * lk_wasm_alb_ms_to_s, lk_wasm_media_set, lk_wasm_media_duration,
 * lk_wasm_media_position, lk_wasm_playing, lk_wasm_toggle_play). The three
 * ping-pong doors are HOST DOORS with the same contract: this image compiles
 * no noctilio transport, so they answer NO_AUTHORITY (-1) by name. With no
 * binding, and ONLY then, the time doors answer UNKNOWN (-1).
 *
 * Identity is the canonical (release_id, track_no) pair inside ONE pinned
 * catalog/bundle. No UUID is minted here. Conversion stays in the core's own
 * lk_wasm_alb_ms_to_s door.
 */
#define LK_ALB_IDLE 0
#define LK_ALB_LOADING 1
#define LK_ALB_PLAYING 2
#define LK_ALB_PAUSED 3
#define LK_ALB_ENDED 4
#define LK_ALB_UNAVAILABLE 5

#define LK_ALB_OK 0
#define LK_ALB_UNRESOLVED_PAIR (-1)
#define LK_ALB_NO_AUTHORITY (-2)
#define LK_ALB_UNKNOWN_TIME (-3)
#define LK_ALB_ARG_REFUSED (-4)

typedef struct {
    uint8_t status;
    uint8_t has_track;
    uint32_t release_id;
    uint16_t track_no;
    int64_t position_ms;
    int64_t duration_ms;
} lk_alb_facts_t;

typedef const char *(*creative_alb_name_fn)(int);
typedef int32_t (*creative_alb_toggle_fn)(void);

/* Bind one authority snapshot and the authority's toggle verb. Passing NULL
 * unbinds; a refusal is named by creative_guest_albatross_refusal(). The
 * projection into the core is the host's own call to the core's media doors,
 * so no second conversion lives in a caller. */
bool creative_guest_bind_albatross(const lk_alb_facts_t *facts, creative_alb_name_fn refusal_name,
                                   creative_alb_toggle_fn toggle);
void creative_guest_unbind_albatross(void);
const char *creative_guest_albatross_refusal(void);

#define ALB_UNKNOWN_MS (-1)
#define ALB_UNKNOWN_POSITION (-1)
#define ALB_NO_AUTHORITY (-1)

int32_t alb_as_media_duration(void); /* one projected pair, or UNKNOWN */
int32_t alb_as_media_position(void); /* one projected pair, or UNKNOWN */
int32_t alb_as_toggle(void);         /* the authority's bit, or NO_AUTHORITY */

/* The guest's ping-pong doors. No transport authority in this image: each
 * answers NO_AUTHORITY (-1) by name, never a fake zero or a silent success. */
int32_t alb_as_pingpong_start(int32_t start_track, int32_t fade_ms);
int32_t alb_as_pingpong_stop(void);
int32_t alb_as_pingpong_status(void);

#endif /* AP510_CREATIVE_GUEST_H */
