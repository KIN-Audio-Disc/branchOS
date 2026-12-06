/* test_pen.c — the pen kit emits the pinned v6 style record and the v6
 * geometry ops; push/pop save and restore the WHOLE record through the core's
 * state ops. No v5 colour-bearing state op exists any more. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"
#include "gyrfalcon_color.h"
#include "gyrfalcon_ops.h"
#include "leafos_pen.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("CHECK FAILED: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define FRAME_W 240
#define FRAME_H 240
#define WORK_BYTES ((size_t)FRAME_W * FRAME_H * 3u)
#define FB_BYTES ((size_t)FRAME_W * FRAME_H)
#define OPS_BYTES 4096u

static uint8_t work[WORK_BYTES];
static uint8_t fb[FB_BYTES];
static uint8_t ops[OPS_BYTES];
static gfx_op_writer writer;
static lk_sketch_pen pen;
static lk_ccanvas canvas;

static void open(void) {
  memset(ops, 0, sizeof(ops));
  CHECK(gfx_op_begin(&writer, ops, sizeof(ops), 1u) == GFX_OP_OK, "open");
  lk_pen_init(&pen, &writer);
}

static const uint8_t *first_op(uint8_t opcode) {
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
  lk_rgba ink;
  uint8_t saved_mask;

  ink.r = 80u; ink.g = 140u; ink.b = 255u; ink.a = 200u;
  open();
  CHECK(gfx_op_frame_len(&writer) == GFX_WIRE_HEADER_BYTES, "init emits no style: the core default is already v6");
  CHECK(lk_pen_style_fill(&pen, ink) == GFX_OP_OK, "style fill");
  p = first_op((uint8_t)GFX_OP_STYLE);
  CHECK(p != 0, "style op present");
  if (p != 0) {
    CHECK(p[GFX_OP_STYLE_MASK_OFF] == LK_STYLE_FILL_ON, "mask is FILL ON");
    CHECK(p[GFX_OP_STYLE_FILL_R_OFF] == 80u && p[GFX_OP_STYLE_FILL_G_OFF] == 140u &&
          p[GFX_OP_STYLE_FILL_B_OFF] == 255u && p[GFX_OP_STYLE_FILL_A_OFF] == 200u,
          "exact per-ink RGBA");
    CHECK(p[GFX_OP_STYLE_BLEND_OFF] == LK_BLEND_SRC_OVER, "the one blend defaults to SRC_OVER");
    CHECK(p[GFX_OP_STYLE_CAP_OFF] == LK_CAP_BUTT && p[GFX_OP_STYLE_JOIN_OFF] == LK_JOIN_MITER,
          "cap/join defaults");
  }
  CHECK(lk_pen_style_stroke(&pen, (lk_rgba){20u, 30u, 40u, 255u}, 2u) == GFX_OP_OK,
        "stroke style");
  CHECK(lk_pen_ring(&pen, 120, 120, 40) == GFX_OP_OK, "v6 ring");
  CHECK(first_op((uint8_t)GFX_OP_RING) != 0, "ring is geometry-only");
  CHECK(gfx_op_end(&writer) == GFX_OP_OK, "close");
  memset(work, 0, WORK_BYTES); memset(fb, 0, FB_BYTES);
  c_init(&canvas, work, fb, FRAME_W, FRAME_H);


  open();
  saved_mask = pen.style.mask;
  CHECK(lk_pen_push(&pen) == GFX_OP_OK, "push");
  CHECK(lk_pen_no_fill(&pen) == GFX_OP_OK, "no fill in scope");
  CHECK(lk_pen_style_blend(&pen, (uint8_t)LK_BLEND_MULTIPLY) == GFX_OP_OK, "scoped blend");
  CHECK(lk_pen_pop(&pen) == GFX_OP_OK, "pop");
  CHECK(pen.style.mask == saved_mask && pen.style.blend == LK_BLEND_SRC_OVER,
        "pop restored the whole style record, not one field");
  CHECK(first_op((uint8_t)GFX_OP_PUSH) != 0 && first_op((uint8_t)GFX_OP_POP) != 0,
        "scope crossed the wire as core ops");

  open();
  pen.style.mask = (uint8_t)(LK_STYLE_MASK_KNOWN | 0x08u);
  CHECK(lk_pen_style_apply(&pen) == GFX_OP_BAD_ARG, "reserved mask bit named-refused");
  open();
  CHECK(lk_pen_style_blend(&pen, (uint8_t)LK_BLEND_SRC_IN) == GFX_OP_BAD_ARG,
        "reserved blend named-refused");
  CHECK(pen.style.blend == LK_BLEND_SRC_OVER, "a refusal writes no field");

  printf("pen-gate: %d failure(s)\n", failures);
  return failures != 0;
}
