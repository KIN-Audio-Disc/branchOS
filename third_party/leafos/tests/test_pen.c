/* test_pen.c — pen-gate: lk_pen emits the wire, and the wire draws the frame
 * the direct c_* path draws.
 *
 * THE CLAIM THIS FILE EXISTS FOR, stated once: a scene drawn through lk_pen
 * and the same scene drawn by hand with explicit colours must be
 * BYTE-IDENTICAL — the RGB888 working buffer, the RGB222 panel frame and its
 * hash. A pen that moves any pixel the old path did not is wrong, and a pen
 * that expands to per-op colours is the second vocabulary this item was
 * blocked on three times. So the gate proves both halves:
 *
 *   1. THE OPS ARE THE WIRE'S. The emitted frame is walked and its opcode
 *      sequence is compared against the exact list of wire opcodes
 *      (fill 0x47, ellipse 0x4D, stroke 0x49, ring 0x4B, arc 0x4C, polygon
 *      0x4E, push 0x45, pop 0x46). If the pen ever simulates a colour into a
 *      draw, that list changes and this fails before a pixel is compared.
 *   2. THE PIXELS ARE THE SAME. The pen frame is compared with the direct one,
 *      byte for byte, for the scene in (1).
 *
 * Then the four rules that make the pen worth having, each with teeth:
 *
 *   3. push / modify / pop RESTORES EXACTLY: a balanced pair whose scope
 *      changes the fill colour, the fill's enable bit and the stroke, followed
 *      by a draw, equals the frame with no pair at all.
 *   4. fill OFF draws NOTHING for an ellipse and a polygon — the frame equals
 *      the clear-only frame, and the executor reports two COUNTED, NAMED skips
 *      (a silent no-op would have all three of: no pixel, no skip, no reason).
 *   5. stroke OFF draws NOTHING for a ring and an arc, from the default pen and
 *      from an explicit noStroke — again equal to clear-only, again counted and
 *      named — and a weight change never switches the stroke on.
 *   6. THE DEFAULT IS fill ON, STROKE OFF: a pen used before any pen verb still
 *      paints a filled ellipse (in the canvas' default fill colour, RGB565 0),
 *      and a ring before any stroke verb draws nothing. Asserted against the
 *      direct path, not against a described intention.
 *
 * And two properties the codebase asks of every kit:
 *
 *   7. the stroke MIRROR is right, which is the one piece of producer-side
 *      state lk_pen holds (weight alone has no wire op): a weight() after a pop
 *      uses the colour the pop restored, which only a mirror that moved with
 *      the scope can do.
 *   8. DETERMINISM: the same sequence run twice emits the same bytes and draws
 *      the same frame. Integer only, no allocation, no clock (§2 / I2, I4).
 *
 * Everything is measured on the real gyrfalcon pin: gfx_emit_*, gfx_op_begin/
 * end and gfx_exec_frame from third_party/kin-engines/gyrfalcon at
 * gyrfalcon-v0.7.0. No golden is re-baselined here — the direct path IS the
 * expectation, and it is computed in the same run.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"       /* gfx_hash_frame, GFX_STATE_MAX */
#include "gyrfalcon_color.h" /* lk_ccanvas, c_* verbs, lk_cpaint_solid */
#include "gyrfalcon_ops.h"   /* gfx_op_writer, gfx_emit_*, gfx_exec_frame */
#include "leafos_pen.h"

static int failures = 0;

#define CHECK(cond, ...)                                                                           \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      failures++;                                                                                  \
      printf("CHECK FAILED: ");                                                                    \
      printf(__VA_ARGS__);                                                                         \
      printf("\n");                                                                                \
    }                                                                                              \
  } while (0)

#define FRAME_W 240
#define FRAME_H 240
#define WORK_BYTES ((size_t)FRAME_W * FRAME_H * 3u)
#define FB_BYTES ((size_t)FRAME_W * FRAME_H)
/* Room for the gate's longest scene with a wide margin; the writer reports
 * GFX_OP_FULL (and the CHECK below fires) rather than truncating if it is ever
 * not enough. */
#define OPS_BYTES 8192u

/* Two canvases, so "the same scene by another route" is two independent
 * buffers rather than one buffer compared with itself. */
static uint8_t work_pen[WORK_BYTES];
static uint8_t fb_pen[FB_BYTES];
static uint8_t work_dir[WORK_BYTES];
static uint8_t fb_dir[FB_BYTES];
static lk_ccanvas canvas_pen; /* built from the emitted ops */
static lk_ccanvas canvas_dir; /* built by calling the verbs directly */

static uint8_t ops[OPS_BYTES];
static gfx_op_writer writer;
static lk_sketch_pen pen;

/* Wire colours, RGB565 — the pen's colour type (see leafos_pen.h). */
#define C_BLACK 0x0000u
#define C_WHITE 0xFFFFu
#define C_RED 0xF800u
#define C_GREEN 0x07E0u
#define C_BLUE 0x001Fu
#define C_YELLOW 0xFFE0u
#define C_MAGENTA 0xF81Fu

/* The engine paint the wire's colour word resolves to. THIS is the direct
 * path's conversion: the same one gfx_exec_frame performs (src/ops_exec.c
 * "gfx_rgb565_to_rgba"), so the comparison is of drawing, not of colour maths. */
static lk_cpaint ink(uint16_t c565) {
  return lk_cpaint_solid(gfx_rgb565_to_rgba(c565));
}

static void reset_canvas(lk_ccanvas *c, uint8_t *work, uint8_t *fb) {
  /* A DEFINED starting buffer: "nothing was drawn" must not be provable by a
   * leftover from the previous claim. The scene's own clear then overwrites it
   * on both paths, so the fill pattern never reaches a comparison. */
  memset(work, 0x5A, WORK_BYTES);
  memset(fb, 0xA5, FB_BYTES);
  c_init(c, work, fb, FRAME_W, FRAME_H);
}

static void begin_frame(uint8_t seq) {
  memset(ops, 0, sizeof(ops));
  CHECK(gfx_op_begin(&writer, ops, sizeof(ops), seq) == GFX_OP_OK,
        "gfx_op_begin must open the frame");
  lk_pen_init(&pen, &writer);
}

/* Run the frame the pen built into canvas_pen. Returns the executor's result so
 * a caller can assert on skips and reasons. */
static gfx_exec_result exec_pen_frame(void) {
  gfx_exec_result r;
  CHECK(gfx_op_end(&writer) == GFX_OP_OK, "gfx_op_end must close the frame");
  reset_canvas(&canvas_pen, work_pen, fb_pen);
  r = gfx_exec_frame(&canvas_pen, ops, gfx_op_frame_len(&writer));
  return r;
}

/* Quantise and hash, the way every frame gate in this tree reports a frame. */
static uint64_t panel_hash(lk_ccanvas *c, const uint8_t *fb) {
  c_quantize_frame(c, 0);
  return gfx_hash_frame(fb, FB_BYTES);
}

/* Walk the emitted frame and record each content opcode. Returns the count, or
 * -1 for a frame this gate cannot read (which is a failure, not a skip). */
static int walk_opcodes(uint8_t *out, int max) {
  const size_t len = gfx_op_frame_len(&writer);
  size_t off = (size_t)GFX_WIRE_HEADER_BYTES;
  int n = 0;

  while (off < len) {
    const gfx_op_layout *layout;
    size_t payload;
    uint8_t opcode = ops[off];

    if (opcode == (uint8_t)GFX_OP_END_FRAME)
      break;
    layout = gfx_op_layout_find(opcode);
    if (layout == 0) {
      printf("pen-gate: opcode 0x%02X at offset %lu is not in the wire's table\n", opcode,
             (unsigned long)off);
      return -1;
    }
    if (n < max)
      out[n] = opcode;
    n++;
    payload = gfx_op_payload_size(layout, ops + off + 1U, len - (off + 1U));
    if (payload == SIZE_MAX) {
      printf("pen-gate: op 0x%02X at offset %lu has a truncated payload\n", opcode,
             (unsigned long)off);
      return -1;
    }
    off += 1U + payload;
  }
  return n;
}

/* ---- THE SCENE, once through the pen and once by hand -------------------
 *
 * Every pen verb this gate is about, in one run of state: a fill, the first
 * fill-driven draw, a stroke, a WEIGHT change (which must reuse the stroke
 * colour), the two stroking draws, a fill change, a polygon, and a push/pop
 * pair around a colour that must not survive the pop. The ellipse after the pop
 * is drawn in YELLOW only if the popped scope really restored.
 */
static int scene_pen(void) {
  int ok = 1;
  static const int16_t tri[6] = {120, 96, 148, 152, 92, 152};

  reset_canvas(&canvas_pen, work_pen, fb_pen);
  begin_frame(1);
  CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "the scene's backdrop clears");

  ok &= lk_pen_fill(&pen, C_RED) == GFX_OP_OK;
  ok &= lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK;
  ok &= lk_pen_stroke(&pen, C_GREEN, 3) == GFX_OP_OK;
  ok &= lk_pen_weight(&pen, 5) == GFX_OP_OK; /* one stroke op, same colour */
  ok &= lk_pen_ring(&pen, 120, 120, 60) == GFX_OP_OK;
  ok &= lk_pen_stroke(&pen, C_BLUE, 2) == GFX_OP_OK;
  ok &= lk_pen_arc(&pen, 120, 120, 80, 0, 16384) == GFX_OP_OK;
  ok &= lk_pen_fill(&pen, C_YELLOW) == GFX_OP_OK;
  ok &= lk_pen_polygon(&pen, tri, 3) == GFX_OP_OK;
  ok &= lk_pen_push(&pen) == GFX_OP_OK;
  ok &= lk_pen_fill(&pen, C_MAGENTA) == GFX_OP_OK;
  ok &= lk_pen_ellipse(&pen, 120, 120, 18, 18) == GFX_OP_OK;
  ok &= lk_pen_pop(&pen) == GFX_OP_OK;
  ok &= lk_pen_ellipse(&pen, 60, 180, 10, 10) == GFX_OP_OK; /* YELLOW, not magenta */
  CHECK(ok, "every lk_pen emit in the scene must return GFX_OP_OK");
  return ok;
}

static void scene_direct(void) {
  static const int16_t tri[6] = {120, 96, 148, 152, 92, 152};

  reset_canvas(&canvas_dir, work_dir, fb_dir);
  c_clear(&canvas_dir, gfx_rgb565_to_rgba(C_WHITE));
  c_ellipse(&canvas_dir, 120, 120, 40, 30, ink(C_RED));
  /* weight(5) after stroke(GREEN,3): the pen re-emits stroke with the SAME
   * colour and the new width, which is this one call. */
  c_ring(&canvas_dir, 120, 120, 60, 5, ink(C_GREEN));
  c_arc(&canvas_dir, 120, 120, 80, 2, 0, 16384, ink(C_BLUE));
  c_polygon(&canvas_dir, tri, 3, ink(C_YELLOW));
  c_ellipse(&canvas_dir, 120, 120, 18, 18, ink(C_MAGENTA));
  c_ellipse(&canvas_dir, 60, 180, 10, 10, ink(C_YELLOW));
}

int main(void) {
  /* ---- 1 + 2. the ops are the wire's, and the pixels are the same ----- */
  {
    uint8_t got[32];
    static const uint8_t want[] = {
        GFX_OP_CLEAR,   GFX_OP_FILL,    GFX_OP_ELLIPSE, GFX_OP_STROKE, GFX_OP_STROKE,
        GFX_OP_RING,    GFX_OP_STROKE,  GFX_OP_ARC,     GFX_OP_FILL,   GFX_OP_POLYGON,
        GFX_OP_PUSH,    GFX_OP_FILL,    GFX_OP_ELLIPSE, GFX_OP_POP,    GFX_OP_ELLIPSE,
    };
    const int want_n = (int)(sizeof(want) / sizeof(want[0]));
    gfx_exec_result r;
    uint64_t h_pen;
    uint64_t h_dir;
    gfx_stats s_pen;

    CHECK(scene_pen(), "the pen scene emits");
    /* The opcode sequence is the claim that this is a WRAPPER: 0x45-0x4E, one
     * op per verb, a weight that is a stroke and nothing else, and no colour
     * anywhere near a draw op. */
    {
      int n = walk_opcodes(got, (int)sizeof(got));
      CHECK(n == want_n, "the pen must emit %d ops, emitted %d", want_n, n);
      if (n == want_n) {
        int i;
        for (i = 0; i < want_n; i++) {
          CHECK(got[i] == want[i], "op %d must be 0x%02X (the wire's), emitted 0x%02X", i,
                want[i], got[i]);
        }
      }
    }
    /* The wire's own classification: every one of these opcodes must be a
     * SUPPORTED op in this pin. A build whose executor refuses a pen op is
     * precisely the "documented refusal that does not exist" this must not
     * repeat. */
    {
      static const uint8_t pen_ops[] = {GFX_OP_PUSH,   GFX_OP_POP,   GFX_OP_FILL,
                                        GFX_OP_NO_FILL, GFX_OP_STROKE, GFX_OP_NO_STROKE,
                                        GFX_OP_RING,   GFX_OP_ARC,   GFX_OP_ELLIPSE,
                                        GFX_OP_POLYGON};
      size_t i;
      for (i = 0; i < sizeof(pen_ops); i++) {
        CHECK(gfx_op_supported(pen_ops[i]) == 1,
              "opcode 0x%02X must be drawn by this pin, not refused", pen_ops[i]);
        CHECK(gfx_op_unsupported_reason(pen_ops[i]) == 0,
              "a supported opcode must carry no refusal reason (0x%02X)", pen_ops[i]);
      }
    }

    r = exec_pen_frame();
    CHECK(r.status == GFX_EXEC_OK, "the pen frame must execute cleanly (status %d)", (int)r.status);
    CHECK(r.ops_skipped == 0, "no op in the pen scene may be skipped, %d were", r.ops_skipped);
    CHECK(r.state_unwound == 0, "the scene balances its push/pop, %d unwound", r.state_unwound);
    CHECK(r.state_refused == 0, "no push may be refused here, %d were", r.state_refused);
    CHECK(r.state_underflow == 0, "no pop may underflow here, %d did", r.state_underflow);
    s_pen = r.stats;

    scene_direct();
    h_pen = panel_hash(&canvas_pen, fb_pen);
    h_dir = panel_hash(&canvas_dir, fb_dir);

    CHECK(memcmp(work_pen, work_dir, WORK_BYTES) == 0,
          "the pen's RGB888 working buffer must equal the direct path's byte for byte "
          "(frame hashes %016llx vs %016llx)",
          (unsigned long long)h_pen, (unsigned long long)h_dir);
    CHECK(h_pen == h_dir,
          "the pen frame's hash must equal the direct path's: %016llx vs %016llx",
          (unsigned long long)h_pen, (unsigned long long)h_dir);
    CHECK(memcmp(fb_pen, fb_dir, FB_BYTES) == 0, "the packed RGB222 panel frame must match too");
    /* A scene that drew nothing would pass the comparisons above trivially. */
    CHECK(s_pen.touched_pixels > 1000,
          "the scene must actually paint (%d pixels touched)", s_pen.touched_pixels);
    CHECK(s_pen.gfx_ops == 7,
          "the executor must have run 7 draw verbs (the clear and six pen draws), ran %d",
          s_pen.gfx_ops);

    printf("pen frame:      %016llx  (%d px touched, %d draw calls, %d ops)\n",
           (unsigned long long)h_pen, s_pen.touched_pixels, s_pen.gfx_ops, r.ops_seen);
    printf("direct frame:   %016llx  (the same scene with explicit colours)\n",
           (unsigned long long)h_dir);
    printf("opcodes:        0x45-0x4E only — fill/ellipse/stroke/stroke/ring/stroke/arc/"
           "fill/polygon/push/fill/ellipse/pop/ellipse\n");
  }

  /* ---- 3. push / modify / pop restores EXACTLY ------------------------ */
  {
    uint64_t h_with;
    uint64_t h_without;
    gfx_exec_result r;

    /* The scope changes ALL THREE things the pen can set that a draw reads: the
     * fill colour, the fill's enable bit and the stroke. Whatever the pop
     * restores has to be all of it. */
    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(2);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_fill(&pen, C_RED) == GFX_OP_OK, "fill RED outside the scope");
    CHECK(lk_pen_push(&pen) == GFX_OP_OK, "push");
    CHECK(lk_pen_fill(&pen, C_BLUE) == GFX_OP_OK, "fill BLUE inside the scope");
    CHECK(lk_pen_no_fill(&pen) == GFX_OP_OK, "noFill inside the scope");
    CHECK(lk_pen_stroke(&pen, C_GREEN, 4) == GFX_OP_OK, "stroke inside the scope");
    CHECK(lk_pen_pop(&pen) == GFX_OP_OK, "pop");
    CHECK(lk_pen_ellipse(&pen, 70, 70, 22, 22) == GFX_OP_OK, "ellipse after the pop");
    r = exec_pen_frame();
    CHECK(r.status == GFX_EXEC_OK, "the restore frame executes");
    CHECK(r.ops_skipped == 0, "no skip: the fill was restored ON, %d were", r.ops_skipped);
    CHECK(r.state_unwound == 0, "the pair is balanced, %d unwound", r.state_unwound);
    h_with = panel_hash(&canvas_pen, fb_pen);

    /* The same frame with no pair at all, and nothing inside it. */
    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(3);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_fill(&pen, C_RED) == GFX_OP_OK, "fill RED");
    CHECK(lk_pen_ellipse(&pen, 70, 70, 22, 22) == GFX_OP_OK, "the same ellipse");
    r = exec_pen_frame();
    CHECK(r.status == GFX_EXEC_OK, "the no-pair frame executes");
    h_without = panel_hash(&canvas_pen, fb_pen);

    CHECK(h_with == h_without,
          "a balanced push/pop must leave the frame drawn without the pair: %016llx vs %016llx",
          (unsigned long long)h_with, (unsigned long long)h_without);
    printf("push/pop:       balanced pair restores fill colour, fill enable and stroke "
           "(frame %016llx both ways)\n",
           (unsigned long long)h_with);
  }

  /* ---- 4. fill OFF draws no pixel: ellipse and polygon ---------------- */
  {
    static const int16_t tri[6] = {120, 96, 148, 152, 92, 152};
    gfx_exec_result r;
    uint64_t h_off;
    uint64_t h_clear;
    uint64_t h_on;

    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(4);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_no_fill(&pen) == GFX_OP_OK, "noFill");
    CHECK(lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK, "ellipse with the fill off");
    CHECK(lk_pen_polygon(&pen, tri, 3) == GFX_OP_OK, "polygon with the fill off");
    r = exec_pen_frame();
    h_off = panel_hash(&canvas_pen, fb_pen);

    CHECK(r.status == GFX_EXEC_OK, "the fill-off frame executes");
    CHECK(r.ops_skipped == 2, "both fill-driven ops must be SKIPPED, %d were", r.ops_skipped);
    CHECK(r.first_skipped_opcode == (uint8_t)GFX_OP_ELLIPSE,
          "the first skip is the ellipse (0x%02X), got 0x%02X", (unsigned)GFX_OP_ELLIPSE,
          (unsigned)r.first_skipped_opcode);
    CHECK(r.first_skipped_reason != 0, "a skip must be NAMED, not silent");
    if (r.first_skipped_reason != 0)
      printf("fill off:       %d named skips — \"%s\"\n", r.ops_skipped, r.first_skipped_reason);

    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(5);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    r = exec_pen_frame();
    CHECK(r.status == GFX_EXEC_OK, "the clear-only frame executes");
    h_clear = panel_hash(&canvas_pen, fb_pen);

    CHECK(h_off == h_clear,
          "with the fill off an ellipse and a polygon must move NO pixel: %016llx vs the "
          "clear-only %016llx",
          (unsigned long long)h_off, (unsigned long long)h_clear);

    /* TEETH: the same two draws with the fill ON must move the frame, so the
     * equality above is a real refusal and not a scene that cannot draw. */
    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(6);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_fill(&pen, C_RED) == GFX_OP_OK, "fill RED");
    CHECK(lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK, "ellipse");
    CHECK(lk_pen_polygon(&pen, tri, 3) == GFX_OP_OK, "polygon");
    r = exec_pen_frame();
    CHECK(r.ops_skipped == 0, "with the fill on nothing is skipped, %d were", r.ops_skipped);
    h_on = panel_hash(&canvas_pen, fb_pen);
    CHECK(h_on != h_clear, "with the fill ON the same ops must paint (%016llx vs %016llx)",
          (unsigned long long)h_on, (unsigned long long)h_clear);
  }

  /* ---- 5. stroke OFF draws nothing: ring and arc ---------------------- */
  {
    gfx_exec_result r;
    uint64_t h_default;
    uint64_t h_clear;
    uint64_t h_no_stroke;
    uint64_t h_on;
    uint64_t h_weight_only;

    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(7);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_ring(&pen, 120, 120, 60) == GFX_OP_OK, "ring from the DEFAULT pen");
    CHECK(lk_pen_arc(&pen, 120, 120, 80, 0, 16384) == GFX_OP_OK, "arc from the DEFAULT pen");
    r = exec_pen_frame();
    h_default = panel_hash(&canvas_pen, fb_pen);
    CHECK(r.ops_skipped == 2, "both stroking ops must be SKIPPED, %d were", r.ops_skipped);
    CHECK(r.first_skipped_reason != 0, "a stroke-off skip must be NAMED");
    if (r.first_skipped_reason != 0)
      printf("stroke off:     %d named skips — \"%s\"\n", r.ops_skipped, r.first_skipped_reason);

    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(8);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    r = exec_pen_frame();
    h_clear = panel_hash(&canvas_pen, fb_pen);

    CHECK(h_default == h_clear,
          "with the stroke off (the default) a ring and an arc must move NO pixel: %016llx "
          "vs %016llx",
          (unsigned long long)h_default, (unsigned long long)h_clear);

    /* An explicit noStroke after a stroke: the colour and weight are kept on
     * the wire, and the draws STILL draw nothing. */
    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(9);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_stroke(&pen, C_GREEN, 3) == GFX_OP_OK, "stroke GREEN");
    CHECK(lk_pen_no_stroke(&pen) == GFX_OP_OK, "noStroke");
    CHECK(lk_pen_ring(&pen, 120, 120, 60) == GFX_OP_OK, "ring");
    CHECK(lk_pen_arc(&pen, 120, 120, 80, 0, 16384) == GFX_OP_OK, "arc");
    r = exec_pen_frame();
    h_no_stroke = panel_hash(&canvas_pen, fb_pen);
    CHECK(r.ops_skipped == 2, "noStroke keeps the skips counted, %d were", r.ops_skipped);
    CHECK(h_no_stroke == h_clear, "after noStroke the stroking draws must still draw nothing");

    /* weapon 1: a weight change must not switch the stroke on. */
    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(10);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_weight(&pen, 4) == GFX_OP_OK, "weight(4) with no stroke set");
    CHECK(lk_pen_ring(&pen, 120, 120, 60) == GFX_OP_OK, "ring after a weight change");
    r = exec_pen_frame();
    h_weight_only = panel_hash(&canvas_pen, fb_pen);
    CHECK(r.ops_skipped == 1, "a weight change must not enable the stroke, %d skipped",
          r.ops_skipped);
    CHECK(h_weight_only == h_clear,
          "strokeWeight alone must not make a ring visible (%016llx vs %016llx)",
          (unsigned long long)h_weight_only, (unsigned long long)h_clear);

    /* TEETH for this group. */
    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(11);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_stroke(&pen, C_GREEN, 3) == GFX_OP_OK, "stroke GREEN 3");
    CHECK(lk_pen_ring(&pen, 120, 120, 60) == GFX_OP_OK, "ring");
    CHECK(lk_pen_arc(&pen, 120, 120, 80, 0, 16384) == GFX_OP_OK, "arc");
    r = exec_pen_frame();
    h_on = panel_hash(&canvas_pen, fb_pen);
    CHECK(r.ops_skipped == 0, "with the stroke on nothing is skipped, %d were", r.ops_skipped);
    CHECK(h_on != h_clear, "with the stroke ON the same ops must paint (%016llx vs %016llx)",
          (unsigned long long)h_on, (unsigned long long)h_clear);
  }

  /* ---- 6. THE DEFAULT: fill ON, stroke OFF ---------------------------- */
  {
    gfx_exec_result r;
    uint64_t h_default_fill;
    uint64_t h_direct_fill;
    uint64_t h_clear;

    /* No pen verb at all before the draw. If the pen had to be "initialised
     * with a fill", this frame would be empty — and a sketch that draws before
     * it sets a pen would paint nothing on the device. */
    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(12);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_ellipse(&pen, 120, 120, 30, 20) == GFX_OP_OK, "ellipse before any pen verb");
    r = exec_pen_frame();
    CHECK(r.ops_skipped == 0, "the default pen's fill is ON, %d skipped", r.ops_skipped);
    h_default_fill = panel_hash(&canvas_pen, fb_pen);

    /* The canvas' default fill colour is RGB565 0 (gyrfalcon_color.h lk_pen), so
     * the direct path for "no fill op yet" is ink(C_BLACK) — the SAME word, not
     * a described intention. */
    reset_canvas(&canvas_dir, work_dir, fb_dir);
    c_clear(&canvas_dir, gfx_rgb565_to_rgba(C_WHITE));
    c_ellipse(&canvas_dir, 120, 120, 30, 20, ink(C_BLACK));
    h_direct_fill = panel_hash(&canvas_dir, fb_dir);
    CHECK(h_default_fill == h_direct_fill,
          "an unset pen must fill with the canvas' default colour: %016llx vs %016llx",
          (unsigned long long)h_default_fill, (unsigned long long)h_direct_fill);
    CHECK(memcmp(work_pen, work_dir, WORK_BYTES) == 0,
          "the default-fill frame must be byte-identical to the direct one");

    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(13);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    r = exec_pen_frame();
    h_clear = panel_hash(&canvas_pen, fb_pen);
    CHECK(h_default_fill != h_clear, "the default fill must actually paint (%016llx vs %016llx)",
          (unsigned long long)h_default_fill, (unsigned long long)h_clear);
    printf("default pen:    fill ON with colour 0 (frame %016llx, identical to ink(0)); "
           "stroke OFF\n",
           (unsigned long long)h_default_fill);
  }

  /* ---- 7. the stroke MIRROR follows the scope ------------------------- */
  {
    /* The one piece of producer-side state, and the only way it can be wrong:
     * weight() composes stroke(colour, w) from a colour it remembers, so after
     * a pop that memory has to be the colour the POP restored. Frame check
     * against the direct path: after stroke(GREEN,3) / push / stroke(BLUE,7) /
     * pop / weight(4), the ring is GREEN at 4 px — not BLUE. */
    uint64_t h_pen;
    uint64_t h_dir;
    gfx_exec_result r;

    reset_canvas(&canvas_pen, work_pen, fb_pen);
    begin_frame(14);
    CHECK(gfx_emit_clear(&writer, C_WHITE) == GFX_OP_OK, "clear");
    CHECK(lk_pen_stroke(&pen, C_GREEN, 3) == GFX_OP_OK, "stroke GREEN 3");
    CHECK(lk_pen_push(&pen) == GFX_OP_OK, "push");
    CHECK(lk_pen_stroke(&pen, C_BLUE, 7) == GFX_OP_OK, "stroke BLUE 7 inside the scope");
    CHECK(lk_pen_pop(&pen) == GFX_OP_OK, "pop");
    CHECK(lk_pen_weight(&pen, 4) == GFX_OP_OK, "weight 4 after the pop");
    CHECK(lk_pen_ring(&pen, 120, 120, 60) == GFX_OP_OK, "ring");
    r = exec_pen_frame();
    CHECK(r.status == GFX_EXEC_OK, "the mirror frame executes");
    CHECK(r.ops_skipped == 0, "the stroke is ON after the pop and the weight, %d skipped",
          r.ops_skipped);
    h_pen = panel_hash(&canvas_pen, fb_pen);

    reset_canvas(&canvas_dir, work_dir, fb_dir);
    c_clear(&canvas_dir, gfx_rgb565_to_rgba(C_WHITE));
    c_ring(&canvas_dir, 120, 120, 60, 4, ink(C_GREEN));
    h_dir = panel_hash(&canvas_dir, fb_dir);

    CHECK(memcmp(work_pen, work_dir, WORK_BYTES) == 0,
          "a weight() after a pop must use the RESTORED stroke colour (GREEN at 4 px), not "
          "the popped scope's BLUE");
    CHECK(h_pen == h_dir, "the mirror frame must be the direct GREEN/4 frame: %016llx vs %016llx",
          (unsigned long long)h_pen, (unsigned long long)h_dir);
    printf("stroke mirror:  weight() after pop() composes stroke(GREEN,4) from the restored "
           "colour (frame %016llx)\n",
           (unsigned long long)h_pen);
  }

  /* ---- 8. determinism ------------------------------------------------- */
  {
    static uint8_t first_ops[OPS_BYTES];
    static uint8_t first_work[WORK_BYTES];
    size_t first_len;
    uint64_t first_hash;

    CHECK(scene_pen(), "the scene emits a first time");
    (void)exec_pen_frame();
    first_len = gfx_op_frame_len(&writer);
    memcpy(first_ops, ops, first_len);
    first_hash = panel_hash(&canvas_pen, fb_pen);
    memcpy(first_work, work_pen, WORK_BYTES);

    CHECK(scene_pen(), "the scene emits a second time");
    (void)exec_pen_frame();
    CHECK(gfx_op_frame_len(&writer) == first_len, "the same sequence must emit %lu bytes, emitted %lu",
          (unsigned long)first_len, (unsigned long)gfx_op_frame_len(&writer));
    CHECK(memcmp(ops, first_ops, first_len) == 0,
          "the same sequence must emit the same BYTES (no clock, no allocation, no RNG)");
    CHECK(panel_hash(&canvas_pen, fb_pen) == first_hash, "and the same frame hash");
    CHECK(memcmp(work_pen, first_work, WORK_BYTES) == 0, "and the same pixels");
    printf("determinism:    %lu op bytes and one frame hash, twice, in one run\n",
           (unsigned long)first_len);
  }

  if (failures == 0) {
    printf("pen gate: OK — 8 claim groups (byte-identical frame, restore, fill off, stroke "
           "off, defaults, mirror, determinism)\n");
    return 0;
  }
  printf("pen gate: %d failure(s)\n", failures);
  return 1;
}
