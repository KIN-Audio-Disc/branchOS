/* sketch.c — the p5-shaped sketch verbs: the producer, one per core.
 *
 * READ include/leafos/leafos_sketch.h FIRST. It is the contract — which
 * opcode each verb appends, why a "filled" sector is a thick stroked arc, why
 * the flush is the caller's, and what a FULL emit means. This file is only the
 * mechanism: a wrapper over the existing `lk_pen_*` verbs (include/leafos/
 * leafos_pen.h), an ops buffer in the core's arena tail, and the two
 * transitions the wrapper owns (open a segment, close it and execute it).
 *
 * ── WHAT THIS FILE DOES NOT DO ────────────────────────────────────────────
 *
 * It computes no geometry, converts no colour except the ONE widening the
 * wire asks for, clamps nothing and predicates nothing. `stroke`/`fill` carry
 * an RGB565 word, so the verb widens the caller's lk_rgba ONCE with
 * gfx_rgb565_from_rgba — the same conversion the executor performs — and then
 * appends op 83 to overwrite that lossy half with the exact 8-bit channels.
 * That is the whole of the arithmetic here, and it is the wire's, not this
 * file's opinion.
 *
 * ── WHY THE REGION INITIALISES ITSELF ─────────────────────────────────────
 *
 * The region lives in the arena tail (leafos_core.h lk_sketch_mem) and, unlike
 * the three regions before it, lk_init does NOT zero it: src/tick.c is not
 * part of the sketch change, and it does not need to be. The first verb to
 * touch a core's region validates a magic word and its complement — both
 * derived from the region's own address, so a zeroed, stale or unrelated
 * region fails the pair — and then writes EVERY field it will ever read before
 * reading it. gfx_op_begin does the same for the writer on every segment, so
 * there is no "uninitialised" state a verb can observe: after the first call,
 * the only fields that change are the ones gfx_op_begin/gfx_op_end and the pen
 * verbs set.
 *
 * Determinism (AGENTS.md §2, docs/API.md): integer only, no float, no libm, no
 * clock, no allocation, no static mutable state. The same call sequence from a
 * fresh core emits the same bytes and draws the same frame on every host and
 * every run; the frame counter is the core's, so two cores cannot interfere.
 */
#include "leafos_sketch.h"

#include "gyrfalcon_ops.h" /* op layout walk: text_angle's MSDF seam */
#include "gyrfalcon_res.h" /* gfx_res_init: the door's caller-owned store */
#include "leafos_pack.h"   /* LK_PACK_ARENA_BYTES — the tail sum below */

/* A short signature that no region content can plausibly carry: the low word
 * of 'SKET' XORed with the region's own address (see the header comment). The
 * complement is stored beside it, so an accidental match would have to be two
 * independent words at once. */
#define LK_SKETCH_MAGIC 0x534B4554u

/* One op's worth of the largest thing the wire can carry: a 255-vertex polygon
 * (the u8 count's whole domain), as opcode + u8 count + 255 * (i16 x, i16 y).
 * The ops arena must always be able to hold it, or the buffer is smaller than
 * the wire's own domain and a legal sketch could never emit a legal op. */
#define LK_SKETCH_LARGEST_OP_BYTES (1u + 1u + 255u * 4u)

/* The region's header, at the START of the fourth tail region. The ops buffer
 * follows it, 8-byte aligned (every preceding region is a multiple of 8, so
 * the region itself starts QWORD-aligned and `buf` keeps that). */
typedef struct {
  uint32_t magic;  /* LK_SKETCH_MAGIC ^ (uint32_t)(uintptr_t)this */
  uint32_t back;   /* ~magic */
  gfx_op_writer writer; /* the segment being built */
  lk_sketch_pen pen;    /* the pen bound to it, once */
  /* The three narrow fields and their padding shared 16 B; seq u8 and the
   * two lengths u16 (the cap is 1,528 B) keep the header's size unchanged
   * when the resource door's pointer is added below. */
  uint8_t seq;     /* frame_seq for the next begin */
  uint16_t closed; /* committed bytes of the last CLOSED segment (0 = none) */
  uint16_t cap;    /* the ops buffer's capacity in bytes */
  uint8_t *buf;    /* the ops buffer */
  /* THE TEXT SEAM's accounting (leafos_sketch.h, "text on the wire"). The
   * two counters are the FRAME's and lk_draw resets them; `face` is the
   * SEGMENT's and reopen() clears it, because a segment that carries text has
   * to declare the face it draws with and the next segment does not inherit
   * the declaration. There is no rotation counter: a rotated run has its own
   * op (0xC2), so rotation is not a loss. */
  uint32_t txt_ops;
  uint32_t txt_dropped;
  uint8_t face;
  /* THE CAPTURE DOOR (leafos_sketch.h): a caller-owned recorder of closed
   * segments. No allocation, no second writer, no pixel path. */
  uint8_t *cap_buf;
  size_t cap_cap;
  size_t cap_len;
  uint8_t cap_over;
  gfx_res_store *res; /* the caller's KDP store, or NULL */
} lk_sketch;

/* The header must leave room for the largest legal op with margin — 1,025 B is
 * the figure leafos_core.h's LK_SKETCH_ARENA_BYTES is sized against, and
 * LK_SKETCH_LARGEST_OP_BYTES states the arithmetic (1,022 B) behind it. */
_Static_assert((((sizeof(lk_sketch) + 7u) / 8u) * 8u) + 1025u <=
                   (size_t)LK_SKETCH_ARENA_BYTES,
               "sketch: the header must leave room for one 255-vertex polygon "
               "op (1,025 B) in the ops arena — raise LK_SKETCH_ARENA_BYTES, "
               "not the header");
_Static_assert(LK_SKETCH_LARGEST_OP_BYTES <= 1025u,
               "sketch: the 1,025 B bound must cover the wire's largest op");

/* THE WHOLE ARENA TAIL, asserted once and by the last region to be carved: a
 * region added after this one must extend this sum, which is how the budget
 * stays a budget. The same sum appears in src/pack.c (pack) and src/user.c
 * (user); this is the end-to-end statement those two cannot make for a region
 * they do not know about. */
_Static_assert((((sizeof(lk_core) + 7u) & ~(size_t)7u)) +
                       (size_t)LK_COLOR_WORK_BYTES +
                       (size_t)LK_COLOR_FB_BYTES +
                       (size_t)LK_MEDALLION_SMALL_BYTES +
                       (size_t)LK_PACK_ARENA_BYTES +
                       (size_t)LK_USER_ARENA_BYTES +
                       (size_t)LK_SKETCH_ARENA_BYTES <=
                   (size_t)LK_CORE_ARENA_BYTES,
               "sketch: lk_core + work + fb + medallion snapshot + pack state "
               "+ user image + the sketch producer must fit "
               "LK_CORE_ARENA_BYTES (the tail's slack is 3,048 B; the sketch "
               "takes 1,536 of it)");

/* Freestanding: no libc, so the first-use clear is a loop of its own. */
static void zero_bytes(uint8_t *p, size_t n) {
  while (n != 0u) {
    *p++ = 0u;
    n -= 1u;
  }
}

/* The core's region, validated and (on first use) initialised in full. NULL for
 * a NULL core. Never re-initialises a region that carries its own signature:
 * the pen mirror and the frame counter must survive across frames. */
static lk_sketch *sketch(lk_core *c) {
  uint8_t *mem;
  lk_sketch *s;
  uint32_t want;
  size_t off;

  if (c == 0)
    return 0;
  mem = lk_sketch_mem(c);
  if (mem == 0)
    return 0;
  s = (lk_sketch *)(void *)mem;
  want = LK_SKETCH_MAGIC ^ (uint32_t)(uintptr_t)s;
  if (s->magic == want && s->back == ~want)
    return s;

  /* FIRST USE. The arena tail is not zeroed (leafos_core.h), so nothing above
   * may be believed: clear the header, then write every field the verbs read,
   * then open the first segment. */
  zero_bytes(mem, sizeof(lk_sketch));
  off = (sizeof(lk_sketch) + 7u) & ~(size_t)7u;
  s->magic = want;
  s->back = ~want;
  s->seq = 0u;
  s->closed = 0u;
  s->txt_ops = 0u;
  s->txt_dropped = 0u;
  s->face = 0u;
  s->cap = (uint16_t)((size_t)LK_SKETCH_ARENA_BYTES - off);
  s->buf = mem + off;
  s->cap_buf = 0;
  s->cap_cap = 0u;
  s->cap_len = 0u;
  s->cap_over = 0u;
  s->res = 0;
  /* The pen's writer pointer is a stable address for the core's lifetime, so
   * it is bound once and every reopen reuses it. */
  lk_pen_init(&s->pen, &s->writer);
  /* Every writer field is written here; a failure (an impossible one, the cap
   * is 1,408 B) leaves the writer closed and every verb reporting FULL. */
  (void)gfx_op_begin(&s->writer, s->buf, (size_t)s->cap, 0u);
  return s;
}

/* Open a segment if the writer is closed. The frame counter advances once per
 * segment, so a segment is a frame the reader can tell apart; it is the core's,
 * so the sequence is a pure function of the calls made. */
static int reopen(lk_sketch *s) {
  if (s->writer.open != 0)
    return GFX_OP_OK;
  s->seq = (s->seq + 1u) & 0xFFu;
  /* A new segment has declared no face: whoever emits text into it declares
   * one first (leafos_sketch.h, the text seam). */
  s->face = 0u;
  return gfx_op_begin(&s->writer, s->buf, (size_t)s->cap, (uint8_t)s->seq);
}

/* A FULL emit flushes the segment and retries the SAME call EXACTLY ONCE; a
 * second FULL is returned to the caller, not swallowed (leafos_sketch.h,
 * "errors are values"). Used only with a single call expression. */
#define LK_SKETCH_RETRY(c, s, call)                                            \
  do {                                                                        \
    rc = (call);                                                              \
    if (rc == GFX_OP_FULL) {                                                  \
      rc = lk_sketch_flush(c);                                                \
      if (rc != GFX_OP_OK)                                                    \
        return rc;                                                            \
      rc = reopen(s);                                                         \
      if (rc != GFX_OP_OK)                                                    \
        return rc;                                                            \
      rc = (call);                                                            \
    }                                                                         \
  } while (0)

/* The three ops a colour-bearing verb is worth, as one unit: the ENABLE (71 or
 * 73, whose colour field is the frozen lossy u16), the exact 8-bit channels
 * (83) OVER that half, then the pen's one alpha (80). The order is the pin's
 * and is stated at `pen_rgb888`: the enable writes the 565 word, so the 8-bit
 * op must follow it. */
static int fill_once(lk_sketch *s, lk_rgba ink) {
  int rc = lk_pen_fill(&s->pen, gfx_rgb565_from_rgba(ink));
  if (rc != GFX_OP_OK)
    return rc;
  rc = lk_pen_rgb888(&s->pen, (uint8_t)LK_PEN_INK_FILL, ink.r, ink.g, ink.b);
  if (rc != GFX_OP_OK)
    return rc;
  return lk_pen_alpha(&s->pen, ink.a);
}

static int stroke_once(lk_sketch *s, lk_rgba ink, uint8_t weight) {
  int rc = lk_pen_stroke(&s->pen, gfx_rgb565_from_rgba(ink), weight);
  if (rc != GFX_OP_OK)
    return rc;
  rc = lk_pen_rgb888(&s->pen, (uint8_t)LK_PEN_INK_STROKE, ink.r, ink.g, ink.b);
  if (rc != GFX_OP_OK)
    return rc;
  return lk_pen_alpha(&s->pen, ink.a);
}

/* A wedge is one state triple plus one draw, and the four are retried as a
 * unit: a segment boundary between them would otherwise leave a stroke stated
 * and the arc it was for in the next segment — correct pixels, but a wedge the
 * caller cannot reason about as one call. Re-emitting the state on the retry
 * is idempotent (the same three ops, the same pen), so this costs bytes in the
 * one case the buffer was nearly full anyway. */
static int wedge_once(lk_sketch *s, int16_t cx, int16_t cy, uint16_t r,
                      uint8_t weight, uint16_t ang0, uint16_t ang1,
                      lk_rgba ink) {
  int rc = stroke_once(s, ink, weight);
  if (rc != GFX_OP_OK)
    return rc;
  return lk_pen_arc(&s->pen, cx, cy, r, ang0, ang1);
}

int lk_fill(lk_core *c, lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, fill_once(s, ink));
  return rc;
}

int lk_no_fill(lk_core *c) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_no_fill(&s->pen));
  return rc;
}

int lk_stroke(lk_core *c, lk_rgba ink, uint8_t weight) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, stroke_once(s, ink, weight));
  return rc;
}

int lk_no_stroke(lk_core *c) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_no_stroke(&s->pen));
  return rc;
}

int lk_ring(lk_core *c, int16_t cx, int16_t cy, uint16_t r) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_ring(&s->pen, cx, cy, r));
  return rc;
}

int lk_arc(lk_core *c, int16_t cx, int16_t cy, uint16_t r, uint16_t ang0_bam,
           uint16_t ang1_bam) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_arc(&s->pen, cx, cy, r, ang0_bam, ang1_bam));
  return rc;
}

int lk_wedge(lk_core *c, int16_t cx, int16_t cy, uint16_t r, uint8_t weight,
             uint16_t ang0_bam, uint16_t ang1_bam, lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s,
                  wedge_once(s, cx, cy, r, weight, ang0_bam, ang1_bam, ink));
  return rc;
}

int lk_ellipse(lk_core *c, int16_t cx, int16_t cy, uint16_t rx, uint16_t ry) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_ellipse(&s->pen, cx, cy, rx, ry));
  return rc;
}

/* THE FILL PEN ON A DISC (op 82). Emitted through the writer the pen is
 * already bound to, because the pen kit has no lk_pen_disc and src/pen.c is not
 * this change's to edit: `gfx_emit_pen_disc` is the pin's own emitter, the same
 * one a lk_pen_* wrapper would call, and the pen's fill colour and alpha reach
 * it through the executor's one pen_paint exactly as `ellipse`'s do. No
 * geometry, no clamp, no predicate: the radius goes to the wire and c_disc owns
 * the lattice (include/leafos/leafos_sketch.h, lk_circle). */
int lk_circle(lk_core *c, int16_t cx, int16_t cy, uint16_t r) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_pen_disc(s->pen.writer, cx, cy, r));
  return rc;
}

/* THE FILL PEN ON A BOX (op 81). Same shape as lk_circle above and for the same
 * reason: `gfx_emit_pen_rect` is the pin's own emitter, the pen kit has no
 * lk_pen_rect and src/pen.c is not this change's to edit, and the rect's ink and
 * alpha reach the rasteriser through the executor's one pen_paint exactly as
 * ellipse's and pen_disc's do. The caller owns the fill state: this verb sets
 * none (leafos_sketch.h, lk_box). */
int lk_box(lk_core *c, int16_t x, int16_t y, uint16_t w, uint16_t h) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_pen_rect(s->pen.writer, x, y, w, h));
  return rc;
}

/* THE EFFECT ON THE WIRE (op 11). Same shape as lk_circle and lk_box above and
 * for the same reason: `gfx_emit_cd_disc` is the pin's own emitter, the pen kit
 * has no lk_pen_cd_disc, and the op reads no pen state — the effect decides
 * every pixel from its eight arguments. So this verb is a transport and an
 * argument order, nothing else: no geometry, no clamp, no arithmetic
 * (include/leafos/leafos_sketch.h, lk_cd_disc). */
int lk_cd_disc(lk_core *c, int16_t cx, int16_t cy, uint16_t radius,
               uint16_t phase_bam, uint16_t light_bam, uint8_t gain,
               uint8_t flags, uint8_t seed) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_cd_disc(s->pen.writer, cx, cy, radius, phase_bam,
                                   light_bam, gain, flags, seed));
  return rc;
}

/* A LINE (op 5), and the ONE place this file widens a colour into an op payload
 * without an op 83 behind it: `line` is colour-bearing and frozen, so
 * gfx_rgb565_from_rgba's word is what draws (the caller's exact 8-bit triple is
 * lost, and the op has no alpha field — leafos_sketch.h, lk_line). No pen state
 * is emitted or read: this op consults neither half. */
int lk_line(lk_core *c, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
            uint8_t width, lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_line(s->pen.writer, x0, y0, x1, y1, width,
                                gfx_rgb565_from_rgba(ink)));
  return rc;
}

/* THE FOUR NATIVE 8-BIT DRAWS (0xC5..0xC8). Each op CARRIES the caller's
 * four channels, so no RGB565 word and no pen state stands between this verb
 * and the engine's own c_line / c_rect_outline / c_point / c_blit_a8. The
 * generated emitter is the only arithmetic here: it writes the pin's field
 * order, and the executor calls the same engine verb a direct producer calls. */
int lk_line_rgba(lk_core *c, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                 lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_line_rgba(s->pen.writer, x0, y0, x1, y1,
                                           ink.r, ink.g, ink.b, ink.a));
  return rc;
}

int lk_rect_outline_rgba(lk_core *c, int16_t x, int16_t y, uint16_t w,
                         uint16_t h, uint8_t t, lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_rect_outline_rgba(
                            s->pen.writer, x, y, w, h, t, ink.r, ink.g, ink.b,
                            ink.a));
  return rc;
}

int lk_point_rgba(lk_core *c, int16_t x, int16_t y, lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_point_rgba(s->pen.writer, x, y, ink.r, ink.g,
                                            ink.b, ink.a));
  return rc;
}

/* A frame-local coverage mask: `cov` has `n` bytes at `stride` per row, and
 * the ink travels in the op, not in a resource or a pen. The caller keeps the
 * mask alive until the emit returns (the emitter copies it into the segment).
 * This verb closes its frame after the emit: a glyph can be hundreds of rows,
 * and a segment that accumulated them could be FULL before END_FRAME could be
 * appended. One row per frame also lands the pixels exactly where a direct
 * blit used to. */
int lk_coverage_blit(lk_core *c, int16_t x, int16_t y, uint16_t w, uint16_t h,
                     uint16_t stride, uint16_t n, lk_rgba ink,
                     const uint8_t *cov) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_coverage_blit(s->pen.writer, x, y, w, h, stride, n,
                                         ink.r, ink.g, ink.b, ink.a, cov));
  if (rc != GFX_OP_OK)
    return rc;
  return lk_sketch_flush(c);
}

int lk_polygon(lk_core *c, const int16_t *xy, uint8_t count) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_polygon(&s->pen, xy, count));
  return rc;
}

/* ── THE TEXT SEAM (leafos_sketch.h, "text on the wire") ─────────────────
 *
 * `text` (0x06) and `text_angle` (0xC2) are emitted HERE and nowhere else,
 * from the run the layout placed, into the segment that is already open: no
 * segment of its own, no second buffer, no new arena region. The one thing
 * this unit owns beyond the emit is the FACE declaration — a segment that
 * carries text has to say which face it means before its first run — and the
 * counter for the runs it could not put on the wire.
 *
 * WHY THE TWO OPS ARE SAFE AND 0x06 IS NOT FREE. The pinned executor DRAWS a
 * `text` op whose size is 1 and refuses every other size BY NAME
 * (gyrfalcon src/ops_exec.c GFX_OP_TEXT), and it refuses `text_angle` at any
 * size because the op's `engine` is NULL — no rotated-text verb exists
 * (ops_exec.c GFX_OP_TEXT_ANGLE). Both refusals are counted and the frame
 * continues, which is what keeps this frame's pixels identical to the
 * pre-seam frame while the wire gains the runs. So the size-1 guard below
 * exists for 0x06 alone: it is the one value this build's executor WOULD
 * paint. No size of 0xC2 can paint here, so 0xC2 has no size guard.
 *
 * THE FACE IS PER SEGMENT, NOT PER FRAME. A page that flushes mid-frame
 * (HOME, before its medallion) opens a SECOND segment, and a segment inherits
 * no state, so that frame declares the face once for each of its segments. */

/* The family the frame names. UTF-8, length-prefixed on the wire; the pin's
 * store keeps it beside the font id, and a store-less executor refuses the op
 * by name rather than pretending a face. */
static const uint8_t k_text_family[] = "PP Neue Montreal";
#define LK_TEXT_FAMILY_BYTES (uint8_t)(sizeof(k_text_family) - 1u)

/* Declare the segment's face if it has not been declared yet. Both text ops
 * route through here, so "one face per segment" is one `if` in one place. */
static int declare_face(lk_sketch *s) {
  int rc;

  if (s->face != 0u)
    return GFX_OP_OK;
  /* font 1, flags 0 (no italic / monospace / atlas), weight 400, fallback
   * 0xFF = the system face. A segment that already carries content ops still
   * gets the declaration AHEAD OF ITS FIRST RUN, in op order, which is what a
   * KDP reader applies; it is the HEAD of every segment whose text comes first
   * (the shipped case: HOME flushes its ring before it draws labels). */
  rc = gfx_emit_font_face(&s->writer, 1u, 0u, 400u, 0xFFu,
                          LK_TEXT_FAMILY_BYTES, k_text_family);
  if (rc != GFX_OP_OK)
    return rc;
  s->face = 1u;
  return GFX_OP_OK;
}

int lk_sketch_text(lk_core *c, int16_t x, int16_t y, uint8_t size,
                   uint16_t colour, const uint8_t *utf8, uint8_t n) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || utf8 == 0 || n == 0u)
    return GFX_OP_BAD_ARG;
  if (size <= 1u)
    return GFX_OP_BAD_ARG; /* the one size the executor would DRAW: never emit */
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  rc = declare_face(s);
  if (rc != GFX_OP_OK)
    return rc;
  rc = gfx_emit_text(&s->writer, x, y, 1u, size, colour, n, utf8);
  if (rc != GFX_OP_OK)
    return rc;
  s->txt_ops += 1u;
  return GFX_OP_OK;
}

int lk_sketch_text_angle(lk_core *c, int16_t x, int16_t y, uint8_t size,
                         uint16_t colour, int16_t angle_bam16,
                         const uint8_t *utf8, uint8_t n) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || utf8 == 0 || n == 0u)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  rc = declare_face(s);
  if (rc != GFX_OP_OK)
    return rc;
  rc = gfx_emit_text_angle(&s->writer, x, y, 1u, size, colour, angle_bam16, n,
                           utf8);
  if (rc != GFX_OP_OK)
    return rc;
  s->txt_ops += 1u;
  return GFX_OP_OK;
}

/* DIRECT WIRE CALLS for a p5-shaped page: no face declaration and no local
 * wrapper in the caller. The new executor owns the palette and the alignment,
 * so this file only transports the caller's values in the generated order. */
int lk_sketch_palette_set(lk_core *c, const lk_rgba *three) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || three == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(
      c, s, gfx_emit_palette_set(s->pen.writer, three[0].r, three[0].g,
                                 three[0].b, three[1].r, three[1].g,
                                 three[1].b, three[2].r, three[2].g,
                                 three[2].b));
  return rc;
}

int lk_sketch_text_styled(lk_core *c, int16_t x, int16_t y, uint8_t size,
                          uint8_t align, uint8_t slot, uint16_t colour,
                          const uint8_t *utf8, uint8_t n) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || utf8 == 0 || n == 0u)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_text_styled(&s->writer, x, y, 1u, size,
                                             align, slot, colour, n, utf8));
  if (rc == GFX_OP_OK)
    s->txt_ops += 1u;
  return rc;
}

int lk_sketch_text_lost(lk_core *c, uint16_t dropped) {
  lk_sketch *s = sketch(c);

  if (s == 0)
    return GFX_OP_BAD_ARG;
  s->txt_dropped += (uint32_t)dropped;
  return GFX_OP_OK;
}

int lk_sketch_text_stats_get(lk_core *c, lk_sketch_text_stats *out) {
  lk_sketch *s = sketch(c);

  if (s == 0 || out == 0)
    return GFX_OP_BAD_ARG;
  out->ops = s->txt_ops;
  out->dropped = s->txt_dropped;
  out->face = s->face;
  return GFX_OP_OK;
}

int lk_sketch_text_reset(lk_core *c) {
  lk_sketch *s = sketch(c);

  if (s == 0)
    return GFX_OP_BAD_ARG;
  s->txt_ops = 0u;
  s->txt_dropped = 0u;
  return GFX_OP_OK;
}

int lk_sketch_flush(lk_core *c) {
  lk_sketch *s = sketch(c);
  size_t len;
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  /* Nothing open: a no-op, NOT an error. `lk_draw` ends every page's draw()
   * with a flush, and a page that already flushed (HOME, before its medallion)
   * or drew only immediate work has nothing to close. */
  if (s->writer.open == 0)
    return GFX_OP_OK;

  rc = gfx_op_end(&s->writer);
  if (rc != GFX_OP_OK)
    return rc;
  len = gfx_op_frame_len(&s->writer);
  /* Record the CLOSED segment before anything else can touch the buffer.
   * The door is all-or-nothing: an overflow is sticky and never writes a
   * partial length, so the recorded stream is always a whole number of
   * frames. No copy happens without an installed door. */
  if (s->cap_buf != 0) {
    size_t i;
    if (s->cap_over != 0u || len > 0xFFFFu ||
        s->cap_len + 2u + len > s->cap_cap) {
      s->cap_over = 1u;
    } else {
      s->cap_buf[s->cap_len] = (uint8_t)(len & 0xFFu);
      s->cap_buf[s->cap_len + 1u] = (uint8_t)((len >> 8) & 0xFFu);
      for (i = 0u; i < len; i++)
        s->cap_buf[s->cap_len + 2u + i] = s->buf[i];
      s->cap_len += 2u + len;
    }
  }
  /* An EMPTY segment is closed and not executed: there is nothing to draw and
   * nothing to pay. It is not reported as the mirror surface either — a
   * consumer asking for "the last frame" means a frame with content in it. */
  if (s->writer.ops == 0) {
    s->closed = 0u;
    return GFX_OP_OK;
  }
  /* A store is a door, not a canvas field: gfx_exec_frame_res with NULL is
   * exactly gfx_exec_frame, so a producer without resources pays nothing. */
  (void)gfx_exec_frame_res(&c->cc, s->res, s->buf, len);
  s->closed = (uint16_t)len;
  return GFX_OP_OK;
}

/* `text_angle` (0xC2) is WIRE INTENT: gyrfalcon classifies it as unsupported
 * and skips it by name. leafOS is the host-side consumer the op table names,
 * so replay renders it here through the core's own MSDF sampler — the same
 * `lk_text_draw_styled` the direct host API uses, with no second rasteriser.
 * The u16 wire colour names one of the three token rows by its RGB565 value;
 * a colour that names none falls to slot 0 (fg).
 */
static uint16_t replay_token_565(const lk_core *c, int slot) {
  const lk_tokens *t = &c->reg.tokens;
  uint8_t r;
  uint8_t g;
  uint8_t b;
  switch (slot) {
  case 0: r = t->fg_r; g = t->fg_g; b = t->fg_b; break;
  case 1: r = t->bg_r; g = t->bg_g; b = t->bg_b; break;
  default: r = t->ac_r; g = t->ac_g; b = t->ac_b; break;
  }
  return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                    ((uint16_t)(g >> 2) << 5) | (uint16_t)(b >> 3));
}

static void replay_msdf_text(lk_core *c, const uint8_t *frame, size_t len) {
  size_t at = (size_t)GFX_WIRE_HEADER_BYTES;
  while (at < len) {
    const gfx_op_layout *layout;
    const uint8_t *payload;
    size_t available;
    size_t size;
    uint8_t opcode = frame[at];
    if (opcode == (uint8_t)GFX_OP_END_FRAME)
      return;
    layout = gfx_op_layout_find(opcode);
    if (layout == 0)
      return; /* the executor already refused the frame; draw nothing */
    payload = frame + at + 1u;
    available = len - at - 1u;
    size = gfx_op_payload_size(layout, payload, available);
    if (size == SIZE_MAX)
      return;
    if (opcode == (uint8_t)GFX_OP_TEXT_ANGLE &&
        size >= (size_t)GFX_OP_TEXT_ANGLE_PAYLOAD) {
      uint8_t n = payload[GFX_OP_TEXT_ANGLE_N_OFF];
      if (n > 0u && size >= (size_t)GFX_OP_TEXT_ANGLE_PAYLOAD + n) {
        uint16_t ink = gfxi_get_u16(payload + GFX_OP_TEXT_ANGLE_COLOUR_OFF);
        uint8_t slot = 0u;
        int s;
        for (s = 0; s < 3; s++) {
          if (replay_token_565(c, s) == ink) {
            slot = (uint8_t)s;
            break;
          }
        }
        (void)lk_text_draw_styled(
            c, (int)gfxi_get_i16(payload + GFX_OP_TEXT_ANGLE_X_OFF),
            (int)gfxi_get_i16(payload + GFX_OP_TEXT_ANGLE_Y_OFF),
            (const char *)(payload + GFX_OP_TEXT_ANGLE_PAYLOAD), (int)n,
            (int)payload[GFX_OP_TEXT_ANGLE_SIZE_OFF],
            gfxi_get_u16(payload + GFX_OP_TEXT_ANGLE_ANGLE_BAM16_OFF),
            slot, 0);
      }
    }
    at += 1u + size;
  }
}

/* The host-written AS ops stream arrives as the SAME segment framing the
 * capture door records. Every segment is validated before it executes, so a
 * truncated or corrupt stream cannot paint half a picture. The resource store
 * is the one this core already owns; a second renderer is not involved. */
int lk_sketch_replay(lk_core *c, const uint8_t *stream, size_t len) {
  lk_sketch *s = sketch(c);
  size_t at = 0u;

  if (s == 0 || stream == 0)
    return GFX_OP_BAD_ARG;
  while (at < len) {
    size_t n;
    gfx_exec_result rc;
    if (len - at < 2u)
      return GFX_OP_BAD_ARG;
    n = (size_t)stream[at] | ((size_t)stream[at + 1u] << 8);
    at += 2u;
    if (n < (size_t)GFX_WIRE_HEADER_BYTES || n > len - at)
      return GFX_OP_BAD_ARG;
    rc = gfx_exec_frame_res(&c->cc, s->res, stream + at, n);
    if (rc.status != GFX_EXEC_OK)
      return -3;
    replay_msdf_text(c, stream + at, n);
    at += n;
  }
  return GFX_OP_OK;
}

int lk_sketch_capture_set(lk_core *c, uint8_t *buf, size_t cap) {
  lk_sketch *s = sketch(c);

  if (s == 0)
    return GFX_OP_BAD_ARG;
  if (buf != 0 && cap < 2u)
    return GFX_OP_BAD_ARG;
  if (s->writer.open != 0) {
    /* A door is installed at a segment boundary. Refuse mid-segment rather
     * than silently discarding a frame the caller may still be drawing. */
    return GFX_OP_NOT_OPEN;
  }
  if (buf == 0) {
    /* DETACH is only a door removal: the writer and its frame sequence belong
     * to the sketch, not to the recorder. Rewinding seq here would make the
     * next real frame reuse a number the mirror already handed a host. */
    s->cap_buf = 0;
    s->cap_cap = 0u;
    s->cap_len = 0u;
    s->cap_over = 0u;
    return GFX_OP_OK;
  }
  s->cap_buf = buf;
  s->cap_cap = cap;
  s->cap_len = 0u;
  s->cap_over = 0u;
  /* A fresh numbered stream: OPEN the first segment at seq 0 so the page's
   * first verb does not pay the reopen increment. The next verb after a flush
   * still advances seq, exactly as it does in every other frame. */
  s->seq = 0u;
  return gfx_op_begin(&s->writer, s->buf, (size_t)s->cap, 0u);
}

size_t lk_sketch_capture_len(const lk_core *c) {
  lk_sketch *s = sketch((lk_core *)c);

  return (s == 0) ? 0u : s->cap_len;
}

int lk_sketch_capture_overflow(const lk_core *c) {
  lk_sketch *s = sketch((lk_core *)c);

  return (s == 0 || s->cap_over != 0u) ? 1 : 0;
}

const uint8_t *lk_sketch_frame(lk_core *c, size_t *len) {
  lk_sketch *s;

  if (len != 0)
    *len = 0u;
  s = sketch(c);
  if (s == 0 || s->closed == 0u)
    return 0;
  if (len != 0)
    *len = (size_t)s->closed;
  return s->buf;
}

/* ── THE RESOURCE DOOR ──────────────────────────────────────────────────
 *
 * The store is never in lk_core (its 263,168 B would triple the arena) and
 * never in a file-scope static on the device: a caller installs its own. The
 * HOST build also owns a small per-core bank so the native runner and the C
 * gates get the migrated wire path; the bank is keyed by core address, so two
 * cores in one process cannot overwrite each other's committed art.
 */
#if LEAFOS_HOST_RESOURCE_STORE
#define LK_HOST_RES_CORES 4
static gfx_res_store g_host_res[LK_HOST_RES_CORES];
static lk_core *g_host_core[LK_HOST_RES_CORES];
#endif

int lk_sketch_res_store(lk_core *c, gfx_res_store *store) {
  lk_sketch *s = sketch(c);

  if (s == 0)
    return GFX_OP_BAD_ARG;
  /* Unlike the capture door this starts no new frame: it changes only which
   * executor the next flush calls, so an open segment is not a refusal. */
  if (store != 0)
    gfx_res_init(store);
  s->res = store;
  return GFX_OP_OK;
}

gfx_res_store *lk_sketch_res_get(lk_core *c) {
  lk_sketch *s = sketch(c);

  return (s == 0) ? 0 : s->res;
}

gfx_res_store *lk_sketch_res_for(lk_core *c) {
  gfx_res_store *res;
#if LEAFOS_HOST_RESOURCE_STORE
  int i;
  int free_slot = -1;
#endif

  if (c == 0)
    return 0;
  res = lk_sketch_res_get(c);
  if (res != 0)
    return res;
#if LEAFOS_HOST_RESOURCE_STORE
  for (i = 0; i < LK_HOST_RES_CORES; i++) {
    if (g_host_core[i] == c)
      return &g_host_res[i];
    if (free_slot < 0 && g_host_core[i] == 0)
      free_slot = i;
  }
  if (free_slot < 0)
    return 0;
  gfx_res_init(&g_host_res[free_slot]);
  g_host_core[free_slot] = c;
  if (lk_sketch_res_store(c, &g_host_res[free_slot]) != GFX_OP_OK)
    return 0;
  return &g_host_res[free_slot];
#else
  return 0;
#endif
}

int lk_sketch_sprite(lk_core *c, uint16_t res, int16_t x, int16_t y,
                     uint16_t w, uint16_t h, uint16_t angle, uint8_t flags,
                     uint8_t dither, uint8_t alpha) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_sprite(s->pen.writer, res, x, y, w, h, angle,
                                  flags, dither, alpha));
  if (rc != GFX_OP_OK)
    return rc;
  return lk_sketch_flush(c);
}

int lk_sketch_image(lk_core *c, uint16_t res, int16_t x, int16_t y,
                    uint16_t w, uint16_t h, uint8_t flags, uint8_t dither,
                    uint8_t alpha) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_image(s->pen.writer, res, x, y, w, h,
                                       flags, dither, alpha));
  if (rc != GFX_OP_OK)
    return rc;
  return lk_sketch_flush(c);
}
