/* test_text_wire.c — text on the wire as INTENT, and the proof it moves no
 * pixel (leafos_sketch.h, "text on the wire").
 *
 * THE CLAIM, in one sentence: a text draw emits ONE op per glyph run — `text`
 * (KDP 0x06) when the run is upright and `text_angle` (0xC2) when it is
 * rotated — plus one `font_face` op (0x84) PER SEGMENT, into the sketch
 * segment that already exists; and the pinned executor REFUSES those text ops
 * BY NAME (0x06 for its size, 0xC2 for the missing rotated-text verb), so
 * executing the segment into a copy of the canvas leaves every pixel
 * byte-identical while `ops_skipped` carries the count.
 *
 * WHAT IS MEASURED, and where the number comes from:
 *
 *   text-wire-ops          the frame decodes to FONT_FACE first and exactly
 *                          once, then one 0x06 per upright run, in run order,
 *                          carrying the run's own pen, the run's em as `size`,
 *                          the token's RGB565 word and the scalar's own UTF-8
 *                          bytes. The CRC is recomputed HERE (its own
 *                          implementation), so "it decodes" is not this test
 *                          agreeing with the emitter.
 *   text-wire-execute      the segment is executed into a COPY of the canvas:
 *                          the work plane's hash, `gfx_ops` and
 *                          `touched_pixels` are unchanged and `ops_skipped`
 *                          grew by the segment's op count. With a resource
 *                          store attached the FACE DRAWS and every text op is
 *                          still refused — by name, and BY A DIFFERENT
 *                          SENTENCE per op: 0x06 for its size, 0xC2 for the
 *                          verb the pin does not have.
 *   text-wire-face         one face declaration per SEGMENT — including a
 *                          two-segment frame, which declares it twice — and
 *                          twelve executions of the same frame reuse the pin's
 *                          face slot instead of exhausting GFX_RES_FACES.
 *   text-wire-losses       a ROTATED run is EMITTED, not lost: it is one 0xC2
 *                          op with its own BAM16 angle, and the loss counter
 *                          stays at zero. The only counted loss left is a run
 *                          the 1,536 B sketch arena cannot hold: every run of
 *                          an overflowing draw is an op or a counted drop, and
 *                          the frame still decodes with a valid CRC.
 *   text-wire-segment      the text rides the segment that already exists: a
 *                          ring op emitted BEFORE the draw is in the SAME
 *                          frame, before the face, and the frame's pixels are
 *                          the ring-only frame's pixels.
 *   text-wire-determinism  two fresh cores, the same calls, the same bytes
 *                          (AGENTS.md §2).
 *
 * The fixtures are synthetic, like tests/test_text_raster.c's: a formula atlas
 * and an 8x8-cell face, so the gate runs on a clean checkout with no font and
 * no bake. Every expectation is derived in this file. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"       /* gfx_hash_frame */
#include "gyrfalcon_color.h" /* lk_ccanvas, LK_COLOR_WORK_BYTES */
#include "gyrfalcon_ops.h"   /* gfx_op_writer, gfx_exec_frame_res, GFX_OP_* */
#include "gyrfalcon_res.h"   /* gfx_res_store, gfx_res_init */
#include "leafos_core.h"     /* lk_core, lk_init, lk_text_draw, LK_TOKEN_* */
#include "leafos_sketch.h"   /* the seam under test */

static int g_failures = 0;

#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      g_failures += 1;                                                         \
      printf("CHECK FAILED: ");                                                \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
    }                                                                          \
  } while (0)

/* Two cores: a draw and the canvas it is executed into are NOT the same
 * canvas, or "no pixel moved" would be a claim about the frame's own order. */
static uint8_t g_arena_a[LK_CORE_ARENA_BYTES];
static uint8_t g_arena_b[LK_CORE_ARENA_BYTES];
/* text-wire-segment needs FOUR cores alive at once: two that build the frames
 * and two blank canvases to execute them into. An arena cannot be reused while
 * a frame built on it is still being read — the buffer IS the core's. */
static uint8_t g_arena_c[LK_CORE_ARENA_BYTES];
static uint8_t g_arena_d[LK_CORE_ARENA_BYTES];

/* The resource store is 257 KiB (gyrfalcon_res.h GFX_RES_STORE_BYTES) — the
 * module-level size, never a stack one. */
static gfx_res_store g_store;

/* ── the synthetic atlas, the face rejected for a 16x16 extent ──────────── */
#define SYN_W 32
#define SYN_H 32
static uint8_t g_atlas[SYN_W * SYN_H * 3];

static void build_atlas(void) {
  int x, y;
  for (y = 0; y < SYN_H; y++) {
    for (x = 0; x < SYN_W; x++) {
      size_t p = ((size_t)y * SYN_W + (size_t)x) * 3u;
      unsigned char v = (unsigned char)((x * 16 + y * 3 + 7) & 0xFF);
      g_atlas[p + 0] = v;
      g_atlas[p + 1] = v;
      g_atlas[p + 2] = 255u;
    }
  }
}

/* upm 1000, bake 32, four 8x8 cells, adv 500 fu = 16 px at em 32. SORTED by
 * code point: both the layout's search and the seam's pairing walk require it. */
static const sepia_glyph_t k_glyphs[] = {
    {0x0020, 500, 0, 0, 0, 0, 0, 0, 0u, 0u, 0u},    /* space: no ink */
    {0x0041, 500, 0, -250, 0, 8, 8, 8, 1u, 1u, 0u}, /* A */
    {0x0045, 500, 0, -250, 8, 0, 8, 8, 2u, 1u, 0u}, /* E */
    {0x004C, 500, 0, -250, 0, 0, 8, 8, 4u, 1u, 0u}, /* L */
};

static const sepia_font_t k_font = {
    k_glyphs,
    0, /* no kerning */
    (uint32_t)(sizeof(k_glyphs) / sizeof(k_glyphs[0])),
    0,
    1000,
    958,
    -242,
    0,
    1024, /* pxrange_q8: 4 px */
    32,   /* bake_px */
    {0, 0, 0}};

static void clear_work(lk_core *c) {
  memset(c->work, 0, (size_t)LK_COLOR_WORK_BYTES);
  c_dirty_reset(&c->cc);
}

static lk_core *fresh(uint8_t *arena) {
  lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, &LK_PROFILE_KIN_BASE);
  if (c != 0) {
    lk_text_bind_metrics(c, &k_font);
    lk_text_bind_atlas(c, g_atlas, SYN_W, SYN_H);
    clear_work(c);
  }
  return c;
}

static uint64_t fnv1a(const uint8_t *p, size_t n) {
  uint64_t h = 14695981039346656037ull;
  size_t i;
  for (i = 0; i < n; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ull;
  }
  return h;
}

static uint64_t work_hash(const uint8_t *work) {
  return fnv1a(work, (size_t)LK_COLOR_WORK_BYTES);
}

/* ── a canvas COPY: the same pixels, the same state, its OWN buffers ──────
 *
 * The struct is copied whole (clip stack, pen, blend, stats), then the two
 * buffer pointers are re-pointed at the second core's, and the pixels are
 * copied into them. That is what makes the second execution an execution into
 * a copy rather than into the canvas the frame was produced from. */
static lk_ccanvas canvas_copy(const lk_ccanvas *src, lk_core *dst) {
  lk_ccanvas cp = *src;
  cp.work = dst->work;
  cp.fb = dst->cc.fb;
  memcpy(dst->work, src->work, (size_t)LK_COLOR_WORK_BYTES);
  if (src->fb != 0 && dst->cc.fb != 0)
    memcpy(dst->cc.fb, src->fb, (size_t)LK_COLOR_FB_BYTES);
  return cp;
}

/* ── the wire: an INDEPENDENT reader ──────────────────────────────────────
 *
 * The header is six bytes (KDP v2); the payload lengths are the pin's own
 * generated constants, and the CRC is recomputed here with this file's
 * arithmetic so "the CRC is valid" is not a re-export check. */
#define WIRE_HEADER 6

static uint8_t rd_u8(const uint8_t *p) { return p[0]; }
static uint16_t rd_u16(const uint8_t *p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static int16_t rd_i16(const uint8_t *p) { return (int16_t)rd_u16(p); }

static uint16_t crc16(const uint8_t *p, size_t n) {
  uint16_t crc = 0xFFFFu;
  size_t i;
  int b;
  for (i = 0; i < n; i++) {
    crc ^= (uint16_t)((uint16_t)p[i] << 8);
    for (b = 0; b < 8; b++)
      crc = (crc & 0x8000u) != 0u ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
  }
  return crc;
}

typedef struct {
  uint8_t op;
  const uint8_t *body; /* the payload after the opcode */
  size_t payload;      /* its length, blob included */
} wire_op;

/* Decode `len` bytes into `ops`. Returns the op count, or -1 when the stream
 * carries an op this seam cannot emit or the walk runs past the end. The
 * payload lengths and the field offsets are the PIN'S OWN macros
 * (ops_wire.h), never a literal: a field that moves in ops.json moves the
 * macro, and a decoder that spelled 9 would then read the wrong bytes. */
static int decode(const uint8_t *frame, size_t len, wire_op *ops, int max) {
  size_t i = WIRE_HEADER;
  int n = 0;
  while (i < len && n < max) {
    uint8_t op = frame[i];
    size_t fixed = 0u;
    size_t blob = 0u;
    switch (op) {
    case GFX_OP_END_FRAME: fixed = GFX_OP_END_FRAME_PAYLOAD; break;
    case GFX_OP_TEXT_RUN: fixed = GFX_OP_TEXT_RUN_PAYLOAD; break;
    case GFX_OP_FONT_FACE: fixed = GFX_OP_FONT_FACE_PAYLOAD; break;
    case GFX_OP_FILL: fixed = GFX_OP_FILL_PAYLOAD; break;
    case GFX_OP_NO_FILL: fixed = GFX_OP_NO_FILL_PAYLOAD; break;
    case GFX_OP_STROKE: fixed = GFX_OP_STROKE_PAYLOAD; break;
    case GFX_OP_NO_STROKE: fixed = GFX_OP_NO_STROKE_PAYLOAD; break;
    case GFX_OP_RING: fixed = GFX_OP_RING_PAYLOAD; break;
    case GFX_OP_PEN_ALPHA: fixed = GFX_OP_PEN_ALPHA_PAYLOAD; break;
    case GFX_OP_FILL_RECT: fixed = GFX_OP_FILL_RECT_PAYLOAD; break;
    case GFX_OP_PEN_RGB888: fixed = GFX_OP_PEN_RGB888_PAYLOAD; break;
    default: return -1;
    }
    if (i + 1u + fixed > len)
      return -1;
    if (op == GFX_OP_TEXT_RUN)
      blob = (size_t)rd_u8(frame + i + 1u + GFX_OP_TEXT_RUN_N_OFF);
    else if (op == GFX_OP_FONT_FACE)
      blob = (size_t)rd_u8(frame + i + 1u + GFX_OP_FONT_FACE_N_OFF);
    if (i + 1u + fixed + blob > len)
      return -1;
    ops[n].op = op;
    ops[n].body = frame + i + 1u;
    ops[n].payload = fixed + blob;
    n += 1;
    i += 1u + fixed + blob;
    if (op == GFX_OP_END_FRAME)
      break;
  }
  return n;
}

/* Count the ops of one opcode in a decoded stream. */
static int count_op(const wire_op *ops, int n, uint8_t op) {
  int i, k = 0;
  for (i = 0; i < n; i++)
    if (ops[i].op == op)
      k += 1;
  return k;
}

/* Is the frame's END_FRAME CRC the CRC of the body between the header and it? */
static int crc_ok(const uint8_t *frame, size_t len) {
  wire_op ops[64];
  int n;
  if (len < (size_t)WIRE_HEADER + 3u)
    return 0;
  if (frame[len - 3u] != (uint8_t)GFX_OP_END_FRAME)
    return 0;
  n = decode(frame, len, ops, 64);
  if (n <= 0)
    return 0;
  return rd_u16(frame + len - 2u) == crc16(frame + WIRE_HEADER, len - 3u - WIRE_HEADER);
}

/* The wire's colour for a token slot, derived from the registry: the same
 * RGB565 widening the emitter performs (gyrfalcon_ops.h gfx_rgb565_from_rgba). */
static uint16_t token_colour(const lk_core *c, uint8_t slot) {
  lk_rgba rgba;
  switch (slot) {
  case LK_TOKEN_BASE:
    rgba.r = c->reg.tokens.bg_r;
    rgba.g = c->reg.tokens.bg_g;
    rgba.b = c->reg.tokens.bg_b;
    rgba.a = c->reg.tokens.bg_a;
    break;
  case LK_TOKEN_SELECTION:
    rgba.r = c->reg.tokens.ac_r;
    rgba.g = c->reg.tokens.ac_g;
    rgba.b = c->reg.tokens.ac_b;
    rgba.a = c->reg.tokens.ac_a;
    break;
  default:
    rgba.r = c->reg.tokens.fg_r;
    rgba.g = c->reg.tokens.fg_g;
    rgba.b = c->reg.tokens.fg_b;
    rgba.a = c->reg.tokens.fg_a;
    break;
  }
  return gfx_rgb565_from_rgba(rgba);
}

/* ── gate: text-wire-ops ────────────────────────────────────────────────── */

static void gate_ops(void) {
  lk_core *c = fresh(g_arena_a);
  static const uint8_t k_family[] = "PP Neue Montreal";
  const uint8_t *frame;
  size_t len = 0;
  wire_op ops[64];
  int n;
  int i;

  static const char k_text[] = "ALE";

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  (void)lk_sketch_text_reset(c);
  CHECK(lk_text_draw(c, 40, 90, "ALE", 3, 24, 0, (uint8_t)LK_TOKEN_TEXT) > 0,
        "the draw inks pixels");
  CHECK(c->text_run_count == 3, "three runs for three glyphs (got %u)",
        (unsigned)c->text_run_count);
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "the segment closes");
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0, "a frame that carries text is readable");
  if (frame == 0 || len == 0)
    return;

  n = decode(frame, len, ops, 64);
  CHECK(n == 5, "face + three runs + END_FRAME is five ops (got %d)", n);
  if (n != 5)
    return;

  /* (1) THE FACE IS FIRST AND THERE IS EXACTLY ONE. */
  CHECK(ops[0].op == GFX_OP_FONT_FACE, "the first op is font_face (got 0x%02x)",
        (unsigned)ops[0].op);
  CHECK(count_op(ops, n, GFX_OP_FONT_FACE) == 1,
        "one face declaration per segment (got %d)",
        count_op(ops, n, GFX_OP_FONT_FACE));
  CHECK(ops[0].payload == (size_t)GFX_OP_FONT_FACE_PAYLOAD + sizeof(k_family) - 1u,
        "the face carries its 15-byte family (got %u payload)",
        (unsigned)ops[0].payload);
  CHECK(rd_u8(ops[0].body + GFX_OP_FONT_FACE_FONT_OFF) == 1u,
        "font id 1 (got %u)",
        (unsigned)rd_u8(ops[0].body + GFX_OP_FONT_FACE_FONT_OFF));
  CHECK(rd_u8(ops[0].body + GFX_OP_FONT_FACE_FLAGS_OFF) == 0u,
        "flags 0: no italic/mono/atlas");
  CHECK(rd_u16(ops[0].body + GFX_OP_FONT_FACE_WEIGHT_OFF) == 400u,
        "weight 400 (got %u)",
        (unsigned)rd_u16(ops[0].body + GFX_OP_FONT_FACE_WEIGHT_OFF));
  CHECK(rd_u8(ops[0].body + GFX_OP_FONT_FACE_FALLBACK_OFF) == 0xFFu,
        "fallback 0xFF = the system face");
  CHECK(rd_u8(ops[0].body + GFX_OP_FONT_FACE_N_OFF) == sizeof(k_family) - 1u,
        "the family's length prefix (got %u)",
        (unsigned)rd_u8(ops[0].body + GFX_OP_FONT_FACE_N_OFF));
  CHECK(memcmp(ops[0].body + GFX_OP_FONT_FACE_PAYLOAD, k_family,
               sizeof(k_family) - 1u) == 0,
        "the family on the wire is the family the frame names");

  /* (2) ONE `text` OP PER UPRIGHT RUN, in run order, with the run's own pen and
   * the run's own em as `size` — and never 1. */
  for (i = 0; i < 3; i++) {
    const wire_op *o = &ops[1 + i];
    const lk_glyph_run_t *r = &c->text_runs[i];
    CHECK(o->op == GFX_OP_TEXT_RUN, "run %d is a text op (got 0x%02x)", i,
          (unsigned)o->op);
    CHECK(rd_i16(o->body + GFX_OP_TEXT_RUN_X_OFF) == r->x,
          "run %d x is the run's pen (%d vs %d)", i,
          (int)rd_i16(o->body + GFX_OP_TEXT_RUN_X_OFF), (int)r->x);
    CHECK(rd_i16(o->body + GFX_OP_TEXT_RUN_Y_OFF) == r->y,
          "run %d y is the run's pen (%d vs %d)", i,
          (int)rd_i16(o->body + GFX_OP_TEXT_RUN_Y_OFF), (int)r->y);
    CHECK(rd_u8(o->body + GFX_OP_TEXT_RUN_FONT_OFF) == 1u, "run %d font id 1", i);
    CHECK(rd_u8(o->body + GFX_OP_TEXT_RUN_SIZE_OFF) == 24u,
          "run %d size is the run's em (got %u)", i,
          (unsigned)rd_u8(o->body + GFX_OP_TEXT_RUN_SIZE_OFF));
    CHECK(rd_u8(o->body + GFX_OP_TEXT_RUN_SIZE_OFF) != 1u,
          "run %d size must never be 1: that is the one op the executor DRAWS",
          i);
    CHECK(rd_u16(o->body + GFX_OP_TEXT_RUN_COLOUR_OFF) ==
              token_colour(c, (uint8_t)LK_TOKEN_TEXT),
          "run %d colour is the text token's 565 word (got 0x%04x)", i,
          (unsigned)rd_u16(o->body + GFX_OP_TEXT_RUN_COLOUR_OFF));
    CHECK(rd_u8(o->body + GFX_OP_TEXT_RUN_N_OFF) == 1u,
          "run %d carries its own scalar", i);
    CHECK(memcmp(o->body + GFX_OP_TEXT_RUN_PAYLOAD, &k_text[i], 1) == 0,
          "run %d carries '%c' (got '%c')", i, k_text[i],
          (char)o->body[GFX_OP_TEXT_RUN_PAYLOAD]);
  }

  /* (3) THE FRAME IS A COHERENT KDP FRAME with a valid CRC. */
  CHECK(ops[n - 1].op == 0x00u, "the last op is END_FRAME");
  CHECK(crc_ok(frame, len), "the CRC is the CRC of the frame's own body");
  CHECK(rd_u8(frame + 0) == GFX_WIRE_VERSION, "the header carries the pinned wire version");
  CHECK(rd_u8(frame + 2) == 0u && rd_u8(frame + 3) == 1u,
        "the header names chunk 0 of 1");

  /* (3b) THE PAIRING SURVIVES A SCALAR THE TABLE DOES NOT CARRY. A run array
   * and a string are not the same length: the layout emits no run for a code
   * point the table lacks, so a seam that took "the next scalar" instead of
   * "the next GLYPH-BEARING scalar" would put U+0001's byte on L's op. */
  {
    lk_core *g = fresh(g_arena_c);
    const uint8_t *f2;
    size_t len2 = 0;
    wire_op ops2[64];
    int n2;
    CHECK(g != 0, "third arena init");
    if (g == 0)
      return;
    (void)lk_sketch_text_reset(g);
    (void)lk_text_draw(g, 10, 40, "A\x01L", 3, 20, 0, (uint8_t)LK_TOKEN_TEXT);
    CHECK(lk_sketch_flush(g) == GFX_OP_OK, "the gapped segment closes");
    f2 = lk_sketch_frame(g, &len2);
    CHECK(f2 != 0 && len2 > 0, "the gapped frame is readable");
    if (f2 == 0 || len2 == 0)
      return;
    n2 = decode(f2, len2, ops2, 64);
    CHECK(n2 == 4, "face + TWO runs + END_FRAME: the gap emits no op (got %d)",
          n2);
    if (n2 != 4)
      return;
    CHECK(ops2[1].op == GFX_OP_TEXT_RUN && ops2[2].op == GFX_OP_TEXT_RUN,
          "two text ops for two glyphs");
    CHECK(ops2[1].body[GFX_OP_TEXT_RUN_PAYLOAD] == 'A',
          "the first run carries 'A' (got '%c')",
          (char)ops2[1].body[GFX_OP_TEXT_RUN_PAYLOAD]);
    CHECK(ops2[2].body[GFX_OP_TEXT_RUN_PAYLOAD] == 'L',
          "the second run carries 'L', not the byte the table skipped (got "
          "'%c')",
          (char)ops2[2].body[GFX_OP_TEXT_RUN_PAYLOAD]);
  }

  /* (4) THE SEAM'S OWN ACCOUNTING agrees with the frame. */
  {
    lk_sketch_text_stats st;
    CHECK(lk_sketch_text_stats_get(c, &st) == GFX_OP_OK, "stats readable");
    CHECK(st.ops == 3u, "three text ops this frame (got %u)",
          (unsigned)st.ops);
    CHECK(st.dropped == 0u, "an upright, fitting draw loses nothing (got %u)",
          (unsigned)st.dropped);
  }
}

/* ── gate: text-wire-execute ────────────────────────────────────────────── */

static void gate_execute(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  const uint8_t *frame;
  size_t len = 0;
  wire_op ops[64];
  int n;
  uint64_t before;
  int ops_held;

  CHECK(a != 0 && b != 0, "two arenas init");
  if (a == 0 || b == 0)
    return;
  (void)lk_sketch_text_reset(a);
  (void)lk_text_draw(a, 40, 90, "ALE", 3, 24, 0, (uint8_t)LK_TOKEN_TEXT);
  CHECK(lk_sketch_flush(a) == GFX_OP_OK, "the segment closes");
  frame = lk_sketch_frame(a, &len);
  CHECK(frame != 0 && len > 0, "the frame is readable");
  if (frame == 0 || len == 0)
    return;
  n = decode(frame, len, ops, 64);
  CHECK(n == 5, "face + three runs + END_FRAME (got %d)", n);
  if (n != 5)
    return;

  before = work_hash(a->work);
  ops_held = a->cc.gfx_ops;

  /* (1) NO STORE: every op is a COUNTED REFUSAL and nothing is painted. */
  {
    lk_ccanvas copy = canvas_copy(&a->cc, b);
    gfx_exec_result r = gfx_exec_frame_res(&copy, 0, frame, len);
    CHECK(work_hash(copy.work) == before,
          "the copy's work plane is byte-identical: no text op moved a pixel");
    CHECK(copy.gfx_ops == ops_held,
          "gfx_ops did not move (%d -> %d)", ops_held, copy.gfx_ops);
    CHECK(copy.touched_pixels == a->cc.touched_pixels,
          "touched_pixels did not move (%d -> %d)", a->cc.touched_pixels,
          copy.touched_pixels);
    CHECK(r.ops_seen == 4,
          "four content ops seen: the face and three runs (got %d)", r.ops_seen);
    CHECK(r.ops_drawn == 0, "a store-less executor draws none of them (got %d)",
          r.ops_drawn);
    CHECK(r.ops_skipped == 4, "four skipped (got %d)", r.ops_skipped);
    CHECK(r.first_skipped_opcode == (uint8_t)GFX_OP_FONT_FACE,
          "the face is refused first, by name (got 0x%02x)",
          (unsigned)r.first_skipped_opcode);
    CHECK(r.first_skipped_reason != 0 &&
              strstr(r.first_skipped_reason, "no resource store") != 0,
          "the refusal is the pin's own sentence (got %s)",
          r.first_skipped_reason != 0 ? r.first_skipped_reason : "(null)");
  }

  /* (2) WITH A STORE: the face DRAWS (it is a declaration, not a picture) and
   * every text op is STILL refused — by the size rule, which is the whole
   * mechanism. This is the arm that names the refusal rather than inferring it
   * from a pixel count. */
  {
    lk_ccanvas copy = canvas_copy(&a->cc, b);
    gfx_exec_result r;
    gfx_res_init(&g_store);
    r = gfx_exec_frame_res(&copy, &g_store, frame, len);
    CHECK(work_hash(copy.work) == before,
          "with a store the text ops still move no pixel");
    CHECK(copy.gfx_ops == ops_held, "with a store gfx_ops still holds (%d -> %d)",
          ops_held, copy.gfx_ops);
    CHECK(r.ops_drawn == 1, "only the face draws (got %d)", r.ops_drawn);
    CHECK(r.ops_skipped == 3, "the three runs are refused (got %d skipped)",
          r.ops_skipped);
    CHECK(r.ops_seen == 4, "four content ops seen (got %d)", r.ops_seen);
    CHECK(r.first_skipped_opcode == (uint8_t)GFX_OP_TEXT_RUN,
          "the first refusal is the text op (got 0x%02x)",
          (unsigned)r.first_skipped_opcode);
    CHECK(r.first_skipped_reason != 0 &&
              strstr(r.first_skipped_reason, "size") != 0 &&
              strstr(r.first_skipped_reason, "engine verb") != 0,
          "refused BY NAME, for its size (got %s)",
          r.first_skipped_reason != 0 ? r.first_skipped_reason : "(null)");
  }

  /* (3) THE ROTATED HALF, ON ITS OWN FRAME. Every run is a `text_angle`
   * (0xC2), its size is the run's em and never 1, and executing the segment
   * into a copy is byte-identical in exactly the same way — `ops_skipped`
   * grows by the ROTATED run count while `gfx_ops` and `touched_pixels` hold.
   * The refusal is NOT the size rule: the pin has no rotated-text verb at all,
   * so this arm names that second sentence. Two ops, two mechanisms, and a
   * test that only ever saw one of them could not tell them apart. */
  {
    lk_core *ra = fresh(g_arena_c);
    lk_core *rb = fresh(g_arena_d);
    const uint8_t *rf;
    size_t rlen = 0;
    wire_op rops[8];
    int rn;
    int i;

    CHECK(ra != 0 && rb != 0, "the rotated arenas init");
    if (ra == 0 || rb == 0)
      return;
    (void)lk_sketch_text_reset(ra);
    CHECK(lk_text_draw(ra, 120, 120, "ALE", 3, 20, 8192,
                       (uint8_t)LK_TOKEN_TEXT) > 0,
          "the rotated draw inks pixels");
    CHECK(lk_sketch_flush(ra) == GFX_OP_OK, "the rotated segment closes");
    rf = lk_sketch_frame(ra, &rlen);
    CHECK(rf != 0 && rlen > 0, "a frame of rotated runs is readable");
    if (rf == 0 || rlen == 0)
      return;
    rn = decode(rf, rlen, rops, 8);
    CHECK(rn == 5, "face + three rotated runs + END_FRAME (got %d)", rn);
    if (rn != 5)
      return;
    /* Wire v4: ONE text op, and a rotated run is that op with a nonzero angle -
     * so the old "not one rides the upright op" assertion has no meaning and is
     * replaced by the assertion that CARRIES the same intent: every run states
     * the angle it means, and the rotated ones state a nonzero one. */
    CHECK(count_op(rops, rn, GFX_OP_TEXT_RUN) == 3,
          "every run is the one text op (got %d)",
          count_op(rops, rn, GFX_OP_TEXT_RUN));
    for (i = 0; i < 3; i++) {
      CHECK(rd_i16(rops[1 + i].body + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF) != 0,
            "run %d states a NONZERO angle, which is what makes it rotated", i);
    }
    for (i = 0; i < 3; i++) {
      const wire_op *o = &rops[1 + i];
      const lk_glyph_run_t *r = &ra->text_runs[i];
      CHECK(o->op == GFX_OP_TEXT_RUN, "run %d is text_angle (got 0x%02x)", i,
            (unsigned)o->op);
      CHECK(o->payload == (size_t)GFX_OP_TEXT_RUN_PAYLOAD + 1u,
            "run %d is eleven fixed bytes plus its one UTF-8 byte (got %u)", i,
            (unsigned)o->payload);
      CHECK(rd_i16(o->body + GFX_OP_TEXT_RUN_X_OFF) == r->x &&
                rd_i16(o->body + GFX_OP_TEXT_RUN_Y_OFF) == r->y,
            "run %d carries the run's own pen (%d,%d vs %d,%d)", i,
            (int)rd_i16(o->body + GFX_OP_TEXT_RUN_X_OFF),
            (int)rd_i16(o->body + GFX_OP_TEXT_RUN_Y_OFF), (int)r->x,
            (int)r->y);
      CHECK(rd_u8(o->body + GFX_OP_TEXT_RUN_FONT_OFF) == 1u,
            "run %d font id 1", i);
      CHECK(rd_u8(o->body + GFX_OP_TEXT_RUN_SIZE_OFF) == 20u,
            "run %d size is the run's em (got %u)", i,
            (unsigned)rd_u8(o->body + GFX_OP_TEXT_RUN_SIZE_OFF));
      CHECK(rd_u8(o->body + GFX_OP_TEXT_RUN_SIZE_OFF) != 1u,
            "run %d size must never be 1: the op is refused for the VERB, and "
            "a size of 1 would confuse that with the upright rule",
            i);
      CHECK(rd_i16(o->body + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF) ==
                (int16_t)r->angle_bam16,
            "run %d carries the run's own BAM16 angle (got %d, run has %d)", i,
            (int)rd_i16(o->body + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF),
            (int)r->angle_bam16);
      CHECK(rd_i16(o->body + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF) == 8192,
            "and the angle on the wire is the 8192 the draw asked for (got %d)",
            (int)rd_i16(o->body + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF));
      CHECK(rd_u16(o->body + GFX_OP_TEXT_RUN_COLOUR_OFF) ==
                token_colour(ra, (uint8_t)LK_TOKEN_TEXT),
            "run %d colour is the text token's 565 word (got 0x%04x)", i,
            (unsigned)rd_u16(o->body + GFX_OP_TEXT_RUN_COLOUR_OFF));
      CHECK(rd_u8(o->body + GFX_OP_TEXT_RUN_N_OFF) == 1u,
            "run %d carries its own scalar", i);
    }
    CHECK(crc_ok(rf, rlen), "the rotated frame's CRC is its own body's");

    {
      uint64_t before = work_hash(ra->work);
      int ops_held = ra->cc.gfx_ops;
      int touched = ra->cc.touched_pixels;
      lk_ccanvas copy = canvas_copy(&ra->cc, rb);
      gfx_exec_result r;
      gfx_res_init(&g_store);
      r = gfx_exec_frame_res(&copy, &g_store, rf, rlen);
      CHECK(work_hash(copy.work) == before,
            "the rotated segment moves no pixel in the copy");
      CHECK(copy.gfx_ops == ops_held, "gfx_ops holds (%d -> %d)", ops_held,
            copy.gfx_ops);
      CHECK(copy.touched_pixels == touched,
            "touched_pixels holds (%d -> %d)", touched, copy.touched_pixels);
      CHECK(r.ops_seen == 4, "four content ops seen (got %d)", r.ops_seen);
      CHECK(r.ops_drawn == 1, "only the face draws (got %d)", r.ops_drawn);
      CHECK(r.ops_skipped == 3,
            "ops_skipped grew by the ROTATED run count (got %d)",
            r.ops_skipped);
      CHECK(r.first_skipped_opcode == (uint8_t)GFX_OP_TEXT_RUN,
            "the first refusal is text_angle (got 0x%02x)",
            (unsigned)r.first_skipped_opcode);
      CHECK(r.first_skipped_reason != 0 &&
                strstr(r.first_skipped_reason, "rotated-text verb") != 0,
            "refused BY NAME for the verb the pin does not have (got %s)",
            r.first_skipped_reason != 0 ? r.first_skipped_reason : "(null)");
      CHECK(r.first_skipped_reason != 0 &&
                strstr(r.first_skipped_reason, "size") == 0,
            "and NOT for a size: the two refusals are two sentences (got %s)",
            r.first_skipped_reason != 0 ? r.first_skipped_reason : "(null)");
    }
  }
}

/* ── gate: text-wire-face ───────────────────────────────────────────────── */

/* A draw's COVERAGE now rides its own 0xC8 frames (one per row, emitted at
 * the row's place in the frame), so the last readable segment after a draw is
 * the draw's INTENT frame again. The two-segment arm builds its intent with
 * the seam's own verbs, which isolates "one face per segment" from the rows
 * the sampler paints. */
static void gate_face(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  const uint8_t *frame;
  size_t len = 0;
  wire_op ops[64];
  int n;
  int i;
  int drew = 0;

  CHECK(a != 0 && b != 0, "two arenas init");
  if (a == 0 || b == 0)
    return;
  (void)lk_sketch_text_reset(a);
  (void)lk_text_draw(a, 10, 60, "EL", 2, 18, 0, (uint8_t)LK_TOKEN_SELECTION);
  CHECK(lk_sketch_flush(a) == GFX_OP_OK, "the segment closes");
  frame = lk_sketch_frame(a, &len);
  if (frame == 0 || len == 0) {
    CHECK(0, "the frame is readable");
    return;
  }
  n = decode(frame, len, ops, 64);
  CHECK(count_op(ops, n, GFX_OP_FONT_FACE) == 1,
        "one face per segment (got %d)", count_op(ops, n, GFX_OP_FONT_FACE));
  CHECK(count_op(ops, n, GFX_OP_TEXT_RUN) == 2, "two runs (got %d)",
        count_op(ops, n, GFX_OP_TEXT_RUN));

  /* The face's declaration is IDEMPOTENT IN THE PIN'S STORE: twelve executions
   * of the same frame must keep succeeding, not fill GFX_RES_FACES (8) and
   * start refusing "every GFX_RES_FACES (8) face slot is taken". */
  gfx_res_init(&g_store);
  for (i = 0; i < 12; i++) {
    lk_ccanvas copy = canvas_copy(&a->cc, b);
    gfx_exec_result r = gfx_exec_frame_res(&copy, &g_store, frame, len);
    CHECK(r.ops_drawn == 1, "execution %d: the face draws (got %d)", i,
          r.ops_drawn);
    CHECK(r.first_skipped_opcode == (uint8_t)GFX_OP_TEXT_RUN,
          "execution %d: the refusal is still the size rule (got 0x%02x)", i,
          (unsigned)r.first_skipped_opcode);
    if (r.ops_drawn == 1 && r.first_skipped_opcode == (uint8_t)GFX_OP_TEXT_RUN)
      drew += 1;
  }
  CHECK(drew == 12, "twelve re-declarations of font 1 reuse its slot (got %d)",
        drew);

  /* (2) THE FACE IS PER SEGMENT, NOT PER FRAME. HOME flushes mid-frame (its
   * ring, then its medallion), so a HOME frame is TWO segments — and a segment
   * inherits nothing, so each one declares the face it draws with. That is a
   * property of ONE frame, which is why both segments are captured here rather
   * than read back with lk_sketch_frame, which answers only the last one. */
  {
    lk_core *two = fresh(g_arena_c);
    static uint8_t seg1[1024];
    static uint8_t seg2[1024];
    wire_op o1[8];
    wire_op o2[8];
    size_t l1 = 0;
    size_t l2 = 0;
    int n1;
    int n2;
    const uint8_t *f;

    CHECK(two != 0, "the two-segment arena inits");
    if (two == 0)
      return;
    (void)lk_sketch_text_reset(two);
    CHECK(lk_ring(two, 120, 120, 60) == GFX_OP_OK, "the ring emits");
    CHECK(lk_sketch_text(two, 10, 60, 18u, token_colour(two, LK_TOKEN_TEXT),
                         (const uint8_t *)"E", 1u) == GFX_OP_OK,
          "the first run emits");
    CHECK(lk_sketch_text(two, 26, 60, 18u, token_colour(two, LK_TOKEN_TEXT),
                         (const uint8_t *)"L", 1u) == GFX_OP_OK,
          "the second run emits");
    CHECK(lk_sketch_flush(two) == GFX_OP_OK, "the FIRST segment closes");
    f = lk_sketch_frame(two, &l1);
    CHECK(f != 0 && l1 > 0 && l1 <= sizeof(seg1),
          "the first segment is readable");
    if (f == 0 || l1 == 0 || l1 > sizeof(seg1))
      return;
    memcpy(seg1, f, l1);

    CHECK(lk_sketch_text(two, 10, 90, 18u, token_colour(two, LK_TOKEN_TEXT),
                         (const uint8_t *)"A", 1u) == GFX_OP_OK,
          "the second segment's first run emits");
    CHECK(lk_sketch_text(two, 26, 90, 18u, token_colour(two, LK_TOKEN_TEXT),
                         (const uint8_t *)"L", 1u) == GFX_OP_OK,
          "the second segment's second run emits");
    CHECK(lk_sketch_flush(two) == GFX_OP_OK, "the SECOND segment closes");
    f = lk_sketch_frame(two, &l2);
    CHECK(f != 0 && l2 > 0 && l2 <= sizeof(seg2),
          "the second segment is readable");
    if (f == 0 || l2 == 0 || l2 > sizeof(seg2))
      return;
    memcpy(seg2, f, l2);

    n1 = decode(seg1, l1, o1, 8);
    n2 = decode(seg2, l2, o2, 8);
    CHECK(n1 == 5, "ring + face + two runs + END_FRAME (got %d)", n1);
    CHECK(n2 == 4,
          "face + two runs + END_FRAME: the second segment is its own frame "
          "(got %d)",
          n2);
    if (n1 != 5 || n2 != 4)
      return;
    CHECK(count_op(o1, n1, GFX_OP_FONT_FACE) == 1,
          "the first segment declares the face exactly once (got %d)",
          count_op(o1, n1, GFX_OP_FONT_FACE));
    CHECK(count_op(o2, n2, GFX_OP_FONT_FACE) == 1,
          "the second declares it once MORE — per segment, not per frame "
          "(got %d)",
          count_op(o2, n2, GFX_OP_FONT_FACE));
    CHECK(count_op(o1, n1, GFX_OP_TEXT_RUN) == 2 && count_op(o2, n2, GFX_OP_TEXT_RUN) == 2,
          "two upright runs in each segment (%d and %d)",
          count_op(o1, n1, GFX_OP_TEXT_RUN), count_op(o2, n2, GFX_OP_TEXT_RUN));
    CHECK(rd_u8(seg1 + 0) == GFX_WIRE_VERSION && rd_u8(seg2 + 0) == GFX_WIRE_VERSION,
          "both carry the pinned wire version");
    CHECK(rd_u8(seg1 + 1) != rd_u8(seg2 + 1),
          "and two DIFFERENT segments, not one read twice (frame_seq %u vs %u)",
          (unsigned)rd_u8(seg1 + 1), (unsigned)rd_u8(seg2 + 1));
  }
}

/* ── gate: text-wire-losses ─────────────────────────────────────────────── */

static void gate_losses(void) {
  lk_core *c = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  lk_sketch_text_stats st;
  const uint8_t *frame;
  size_t len = 0;
  int i;

  CHECK(c != 0 && b != 0, "two arenas init");
  if (c == 0 || b == 0)
    return;

  /* (1) A ROTATED RUN IS EMITTED, NOT LOST. This is the HOME shape: the status
   * band draws its one line TANGENTIALLY, so every
   * run of it carries a non-zero angle. Before 0xC2 that line was a named gap
   * and this counter carried it; now it is one text_angle op per run behind one
   * face, and the loss counter stays at zero — rotation is not a loss any more,
   * because there is nothing left to lose. */
  (void)lk_sketch_text_reset(c);
  {
    wire_op ops[8];
    int n;
    (void)lk_text_draw(c, 120, 120, "ALE", 3, 20, 8192, (uint8_t)LK_TOKEN_TEXT);
    CHECK(lk_sketch_text_stats_get(c, &st) == GFX_OP_OK, "stats readable");
    CHECK(st.ops == 3u, "three rotated runs are three ops (got %u)",
          (unsigned)st.ops);
    CHECK(st.dropped == 0u,
          "a rotated run is NOT a loss: nothing was dropped (got %u)",
          (unsigned)st.dropped);
    CHECK(lk_sketch_flush(c) == GFX_OP_OK, "the rotated segment closes");
    frame = lk_sketch_frame(c, &len);
    CHECK(frame != 0 && len > 0, "a rotated-only draw now OPENS a segment");
    if (frame != 0 && len > 0) {
      n = decode(frame, len, ops, 8);
      CHECK(n == 5, "face + three runs + END_FRAME (got %d)", n);
      if (n == 5) {
        CHECK(ops[0].op == (uint8_t)GFX_OP_FONT_FACE,
              "the face is still first (got 0x%02x)", (unsigned)ops[0].op);
        CHECK(count_op(ops, n, GFX_OP_TEXT_RUN) == 3,
              "all three rotated runs ride the one text op (got %d)",
              count_op(ops, n, GFX_OP_TEXT_RUN));
        for (i = 0; i < 3; i++) {
          CHECK(rd_i16(ops[1 + i].body + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF) != 0,
                "run %d keeps its own angle on the wire", i);
        }
        CHECK(crc_ok(frame, len), "the rotated frame's CRC is valid");
      }
    }
    /* NOTHING THE SEAM WROTE CAN PAINT: the same claim as the upright half, on
     * the frame whose op this build has no verb for. */
    {
      uint64_t before = work_hash(c->work);
      lk_ccanvas copy = canvas_copy(&c->cc, b);
      gfx_exec_result r = gfx_exec_frame_res(&copy, 0, frame, len);
      CHECK(work_hash(copy.work) == before,
            "a frame of refused text_angle ops moves no pixel");
      CHECK(r.ops_drawn == 0, "and draws nothing (got %d)", r.ops_drawn);
    }
  }

  /* (2) A RUN THE ARENA CANNOT HOLD IS COUNTED, NOT SILENTLY LOST. The draw's
   * rows now have one frame each, so the overflow is measured on the INTENT
   * segment: two 96-run lines (LK_TEXT_MAX_RUNS) in one segment exceed the
   * 1,536 B sketch arena. Every run is either an op or a counted drop, and the
   * frame still frames and CRCs. */
  {
    uint16_t dropped = 0u;
    uint16_t colour = token_colour(c, LK_TOKEN_TEXT);
    (void)lk_sketch_text_reset(c);
    for (i = 0; i < 192; i++) {
      if (lk_sketch_text(c, (int16_t)(i % 96), (int16_t)(i < 96 ? 60 : 80),
                         12u, colour, (const uint8_t *)"A", 1u) != GFX_OP_OK)
        dropped += 1u;
    }
    CHECK(lk_sketch_text_lost(c, dropped) == GFX_OP_OK,
          "the refusals are reported as losses");
  }
  CHECK(lk_sketch_text_stats_get(c, &st) == GFX_OP_OK, "stats readable");
  CHECK(st.ops + st.dropped == 192u,
        "every run of both lines is an op or a counted drop: %u + %u != 192",
        (unsigned)st.ops, (unsigned)st.dropped);
  CHECK(st.dropped > 0u, "the arena really was too small: dropped is %u",
        (unsigned)st.dropped);

  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "the frame closes with drops in it");
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0, "a frame with dropped runs is still a frame");
  if (frame != 0 && len > 0) {
    wire_op ops[160];
    int n = decode(frame, len, ops, 160);
    CHECK(n > 0, "the frame decodes after the drops (got %d)", n);
    CHECK(crc_ok(frame, len), "the CRC is valid after the drops");
    CHECK(count_op(ops, n, GFX_OP_TEXT_RUN) == (int)st.ops,
          "the ops in the frame are the ops the counter counted (%d vs %u)",
          count_op(ops, n, GFX_OP_TEXT_RUN), (unsigned)st.ops);
    CHECK(count_op(ops, n, GFX_OP_FONT_FACE) == 1,
          "one face, even when runs were dropped");
    for (i = 0; i < n; i++) {
      if (ops[i].op != GFX_OP_TEXT_RUN)
        continue;
      CHECK(rd_i16(ops[i].body + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF) == 0,
            "an upright draw states angle 0 (op %d)", i);
    }
    /* Nothing in it draws: the losses cannot move a pixel either way. */
    {
      uint64_t before = work_hash(c->work);
      lk_ccanvas copy = canvas_copy(&c->cc, b);
      gfx_exec_result r = gfx_exec_frame_res(&copy, 0, frame, len);
      CHECK(work_hash(copy.work) == before,
            "a frame of refused text ops moves no pixel");
      CHECK(r.ops_drawn == 0, "and draws nothing (got %d)", r.ops_drawn);
    }
  }

  /* (3) THE RESET IS THE FRAME'S. lk_draw calls it; here it is called directly,
   * which is what makes the numbers above per frame rather than per process. */
  CHECK(lk_sketch_text_reset(c) == GFX_OP_OK, "the reset answers OK");
  CHECK(lk_sketch_text_stats_get(c, &st) == GFX_OP_OK &&
            st.ops == 0u && st.dropped == 0u,
        "the frame's counters start at zero (ops %u, dropped %u)",
        (unsigned)st.ops, (unsigned)st.dropped);
}

/* ── gate: text-wire-segment ────────────────────────────────────────────── */

static void gate_segment(void) {
  lk_core *ring_only = fresh(g_arena_a);
  lk_core *with_text = fresh(g_arena_b);
  lk_core *blank_a = 0;
  lk_core *blank_b = 0;
  size_t len = 0;
  size_t ring_len = 0;
  wire_op ops[64];
  int n;

  CHECK(ring_only != 0 && with_text != 0, "two arenas init");
  if (ring_only == 0 || with_text == 0)
    return;

  /* The ring alone, on its own core. */
  CHECK(lk_ring(ring_only, 120, 120, 60) == GFX_OP_OK, "the ring emits");
  CHECK(lk_sketch_flush(ring_only) == GFX_OP_OK, "its segment closes");
  CHECK(lk_sketch_frame(ring_only, &ring_len) != 0 && ring_len > 0,
        "the ring's frame is readable");

  /* The ring, then the draw's INTENT through the seam's own verbs: both ride
   * the segment the ring opened — one frame, the ring first. The sampler's
   * rows are separate coverage_blit frames, measured at the end of this gate. */
  (void)lk_sketch_text_reset(with_text);
  CHECK(lk_ring(with_text, 120, 120, 60) == GFX_OP_OK, "the ring emits");
  CHECK(lk_sketch_text(with_text, 60, 120, 16u,
                       token_colour(with_text, LK_TOKEN_TEXT),
                       (const uint8_t *)"A", 1u) == GFX_OP_OK,
        "the first run emits");
  CHECK(lk_sketch_text(with_text, 76, 120, 16u,
                       token_colour(with_text, LK_TOKEN_TEXT),
                       (const uint8_t *)"L", 1u) == GFX_OP_OK,
        "the second run emits");
  CHECK(lk_sketch_flush(with_text) == GFX_OP_OK, "ONE segment closes");
  {
    const uint8_t *f = lk_sketch_frame(with_text, &len);
    CHECK(f != 0 && len > 0, "one frame carries the ring and the text");
    if (f == 0 || len == 0)
      return;
    n = decode(f, len, ops, 64);
    CHECK(n == 5, "ring + face + two runs + END_FRAME is five ops (got %d)", n);
    if (n != 5)
      return;
    CHECK(ops[0].op == (uint8_t)GFX_OP_RING,
          "the ring is still the frame's first op (got 0x%02x)",
          (unsigned)ops[0].op);
    /* The face is emitted AHEAD OF THE FIRST RUN, in op order. It is the HEAD
     * of every segment whose text comes first; a segment that already carries
     * content ops cannot be re-ordered, and the header says so. */
    CHECK(ops[1].op == (uint8_t)GFX_OP_FONT_FACE,
          "the face precedes the first text op (got 0x%02x)",
          (unsigned)ops[1].op);
    CHECK(count_op(ops, n, GFX_OP_FONT_FACE) == 1, "and there is one of it");
    CHECK(count_op(ops, n, GFX_OP_TEXT_RUN) == 2, "two upright runs");
  }

  /* AND THE TEXT OPS IN IT PAINT NOTHING: the same mixed frame executed into a
   * blank copy is the ring-only frame executed into a blank copy, pixel for
   * pixel and draw call for draw call. The ring is the only thing either can
   * paint, which is exactly the claim this seam has to keep. */
  blank_a = fresh(g_arena_c);
  blank_b = fresh(g_arena_d);
  CHECK(blank_a != 0 && blank_b != 0, "two blank canvases init");
  if (blank_a != 0 && blank_b != 0) {
    lk_ccanvas mixed = canvas_copy(&blank_a->cc, blank_b);
    gfx_exec_result r_mixed;
    uint64_t mixed_hash;
    int mixed_ops;
    int mixed_skip;
    const uint8_t *rf;
    size_t rf_len = 0;
    lk_ccanvas ring_cp;
    gfx_exec_result r_ring;
    uint64_t ring_hash;
    int ring_ops;
    int ring_skip;

    memset(blank_a->work, 0, (size_t)LK_COLOR_WORK_BYTES);
    memset(blank_b->work, 0, (size_t)LK_COLOR_WORK_BYTES);

    mixed = canvas_copy(&blank_a->cc, blank_b);
    r_mixed = gfx_exec_frame_res(&mixed, 0, lk_sketch_frame(with_text, &len),
                                 len);
    mixed_hash = work_hash(mixed.work);
    mixed_ops = mixed.gfx_ops;
    mixed_skip = r_mixed.ops_skipped;

    rf = lk_sketch_frame(ring_only, &rf_len);
    CHECK(rf != 0 && rf_len > 0, "the ring-only frame is readable");
    if (rf == 0 || rf_len == 0)
      return;
    ring_cp = canvas_copy(&blank_a->cc, blank_b);
    r_ring = gfx_exec_frame_res(&ring_cp, 0, rf, rf_len);
    ring_hash = work_hash(ring_cp.work);
    ring_ops = ring_cp.gfx_ops;
    ring_skip = r_ring.ops_skipped;

    CHECK(ring_hash == mixed_hash,
          "the mixed frame paints exactly the ring-only frame's pixels");
    CHECK(ring_ops == mixed_ops,
          "and makes the same number of draw calls (%d vs %d)", ring_ops,
          mixed_ops);
    CHECK(mixed_skip == ring_skip + 3,
          "the three text ops of the mixed frame are counted refusals (%d vs %d)",
          mixed_skip, ring_skip);
  }

  /* The OTHER half: a real draw paints its rows through coverage_blit at
   * call time. Its cost record gains a draw call per row, while the intent
   * frame above still paints nothing. */
  {
    lk_core *draw = fresh(g_arena_a);
    int before;
    CHECK(draw != 0, "the coverage arena inits");
    if (draw == 0)
      return;
    before = draw->cc.gfx_ops;
    CHECK(lk_text_draw(draw, 60, 120, "AL", 2, 16, 0,
                       (uint8_t)LK_TOKEN_TEXT) == 2,
          "the draw inks both runs");
    CHECK(draw->cc.gfx_ops > before,
          "the sampler's coverage rows reached the canvas (%d draw calls)",
          draw->cc.gfx_ops - before);
  }
}

/* ── gate: text-wire-determinism ────────────────────────────────────────── */

static void gate_determinism(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  const uint8_t *fa;
  const uint8_t *fb;
  size_t la = 0;
  size_t lb = 0;
  static uint8_t copy_a[4096];
  static uint8_t copy_b[4096];

  CHECK(a != 0 && b != 0, "two arenas init");
  if (a == 0 || b == 0)
    return;
  (void)lk_sketch_text_reset(a);
  (void)lk_sketch_text_reset(b);
  (void)lk_text_draw(a, 30, 70, "ALE", 3, 22, 0, (uint8_t)LK_TOKEN_TEXT);
  (void)lk_text_draw(b, 30, 70, "ALE", 3, 22, 0, (uint8_t)LK_TOKEN_TEXT);
  CHECK(lk_sketch_flush(a) == GFX_OP_OK && lk_sketch_flush(b) == GFX_OP_OK,
        "both segments close");
  fa = lk_sketch_frame(a, &la);
  fb = lk_sketch_frame(b, &lb);
  CHECK(fa != 0 && fb != 0, "both frames are readable");
  CHECK(la == lb, "the same calls build the same length (%u vs %u)", (unsigned)la,
        (unsigned)lb);
  if (fa != 0 && fb != 0 && la == lb && la <= sizeof(copy_a)) {
    memcpy(copy_a, fa, la);
    memcpy(copy_b, fb, lb);
    CHECK(memcmp(copy_a, copy_b, la) == 0,
          "the same call sequence emits the same bytes on two cores");
  }
  CHECK(work_hash(a->work) == work_hash(b->work),
        "and the same pixels (the seam is not state of its own)");
}

int main(int argc, char **argv) {
  const char *gate = argc > 2 && strcmp(argv[1], "--gate") == 0 ? argv[2] : "";

  build_atlas();
  if (strcmp(gate, "text-wire-ops") == 0) {
    gate_ops();
  } else if (strcmp(gate, "text-wire-execute") == 0) {
    gate_execute();
  } else if (strcmp(gate, "text-wire-face") == 0) {
    gate_face();
  } else if (strcmp(gate, "text-wire-losses") == 0) {
    gate_losses();
  } else if (strcmp(gate, "text-wire-segment") == 0) {
    gate_segment();
  } else if (strcmp(gate, "text-wire-determinism") == 0) {
    gate_determinism();
  } else {
    printf("usage: %s --gate <name>\n", argv[0]);
    return 2;
  }
  if (g_failures != 0) {
    printf("FAIL %d check(s)\n", g_failures);
    return 1;
  }
  printf("ok\n");
  return 0;
}
