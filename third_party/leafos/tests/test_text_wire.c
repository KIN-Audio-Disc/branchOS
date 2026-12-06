/* test_text_wire.c — the v7 text op: 16 fixed bytes, a utf8 blob, and all
 * placement/spacing from the run itself; face ink still comes from the style. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"
#include "gyrfalcon_color.h"
#include "gyrfalcon_ops.h"
#include "leafos_pen.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("CHECK FAILED: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t ops[8192];
static gfx_op_writer writer;
static lk_sketch_pen pen;

int main(void) {
  const uint8_t *p;
  static const uint8_t run[] = "KIN";

  memset(ops, 0, sizeof(ops));
  CHECK(gfx_op_begin(&writer, ops, sizeof(ops), 1u) == GFX_OP_OK, "open");
  lk_pen_init(&pen, &writer);
  CHECK(lk_pen_style_text(&pen, (lk_rgba){80u, 140u, 255u, 255u}) == GFX_OP_OK,
        "text ink in the one style record");
  CHECK(gfx_emit_text(&writer, 7, 9, 2184u, 48u << 8, 1u, 0u, 3u, 32,
                      -16, 1u, run) == GFX_OP_OK, "text emit");
  p = ops + (size_t)GFX_WIRE_HEADER_BYTES;
  CHECK(*p == (uint8_t)GFX_OP_STYLE, "style precedes the run");
  p += 1u + GFX_OP_STYLE_PAYLOAD;
  CHECK(*p == (uint8_t)GFX_OP_TEXT, "v7 text opcode");
  p += 1u;
  CHECK(gfxi_get_i16(p + GFX_OP_TEXT_X_OFF) == 7 &&
        gfxi_get_i16(p + GFX_OP_TEXT_Y_OFF) == 9, "x/y in the wire's order");
  CHECK(gfxi_get_u16(p + GFX_OP_TEXT_ANGLE_BAM16_OFF) == 2184u &&
        gfxi_get_u16(p + GFX_OP_TEXT_EM_Q8_OFF) == 48u << 8,
        "real BAM16 angle and true Q8 em");
  CHECK(p[GFX_OP_TEXT_FONT_OFF] == 1u && p[GFX_OP_TEXT_ALIGN_OFF] == 0u &&
        p[GFX_OP_TEXT_N_OFF] == 3u && p[GFX_OP_TEXT_FLAGS_OFF] == 1u,
        "font/align/n/flags fields");
  CHECK(gfxi_get_i16(p + GFX_OP_TEXT_TRACKING_Q8_OFF) == 32 &&
        gfxi_get_i16(p + GFX_OP_TEXT_WORD_Q8_OFF) == -16,
        "signed Q8 tracking and word spacing");
  CHECK(GFX_OP_TEXT_PAYLOAD == 16u && GFX_DOMAIN_TEXT_N_MAX == 239u,
        "16 fixed bytes and a bounded n");
  CHECK(memcmp(p + GFX_OP_TEXT_PAYLOAD, run, 3u) == 0, "utf8 blob");
  CHECK(gfx_op_end(&writer) == GFX_OP_OK, "close");
  printf("text-wire-gate: %d failure(s)\n", failures);
  return failures != 0;
}
