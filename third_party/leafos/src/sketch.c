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
#include "leafos_hsb.h"    /* the byte-facing HSB/HSL authority */
#include "leafos_math.h"   /* lk_mode_adjust: p5 modes resolved before emit */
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

/* The p5 style record, stored in the core's region (never in a static).
 * fill/stroke are producer-side mirrors of the wire's pen state: round_rect,
 * triangle and line need the exact 8-bit ink the pen's 565 word loses. */
#define LK_SKETCH_SCOPE_MAX 8u
typedef struct {
  lk_rgba fill;
  lk_rgba stroke;
  lk_rgba tint;
  uint8_t fill_on;
  uint8_t stroke_on;
  uint8_t stroke_weight;
  uint8_t rect_mode;
  uint8_t ellipse_mode;
  uint8_t image_mode;
  uint8_t colour_mode;
  uint8_t text_font;
  uint8_t text_size;
  uint8_t text_align;
  uint8_t text_slot;
} lk_sketch_style;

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
  /* The replay door's named refusal, per core (never a static). It fits the
   * padding already reserved before cap_buf, so the ops arena's capacity and
   * its exact drop counts do not move. */
  uint32_t replay_flagged;
  /* THE CAPTURE DOOR (leafos_sketch.h): a caller-owned recorder of closed
   * segments. No allocation, no second writer, no pixel path. */
  uint8_t *cap_buf;
  size_t cap_cap;
  size_t cap_len;
  uint8_t cap_over;
  gfx_res_store *res; /* the caller's KDP store, or NULL */
  /* THE p5 STYLE RECORD. The fill/stroke mirrors are the exact bytes the pen
   * verbs put on the wire; the modes and text fields are producer-only. An
   * 8-slot snapshot keeps lk_sketch_push/pop in step with pen push/pop. */
  lk_sketch_style style;
  lk_sketch_style saved[LK_SKETCH_SCOPE_MAX];
  uint8_t depth;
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
 * (user); src/state.c (the state channel, the tail's fifth block) states the
 * whole of it and is where the newest region keeps it honest. */
_Static_assert((((sizeof(lk_core) + 7u) & ~(size_t)7u)) +
                       (size_t)LK_COLOR_WORK_BYTES +
                       (size_t)LK_COLOR_FB_BYTES +
                       (size_t)LK_MEDALLION_SMALL_BYTES +
                       (size_t)LK_PACK_ARENA_BYTES +
                       (size_t)LK_USER_ARENA_BYTES +
                       (size_t)LK_SKETCH_ARENA_BYTES +
                       (size_t)LK_STATE_ARENA_BYTES +
                       (size_t)LK_MOTION_ARENA_BYTES +
                       (size_t)LK_STAGE_ARENA_BYTES <=
                   (size_t)LK_CORE_ARENA_BYTES,
               "sketch: lk_core + work + fb + medallion snapshot + pack state "
               "+ user image + the sketch producer + the state channel + the "
               "motion registry + the stage windows must fit LK_CORE_ARENA_BYTES");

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
  s->replay_flagged = 0u;
  s->cap = (uint16_t)((size_t)LK_SKETCH_ARENA_BYTES - off);
  s->buf = mem + off;
  s->cap_buf = 0;
  s->cap_cap = 0u;
  s->cap_len = 0u;
  s->cap_over = 0u;
  s->res = 0;
  /* The defaults match the canvas' pen (fill ON in black, stroke OFF) and
   * the AS States record for the producer-only fields. Every byte is written
   * here; no verb may read an unset style field on first use. */
  s->style.fill = (lk_rgba){0u, 0u, 0u, 255u};
  s->style.stroke = (lk_rgba){0u, 0u, 0u, 255u};
  s->style.tint = (lk_rgba){255u, 255u, 255u, 255u};
  s->style.fill_on = 1u;
  s->style.stroke_on = 0u;
  s->style.stroke_weight = 0u;
  s->style.rect_mode = (uint8_t)LK_SKETCH_CORNER;
  s->style.ellipse_mode = (uint8_t)LK_SKETCH_CENTER;
  s->style.image_mode = (uint8_t)LK_SKETCH_CORNER;
  s->style.colour_mode = (uint8_t)LK_SKETCH_RGB;
  s->style.text_font = 1u;
  s->style.text_size = 1u;
  s->style.text_align = (uint8_t)LK_SKETCH_LEFT;
  s->style.text_slot = 0u;
  s->depth = 0u;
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
  return lk_pen_style_fill(&s->pen, ink);
}

static int stroke_once(lk_sketch *s, lk_rgba ink, uint8_t weight) {
  return lk_pen_style_stroke(&s->pen, ink, weight);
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
  if (rc == GFX_OP_OK) {
    s->style.fill = ink;
    s->style.fill_on = 1u;
  }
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
  if (rc == GFX_OP_OK)
    s->style.fill_on = 0u;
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
  if (rc == GFX_OP_OK) {
    s->style.stroke = ink;
    s->style.stroke_on = 1u;
    s->style.stroke_weight = weight;
  }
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
  if (rc == GFX_OP_OK)
    s->style.stroke_on = 0u;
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
  if (s->style.fill_on == 0u)
    return GFX_OP_OK; /* v6 ellipse is fill-only: noFill emits nothing */
  LK_SKETCH_RETRY(c, s, lk_pen_ellipse(&s->pen, cx, cy, rx, ry));
  return rc;
}

/* THE FILL ON A DISC. Wire v6 retired `circle` into the one ellipse row, so
 * this verb sends the same radius twice and reads the ink from the style
 * record. That keeps the `no_fill` gate here, to the producer, where the style
 * lives: a page that called no_fill emits nothing rather than a draw it
 * expects to be suppressed.
 *
 * Byte identity is kept by the executor, not here: rx == ry is the same
 * integer lattice c_disc used. No geometry, no clamp, no predicate. */
int lk_circle(lk_core *c, int16_t cx, int16_t cy, uint16_t r) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  if (s->style.fill_on == 0u)
    return GFX_OP_OK; /* p5's fill is off: nothing to draw, nothing to emit */
  LK_SKETCH_RETRY(c, s, gfx_emit_ellipse(s->pen.writer, cx, cy, r, r));
  return rc;
}

/* THE FILL ON A BOX. Same collapse as lk_circle above: the v6 rect row is the
 * only box row, the style record supplies the ink, and the no_fill gate is
 * producer-side. The caller still owns the fill STATE (leafos_sketch.h,
 * lk_box) — this verb reads it, it does not change it. */
int lk_box(lk_core *c, int16_t x, int16_t y, uint16_t w, uint16_t h) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  if (s->style.fill_on == 0u)
    return GFX_OP_OK;
  LK_SKETCH_RETRY(c, s, gfx_emit_rect(s->pen.writer, x, y, w, h, 0u));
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

/* A LINE (op 0x10) is geometry only: ink and width ride in the v6 style
 * record emitted immediately before it. */
int lk_line(lk_core *c, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
            uint8_t width, lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_style_stroke(&s->pen, ink, width));
  LK_SKETCH_RETRY(c, s, gfx_emit_line(s->pen.writer, x0, y0, x1, y1));
  return rc;
}

/* THE NATIVE 8-BIT DRAWS (0xC5..0xC8 are retired): the v6 style op carries
 * the exact four channels; the generated emitters write geometry only. */
int lk_line_rgba(lk_core *c, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                 lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;
  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_style_stroke(&s->pen, ink, 1u));
  LK_SKETCH_RETRY(c, s, gfx_emit_line(s->pen.writer, x0, y0, x1, y1));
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
  LK_SKETCH_RETRY(c, s, lk_pen_style_stroke(&s->pen, ink, t));
  /* The unified rect reads BOTH style bits; this verb promises an outline, so
   * the fill bit is off across the draw and restored after it. */
  LK_SKETCH_RETRY(c, s, lk_pen_no_fill(&s->pen));
  LK_SKETCH_RETRY(c, s, gfx_emit_rect(s->pen.writer, x, y, w, h, 0u));
  if (s->style.fill_on != 0u)
    LK_SKETCH_RETRY(c, s, lk_pen_style_fill(&s->pen, s->style.fill));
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
  /* v6 point reads the STROKE ink and requires weight > 0; the old fill-only
   * setter would leave the op a counted, named skip. */
  LK_SKETCH_RETRY(c, s, lk_pen_style_stroke(&s->pen, ink, 1u));
  LK_SKETCH_RETRY(c, s, gfx_emit_point(s->pen.writer, x, y));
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
  LK_SKETCH_RETRY(c, s, lk_pen_style_fill(&s->pen, ink));
  LK_SKETCH_RETRY(c, s, gfx_emit_coverage_blit(s->pen.writer, x, y, w, h,
                                              stride, n, 0u, cov));
  if (rc != GFX_OP_OK)
    return rc;
  return lk_sketch_flush(c);
}

/* No libc in the freestanding module: compare the 18 scalar fields here,
 * not with memcmp from a header the wasm build cannot include. */
static int style_same(const lk_pen_style_v6 *a, const lk_pen_style_v6 *b) {
  return a->mask == b->mask && a->fill_r == b->fill_r &&
         a->fill_g == b->fill_g && a->fill_b == b->fill_b &&
         a->fill_a == b->fill_a && a->stroke_r == b->stroke_r &&
         a->stroke_g == b->stroke_g && a->stroke_b == b->stroke_b &&
         a->stroke_a == b->stroke_a && a->text_r == b->text_r &&
         a->text_g == b->text_g && a->text_b == b->text_b &&
         a->text_a == b->text_a &&
         a->stroke_weight == b->stroke_weight &&
         a->text_stroke_weight == b->text_stroke_weight &&
         a->cap == b->cap && a->join == b->join && a->blend == b->blend;
}

int lk_sketch_style_v6(const lk_core *c, lk_pen_style_v6 *out) {
  /* The region accessor takes a mutable core (it opens regions on first
   * use); this read-only door never writes through the cast. */
  const lk_sketch *s = sketch((lk_core *)(uintptr_t)c);

  if (c == 0 || s == 0 || out == 0)
    return GFX_OP_BAD_ARG;
  *out = s->pen.style;
  return GFX_OP_OK;
}

int lk_coverage_blit_ink(lk_core *c, int16_t x, int16_t y, uint16_t w,
                         uint16_t h, uint16_t stride, uint16_t n,
                         uint8_t slot, lk_rgba ink, const uint8_t *cov) {
  lk_sketch *s = sketch(c);
  lk_pen_style_v6 saved;
  int rc;

  if (s == 0 || cov == 0 || slot > 2u)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  saved = s->pen.style;
  if (slot == 2u) {
    /* The v6 style record's THIRD ink. No new paint source: the executor
     * reads c_pen_text_stroke_rgba, so the row and the style cannot disagree.
     */
    s->pen.style.text_r = ink.r;
    s->pen.style.text_g = ink.g;
    s->pen.style.text_b = ink.b;
    s->pen.style.text_a = ink.a;
    s->pen.style.mask =
        (uint8_t)(s->pen.style.mask | (uint8_t)LK_STYLE_TEXT_STROKE_ON);
    rc = lk_pen_style_apply(&s->pen);
  } else if (slot == 1u) {
    rc = lk_pen_style_stroke(&s->pen, ink, s->pen.style.stroke_weight);
  } else {
    rc = lk_pen_style_fill(&s->pen, ink);
  }
  if (rc == GFX_OP_OK)
    rc = gfx_emit_coverage_blit(s->pen.writer, x, y, w, h, stride, n,
                                slot, cov);
  /* Restore the MIRROR, and the canvas with it: only this row carries the
   * extra ink bit. The restore emit is part of the same frame as the blit. */
  if (style_same(&saved, &s->pen.style) == 0) {
    int restored = lk_pen_style_apply(&s->pen);
    s->pen.style = saved;
    if (rc == GFX_OP_OK)
      rc = restored;
  }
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
  if (s->style.fill_on == 0u)
    return GFX_OP_OK; /* v6 polygon is fill-only */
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
 * WIRE v7: one 0xD0 row carries the BAM16 angle and a true Q8 em; the
 * `size <= 1` guard is the producer-side floor for this whole-pixel door.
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

  if (s == 0 || utf8 == 0 || n == 0u || n > (uint8_t)GFX_OP_TEXT_N_MAX)
    return GFX_OP_BAD_ARG;
  if (size <= 1u)
    return GFX_OP_BAD_ARG; /* the one size the executor would DRAW: never emit */
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  rc = declare_face(s);
  if (rc != GFX_OP_OK)
    return rc;
  /* v7 text is ONE op: a real BAM16 angle, em Q8, LEFT align, no tracking or
   * word spacing and no flags. The legacy size is whole pixels, so em_q8 is
   * that integer scaled once here, at the producer. */
  rc = lk_pen_style_fill(&s->pen, gfx_rgb565_to_rgba(colour));
  if (rc != GFX_OP_OK)
    return rc;
  rc = gfx_emit_text(&s->writer, x, y, 0u, (uint16_t)size << 8, 1u,
                     (uint8_t)LK_SKETCH_LEFT, n, 0, 0, 0u, utf8);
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

  if (s == 0 || utf8 == 0 || n == 0u || n > (uint8_t)GFX_OP_TEXT_N_MAX)
    return GFX_OP_BAD_ARG;
  /* v7 carries the angle in the run itself: no second rotated op. */
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  rc = declare_face(s);
  if (rc != GFX_OP_OK)
    return rc;
  rc = lk_pen_style_fill(&s->pen, gfx_rgb565_to_rgba(colour));
  if (rc != GFX_OP_OK)
    return rc;
  rc = gfx_emit_text(&s->writer, x, y, (uint16_t)angle_bam16,
                     (uint16_t)size << 8, 1u, 0u, n, 0, 0, 0u, utf8);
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
  LK_SKETCH_RETRY(c, s, lk_pen_style_fill(&s->pen, three[0]));
  LK_SKETCH_RETRY(c, s, lk_pen_style_stroke(&s->pen, three[1], 0u));
  LK_SKETCH_RETRY(c, s, lk_pen_style_text(&s->pen, three[2]));
  return rc;
}

int lk_sketch_text_styled(lk_core *c, int16_t x, int16_t y, uint8_t size,
                          uint8_t align, uint8_t slot, uint16_t colour,
                          const uint8_t *utf8, uint8_t n) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || utf8 == 0 || n == 0u || n > (uint8_t)GFX_OP_TEXT_N_MAX)
    return GFX_OP_BAD_ARG;
  (void)slot; /* v6 has one face ink; a palette slot is no longer on the wire */
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_style_fill(&s->pen,
                                         gfx_rgb565_to_rgba(colour)));
  LK_SKETCH_RETRY(c, s, gfx_emit_text(&s->writer, x, y, 0u,
                                     (uint16_t)size << 8, 1u, align, n,
                                     0, 0, 0u, utf8));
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

/* The host-written AS ops stream arrives as the SAME segment framing the
 * capture door records. Every segment is validated before it executes, so a
 * truncated or corrupt stream cannot paint half a picture. The resource store
 * is the one this core already owns; a second renderer is not involved. */
static int replay_check_framing(lk_sketch *s, const uint8_t *stream,
                                size_t len) {
  size_t at = 0u;

  while (at < len) {
    size_t n;
    if (len - at < 2u)
      return GFX_OP_BAD_ARG;
    n = (size_t)stream[at] | ((size_t)stream[at + 1u] << 8);
    at += 2u;
    if (n < (size_t)GFX_WIRE_HEADER_BYTES || n > len - at)
      return GFX_OP_BAD_ARG;
    /* KDP_FLAG_EXTENSIONS is bit 0. Refuse the whole stream by name before
     * any frame executes: this host is flag-blind, and the header is outside
     * the CRC, so a flipped flag is not covered by the frame's checksum. */
    if ((stream[at + GFX_WIRE_HDR_FLAGS] & 0x01u) != 0u) {
      s->replay_flagged += 1u;
      return LK_SKETCH_REPLAY_REFUSED_FLAGGED;
    }
    at += n;
  }
  return GFX_OP_OK;
}

int lk_sketch_replay_stats_get(const lk_core *c, lk_sketch_replay_stats *out) {
  lk_sketch *s = sketch((lk_core *)c);

  if (s == 0 || out == 0)
    return GFX_OP_BAD_ARG;
  out->flagged = s->replay_flagged;
  out->reason = (s->replay_flagged != 0u)
                    ? LK_SKETCH_REPLAY_FLAGGED_REASON
                    : 0;
  return GFX_OP_OK;
}

int lk_sketch_replay(lk_core *c, const uint8_t *stream, size_t len) {
  lk_sketch *s = sketch(c);
  size_t at = 0u;
  int rc;

  if (s == 0 || stream == 0)
    return GFX_OP_BAD_ARG;
  rc = replay_check_framing(s, stream, len);
  if (rc != GFX_OP_OK)
    return rc;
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
  /* KDP v3: `sprite` (0xC9) retired into `image` (0xCA), which now carries the
   * angle. The angle selects the sampler, so this emits the rotated branch at
   * the LOD's own box — exactly what the sprite op drew before the merge. */
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_image(s->pen.writer, res, x, y, w, h, angle,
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
  /* angle 0: the scaled branch. lk_sketch_sprite above is the rotated one. */
  LK_SKETCH_RETRY(c, s, gfx_emit_image(s->pen.writer, res, x, y, w, h, 0u,
                                       flags, dither, alpha));
  if (rc != GFX_OP_OK)
    return rc;
  return lk_sketch_flush(c);
}

/* ── THE p5 SURFACE (additive) ──────────────────────────────────────────
 *
 * Every new verb below appends exactly one generated op. Mode resolution and
 * narrowing live here, because the wire's i16/u16 fields must never inherit a
 * p5 negative extent; no existing verb's bytes or call site change.
 */

static int16_t wire_i16(int32_t v) {
  uint32_t u = (uint32_t)v;

  /* Two's-complement narrowing without casting an out-of-range unsigned word
   * to a signed type (which is implementation-defined in C). */
  return (u & 0x8000u) ? (int16_t)((int32_t)(u & 0xFFFFu) - 0x10000)
                      : (int16_t)(u & 0xFFFFu);
}

static uint16_t wire_u16(int32_t v) {
  return (uint16_t)(uint32_t)v;
}

static int32_t extent_i32(int32_t v) {
  int64_t m = (v < 0) ? -(int64_t)v : (int64_t)v;

  return (int32_t)((m > INT32_MAX) ? (int64_t)INT32_MAX : m);
}

static int mode_ok(uint8_t mode) {
  return mode <= (uint8_t)LK_SKETCH_CENTER;
}

/* The style setters are state-only: they never open or touch a segment. */
int lk_sketch_rect_mode(lk_core *c, uint8_t mode) {
  lk_sketch *s = sketch(c);

  if (s == 0 || !mode_ok(mode))
    return GFX_OP_BAD_ARG;
  s->style.rect_mode = mode;
  return GFX_OP_OK;
}

int lk_sketch_ellipse_mode(lk_core *c, uint8_t mode) {
  lk_sketch *s = sketch(c);

  if (s == 0 || !mode_ok(mode))
    return GFX_OP_BAD_ARG;
  s->style.ellipse_mode = mode;
  return GFX_OP_OK;
}

int lk_sketch_image_mode(lk_core *c, uint8_t mode) {
  lk_sketch *s = sketch(c);

  if (s == 0 || !mode_ok(mode))
    return GFX_OP_BAD_ARG;
  s->style.image_mode = mode;
  return GFX_OP_OK;
}

int lk_sketch_colour_mode(lk_core *c, uint8_t mode) {
  lk_sketch *s = sketch(c);

  if (s == 0 || mode > (uint8_t)LK_SKETCH_HSL)
    return GFX_OP_BAD_ARG;
  s->style.colour_mode = mode;
  return GFX_OP_OK;
}

int lk_sketch_text_font(lk_core *c, uint8_t font) {
  lk_sketch *s = sketch(c);

  if (s == 0)
    return GFX_OP_BAD_ARG;
  s->style.text_font = font;
  return GFX_OP_OK;
}

int lk_sketch_text_size(lk_core *c, uint8_t size) {
  lk_sketch *s = sketch(c);

  if (s == 0)
    return GFX_OP_BAD_ARG;
  s->style.text_size = size;
  return GFX_OP_OK;
}

int lk_sketch_text_align(lk_core *c, uint8_t align) {
  lk_sketch *s = sketch(c);

  if (s == 0 || align > (uint8_t)LK_SKETCH_RIGHT)
    return GFX_OP_BAD_ARG;
  s->style.text_align = align;
  return GFX_OP_OK;
}

int lk_sketch_text_slot(lk_core *c, uint8_t slot) {
  lk_sketch *s = sketch(c);

  if (s == 0)
    return GFX_OP_BAD_ARG;
  s->style.text_slot = slot;
  return GFX_OP_OK;
}

int lk_sketch_tint(lk_core *c, lk_rgba tint) {
  lk_sketch *s = sketch(c);

  if (s == 0)
    return GFX_OP_BAD_ARG;
  s->style.tint = tint;
  return GFX_OP_OK;
}

int lk_sketch_push(lk_core *c) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || s->depth >= (uint8_t)LK_SKETCH_SCOPE_MAX)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_push(&s->pen));
  if (rc != GFX_OP_OK)
    return rc;
  s->saved[s->depth] = s->style;
  s->depth++;
  return GFX_OP_OK;
}

int lk_sketch_pop(lk_core *c) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || s->depth == 0u)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_pop(&s->pen));
  if (rc != GFX_OP_OK)
    return rc;
  s->depth--;
  s->style = s->saved[s->depth];
  return GFX_OP_OK;
}

/* The two transport verbs below carry caller-built matrix bytes; the five p5
 * doors compose in the CALLER's matrix and call the same emitter. No second
 * mirror lives in the core: the caller owns the matrix the way the AS façade
 * does, and push/pop are the caller's to scope. The FULL retry rule is the
 * push verb's, so a retry re-emits into the reopened segment.
 */
int lk_sketch_transform(lk_core *c, const uint8_t *matrix36) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || matrix36 == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_transform(s->pen.writer, matrix36));
  return rc;
}

int lk_sketch_transform_reset(lk_core *c) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_transform_reset(s->pen.writer));
  return rc;
}

/* One Q16 coefficient stays inside 2^30 so two products and a sum fit int64.
 * A composed word outside int32 is refused by compose below, never wrapped. */
#define LK_SKETCH_Q16_LIMIT ((int32_t)1 << 30)

static int q16_ok(int32_t v) {
  return v >= -LK_SKETCH_Q16_LIMIT && v <= LK_SKETCH_Q16_LIMIT;
}

static int32_t q16_term(int32_t u, int32_t v) {
  return (int32_t)(((int64_t)u * (int64_t)v) >> 16);
}

static void put_i32(uint8_t *p, int32_t v) {
  uint32_t u = (uint32_t)v;
  p[0] = (uint8_t)u;
  p[1] = (uint8_t)(u >> 8);
  p[2] = (uint8_t)(u >> 16);
  p[3] = (uint8_t)(u >> 24);
}

/* The pin's word order: a, c, e, b, d, f, 0, 0, ONE. The first three words
 * are the first ROW, so e/f are the translation column. */
static int emit_xform(lk_core *c, lk_sketch *s, const lk_xform *m) {
  uint8_t blob[36];
  int rc;

  put_i32(blob + 0, m->a); put_i32(blob + 4, m->c);
  put_i32(blob + 8, m->e); put_i32(blob + 12, m->b);
  put_i32(blob + 16, m->d); put_i32(blob + 20, m->f);
  put_i32(blob + 24, 0); put_i32(blob + 28, 0);
  put_i32(blob + 32, 65536);
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_transform(s->pen.writer, blob));
  return rc;
}

/* p5 composes in call order: M = M * N. Read every old word into the result
 * before writing the caller's matrix, and check all six before emitting. */
static int compose_xform(lk_core *c, lk_sketch *s, lk_xform *m, lk_xform n) {
  int64_t w0 = (int64_t)q16_term(m->a, n.a) + q16_term(m->c, n.b);
  int64_t w1 = (int64_t)q16_term(m->a, n.c) + q16_term(m->c, n.d);
  int64_t w2 = (int64_t)q16_term(m->a, n.e) + q16_term(m->c, n.f) + m->e;
  int64_t w3 = (int64_t)q16_term(m->b, n.a) + q16_term(m->d, n.b);
  int64_t w4 = (int64_t)q16_term(m->b, n.c) + q16_term(m->d, n.d);
  int64_t w5 = (int64_t)q16_term(m->b, n.e) + q16_term(m->d, n.f) + m->f;
  lk_xform r;

  if (w0 < INT32_MIN || w0 > INT32_MAX || w1 < INT32_MIN || w1 > INT32_MAX ||
      w2 < INT32_MIN || w2 > INT32_MAX || w3 < INT32_MIN || w3 > INT32_MAX ||
      w4 < INT32_MIN || w4 > INT32_MAX || w5 < INT32_MIN || w5 > INT32_MAX)
    return GFX_OP_BAD_ARG;
  r.a = (int32_t)w0; r.c = (int32_t)w1; r.e = (int32_t)w2;
  r.b = (int32_t)w3; r.d = (int32_t)w4; r.f = (int32_t)w5;
  *m = r;
  return emit_xform(c, s, m);
}

static int xform_args_ok(int32_t a, int32_t b, int32_t c, int32_t d,
                         int32_t e, int32_t f) {
  return q16_ok(a) && q16_ok(b) && q16_ok(c) && q16_ok(d) &&
         q16_ok(e) && q16_ok(f);
}

static lk_xform xform_at(int32_t a, int32_t b, int32_t c, int32_t d,
                         int32_t e, int32_t f) {
  lk_xform n;
  n.a = a; n.b = b; n.c = c; n.d = d; n.e = e; n.f = f;
  return n;
}

int lk_sketch_translate(lk_core *c, lk_xform *m, int32_t x_q16, int32_t y_q16) {
  lk_sketch *s = sketch(c);

  if (s == 0 || m == 0 ||
      !xform_args_ok(65536, 0, 0, 65536, x_q16, y_q16))
    return GFX_OP_BAD_ARG;
  return compose_xform(c, s, m, xform_at(65536, 0, 0, 65536, x_q16, y_q16));
}

int lk_sketch_rotate(lk_core *c, lk_xform *m, int32_t angle_bam16) {
  lk_sketch *s = sketch(c);
  int32_t sin_q16, cos_q16;

  if (s == 0 || m == 0 || angle_bam16 < 0 || angle_bam16 > 65535)
    return GFX_OP_BAD_ARG;
  lk_bam_sincos(angle_bam16, &sin_q16, &cos_q16);
  return compose_xform(c, s, m,
                       xform_at(cos_q16, sin_q16, -sin_q16, cos_q16, 0, 0));
}

int lk_sketch_scale(lk_core *c, lk_xform *m, int32_t scale_q8) {
  lk_sketch *s = sketch(c);
  int32_t q;

  if (s == 0 || m == 0 || scale_q8 < 1 || scale_q8 > 32767)
    return GFX_OP_BAD_ARG;
  q = scale_q8 << 8;
  return compose_xform(c, s, m, xform_at(q, 0, 0, q, 0, 0));
}

int lk_sketch_shear(lk_core *c, lk_xform *m, int32_t x_q16, int32_t y_q16) {
  lk_sketch *s = sketch(c);

  if (s == 0 || m == 0 ||
      !xform_args_ok(65536, y_q16, x_q16, 65536, 0, 0))
    return GFX_OP_BAD_ARG;
  return compose_xform(c, s, m, xform_at(65536, y_q16, x_q16, 65536, 0, 0));
}

int lk_sketch_reset_matrix(lk_core *c, lk_xform *m) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || m == 0)
    return GFX_OP_BAD_ARG;
  *m = lk_xform_identity;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_transform_reset(s->pen.writer));
  return rc;
}

/* ── textWidth: measure, never guess ────────────────────────────────────
 * The bound face IS the authority. One pen walk in 1/256 font units, one
 * integer conversion to Q16 pixels — the same grid src/text.c uses — so an
 * aligned run and this width answer from the same arithmetic. A malformed
 * scalar, a glyph the face does not carry, or an over-long line is refused,
 * not skipped: a shorter measured line would be a wrong picture.
 */
#define LK_SKETCH_WIDTH_PEN_CLAMP ((int64_t)1 << 38)

static int width_scalar(const uint8_t *s, int len, int *at, uint32_t *cp) {
  uint8_t lead = s[*at];
  uint32_t v;
  int need, i;

  if (lead < 0x80u) {
    *cp = lead;
    *at += 1;
    return 1;
  }
  if ((lead & 0xe0u) == 0xc0u) {
    if (lead < 0xc2u) return 0;
    need = 1; v = lead & 0x1fu;
  } else if ((lead & 0xf0u) == 0xe0u) {
    need = 2; v = lead & 0x0fu;
  } else if ((lead & 0xf8u) == 0xf0u) {
    if (lead > 0xf4u) return 0;
    need = 3; v = lead & 0x07u;
  } else {
    return 0;
  }
  if (*at + need >= len)
    return 0;
  for (i = 1; i <= need; i++) {
    uint8_t cont = s[*at + i];
    if ((cont & 0xc0u) != 0x80u)
      return 0;
    v = (v << 6) | (uint32_t)(cont & 0x3fu);
  }
  if ((need == 1 && v < 0x80u) || (need == 2 &&
      (v < 0x800u || (v >= 0xd800u && v <= 0xdfffu))) ||
      (need == 3 && (v < 0x10000u || v > 0x10ffffu)))
    return 0;
  *cp = v;
  *at += need + 1;
  return 1;
}

static const sepia_glyph_t *width_glyph(const sepia_font_t *m, uint32_t cp) {
  uint32_t lo = 0, hi = m->glyph_count, mid;

  while (lo < hi) {
    mid = lo + (hi - lo) / 2u;
    if ((uint32_t)m->glyphs[mid].codepoint == cp)
      return &m->glyphs[mid];
    if ((uint32_t)m->glyphs[mid].codepoint < cp)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return 0;
}

static int32_t width_kern(const sepia_font_t *m, uint32_t left, uint32_t right) {
  uint32_t lo = 0, hi = m->kern_count, mid;
  uint64_t key = ((uint64_t)left << 16) | right;

  if (m->kerns == 0 || hi == 0)
    return 0;
  while (lo < hi) {
    uint64_t k;
    mid = lo + (hi - lo) / 2u;
    k = ((uint64_t)m->kerns[mid].left_cp << 16) | m->kerns[mid].right_cp;
    if (k == key)
      return m->kerns[mid].kern_fu;
    if (k < key)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return 0;
}

int lk_sketch_text_width(lk_core *c, const uint8_t *utf8, int len,
                         int em_q8, int32_t *out_q16) {
  const sepia_font_t *m;
  int64_t pen = 0, width;
  uint32_t prev = 0;
  int have = 0, at = 0, count = 0;

  if (c == 0 || out_q16 == 0 || utf8 == 0 || len < 0 ||
      em_q8 < 1 || em_q8 > 255 * 256)
    return GFX_OP_BAD_ARG;
  m = c->text_metrics;
  if (m == 0 || m->glyphs == 0 || m->glyph_count == 0 ||
      m->upm < LK_TEXT_UPM_MIN || m->upm > LK_TEXT_UPM_MAX ||
      (m->kern_count > 0 && m->kerns == 0))
    return GFX_OP_BAD_ARG;
  while (at < len) {
    uint32_t cp;
    const sepia_glyph_t *g;

    if (!width_scalar(utf8, len, &at, &cp))
      return GFX_OP_BAD_ARG;
    g = width_glyph(m, cp);
    if (g == 0 || ++count > LK_TEXT_MAX_RUNS)
      return GFX_OP_BAD_ARG;
    if (have) {
      if (prev <= 0xffffu && cp <= 0xffffu)
        pen += (int64_t)width_kern(m, prev, cp) * 256;
      pen = lk_clamp_i64(pen, -LK_SKETCH_WIDTH_PEN_CLAMP,
                         LK_SKETCH_WIDTH_PEN_CLAMP);
    }
    pen += (int64_t)g->adv_fu * 256;
    pen = lk_clamp_i64(pen, -LK_SKETCH_WIDTH_PEN_CLAMP,
                       LK_SKETCH_WIDTH_PEN_CLAMP);
    prev = cp;
    have = 1;
  }
  /* One conversion, truncating toward zero: em_q8/256 pixels per em, with
   * the Q8 remainder kept as a fraction so a 125 px run is exact. */
  width = (pen * (int64_t)(em_q8 >> 8) * 65536 +
           pen * (int64_t)(em_q8 & 255) * 256) /
          ((int64_t)m->upm * 256);
  if (width < INT32_MIN || width > INT32_MAX)
    return GFX_OP_BAD_ARG;
  *out_q16 = (int32_t)width;
  return GFX_OP_OK;
}

lk_rgba lk_sketch_color(const lk_core *c, uint8_t r, uint8_t g, uint8_t b,
                        uint8_t a) {
  lk_sketch *s = sketch((lk_core *)c);
  lk_rgba black = {0u, 0u, 0u, 255u};

  if (s == 0)
    return black;
  if (s->style.colour_mode == (uint8_t)LK_SKETCH_HSB)
    return lk_hsb_to_rgba_byte(r, g, b, a);
  if (s->style.colour_mode == (uint8_t)LK_SKETCH_HSL)
    return lk_hsl_to_rgba_byte(r, g, b, a);
  black.r = r;
  black.g = g;
  black.b = b;
  black.a = a;
  return black;
}

int lk_sketch_rect(lk_core *c, int32_t x, int32_t y, int32_t w, int32_t h,
                   int32_t radius) {
  lk_sketch *s = sketch(c);
  lk_mode_box box;
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  lk_mode_adjust(x, y, w, h, s->style.rect_mode, &box);
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  /* The one v6 rect row carries both inks: the style mask decides what the
   * engine fills and strokes in a single bounded pass. Neither bit emits
   * nothing. */
  if (s->style.fill_on == 0u && s->style.stroke_on == 0u)
    return rc;
  if (s->style.stroke_on != 0u)
    LK_SKETCH_RETRY(c, s, lk_pen_style_stroke(&s->pen, s->style.stroke,
                                            s->style.stroke_weight));
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_rect(s->pen.writer, wire_i16(box.x),
                                wire_i16(box.y), wire_u16(box.w),
                                wire_u16(box.h), (uint8_t)radius));
  return rc;
}

int lk_sketch_circle_d(lk_core *c, int32_t cx, int32_t cy, int32_t d) {
  lk_sketch *s = sketch(c);
  lk_mode_box box;
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  if (s->style.fill_on == 0u)
    return GFX_OP_OK;
  if (s->style.ellipse_mode == (uint8_t)LK_SKETCH_CENTER) {
    LK_SKETCH_RETRY(c, s,
                    gfx_emit_ellipse(s->pen.writer, wire_i16(cx),
                                     wire_i16(cy),
                                     wire_u16(extent_i32(d) / 2),
                                     wire_u16(extent_i32(d) / 2)));
    return rc;
  }
  lk_mode_adjust(cx, cy, d, d, s->style.ellipse_mode, &box);
  if (box.w == box.h) {
    LK_SKETCH_RETRY(c, s,
                    gfx_emit_ellipse(s->pen.writer,
                                     wire_i16((int32_t)((int64_t)box.x + box.w / 2)),
                                     wire_i16((int32_t)((int64_t)box.y + box.h / 2)),
                                     wire_u16(box.w / 2), wire_u16(box.w / 2)));
  } else {
    LK_SKETCH_RETRY(c, s,
                    gfx_emit_ellipse(s->pen.writer,
                                     wire_i16((int32_t)((int64_t)box.x + box.w / 2)),
                                     wire_i16((int32_t)((int64_t)box.y + box.h / 2)),
                                     wire_u16(box.w / 2), wire_u16(box.h / 2)));
  }
  return rc;
}

int lk_sketch_ellipse(lk_core *c, int32_t cx, int32_t cy, int32_t w,
                      int32_t h) {
  lk_sketch *s = sketch(c);
  lk_mode_box box;
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  lk_mode_adjust(cx, cy, w, h, s->style.ellipse_mode, &box);
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  if (s->style.fill_on == 0u)
    return GFX_OP_OK;
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_ellipse(s->pen.writer,
                                   wire_i16((int32_t)((int64_t)box.x + box.w / 2)),
                                   wire_i16((int32_t)((int64_t)box.y + box.h / 2)),
                                   wire_u16(box.w / 2), wire_u16(box.h / 2)));
  return rc;
}

int lk_sketch_arc(lk_core *c, int32_t cx, int32_t cy, int32_t w, int32_t h,
                  uint16_t a0_bam, uint16_t a1_bam) {
  lk_sketch *s = sketch(c);
  lk_mode_box box;
  int rc;
  int32_t radius;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  lk_mode_adjust(cx, cy, w, h, s->style.ellipse_mode, &box);
  radius = (box.w > box.h) ? box.w : box.h;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_arc(s->pen.writer,
                               wire_i16((int32_t)((int64_t)box.x + box.w / 2)),
                               wire_i16((int32_t)((int64_t)box.y + box.h / 2)),
                               wire_u16(radius / 2), a0_bam, a1_bam));
  return rc;
}

/* line reads the p5 pen state: the exact 8-bit stroke when the stroke is set,
 * otherwise the fill. The pen's RGB565 mirror would lose channels here, so
 * lk_stroke/lk_fill keep the byte twins beside it in the style record. */
int lk_sketch_line(lk_core *c, int32_t x0, int32_t y0, int32_t x1,
                   int32_t y1) {
  lk_sketch *s = sketch(c);
  lk_rgba ink;
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  ink = (s->style.stroke_on != 0u) ? s->style.stroke : s->style.fill;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, lk_pen_style_stroke(&s->pen, ink, 1u));
  LK_SKETCH_RETRY(c, s, gfx_emit_line(s->pen.writer, wire_i16(x0),
                                     wire_i16(y0), wire_i16(x1),
                                     wire_i16(y1)));
  return rc;
}

int lk_sketch_triangle(lk_core *c, int32_t x0, int32_t y0, int32_t x1,
                       int32_t y1, int32_t x2, int32_t y2) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  if (s->style.fill_on == 0u)
    return GFX_OP_OK; /* v6 triangle is fill-only */
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_triangle(s->pen.writer, wire_i16(x0), wire_i16(y0),
                                    wire_i16(x1), wire_i16(y1), wire_i16(x2),
                                    wire_i16(y2)));
  return rc;
}

int lk_sketch_background(lk_core *c, lk_rgba ink) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_clear(s->pen.writer,
                                      gfx_rgb565_from_rgba(ink)));
  return rc;
}

int lk_sketch_text_p5(lk_core *c, const uint8_t *utf8, int32_t x, int32_t y,
                      uint32_t em_q8, int32_t n, uint32_t angle_bam16,
                      uint32_t align, int32_t tracking_q8, int32_t word_q8,
                      uint32_t flags, uint16_t colour, uint8_t alpha) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || utf8 == 0)
    return GFX_OP_BAD_ARG;
  if (n < (int32_t)GFX_DOMAIN_TEXT_N_MIN ||
      n > (int32_t)GFX_DOMAIN_TEXT_N_MAX)
    return GFX_OP_BAD_ARG; /* the v7 blob length is a nonzero u8 minus 16 */
  if (em_q8 == 0u || em_q8 > 65535u)
    return GFX_OP_BAD_ARG; /* the em is a true Q8 u16, not a pixel count */
  if ((flags & ~(uint32_t)GFX_DOMAIN_TEXT_FLAG_KNOWN) != 0u)
    return GFX_OP_BAD_ARG; /* only trim-left and no-optical are defined */
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  /* One 0xD0 op, face ink from the carried RGB565 word widened to RGBA and
   * the explicit alpha scalar: 16 fixed bytes plus the blob, so the generated
   * n bound is the only length authority. This style is emitted AFTER the
   * guest's, so it must carry the composed alpha or it would override it. */
  lk_rgba face = gfx_rgb565_to_rgba(colour);
  face.a = (uint8_t)alpha;
  LK_SKETCH_RETRY(c, s, lk_pen_style_fill(&s->pen, face));
  LK_SKETCH_RETRY(c, s,
                  gfx_emit_text(s->pen.writer, wire_i16(x), wire_i16(y),
                                (uint16_t)angle_bam16, (uint16_t)em_q8,
                                s->style.text_font, (uint8_t)align,
                                (uint8_t)n, (int16_t)tracking_q8,
                                (int16_t)word_q8, (uint8_t)flags, utf8));
  return rc;
}

int lk_sketch_font_face(lk_core *c, uint8_t font, uint8_t flags,
                        uint16_t weight, uint8_t fallback,
                        const uint8_t *name, uint8_t n) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0 || (n != 0u && name == 0))
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_font_face(s->pen.writer, font, flags, weight,
                                           fallback, n, name));
  return rc;
}

int lk_sketch_res_declare(lk_core *c, uint16_t res, uint8_t kind, uint8_t lod,
                          uint16_t w, uint16_t h, uint8_t fmt,
                          uint32_t bytes) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_res_declare(s->pen.writer, res, kind, lod, w,
                                            h, fmt, bytes));
  return rc;
}

int lk_sketch_res_chunk(lk_core *c, uint16_t res, uint32_t offset, uint16_t n,
                        const uint8_t *data) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_res_chunk(s->pen.writer, res, offset, n,
                                          data));
  return rc;
}

int lk_sketch_res_commit(lk_core *c, uint16_t res, uint32_t crc32) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_res_commit(s->pen.writer, res, crc32));
  return rc;
}

int lk_sketch_res_evict(lk_core *c, uint16_t res) {
  lk_sketch *s = sketch(c);
  int rc;

  if (s == 0)
    return GFX_OP_BAD_ARG;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  LK_SKETCH_RETRY(c, s, gfx_emit_res_evict(s->pen.writer, res));
  return rc;
}

_Static_assert(sizeof(int16_t) == 2u,
               "sketch: the shape stream is an i16 pair blob on the wire");

int lk_sketch_shape_begin(lk_core *c, lk_sketch_shape *shape) {
  lk_sketch *s = sketch(c);

  if (s == 0 || shape == 0)
    return GFX_OP_BAD_ARG;
  shape->count = 0u;
  return GFX_OP_OK;
}

int lk_sketch_shape_vertex(lk_core *c, lk_sketch_shape *shape, int16_t x,
                           int16_t y) {
  lk_sketch *s = sketch(c);
  uint16_t at;

  if (s == 0 || shape == 0)
    return GFX_OP_BAD_ARG;
  if (shape->count >= (uint8_t)LK_SKETCH_VERTEX_MAX)
    return GFX_OP_OK;
  at = (uint16_t)shape->count * 2u;
  shape->xy[at] = x;
  shape->xy[at + 1u] = y;
  shape->count++;
  return GFX_OP_OK;
}

int lk_sketch_shape_end(lk_core *c, lk_sketch_shape *shape, uint8_t kind) {
  lk_sketch *s = sketch(c);
  const uint8_t *pts;
  int rc = GFX_OP_OK;

  if (s == 0 || shape == 0)
    return GFX_OP_BAD_ARG;
  if (shape->count == 0u)
    return GFX_OP_OK;
  pts = (const uint8_t *)(const void *)shape->xy;
  rc = reopen(s);
  if (rc != GFX_OP_OK)
    return rc;
  if (s->style.fill_on == 0u) {
    shape->count = 0u;
    return GFX_OP_OK; /* polygon and curve are fill-only on this wire */
  }
  if (kind == 0u)
    LK_SKETCH_RETRY(c, s, gfx_emit_polygon(s->pen.writer, shape->count, pts));
  else
    LK_SKETCH_RETRY(c, s, gfx_emit_curve(s->pen.writer, kind, 0u, 2u,
                                         shape->count, pts));
  shape->count = 0u;
  return rc;
}
