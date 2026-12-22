/* leafos_wasm.h — the freestanding wasm bridge surface (LEAFOS S3).
 *
 * Contract: docs/LEAFOS.md slice S3. The bridge owns NO behaviour: it is a
 * thin adapter over the FROZEN S2 core API (lk_init arena-carved, lk_tick
 * exactly-one-tick, lk_event incl LK_EV_SWIPE_FLICK and LK_EV_WHEEL_POS,
 * lk_save / lk_load; out: lk_frame 57600 B RGB222, lk_frame_hash FNV-1a,
 * lk_cost via lk_cost_get, lk_frame_stats, c_quantize_frame through lk_draw /
 * scene_color_render), plus the wheel's four state entries at the bottom.
 * The S1b colour path and the S2 core are read-only inputs — this header
 * and its .c declare nothing they define.
 *
 * Constraints (LEAFOS §3 D2/D3): integer-only, no allocation after the
 * static arena is carved at first init, and no RNG of its own.
 * The export list is minimal on purpose: tick / input in, framebuffer /
 * cost out. Colour-scene + save/load entries exist for the wasm gates —
 * release determinism (tests/release/leafos-wasm.test.mjs) and the
 * path-filtered artefact lane — not for the /kin panel path.
 *
 * Memory model: one static arena (LK_CORE_ARENA_BYTES) carved by lk_init;
 * the colour scenes render into the SAME core work/fb buffers (a full
 * lk_draw on the next tick restores them — the frame is fully redrawn
 * every tick, so sharing is exact). The save blob lives in a 64-byte
 * static scratch the host copies through lk_wasm_blob().
 */
#ifndef LEAFOS_WASM_H
#define LEAFOS_WASM_H

#include <stddef.h>
#include <stdint.h>
#include "leafos_abi.generated.h"

/* Default visibility under the toolchain's -fvisibility=hidden: only
 * these entry points leave the module (the minimal export list). */
#if defined(__wasm__) || defined(__wasm32__)
#define LK_WASM_EXPORT __attribute__((visibility("default")))
#else
#define LK_WASM_EXPORT
#endif

/* RGB222 frame geometry (gyrfalcon/include/gyrfalcon_color.h). */
#define LK_WASM_FRAME_BYTES 57600
/* Pre-dither working buffer: 240x240 RGB888 triplets. The emulator renders
 * THIS (what the OS means); the Bayer dither in `fb` exists only for the
 * physical panel, where the dots blend at 1.2 inches. */
#define LK_WASM_WORK_BYTES 172800
#define LK_WASM_FRAME_W 240
#define LK_WASM_FRAME_H 240
/* Save-blob scratch capacity (the LK01 blob is 46 bytes; 64 is headroom). */
#define LK_WASM_BLOB_BYTES 64
/* Pending-input depth: lk_tick drains at most LK_EV_MAX (16) per tick and
 * sets the sticky overflow flag past it — the bridge holds more so the
 * core, not the bridge, owns the drop decision. */
#define LK_WASM_PENDING_MAX 32
/* Longest string lk_wasm_text_layout accepts, in bytes (the core caps RUNS at
 * LK_TEXT_MAX_RUNS; this caps the input a bad host can point the decoder at,
 * by policy, the way lk_wasm_cover_bind caps row count). */
#define LK_WASM_TEXT_MAX_LEN 1024

#ifdef __cplusplus
extern "C" {
#endif

/* ── ONE CORE PER PROCESS: WHOSE CORE THE DOORS DRAW INTO ─────────────────
 *
 * The doors below answer for ONE core, held in one static. Two paths bind it:
 * lk_wasm_init carves the module's own arena, and lk_wasm_attach binds a
 * CALLER's core so the same clamping, the same scratch and the same session
 * records serve a core this module does not own (the device's wire-v4 creative
 * guest, the website's native build). A native build does not compile init at
 * all: its 307,712 B arena has no business in a caller's address space.
 *
 * Both paths reach ONE binder and ONE slot, and a second binding is REFUSED BY
 * NAME — LK_WASM_BIND_BY_INIT or LK_WASM_BIND_BY_ATTACH, with the words
 * lk_wasm_bind_reason returns — because every door writes g_core, the scratch
 * and the session records, and AGENTS.md §2's determinism claim is per-core.
 * Two cores behind one set of doors is refused, not shared. lk_wasm_bound says
 * WHICH path holds the slot, so a refusal can name what to release.
 * Re-init is the one allowed rebind: it binds the SAME arena, so it is one
 * core behind one binding, which is what lk_wasm_init documents.
 *
 * lk_wasm_detach releases the slot, and every door then answers the way it
 * answers before a bind — a named refusal, never a dereference — so a caller
 * that recycles its core's memory cannot be read through a stale pointer.
 * Detach does not touch the core (it is the caller's) and does not unbind the
 * bytes a door was handed (lk_cover_bind and friends store the caller's
 * pointer, not a copy, so their lifetime is the caller's too).
 *
 * Neither entry carries LK_WASM_EXPORT and neither is in LEAFOS_WASM_EXPORTS:
 * the module's published surface is frozen, and this is a C-side seam. */
/* The core, by TAG: leafos_core.h defines the same type, and this header stays
 * a wire header rather than including it. */
struct lk_core;

typedef enum {
  LK_WASM_BIND_OK = 0,    /* the core is bound; the doors answer for it    */
  LK_WASM_BIND_NO_CORE,   /* the binder was handed no core                */
  LK_WASM_BIND_BY_ATTACH, /* refused: lk_wasm_attach already holds the slot */
  LK_WASM_BIND_BY_INIT,   /* refused: lk_wasm_init already holds it       */
  LK_WASM_BIND_BAD_OWNER  /* refused: not a binder this build knows       */
} lk_wasm_bind_status;

/* Who holds the slot. INIT is the module's own arena; ATTACH is a caller's
 * core; NONE is "no core" — every door refuses. */
typedef enum {
  LK_WASM_OWNER_NONE = 0,
  LK_WASM_OWNER_INIT,
  LK_WASM_OWNER_ATTACH
} lk_wasm_owner;

/* Bind a caller's core. Returns LK_WASM_BIND_OK, or the refusal by name. */
int32_t lk_wasm_attach(struct lk_core *c);

/* Release the binding. Returns 1 when one was released, 0 when none was bound.
 * After it every door refuses until the next bind. */
int32_t lk_wasm_detach(void);

/* Which path holds the slot (lk_wasm_owner), 0 when none does. */
int32_t lk_wasm_bound(void);

/* THE BINDER. lk_wasm_init and lk_wasm_attach are two callers of it, and it is
 * the one place the one-slot rule is stated. It is also how a native test
 * drives the INIT half of that rule, because init's arena is wasm-only: the
 * call is the same function with the same owner tag, not a simulation. */
int32_t lk_wasm_bind(struct lk_core *c, int32_t owner);

/* The words for a lk_wasm_bind_status, so a host log and a test name the same
 * refusal with the same string. Unknown codes answer "". */
const char *lk_wasm_bind_reason(int32_t status);

/* ── THE HANDSHAKE: ONE NUMBER, AND WHAT IT COUNTS ─────────────────────────
 *
 * A guest that draws into a caller's core and the core itself must agree on
 * the door surface BEFORE the first call: a guest built against one door table
 * calling into a core that publishes another would fail at a call, not at a
 * bind, and the failure would be a wrong picture rather than a refusal.
 * LK_WASM_ABI carries the handshake version in its high half and the door
 * COUNT (imports + host helpers, tools/sketch-api.json) in its low half, so a
 * door added or removed moves the number by arithmetic rather than by memory.
 * A guest answers the same number from as/entry.ts abi(); lk_wasm_abi() is the
 * core's half. The number itself is generated into leafos_abi.generated.h from
 * tools/sketch-api.json, never typed by hand here or in the guest.
 *
 * NOT LK_WASM_EXPORT and not in LEAFOS_WASM_EXPORTS: the module's published
 * surface is frozen, and this is the seam a caller-core build links against,
 * like lk_wasm_attach. tests/test_core.c checks the generated number beside
 * sizeof(lk_core): a layout or door-table change bumps it in the same commit
 * or that row is red. */

/* The handshake number. No state and no core, so it answers before a bind and
 * after a detach — which is when a host has to decide whether to bind. */
int32_t lk_wasm_abi(void);

/* ── NATIVE COPY-OUT: THE REGIONS, BY ADDRESS ──────────────────────────────
 *
 * Every byte region a door hands out has two readers. In the module a pointer
 * IS a 32-bit offset into linear memory, so the doors below answer offsets
 * (lk_wasm_frame, lk_wasm_blob, lk_wasm_state_ptr, …). A native build has no
 * linear memory and no single 32-bit address space: a host pointer truncated
 * to uint32_t is not a shorter address, it is a different one, so those doors
 * are not compiled there (the 64-bit host build is what catches it) and these
 * two accessors answer the SAME regions by address instead, with the length
 * the door would have named. `len` is written 0 on every refusal and may be
 * NULL; an unknown region, or an unbound core for a core region, answers NULL.
 *
 * WRITE answers only the transport scratches (the ones a caller stages bytes
 * into before a door reads them); the READ regions belong to the core.
 *
 * A (ptr, len) door is unaffected: natively its offset is measured from the
 * region the door names — the base these accessors return — so the same bounds
 * rule rejects anything that would leave the region, in both builds. */
typedef enum {
  LK_WASM_DATA_FRAME = 0,  /* the 57,600 B RGB222 framebuffer          */
  LK_WASM_DATA_WORK,       /* the 172,800 B pre-dither RGB888 buffer   */
  LK_WASM_DATA_SKETCH,     /* the last CLOSED sketch segment           */
  LK_WASM_DATA_RUNS,       /* the glyph-run array (14 B per run)       */
  LK_WASM_DATA_STATE,      /* the state channel (core lane first)      */
  LK_WASM_DATA_LIST_TEXT,  /* the list screens' label/stamp scratch    */
  LK_WASM_DATA_PACK_TITLE, /* the last folded release title            */
  LK_WASM_DATA_REASON_TEXT,/* the active refusal's words               */
  LK_WASM_DATA_BLOB,       /* the LK01 settings scratch                */
  LK_WASM_DATA_USER,       /* the LU01 user-image scratch              */
  LK_WASM_DATA_SCRATCH,    /* the sketch blob scratch                  */
  LK_WASM_DATA_CAPTURE,    /* the capture recorder's scratch           */
  LK_WASM_DATA_COUNT
} lk_wasm_data_kind;

#if !defined(__wasm__) && !defined(__wasm32__)
const uint8_t *lk_wasm_data(int32_t region, int32_t *len);
uint8_t *lk_wasm_data_write(int32_t region, int32_t *len);
#endif

/* Carve the static arena and init the core on the kin-base profile.
 * Returns 1 on success, 0 when the arena is short (never: the static
 * arena is exactly LK_CORE_ARENA_BYTES). Re-inits cleanly (parity gate
 * re-inits per scene; the panel path inits once) — and a native build has no
 * arena, so it does not compile this: bind a caller's core with
 * lk_wasm_attach instead. */
#if defined(__wasm__) || defined(__wasm32__)
LK_WASM_EXPORT int32_t lk_wasm_init(void);
#endif

/* Queue one input event for the NEXT tick (type/a/b/c are the lk_event
 * fields verbatim; SWIPE with c == LK_EV_SWIPE_FLICK rides through —
 * the core treats flick as a swipe by design). Past LK_WASM_PENDING_MAX
 * the event is dropped and the core's sticky overflow is set on tick. */
LK_WASM_EXPORT void lk_wasm_event(int32_t type, int32_t a, int32_t b,
                                  int32_t c);

/* Exactly one logical tick over the queued events (none queued => the
 * idle tick). Always redraws and re-costs, like lk_tick. */
LK_WASM_EXPORT void lk_wasm_tick(void);

/* Frame out: byte offset (into linear memory) of the 57600-byte RGB222
 * framebuffer, and its length. The pointer is stable across ticks (the
 * buffers are arena-carved once). */
LK_WASM_EXPORT uint32_t lk_wasm_frame(void);
LK_WASM_EXPORT int32_t lk_wasm_frame_len(void);
LK_WASM_EXPORT uint32_t lk_wasm_work(void);
LK_WASM_EXPORT int32_t lk_wasm_work_len(void);

/* Sketch segment out: the OPS a frame drew, through the same door as the two
 * pixel readers above. lk_sketch_frame (include/leafos/leafos_sketch.h) already
 * answers the bytes of the last CLOSED segment, and these three hand that
 * answer to a host: a byte offset into linear memory, its length, and the
 * segment's own sequence number. Nothing is copied, decoded or re-derived
 * here — the core's buffer is the mirror, and this is only the door.
 *
 * THE BUFFER IS THE CORE'S AND STAYS VALID ONLY UNTIL THE NEXT VERB: the verbs
 * reopen the same buffer at byte 0, so a host that must keep the segment
 * copies it — and reads the sequence before and after the copy, because the
 * sequence advances on every reopen and a pair that differs is a TORN copy,
 * not a segment. That is the whole reason the third entry exists.
 *
 * Before lk_wasm_init, and before any segment has been closed with content in
 * it, all three answer "nothing": 0, 0 and -1. The sequence answers -1 rather
 * than 0 because 0 is a real segment (the first one). */
LK_WASM_EXPORT uint32_t lk_wasm_sketch(void);
LK_WASM_EXPORT int32_t lk_wasm_sketch_len(void);
LK_WASM_EXPORT int32_t lk_wasm_sketch_seq(void);

/* Scalar sketch IN (the import spike): i32-only doors onto the SAME verbs in
 * leafos_sketch.h, for a guest whose only host calls are these three imports.
 * No struct or pointer crosses the ABI — the bridge clamps each i32 to the
 * wire's u8 / i16 / u16 field. Each returns GFX_OP_OK (0), or GFX_OP_BAD_ARG
 * before lk_wasm_init; the frame the calls drew is read back above. */
LK_WASM_EXPORT int32_t lk_wasm_fill(int32_t r, int32_t g, int32_t b,
                                    int32_t a);
LK_WASM_EXPORT int32_t lk_wasm_box(int32_t x, int32_t y, int32_t w,
                                   int32_t h);
LK_WASM_EXPORT int32_t lk_wasm_sketch_flush(void);

/* ── THE SHIPPED SCALAR SKETCH IMPORT SURFACE ──────────────────────────────
 * Every entry below is i32 in / i32 out (one u32 pointer or colour word where
 * the payload needs it) and calls the SAME leafos_sketch.h verb. Nothing here
 * owns style, mode, colour conversion or a writer: the core's sketch region
 * is the only p5 state. The bridge clamps i32 to the wire's u8/i16/u16 before
 * the call, so a second narrowing rule never appears in a guest.
 *
 * Blob verbs take (ptr, len) naming the CORE SCRATCH below, never a guest
 * address: the Node host copies the guest bytes there first. The same scratch
 * takes the capture door that reopens the stream at seq 0 for a frame. Shape
 * accumulation uses its own fixed region, so a half-emitted polygon cannot
 * overwrite a text run still sitting in the scratch.
 */
LK_WASM_EXPORT uint32_t lk_wasm_sketch_scratch_ptr(void);
LK_WASM_EXPORT int32_t lk_wasm_sketch_scratch_cap(void);
LK_WASM_EXPORT int32_t lk_wasm_sketch_capture_set(uint32_t ptr, int32_t len);
/* The recorder has its OWN buffer, not the blob scratch: a resourceChunk that
 * stages 6 bytes there would otherwise overwrite the first segment's header.
 * Readback covers every [u16 length][wire frame] record, not just the last
 * segment; a sticky overflow refuses a partial copy. */
LK_WASM_EXPORT uint32_t lk_wasm_sketch_capture_ptr(void);
LK_WASM_EXPORT int32_t lk_wasm_sketch_capture_cap(void);
LK_WASM_EXPORT int32_t lk_wasm_sketch_capture_len(void);
LK_WASM_EXPORT int32_t lk_wasm_sketch_capture_overflow(void);

/* Style setters are state-only; color returns packed RGBA (r | g<<8 | b<<16 |
 * a<<24) after the core's HSB/HSL conversion. push/pop save the same style
 * the pen saves, so no guest-side diff stack can disagree with the wire. */
LK_WASM_EXPORT uint32_t lk_wasm_sketch_color(int32_t r, int32_t g, int32_t b,
                                             int32_t a);
/* The ONE 18-field v6 style state door. Its record is the pinned table's
 * `style` row; push/pop and frame unwind restore it in the core, never in a
 * guest-side mirror. */
LK_WASM_EXPORT int32_t lk_wasm_style(int32_t mask, int32_t fill_r,
                                     int32_t fill_g, int32_t fill_b,
                                     int32_t fill_a, int32_t stroke_r,
                                     int32_t stroke_g, int32_t stroke_b,
                                     int32_t stroke_a, int32_t text_r,
                                     int32_t text_g, int32_t text_b,
                                     int32_t text_a, int32_t stroke_weight,
                                     int32_t text_stroke_weight, int32_t cap,
                                     int32_t join, int32_t blend);
LK_WASM_EXPORT int32_t lk_wasm_rect_mode(int32_t mode);
LK_WASM_EXPORT int32_t lk_wasm_ellipse_mode(int32_t mode);
LK_WASM_EXPORT int32_t lk_wasm_image_mode(int32_t mode);
LK_WASM_EXPORT int32_t lk_wasm_colour_mode(int32_t mode);
LK_WASM_EXPORT int32_t lk_wasm_text_font(int32_t font);
LK_WASM_EXPORT int32_t lk_wasm_text_size(int32_t size);
LK_WASM_EXPORT int32_t lk_wasm_text_align(int32_t align);
LK_WASM_EXPORT int32_t lk_wasm_text_slot(int32_t slot);
LK_WASM_EXPORT int32_t lk_wasm_tint(int32_t r, int32_t g, int32_t b,
                                    int32_t a);
/* State doors into the current sketch frame. blend_mode is canvas state
 * scoped by push/pop; pen_alpha is the ONE shared pen alpha; pen_rgb888's
 * `which` is LK_PEN_INK_FILL/STROKE; stroke_style's blend is per-stroke and
 * affects ring/arc only. A refusal is GFX_OP_BAD_ARG, never a pixel. */
LK_WASM_EXPORT int32_t lk_wasm_push(void);
LK_WASM_EXPORT int32_t lk_wasm_pop(void);
/* The v8 transform state pair. The blob door reads EXACTLY 36 bytes (nine
 * Q16 words, row-major, third row {0,0,ONE}) from the bridge's own scratch;
 * the scalar door clears it. No float and no allocation in the core. */
LK_WASM_EXPORT int32_t lk_wasm_transform(uint32_t ptr, int32_t len);
LK_WASM_EXPORT int32_t lk_wasm_transform_reset(void);

/* Pen verbs. The byte-exact RGBA verbs carry their ink; line/point/outline
 * use the wire's own exact-ink ops, not a lossy RGB565 mirror. */
LK_WASM_EXPORT int32_t lk_wasm_no_fill(void);
LK_WASM_EXPORT int32_t lk_wasm_stroke(int32_t r, int32_t g, int32_t b,
                                      int32_t a, int32_t weight);
LK_WASM_EXPORT int32_t lk_wasm_no_stroke(void);
LK_WASM_EXPORT int32_t lk_wasm_ring(int32_t cx, int32_t cy, int32_t r);
LK_WASM_EXPORT int32_t lk_wasm_arc(int32_t cx, int32_t cy, int32_t r,
                                   int32_t a0, int32_t a1);
LK_WASM_EXPORT int32_t lk_wasm_arc_p5(int32_t cx, int32_t cy, int32_t w,
                                      int32_t h, int32_t a0, int32_t a1);
LK_WASM_EXPORT int32_t lk_wasm_ellipse(int32_t cx, int32_t cy, int32_t rx,
                                       int32_t ry);
LK_WASM_EXPORT int32_t lk_wasm_circle_d(int32_t cx, int32_t cy, int32_t d);
/* p5-shaped aliases: the guest imports these names, so the device host must
 * find them as LK_WASM_EXPORT declarations, not just as bridge definitions. */
LK_WASM_EXPORT int32_t lk_wasm_fill_rect(int32_t x, int32_t y, int32_t w,
                                         int32_t h);
LK_WASM_EXPORT int32_t lk_wasm_circle(int32_t cx, int32_t cy, int32_t r);
LK_WASM_EXPORT int32_t lk_wasm_clear(int32_t r, int32_t g, int32_t b,
                                     int32_t a);
LK_WASM_EXPORT int32_t lk_wasm_image(int32_t res, int32_t x, int32_t y,
                                     int32_t w, int32_t h, int32_t angle,
                                     int32_t flags, int32_t dither,
                                     int32_t alpha);
LK_WASM_EXPORT int32_t lk_wasm_rect(int32_t x, int32_t y, int32_t w,
                                    int32_t h, int32_t radius);
LK_WASM_EXPORT int32_t lk_wasm_line(int32_t x0, int32_t y0, int32_t x1,
                                    int32_t y1);
LK_WASM_EXPORT int32_t lk_wasm_triangle(int32_t x0, int32_t y0,
                                        int32_t x1, int32_t y1,
                                        int32_t x2, int32_t y2);
LK_WASM_EXPORT int32_t lk_wasm_background(int32_t r, int32_t g, int32_t b,
                                          int32_t a);
LK_WASM_EXPORT int32_t lk_wasm_line_rgba(int32_t x0, int32_t y0,
                                         int32_t x1, int32_t y1,
                                         int32_t r, int32_t g, int32_t b,
                                         int32_t a);
LK_WASM_EXPORT int32_t lk_wasm_point(int32_t x, int32_t y,
                                     int32_t r, int32_t g, int32_t b,
                                     int32_t a);
LK_WASM_EXPORT int32_t lk_wasm_rect_outline(int32_t x, int32_t y,
                                            int32_t w, int32_t h,
                                            int32_t t);
LK_WASM_EXPORT int32_t lk_wasm_coverage(uint32_t ptr, int32_t len,
                                        int32_t x, int32_t y,
                                        int32_t w, int32_t h,
                                        int32_t stride, int32_t n,
                                        int32_t r, int32_t g,
                                        int32_t b, int32_t a);

/* Text, resources and shapes. Blob verbs name scratch bytes; the p5 text door
 * emits one v7 text op (true Q8 em, BAM16 angle, spacing and flags). It carries
 * an RGB565 word for RGB and a separate integer alpha 0..255 for the face;
 * alpha is validated, never clamped. Every other scalar has its own wire field
 * and is refused out of range, never clamped. */
LK_WASM_EXPORT int32_t lk_wasm_text_p5(uint32_t ptr, int32_t len,
                                       int32_t x, int32_t y, int32_t em_q8,
                                       int32_t n, int32_t angle_bam16,
                                       int32_t align, int32_t tracking_q8,
                                       int32_t word_q8, int32_t flags,
                                       uint32_t colour, int32_t alpha);
LK_WASM_EXPORT int32_t lk_wasm_font_face(uint32_t ptr, int32_t len,
                                         int32_t font, int32_t flags,
                                         int32_t weight, int32_t fallback);
LK_WASM_EXPORT int32_t lk_wasm_res_declare(int32_t res, int32_t kind,
                                           int32_t lod, int32_t w,
                                           int32_t h, int32_t fmt,
                                           uint32_t bytes);
LK_WASM_EXPORT int32_t lk_wasm_res_chunk(uint32_t ptr, int32_t len,
                                         int32_t res, uint32_t offset);
LK_WASM_EXPORT int32_t lk_wasm_res_commit(int32_t res, uint32_t crc32);
LK_WASM_EXPORT int32_t lk_wasm_res_evict(int32_t res);
LK_WASM_EXPORT int32_t lk_wasm_shape_begin(void);
LK_WASM_EXPORT int32_t lk_wasm_shape_vertex(int32_t x, int32_t y);
LK_WASM_EXPORT int32_t lk_wasm_shape_end(int32_t kind);

/* Image doors: sprite/image_scaled are the committed-resource verbs;
 * blit is the legacy exact-resource op the six capture-derived pages emit.
 * All three transport scalars only, and share the sketch's one writer. */
LK_WASM_EXPORT int32_t lk_wasm_sprite(int32_t res, int32_t x, int32_t y,
                                      int32_t w, int32_t h,
                                      int32_t angle, int32_t flags,
                                      int32_t dither, int32_t alpha);
LK_WASM_EXPORT int32_t lk_wasm_image_scaled(int32_t res, int32_t x,
                                            int32_t y, int32_t w,
                                            int32_t h, int32_t flags,
                                            int32_t dither, int32_t alpha);

/* Ops IN: replay a host-written AS segment stream through the ONE gyrfalcon
 * rasteriser. `ptr` is a byte offset into this module's linear memory and
 * `len` is the exact stream length; the framing is the same
 * [u16 segment length][wire frame] form lk_wasm_sketch exposes. A malformed
 * stream is refused before any pixel is drawn. Returns 0 on success, negative
 * on refusal. The replay writes cc.work, c_quantize_frame packs the panel and
 * lk_cost_fill refreshes the same stats lk_tick publishes — so the host reads
 * the result through lk_wasm_frame/lk_wasm_work/lk_wasm_hash_* exactly as it
 * does after a C draw. */
LK_WASM_EXPORT int32_t lk_wasm_replay_ops(uint32_t ptr, int32_t len);

/* FNV-1a of the current framebuffer, split for i32-only hosts. */
LK_WASM_EXPORT uint32_t lk_wasm_hash_lo(void);
LK_WASM_EXPORT uint32_t lk_wasm_hash_hi(void);

/* Cost + state out (core-tick values; after lk_wasm_color_scene the
 * line/byte/op/pixel getters report that scene's gfx stats instead and
 * the profile-derived getters return -1 — colour scenes carry no
 * lk_cost; the /kin panel path never reads cost in colour mode). */
LK_WASM_EXPORT int32_t lk_wasm_dirty_lines(void);
LK_WASM_EXPORT int32_t lk_wasm_panel_bytes(void);
LK_WASM_EXPORT int32_t lk_wasm_gfx_ops(void);
LK_WASM_EXPORT int32_t lk_wasm_touched_pixels(void);
LK_WASM_EXPORT int32_t lk_wasm_cycles(void);
LK_WASM_EXPORT int32_t lk_wasm_audio_margin(void);
LK_WASM_EXPORT int32_t lk_wasm_power(void);
LK_WASM_EXPORT int32_t lk_wasm_tick_index(void);
LK_WASM_EXPORT int32_t lk_wasm_playing(void);
LK_WASM_EXPORT int32_t lk_wasm_selection(void);
LK_WASM_EXPORT int32_t lk_wasm_screen(void);

/* Phase 3a navigation fact readback: one HIT or SCROLL fact per input event,
 * owned by the core (not a guest-side buffer). Fields, all i32 answers:
 *   0  sequence (u16, wraps)
 *   1  hit kind (0 none / 1 ring sector / 3 medallion)
 *   2  sector (0 when no sector was under the finger)
 *   3  action id (reserved, 0 for every pointer hit)
 *   4  zone (LK_NAV_ZONE_*)
 *   5  target (page id or LK_NAV_LINK_POP)
 *   6  hit angle, BAM16 (clock frame)
 *   7  scroll steps (signed, last rotate / wheel delta)
 *   8  scroll tick (u32 tick index that delta was recorded on)
 * An unknown field answers -1. Before lk_wasm_init every field answers 0.
 * The record is session state and never enters the 46-byte save blob. */
LK_WASM_EXPORT int32_t lk_wasm_nav_event(int32_t field);

/* Motion shim (nautilus/nt_motion.h): one pure Q16 sample. The guest owns the
 * tween's elapsed time; the core owns no extra state and this call changes
 * nothing. Curves: 0 linear, 1 smoothstep; unknown curves answer linear. */
LK_WASM_EXPORT int32_t lk_wasm_motion_ease(int32_t from_q16, int32_t to_q16,
                                            int32_t elapsed, int32_t duration,
                                            int32_t curve);

/* Phase B1 command doors. These WRITE the core's two-slot registry; there
 * are no read doors — a page reads motion and transition from the generated
 * state accessors. Every argument is an i32; durations are tick counts and
 * all Q16 values stay in the integer domain. */
LK_WASM_EXPORT int32_t lk_wasm_motion_to(int32_t slot, int32_t to_q16,
                                         int32_t duration_ticks, int32_t curve);
LK_WASM_EXPORT int32_t lk_wasm_motion_spring(int32_t slot, int32_t to_q16,
                                             int32_t duration_ticks,
                                             int32_t bounce_q16);
LK_WASM_EXPORT int32_t lk_wasm_motion_cancel(int32_t slot);

LK_WASM_EXPORT void lk_wasm_menu_polar(int32_t on);

/* ── State readback (v0.7.0): the read side of verbs that had no way back ──
 *
 * Every entry below is STATE ONLY: no render, no tick, no allocation, no
 * floating point — each one reads an integer the core is already holding and
 * hands it back. They exist because the dashboard is a CONSUMER of this
 * module, not a second implementation of it: a control with a setter and no
 * getter forces the page to mirror the value in TypeScript, and a mirror is
 * the drift class this release removes. None of them moves a frame byte, so
 * the native-vs-wasm parity gate and the colour goldens are unaffected; all
 * of them answer 0/-1 before lk_wasm_init rather than reading uninitialised
 * arena. */

/* The HOME pie menu switch (default ON): 0/1, and 0 before init. The write
 * side is lk_wasm_menu_polar above; without this the console's "radial home"
 * toggle had to remember its own value. */
LK_WASM_EXPORT int32_t lk_wasm_menu_polar_get(void);

/* The core's signed grid-step odometer (registry motion.pos_steps, the same
 * counter LK_EV_ROTATE and lk_wasm_wheel_pos feed). This is the ONE cursor:
 * a host that accumulates its own step count is showing a number the device
 * does not have. */
LK_WASM_EXPORT int32_t lk_wasm_motion_pos(void);

/* The sticky input-overflow flag: 1 when the last tick was handed more than
 * LK_EV_MAX (16) events, or a null array with nev > 0. An event refused by
 * the bridge's LK_WASM_PENDING_MAX queue sets the same condition: that
 * event never reaches the core's over-drain check, so only the bridge can
 * name its drop. The first-16-applied decision still belongs to the core
 * (src/tick.c), so this is the honest jank signal — a host guessing from its
 * own queue depth would be measuring itself. It stays set until
 * acknowledged:
 *
 * lk_wasm_overflow_clear() acknowledges BOTH conditions (it delegates
 * lk_overflow_clear) and is the only verb here with a side effect; it is
 * still state-only (stores, nothing rendered). */
LK_WASM_EXPORT int32_t lk_wasm_overflow(void);
LK_WASM_EXPORT void lk_wasm_overflow_clear(void);

/* The entry transition, one field by index:
 *   0 active   1 while a fade/rise/zoom sweep runs, 0 when settled
 *   1 kind     LK_TR_VISIBLE(0) / FADE(1) / RISE(2) / ZOOM(3)
 *   2 from     the screen id the sweep left
 *   3 to       the screen id the sweep is entering
 *   4 prog_q16 Q16.16 progress, 0..65536
 * -1 for an unknown field, and before init. "Screens AND transitions" is a
 * requested axis, and before this the only evidence a host had was a diff of
 * screen ids and frame hashes. LK_TR_VISIBLE is instant (active 0,
 * prog_q16 65536), so "kind set, active 0" is an instant change, not a
 * missing record. */
LK_WASM_EXPORT int32_t lk_wasm_transition(int32_t field);

/* Layer visibility: slot 0 gfx, 1 text, 2 menu, 3 ind (the four registry
 * rows, in draw order). Each layer body already early-outs on
 * `visible == 0` (src/layers.c), so these are the ONLY control that had no
 * code path at all: no event, no token, no screen asked for it.
 *
 * lk_wasm_layer_visible(slot, on) normalises `on` (nonzero -> 1) and writes
 * one int8; an unknown slot is a no-op (the table cannot grow). It draws
 * nothing — the NEXT tick renders differently, which is the point. Slots 1
 * (text) and 3 (ind) are still documented stubs in this build, so toggling
 * them changes no byte; that is the layer's state, not a missing feature of
 * this export.
 * lk_wasm_layer_visible_get(slot) returns 0/1, or -1 for an unknown slot or
 * before init, so a toggle needs no default table in the host's language. */
LK_WASM_EXPORT void lk_wasm_layer_visible(int32_t slot, int32_t on);
LK_WASM_EXPORT int32_t lk_wasm_layer_visible_get(int32_t slot);

/* Host-UI setters (S3 plumbing for the /kin rebuild): state-only writes,
 * never rendering — they touch no tick path and no existing scene's
 * frame bytes, so the native-vs-wasm parity gate is unaffected. Shape is
 * explicit per-token: greppable, hard to misuse, and needing no packing
 * convention across the JS boundary (a packed-RGBA setter would).
 *
 * Screen request: lk_wasm_screen_req(id) delegates to lk_screen_request
 * (screens.c), or to the pure lk_screen_sink when an AS guest is routing: the
 * guest owns history then, and the core only sets the displayed-screen fact.
 * Valid ids are 0..n_screens-1 (registry rows home 0,
 * browse 1, playing 2, playlist 3, history 4, settings 5; n_screens = 6
 * today, LK_MAX_SCREENS = 8 is capacity, not range). Returns 0 on success,
 * -1 when uninitialised
 * or out of range (core untouched — same-screen and out-of-range
 * requests never corrupt state, matching lk_screen_request's early-outs).
 *
 * Design tokens (registry lk_tokens row): each colour setter takes
 * channels in R, G, B, A order, each 0..255 (out-of-range values clamp);
 * alpha is stored verbatim — it is PRE-QUANTISED, the panel path has no
 * RGBA blends (LEAFOS.md §8 F3: alphas/blends are unrepresentable on the
 * 1-bit panel vocabulary). lk_wasm_token_dither(on) normalises nonzero
 * to 1 (dither on) and zero to 0 (dither off). All token setters return
 * void (like lk_wasm_menu_polar); when uninitialised they no-op. */
LK_WASM_EXPORT int32_t lk_wasm_screen_req(int32_t id);
LK_WASM_EXPORT void lk_wasm_token_fg(int32_t r, int32_t g, int32_t b,
                                      int32_t a);
LK_WASM_EXPORT void lk_wasm_token_bg(int32_t r, int32_t g, int32_t b,
                                      int32_t a);
LK_WASM_EXPORT void lk_wasm_token_ac(int32_t r, int32_t g, int32_t b,
                                      int32_t a);
LK_WASM_EXPORT void lk_wasm_token_dither(int32_t on);

/* Token readback (the read side of the three colour setters above, which are
 * write-only). One row per call, packed as `r << 24 | g << 16 | b << 8 | a`
 * with each channel 0..255 — one integer, no struct layout across the JS
 * boundary, and the same expression in C, wasm and TS.
 *   slot LK_TOKEN_TEXT (0, fg), LK_TOKEN_BASE (1, bg),
 *        LK_TOKEN_SELECTION (2, ac) — the three SYSTEM COLOURS
 *        (leafos_core.h), the same three names the Look page edits
 * Returns 0 for an unknown slot or before init. That is also what a row of
 * four zero channels returns, which is not a paintable token on this panel
 * (alpha is pre-quantised, LEAFOS.md §8 F3), so a caller that asked for a
 * known slot gets its own value back and nothing else.
 * lk_wasm_token_dither_get() returns the stored 0/1 (default 1). */
LK_WASM_EXPORT uint32_t lk_wasm_token_get(int32_t slot);
LK_WASM_EXPORT int32_t lk_wasm_token_dither_get(void);

/* CD face config (parity-gate entry for the CD scenes): arms op cd_disc
 * with (enable, per-tick BAM16 phase step, BAM16 light azimuth, u8 gain
 * with 128 = 1.0, op flags word, wear seed). State-only, like the token
 * setters: touches no tick path and no existing scene's frame bytes.
 * No-op before init. */
LK_WASM_EXPORT void lk_wasm_cd_config(int32_t enable, int32_t step_bam,
                                       int32_t light_bam, int32_t gain,
                                       int32_t flags, int32_t seed);

/* CD preset: applies one of the device's own motion tuples
 * (0 hover, 1 drift, 2 reverse, 3 showcase) -- rpm, eye rate, detune and the
 * phase lock that turns them into a per-tick step all live in the device.
 * The host asks for a preset BY ID on purpose: a host that recomputed the
 * step would be a second implementation of the lock, and the two would
 * drift (the ADR's "one contract, several implementations" defect).
 * gain is u8 (128 = 1.0), flags is the op word (order/wear/groove/lod),
 * seed is the per-disc wear seed. Unknown id: the core is untouched. */
LK_WASM_EXPORT void lk_wasm_cd_preset(int32_t preset, int32_t gain,
                                      int32_t flags, int32_t seed);

/* CD readback: the state the two verbs above left behind, one field by index.
 * They are write-only AND lossy by design (gain is clamped, flags/seed are
 * masked to 8 bits, a preset rewrites step/light), so a host that mirrored its
 * own inputs would render a face the device is not running — and a face that
 * is armed but hidden (every screen except PLAYING; the gate is in the layer,
 * src/layers.c) would look identical to a parked one.
 *   0 enable     0/1
 *   1 phase_bam  BAM16 rotation, low 16 bits (65536 = one turn)
 *   2 step_bam   per-tick advance, BAM16 (may be negative)
 *   3 light_bam  key-light azimuth, BAM16
 *   4 gain       u8, 128 = 1.0
 *   5 flags      the c_cd_disc op word (order/wear/groove/lod)
 *   6 seed       the per-disc wear seed, u8
 * -1 for an unknown field, and before init. DISPLAY ONLY for field 1: phase
 * is the driver's accumulated rotation, never a value a host recomputes and
 * re-sends (that would be a second phase-lock implementation, which the CD
 * ADR forbids). */
LK_WASM_EXPORT int32_t lk_wasm_cd_get(int32_t field);

/* Parity-gate entry: render colour scene `idx` (gyrfalcon
 * tests/scenes_color.c order: 0 chart64, 1 pal_blit, 2 text_color,
 * 3 gradients, 4 home) into the shared framebuffer. Returns 0 on
 * success, -1 for an out-of-range index (frame untouched). */
LK_WASM_EXPORT int32_t lk_wasm_color_scene(int32_t idx);

/* Save / load through the static blob scratch: lk_wasm_save snapshots
 * the core into the scratch and returns the bytes written (0 when the
 * scratch is short — never at 64 B); the host copies [blob, +len) out.
 * To restore, the host copies bytes back into [blob, +len) and calls
 * lk_wasm_load(len) (0 success, negative on corrupt — the core keeps
 * old state, same as lk_load). lk_wasm_blob is the scratch offset,
 * lk_wasm_blob_len its capacity. */
LK_WASM_EXPORT int32_t lk_wasm_save(void);
LK_WASM_EXPORT int32_t lk_wasm_load(int32_t len);
LK_WASM_EXPORT uint32_t lk_wasm_blob(void);
LK_WASM_EXPORT int32_t lk_wasm_blob_len(void);

/* Generic typed-settings doors (leafos_settings.h): `key` selects the row,
 * so a second setting costs a table row, not a new door. get returns the
 * clamped value (or a negative refusal on an unknown key / unbound core);
 * set returns 0 on success, LK_SETTING_PARAM (< 0) on a refusal and writes
 * nothing. A guest never passes a pointer or a struct across this seam. */
LK_WASM_EXPORT int32_t lk_wasm_setting_get(int32_t key);
LK_WASM_EXPORT int32_t lk_wasm_setting_set(int32_t key, int32_t value);

/* ── THE USER IMAGE (v0.15.0): LIKED, playlists, history ────────────────
 *
 * The 46-byte LK01 settings blob above is FROZEN and stays exactly as it is:
 * no like, no playlist and no session enters it. User state is a SECOND image
 * with its own magic, version, length and crc — `include/leafos/leafos_user.h`
 * owns the contract, the layout and every refusal, and it is 4814 bytes over a
 * caller buffer. This block is only the wire.
 *
 * TWO SCRATCHES, TWO IMAGES. `lk_wasm_blob()` names the 64-byte settings
 * scratch; `lk_wasm_user_blob()` names the 4814-byte user scratch. Neither is
 * an alias of the other and a host that persists both writes two slots.
 *
 * NO UI YET (a later stage): every entry here is state-only. Nothing draws,
 * nothing ticks, nothing allocates, and no frame golden moves because of it.
 *
 * u32 SEAM: an epoch or a catalog release id is u32 in the model and crosses
 * this ABI as a signed 32-bit BIT PATTERN (a wasm32 export cannot carry a u32),
 * exactly like `lk_wasm_playing_liked_mask`. A track number is a real count and
 * is REFUSED outside 0..65535 rather than truncated onto another track. */

/* The image's exact size in bytes (4814). A constant: every region is
 * fixed-capacity, so a host sizes its flash slot once. 0 before init. */
LK_WASM_EXPORT int32_t lk_wasm_user_size(void);

/* Snapshot the user image into the module's scratch; the host then copies
 * [lk_wasm_user_blob(), +n) out. Returns the bytes written (== the size) or a
 * NEGATIVE LK_USER_ERR_* code (leafos_user.h). 0 before init. */
LK_WASM_EXPORT int32_t lk_wasm_user_save(void);

/* Parse the scratch as a user image: 0, or a negative LK_USER_ERR_* — MAGIC,
 * VERSION, LENGTH or CRC — and a REFUSED load writes not one byte of core
 * state, so a page can try a candidate image and keep playing. */
LK_WASM_EXPORT int32_t lk_wasm_user_load(int32_t len);

/* Offset of the user-image scratch in linear memory (the pattern every other
 * out-buffer here uses: wasm32 pointers are 32-bit offsets). */
LK_WASM_EXPORT uint32_t lk_wasm_user_blob(void);

/* THE HOST CLOCK: epoch seconds, as two words.
 *   lo/hi   hi == 0 is the normal case; a positive hi SATURATES the model's u32
 *           to its latest second (LK_USER_OK) rather than wrapping past 2106,
 *           and a negative hi is refused as out of range. A reading EARLIER
 *           than the last one is refused with LK_USER_ERR_STALE and changes
 *           nothing (a clock correction must not reorder history). A core that
 *           is never told the time records its sessions as UNTIMED rather than
 *           stamping epoch 0. */
LK_WASM_EXPORT int32_t lk_wasm_time_set(int32_t lo, int32_t hi);

/* 0 until the first accepted lk_wasm_time_set, then 1. */
LK_WASM_EXPORT int32_t lk_wasm_time_known(void);

/* The epoch the core would stamp RIGHT NOW: the accepted reading advanced by
 * the ticks that have run since, at the fixed rate. A page reads the clock back
 * from the module instead of mirroring what it handed over. Low 32 bits as a
 * signed bit pattern; 0 when no reading has arrived. */
LK_WASM_EXPORT int32_t lk_wasm_time_lo(void);

/* LIKED, over RECORD index (0..255): read 1/0, and toggle (LK_USER_OK, or
 * LK_USER_ERR_RANGE at or past the bound — nothing is liked in that case). */
LK_WASM_EXPORT int32_t lk_wasm_liked(int32_t record_index);
LK_WASM_EXPORT int32_t lk_wasm_liked_toggle(int32_t record_index);

/* PLAYLISTS. `name_ptr` is an OFFSET into linear memory holding `len` name
 * bytes (the pattern lk_wasm_text_layout uses); the core copies what fits its
 * 16-byte field. Returns the slot index, or LK_USER_ERR_DUP / LK_USER_ERR_FULL
 * / LK_USER_ERR_ARG. Append refuses at 64 entries; delete frees the slot. */
LK_WASM_EXPORT int32_t lk_wasm_playlist_create(int32_t name_ptr, int32_t len);
LK_WASM_EXPORT int32_t lk_wasm_playlist_delete(int32_t idx);
LK_WASM_EXPORT int32_t lk_wasm_playlist_append(int32_t idx, int32_t release_id,
                                              int32_t track_no);
/* Entries in playlist `idx`, or a negative LK_USER_ERR_*; and how many slots
 * are LIVE. */
LK_WASM_EXPORT int32_t lk_wasm_playlist_len(int32_t idx);
LK_WASM_EXPORT int32_t lk_wasm_playlist_count(void);

/* The model's input: playback advanced to (release_id, track_no). A session
 * opens here, or extends; LK_USER_SESSION_GAP_TICKS (108000 = 30 min at 60 Hz)
 * with no advance ends it and records it in the history. */
LK_WASM_EXPORT int32_t lk_wasm_playback_advance(int32_t release_id,
                                               int32_t track_no);

/* The recorded history: how many sessions (0..64) and one field of session
 * `idx` (0 = the OLDEST) by index — 0 start_s, 1 end_s, 2 first release_id,
 * 3 first track_no, 4 last release_id, 5 last track_no, 6 untimed (0/1). -1 for
 * an unknown field, an index outside the list, or before init. An UNTIMED
 * session answers 0 for the epochs AND 1 for `untimed`: the zero means UNKNOWN
 * and the flag is what says so. A session still in progress is NOT in the list
 * (it has no end yet). */
LK_WASM_EXPORT int32_t lk_wasm_history_count(void);
LK_WASM_EXPORT int32_t lk_wasm_history_field(int32_t idx, int32_t field);

/* ── The two LIST screens (v0.16.0) ──────────────────────────────────────
 *
 * The page draws PLAYLIST and HISTORY from the SAME rows the device does
 * (include/leafos/leafos_core.h "The two LIST screens"), so a browser cannot
 * show a cursor the device does not have. Nothing here is a second model: the
 * rows are the user image's, the cursor is the core's, and a tap runs the
 * screen's own verb and returns its status code.
 *
 * PLAYLIST rows, in the pane the screen is in:
 *   LIST  [0] LIKED  [1..n] each live playlist  [n+1] NEW
 *   EDIT  [0..len-1] the open playlist's entries  [len] ADD  [len+1] CLOSE
 * HISTORY rows are the sessions NEWEST FIRST (the screen's own order).
 *
 * A LABEL or a STAMP is BYTES, not a struct (the same rule a track title
 * follows): the verb fills the module's scratch and returns the byte count, and
 * the page copies [lk_wasm_list_text(), +n) out of linear memory. A negative
 * return is a status, never a length. */
LK_WASM_EXPORT uint32_t lk_wasm_list_text(void);

/* PLAYLIST. `rows`/`edit_rows` are counts (0 = the pane is closed);
 * `open_slot` is the playlist slot the EDIT pane is open on, -1 when it is
 * closed; `cursor` is the row under the cursor. `step` moves it by an int32
 * detent count (clamped, never wrapped) and returns the new row — the same call
 * the wheel makes. `tap(row)` runs the row's verb: LK_USER_OK, or a NEGATIVE
 * status (LK_USER_ERR_NO_QUEUE / _NOMAP / _FULL / _EMPTY / _RANGE). `row_len`
 * is the row's entry count, -1 for a verb row. `row_label(row)` fills the
 * scratch with the row's bytes (name, or the verb's word) and returns the count. */
LK_WASM_EXPORT int32_t lk_wasm_playlist_rows(void);
LK_WASM_EXPORT int32_t lk_wasm_playlist_edit_rows(void);
LK_WASM_EXPORT int32_t lk_wasm_playlist_open_slot(void);
LK_WASM_EXPORT int32_t lk_wasm_playlist_cursor(void);
LK_WASM_EXPORT int32_t lk_wasm_playlist_step(int32_t rows);
LK_WASM_EXPORT int32_t lk_wasm_playlist_tap(int32_t row);
LK_WASM_EXPORT int32_t lk_wasm_playlist_row_len(int32_t row);
LK_WASM_EXPORT int32_t lk_wasm_playlist_row_label(int32_t row);

/* HISTORY, in the screen's NEWEST-FIRST order (note: `lk_wasm_history_field`
 * above is the OLDEST-first reader of the same records, kept because a host
 * that logs the list wants the stable order the image is written in). A
 * `stamp` is "YYYY-MM-DD HH:MM" for a timed session and exactly "UNTIMED" for
 * one that opened before any host clock — never "00:00", which is the whole
 * point of the flag (leafos_user.h lk_history_stamp). */
LK_WASM_EXPORT int32_t lk_wasm_history_rows(void);
LK_WASM_EXPORT int32_t lk_wasm_history_cursor(void);
LK_WASM_EXPORT int32_t lk_wasm_history_step(int32_t rows);
LK_WASM_EXPORT int32_t lk_wasm_history_tap(int32_t row);
LK_WASM_EXPORT int32_t lk_wasm_history_stamp(int32_t idx);

/* How many records the user image's LIKED bitset holds — the LIKED row's count,
 * and the one number a host needs to show the row without reading 32 bytes of
 * mask. */
LK_WASM_EXPORT int32_t lk_wasm_liked_count(void);

/* ── Wheel: the IQS7222A absolute slider (S3, the /kin ring) ────────────
 *
 * The Touch Ring is a 4-fang capacitive ring configured as a 4-element
 * self-capacitive slider, so it reports an ABSOLUTE 1-D Slider Position
 * (0..Slider Resolution) and already filters it on-chip by movement speed.
 * The model — seam unwrap, detent quantisation, direction-reversal
 * hysteresis, velocity — is nautilus/nt_wheel (the pin, shared verbatim with
 * the device); the core owns the context, the odometer and the click edges
 * (src/wheel.c). Integer-only, no libm, no heap, no RNG: nothing on this
 * path is a float and nothing allocates.
 *
 * All four are STATE-ONLY: they render nothing, tick nothing and move no
 * frame byte, so the native-vs-wasm parity gate and the colour goldens are
 * unaffected. All four no-op (or return 0) before lk_wasm_init. */

/* (Re)arm the wheel from the SENSOR's configuration.
 *   period    the Slider Resolution the IQS7222A was programmed with, in
 *             position units for ONE FULL TURN (0 = UNCONFIGURED: the wheel
 *             is inert and every position call returns 0 — the number is
 *             the sensor's, so this library refuses to invent one).
 *   detents   clicks per revolution, 1..96 (96 = one click per grid step).
 *             96/detents grid steps per click; a count that does not divide
 *             96 gives non-uniform detents by design (13/14 at 7), monotone
 *             and drift-free — nautilus reports that rather than smoothing it.
 *   reversal  direction-reversal hysteresis in slider position units
 *             (0 = OFF).
 * REPLACES the context: accumulated position, velocity window and pending
 * click edges all reset, so configure once, from the config you read back
 * from the chip, BEFORE the first position call. Out-of-range values clamp. */
LK_WASM_EXPORT void lk_wasm_wheel_cfg(int32_t period, int32_t detents,
                                      int32_t reversal);

/* One absolute sensor sample. pos = Slider Position (0..32767; anything
 * outside is rejected, not clamped — a clamped sample would be travel the
 * finger never made), touching = nonzero for contact. RETURNS the signed
 * number of GRID STEPS the sample produced, and adds them to the same
 * motion.pos_steps odometer lk_wasm_event(LK_EV_ROTATE, …) feeds, so
 * selection/menu logic is unchanged whichever path the host uses. Why this
 * exists next to the event: lk_wasm_event saturates a/b/c to int16, and a
 * page that already has the register value should not have to encode it into
 * an event queue to get the step count back a tick later. */
LK_WASM_EXPORT int32_t lk_wasm_wheel_pos(int32_t pos, int32_t touching);

/* Signed velocity over the wheel's fixed sample window (6 samples = 100 ms at
 * the fixed 60 Hz tick), in slider position units per tick. 0 when not
 * touching, stationary or unconfigured. Follows CREDITED motion: travel the
 * hysteresis swallowed counts as 0, so a wiggle that yields no steps cannot
 * accelerate a menu. */
LK_WASM_EXPORT int32_t lk_wasm_wheel_vel(void);

/* Signed number of DETENT EDGES since the previous call — the click trigger.
 * READ-AND-CLEAR: reading resets the counter, so |n| = how many clicks
 * happened, sign = direction, and a second call returns 0. One unit is one
 * detent at the configured count (96 → 1 grid step, 24 → 4, 2 → 48), which is
 * the quantiser's own grid, so the click count and the same turn's step total
 * can only disagree for a non-dividing detent count — where the library
 * itself documents 13/14-step detents. The core never plays anything: whether
 * a click is audible (and with what gap) is the page's business. */
LK_WASM_EXPORT int32_t lk_wasm_wheel_detents(void);

/* Configuration READBACK: what lk_wasm_wheel_cfg actually armed, which is not
 * always what the caller passed (nautilus clamps period to its maximum,
 * detents to 1..96 and reversal to 0..one turn of position units).
 *   lk_wasm_wheel_period        slider position units per full turn; 0 while
 *                               UNCONFIGURED (the wheel is then inert).
 *   lk_wasm_wheel_detents_cfg   the detent count the edge counter divides with
 *                               (1..96) — note this is NOT
 *                               lk_wasm_wheel_detents above, which is the
 *                               read-and-clear edge COUNT since the last call.
 *   lk_wasm_wheel_reversal      hysteresis in position units (0 = OFF).
 * All three return 0 before init (an unconfigured wheel, never a guess). */
LK_WASM_EXPORT int32_t lk_wasm_wheel_period(void);
LK_WASM_EXPORT int32_t lk_wasm_wheel_detents_cfg(void);
LK_WASM_EXPORT int32_t lk_wasm_wheel_reversal(void);

/* ── The HOME ring (docs/RADIAL_OS.md, kestrel era) ─────────────────────────
 *
 * Kestrel owns the navigation view: six sectors at 60 degrees (back, browse,
 * play, playlist, history, settings — kestrel/views.h), the links, the
 * stack. Rotation is the context parameter (volume on HOME), never a ring
 * move, so lk_wasm_radial_steps returns the live HOME sector (0..5) while
 * HOME is active and the menu is armed, -1 elsewhere.
 *
 * lk_wasm_radial_select(i) SETS the HOME sector absolutely (select-only:
 * links fire through the tap event, never through a drag sample); an
 * out-of-range index is a refusal returning the current selection.
 * lk_wasm_radial_select_bam resolves the CLOCK angle (0 = 12 o'clock)
 * through lk_nav_resolve on the RING zone — select-only, same rule.
 * lk_wasm_radial_count is 6 on HOME, -1 elsewhere. The menu itself is on
 * by default: lk_wasm_menu_polar(1/0) is the host/dev switch, and the
 * selection reads back through lk_wasm_selection. */
LK_WASM_EXPORT int32_t lk_wasm_radial_steps(int32_t steps);
LK_WASM_EXPORT int32_t lk_wasm_radial_select(int32_t index);
LK_WASM_EXPORT int32_t lk_wasm_radial_select_bam(int32_t bam);
LK_WASM_EXPORT int32_t lk_wasm_radial_count(void);

/* ── BROWSE: the cursor grid (leafos_browse.h) ──────────────────────────────
 * The grid's live cursor (0..) and liked-only filter: what the tiles show,
 * readable without the framebuffer. The filter setter is the only write
 * (state-only: the next frame draws differently). All three are 0 before
 * init. The cursor also persists in the save blob in place of
 * crate.selected (src/save.c). */
LK_WASM_EXPORT int32_t lk_wasm_browse_cursor(void);
LK_WASM_EXPORT int32_t lk_wasm_browse_filter(void);
LK_WASM_EXPORT void lk_wasm_browse_filter_set(int32_t on);

/* ── Context parameters + power (v0.12.0) ─────────────────────────────────
 * What the status band draws, readable without touching the framebuffer.
 * `lk_wasm_volume` is 0..255; `lk_wasm_seek` is 0..LK_SEEK_MAX. Both setters
 * clamp. `lk_wasm_battery_pct` returns -1 for UNKNOWN (no LK_EV_POWER sample
 * has arrived) — never 0, which would draw a flat battery nobody measured. */
LK_WASM_EXPORT int32_t lk_wasm_volume(void);
LK_WASM_EXPORT void lk_wasm_volume_set(int32_t v);
LK_WASM_EXPORT int32_t lk_wasm_seek(void);
LK_WASM_EXPORT void lk_wasm_seek_set(int32_t v);
/* Media time: the element is the authority (v0.17.0). One call carries the
 * track's duration AND the element's position, both in whole SECONDS:
 * `lk_wasm_media_set(duration_s, position_s)`. A negative or zero duration
 * means UNKNOWN — the element has not reported one — and the core invents
 * nothing: the seek is left alone and the total renders as `--:--`
 * (layers.c), never as `0:00`. When the duration IS known the core derives
 * the normalised seek from the pair, so `lk_wasm_seek` follows
 * currentTime / duration with no second call. The readbacks are the tab's
 * own numbers (`lk_wasm_media_duration` answers -1 while unknown, the same
 * load-bearing -1 as the battery). State-only: no render, no tick. */
LK_WASM_EXPORT void lk_wasm_media_set(int32_t duration_s,
                                       int32_t position_s);
LK_WASM_EXPORT int32_t lk_wasm_media_duration(void);
LK_WASM_EXPORT int32_t lk_wasm_media_position(void);
/* Albatross's signed-ms conversion, called by the BROWSER HOST
 * (WEBSITE/apps/store/src/lib/leafos/creativeBridge.ts) before it hands the
 * pair to lk_wasm_media_set. A pure forward to src/playback.c's
 * lk_alb_ms_to_s: no core, no state, no second arithmetic in the host. */
LK_WASM_EXPORT int32_t lk_wasm_alb_ms_to_s(int32_t ms);
LK_WASM_EXPORT int32_t lk_wasm_battery_pct(void);
LK_WASM_EXPORT int32_t lk_wasm_battery_charging(void);

/* ── THE STATE CHANNEL (leafos_core.h, src/state.c) ───────────────────────
 *
 * The core emits its own state as the pin's `state_core` TLV record (0xCD),
 * frame-locked and rebuilt in every tick, so a consumer no longer hand-mirrors
 * a byte block of lk_core's fields. The bytes are the pin's wire record —
 * repeated (id u8, width u8, value[width]) — in a LANE: opcode, payload
 * length, record. `state_host` (0xCB) is the SHELL's record in the same shape
 * and sits at the core lane's tail, so a reader walks two lanes and skips any
 * id it does not know by that id's declared width.
 *
 * `lk_wasm_state_ptr` is a linear-memory offset (the arena-carved channel) and
 * `lk_wasm_state_len` is what is PRESENT in this tick: the core lane alone,
 * plus the shell's only after lk_wasm_state_host below. A tick rebuilds the
 * core lane and takes the shell's away, so a record never outlives the state
 * it describes — the shell appends once per tick, after the tick. */
/* LANE-SELECTIVE READ. A host that serves a guest calls this helper instead of
 * copying the whole channel: LK_WASM_STATE_LANE_CORE / _HOST / _MOTION are the
 * record-op positions emitted into leafos_abi.generated.h by the one generator.
 * `ptr`/`cap` name the guest's bytes and `lane_mask` selects either CORE|HOST
 * (a parseable channel start) or MOTION alone; every other combination — zero,
 * unknown bits, or a lane that skips the host — is REFUSED with -1. A short cap
 * answers -(need + 1), and an absent lane answers 0. Nothing is decoded and no
 * state is written: only the selected lane bytes are copied in table order.
 * NOT LK_WASM_EXPORT: this is the host's helper, like lk_wasm_attach. In a
 * native host build the destination is the bridge's own scratch: `ptr` is an
 * offset into it (lk_wasm_data_write(LK_WASM_DATA_SCRATCH) answers the base)
 * rather than a truncated host address, so a host test can call this door
 * directly with the same bounds rule a (ptr, len) door applies. */
int32_t lk_wasm_state_read_lane(uint32_t ptr, int32_t cap, int32_t lane_mask);

/* THE GUEST-AUTHORED WORLD'S ONE PUBLISH DOOR. The AS store's TLV+CRC record is
 * already encoded in guest bytes; this helper copies those bytes VERBATIM into
 * the ONE host-side published record — no field walk, no re-encode, no second
 * store. `ptr`/`len` name the guest bytes (a linear-memory offset in the module,
 * an offset into LK_WASM_DATA_SCRATCH natively); `present` is the guest's named
 * absence answer. Returns len, or one of the named refusals below. The two
 * readers are VIEWS of that record, never copies, and answer ABSENT before the
 * first publish. NOT LK_WASM_EXPORT: this is a host helper, like the lane read. */
#define LK_WASM_AUTHORED_BYTES 128
#define LK_WASM_AUTHORED_ABSENT (-4)
#define LK_WASM_AUTHORED_REFUSED_PRESENT (-1)
#define LK_WASM_AUTHORED_REFUSED_LEN (-2)
#define LK_WASM_AUTHORED_REFUSED_PTR (-3)
int32_t lk_wasm_world_authored(uint32_t ptr, int32_t len, int32_t present);
const uint8_t *lk_wasm_world_authored_bytes(int32_t *len);
int32_t lk_wasm_world_authored_present(void);

LK_WASM_EXPORT uint32_t lk_wasm_state_ptr(void);
LK_WASM_EXPORT int32_t lk_wasm_state_len(void);
/* The TAIL OFFSET: the core lane's own byte count, and the boundary the
 * shell's append cannot cross. 0 = no core lane (before init). */
LK_WASM_EXPORT int32_t lk_wasm_state_core_len(void);
/* THE SHELL'S APPEND: `ptr`/`len` name the shell's state_host TLV record in
 * linear memory (payload only — no opcode, no length byte; this writes both)
 * and it is copied to the core lane's tail. Returns the total present length,
 * or by name: LK_STATE_REFUSED (no core, no core lane, or a ptr inside the
 * channel), LK_STATE_MALFORMED (not a well-formed walk) and LK_STATE_FULL
 * (255 B cap or the region — refused, never truncated). */
LK_WASM_EXPORT int32_t lk_wasm_state_host(uint32_t ptr, int32_t len);

/* ── The transport verbs a sketch could not reach (v0.28.0) ─────────────────
 *
 * The pages could only move the transport by synthesising a pointer tap with
 * no address, which the core routes BY SCREEN: correct on PLAYING, REFUSED
 * everywhere else. These name the same verbs the gesture path calls (raw 0 /
 * -1 results, the core's own return contracts), so a sketch owns the transport
 * wherever it draws. None draws a pixel and none allocates.
 *
 * `lk_wasm_queue_index` / _track / _release answer -1 with no queue entry
 * under the cursor; `_next` / `_prev` answer 0 when the entry moved and -1
 * when it could not (repeat OFF at an edge — the entry that was playing keeps
 * playing, and the core has already armed its refusal); `_set_repeat` IGNORES
 * a mode outside OFF/ALL/ONE, so a host reads `_repeat` back rather than
 * assuming. `lk_wasm_seek_take` hands the USER's scrub back exactly once (0..255
 * is a real seek, so -1 alone means nothing is pending) and
 * `lk_wasm_toggle_play` flips the transport with no screen in the way, answering
 * the state it left (1 playing, 0 paused, -1 before init). */
LK_WASM_EXPORT int32_t lk_wasm_queue_count(void);
LK_WASM_EXPORT int32_t lk_wasm_queue_index(void);
LK_WASM_EXPORT int32_t lk_wasm_queue_track(void);
LK_WASM_EXPORT int32_t lk_wasm_queue_release(void);
LK_WASM_EXPORT int32_t lk_wasm_queue_next(void);
LK_WASM_EXPORT int32_t lk_wasm_queue_prev(void);
LK_WASM_EXPORT int32_t lk_wasm_queue_repeat(void);
LK_WASM_EXPORT void lk_wasm_queue_set_repeat(int32_t mode);
LK_WASM_EXPORT int32_t lk_wasm_playing_scrub(void);
LK_WASM_EXPORT int32_t lk_wasm_seek_take(void);
LK_WASM_EXPORT int32_t lk_wasm_toggle_play(void);

/* ── PLAYING liked state (v0.13.0) ────────────────────────────────────────
 * The read side of the bottom-hold "like" (input.c lk_pointer_hold): one bit
 * per crate row, live session state outside the save blob. The dashboard likes
 * through the same HOLD event the panel uses and reads the result back here
 * instead of mirroring it — a mirror is the drift class the v0.7.0 readbacks
 * remove. `lk_wasm_playing_liked(idx)` is 1 when crate entry idx is liked, 0
 * otherwise (including out of range / before init); `lk_wasm_playing_liked_mask`
 * packs rows 0..31 the same way `lk_playing_liked_mask` does. Both state-only:
 * no render, no tick, no allocation, no float. */
LK_WASM_EXPORT int32_t lk_wasm_playing_liked(int32_t idx);
LK_WASM_EXPORT uint32_t lk_wasm_playing_liked_mask(void);

/* ── Refusals (v0.12.0) ───────────────────────────────────────────────────
 * `lk_wasm_last_reason` is the code (0 = none); the text pair is the SAME label
 * the panel draws, copied into a module-static buffer — `lk_wasm_reason_text`
 * returns its offset, `lk_wasm_reason_len` its length. A host that only logs the
 * code and a host that prints the words read one source. */
LK_WASM_EXPORT int32_t lk_wasm_last_reason(void);
LK_WASM_EXPORT int32_t lk_wasm_reason_text(void);
LK_WASM_EXPORT int32_t lk_wasm_reason_len(void);
/* Ticks left on each transient line, for an inspector that wants to know what
 * the hub is showing without reading the framebuffer. */
LK_WASM_EXPORT int32_t lk_wasm_reason_ticks(void);
LK_WASM_EXPORT int32_t lk_wasm_hint_ticks(void);

/* ── Cover art (P1.2): caller-owned bytes, blitted in place ─────────────────
 *
 * A 240x240 RGB222 cover is 57600 B; the arena's headroom is ~13 KiB, so the
 * bytes NEVER enter core state. The host writes them into linear memory and
 * hands the core an address; the core stores a pointer and two ints and
 * blits row by row in place (src/components/medallion.c: lk_cover_bind /
 * lk_cover_blit_rows).
 * All three entries are integer-only and allocate nothing. */

/* Offset (into linear memory) of the first byte the host may write without
 * trampling core state — the linker's `__heap_base`, i.e. the end of the
 * module's static data. Everything the module owns (arena, blob scratch,
 * pending queue) is BELOW it, and the module never allocates. Under this
 * toolchain the stack sits at address 0 and grows down, away from the heap,
 * so the writable run is [heap_base, memory end); a host that needs more
 * grows memory first (growth never moves the base). */
LK_WASM_EXPORT uint32_t lk_wasm_heap_base(void);

/* Bind a caller-owned cover: ptr is an offset into linear memory (non-zero),
 * stride is bytes per source row (>= 240 — a narrower stride cannot address
 * the row it claims), h is the source row count (0..1024; a taller source is
 * clipped at this boundary by policy, not by the renderer). Returns 0 on
 * success and -1 on rejection, and a rejection binds NOTHING: the previous
 * binding (or the unbound state) survives, because lk_cover_bind's NULL-means-
 * unbind rule must not be reachable from a rejected ptr == 0. */
LK_WASM_EXPORT int32_t lk_wasm_cover_bind(int32_t ptr, int32_t stride,
                                          int32_t h);

/* Unbind: the next tick draws no cover and the frame returns to what it was
 * before any cover was bound (the early-out performs no canvas operation). */
LK_WASM_EXPORT void lk_wasm_cover_clear(void);

/* ── The mounted catalog (v0.14.0): a pica pack in linear memory ───────────
 *
 * The host writes a pica v2 image (the pin's docs/FORMAT_V2.md) at
 * lk_wasm_heap_base() and calls lk_wasm_pack_bind(ptr, len) with the OFFSET
 * and the length. leafOS mounts that window through pica's own reader — one
 * parser, the pin's — and from then on BROWSE draws the catalog's RELEASES
 * (each release's 52x52 TILE art dithered at the blit, plus its folded title)
 * and every screen's centre medallion draws the current release's 176x176
 * MEDALLION through the same 1 Hz rotation the host-bound cover uses.
 *
 * THE WINDOW IS BORROWED, NOT COPIED. The bytes stay where the host wrote
 * them and must not move while the pack is mounted (exactly like a bound
 * cover). A 1.1 MB pack never enters the core: the mount reads a bounded
 * metadata window (lk_wasm_pack_reads says how many bytes) and each draw
 * reads the one artefact it paints (lk_wasm_pack_art_reads).
 *
 * NO PACK, NO CHANGE. Every entry here answers "nothing" before a successful
 * mount, and both draw sites keep their pre-pack behaviour (placeholder
 * tiles, BASE disc + rim + pip), so an unmounted module is byte-identical to
 * the artefact that was published before this surface existed. */

/* Mount (ptr, len) as the catalog. Returns LK_PACK_OK (0) on success, or a
 * NAMED refusal from leafos_pack.h — LK_PACK_ERR_MAGIC, _TRUNCATED (bounds),
 * _NO_ART, _EMPTY, _TOO_MANY, _CRC, _ARG — which is also what
 * lk_wasm_pack_status reads back. A refusal mounts NOTHING: the previous
 * mount (or the unmounted core) keeps drawing, so a bad pack can never turn
 * the grid into garbage. The panel shows the class of the refusal through
 * lk_reason_text(LK_REASON_PACK).
 *
 * A successful mount also arms the grid's item count to the number of
 * releases (so the pointer path resolves all 16, not the demo eight) and
 * snapshots the current release's MEDALLION. That count is the ONE persisted
 * byte a mount moves (save.c puts crate.count at blob offset 37): a save taken
 * while mounted records the catalog's row count, so a host that wants the
 * pre-mount blob should save before mounting. leafos_pack.h states the
 * consequence and tests/test_core.c (`PACKSTATE`) pins that no OTHER byte
 * moves. */
LK_WASM_EXPORT int32_t lk_wasm_pack_bind(int32_t ptr, int32_t len);

/* Unmount: the grid's item count returns to the crate's own, the medallion
 * snapshot returns to the host-bound cover (or the placeholder), and the
 * next frame is the pre-mount frame. State-only. */
LK_WASM_EXPORT void lk_wasm_pack_clear(void);

/* The last mount's status code, 0 = LK_PACK_OK. Read-only: nothing is
 * re-attempted, so a host can log after the fact. */
LK_WASM_EXPORT int32_t lk_wasm_pack_status(void);

/* The mounted catalog's release count (0 = no mount). */
LK_WASM_EXPORT int32_t lk_wasm_pack_count(void);

/* The audio asset id of the record the transport is on, or -1 for "no descriptor"
 * (no mount, no current entry, no AUDIO frame). 0 is passed through and means the
 * parameters are declared while the bytes are not provisioned — a playback refusal
 * the host must show, not silence. The id is a content address: resolve it through
 * the pack's asset manifest to `audio/<sha256>.mp3`, the SAME key on eMMC and R2.
 * Control path: read when the transport entry changes, not per frame. */
LK_WASM_EXPORT int32_t lk_wasm_audio_asset(void);

/* The RECORD ORDINAL of the record the transport is on, or -1 for "no ordinal"
 * (no mount, no current transport entry, an entry no catalog record matches).
 * This is the number `lk_wasm_record_bind` wants: a host binds the PLAYING like
 * by asking the module WHICH record is playing, instead of assuming that a
 * release index is a record ordinal (it is not — leafos_pack.h
 * `lk_record_ordinal_current` states why, and why the page cannot derive it).
 * -1 is never a valid bind, so binding it is refused by name rather than
 * landing on record 0.
 *
 * It reads the SAME record as lk_wasm_audio_asset, through the same single walk
 * (src/pack.c find_current_record), so "the ordinal I am about to like" and
 * "the audio that is playing" cannot disagree. Control path: read it when the
 * transport entry changes, not per frame. State-only. */
LK_WASM_EXPORT int32_t lk_wasm_record_current(void);

/* Bytes the last mount read through the window (pica_open + the release
 * enumeration) and bytes every artefact read has cost since — the two halves
 * of "this is a bounded window, not a load", reported separately because the
 * mount also arms one medallion. */
LK_WASM_EXPORT int32_t lk_wasm_pack_reads(void);
LK_WASM_EXPORT int32_t lk_wasm_pack_art_reads(void);

/* Per-release readback, one field by index:
 *   0 release id   1 folded title length   2 has TILE art
 *   3 has MEDALLION art   4 is the current (BROWSE-selected) release
 * -1 for an unknown field, an index outside the list, or before a mount. The
 * page never mirrors the catalog: it asks the module what it is showing. */
LK_WASM_EXPORT int32_t lk_wasm_pack_release(int32_t idx, int32_t field);

/* Copy release `idx`'s folded title into the module's title scratch and
 * return its length (0 = that release has no caption). The bytes are read
 * through lk_wasm_pack_title_ptr(), the same pattern as the reason text. */
LK_WASM_EXPORT int32_t lk_wasm_pack_title(int32_t idx);
LK_WASM_EXPORT uint32_t lk_wasm_pack_title_ptr(void);

/* ── Text layout: string + metrics in, glyph runs out (docs/GLYPH_RUN.md) ──
 *
 * Layout runs in the core (src/text.c) and this is only the wire. The page
 * never computes a position, never reads a metrics table itself and never
 * parses a glyph: it hands over a string, names an origin / em / angle /
 * palette slot, and reads the run array back out of linear memory.
 *
 * WHY A BIND ENTRY EXISTS AT ALL: GLYPH_RUN §4 lists the four mirrors below
 * but says nothing about how the metrics table reaches the module, and a
 * module with no metrics can only ever produce 0 runs — which would make the
 * native-vs-wasm parity gate vacuous. So the host supplies the table as BYTES
 * in linear memory (the same two flat record arrays a generated header
 * compiles in) and the bridge assembles the font record itself, so a host
 * never needs to know this ABI's struct layout — only the record stride,
 * which lk_text_metrics.h static-asserts at 16 B (glyph) and 6 B (kern).
 *
 * All five are integer-only, allocate nothing, draw nothing and move no frame
 * byte, so the frame parity gate is unaffected. */

/* Bind the fixture/generated metrics table written into linear memory.
 *   glyphs_ptr    offset of a `sepia_glyph_t[]`, sorted by codepoint
 *                 (16 B each, little-endian, no padding on either side of the
 *                 wire: u16 codepoint, i16 adv_fu, i16 bear_x_fu,
 *                 i16 bear_y_fu, u8 atlas_x, u8 atlas_y, u8 w_px, u8 h_px,
 *                 u16 atlas_index, u8 flags, u8 reserved — the layout
 *                 lk_text_metrics.h static-asserts field by field)
 *   glyph_count   records at that offset (>= 0)
 *   kerns_ptr     offset of a `sepia_kern_t[]`, sorted by (left<<16|right)
 *                 (6 B each: u16 left, u16 right, i16 adv); ignored when
 *                 kern_count is 0
 *   kern_count    records at that offset (>= 0; 0 = a font with no kerning)
 *   upm           font units per em, > 0 (the one divisor, validated here and
 *                 again in the core)
 *   ascender, descender — font units above/below the baseline.
 *   pxrange_q8    MSDF distance range, pixels x 256, and
 *   bake_px       the atlas' em size in pixels (1..255). The two latter are
 *                 the SAMPLER's: screen_px_range = pxrange * em / bake, and
 *                 the scale is em / bake. A table bound without bake_px could
 *                 never be rasterised, so the wire rejects 0.
 *   linegap_fu    carried for completeness (layout reads none of the vertical
 *                 metrics).
 * Returns 0 on success, -1 on rejection (no core yet, a non-positive glyph
 * offset, a negative count, a positive kern count without a kern offset,
 * upm outside 1..65536, or bake_px outside 1..255). A rejection binds
 * NOTHING: the previous table survives, exactly like lk_wasm_cover_bind. */
LK_WASM_EXPORT int32_t lk_wasm_text_bind(int32_t glyphs_ptr,
                                         int32_t glyph_count,
                                         int32_t kerns_ptr, int32_t kern_count,
                                         int32_t upm, int32_t ascender,
                                         int32_t descender, int32_t pxrange_q8,
                                         int32_t bake_px, int32_t linegap_fu);

/* ── The sampler (src/text_raster.c): atlas in, pixels out ────────────────
 *
 * The module cannot compile an atlas in (161 KB for the reference face, and
 * no PNG decoder exists in this build), so the host writes the RAW plane —
 * atlas.rgb: `w * h * 3` bytes of 8-bit RGB, row-major, top-down, no header —
 * into linear memory (lk_wasm_heap_base names the first writable byte) and
 * binds it here. Nothing is copied: the core keeps the pointer. */

/* Bind (or with 0 UNBIND) the atlas. Returns 0 on success/unbind, -1 on
 * rejection: no core, a non-positive extent, an extent above 512x512, or an
 * extent that cannot address the bound metrics' cells (see
 * lk_text_bind_atlas). A rejection binds NOTHING. */
LK_WASM_EXPORT int32_t lk_wasm_atlas_bind(int32_t rgb_ptr, int32_t w,
                                          int32_t h);

/* Draw: layout + rasterise through c_blit_a8, returning the runs DRAWN (not
 * the runs laid out — a glyph with no ink or one entirely off-panel is not a
 * draw). Same argument rules as lk_wasm_text_layout; `color` is a palette
 * index 0..2 (fg / bg / ac — the registry token row), and any other value
 * draws nothing rather than wrapping to a different colour. */
LK_WASM_EXPORT int32_t lk_wasm_text_draw(int32_t str_ptr, int32_t len,
                                         int32_t x, int32_t y, int32_t em_px,
                                         int32_t angle_bam16, int32_t color);

/* The styled draw: identical rules, with the style as the same four scalars
 * lk_wasm_text_layout_styled takes (and the same range refusals). */
LK_WASM_EXPORT int32_t lk_wasm_text_draw_styled(
    int32_t str_ptr, int32_t len, int32_t x, int32_t y, int32_t em_px,
    int32_t angle_bam16, int32_t color, int32_t tracking_q8, int32_t word_q8,
    int32_t align, int32_t flags);

/* Lay out `len` bytes of UTF-8 at `str_ptr` (an offset into linear memory)
 * and return the number of runs written (0 when nothing could be laid out:
 * no metrics bound, an empty or oversized string, a length outside
 * 0..LK_WASM_TEXT_MAX_LEN, or an em outside 1..255).
 *   x, y        pen origin, panel pixels (baseline, first glyph)
 *   em_px       pixels per em (1..255; the core rejects the rest)
 *   angle_bam16 BAM16 rotation, wrapped mod 65536 (one turn) — an angle is
 *               modular, so 65536 really is 0 and 70000 is 4464
 *   color       palette index 0..255 (out of range is REJECTED, not wrapped:
 *               a palette slot is an index, not a number that wraps)
 * The run array is read through lk_wasm_runs_ptr / lk_wasm_runs_count and is
 * valid until the next layout call. */
LK_WASM_EXPORT int32_t lk_wasm_text_layout(int32_t str_ptr, int32_t len,
                                           int32_t x, int32_t y,
                                           int32_t em_px, int32_t angle_bam16,
                                           int32_t color);

/* The same layout WITH a style, as scalars (docs/GLYPH_RUN.md §2.6): the
 * style struct itself never crosses this ABI — the bridge assembles it, like
 * every other record it hands the core.
 *   tracking_q8  added to every inter-glyph gap, 1/256 EM (-32768..32767;
 *                out of range is REFUSED, not truncated — 70000/256 em must
 *                not silently become 4464)
 *   word_q8      extra advance for U+0020 only, same units and range
 *   align        0 left, 1 centre, 2 right (anything else refused)
 *   flags        bit0 trim the first glyph's left bearing (optical margin),
 *                bit1 disable optical weight compensation (0..255)
 * `lk_wasm_text_layout` is exactly this call with all four style arguments 0,
 * so a page that does not letterspace keeps using the shorter entry. */
LK_WASM_EXPORT int32_t lk_wasm_text_layout_styled(
    int32_t str_ptr, int32_t len, int32_t x, int32_t y, int32_t em_px,
    int32_t angle_bam16, int32_t color, int32_t tracking_q8, int32_t word_q8,
    int32_t align, int32_t flags);

/* Offset of the run array in linear memory (14 B per run; the core's fixed
 * member, so it is stable across calls and never reallocates) and how many
 * runs of it are valid. 0 before init and before the first layout. A run's
 * position is x + frac_x/256 (x is the FLOOR of the pen, frac is Q8). */
LK_WASM_EXPORT uint32_t lk_wasm_runs_ptr(void);
LK_WASM_EXPORT int32_t lk_wasm_runs_count(void);

/* Relayout counter: bumps on every lk_wasm_text_layout that reaches the core
 * (including one that produces 0 runs) and on every metrics bind, never on a
 * read. A page that caches a run array must re-read it when this moves. */
LK_WASM_EXPORT uint32_t lk_wasm_text_gen(void);

/* ── The drop shadow (v0.10.0): one record, set as scalars ────────────────
 *
 * A shadow is a SECOND TAP in the one sampler (src/text_raster.c) — never a
 * CSS filter, never a blurred bitmap copy, never a second renderer. A shadow
 * pixel needs only its own distance sample, so the pass adds 0 B of state.
 * The contract, the units and the "shadow off is byte-identical" proof are in
 * leafos_core.h (`lk_text_shadow_t`); this block is the wire.
 *
 *   enable       0 = no pass at all (byte-identical to the unshadowed draw)
 *   angle_bam16  offset direction in PANEL space (0 = +x, 16384 = +y, y down);
 *                the same BAM16 authority the run rotation uses, so 65536
 *                really is 0
 *   distance_q8  offset length, Q8 pixels, signed (-32768..32767)
 *   blur_q8      extra ramp width, Q8 pixels (0..65535; the ramp is divided by
 *                (1 + blur), so 0 is the field's own 1 px edge)
 *   grow_q8      distance-threshold bias, Q8 pixels, signed: positive spreads
 *                the shadow's outline, negative shrinks it
 *   opacity      paint alpha scale 0..255 ((token_a * opacity + 127)/255);
 *                0 draws no shadow at all (and marks no line dirty)
 *   colour       palette SLOT 0..2 (fg / bg / ac — the registry token row).
 *                There is no arbitrary RGB: the Look page can make any token
 *                any colour, which is where a "shadow colour" belongs.
 *
 * RANGES ARE REFUSALS, not truncations: an out-of-range value leaves the
 * previous record untouched and returns -1 (a clamped shadow is a look nobody
 * asked for). NOT IN v1, stated rather than implied: arbitrary RGB, blend
 * modes, inner shadows, knockout and slice-shaped shadows — see the v2 note in
 * leafos_core.h. */
LK_WASM_EXPORT int32_t lk_wasm_text_shadow_set(int32_t enable,
                                              int32_t angle_bam16,
                                              int32_t distance_q8,
                                              int32_t blur_q8, int32_t grow_q8,
                                              int32_t opacity, int32_t colour);

/* One field of the record the next shadowed draw will use, by index:
 * 0 enable, 1 angle_bam16, 2 distance_q8, 3 blur_q8, 4 grow_q8, 5 opacity,
 * 6 colour. -1 for an unknown field, and before init. A readback: the page
 * asks the module what it will draw with instead of mirroring its own wish. */
LK_WASM_EXPORT int32_t lk_wasm_text_shadow_get(int32_t field);

/* The styled draw WITH the bridge's shadow record: identical arguments, rules
 * and refusals as lk_wasm_text_draw_styled (the style still crosses as four
 * scalars), plus the shadow the setter above armed. Returns the runs DRAWN;
 * the shadow pass does not count, so the number means the same thing. */
LK_WASM_EXPORT int32_t lk_wasm_text_draw_shadowed(
    int32_t str_ptr, int32_t len, int32_t x, int32_t y, int32_t em_px,
    int32_t angle_bam16, int32_t color, int32_t tracking_q8, int32_t word_q8,
    int32_t align, int32_t flags);

/* The HOME ring labels' shadow (the core's ring_shadow record): the same
 * seven scalars and the same refusals, written into the painter's own record
 * so the ring and this wire cannot disagree. Default OFF — an all-zero
 * record — which is why every committed golden is byte-identical. The hub
 * label is deliberately not shadowed. */
LK_WASM_EXPORT int32_t lk_wasm_radial_shadow(int32_t enable,
                                            int32_t angle_bam16,
                                            int32_t distance_q8,
                                            int32_t blur_q8, int32_t grow_q8,
                                            int32_t opacity, int32_t colour);

/* The radial shadow's readback, same field indices as
 * lk_wasm_text_shadow_get (they are one struct); -1 before init or for an
 * unknown field. */
LK_WASM_EXPORT int32_t lk_wasm_radial_shadow_get(int32_t field);

#ifdef __cplusplus
}
#endif

#endif /* LEAFOS_WASM_H */
