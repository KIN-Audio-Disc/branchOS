/* test_pen_rgb888.c — exact 8-bit ink now travels in the v6 style record,
 * byte for byte, with per-ink alpha and no RGB565 round trip. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"
#include "gyrfalcon_color.h"
#include "gyrfalcon_ops.h"
#include "leafos_pen.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("CHECK FAILED: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t ops[4096];
static gfx_op_writer writer;
static lk_sketch_pen pen;
static uint8_t work[240u * 240u * 3u];
static uint8_t fb[240u * 240u];
static lk_ccanvas canvas;

static const uint8_t *style_payload(void) {
  size_t at = (size_t)GFX_WIRE_HEADER_BYTES;
  const uint8_t *last = 0;
  while (at < gfx_op_frame_len(&writer)) {
    const gfx_op_layout *l = gfx_op_layout_find(ops[at]);
    size_t n;
    if (l == 0) break;
    if (ops[at] == (uint8_t)GFX_OP_STYLE) last = ops + at + 1u;
    n = gfx_op_payload_size(l, ops + at + 1u,
                            gfx_op_frame_len(&writer) - at - 1u);
    if (n == SIZE_MAX) break;
    at += 1u + n;
  }
  return last;
}

int main(void) {
  const uint8_t *p;
  int i;
  int bad = 0;

  memset(ops, 0, sizeof(ops));
  CHECK(gfx_op_begin(&writer, ops, sizeof(ops), 1u) == GFX_OP_OK, "open");
  lk_pen_init(&pen, &writer);
  for (i = 0; i < 200; i++) {
    uint8_t r = (uint8_t)(i >> 8);
    uint8_t g = (uint8_t)(i >> 4);
    uint8_t b = (uint8_t)i;
    uint8_t a = (uint8_t)(i >> 2);
    CHECK(lk_pen_style_fill(&pen, (lk_rgba){r, g, b, a}) == GFX_OP_OK, "style fill");
    p = style_payload();
    if (p == 0 || p[GFX_OP_STYLE_FILL_R_OFF] != r ||
        p[GFX_OP_STYLE_FILL_G_OFF] != g || p[GFX_OP_STYLE_FILL_B_OFF] != b ||
        p[GFX_OP_STYLE_FILL_A_OFF] != a)
      bad++;
  }
  CHECK(bad == 0, "all sampled 8-bit triples and alphas survive unrounded");

  memset(ops, 0, sizeof(ops));
  CHECK(gfx_op_begin(&writer, ops, sizeof(ops), 2u) == GFX_OP_OK, "open stroke");
  lk_pen_init(&pen, &writer);
  CHECK(lk_pen_rgb888(&pen, (uint8_t)LK_PEN_INK_STROKE, 80u, 140u, 255u) == GFX_OP_OK,
        "exact stroke ink");
  p = style_payload();
  CHECK(p != 0 && p[GFX_OP_STYLE_STROKE_R_OFF] == 80u &&
        p[GFX_OP_STYLE_STROKE_G_OFF] == 140u &&
        p[GFX_OP_STYLE_STROKE_B_OFF] == 255u, "stroke channels exact");
  CHECK(p != 0 && p[GFX_OP_STYLE_MASK_OFF] == LK_STYLE_FILL_ON,
        "an ink write does not silently enable the stroke");
  CHECK(lk_pen_weight(&pen, 4u) == GFX_OP_OK, "weight");
  p = style_payload();
  CHECK(p != 0 && p[GFX_OP_STYLE_STROKE_WEIGHT_OFF] == 4u, "weight in the same record");
  CHECK(gfx_op_end(&writer) == GFX_OP_OK, "close");
  memset(work, 0, sizeof(work)); memset(fb, 0, sizeof(fb));
  c_init(&canvas, work, fb, 240, 240);
  CHECK(gfx_exec_frame(&canvas, ops, gfx_op_frame_len(&writer)).first_skipped_opcode == 0,
        "frame executes");

  printf("pen-rgb888-gate: %d failure(s)\n", failures);
  return failures != 0;
}
