/* wasm_bridge.c — the freestanding S3 bridge over the FROZEN S2 core.
 *
 * Nothing here is behaviour: init carves the static arena via lk_init,
 * input queues lk_events (incl LK_EV_SWIPE_FLICK and LK_EV_WHEEL_POS
 * passthroughs) for the next exactly-one lk_tick, and the out getters read
 * lk_frame (57600 B RGB222), lk_frame_hash (FNV-1a), lk_cost /
 * lk_frame_stats, with c_quantize_frame running inside lk_draw /
 * scene_color_render. The S1b colour path and the S2 core are read-only
 * inputs (never edited for this slice). Integer-only with no heap use after
 * init and no RNG of its own — the hygiene grep in the parity gate stays
 * empty.
 *
 * The wheel entries at the bottom are the one place a SENSOR reading enters
 * the module without the event queue: an absolute Slider Position is state,
 * not a discrete event, and its int16 wire path (LK_EV_WHEEL_POS) is a
 * narrower type than the register. Everything they do lives in src/wheel.c.
 *
 * The text entries at the very bottom are the glyph-run wire (docs/GLYPH_RUN.md):
 * a metrics table in as two flat record arrays in linear memory, a string in,
 * positioned runs out by offset. The engine is src/text.c; nothing here
 * computes a position.
 *
 * Colour scenes compile from the same TU as the native golden runner
 * (../gyrfalcon/tests/scenes_color.c, read-only include — no S1 file is
 * modified), so native-vs-wasm parity is same-code-vs-same-code.
 */
#include "leafos_wasm.h"

#include "leafos_core.h"
#include "leafos_settings.h"
#include "leafos_sketch.h"
#include "leafos_user.h"
#include <nautilus/nt_motion.h>

#include "radial.h"
#include "cd.h"
/* lk_pb_toggle: the transport's ONE toggle. The pointer path reaches it
 * through a tap, and a sketch has no address to tap, so the door below calls
 * the same verb the gesture does rather than inventing a second flip. */
#include "playback.h"

/* Same-code colour scenes as the native S1b runner (read-only input). Only
 * the module has them: gyrfalcon's tests/scenes_color.c is a wasm-gate compile
 * input, so a native build has no such symbol to name. */
#if defined(__wasm__) || defined(__wasm32__)
void scene_color_render(int idx, uint8_t *work, uint8_t *fb,
                        gfx_stats *stats);
extern const int scene_color_total;
#endif

/* (Design-token setters are declared in leafos_core.h next to the other
 * host-facing setters — declared here rather than in a header was a
 * needless blind spot: the signatures could drift from registry.c with no
 * compile-time check.) */
/* The module's own arena: struct + work + fb + mono, carved once by lk_init.
 * MODULE ONLY — a native build is handed a core (lk_wasm_attach), and linking
 * 307,712 B of .bss into every caller would be the very slab this seam exists
 * to stop duplicating. */
#if defined(__wasm__) || defined(__wasm32__)
static uint8_t g_arena[LK_CORE_ARENA_BYTES];
#endif
/* The ONE core every door draws into, and WHICH path bound it. Both statics
 * are written only by lk_wasm_bind/lk_wasm_detach (the one-slot rule). */
static lk_core *g_core = 0;
static int32_t g_owner = LK_WASM_OWNER_NONE;
/* A guest router has announced itself: an attached caller core, or the one
 * shipped screenReq door used by the embedded AS guest. It is a session fact,
 * cleared with the other bridge session records. The input path asks this
 * before following a nav_hit so the guest's screenReq is the ONLY navigation. */
static int g_guest_routing = 0;

/* Pending input for the next tick (the core owns the 16-event drop). */
static lk_event g_pending[LK_WASM_PENDING_MAX];
static int32_t g_npending = 0;
/* The queue's own drop is only visible here: a 33rd event never reaches the
 * core's over-drain check, so it sets this sticky condition by name. */
static int g_event_overflow = 0;

/* Colour-scene stats when the last render was a scene, not a tick. */
static gfx_stats g_cstats;
static int32_t g_colour_mode = 0;

/* Save-blob scratch the host copies through. */
static uint8_t g_blob[LK_WASM_BLOB_BYTES];

/* THE USER IMAGE'S scratch (v0.15.0, leafos_user.h). Exactly one image — the
 * regions are fixed-capacity, so the size is a constant and a host can size its
 * flash slot once (lk_wasm_user_size reports the same number). This is a
 * TRANSPORT buffer, not state: the state lives in the core's arena tail, the
 * host copies [blob, +size) out after lk_wasm_user_save and writes an image
 * back in before lk_wasm_user_load. It is separate from g_blob on purpose — the
 * 46-byte LK01 settings blob and this image are two different things and
 * nothing in this bridge may conflate them. */
static uint8_t g_user[LK_USER_IMAGE_BYTES];

/* The list screens' label/stamp scratch (v0.16.0): one row's bytes, copied out
 * by the host from lk_wasm_list_text(). 24 bytes holds the longest stamp
 * ("YYYY-MM-DD HH:MM", 16) and an entry handle ("R4294967295T65535", 19) with
 * room to spare — and the model's verbs REFUSE a short buffer rather than
 * truncate, so this is a capacity, not a truncation point. */
static uint8_t g_list_text[24];

/* The mounted catalog's readback surfaces (leafos_pack.h): the last mount's
 * status code and the title scratch lk_wasm_pack_title fills. Both are
 * session facts owned by the bridge, re-zeroed by lk_wasm_init — the mount
 * itself lives in the core's arena. */
static int32_t g_pack_status = LK_PACK_OK;
static uint8_t g_pack_title[LK_PACK_TITLE_MAX];

/* The metrics record the host's two flat arrays are assembled into. Static
 * because a font binding is a session fact (same rule as the core's own
 * pointer: the ARRAYS stay in host memory, this is only the record that names
 * them). Contracts in leafos_wasm.h. */
static sepia_font_t g_text_font;

/* The text lab's drop-shadow record (v0.10.0). The shadow is a SCALAR set on
 * the bridge and consumed by the next draw, exactly as g_text_font is a record
 * assembled from scalars: a struct never crosses the ABI, and the page never
 * has to know this module's padding. Static for the same reason as the font —
 * it is a session fact, re-zeroed by lk_wasm_init (an all-zero record IS
 * "shadow off", leafos_core.h). */
static lk_text_shadow_t g_text_shadow = LK_TEXT_SHADOW_NONE;

/* The session records above name memory that belongs to the page of ONE
 * session: the font and shadow binding records point INTO it, and the blob,
 * user-image, title and label scratches are copies of its bytes. A bind (init
 * or attach) and a detach both start with no page, so this is the one reset —
 * written once instead of per path, so a host that re-binds without binding a
 * font cannot lay text out with a font from the session before it. */
static void session_reset(void) {
  int i;

  g_npending = 0;
  g_event_overflow = 0;
  g_guest_routing = 0;
  g_colour_mode = 0;
  g_text_font.glyphs = 0;
  g_text_font.kerns = 0;
  g_text_font.glyph_count = 0;
  g_text_font.kern_count = 0;
  g_text_font.upm = 0;
  g_text_font.ascender_fu = 0;
  g_text_font.descender_fu = 0;
  g_text_font.linegap_fu = 0;
  g_text_font.pxrange_q8 = 0;
  g_text_font.bake_px = 0;
  g_text_font.reserved[0] = 0;
  g_text_font.reserved[1] = 0;
  g_text_font.reserved[2] = 0;
  g_text_shadow.enable = 0u;
  g_text_shadow.colour = 0u;
  g_text_shadow.opacity = 0u;
  g_text_shadow.reserved = 0u;
  g_text_shadow.angle_bam16 = 0u;
  g_text_shadow.distance_q8 = 0;
  g_text_shadow.blur_q8 = 0u;
  g_text_shadow.grow_q8 = 0;
  g_pack_status = LK_PACK_OK;
  for (i = 0; i < (int)LK_PACK_TITLE_MAX; i++)
    g_pack_title[i] = 0u;
  for (i = 0; i < (int)LK_USER_IMAGE_BYTES; i++)
    g_user[i] = 0u;
  for (i = 0; i < (int)sizeof(g_list_text); i++)
    g_list_text[i] = 0u;
}

/* THE BINDER (leafos_wasm.h). One slot, two paths, one rule: a second core is
 * refused and the refusal names the path already holding it. The ONE exception
 * is a re-init of the arena init already bound — the same core behind the same
 * binding, which is the "re-inits cleanly" lk_wasm_init documents — and it is
 * written as a condition rather than as a second binder, so the slot is still
 * only ever written here. */
int32_t lk_wasm_bind(lk_core *c, int32_t owner) {
  if (c == 0)
    return LK_WASM_BIND_NO_CORE;
  if (owner != LK_WASM_OWNER_INIT && owner != LK_WASM_OWNER_ATTACH)
    return LK_WASM_BIND_BAD_OWNER;
  if (g_core != 0) {
    if (g_owner == LK_WASM_OWNER_INIT && owner == LK_WASM_OWNER_INIT &&
        g_core == c) {
      session_reset();
      return LK_WASM_BIND_OK;
    }
    return g_owner == LK_WASM_OWNER_INIT ? LK_WASM_BIND_BY_INIT
                                        : LK_WASM_BIND_BY_ATTACH;
  }
  g_core = c;
  g_owner = owner;
  session_reset();
  if (owner == LK_WASM_OWNER_ATTACH)
    g_guest_routing = 1;
  return LK_WASM_BIND_OK;
}

int32_t lk_wasm_attach(lk_core *c) {
  return lk_wasm_bind(c, LK_WASM_OWNER_ATTACH);
}

/* g_core first, then the records: an interrupt-free single-threaded core is
 * the whole model here, and every door tests g_core before it touches a byte,
 * so the released binding can never be dereferenced after this returns. */
int32_t lk_wasm_detach(void) {
  if (g_core == 0)
    return 0;
  g_core = 0;
  g_owner = LK_WASM_OWNER_NONE;
  session_reset();
  return 1;
}

int32_t lk_wasm_bound(void) { return g_owner; }

/* Internal, not a wasm export: the C input path uses it to hand navigation of
 * a recorded hit to the guest. A core that never bound a guest answers 0. */
int lk_wasm_guest_routing(void) { return g_guest_routing; }

const char *lk_wasm_bind_reason(int32_t status) {
  switch (status) {
  case LK_WASM_BIND_OK:
    return "BOUND";
  case LK_WASM_BIND_NO_CORE:
    return "NO CORE";
  case LK_WASM_BIND_BY_ATTACH:
    return "CORE ALREADY ATTACHED";
  case LK_WASM_BIND_BY_INIT:
    return "CORE ALREADY INITED";
  case LK_WASM_BIND_BAD_OWNER:
    return "UNKNOWN BINDER";
  default:
    return "";
  }
}

/* THE HANDSHAKE (leafos_wasm.h): the guest's abi() and this answer the same
 * number, so a host refuses a guest built against another door surface before
 * one door call can disagree about it. Deliberately reads nothing — a host
 * asks before a bind and after a detach, when no core is there to read. */
int32_t lk_wasm_abi(void) { return LK_WASM_ABI; }

#if defined(__wasm__) || defined(__wasm32__)
int32_t lk_wasm_init(void) {
  lk_core *c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);

  if (lk_wasm_bind(c, LK_WASM_OWNER_INIT) != LK_WASM_BIND_OK)
    return 0;
  /* The browser core is the one hosted caller of the KDP resource store.
   * Without installing it here, RES_DECLARE/CHUNK/COMMIT are emitted into
   * the sketch and replayed, but the native v7 text op has no face to read
   * and draws nothing. The device core never calls this path. */
  if (lk_sketch_res_for(c) == 0)
    return 0;
  return 1;
}
#endif

/* ABI-seam saturation: guest callers pass int32, the wire/panel fields
 * are narrower — a bare cast wraps ((int16_t)70000 == 4464, and 65537
 * becomes ROTATE), so the panel and any mirror disagree about the drawn
 * value. Saturate at the seam instead. In-range values pass through
 * untouched, so no valid input changes behaviour. */
static int16_t lk_wasm_saturate_i16(int32_t v) {
  if (v > INT16_MAX)
    return INT16_MAX;
  if (v < INT16_MIN)
    return INT16_MIN;
  return (int16_t)v;
}

static uint16_t lk_wasm_saturate_u16(int32_t v) {
  if (v > (int32_t)UINT16_MAX)
    return UINT16_MAX;
  if (v < 0)
    return 0;
  return (uint16_t)v;
}

void lk_wasm_event(int32_t type, int32_t a, int32_t b, int32_t c) {
  if (g_npending >= LK_WASM_PENDING_MAX) {
    g_event_overflow = 1;
    return;
  }
  g_pending[g_npending].type = lk_wasm_saturate_u16(type);
  g_pending[g_npending].a = lk_wasm_saturate_i16(a);
  g_pending[g_npending].b = lk_wasm_saturate_i16(b);
  g_pending[g_npending].c = lk_wasm_saturate_i16(c);
  g_npending++;
}

void lk_wasm_tick(void) {
  if (g_core == 0)
    return;
  /* The queue holds up to 32, so any drain past LK_EV_MAX (16)
   * reaches lk_tick over-full and the core sets its own sticky
   * overflow flag — the drop decision stays in the core even when
   * the bridge capped the queue first (first-16-applied + flag set
   * are identical either way). */
  if (g_npending > 0) {
    lk_tick(g_core, g_pending, (int)g_npending);
    g_npending = 0;
  } else {
    lk_tick(g_core, 0, 0);
  }
  g_colour_mode = 0;
}

/* MODULE ONLY. A pointer that rides as a uint32_t is an offset into linear
 * memory there and a TRUNCATED address in a 64-bit host, so a native build
 * does not compile these doors at all and answers the same regions by address
 * through lk_wasm_data (leafos_wasm.h, "NATIVE COPY-OUT"). The length twins
 * stay in both builds: a length is not an address. */
#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_frame(void) {
  const uint8_t *fb;
  if (g_core == 0)
    return 0;
  fb = lk_frame(g_core);
  if (fb == 0)
    return 0;
  /* Arena-carved pointers address linear memory from zero: the host
   * adds this offset to its memory view. */
  return (uint32_t)(uintptr_t)fb;
}
#endif

int32_t lk_wasm_frame_len(void) { return LK_WASM_FRAME_BYTES; }

#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_work(void) {
  if (g_core == 0)
    return 0;
  /* cc.work is caller-arena RGB888 set up by lk_init — same memory the
   * quantiser reads. Arena-carved: host adds the offset to its view. */
  if (g_core->cc.work == 0)
    return 0;
  return (uint32_t)(uintptr_t)g_core->cc.work;
}
#endif

int32_t lk_wasm_work_len(void) { return LK_WASM_WORK_BYTES; }

/* THE SKETCH SEGMENT OUT (include/leafos/leafos_wasm.h). lk_sketch_frame is the
 * mechanism and already answers the last CLOSED segment — the bytes a KDP
 * transport or a browser mirror is handed — so these three add a DOOR and no
 * behaviour: an offset, a length, a sequence. The core owns the buffer, its
 * capacity and its lifetime; nothing here copies it, which is why the header
 * has to say the bytes last only until the next verb. */
#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_sketch(void) {
  const uint8_t *seg;
  size_t len = 0u;

  if (g_core == 0)
    return 0;
  seg = lk_sketch_frame(g_core, &len);
  if (seg == 0 || len == 0u)
    return 0;
  /* The sketch region is in the core's arena, so the pointer is a linear-memory
   * offset the host adds to its view — exactly like lk_wasm_frame above. */
  return (uint32_t)(uintptr_t)seg;
}
#endif

int32_t lk_wasm_sketch_len(void) {
  size_t len = 0u;

  if (g_core == 0)
    return 0;
  /* lk_sketch_frame zeroes `len` on the NULL path too, so this is the same
   * "nothing closed" answer by the same route, not a second rule. */
  (void)lk_sketch_frame(g_core, &len);
  return (int32_t)len;
}

int32_t lk_wasm_sketch_seq(void) {
  const uint8_t *seg;
  size_t len = 0u;

  if (g_core == 0)
    return -1;
  seg = lk_sketch_frame(g_core, &len);
  if (seg == 0 || len < (size_t)GFX_WIRE_HEADER_BYTES)
    return -1;
  /* The sequence is the segment's OWN KDP v2 header field (frame_seq), written
   * by gfx_op_begin on every reopen — so it moves exactly when the bytes at
   * lk_wasm_sketch() move. Nothing is counted here: the wire already carries
   * the number a host needs to tell one segment from the next, and a second
   * counter in the bridge could disagree with the buffer it names. */
  return (int32_t)seg[GFX_WIRE_HDR_FRAME_SEQ];
}

/* The scalar import seam clamps at this boundary, as lk_wasm_event does: an
 * i32 guest colour or box field must saturate to the wire's width, not wrap
 * into a different draw. One helper here, no second narrowing rule in AS. */
static uint8_t lk_wasm_u8_sat(int32_t v) {
  if (v <= 0)
    return 0u;
  if (v >= 255)
    return 255u;
  return (uint8_t)v;
}

int32_t lk_wasm_fill(int32_t r, int32_t g, int32_t b, int32_t a) {
  lk_rgba ink;

  if (g_core == 0)
    return GFX_OP_BAD_ARG;
  ink.r = lk_wasm_u8_sat(r);
  ink.g = lk_wasm_u8_sat(g);
  ink.b = lk_wasm_u8_sat(b);
  ink.a = lk_wasm_u8_sat(a);
  return lk_fill(g_core, ink);
}

int32_t lk_wasm_box(int32_t x, int32_t y, int32_t w, int32_t h) {
  if (g_core == 0)
    return GFX_OP_BAD_ARG;
  return lk_box(g_core, lk_wasm_saturate_i16(x), lk_wasm_saturate_i16(y),
                lk_wasm_saturate_u16(w), lk_wasm_saturate_u16(h));
}

int32_t lk_wasm_sketch_flush(void) {
  if (g_core == 0)
    return GFX_OP_BAD_ARG;
  return lk_sketch_flush(g_core);
}

/* The shipped guest's byte transport. One core scratch holds a blob for the
 * NEXT verb and the capture door's reopen; the host copies into it before it
 * calls a (ptr, len) import. Shapes get a separate fixed record: a polygon's
 * 1,020 B of vertices must not overwrite a text run in the scratch. */
#define LK_WASM_SKETCH_SCRATCH_BYTES 8192
static uint8_t g_sketch_scratch[LK_WASM_SKETCH_SCRATCH_BYTES];
static lk_sketch_shape g_sketch_shape;

/* The byte-proof recorder owns its buffer: blob verbs stage in the scratch
 * above, and a 6-byte resourceChunk there would otherwise replace the first
 * segment's length and wire header. Sized for a whole frame's closed records. */
#define LK_WASM_SKETCH_CAPTURE_BYTES 8192
static uint8_t g_sketch_capture[LK_WASM_SKETCH_CAPTURE_BYTES];

/* MODULE ONLY, for the same reason as the frame doors above: these two ARE
 * addresses. Natively the same two buffers are named by
 * lk_wasm_data_write(LK_WASM_DATA_CAPTURE / _SCRATCH). */
#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_sketch_capture_ptr(void) {
  return (uint32_t)(uintptr_t)g_sketch_capture;
}
#endif

int32_t lk_wasm_sketch_capture_cap(void) {
  return (int32_t)sizeof(g_sketch_capture);
}

#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_sketch_scratch_ptr(void) {
  return (uint32_t)(uintptr_t)g_sketch_scratch;
}
#endif

int32_t lk_wasm_sketch_scratch_cap(void) {
  return (int32_t)sizeof(g_sketch_scratch);
}

/* A (ptr, len) blob door names bytes in the bridge's OWN scratch. In the module
 * that scratch is in linear memory, so the guest's offset IS the address;
 * natively there is no single address space to offset into, so the same number
 * is measured from the region's own base — which is exactly the pointer
 * lk_wasm_data_write hands a native caller. Either way the ONE rule below is
 * the contract (leafos_wasm.h): an offset that would reach outside the region
 * is refused, so a door never reads or writes what it does not own. */
static uint8_t *region_bytes(uint8_t *base, int32_t cap, uint32_t ptr,
                            int32_t len) {
  uintptr_t at;

  if (g_core == 0 || len < 0)
    return 0;
#if defined(__wasm__) || defined(__wasm32__)
  at = (uintptr_t)ptr;
#else
  at = (uintptr_t)base + (uintptr_t)ptr;
#endif
  if (at < (uintptr_t)base || (int64_t)(at - (uintptr_t)base) + len > cap)
    return 0;
  return (uint8_t *)at;
}

static uint8_t *sketch_bytes(uint32_t ptr, int32_t len) {
  return region_bytes(g_sketch_scratch, LK_WASM_SKETCH_SCRATCH_BYTES, ptr,
                      len);
}

static uint8_t *capture_bytes(uint32_t ptr, int32_t len) {
  return region_bytes(g_sketch_capture, LK_WASM_SKETCH_CAPTURE_BYTES, ptr,
                      len);
}

/* A WIRE ADDRESS: the `ptr` of every door that names bytes this module does not
 * own (a page, a pack image, a metrics table, a string). In the module it is an
 * offset into linear memory, so the number IS the address. A native build has
 * no linear memory, and a host pointer cannot ride in 32 bits: there is no page
 * to resolve against, so it answers NULL and the door refuses the way it
 * already refuses a null pointer, instead of dereferencing whatever the low 32
 * bits happen to name. A native caller owns its bytes, so it calls the core's
 * own pointer verb (lk_cover_bind, lk_pack_mount, lk_text_bind_metrics, …) —
 * the conversion this door exists for is the module's, and a native build has
 * nothing to convert. */
static const uint8_t *wire_bytes(uint32_t at) {
#if defined(__wasm__) || defined(__wasm32__)
  return (const uint8_t *)(uintptr_t)at;
#else
  (void)at;
  return 0;
#endif
}

/* Installing a non-NULL capture door is the only public way to rewind the
 * frame sequence to 0: the guest's beginFrame must start every frame at the
 * same seq as the captured golden, and detach alone deliberately does not.
 */
int32_t lk_wasm_sketch_capture_set(uint32_t ptr, int32_t len) {
  uint8_t *bytes = sketch_bytes(ptr, len);

  if (bytes == 0)
    bytes = capture_bytes(ptr, len);
  if (bytes == 0 || len < 2)
    return GFX_OP_BAD_ARG;
  return lk_sketch_capture_set(g_core, bytes, (size_t)len);
}

/* One segment is not a frame: a sprite/image verb closes where it is called,
 * so the readback exposes the whole stream and its sticky overflow before a
 * host copies any of it. */
int32_t lk_wasm_sketch_capture_len(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_sketch_capture_len(g_core);
}

int32_t lk_wasm_sketch_capture_overflow(void) {
  return lk_sketch_capture_overflow(g_core);
}

static lk_rgba wasm_ink(int32_t r, int32_t g, int32_t b, int32_t a) {
  lk_rgba ink;

  ink.r = lk_wasm_u8_sat(r);
  ink.g = lk_wasm_u8_sat(g);
  ink.b = lk_wasm_u8_sat(b);
  ink.a = lk_wasm_u8_sat(a);
  return ink;
}

uint32_t lk_wasm_sketch_color(int32_t r, int32_t g, int32_t b, int32_t a) {
  lk_rgba c = lk_sketch_color(g_core, lk_wasm_u8_sat(r), lk_wasm_u8_sat(g),
                              lk_wasm_u8_sat(b), lk_wasm_u8_sat(a));

  return (uint32_t)c.r | ((uint32_t)c.g << 8) | ((uint32_t)c.b << 16) |
         ((uint32_t)c.a << 24);
}

int32_t lk_wasm_rect_mode(int32_t mode) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_rect_mode(g_core, lk_wasm_u8_sat(mode));
}

int32_t lk_wasm_ellipse_mode(int32_t mode) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_ellipse_mode(g_core, lk_wasm_u8_sat(mode));
}

int32_t lk_wasm_image_mode(int32_t mode) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_image_mode(g_core, lk_wasm_u8_sat(mode));
}

int32_t lk_wasm_colour_mode(int32_t mode) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_colour_mode(g_core, lk_wasm_u8_sat(mode));
}

int32_t lk_wasm_text_font(int32_t font) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_text_font(g_core, lk_wasm_u8_sat(font));
}

int32_t lk_wasm_text_size(int32_t size) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_text_size(g_core, lk_wasm_u8_sat(size));
}

int32_t lk_wasm_text_align(int32_t align) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_text_align(g_core, lk_wasm_u8_sat(align));
}

int32_t lk_wasm_text_slot(int32_t slot) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_text_slot(g_core, lk_wasm_u8_sat(slot));
}

int32_t lk_wasm_tint(int32_t r, int32_t g, int32_t b, int32_t a) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_tint(g_core, wasm_ink(r, g, b, a));
}

int32_t lk_wasm_push(void) {
  return g_core == 0 ? GFX_OP_BAD_ARG : lk_sketch_push(g_core);
}

int32_t lk_wasm_pop(void) {
  return g_core == 0 ? GFX_OP_BAD_ARG : lk_sketch_pop(g_core);
}

/* The v8 matrix door. 36 bytes is the wire's whole affine row: nine Q16
 * words with the third row fixed by the executor. A short blob is a REFUSAL,
 * not a padded prefix — gfx_emit_transform copies all 36 bytes, so accepting
 * fewer would read outside the guest's buffer. A long one is no more this op
 * than a short one: the length is part of the contract, not a maximum. */
#define LK_WASM_TRANSFORM_MATRIX_BYTES 36
int32_t lk_wasm_transform(uint32_t ptr, int32_t len) {
  uint8_t *matrix = sketch_bytes(ptr, len);

  if (matrix == 0 || len != LK_WASM_TRANSFORM_MATRIX_BYTES)
    return GFX_OP_BAD_ARG;
  return lk_sketch_transform(g_core, matrix);
}

int32_t lk_wasm_transform_reset(void) {
  return g_core == 0 ? GFX_OP_BAD_ARG : lk_sketch_transform_reset(g_core);
}

int32_t lk_wasm_no_fill(void) {
  return g_core == 0 ? GFX_OP_BAD_ARG : lk_no_fill(g_core);
}

int32_t lk_wasm_stroke(int32_t r, int32_t g, int32_t b, int32_t a,
                       int32_t weight) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_stroke(g_core, wasm_ink(r, g, b, a),
                                 lk_wasm_u8_sat(weight));
}

int32_t lk_wasm_no_stroke(void) {
  return g_core == 0 ? GFX_OP_BAD_ARG : lk_no_stroke(g_core);
}

int32_t lk_wasm_ring(int32_t cx, int32_t cy, int32_t r) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_ring(g_core, lk_wasm_saturate_i16(cx),
                               lk_wasm_saturate_i16(cy),
                               lk_wasm_saturate_u16(r));
}

int32_t lk_wasm_arc(int32_t cx, int32_t cy, int32_t r,
                    int32_t a0, int32_t a1) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_arc(g_core, lk_wasm_saturate_i16(cx),
                              lk_wasm_saturate_i16(cy),
                              lk_wasm_saturate_u16(r),
                              lk_wasm_saturate_u16(a0),
                              lk_wasm_saturate_u16(a1));
}

int32_t lk_wasm_arc_p5(int32_t cx, int32_t cy, int32_t w, int32_t h,
                       int32_t a0, int32_t a1) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_arc(g_core, cx, cy, w, h,
                                     lk_wasm_saturate_u16(a0),
                                     lk_wasm_saturate_u16(a1));
}

int32_t lk_wasm_ellipse(int32_t cx, int32_t cy, int32_t rx, int32_t ry) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_ellipse(g_core, lk_wasm_saturate_i16(cx),
                                  lk_wasm_saturate_i16(cy),
                                  lk_wasm_saturate_u16(rx),
                                  lk_wasm_saturate_u16(ry));
}

int32_t lk_wasm_circle_d(int32_t cx, int32_t cy, int32_t d) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_circle_d(g_core, cx, cy, d);
}

int32_t lk_wasm_rect(int32_t x, int32_t y, int32_t w, int32_t h,
                     int32_t radius) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_rect(g_core, x, y, w, h, radius);
}

/* The raw text doors and blit use the sketch's generated writer directly: the
 * higher-level text seam declares a face, and a page's low-level run does
 * not. The region's first two words and writer are the sketch's own layout;
 * the magic pair guards a stale or uninitialised region before the cast. */
#define LK_WASM_SKETCH_MAGIC 0x534B4554u
typedef struct {
  uint32_t magic;
  uint32_t back;
  gfx_op_writer writer;
  lk_sketch_pen pen;
} lk_wasm_sketch_head;

static lk_sketch_pen *bound_pen(void) {
  lk_wasm_sketch_head *head;
  uint32_t want;
  if (g_core == 0)
    return 0;
  head = (lk_wasm_sketch_head *)(void *)lk_sketch_mem(g_core);
  if (head == 0)
    return 0;
  want = LK_WASM_SKETCH_MAGIC ^ (uint32_t)(uintptr_t)head;
  if (head->magic != want || head->back != ~want)
    return 0;
  return &head->pen;
}

static lk_pen_style_v6 *bound_style(void) {
  lk_sketch_pen *pen = bound_pen();
  return pen == 0 ? 0 : &pen->style;
}

int32_t lk_wasm_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_line(g_core, x0, y0, x1, y1);
}

int32_t lk_wasm_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                         int32_t x2, int32_t y2) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_triangle(g_core, x0, y0, x1, y1, x2, y2);
}

int32_t lk_wasm_background(int32_t r, int32_t g, int32_t b, int32_t a) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_background(g_core, wasm_ink(r, g, b, a));
}

int32_t lk_wasm_line_rgba(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                          int32_t r, int32_t g, int32_t b, int32_t a) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_line_rgba(g_core, lk_wasm_saturate_i16(x0),
                                    lk_wasm_saturate_i16(y0),
                                    lk_wasm_saturate_i16(x1),
                                    lk_wasm_saturate_i16(y1),
                                    wasm_ink(r, g, b, a));
}

int32_t lk_wasm_point(int32_t x, int32_t y, int32_t r, int32_t g,
                      int32_t b, int32_t a) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_point_rgba(g_core, lk_wasm_saturate_i16(x),
                                     lk_wasm_saturate_i16(y),
                                     wasm_ink(r, g, b, a));
}

int32_t lk_wasm_rect_outline(int32_t x, int32_t y, int32_t w, int32_t h,
                             int32_t t) {
  lk_pen_style_v6 *st = bound_style();
  if (st == 0)
    return GFX_OP_BAD_ARG;
  /* Geometry-only: ink and alpha come from the one style record. */
  return lk_rect_outline_rgba(g_core, lk_wasm_saturate_i16(x),
                              lk_wasm_saturate_i16(y),
                              lk_wasm_saturate_u16(w),
                              lk_wasm_saturate_u16(h),
                              lk_wasm_u8_sat(t),
                              (lk_rgba){st->stroke_r, st->stroke_g,
                                        st->stroke_b, st->stroke_a});
}

int32_t lk_wasm_coverage(uint32_t ptr, int32_t len, int32_t x, int32_t y,
                         int32_t w, int32_t h, int32_t stride, int32_t n,
                         int32_t r, int32_t g, int32_t b, int32_t a) {
  uint8_t *cov = sketch_bytes(ptr, len);

  if (cov == 0 || n < 0 || n > len)
    return GFX_OP_BAD_ARG;
  return lk_coverage_blit(g_core, lk_wasm_saturate_i16(x),
                          lk_wasm_saturate_i16(y),
                          lk_wasm_saturate_u16(w),
                          lk_wasm_saturate_u16(h),
                          lk_wasm_saturate_u16(stride),
                          lk_wasm_saturate_u16(n), wasm_ink(r, g, b, a),
                          cov);
}

int32_t lk_wasm_text_p5(uint32_t ptr, int32_t len, int32_t x, int32_t y,
                        int32_t em_q8, int32_t n, int32_t angle_bam16,
                        int32_t align, int32_t tracking_q8, int32_t word_q8,
                        int32_t flags, uint32_t colour, int32_t alpha) {
  uint8_t *text = sketch_bytes(ptr, len);

  if (text == 0 || n < (int32_t)GFX_DOMAIN_TEXT_N_MIN || n > len ||
      n > (int32_t)GFX_DOMAIN_TEXT_N_MAX)
    return GFX_OP_BAD_ARG;
  /* Ranges are refusals, never saturations: every value below has one wire
   * field of the v7 run, and a clamped run is not the run the guest asked for. */
  if (x < -32768 || x > 32767 || y < -32768 || y > 32767)
    return GFX_OP_BAD_ARG;
  if (em_q8 < 1 || em_q8 > (int32_t)GFX_DOMAIN_TEXT_EM_Q8_MAX)
    return GFX_OP_BAD_ARG;
  if (angle_bam16 < 0 ||
      angle_bam16 > (int32_t)GFX_DOMAIN_TEXT_ANGLE_BAM16_MAX)
    return GFX_OP_BAD_ARG;
  if (align < 0 || align > (int32_t)GFX_DOMAIN_TEXT_ALIGN_MAX)
    return GFX_OP_BAD_ARG;
  if (tracking_q8 < -32768 || tracking_q8 > 32767 ||
      word_q8 < -32768 || word_q8 > 32767)
    return GFX_OP_BAD_ARG;
  if (flags < 0 || flags > (int32_t)GFX_DOMAIN_TEXT_FLAG_KNOWN)
    return GFX_OP_BAD_ARG;
  if (colour > 65535u)
    return GFX_OP_BAD_ARG;
  /* The face alpha is its own scalar: RGB565 carries no alpha and a clamped
   * value would draw a different face than the guest composed. */
  if (alpha < 0 || alpha > 255)
    return GFX_OP_BAD_ARG;
  return lk_sketch_text_p5(g_core, text, x, y, (uint32_t)em_q8, n,
                           (uint32_t)angle_bam16, (uint32_t)align,
                           tracking_q8, word_q8, (uint32_t)flags,
                           (uint16_t)colour, (uint8_t)alpha);
}

int32_t lk_wasm_font_face(uint32_t ptr, int32_t len, int32_t font,
                          int32_t flags, int32_t weight, int32_t fallback) {
  uint8_t *name = sketch_bytes(ptr, len);

  if (name == 0 || len > 255)
    return GFX_OP_BAD_ARG;
  return lk_sketch_font_face(g_core, lk_wasm_u8_sat(font),
                             lk_wasm_u8_sat(flags),
                             lk_wasm_saturate_u16(weight),
                             lk_wasm_u8_sat(fallback), name,
                             lk_wasm_u8_sat(len));
}



/* The ONE v6 style door. All 18 fields come from the pinned table's `style`
 * record; the bridge validates the named domains before a byte is written and
 * lets the executor own push/pop scope. */
int32_t lk_wasm_style(int32_t mask, int32_t fill_r, int32_t fill_g,
                      int32_t fill_b, int32_t fill_a, int32_t stroke_r,
                      int32_t stroke_g, int32_t stroke_b, int32_t stroke_a,
                      int32_t text_r, int32_t text_g, int32_t text_b,
                      int32_t text_a, int32_t stroke_weight,
                      int32_t text_stroke_weight, int32_t cap, int32_t join,
                      int32_t blend) {
  lk_pen_style_v6 old;
  lk_pen_style_v6 *st = bound_style();
  int rc;

  if (st == 0)
    return GFX_OP_BAD_ARG;
  if ((mask & ~(int32_t)LK_STYLE_MASK_KNOWN) != 0 ||
      mask < 0 || mask > (int32_t)LK_STYLE_MASK_KNOWN ||
      blend == LK_BLEND_SRC || blend == LK_BLEND_SRC_IN ||
      blend < 0 || blend > LK_BLEND_MAX ||
      cap < LK_CAP_BUTT || cap > LK_CAP_MAX ||
      join < LK_JOIN_MITER || join > LK_JOIN_MAX)
    return GFX_OP_BAD_ARG;
  old = *st;
  st->mask = lk_wasm_u8_sat(mask);
  st->fill_r = lk_wasm_u8_sat(fill_r); st->fill_g = lk_wasm_u8_sat(fill_g);
  st->fill_b = lk_wasm_u8_sat(fill_b); st->fill_a = lk_wasm_u8_sat(fill_a);
  st->stroke_r = lk_wasm_u8_sat(stroke_r); st->stroke_g = lk_wasm_u8_sat(stroke_g);
  st->stroke_b = lk_wasm_u8_sat(stroke_b); st->stroke_a = lk_wasm_u8_sat(stroke_a);
  st->text_r = lk_wasm_u8_sat(text_r); st->text_g = lk_wasm_u8_sat(text_g);
  st->text_b = lk_wasm_u8_sat(text_b); st->text_a = lk_wasm_u8_sat(text_a);
  st->stroke_weight = lk_wasm_u8_sat(stroke_weight);
  st->text_stroke_weight = lk_wasm_u8_sat(text_stroke_weight);
  st->cap = lk_wasm_u8_sat(cap); st->join = lk_wasm_u8_sat(join);
  st->blend = lk_wasm_u8_sat(blend);
  rc = lk_pen_style_apply(bound_pen());
  if (rc != GFX_OP_OK)
    *st = old;
  return rc;
}

int32_t lk_wasm_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
  return lk_wasm_rect(x, y, w, h, 0);
}

int32_t lk_wasm_circle(int32_t cx, int32_t cy, int32_t r) {
  return lk_wasm_circle_d(cx, cy, r * 2);
}

int32_t lk_wasm_text(uint32_t ptr, int32_t len, int32_t x, int32_t y,
                     int32_t size, int32_t n, int32_t align) {
  uint8_t *text = sketch_bytes(ptr, len);
  lk_pen_style_v6 *st = bound_style();

  if (text == 0 || st == 0 || n < 0 || n > len ||
      n > (int32_t)GFX_OP_TEXT_N_MAX)
    return GFX_OP_BAD_ARG;
  return lk_sketch_text_styled(g_core, lk_wasm_saturate_i16(x),
                               lk_wasm_saturate_i16(y),
                               lk_wasm_u8_sat(size), lk_wasm_u8_sat(align),
                               0u, gfx_rgb565_from_rgba(
                                     (lk_rgba){st->fill_r, st->fill_g,
                                               st->fill_b, st->fill_a}),
                               text, lk_wasm_u8_sat(n));
}

int32_t lk_wasm_coverage_blit(uint32_t ptr, int32_t len, int32_t x, int32_t y,
                              int32_t w, int32_t h, int32_t stride, int32_t n,
                              int32_t ink) {
  uint8_t *cov = sketch_bytes(ptr, len);

  if (cov == 0 || n < 0 || n > len || ink < 0 || ink > 2)
    return GFX_OP_BAD_ARG;
  return lk_coverage_blit(g_core, lk_wasm_saturate_i16(x),
                          lk_wasm_saturate_i16(y), lk_wasm_saturate_u16(w),
                          lk_wasm_saturate_u16(h), lk_wasm_saturate_u16(stride),
                          lk_wasm_saturate_u16(n),
                          (lk_rgba){255u, 255u, 255u, 255u}, cov);
}

int32_t lk_wasm_image(int32_t res, int32_t x, int32_t y, int32_t w, int32_t h,
                      int32_t angle, int32_t flags, int32_t dither,
                      int32_t alpha) {
  (void)angle; /* v6 keeps the resource's intrinsic angle in the image op */
  return lk_wasm_image_scaled(res, x, y, w, h, flags, dither, alpha);
}

int32_t lk_wasm_clear(int32_t r, int32_t g, int32_t b, int32_t a) {
  return lk_wasm_background(r, g, b, a);
}

int32_t lk_wasm_res_declare(int32_t res, int32_t kind, int32_t lod,
                            int32_t w, int32_t h, int32_t fmt,
                            uint32_t bytes) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_res_declare(g_core,
                                             lk_wasm_saturate_u16(res),
                                             lk_wasm_u8_sat(kind),
                                             lk_wasm_u8_sat(lod),
                                             lk_wasm_saturate_u16(w),
                                             lk_wasm_saturate_u16(h),
                                             lk_wasm_u8_sat(fmt), bytes);
}

int32_t lk_wasm_res_chunk(uint32_t ptr, int32_t len, int32_t res,
                          uint32_t offset) {
  uint8_t *data = sketch_bytes(ptr, len);

  if (data == 0 || len < 0 || len > 65535)
    return GFX_OP_BAD_ARG;
  return lk_sketch_res_chunk(g_core, lk_wasm_saturate_u16(res), offset,
                             lk_wasm_saturate_u16(len), data);
}

int32_t lk_wasm_res_commit(int32_t res, uint32_t crc32) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_res_commit(g_core,
                                            lk_wasm_saturate_u16(res),
                                            crc32);
}

int32_t lk_wasm_res_evict(int32_t res) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_res_evict(g_core,
                                           lk_wasm_saturate_u16(res));
}

int32_t lk_wasm_shape_begin(void) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_shape_begin(g_core, &g_sketch_shape);
}

int32_t lk_wasm_shape_vertex(int32_t x, int32_t y) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_shape_vertex(g_core, &g_sketch_shape,
                                              lk_wasm_saturate_i16(x),
                                              lk_wasm_saturate_i16(y));
}

int32_t lk_wasm_shape_end(int32_t kind) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_shape_end(g_core, &g_sketch_shape,
                                           lk_wasm_u8_sat(kind));
}

int32_t lk_wasm_sprite(int32_t res, int32_t x, int32_t y, int32_t w,
                       int32_t h, int32_t angle, int32_t flags,
                       int32_t dither, int32_t alpha) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_sprite(g_core, lk_wasm_saturate_u16(res),
                                        lk_wasm_saturate_i16(x),
                                        lk_wasm_saturate_i16(y),
                                        lk_wasm_saturate_u16(w),
                                        lk_wasm_saturate_u16(h),
                                        lk_wasm_saturate_u16(angle),
                                        lk_wasm_u8_sat(flags),
                                        lk_wasm_u8_sat(dither),
                                        lk_wasm_u8_sat(alpha));
}

int32_t lk_wasm_image_scaled(int32_t res, int32_t x, int32_t y,
                             int32_t w, int32_t h, int32_t flags,
                             int32_t dither, int32_t alpha) {
  return g_core == 0 ? GFX_OP_BAD_ARG
                     : lk_sketch_image(g_core, lk_wasm_saturate_u16(res),
                                       lk_wasm_saturate_i16(x),
                                       lk_wasm_saturate_i16(y),
                                       lk_wasm_saturate_u16(w),
                                       lk_wasm_saturate_u16(h),
                                       lk_wasm_u8_sat(flags),
                                       lk_wasm_u8_sat(dither),
                                       lk_wasm_u8_sat(alpha));
}

/* The AS creative template's input door. The caller writes ops into this
 * module's linear memory (above lk_wasm_heap_base) and names the byte range;
 * nothing is copied into the core. lk_sketch_replay validates the segment
 * framing and executes through the core's own resource store, so this is a
 * second INPUT to the same renderer, never a second renderer. */
int32_t lk_wasm_replay_ops(uint32_t ptr, int32_t len) {
  const uint8_t *ops = wire_bytes(ptr);
  int rc;

  if (g_core == 0 || ops == 0 || len <= 0)
    return -1;
  c_dirty_reset(&g_core->cc);
  (void)lk_sketch_text_reset(g_core);
  rc = lk_sketch_replay(g_core, ops, (size_t)len);
  if (rc != GFX_OP_OK)
    return -2;
  c_quantize_frame(&g_core->cc, 0);
  lk_cost_fill(g_core);
  g_colour_mode = 0;
  return 0;
}

uint32_t lk_wasm_hash_lo(void) {
  uint64_t h;
  if (g_core == 0)
    return 0;
  h = lk_frame_hash(g_core);
  return (uint32_t)(h & 0xFFFFFFFFu);
}

uint32_t lk_wasm_hash_hi(void) {
  uint64_t h;
  if (g_core == 0)
    return 0;
  h = lk_frame_hash(g_core);
  return (uint32_t)((h >> 32) & 0xFFFFFFFFu);
}

int32_t lk_wasm_dirty_lines(void) {
  if (g_core == 0)
    return 0;
  if (g_colour_mode != 0)
    return g_cstats.dirty_lines;
  return lk_frame_stats(g_core).dirty_lines;
}

int32_t lk_wasm_panel_bytes(void) {
  if (g_core == 0)
    return 0;
  if (g_colour_mode != 0)
    return g_cstats.panel_bytes;
  return lk_frame_stats(g_core).panel_bytes;
}

int32_t lk_wasm_gfx_ops(void) {
  if (g_core == 0)
    return 0;
  if (g_colour_mode != 0)
    return g_cstats.gfx_ops;
  return lk_frame_stats(g_core).gfx_ops;
}

int32_t lk_wasm_touched_pixels(void) {
  if (g_core == 0)
    return 0;
  if (g_colour_mode != 0)
    return g_cstats.touched_pixels;
  return lk_frame_stats(g_core).touched_pixels;
}

int32_t lk_wasm_cycles(void) {
  const lk_cost *k;
  if (g_core == 0 || g_colour_mode != 0)
    return -1;
  k = lk_cost(g_core);
  if (k == 0)
    return -1;
  return k->cycles_est;
}

int32_t lk_wasm_audio_margin(void) {
  const lk_cost *k;
  if (g_core == 0 || g_colour_mode != 0)
    return -1;
  k = lk_cost(g_core);
  if (k == 0)
    return -1;
  return k->audio_margin;
}

int32_t lk_wasm_power(void) {
  const lk_cost *k;
  if (g_core == 0 || g_colour_mode != 0)
    return -1;
  k = lk_cost(g_core);
  if (k == 0)
    return -1;
  return k->power_est;
}

int32_t lk_wasm_tick_index(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_tick_index(g_core);
}

int32_t lk_wasm_playing(void) {
  if (g_core == 0)
    return 0;
  return lk_playing(g_core);
}

int32_t lk_wasm_selection(void) {
  if (g_core == 0)
    return 0;
  return lk_selection(g_core);
}

int32_t lk_wasm_screen(void) {
  if (g_core == 0)
    return 0;
  return lk_screen(g_core);
}

/* Phase 3a readback: one scalar field of the core's last navigation fact.
 * The field vocabulary and the -1 contract live in leafos_wasm.h; nothing
 * here copies, ticks or renders. */
int32_t lk_wasm_nav_event(int32_t field) {
  if (g_core == 0)
    return 0;
  switch (field) {
  case 0:
    return (int32_t)g_core->nav_hit.seq;
  case 1:
    return (int32_t)g_core->nav_hit.kind;
  case 2:
    return (int32_t)g_core->nav_hit.sector;
  case 3:
    return (int32_t)g_core->nav_hit.action;
  case 4:
    return (int32_t)g_core->nav_hit.zone;
  case 5:
    return (int32_t)g_core->nav_hit.target;
  case 6:
    return (int32_t)g_core->nav_hit.angle_bam16;
  case 7:
    return (int32_t)g_core->nav_hit.scroll_steps;
  case 8:
    return (int32_t)g_core->nav_scroll_tick;
  default:
    return -1;
  }
}

/* Stateless motion shim: the guest owns tween state; nautilus owns the Q16
 * maths. One pure call, no core state, no extra wasm memory. */
int32_t lk_wasm_motion_ease(int32_t from_q16, int32_t to_q16,
                            int32_t elapsed, int32_t duration,
                            int32_t curve) {
  return nt_motion_ease_q16(
      from_q16, to_q16,
      elapsed < 0 ? 0u : (uint16_t)elapsed,
      duration < 0 ? 0u : (uint16_t)duration,
      curve < 0 ? 0u : (uint8_t)curve);
}

/* The command doors are thin: the core owns the registry and validates the
 * slot, the duration and the curve itself. A refused command answers -1 and
 * writes nothing; no door returns a float or creates a second store. */
int32_t lk_wasm_motion_to(int32_t slot, int32_t to_q16,
                          int32_t duration_ticks, int32_t curve) {
  if (g_core == 0)
    return -1;
  return lk_motion_to(g_core, slot, to_q16, duration_ticks, curve);
}

int32_t lk_wasm_motion_spring(int32_t slot, int32_t to_q16,
                              int32_t duration_ticks, int32_t bounce_q16) {
  if (g_core == 0)
    return -1;
  return lk_motion_spring(g_core, slot, to_q16, duration_ticks, bounce_q16);
}

int32_t lk_wasm_motion_cancel(int32_t slot) {
  if (g_core == 0)
    return -1;
  return lk_motion_cancel(g_core, slot);
}

void lk_wasm_menu_polar(int32_t on) {
  if (g_core == 0)
    return;
  lk_menu_polar_set(g_core, on);
}

/* ── State readback (v0.7.0, contracts in leafos_wasm.h) ──────────────────
 * Every entry here is a pure read of an integer the core already holds, or (for
 * overflow_clear) one store. Nothing renders, nothing ticks, nothing
 * allocates, and nothing uses FP arithmetic — so the bridge-hygiene grep and
 * the parity gate both stay green. The `g_core == 0` answers are the
 * documented ones (0 / -1), never a read of uninitialised arena. */
int32_t lk_wasm_menu_polar_get(void) {
  if (g_core == 0)
    return 0;
  return lk_menu_polar(g_core) != 0 ? 1 : 0;
}

int32_t lk_wasm_motion_pos(void) {
  if (g_core == 0)
    return 0;
  return lk_motion_pos(g_core);
}

int32_t lk_wasm_overflow(void) {
  if (g_core == 0)
    return 0;
  return (lk_overflow(g_core) != 0 || g_event_overflow != 0) ? 1 : 0;
}

void lk_wasm_overflow_clear(void) {
  if (g_core == 0)
    return;
  lk_overflow_clear(g_core);
  g_event_overflow = 0;
}

int32_t lk_wasm_transition(int32_t field) {
  if (g_core == 0)
    return -1;
  /* Field vocabulary + the -1 contract live in lk_transition_field. */
  return lk_transition_field(g_core, field);
}

void lk_wasm_layer_visible(int32_t slot, int32_t on) {
  if (g_core == 0)
    return;
  /* Unknown slot is a no-op inside the core (it owns n_layers), so this is
   * one call and no duplicated range table. */
  lk_layer_visible_set(g_core, slot, on);
}

int32_t lk_wasm_layer_visible_get(int32_t slot) {
  if (g_core == 0)
    return -1;
  return lk_layer_visible_get(g_core, slot);
}

void lk_wasm_cd_config(int32_t enable, int32_t step_bam, int32_t light_bam,
                        int32_t gain, int32_t flags, int32_t seed) {
  /* Single writer: the driver owns the core CD fields (clamps inside).
   * lk_cd_config NULL-guards, so no init check is needed here. */
  lk_cd_config(g_core, enable, step_bam, light_bam, gain, flags, seed);
}

void lk_wasm_cd_preset(int32_t preset, int32_t gain, int32_t flags,
                       int32_t seed) {
  if (g_core == 0)
    return;
  /* The device owns the tuples AND the phase lock; the host names one by id.
   * morpho returns NULL for an unknown id, so the core stays untouched. */
  lk_cd_apply_preset(g_core, (int)preset, (int)gain, (int)flags, (int)seed);
}

int32_t lk_wasm_cd_get(int32_t field) {
  if (g_core == 0)
    return -1;
  /* Field vocabulary, the BAM16 phase mask and the -1 contract all live in
   * cd.c (one author for the overlay's field order). */
  return lk_cd_field(g_core, field);
}

/* Host-UI setters (contracts in leafos_wasm.h): state-only delegation.
 * screen_req guards the id against the live row count (0..n_screens-1)
 * and returns -1 out of range with the core untouched; the token
 * setters clamp in the core (registry.c) and no-op before init. */
int32_t lk_wasm_screen_req(int32_t id) {
  if (g_core == 0)
    return -1;
  /* In the module, the one shipped door is also the embedded guest's
   * announcement: from this call on the core records hits but never
   * navigates from them itself. A native host with no bound guest (owner
   * NONE) keeps the C fallback even when it drives screens through here. */
  if (g_owner == LK_WASM_OWNER_INIT)
    g_guest_routing = 1;
  if (id < 0 || id >= (int32_t)g_core->reg.n_screens) {
    /* The bridge guards before the core, so the refusal has to be named HERE or
     * it never exists: a host that asked for a screen the registry does not have
     * used to get a bare -1 with nothing on the panel and nothing to log. */
    lk_refuse(g_core, (int)LK_REASON_OUT_OF_RANGE);
    return -1;
  }
  if (g_guest_routing)
    lk_screen_sink(g_core, (uint8_t)id); /* AS owns the stack; C only displays */
  else
    lk_screen_request(g_core, (uint8_t)id); /* native fallback keeps its stack */
  return 0;
}

void lk_wasm_token_fg(int32_t r, int32_t g, int32_t b, int32_t a) {
  if (g_core == 0)
    return;
  lk_tokens_fg_set(g_core, r, g, b, a);
}

void lk_wasm_token_bg(int32_t r, int32_t g, int32_t b, int32_t a) {
  if (g_core == 0)
    return;
  lk_tokens_bg_set(g_core, r, g, b, a);
}

void lk_wasm_token_ac(int32_t r, int32_t g, int32_t b, int32_t a) {
  if (g_core == 0)
    return;
  lk_tokens_ac_set(g_core, r, g, b, a);
}

void lk_wasm_token_dither(int32_t on) {
  if (g_core == 0)
    return;
  lk_tokens_dither_set(g_core, on);
}

/* Token readback: one packed row per call (contract in leafos_wasm.h). The
 * packing expression lives in the core (lk_tokens_get), so the bridge cannot
 * disagree with a native caller about channel order. */
uint32_t lk_wasm_token_get(int32_t slot) {
  if (g_core == 0)
    return 0;
  return lk_tokens_get(g_core, slot);
}

int32_t lk_wasm_token_dither_get(void) {
  if (g_core == 0)
    return 0;
  return lk_tokens_dither_get(g_core);
}

#if defined(__wasm__) || defined(__wasm32__)
int32_t lk_wasm_color_scene(int32_t idx) {
  gfx_stats s;
  if (g_core == 0)
    return -1;
  if (idx < 0 || idx >= scene_color_total)
    return -1;
  /* Same buffers the core draws into: the next lk_tick fully redraws
   * (c_dirty_reset + layers + c_quantize_frame), so sharing is exact
   * and colour renders never leak into core frames past a tick. */
  scene_color_render((int)idx, g_core->work, g_core->fb, &s);
  g_cstats = s;
  g_colour_mode = 1;
  return 0;
}
#endif

int32_t lk_wasm_save(void) {
  size_t n;
  if (g_core == 0)
    return 0;
  n = lk_save(g_core, g_blob, sizeof(g_blob));
  return (int32_t)n;
}

int32_t lk_wasm_load(int32_t len) {
  if (g_core == 0)
    return -1;
  if (len < 0 || len > LK_WASM_BLOB_BYTES)
    return -1;
  return lk_load(g_core, g_blob, (size_t)len);
}

#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_blob(void) {
  return (uint32_t)(uintptr_t)g_blob;
}
#endif

int32_t lk_wasm_blob_len(void) { return LK_WASM_BLOB_BYTES; }

/* The two GENERIC settings doors: a key is an int32, so the next typed row
 * needs no new door and no new schema. The registry owns clamping, defaults
 * and the unknown-key refusal; this bridge only names the bound core. */
LK_WASM_EXPORT int32_t lk_wasm_setting_get(int32_t key) {
  return lk_setting_get(g_core, key);
}

LK_WASM_EXPORT int32_t lk_wasm_setting_set(int32_t key, int32_t value) {
  return lk_setting_set(g_core, key, value);
}

/* ── The user image (v0.15.0): LIKED, playlists, history ───────────────────
 *
 * leafos_user.h is the contract; this is the wire. Two things are deliberately
 * true of every entry below:
 *
 *   IT IS NOT THE SETTINGS BLOB. lk_wasm_save / lk_wasm_load / lk_wasm_blob /
 *   lk_wasm_blob_len are untouched — 46 bytes through a 64-byte scratch, LK01,
 *   frozen. User state is a SECOND image (LU01, 4814 bytes) through its own
 *   scratch, so a page that already persists settings keeps working byte for
 *   byte while it learns a second slot.
 *
 *   NOTHING HERE DRAWS. There is no PLAYLIST or HISTORY screen yet (a later
 *   stage): the model records, the image persists, and every frame golden is
 *   byte-identical to the artefact published before this surface existed.
 *
 * The epoch fields are u32 in the model and cross this wire as a signed 32-bit
 * BIT PATTERN — the same seam every u32 readback in this file uses, because a
 * wasm32 export cannot return a u32.
 */

/* The image is a constant size (every region is fixed-capacity), so a host can
 * size its flash slot once and pass the same buffer forever. */
int32_t lk_wasm_user_size(void) { return (int32_t)lk_user_image_size(); }

/* Snapshot the user image into the module's scratch. Returns the bytes written
 * (always lk_wasm_user_size() on success) or a NEGATIVE LK_USER_ERR_* code; the
 * host then copies [lk_wasm_user_blob(), +n) out of linear memory. 0 before
 * lk_wasm_init. */
int32_t lk_wasm_user_save(void) {
  uint32_t need = 0;
  int32_t rc;
  if (g_core == 0)
    return 0;
  rc = lk_user_save(g_core, g_user, (uint32_t)sizeof(g_user), &need);
  if (rc != LK_USER_OK)
    return rc;
  return (int32_t)need;
}

/* Parse the scratch as a user image. 0 on success, a negative LK_USER_ERR_* on
 * refusal — and a refused load writes NOT ONE BYTE of core state (leafos_user.h),
 * so a page can try a candidate image and keep playing if it is refused. */
int32_t lk_wasm_user_load(int32_t len) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  if (len < 0 || (uint32_t)len > (uint32_t)sizeof(g_user))
    return LK_USER_ERR_ARG;
  return lk_user_load(g_core, g_user, (uint32_t)len);
}

/* Offset of the user-image scratch in linear memory. Module only: natively the
 * same bytes are lk_wasm_data_write(LK_WASM_DATA_USER, &n). */
#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_user_blob(void) { return (uint32_t)(uintptr_t)g_user; }
#endif

/* ── The two LIST screens (v0.16.0, leafos_core.h) ────────────────────────
 *
 * The page can DRAW the PLAYLIST and HISTORY screens without a second model:
 * these entries read the rows the screens read and move the cursor the wheel
 * moves, so the browser and the device cannot disagree about which row is
 * selected. A LABEL or a STAMP is bytes, not a struct, for the same reason a
 * track title is: a struct would need a layout agreed across languages. The
 * bytes land in g_list_text and the host copies them out from
 * lk_wasm_list_text().
 */
#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_list_text(void) { return (uint32_t)(uintptr_t)g_list_text; }
#endif

int32_t lk_wasm_playlist_rows(void) {
  return g_core == 0 ? 0 : lk_playlist_rows(g_core);
}

int32_t lk_wasm_playlist_edit_rows(void) {
  return g_core == 0 ? 0 : lk_playlist_edit_rows(g_core);
}

int32_t lk_wasm_playlist_open_slot(void) {
  return g_core == 0 ? -1 : lk_playlist_open_slot(g_core);
}

int32_t lk_wasm_playlist_cursor(void) {
  return g_core == 0 ? 0 : lk_playlist_cursor(g_core);
}

/* int32 steps (the wheel's own grid count): one detent is one row here. */
int32_t lk_wasm_playlist_step(int32_t rows) {
  return g_core == 0 ? 0 : lk_playlist_step(g_core, rows);
}

int32_t lk_wasm_playlist_tap(int32_t row) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  return lk_playlist_tap(g_core, row);
}

int32_t lk_wasm_playlist_row_len(int32_t row) {
  return g_core == 0 ? -1 : lk_playlist_row_len(g_core, row);
}

/* The row's label into g_list_text; the byte count, or a negative status. */
int32_t lk_wasm_playlist_row_label(int32_t row) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  return lk_playlist_row_label(g_core, row, (char *)g_list_text,
                              (int32_t)sizeof(g_list_text));
}

int32_t lk_wasm_history_rows(void) {
  return g_core == 0 ? 0 : lk_history_rows(g_core);
}

int32_t lk_wasm_history_cursor(void) {
  return g_core == 0 ? 0 : lk_history_cursor(g_core);
}

int32_t lk_wasm_history_step(int32_t rows) {
  return g_core == 0 ? 0 : lk_history_step(g_core, rows);
}

int32_t lk_wasm_history_tap(int32_t row) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  return lk_history_tap(g_core, row);
}

/* Session `idx`'s stamp (NEWEST FIRST, like the screen) into g_list_text:
 * "YYYY-MM-DD HH:MM", or "UNTIMED" when it opened with no host clock. The byte
 * count, or a negative status for an index outside the list. */
int32_t lk_wasm_history_stamp(int32_t idx) {
  lk_user_session_t s;
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  if (lk_history_get_recent(g_core, idx, &s) != LK_USER_OK)
    return LK_USER_ERR_RANGE;
  return lk_history_stamp(&s, (char *)g_list_text,
                          (int32_t)sizeof(g_list_text));
}

int32_t lk_wasm_liked_count(void) {
  return g_core == 0 ? 0 : lk_liked_count(g_core);
}

/* ── The host clock: one event, two int32 words ────────────────────────────
 *
 * The model's epochs are u32 UNIX seconds and this ABI carries i32, so a host
 * with a wider clock hands the low and high words separately instead of
 * silently truncating at 2038: hi == 0 is the normal case, a positive hi
 * SATURATES to the latest second the model can carry (LK_USER_OK), and a
 * negative hi is refused as out of range. A backwards reading is refused with
 * LK_USER_ERR_STALE and changes nothing (leafos_user.h).
 *
 * `lk_wasm_time_lo` is the epoch the core would stamp RIGHT NOW — the accepted
 * reading advanced by the ticks that have run since, at the fixed rate — so a
 * page never has to mirror a clock it handed over. */
int32_t lk_wasm_time_set(int32_t lo, int32_t hi) {
  int64_t s;
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  s = ((int64_t)hi * (int64_t)4294967296ll) + (int64_t)(uint32_t)lo;
  return lk_time_set(g_core, s);
}

int32_t lk_wasm_time_known(void) {
  if (g_core == 0)
    return 0;
  return lk_time_known(g_core);
}

int32_t lk_wasm_time_lo(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_time_now(g_core);
}

/* ── LIKED and the playlists: the model that FILLS the image ────────────── */

int32_t lk_wasm_liked(int32_t record_index) {
  if (g_core == 0)
    return 0;
  return lk_liked(g_core, record_index);
}

int32_t lk_wasm_liked_toggle(int32_t record_index) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  return lk_liked_toggle(g_core, record_index);
}

/* `name_ptr` is an OFFSET into linear memory holding `len` name bytes (exactly
 * like lk_wasm_text_layout's string): the page owns the bytes and the core
 * copies what fits its 16-byte field. Returns the slot index, or a negative
 * LK_USER_ERR_* (LK_USER_ERR_DUP for a name already in use, LK_USER_ERR_FULL
 * when all eight slots are live). */
int32_t lk_wasm_playlist_create(int32_t name_ptr, int32_t len) {
  const uint8_t *name = wire_bytes((uint32_t)name_ptr);

  if (g_core == 0)
    return LK_USER_ERR_ARG;
  if (name_ptr <= 0 || len <= 0)
    return LK_USER_ERR_ARG;
  if (name == 0)
    return LK_USER_ERR_ARG;
  return lk_playlist_create(g_core, (const char *)name, (uint32_t)len);
}

int32_t lk_wasm_playlist_delete(int32_t idx) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  return lk_playlist_delete(g_core, idx);
}

/* `release_id` is a u32 catalog id and crosses as a signed bit pattern (see the
 * block comment); `track_no` is a real count and a value outside 0..65535 is
 * REFUSED rather than truncated onto some other track. */
int32_t lk_wasm_playlist_append(int32_t idx, int32_t release_id,
                                int32_t track_no) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  if (track_no < 0 || track_no > 65535)
    return LK_USER_ERR_RANGE;
  return lk_playlist_append(g_core, idx, (uint32_t)release_id,
                            (uint16_t)track_no);
}

int32_t lk_wasm_playlist_len(int32_t idx) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  return lk_playlist_len(g_core, idx);
}

int32_t lk_wasm_playlist_count(void) {
  if (g_core == 0)
    return 0;
  return lk_playlist_count(g_core);
}

/* Playback advanced to (release_id, track_no) — the model's input. Same u32
 * bit-pattern seam as lk_wasm_playlist_append, same track_no range refusal. */
int32_t lk_wasm_playback_advance(int32_t release_id, int32_t track_no) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  if (track_no < 0 || track_no > 65535)
    return LK_USER_ERR_RANGE;
  return lk_playback_advance(g_core, (uint32_t)release_id, (uint16_t)track_no);
}

int32_t lk_wasm_history_count(void) {
  if (g_core == 0)
    return 0;
  return lk_history_count(g_core);
}

/* One field of recorded session `idx` (index 0 = the OLDEST), by index: one
 * integer out, because a six-member record would need a struct layout agreed
 * across languages (the same rule lk_wasm_cd_get follows).
 *   0 start_s    1 end_s    2 first release_id   3 first track_no
 *   4 last release_id   5 last track_no   6 untimed (0/1)
 * -1 for an unknown field, an index outside the list, or before init. An
 * UNTIMED session answers 0 for fields 0 and 1 AND 1 for field 6: the zero is
 * "unknown", which the flag is what says out loud. */
int32_t lk_wasm_history_field(int32_t idx, int32_t field) {
  lk_user_session_t s;
  if (g_core == 0)
    return -1;
  if (lk_history_get(g_core, idx, &s) != LK_USER_OK)
    return -1;
  switch (field) {
  case 0:
    return (int32_t)s.start_s;
  case 1:
    return (int32_t)s.end_s;
  case 2:
    return (int32_t)s.first.release_id;
  case 3:
    return (int32_t)s.first.track_no;
  case 4:
    return (int32_t)s.last.release_id;
  case 5:
    return (int32_t)s.last.track_no;
  case 6:
    return s.untimed != 0u ? 1 : 0;
  default:
    return -1;
  }
}

/* ── Cover art (P1.2): caller-owned bytes, blitted in place ─────────────
 *
 * The cover never enters the module's own state: a 240x240 RGB222 cover is
 * 57600 B and the core arena's headroom is ~13 KiB, so the host writes the
 * bytes into linear memory past core state and the core keeps only the
 * pointer, the stride and the row count. `__heap_base` is the linker-defined
 * first byte past the static data (arena, blob scratch, pending queue, …);
 * nothing else claims that region — this module has no allocator and no RNG
 * of its own. Under this toolchain the stack is laid out FIRST (at address
 * 0) and grows down, i.e. away from the heap, so the host may write from
 * `lk_wasm_heap_base()` upward and only the page-rounded tail of linear
 * memory limits it (the host grows memory if it needs more).
 *
 * Contract for `ptr`: an OFFSET into linear memory, exactly like
 * lk_wasm_frame / lk_wasm_work / lk_wasm_blob, because wasm32 pointers are
 * 32-bit offsets. */
#if defined(__wasm__) || defined(__wasm32__)
extern unsigned char __heap_base;

uint32_t lk_wasm_heap_base(void) {
  /* The address of a linker-defined symbol is the one value that provably
   * cannot overlap static state: everything the module owns lives below it.
   * MODULE ONLY — `__heap_base` is wasm-ld's, and a native build has no
   * linear-memory heap to name; it is handed cores and regions instead. */
  return (uint32_t)(uintptr_t)&__heap_base;
}
#endif

int32_t lk_wasm_cover_bind(int32_t ptr, int32_t stride, int32_t h) {
  const uint8_t *src = wire_bytes((uint32_t)ptr);

  if (g_core == 0)
    return -1;
  /* Validate HERE, before the core sees anything: lk_cover_bind treats a NULL
   * src as "unbind", so a rejected ptr == 0 must never reach it — a
   * rejection must not bind or unbind anything. A negative offset is not an
   * address either, and neither is an address this build cannot resolve. */
  if (ptr <= 0 || src == 0)
    return -1;
  if (stride < LK_COLOR_W)
    return -1;
  if (h < 0 || h > 1024)
    return -1;
  lk_cover_bind(g_core, src, (int)stride, (int)h);
  return 0;
}

void lk_wasm_cover_clear(void) {
  if (g_core == 0)
    return;
  lk_cover_clear(g_core);
}

/* ── The mounted catalog (leafos_pack.h) ────────────────────────────────
 *
 * A pica pack in linear memory, mounted through pica's reader. `ptr` is an
 * OFFSET into linear memory (exactly like lk_wasm_cover_bind), and the bytes
 * stay the host's: this module never copies a 1.1 MB image, it reads a
 * bounded window through the reader's vtable (lk_wasm_pack_reads reports how
 * many bytes that was).
 *
 * Refusals are NAMED and atomic: the return value is the LK_PACK_ERR_* code
 * (leafos_pack.h), `lk_wasm_pack_status` reads the same number back, and a
 * refusal binds NOTHING — the previous mount (or the unmounted core) keeps
 * drawing, which is why a bad pack can never turn the grid into garbage. The
 * panel's transient line shows lk_reason_text(LK_REASON_PACK) too, so the
 * screen and the host's log agree about the class of failure. */

int32_t lk_wasm_pack_bind(int32_t ptr, int32_t len) {
  const uint8_t *bytes = wire_bytes((uint32_t)ptr);
  int rc;

  if (g_core == 0)
    return LK_PACK_ERR_ARG;
  /* A rejected offset must never reach the mount: ptr <= 0 is not an address
   * (the cover entry makes the same refusal for the same reason), and neither
   * is an address this build cannot resolve. */
  if (ptr <= 0 || len <= 0 || bytes == 0)
    return LK_PACK_ERR_ARG;
  rc = lk_pack_mount(g_core, bytes, (uint32_t)len);
  g_pack_status = rc;
  if (rc != LK_PACK_OK) {
    lk_refuse(g_core, (int)LK_REASON_PACK);
    return rc;
  }
  /* A mount loads the CURRENT release's queue (src/pack.c queue_load_current),
   * so whichever record the transport is on now is a different one than before:
   * the record name cannot survive it. The catalog owner names the new one;
   * until it does the hold refuses by name instead of writing a like onto a
   * record that is no longer playing (leafos_user.h "WHICH record"). */
  lk_record_unbind(g_core);
  return rc;
}

void lk_wasm_pack_clear(void) {
  if (g_core == 0)
    return;
  lk_pack_unmount(g_core);
  /* Unmounting empties the queue: there is no transport entry left to name. */
  lk_record_unbind(g_core);
  g_pack_status = LK_PACK_OK;
}

int32_t lk_wasm_pack_status(void) {
  if (g_core == 0)
    return LK_PACK_ERR_ARG;
  /* The last mount's code, read back without re-attempting anything. 0 is
   * LK_PACK_OK: "no refusal since the last mount" and "mounted fine" are the
   * same answer, as they should be. */
  return g_pack_status;
}

/* The audio asset id of the record the transport is on, or -1.
 *
 * Added because the browser must turn "what is playing" into
 * `audio/<sha256>.mp3`, and that mapping lives in the pack's AUDIO frame. The
 * alternative — a second pack parser in the website — is exactly the duplicated
 * authority this workspace keeps deleting.
 *
 * -1 means "no descriptor": no mount, no current entry, no matching record, or no
 * AUDIO frame. 0 is a DIFFERENT answer and passes through unchanged: the record
 * declares its audio parameters but the bytes are not provisioned, which a host
 * must render as "cannot play yet", never as "play silence". */
int32_t lk_wasm_audio_asset(void) {
  lk_audio_desc_t desc;
  if (g_core == 0)
    return -1;
  if (lk_audio_current(g_core, &desc) != 1)
    return -1;
  return (int32_t)desc.asset;
}

int32_t lk_wasm_pack_count(void) {
  return lk_pack_release_count(g_core);
}

int32_t lk_wasm_pack_reads(void) {
  /* The BOUNDED MOUNT: pica_open plus the release enumeration. The artefact
   * the mount also arms (the current release's medallion) is counted by
   * lk_wasm_pack_art_reads, so a host can report the two separately. */
  return (int32_t)lk_pack_mount_reads(g_core);
}

int32_t lk_wasm_pack_art_reads(void) {
  return (int32_t)lk_pack_art_reads(g_core);
}

/* Per-release readback, one field by index:
 *   0 release id (the pack's album_id / art-table key)
 *   1 folded title length in bytes
 *   2 1 when the release carries TILE art
 *   3 1 when the release carries MEDALLION art
 *   4 1 when this release is the CURRENT one (the BROWSE cursor's)
 * -1 for an unknown field, an index outside the list, or no mount. */
int32_t lk_wasm_pack_release(int32_t idx, int32_t field) {
  switch (field) {
  case 0:
    return lk_pack_release_id(g_core, idx);
  case 1: {
    uint8_t t[LK_PACK_TITLE_MAX];
    uint32_t n = 0;
    if (lk_pack_release_title(g_core, idx, t, sizeof(t), &n) != LK_PACK_OK)
      return 0;
    return (int32_t)n;
  }
  case 2:
    return lk_pack_has_art(g_core, idx, LK_PACK_ART_TILE);
  case 3:
    return lk_pack_has_art(g_core, idx, LK_PACK_ART_MEDALLION);
  case 4:
    return lk_pack_current(g_core) == idx ? 1 : 0;
  default:
    return -1;
  }
}

/* Copy release `idx`'s folded title into the module's title scratch and
 * return its length; the bytes are read through lk_wasm_pack_title_ptr().
 * Same pattern as the reason text: a host that wants the string does not
 * have to know this ABI's layout, and a 0 return means "no caption" (a fold
 * longer than the core keeps, leafos_pack.h), not an error. */
int32_t lk_wasm_pack_title(int32_t idx) {
  uint32_t n = 0;
  if (lk_pack_release_title(g_core, idx, g_pack_title,
                            (uint32_t)LK_PACK_TITLE_MAX, &n) != LK_PACK_OK)
    return 0;
  return (int32_t)n;
}

#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_pack_title_ptr(void) {
  return (uint32_t)(uintptr_t)g_pack_title;
}
#endif

/* ── Wheel (the IQS7222A absolute slider) ──────────────────────────────
 * Four entries, all state-only: they never render and never move a frame, so
 * the parity gate is unaffected. The model is nautilus/nt_wheel (the pin);
 * the core owns the context, the odometer and the click edges (src/wheel.c).
 * Contracts in leafos_wasm.h. */
void lk_wasm_wheel_cfg(int32_t period, int32_t detents, int32_t reversal) {
  if (g_core == 0)
    return;
  /* REPLACES the wheel context (position and pending edges reset), so this is
   * an arm-from-the-sensor-config call, not a per-frame tune. */
  lk_wheel_config(g_core, period, detents, reversal);
}

int32_t lk_wasm_wheel_pos(int32_t pos, int32_t touching) {
  if (g_core == 0)
    return 0;
  /* Direct absolute-position entry: no int16 wire, so the full int32 range
   * arrives (the reject-range check lives in lk_wheel_sample, once). Applied
   * immediately, not queued for the next tick, because it is a sensor reading
   * and not an event: the page reads the step/edge result in the same call
   * frame it sampled. Returns the signed grid steps this sample produced. */
  return lk_wheel_sample(g_core, pos, touching);
}

int32_t lk_wasm_wheel_vel(void) {
  if (g_core == 0)
    return 0;
  return lk_wheel_velocity(g_core);
}

int32_t lk_wasm_wheel_detents(void) {
  if (g_core == 0)
    return 0;
  /* READ-AND-CLEAR: the value is the signed number of detent edges since the
   * previous call, and reading it resets the counter. Calling twice in a row
   * returns the edges then 0 — the caller's click loop must therefore consume
   * it exactly once per frame (the pattern the /kin page uses). */
  return lk_wheel_take_detents(g_core);
}

/* Config readback (contracts in leafos_wasm.h). These read the CLAMPED values
 * lk_wheel_config actually armed, not the host's arguments — and they are not
 * the read-and-clear edge count above. */
int32_t lk_wasm_wheel_period(void) {
  if (g_core == 0)
    return 0;
  return lk_wheel_period(g_core);
}

int32_t lk_wasm_wheel_detents_cfg(void) {
  if (g_core == 0)
    return 0;
  return lk_wheel_detents_cfg(g_core);
}

int32_t lk_wasm_wheel_reversal(void) {
  if (g_core == 0)
    return 0;
  return lk_wheel_reversal(g_core);
}

/* The HOME ring's step readback (kestrel era). Rotation is the context
 * parameter (volume on HOME — input.c lk_apply_param), never a ring move,
 * so steps no longer select: this returns the live HOME sector (0..5)
 * while HOME is active and the menu is armed, -1 elsewhere. The wheel's
 * click cadence keeps its own path (lk_wasm_wheel_detents), because cadence
 * is a wheel noun, not a selection noun. */
int32_t lk_wasm_radial_steps(int32_t steps) {
  (void)steps;
  if (g_core == 0)
    return -1;
  if (g_core->screen != (uint8_t)LK_SCREEN_HOME || g_core->menu_polar == 0)
    return -1;
  return (int32_t)g_core->home_sel;
}

/* ── Refusal readback (v0.12.0) ──────────────────────────────────────────
 * The panel draws the refusal; this is the other half of "both" — the reason a
 * log, a recorder or the dashboard can name. `lk_wasm_last_reason` returns the
 * code (0 = none). `lk_wasm_reason_text` copies the ACTIVE label into a static
 * scratch and returns its offset, `_len` its length — the same characters the
 * panel drew, so the console and the screen cannot disagree. */
static char g_reason_buf[32];

int32_t lk_wasm_last_reason(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_reason(g_core);
}

/* The COPY, shared by the module's offset door and the native accessor so the
 * bytes a host reads are the same bytes the panel drew. Answers the length;
 * writes nothing before a bind, so a reader cannot see a previous session's
 * words. */
static int32_t reason_text_copy(void) {
  const char *txt;
  int n = 0;

  g_reason_buf[0] = '\0';
  if (g_core == 0)
    return 0;
  txt = lk_reason_text(lk_reason(g_core));
  while (txt[n] != '\0' && n < 31) {
    g_reason_buf[n] = txt[n];
    n += 1;
  }
  g_reason_buf[n] = '\0';
  return n;
}

#if defined(__wasm__) || defined(__wasm32__)
int32_t lk_wasm_reason_text(void) {
  if (g_core == 0)
    return 0;
  (void)reason_text_copy();
  return (int32_t)(uintptr_t)g_reason_buf;
}
#endif

int32_t lk_wasm_reason_ticks(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_reason_ticks(g_core);
}

int32_t lk_wasm_hint_ticks(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_hint_ticks(g_core);
}

int32_t lk_wasm_reason_len(void) {
  int n = 0;
  while (g_reason_buf[n] != '\0' && n < 31)
    n += 1;
  return (int32_t)n;
}

int32_t lk_wasm_volume(void) {
  if (g_core == 0)
    return -1;
  return (int32_t)lk_volume(g_core);
}

void lk_wasm_volume_set(int32_t v) {
  if (g_core == 0)
    return;
  lk_volume_set(g_core, (int)v);
}

int32_t lk_wasm_seek(void) {
  if (g_core == 0)
    return -1;
  return (int32_t)lk_seek(g_core);
}

void lk_wasm_seek_set(int32_t v) {
  if (g_core == 0)
    return;
  lk_seek_set(g_core, (int)v);
}

/* ── Media time: the element is the authority (v0.17.0) ─────────────────
 *
 * The page owns an <audio> element and the core owns the time tab; this is
 * the one door between them. `lk_wasm_media_set(duration_s, position_s)`
 * carries BOTH numbers in one call (seconds, integers — the ABI is i32 and
 * the core is integer-only): the element's duration (or -1 while it has
 * reported none) and its currentTime. When the duration is known the core
 * also derives the normalised seek, so `lk_wasm_seek` follows currentTime /
 * duration without the host computing it. A new track is a new timeline:
 * the entry-moving paths (queue step, release step, BROWSE entry) reset the
 * position and un-know the total, so the tab restarts before the element
 * measures the new file. The readbacks are the tab's own numbers — a page
 * that shows a time outside the panel reads these, never a mirror. */
void lk_wasm_media_set(int32_t duration_s, int32_t position_s) {
  if (g_core == 0)
    return;
  lk_media_set(g_core, (int)duration_s, (int)position_s);
}

/* -1 = UNKNOWN (the element has reported no duration), else 0..65534. The
 * -1 is load-bearing the same way the battery's is: a host that renders 0
 * would be drawing a total nobody measured. */
int32_t lk_wasm_media_duration(void) {
  if (g_core == 0)
    return -1;
  return (int32_t)lk_media_duration(g_core);
}

int32_t lk_wasm_media_position(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_media_position(g_core);
}

/* The browser host passes the Albatross authority's signed milliseconds here
 * instead of dividing in JS. The conversion and its refusals are the core's;
 * this door is only the i32 bridge to them (no core binding needed). */
LK_WASM_EXPORT int32_t lk_wasm_alb_ms_to_s(int32_t ms) {
  return lk_alb_ms_to_s(ms);
}

/* -1 = UNKNOWN (no sample has arrived), else 0..100. The -1 is load-bearing: a
 * host that renders 0 would be drawing a flat battery it never measured. */
int32_t lk_wasm_battery_pct(void) {
  int pct = 0;
  int chg = 0;
  if (g_core == 0)
    return -1;
  if (lk_battery(g_core, &pct, &chg) == 0)
    return -1;
  return (int32_t)pct;
}

int32_t lk_wasm_battery_charging(void) {
  int pct = 0;
  int chg = 0;
  if (g_core == 0)
    return 0;
  if (lk_battery(g_core, &pct, &chg) == 0)
    return 0;
  return (int32_t)chg;
}

/* ── WHICH RECORD the like gesture is about (v0.16.1) ────────────────────
 *
 * `lk_wasm_record_current()` is the ORDINAL of the record the transport is on,
 * or -1 — the number `lk_wasm_record_bind` below wants, answered by the catalog
 * owner instead of guessed by the page. Without it a host could bind only by
 * assuming a numbering it cannot see (release index != record ordinal: see
 * leafos_pack.h), which is exactly the coincidence this export removes. It is
 * `lk_record_ordinal_current` unchanged: same -1 meanings (no mount, no current
 * entry, an entry no record matches) and the SAME single walk
 * `lk_wasm_audio_asset` costs, so "bind the ordinal" and "play the asset" are
 * two reads of one record, not two searches.
 *
 * Control path: read it when the transport entry changes, not per frame.
 * State-only: no render, no tick, no allocation, no frame byte. */
int32_t lk_wasm_record_current(void) {
  if (g_core == 0)
    return -1;
  return lk_record_ordinal_current(g_core);
}

/* `lk_wasm_record_bind(record_index)` is the HOST's half of the PLAYING like:
 * the hold toggles the USER IMAGE's bit for the record the catalog names, and
 * the map from the transport's (release, track) entry to a record index is
 * pica's (src/pack.c), so nothing in the core may invent it. A host that knows
 * the index names it here; the name is VALIDATED against the transport entry
 * on every read (leafos_user.h "WHICH record"), so a mount, an unmount, a NEXT,
 * a BROWSE move or a playlist LOAD invalidates it on its own. `-1` clears it.
 *
 * WITHOUT A NAME THE HOLD REFUSES, by name (LK_REASON_NO_CATALOG = 10 at
 * lk_wasm_last_reason) and with not one image byte written — a documented
 * state, not a silent no-op, and the reason `lk_wasm_record()` answers -1.
 * State-only: no render, no tick, no allocation, no frame byte. */
int32_t lk_wasm_record_bind(int32_t record_index) {
  if (g_core == 0)
    return LK_USER_ERR_ARG;
  if (record_index < 0) {
    lk_record_unbind(g_core);
    return LK_USER_OK;
  }
  return lk_record_bind(g_core, record_index);
}

/* The record the like gesture would land on, or -1 while unnamed. */
int32_t lk_wasm_record(void) { return lk_record_current(g_core); }

/* PLAYING liked readback (contracts in leafos_wasm.h): the read side of the
 * bottom-hold like. Pure reads of live session state — no render, no tick.
 *
 * ONE STORE SINCE v0.16.1. These two exports used to read `playing_liked`, a
 * crate-row bitset inside the core, while the PLAYLIST screen counted the user
 * image's record-index bitset: a host could see the hold's flag and the LIKED
 * row never moved. They read the USER IMAGE now — the same bits the hold writes
 * and the same bits `lk_wasm_liked` / `lk_wasm_liked_count` report — so "if the
 * host can toggle, the bridge reports it" is true in BOTH directions:
 * `lk_wasm_liked_toggle(k)` moves `lk_wasm_playing_liked(k)` and the mask, and a
 * hold that likes record k moves `lk_wasm_liked(k)`. The mask is word 0 of the
 * image (records 0..31), which is the same 32 bits this export always packed.
 * The export list is UNCHANGED by this: the names, the arity and the pin's
 * `exports` array are the v0.12.1 list, only the bytes behind them moved. */
int32_t lk_wasm_playing_liked(int32_t idx) {
  if (g_core == 0)
    return 0;
  return lk_liked(g_core, idx);
}

uint32_t lk_wasm_playing_liked_mask(void) {
  if (g_core == 0)
    return 0u;
  return lk_liked_mask(g_core, 0);
}

/* The HOME ring's sector count (kestrel era): always 6 while HOME is active
 * and the menu is armed, -1 on any other screen. A host that sizes an
 * overlay, or that wants to show "sector 3 of 6", reads it here instead of
 * assuming one (the page assumed 2 and broke the moment HOME had 6). */
int32_t lk_wasm_radial_count(void) {
  if (g_core == 0)
    return -1;
  if (g_core->screen != (uint8_t)LK_SCREEN_HOME || g_core->menu_polar == 0)
    return -1;
  return (int32_t)lk_home_sector_count();
}

/* Select by ANGLE, not by index. `bam` is the CLOCK angle (kestrel's frame:
 * 0 = 12 o'clock, clockwise) — the physical quantity the sensor reports.
 * The core resolves it through lk_nav_resolve on the RING zone, the same
 * table the painter reads, so the host never holds a copy of the ring's
 * geometry. Select-only (no link fires — a drag sample must not navigate);
 * the tap event is the activating gesture.
 *
 * Returns the selection after the attempt: the new index on success, the
 * CURRENT index on a refusal, or -1 with no ring on this screen. */
int32_t lk_wasm_radial_select_bam(int32_t bam) {
  if (g_core == 0)
    return -1;
  if (g_core->screen != (uint8_t)LK_SCREEN_HOME || g_core->menu_polar == 0) {
    lk_refuse(g_core, (int)LK_REASON_NO_RING);
    return -1;
  }
  return (int32_t)lk_home_select_bam(
      g_core, (int32_t)((uint32_t)bam & 0xFFFFu));
}

/* ABSOLUTE selection (v0.9.0, re-homed on kestrel): the page maps the
 * finger's angle to the FIXED sector index under it and calls this; the
 * core SETS home_sel and answers with it. An out-of-range index moves
 * NOTHING and returns the current selection (a refusal — an off-by-one in
 * a host's angle mapping must not look like a working gesture); -1 before
 * init, with the menu off, or off HOME. Select-only: links fire through
 * the tap event, never through a drag sample. */
int32_t lk_wasm_radial_select(int32_t index) {
  if (g_core == 0)
    return -1;
  if (g_core->screen != (uint8_t)LK_SCREEN_HOME || g_core->menu_polar == 0)
    return -1;
  if (index < 0 || index >= (int32_t)lk_home_sector_count())
    return (int32_t)g_core->home_sel;
  g_core->home_sel = (uint8_t)index;
  return (int32_t)g_core->home_sel;
}

/* ── BROWSE readbacks (contracts in leafos_wasm.h) ───────────────────────
 * The grid's live cursor and filter: what the tiles show, readable without
 * touching the framebuffer. Setting the filter is the only write, and it is
 * state-only (no render, no tick) — the next frame draws differently, which
 * is the point. All three answer 0 before init. */
int32_t lk_wasm_browse_cursor(void) {
  if (g_core == 0)
    return 0;
  return lk_browse_cursor(&g_core->browse);
}

int32_t lk_wasm_browse_filter(void) {
  if (g_core == 0)
    return 0;
  return lk_browse_filter(&g_core->browse);
}

void lk_wasm_browse_filter_set(int32_t on) {
  if (g_core == 0)
    return;
  lk_browse_filter_set(&g_core->browse, (int)on);
}

/* ── Text layout: the glyph run (docs/GLYPH_RUN.md) ────────────────────
 * The engine is src/text.c (layout) and src/text_raster.c (the sampler); this
 * is the wire. A metrics table enters as two flat RECORD ARRAYS written into
 * linear memory by the host (the same bytes a generated header compiles in —
 * lk_text_metrics.h static-asserts the 16 B glyph and 6 B kern records), and
 * the record that points at them is assembled HERE, so a host never has to
 * know this ABI's struct layout. Runs leave as a byte offset: they are a fixed
 * member of lk_core, so the offset is stable and the page hands it to its
 * shader without computing a position itself.
 *
 * `bake_px` and `linegap_fu` were added with the 16 B record (1.1.0 of the
 * font compiler): the sampler divides by bake_px, so a host that omitted it
 * would bind a table nothing can rasterise. */
int32_t lk_wasm_text_bind(int32_t glyphs_ptr, int32_t glyph_count,
                          int32_t kerns_ptr, int32_t kern_count, int32_t upm,
                          int32_t ascender, int32_t descender,
                          int32_t pxrange_q8, int32_t bake_px,
                          int32_t linegap_fu) {
  if (g_core == 0)
    return -1;
  /* Validate BEFORE the core sees anything, and bind nothing on rejection
   * (the lk_wasm_cover_bind rule): a rejected table must leave the working
   * one in place, never half-replace it. */
  if (glyphs_ptr <= 0 || glyph_count <= 0)
    return -1;
  if (kern_count < 0)
    return -1;
  if (kern_count > 0 && kerns_ptr <= 0)
    return -1;
  /* An address this build cannot resolve binds NOTHING (the cover rule): a
   * native build has no page, and a truncated pointer is not the table. */
  if (wire_bytes((uint32_t)glyphs_ptr) == 0)
    return -1;
  if (kern_count > 0 && wire_bytes((uint32_t)kerns_ptr) == 0)
    return -1;
  /* Same divisor bound the core enforces (leafos_core.h): 0 is a division by
   * zero, and a grid finer than 65536 units/em drops below the Q16 quantum.
   * Checked here so the return value is honest — the core would refuse the
   * bind and this entry would otherwise report success for nothing. */
  if (upm < LK_TEXT_UPM_MIN || upm > LK_TEXT_UPM_MAX)
    return -1;
  /* The sampler's divisor: bake_px == 0 is a division by zero in
   * src/text_raster.c, so a table without it is not bindable. It is a u8 in
   * the record (the bake size), so the wire checks the same range. */
  if (bake_px < 1 || bake_px > 255)
    return -1;
  g_text_font.glyphs = (const sepia_glyph_t *)(const void *)wire_bytes(
      (uint32_t)glyphs_ptr);
  g_text_font.kerns =
      kern_count > 0
          ? (const sepia_kern_t *)(const void *)wire_bytes((uint32_t)kerns_ptr)
          : 0;
  g_text_font.glyph_count = (uint32_t)glyph_count;
  g_text_font.kern_count = (uint32_t)kern_count;
  g_text_font.upm = upm;
  g_text_font.ascender_fu = ascender;
  g_text_font.descender_fu = descender;
  g_text_font.linegap_fu = linegap_fu;
  g_text_font.pxrange_q8 = pxrange_q8;
  g_text_font.bake_px = (uint8_t)bake_px;
  lk_text_bind_metrics(g_core, &g_text_font);
  return 0;
}

/* The five text doors share this string envelope: a non-positive offset is
 * not a string, an absurd length is not a line, and a palette index outside
 * 0..255 is a slot that cannot exist. An offset this build cannot resolve is
 * refused with the same 0 as a bad scalar, before any core verb is called. */
static const char *lk_wasm_text_wire_string(int32_t str_ptr, int32_t len,
                                            int32_t color) {
  const char *s;

  if (str_ptr <= 0)
    return 0;
  if (len < 0 || len > LK_WASM_TEXT_MAX_LEN)
    return 0;
  if (color < 0 || color > 255)
    return 0;
  s = (const char *)wire_bytes((uint32_t)str_ptr);
  return s;
}

/* The three styled doors assemble the same four-field record from scalars.
 * Refuse a value the narrow fields cannot hold before writing anything: a
 * 70000 tracking value must not wrap into 4464. */
static int32_t lk_wasm_text_style_from_scalars(
    int32_t tracking_q8, int32_t word_q8, int32_t align, int32_t flags,
    lk_text_style_t *out) {
  if (tracking_q8 < -32768 || tracking_q8 > 32767)
    return 0;
  if (word_q8 < -32768 || word_q8 > 32767)
    return 0;
  if (align < 0 || align > 2)
    return 0;
  if (flags < 0 || flags > 255)
    return 0;
  out->tracking_q8 = (int16_t)tracking_q8;
  out->word_q8 = (int16_t)word_q8;
  out->align = (uint8_t)align;
  out->flags = (uint8_t)flags;
  return 1;
}

int32_t lk_wasm_text_layout(int32_t str_ptr, int32_t len, int32_t x, int32_t y,
                            int32_t em_px, int32_t angle_bam16,
                            int32_t color) {
  const char *s;
  if (g_core == 0)
    return 0;
  s = lk_wasm_text_wire_string(str_ptr, len, color);
  if (s == 0)
    return 0;
  /* The angle is MODULAR, not saturating: BAM16 is one turn to 65536, so a
   * wrapped value is the honest reading of the same angle. */
  return lk_text_layout(g_core, s, (int)len, (int)x, (int)y, (int)em_px,
                        (uint16_t)((uint32_t)angle_bam16 & 0xFFFFu),
                        (uint8_t)color);
}

/* The same layout with a STYLE, taken as SCALARS: no struct crosses this ABI
 * (the bridge assembles every record it hands the core from scalars — the
 * metrics table, the font face, the wheel config). Assemble the style HERE so
 * a host never has to know its layout or its padding, and validate it the way
 * every other entry does: a value the C struct cannot hold is REFUSED, not
 * truncated. That matters for tracking_q8/word_q8, which are int16 in the
 * style: a host asking for 70000/256 em must not silently get 4464. */
int32_t lk_wasm_text_layout_styled(
    int32_t str_ptr, int32_t len, int32_t x, int32_t y, int32_t em_px,
    int32_t angle_bam16, int32_t color, int32_t tracking_q8, int32_t word_q8,
    int32_t align, int32_t flags) {
  const char *s;
  lk_text_style_t st;
  if (g_core == 0)
    return 0;
  s = lk_wasm_text_wire_string(str_ptr, len, color);
  if (s == 0)
    return 0;
  if (lk_wasm_text_style_from_scalars(tracking_q8, word_q8, align, flags,
                                      &st) == 0)
    return 0;
  return lk_text_layout_styled(
      g_core, s, (int)len, (int)x, (int)y, (int)em_px,
      (uint16_t)((uint32_t)angle_bam16 & 0xFFFFu), (uint8_t)color, &st);
}

/* ── The sampler: atlas in, pixels out (docs/GLYPH_RUN.md §1.1) ───────────
 *
 * The page hands over the RAW atlas plane (atlas.rgb: w*h*3 bytes of 8-bit
 * RGB, row-major, top-down) at an offset in linear memory. Nothing is copied:
 * the core stores the pointer, exactly as it stores the metrics pointer, and
 * `lk_text_draw` samples it through c_blit_a8.
 *
 * `rgb_ptr == 0` UNBINDS (a host has no way to pass a null pointer, so 0 is
 * the unbind offset by construction) and reports 0 — for the wire, "unbound"
 * and "rejected" are the same number because both leave nothing bound. */
int32_t lk_wasm_atlas_bind(int32_t rgb_ptr, int32_t w, int32_t h) {
  if (g_core == 0)
    return -1;
  if (rgb_ptr == 0) {
    (void)lk_text_bind_atlas(g_core, 0, 0, 0);
    return 0;
  }
  if (w <= 0 || h <= 0)
    return -1;
  /* The extent is in PIXELS, so the byte length is w*h*3: the extent is what
   * the sampler addresses with, so a host that overstates it makes the sampler
   * read past its own buffer. 512x512 (786 KB) is the ceiling — past that the
   * atlas is not a device-budget artefact. */
  if ((int64_t)w * (int64_t)h > (int64_t)512 * 512)
    return -1;
  if (wire_bytes((uint32_t)rgb_ptr) == 0)
    return -1;
  if (lk_text_bind_atlas(g_core, wire_bytes((uint32_t)rgb_ptr), (int)w,
                        (int)h) == 0)
    return -1;
  return 0;
}

/* Draw at pen origin (x, y): layout + rasterise, returning the runs DRAWN.
 * Same rejections as lk_wasm_text_layout, because it is the same line: a
 * palette index outside 0..255 cannot exist, an angle is modular, and a
 * missing atlas or metrics draws nothing (never garbage). */
int32_t lk_wasm_text_draw(int32_t str_ptr, int32_t len, int32_t x, int32_t y,
                          int32_t em_px, int32_t angle_bam16,
                          int32_t color) {
  const char *s;
  if (g_core == 0)
    return 0;
  s = lk_wasm_text_wire_string(str_ptr, len, color);
  if (s == 0)
    return 0;
  return lk_text_draw(g_core, (int)x, (int)y, s, (int)len, (int)em_px,
                      (uint16_t)((uint32_t)angle_bam16 & 0xFFFFu),
                      (uint8_t)color);
}

/* The sampler's styled twin: a DRAWN line with tracking/alignment. The style
 * crosses as the same four scalars lk_wasm_text_layout_styled takes, and the
 * same range checks apply (a style this entry would truncate is refused). */
int32_t lk_wasm_text_draw_styled(int32_t str_ptr, int32_t len, int32_t x,
                                 int32_t y, int32_t em_px,
                                 int32_t angle_bam16, int32_t color,
                                 int32_t tracking_q8, int32_t word_q8,
                                 int32_t align, int32_t flags) {
  const char *s;
  lk_text_style_t st;
  if (g_core == 0)
    return 0;
  s = lk_wasm_text_wire_string(str_ptr, len, color);
  if (s == 0)
    return 0;
  if (lk_wasm_text_style_from_scalars(tracking_q8, word_q8, align, flags,
                                      &st) == 0)
    return 0;
  return lk_text_draw_styled(
      g_core, (int)x, (int)y, s, (int)len, (int)em_px,
      (uint16_t)((uint32_t)angle_bam16 & 0xFFFFu), (uint8_t)color, &st);
}

#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_runs_ptr(void) {
  const lk_glyph_run_t *r;
  if (g_core == 0)
    return 0;
  r = lk_text_runs(g_core);
  if (r == 0)
    return 0;
  return (uint32_t)(uintptr_t)r;
}
#endif

int32_t lk_wasm_runs_count(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_text_run_count(g_core);
}

uint32_t lk_wasm_text_gen(void) {
  if (g_core == 0)
    return 0;
  return lk_text_generation(g_core);
}

/* ── The drop shadow (v0.10.0): one record, set as scalars ──────────────────
 *
 * The shadow is a SECOND TAP in the one sampler (src/text_raster.c), not a CSS
 * filter and not a blurred bitmap: the module samples the same MSDF field
 * twice per glyph and the shadow pixel needs nothing but its own distance
 * sample, so the whole effect is 0 B of per-pixel state. The contract and the
 * exact parameter mapping are in leafos_core.h (`lk_text_shadow_t`).
 *
 * Why a SETTER plus a draw rather than seventeen arguments: the folder in the
 * Labs playground edits seven numbers and presses draw. A record the bridge
 * owns (like g_text_font) keeps every export scalar-only and lets the
 * readback (`lk_wasm_text_shadow_get`) answer with what the renderer is
 * actually using, instead of the page remembering what it asked for.
 *
 * RANGES ARE REFUSALS, not truncations (the bridge's rule everywhere else):
 * an angle outside 0..65535, a distance/blur/grow outside their int16 /
 * uint16 fields, an opacity outside 0..255 or a palette slot outside 0..255
 * leaves the previous record untouched and returns -1. Nothing is clamped,
 * because a clamped shadow is a look nobody asked for. */

/* One validator/marshaller for both shadow doors: identical scalar refusals,
 * and no field is written until every scalar fits its narrow type. */
static int32_t lk_wasm_shadow_from_scalars(int32_t enable, int32_t angle_bam16,
                                          int32_t distance_q8,
                                          int32_t blur_q8, int32_t grow_q8,
                                          int32_t opacity, int32_t colour,
                                          lk_text_shadow_t *out) {
  if (enable < 0 || enable > 255)
    return -1;
  if (angle_bam16 < 0 || angle_bam16 > 65535)
    return -1;
  if (distance_q8 < -32768 || distance_q8 > 32767)
    return -1;
  if (blur_q8 < 0 || blur_q8 > 65535)
    return -1;
  if (grow_q8 < -32768 || grow_q8 > 32767)
    return -1;
  if (opacity < 0 || opacity > 255)
    return -1;
  if (colour < 0 || colour > 255)
    return -1;
  out->enable = enable != 0 ? (uint8_t)1u : (uint8_t)0u;
  out->angle_bam16 = (uint16_t)angle_bam16;
  out->distance_q8 = (int16_t)distance_q8;
  out->blur_q8 = (uint16_t)blur_q8;
  out->grow_q8 = (int16_t)grow_q8;
  out->opacity = (uint8_t)opacity;
  out->colour = (uint8_t)colour;
  out->reserved = 0u; /* pinned: a byte the core never reads */
  return 0;
}

/* The seven field indices, read from either shadow record by one verb. */
static int32_t lk_wasm_shadow_field(const lk_text_shadow_t *sh,
                                    int32_t field) {
  switch (field) {
  case 0:
    return (int32_t)sh->enable;
  case 1:
    return (int32_t)sh->angle_bam16;
  case 2:
    return (int32_t)sh->distance_q8;
  case 3:
    return (int32_t)sh->blur_q8;
  case 4:
    return (int32_t)sh->grow_q8;
  case 5:
    return (int32_t)sh->opacity;
  case 6:
    return (int32_t)sh->colour;
  default:
    return -1;
  }
}

int32_t lk_wasm_text_shadow_set(int32_t enable, int32_t angle_bam16,
                               int32_t distance_q8, int32_t blur_q8,
                               int32_t grow_q8, int32_t opacity,
                               int32_t colour) {
  if (g_core == 0)
    return -1;
  if (lk_wasm_shadow_from_scalars(enable, angle_bam16, distance_q8, blur_q8,
                                  grow_q8, opacity, colour,
                                  &g_text_shadow) != 0)
    return -1;
  return 0;
}

/* One field of the record the next shadowed draw will use, by index:
 *   0 enable  1 angle_bam16  2 distance_q8  3 blur_q8
 *   4 grow_q8 5 opacity      6 colour
 * -1 for an unknown field, and before init. A readback, not a mirror: the page
 * asks the module what it will draw with. */
int32_t lk_wasm_text_shadow_get(int32_t field) {
  if (g_core == 0)
    return -1;
  return lk_wasm_shadow_field(&g_text_shadow, field);
}

/* The styled draw WITH the bridge's shadow record: same arguments and the same
 * refusals as lk_wasm_text_draw_styled (one line, one place), plus the shadow
 * the setter above armed. An unarmed (or all-zero) record is byte-identical to
 * lk_wasm_text_draw_styled by construction — the pass is skipped, not
 * neutralised. Returns the runs DRAWN (the shadow pass does not count). */
int32_t lk_wasm_text_draw_shadowed(int32_t str_ptr, int32_t len, int32_t x,
                                   int32_t y, int32_t em_px,
                                   int32_t angle_bam16, int32_t color,
                                   int32_t tracking_q8, int32_t word_q8,
                                   int32_t align, int32_t flags) {
  const char *s;
  lk_text_style_t st;
  if (g_core == 0)
    return 0;
  s = lk_wasm_text_wire_string(str_ptr, len, color);
  if (s == 0)
    return 0;
  if (lk_wasm_text_style_from_scalars(tracking_q8, word_q8, align, flags,
                                      &st) == 0)
    return 0;
  return lk_text_draw_shadowed(
      g_core, (int)x, (int)y, s, (int)len, (int)em_px,
      (uint16_t)((uint32_t)angle_bam16 & 0xFFFFu), (uint8_t)color, &st,
      &g_text_shadow);
}

/* The HOME ring labels' shadow (the core's ring_shadow), same seven
 * scalars and the same refusals. It writes the painter's own record — not a
 * bridge copy — so the ring and this wire cannot disagree, and the next frame
 * the device draws carries the shadow. Default OFF (an all-zero record), which
 * is why every committed polar golden is byte-identical. */
int32_t lk_wasm_radial_shadow(int32_t enable, int32_t angle_bam16,
                              int32_t distance_q8, int32_t blur_q8,
                              int32_t grow_q8, int32_t opacity,
                              int32_t colour) {
  if (g_core == 0)
    return -1;
  /* The ring's label shadow lives on the core now (ring_shadow), not on a
   * nautilus context: same record, same refusals, one owner. */
  if (lk_wasm_shadow_from_scalars(enable, angle_bam16, distance_q8, blur_q8,
                                  grow_q8, opacity, colour,
                                  &g_core->ring_shadow) != 0)
    return -1;
  return 0;
}

/* The radial shadow's readback, same field indices as
 * lk_wasm_text_shadow_get (they are one struct), -1 before init or for an
 * unknown field. */
int32_t lk_wasm_radial_shadow_get(int32_t field) {
  if (g_core == 0)
    return -1;
  return lk_wasm_shadow_field(&g_core->ring_shadow, field);
}

/* ── THE STATE CHANNEL (leafos_core.h, src/state.c) ──────────────────────
 *
 * A sketch has its own linear memory, so it cannot read the core's arena: the
 * two lanes are EXPOSED here and copied by the host (tools/sketch-host.mjs
 * lk_wasm_state_read), exactly as the sketch segment is. Nothing is decoded or
 * re-derived — the core built the bytes in the tick.
 *
 * `lk_wasm_state_len` is what is PRESENT in this tick, core lane first; the
 * shell's lane joins it only after lk_wasm_state_host below, and the next tick
 * takes it away again. `lk_wasm_state_core_len` is the documented TAIL OFFSET
 * (the core lane's own bytes), and it is also the boundary the shell's door
 * cannot cross, which is what makes it impossible for a host to overwrite the
 * core half. */
#if defined(__wasm__) || defined(__wasm32__)
uint32_t lk_wasm_state_ptr(void) {
  uint8_t *buf;

  if (g_core == 0)
    return 0;
  buf = lk_state_mem(g_core);
  if (buf == 0)
    return 0;
  /* Arena-carved, so this is a linear-memory offset the host adds to its
   * view — the same answer lk_wasm_frame gives for the framebuffer. */
  return (uint32_t)(uintptr_t)buf;
}
#endif

int32_t lk_wasm_state_len(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_state_len(g_core);
}

int32_t lk_wasm_state_core_len(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_state_core_len(g_core);
}

/* A lane's bytes at `at`, or 0 when the bytes there are not a whole lane for
 * `op`. The region is the bound; a header whose payload overruns it is absent. */
static size_t lane_bytes(const uint8_t *buf, size_t at, size_t cap, uint8_t op) {
  size_t n;

  if (buf == 0 || at + 2u > cap || buf[at] != (uint8_t)op)
    return 0u;
  n = (size_t)buf[at + 1u];
  return 2u + n <= cap - at ? 2u + n : 0u;
}

/* The lane copy's DESTINATION. In the module `ptr` is a guest linear-memory
 * offset; natively a host pointer is not a u32, so `ptr` is an offset into
 * the bridge's own (ptr, len) scratch — the region lk_wasm_data_write hands
 * out — and the same bounds rule applies. */
static uint8_t *state_read_bytes(uint32_t ptr, int32_t len) {
#if defined(__wasm__) || defined(__wasm32__)
  (void)len;
  return (uint8_t *)wire_bytes(ptr);
#else
  return region_bytes(g_sketch_scratch, LK_WASM_SKETCH_SCRATCH_BYTES, ptr,
                      len);
#endif
}

/* LANE-SELECTIVE COPY (leafos_wasm.h): either the core/host prefix or the
 * motion lane alone. Both views are whole lanes, never a decoded field. The
 * two accepted masks are the only shapes the generated reader can walk; any
 * other mask is a named refusal, not a partial copy. */
int32_t lk_wasm_state_read_lane(uint32_t ptr, int32_t cap, int32_t lane_mask) {
  const uint8_t *src;
  uint8_t *dst;
  size_t core_len;
  size_t host_len;
  size_t at = 0u;
  size_t need;
  size_t i;

  if (g_core == 0)
    return 0;
  if (lane_mask != (int32_t)(LK_WASM_STATE_LANE_CORE | LK_WASM_STATE_LANE_HOST) &&
      lane_mask != (int32_t)LK_WASM_STATE_LANE_MOTION)
    return -1;
  src = lk_state_mem(g_core);
  core_len = lk_state_core_len(g_core);
  if (src == 0 || core_len == 0u)
    return 0;
  host_len = lane_bytes(src, core_len, (size_t)LK_STATE_ARENA_BYTES,
                        (uint8_t)GFX_OP_STATE_HOST);
  if (lane_mask == (int32_t)LK_WASM_STATE_LANE_MOTION) {
    at = core_len + host_len;
    need = lane_bytes(src, at, (size_t)LK_STATE_ARENA_BYTES,
                      (uint8_t)GFX_OP_MOTION_STATE);
  } else {
    need = core_len + host_len;
  }
  if (need == 0u)
    return 0;
  if (cap < 0 || (size_t)cap < need)
    return -(int32_t)(need + 1u);
  dst = state_read_bytes(ptr, (int32_t)need);
  if (dst == 0)
    return -1;
  for (i = 0u; i < need; i++)
    dst[i] = src[at + i];
  return (int32_t)need;
}

/* THE SHELL'S APPEND. `ptr` is an offset into linear memory holding the shell's
 * state_host TLV record (the pin's payload only — no opcode, no length byte:
 * this writes both), and the record lands at the core lane's tail. Returns the
 * total present length, or LK_STATE_* by name:
 *
 *   LK_STATE_REFUSED   no core, no core lane, or a `ptr` INSIDE the channel
 *   LK_STATE_MALFORMED the bytes are not a well-formed (id, width, value) walk
 *   LK_STATE_FULL      255 B cap or the region, refused rather than truncated
 *
 * A record that already landed is replaced, not appended twice, because the
 * lane's own length byte says where it ends. State-only: no tick, no draw. */
int32_t lk_wasm_state_host(uint32_t ptr, int32_t len) {
  const uint8_t *src = wire_bytes(ptr);
  uintptr_t at;
  uintptr_t base;
  int rc;

  if (g_core == 0 || len < 0)
    return LK_STATE_REFUSED;
  if (len != 0 && (ptr == 0u || src == 0))
    return LK_STATE_REFUSED;
  at = (uintptr_t)src;
  base = (uintptr_t)lk_state_mem(g_core);
  /* The source may not overlap the channel it is copied into: a shell that
   * staged its record at the tail could otherwise write over the core half
   * with its own copy, which is the one thing this lane split exists to make
   * impossible. */
  if (len != 0 && at + (uintptr_t)len > base && at < base + LK_STATE_ARENA_BYTES)
    return LK_STATE_REFUSED;
  rc = lk_state_host_append(g_core, src, (size_t)len);
  if (rc != LK_STATE_OK)
    return (int32_t)rc;
  return (int32_t)lk_state_len(g_core);
}

/* ── THE TRANSPORT VERBS (leafos_core.h, src/pack.c, src/playback.c) ─────
 *
 * A page could not step a track, read the queue's cursor or take the user's
 * scrub without synthesising a pointer tap with no address — which the core
 * routes by SCREEN, so it was correct on PLAYING and refused everywhere else.
 * These are the same verbs the gesture path calls, named; none of them writes
 * state the core does not already own, and none draws. */
int32_t lk_wasm_queue_count(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)lk_queue_count(g_core);
}

/* -1 = the entry under a cursor that is not on one (an empty queue). */
int32_t lk_wasm_queue_index(void) {
  if (g_core == 0)
    return -1;
  return (int32_t)lk_queue_index(g_core);
}

int32_t lk_wasm_queue_track(void) {
  if (g_core == 0)
    return -1;
  return (int32_t)lk_queue_track(g_core);
}

int32_t lk_wasm_queue_release(void) {
  if (g_core == 0)
    return -1;
  return (int32_t)lk_queue_release(g_core);
}

/* 0 when the entry moved, -1 when it could not (a refusal is already armed: the
 * entry that was playing keeps playing). */
int32_t lk_wasm_queue_next(void) {
  if (g_core == 0)
    return -1;
  /* The transport STEP, not the bare queue cursor: a one-track release must
   * walk the catalogue exactly as a TAP does, and the refusal, flash, scrub
   * and timeline reset belong to the same state machine. */
  return (int32_t)lk_pb_step(g_core, 1);
}

int32_t lk_wasm_queue_prev(void) {
  if (g_core == 0)
    return -1;
  return (int32_t)lk_pb_step(g_core, -1);
}

int32_t lk_wasm_queue_repeat(void) {
  if (g_core == 0)
    return LK_QUEUE_REPEAT_OFF;
  return (int32_t)lk_queue_repeat(g_core);
}

/* An out-of-range mode is IGNORED by the core (the mode is kept), so a host
 * reads back what it got rather than what it asked for. */
void lk_wasm_queue_set_repeat(int32_t mode) {
  if (g_core == 0)
    return;
  lk_queue_set_repeat(g_core, (int)mode);
}

/* 1 while the rewind / fast-forward hold owns the PLAYING centre, 0 otherwise. */
int32_t lk_wasm_playing_scrub(void) {
  if (g_core == 0)
    return 0;
  return (int32_t)(lk_playing_scrub(g_core) != 0 ? 1 : 0);
}

/* THE USER'S SCRUB, TAKEN: 0..255 while the pending seek is EXACTLY ONCE, and
 * -1 when nothing is pending. 255 is a real seek value, so the sentinel is -1
 * and it is checked BEFORE the seek is formed — a host that stopped reading
 * this would leave the panel's own scrub unplayed, never replay it. */
int32_t lk_wasm_seek_take(void) {
  if (g_core == 0)
    return -1;
  return (int32_t)lk_seek_take(g_core);
}

/* PLAY / PAUSE with no address to tap. The legacy wire reaches this verb on
 * the page that declares a transport (LK_CAP_TRANSPORT, PLAYING alone), so an
 * addressless tap on any other screen is REFUSED. A
 * sketch that owns the transport must be able to toggle wherever it is; this
 * calls the transport's own flip and answers the state it left behind (1
 * playing, 0 paused, -1 before init). The flash the tap path adds is the input
 * path's feedback, not a fact: this changes the fact. */
int32_t lk_wasm_toggle_play(void) {
  if (g_core == 0)
    return -1;
  lk_pb_toggle(g_core);
  return (int32_t)(lk_playing(g_core) != 0 ? 1 : 0);
}

/* ── NATIVE COPY-OUT (leafos_wasm.h, "NATIVE COPY-OUT: THE REGIONS") ──────
 *
 * The module hands a byte region to its host as an OFFSET, because there a
 * pointer is a 32-bit offset into linear memory. Natively that round trip is
 * the bug this build exists to catch: `(uint32_t)(uintptr_t)p` is not a shorter
 * address, it is a different one, so the offset doors are not compiled there
 * (see each one) and these two answer the same regions by ADDRESS. One table,
 * so a region cannot be named twice with two lengths — the length here is the
 * one the door would have answered (`lk_wasm_frame_len` and friends). */
#if !defined(__wasm__) && !defined(__wasm32__)
const uint8_t *lk_wasm_data(int32_t region, int32_t *len) {
  const uint8_t *bytes = 0;
  size_t n = 0u;

  if (len != 0)
    *len = 0;
  if (g_core == 0)
    return 0;
  switch (region) {
  case LK_WASM_DATA_FRAME:
    bytes = lk_frame(g_core);
    n = (size_t)LK_WASM_FRAME_BYTES;
    break;
  case LK_WASM_DATA_WORK:
    bytes = g_core->cc.work;
    n = (size_t)LK_WASM_WORK_BYTES;
    break;
  case LK_WASM_DATA_SKETCH:
    bytes = lk_sketch_frame(g_core, &n);
    break;
  case LK_WASM_DATA_RUNS:
    bytes = (const uint8_t *)(const void *)lk_text_runs(g_core);
    n = (size_t)lk_text_run_count(g_core) * sizeof(lk_glyph_run_t);
    break;
  case LK_WASM_DATA_STATE:
    bytes = lk_state_mem(g_core);
    if (bytes != 0)
      n = (size_t)lk_state_len(g_core);
    break;
  case LK_WASM_DATA_LIST_TEXT:
    bytes = g_list_text;
    n = sizeof(g_list_text);
    break;
  case LK_WASM_DATA_PACK_TITLE:
    bytes = g_pack_title;
    n = sizeof(g_pack_title);
    break;
  case LK_WASM_DATA_REASON_TEXT:
    n = (size_t)reason_text_copy();
    bytes = (const uint8_t *)g_reason_buf;
    break;
  default:
    /* A WRITE-only scratch (blob, user, scratch, capture): lk_wasm_data_write
     * names it, and a reader that wants the transport's bytes gets nothing
     * rather than a stale session's copy. */
    return 0;
  }
  if (bytes == 0)
    return 0;
  if (len != 0)
    *len = (int32_t)n;
  return bytes;
}

uint8_t *lk_wasm_data_write(int32_t region, int32_t *len) {
  uint8_t *bytes;
  size_t n;

  if (len != 0)
    *len = 0;
  switch (region) {
  case LK_WASM_DATA_BLOB:
    bytes = g_blob;
    n = sizeof(g_blob);
    break;
  case LK_WASM_DATA_USER:
    bytes = g_user;
    n = sizeof(g_user);
    break;
  case LK_WASM_DATA_SCRATCH:
    bytes = g_sketch_scratch;
    n = sizeof(g_sketch_scratch);
    break;
  case LK_WASM_DATA_CAPTURE:
    bytes = g_sketch_capture;
    n = sizeof(g_sketch_capture);
    break;
  default:
    /* Everything else is filled by the core (or belongs to it) and is a READ:
     * a caller that wants those bytes does not stage them. */
    return 0;
  }
  if (len != 0)
    *len = (int32_t)n;
  return bytes;
}
#endif
