/* test_sketch.c — v7 sketch transport: one style record plus geometry-only
 * draw ops. The retired v5 state/colour draw numbers are named refusals. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"
#include "gyrfalcon_color.h"
#include "gyrfalcon_ops.h"
#include "leafos_pen.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("CHECK FAILED: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define OPS_BYTES 8192u
static uint8_t ops[OPS_BYTES];
static gfx_op_writer writer;
static lk_sketch_pen pen;
static uint8_t work[240u * 240u * 3u];
static uint8_t fb[240u * 240u];
static lk_ccanvas canvas;

static const uint8_t *find(uint8_t opcode) {
  size_t at = (size_t)GFX_WIRE_HEADER_BYTES;
  while (at < gfx_op_frame_len(&writer)) {
    const gfx_op_layout *l = gfx_op_layout_find(ops[at]);
    size_t n;
    if (l == 0) break;
    if (ops[at] == opcode) return ops + at + 1u;
    n = gfx_op_payload_size(l, ops + at + 1u,
                            gfx_op_frame_len(&writer) - at - 1u);
    if (n == SIZE_MAX) break;
    at += 1u + n;
  }
  return 0;
}

int main(void) {
  const uint8_t *p;
  static const uint8_t text[] = "KIN";

  memset(ops, 0, sizeof(ops));
  CHECK(gfx_op_begin(&writer, ops, sizeof(ops), 1u) == GFX_OP_OK, "open");
  lk_pen_init(&pen, &writer);
  CHECK(lk_pen_style_fill(&pen, (lk_rgba){80u, 140u, 255u, 200u}) == GFX_OP_OK,
        "fill style");
  CHECK(lk_pen_style_stroke(&pen, (lk_rgba){20u, 30u, 40u, 255u}, 2u) == GFX_OP_OK,
        "stroke style");
  CHECK(gfx_emit_rect(&writer, 10, 20, 30, 40, 0u) == GFX_OP_OK, "rect");
  CHECK(gfx_emit_ellipse(&writer, 120, 120, 40, 40) == GFX_OP_OK, "ellipse");
  CHECK(gfx_emit_line(&writer, 0, 0, 20, 20) == GFX_OP_OK, "line");
  CHECK(gfx_emit_text(&writer, 30, 40, 0u, 48u << 8, 1u, 0u, 3u, 0, 0, 0u,
                      text) == GFX_OP_OK, "text");
  p = find((uint8_t)GFX_OP_STYLE);
  CHECK(p != 0 && p[GFX_OP_STYLE_FILL_R_OFF] == 80u,
        "style record carries the exact fill ink");
  CHECK(pen.style.stroke_weight == 2u &&
        pen.style.mask == (LK_STYLE_FILL_ON | LK_STYLE_STROKE_ON),
        "one style record carries both inks and the weight");
  p = find((uint8_t)GFX_OP_RECT);
  CHECK(p != 0 && p[GFX_OP_RECT_X_OFF] == 10u &&
        gfxi_get_u16(p + GFX_OP_RECT_W_OFF) == 30u &&
        p[GFX_OP_RECT_RADIUS_OFF] == 0u,
        "rect is geometry-only with no reserved word and a radius");
  p = find((uint8_t)GFX_OP_TEXT);
  CHECK(p != 0 && p[GFX_OP_TEXT_N_OFF] == 3u &&
        gfxi_get_u16(p + GFX_OP_TEXT_EM_Q8_OFF) == 48u << 8 &&
        memcmp(p + GFX_OP_TEXT_PAYLOAD, text, 3u) == 0,
        "v7 text carries x/y/angle/em/font/align/n/spacing/flags/utf8, no ink");
  CHECK(gfx_op_end(&writer) == GFX_OP_OK, "close");
  memset(work, 0xff, sizeof(work)); memset(fb, 0, sizeof(fb));
  c_init(&canvas, work, fb, 240, 240);


  CHECK(gfx_op_supported((uint8_t)GFX_RETIRED_OP_TEXT) == 0, "retired text refused");
  CHECK(gfx_op_supported((uint8_t)GFX_RETIRED_OP_PEN_ALPHA) == 0, "retired pen_alpha refused");
  CHECK(gfx_op_supported((uint8_t)GFX_RETIRED_OP_TEXT_RUN) == 0, "retired text_run refused");

  printf("sketch-gate: %d failure(s)\n", failures);
  return failures != 0;
}
