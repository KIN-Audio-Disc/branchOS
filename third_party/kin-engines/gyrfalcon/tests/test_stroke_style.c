/* test_stroke_style.c — gate `stroke-style-state` (wire op 0xCE).
 *
 * Claims proved here: the fixed payload is validated as one op (no partial
 * style); the default blend INHERITS the canvas mode and costs no pixels; the
 * four approved per-stroke blends change stroke pixels only, leaving fills and
 * the canvas blend untouched; push/pop restores the style; a bad selector is
 * refused by name. Open-path caps/joins are pen STATE here, not a pixel claim:
 * the only stroked primitives are the closed ring and arc.
 */
#include <string.h>

#include "gate.h"
#include "gyrfalcon_ops.h"

#define FRAME_CAP 1024U

static uint8_t g_work_a[LK_COLOR_WORK_BYTES];
static uint8_t g_work_b[LK_COLOR_WORK_BYTES];
static uint8_t g_frame[FRAME_CAP];
static uint8_t g_frame_b[FRAME_CAP];

static size_t make_frame(uint8_t *frame, int with_style, int blend, int with_fill) {
  gfx_op_writer writer;
  size_t len;

  gfx_op_begin(&writer, frame, FRAME_CAP, 0U);
  gfx_emit_clear(&writer, 0x8410U);
  if (with_fill) {
    gfx_emit_fill(&writer, 0x07E0U);
    gfx_emit_fill_rect(&writer, 104, 104, 12, 12, 0x07E0U);
  }
  gfx_emit_stroke(&writer, 0xF800U, 3U);
  if (with_style) {
    gfx_emit_stroke_style(&writer, (uint8_t)LK_CAP_ROUND, (uint8_t)LK_JOIN_BEVEL,
                          (uint8_t)blend);
  }
  gfx_emit_ring(&writer, 120, 120, 12U);
  gfx_op_end(&writer);
  len = gfx_op_frame_len(&writer);
  return len;
}

static gfx_exec_result run_frame(const uint8_t *frame, size_t len, uint8_t *work) {
  lk_ccanvas c;
  memset(work, 0, LK_COLOR_WORK_BYTES);
  c_init(&c, work, NULL, LK_COLOR_W, LK_COLOR_H);
  return gfx_exec_frame(&c, frame, len);
}

static void test_default_is_a_byte_noop(void) {
  size_t plain = make_frame(g_frame, 0, 0, 1);
  size_t inherited = make_frame(g_frame_b, 1, 0, 1);

  gfx_exec_result a = run_frame(g_frame, plain, g_work_a);
  gfx_exec_result b = run_frame(g_frame_b, inherited, g_work_b);
  CHECK(a.status == GFX_EXEC_OK && b.status == GFX_EXEC_OK,
        "both frames execute");
  CHECK(b.ops_drawn == a.ops_drawn + 1,
        "stroke_style(0) is a drawn state op, not a skipped one");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "stroke_style(0,0,0) changes no stroke or fill pixel");
}

static void test_four_blends_change_stroke_not_fill(void) {
  static const int modes[] = {LK_BLEND_SRC_OVER, LK_BLEND_LIGHTER,
                              LK_BLEND_MULTIPLY, LK_BLEND_SCREEN};
  size_t i;

  for (i = 0U; i < sizeof(modes) / sizeof(modes[0]); ++i) {
    size_t plain = make_frame(g_frame, 0, 0, 0);
    size_t styled = make_frame(g_frame_b, 1, modes[i], 0);
    gfx_exec_result a = run_frame(g_frame, plain, g_work_a);
    gfx_exec_result b = run_frame(g_frame_b, styled, g_work_b);
    CHECK(a.status == GFX_EXEC_OK && b.status == GFX_EXEC_OK,
          "the approved blend executes");
    if (modes[i] == LK_BLEND_SRC_OVER) {
      CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
            "an explicit SRC_OVER stroke is the canvas default");
    } else {
      CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) != 0,
            "an approved non-default per-stroke blend changes ring pixels");
    }
  }

  /* Fills keep the canvas mode: a frame with only a fill is identical with
   * and without the stroke_style op. */
  {
    gfx_op_writer writer;
    size_t with_style;
    size_t without_style;
    gfx_op_begin(&writer, g_frame, FRAME_CAP, 0U);
    gfx_emit_clear(&writer, 0x8410U);
    gfx_emit_fill(&writer, 0x07E0U);
    gfx_emit_fill_rect(&writer, 104, 104, 12, 12, 0x07E0U);
    gfx_op_end(&writer);
    without_style = gfx_op_frame_len(&writer);

    gfx_op_begin(&writer, g_frame_b, FRAME_CAP, 0U);
    gfx_emit_clear(&writer, 0x8410U);
    gfx_emit_stroke_style(&writer, 0U, 0U, (uint8_t)LK_BLEND_MULTIPLY);
    gfx_emit_fill(&writer, 0x07E0U);
    gfx_emit_fill_rect(&writer, 104, 104, 12, 12, 0x07E0U);
    gfx_op_end(&writer);
    with_style = gfx_op_frame_len(&writer);

    run_frame(g_frame, without_style, g_work_a);
    run_frame(g_frame_b, with_style, g_work_b);
    CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
          "a per-stroke blend never changes a fill pixel");
  }
}

static void test_refusal_and_scope(void) {
  lk_ccanvas c;
  uint8_t frame[FRAME_CAP];
  gfx_op_writer writer;
  gfx_exec_result result;

  memset(g_work_a, 0, sizeof(g_work_a));
  c_init(&c, g_work_a, NULL, LK_COLOR_W, LK_COLOR_H);
  gfx_op_begin(&writer, frame, FRAME_CAP, 0U);
  gfx_emit_stroke_style(&writer, 9U, 0U, 0U); /* cap out of range */
  gfx_op_end(&writer);
  result = gfx_exec_frame(&c, frame, gfx_op_frame_len(&writer));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 1,
        "a bad cap is one named skip, not a partial style");
  CHECK(result.first_skipped_opcode == GFX_OP_STROKE_STYLE &&
        result.first_skipped_reason != NULL,
        "the refusal names stroke_style");
  CHECK(c_pen_stroke_cap(&c) == LK_CAP_BUTT,
        "a refused cap leaves the pen's cap at its default");

  gfx_op_begin(&writer, frame, FRAME_CAP, 0U);
  gfx_emit_stroke_style(&writer, 0U, 0U, 0U);
  gfx_emit_stroke_style(&writer, (uint8_t)LK_CAP_SQUARE, (uint8_t)LK_JOIN_ROUND,
                        (uint8_t)LK_BLEND_SCREEN);
  gfx_emit_push(&writer);
  gfx_emit_stroke_style(&writer, (uint8_t)LK_CAP_BUTT, (uint8_t)LK_JOIN_MITER,
                        (uint8_t)LK_BLEND_SRC_OVER);
  gfx_emit_pop(&writer);
  gfx_op_end(&writer);
  result = gfx_exec_frame(&c, frame, gfx_op_frame_len(&writer));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "valid style ops and a scope execute");
  CHECK(c_pen_stroke_cap(&c) == LK_CAP_SQUARE &&
        c_pen_stroke_join(&c) == LK_JOIN_ROUND &&
        c_pen_stroke_blend(&c) == LK_BLEND_SCREEN,
        "push/pop restores the whole stroke style");
}

int main(void) {
  test_default_is_a_byte_noop();
  test_four_blends_change_stroke_not_fill();
  test_refusal_and_scope();
  return gate_finish("stroke-style-state");
}
