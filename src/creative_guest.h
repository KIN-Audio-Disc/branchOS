/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_guest.h — the v4 creative GUEST (leafos 2b46d7d) instantiated under
 * WAMR, drawing through DOORS into the CALLER's core.
 *
 * This guest does not EMIT a byte stream for the host to replay: it imports
 * twenty-four doors from wasm module "leafos" and draws by CALLING them, so
 * the committed leafOS tree's lk_wasm_attach(core) binds those doors to a core
 * this file does not own and lk_wasm_abi() is the handshake the guest's abi()
 * must answer. The same module imports three more doors from module
 * "albatross" for the PLAYING page's time reads and one play/pause flip.
 * Those doors are a PRODUCT BINDING: a host supplies one Albatross snapshot
 * and this file projects it through lk_wasm_media_set and one
 * lk_wasm_toggle_play. With no bound authority they answer NO_AUTHORITY /
 * UNKNOWN by name; they never invent device playback. The 26-import guest was
 * built at leafos 2b46d7d; this pin is the 27-import guest from leafos 7bbefc5.
 * Since E6 this is the default UI's renderer (src/ui_source_as.c): the v2 module
 * and its replay bridge are deleted.
 *
 * TWO OBLIGATIONS OF THE CALLER, both named here because neither can fail
 * loudly (see src/creative_guest.c):
 *
 *   1. run lk_tick(core, events, n) BEFORE creative_guest_tick(). The guest
 *      reads the core's own state lane, which the tick builds.
 *   2. read the frame through the CORE (lk_frame_hash / lk_cost /
 *      lk_frame_stats) only AFTER creative_guest_tick() returned, because that
 *      call is what closes the frame bracket.
 */
#ifndef AP510_CREATIVE_GUEST_H
#define AP510_CREATIVE_GUEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <wasm_export.h>

#include "generated/guest_wasm.inc"

struct lk_core;

/* WAMR's per-instance stack, and a host-managed heap of ZERO.
 *
 * The heap is not a tuning knob here: wasm_runtime_instantiate ADDS the
 * requested heap to the module's linear memory (interpreter/wasm_runtime.c,
 * "num_bytes_per_page += heap_size"), so a 32 KiB heap turns this guest's
 * pinned 2/2 FIXED memory into 3/3 — it breaks the very property the refused
 * doors rest on and moves every offset in the module. The guest is built with
 * `--runtime stub` and never allocates, so it needs no app heap at all. */
#define CREATIVE_GUEST_WAMR_STACK_BYTES (12U * 1024U)
#define CREATIVE_GUEST_WAMR_HEAP_BYTES 0U
/* A refusal is a NAME, never a sentence: a door name (27 B at most) or a short
 * composed phrase, so the same bytes can be printed and compared in a test. */
#define CREATIVE_GUEST_REFUSAL_BYTES 64U
#define CREATIVE_GUEST_ERROR_BYTES 160U

typedef enum {
    CREATIVE_GUEST_OK = 0,
    CREATIVE_GUEST_NOT_PRESENT,    /* odd logical tick: the guest's 30 Hz gate */
    CREATIVE_GUEST_REFUSED_REPEAT, /* tick already presented (or older) */
    CREATIVE_GUEST_ERR_ARG,
    CREATIVE_GUEST_ERR_MODULE,     /* WAMR refused to load the bytes */
    CREATIVE_GUEST_REFUSED_DOOR,   /* imports a refused door: named */
    CREATIVE_GUEST_REFUSED_IMPORT, /* imports from another module: named */
    CREATIVE_GUEST_REFUSED_ABI,    /* abi() disagrees with lk_wasm_abi() */
    CREATIVE_GUEST_REFUSED_BIND,   /* lk_wasm_attach refused: named */
    CREATIVE_GUEST_ERR_INSTANTIATE,
    CREATIVE_GUEST_ERR_EXPORT,
    CREATIVE_GUEST_ERR_WASM,
} creative_guest_status_t;

typedef struct {
    bool ready;
    bool attached; /* this instance holds the one-slot binder */
    wasm_module_t module;
    wasm_module_inst_t instance;
    wasm_exec_env_t env;
    wasm_function_inst_t present;
    wasm_function_inst_t abi;
    struct lk_core *core;
    creative_guest_status_t status; /* OK, or the refusal init ended with */
    bool has_ticked;                /* one tick has been accepted, presented or not */
    uint32_t last_presented;
    uint32_t presented;
    uint32_t guest_abi;
    /* The last refusal, by name. Empty after a successful init. */
    char refusal[CREATIVE_GUEST_REFUSAL_BYTES];
    /* WAMR's loader writes into the load buffer, so the generated const array
     * is copied here and this copy lives as long as the module. */
    uint8_t module_bytes[LEAFOS_ADOPT_WASM_BYTES];
} creative_guest_t;

/* The words for a status, so a log and a test name the same outcome. */
const char *creative_guest_status_name(creative_guest_status_t status);

/*
 * Load, check, instantiate, attach and handshake. `core` is the caller's and
 * is NOT modified until the first tick.
 *
 * The order is the contract: the module's import list is checked for a refused
 * door BEFORE instantiate (a guest that binds by pointer is
 * device-incompatible), then the instance is created, then lk_wasm_attach()
 * binds the doors to `core`, then the guest's abi() is compared with
 * lk_wasm_abi() and a mismatch DETACHES again. Every failure returns false and
 * leaves its reason in guest->refusal.
 */
bool creative_guest_init(creative_guest_t *guest, struct lk_core *core);

/*
 * The same load and the same refusals, over CALLER-SUPPLIED module bytes.
 *
 * The device always passes the pinned array (creative_guest_init above); this
 * exists so a test can drive the two refusals — a refused door and an abi
 * mismatch — with a hand-built module instead of a second compiled fixture,
 * and so a probe build can measure a candidate guest before it is pinned. A
 * module larger than the pinned one is refused: the load buffer is the pin's
 * size.
 */
bool creative_guest_init_bytes(creative_guest_t *guest, struct lk_core *core, const uint8_t *bytes,
                               uint32_t size);

/*
 * One logical tick. The caller has already run lk_tick(). Draws on even ticks
 * (CREATIVE_GUEST_OK) and answers CREATIVE_GUEST_NOT_PRESENT on odd ones —
 * that is the guest's own 30 Hz presentation gate, not a failure.
 *
 * The frame bracket is closed here on every tick, refused or not: c_dirty_reset
 * before the guest, c_quantize_frame + lk_cost_fill after it.
 */
creative_guest_status_t creative_guest_tick(creative_guest_t *guest, uint32_t tick);

/* Detach, destroy and unload. Safe on a half-initialised guest, and safe twice. */
void creative_guest_shutdown(creative_guest_t *guest);

const char *creative_guest_refusal(const creative_guest_t *guest);
creative_guest_status_t creative_guest_status(const creative_guest_t *guest);
uint32_t creative_guest_presented(const creative_guest_t *guest);
uint32_t creative_guest_abi(const creative_guest_t *guest);

/* ---- the generated door tables ------------------------------------------
 *
 * src/generated/leafos_symbols.c: 79 doors — the 74 core imports leafos
 * publishes (defined in its own wasm_bridge.c, compiled into leafos_core) and
 * the 5 host helpers below. The table is the FULL surface; the pinned v0.37.1
 * guest imports 27 of them. It is writable static storage because WAMR sorts
 * it in place.
 *
 * src/generated/albatross_symbols.c: exactly the three doors the shipped guest
 * imports from module "albatross". They stay out of the 79-door handshake so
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

/* ---- the six HOST HELPERS ----------------------------------------------
 *
 * A guest has its own linear memory and cannot read the core's, so these five
 * doors exist on the HOST side and leafos does not define them. Their C names
 * ARE the wasm import field names, because that is what the NativeSymbol table
 * has to resolve: `ptr` is an offset into the GUEST's memory, `cap` its size,
 * and a refusal is a negative length (-(needed + 1)), never a truncated copy.
 *
 * The bytes they copy belong to the core: the sketch recorder (what the guest
 * just drew), the state lane (what the tick built) and the last closed
 * segment.
 */
int32_t lk_wasm_sketch_begin(void);                      /* install the whole-frame recorder */
int32_t lk_wasm_sketch_capture_open(void);               /* the same install, named apart */
int32_t lk_wasm_sketch_stream(int32_t ptr, int32_t cap); /* the recorded frame */
int32_t lk_wasm_state_read(int32_t ptr, int32_t cap);    /* the whole channel */
int32_t lk_wasm_state_read_lane(uint32_t ptr, int32_t cap, int32_t lane_mask);
/* CORE|HOST or MOTION alone, in the pin's lane order */
int32_t lk_wasm_sketch_frame(int32_t ptr, int32_t cap); /* the last segment */

/* ---- the six Albatross doors (src/generated/albatross_symbols.c) -------
 *
 * The shape below is the leafOS seam's lk_alb_facts_t and its stable status /
 * refusal names (src/playback.h in the leafOS working tree). This image does
 * NOT compile noctilio: a host binds one snapshot and the three leafOS seam
 * callbacks, plus the authority's own toggle verb. The doors then project the
 * answer through lk_media_set and ONE lk_wasm_toggle_play. The three ping-pong
 * doors are HOST DOORS with the same contract: this image compiles no noctilio
 * transport, so they exist so the guest can bind and answer NO_AUTHORITY (-1)
 * by name. With no binding, and ONLY then, the time doors answer UNKNOWN (-1).
 *
 * Identity is the canonical (release_id, track_no) pair inside ONE pinned
 * catalog/bundle; across bundles it is (bundle pin, release_id, track_no).
 * No UUID is minted here. Conversion stays in the leafOS seam callback.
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

typedef int (*creative_alb_bind_fn)(struct lk_core *, const lk_alb_facts_t *);
typedef int (*creative_alb_playing_fn)(struct lk_core *, int);
typedef const char *(*creative_alb_name_fn)(int);
typedef int32_t (*creative_alb_toggle_fn)(void);

/* Bind one authority snapshot and its leafOS-seam projections. Passing NULL
 * unbinds; a refusal is named by creative_guest_albatross_refusal(). */
bool creative_guest_bind_albatross(const lk_alb_facts_t *facts, creative_alb_bind_fn bind,
                                   creative_alb_playing_fn project_playing,
                                   creative_alb_name_fn refusal_name,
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
