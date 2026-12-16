/* test_transform_doors.c — C-side proof of the five p5 matrix doors and
 * textWidth. Compiled by tests/leafos-transform-doors.test.mjs against the
 * same core archive as ctest, so it adds no CMake row (ctest stays 119).
 * Bytes are read from lk_sketch_frame with the pin's op-layout walk. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "leafos_sketch.h"
#include "harness.h"

/* The real baked PP Neue Montreal Book metrics: no guessed advance. The
 * canonical sepia types came in through lk_text_metrics.h; this header only
 * supplies the tables, with NO_TYPES keeping one definition of the records. */
#define SEPIA_METRICS_IMPLEMENT 1
#undef SEPIA_METRICS_H
#include "sepia_demo.h"

#define ONE 65536
static uint8_t arena[LK_CORE_ARENA_BYTES];
static uint8_t copied[2048];
static uint8_t snapshot[2048];
static size_t frame_len;
static const uint8_t *ops_at[32];
static size_t ops_len[32];

/* Walk one closed frame by the pinned table's payload sizes; the transform
 * blob is a fixed 36 bytes in the pin, not a guessed offset. */
static int read_frame(lk_core *c, int *n_transform, int *n_reset) {
  size_t len, at;
  const uint8_t *frame;
  int count = 0;

  *n_transform = 0;
  *n_reset = 0;
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len <= sizeof(copied), "frame is readable");
  if (frame == 0 || len > sizeof(copied))
    return 0;
  memcpy(copied, frame, len);
  frame_len = len;
  at = (size_t)GFX_WIRE_HEADER_BYTES;
  while (at < len) {
    const gfx_op_layout *layout = gfx_op_layout_find(copied[at]);
    size_t n;
    uint8_t opcode = copied[at++];

    CHECK(layout != 0, "an unknown opcode would have been skipped");
    if (layout == 0)
      return 0;
    n = gfx_op_payload_size(layout, copied + at, len - at);
    CHECK(n != SIZE_MAX && at + n <= len, "payload is bounded by the frame");
    if (n == SIZE_MAX || at + n > len)
      return 0;
    if (count < (int)(sizeof(ops_at) / sizeof(ops_at[0]))) {
      ops_at[count] = copied + at - 1;
      ops_len[count] = n + 1u;
      count++;
    }
    if (opcode == GFX_OP_TRANSFORM) {
      CHECK(n == 36u, "transform carries exactly the pinned 36-byte matrix");
      (*n_transform)++;
    }
    if (opcode == GFX_OP_TRANSFORM_RESET) {
      CHECK(n == 0u, "transform_reset carries no payload");
      (*n_reset)++;
    }
    at += n;
    if (opcode == 0u)
      break;
  }
  CHECK(at == len, "no trailing bytes after END_FRAME");
  return count;
}

static int32_t word_at(const uint8_t *p, int i) {
  const uint8_t *b = p + 1u + (size_t)i * 4u;
  return (int32_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8) |
                   ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24));
}

/* The last matching op, so a sequence can be checked after all its calls. */
static const uint8_t *last(uint8_t opcode) {
  int i, found = -1;
  for (i = 0; i < (int)(sizeof(ops_at) / sizeof(ops_at[0])) && ops_at[i] != 0; i++)
    if (ops_at[i][0] == opcode)
      found = i;
  return found < 0 ? 0 : ops_at[found];
}

static void reset_ops(void) {
  memset(ops_at, 0, sizeof(ops_at));
  memset(ops_len, 0, sizeof(ops_len));
}

static void one_door(lk_core *c, const char *name, int rc,
                     lk_xform m, int32_t a, int32_t b, int32_t cc,
                     int32_t d, int32_t e, int32_t f) {
  int nt, nr;
  const uint8_t *p;

  CHECK(rc == GFX_OP_OK, "%s returned OK", name);
  CHECK(m.a == a && m.b == b && m.c == cc && m.d == d && m.e == e && m.f == f,
        "%s composed the expected Q16 matrix", name);
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "%s frame closed", name);
  CHECK(read_frame(c, &nt, &nr) > 0, "%s frame is walkable", name);
  CHECK(nt == 1 && nr == 0, "%s emitted exactly one transform op", name);
  p = last(GFX_OP_TRANSFORM);
  CHECK(p != 0, "%s transform op exists", name);
  if (p != 0) {
    /* Pin's word order: a, c, e, b, d, f, zero, zero, ONE. */
    CHECK(word_at(p, 0) == a && word_at(p, 1) == cc && word_at(p, 2) == e &&
          word_at(p, 3) == b && word_at(p, 4) == d && word_at(p, 5) == f &&
          word_at(p, 6) == 0 && word_at(p, 7) == 0 && word_at(p, 8) == ONE,
          "%s wrote the pin's row-major words and constant row", name);
  }
}

int main(void) {
  lk_core *c = fresh(arena, sizeof(arena), 0);
  lk_xform m = lk_xform_identity;
  lk_xform before;
  int nt, nr;
  const uint8_t *p;
  int32_t width = -1;
  lk_text_style_t right = {0};
  const lk_glyph_run_t *runs;
  int64_t measured, direct;
  static const uint8_t bad_utf8[] = {0xc3u, 0x28u};
  static const uint8_t unmapped[] = {'Q'};

  case_name("five p5 doors compose and emit one op each");
  CHECK(c != 0, "core initialised");
  one_door(c, "translate", lk_sketch_translate(c, &m, 10 * ONE, 20 * ONE), m,
           ONE, 0, 0, ONE, 10 * ONE, 20 * ONE);
  one_door(c, "rotate", lk_sketch_rotate(c, &m, 16384), m,
           0, 65534, -65534, 0, 10 * ONE, 20 * ONE);
  one_door(c, "scale", lk_sketch_scale(c, &m, 512), m,
           0, 131068, -131068, 0, 10 * ONE, 20 * ONE);
  one_door(c, "shear", lk_sketch_shear(c, &m, 32768, -32768), m,
           65534, 131068, -131068, 65534, 10 * ONE, 20 * ONE);

  case_name("resetMatrix restores identity in the matrix and the wire");
  CHECK(lk_sketch_reset_matrix(c, &m) == GFX_OP_OK, "reset returned OK");
  CHECK(lk_xform_is_identity(&m) == 1, "caller matrix is identity again");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "reset frame closed");
  reset_ops();
  CHECK(read_frame(c, &nt, &nr) > 0, "reset frame is walkable");
  CHECK(nt == 0 && nr == 1, "reset emitted 0x44 and no 0x43");
  CHECK(lk_sketch_translate(c, &m, ONE, 0) == GFX_OP_OK,
        "a translate after reset is legal");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "post-reset frame closed");
  reset_ops();
  CHECK(read_frame(c, &nt, &nr) > 0, "post-reset frame is walkable");
  CHECK(nt == 1 && nr == 0, "one transform after the reset");
  p = last(GFX_OP_TRANSFORM);
  CHECK(p != 0 && word_at(p, 0) == ONE && word_at(p, 2) == ONE &&
        word_at(p, 3) == 0 && word_at(p, 4) == ONE,
        "the post-reset translate starts from identity");

  case_name("out-of-domain refusals emit nothing and keep the matrix");
  before = m;
  memcpy(snapshot, copied, frame_len);
  reset_ops();
  CHECK(lk_sketch_translate(c, &m, (1 << 30) + 1, 0) == GFX_OP_BAD_ARG,
        "translate refuses a coefficient past 2^30");
  CHECK(lk_sketch_rotate(c, &m, -1) == GFX_OP_BAD_ARG,
        "rotate refuses a negative angle instead of wrapping");
  CHECK(lk_sketch_rotate(c, &m, 65536) == GFX_OP_BAD_ARG,
        "rotate refuses a full turn past the BAM16 domain");
  CHECK(lk_sketch_scale(c, &m, 0) == GFX_OP_BAD_ARG, "scale refuses zero");
  CHECK(lk_sketch_scale(c, &m, 32768) == GFX_OP_BAD_ARG,
        "scale refuses a Q16 word past the bound");
  CHECK(lk_sketch_shear(c, &m, 0, -(1 << 30) - 1) == GFX_OP_BAD_ARG,
        "shear refuses an out-of-domain coefficient");
  CHECK(lk_sketch_translate(c, (lk_xform *)0, ONE, 0) == GFX_OP_BAD_ARG,
        "a NULL matrix is refused");
  CHECK(m.a == before.a && m.b == before.b && m.c == before.c &&
        m.d == before.d && m.e == before.e && m.f == before.f,
        "no refusal touched the matrix");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "refusal flush is a no-op");
  {
    size_t after = 0;
    const uint8_t *f = lk_sketch_frame(c, &after);
    CHECK(after == frame_len && f != 0 &&
          memcmp(f, snapshot, frame_len) == 0,
          "no op was emitted by any refusal: the closed frame is unchanged");
  }

  case_name("textWidth measures the bound face, not a guessed constant");
  lk_text_bind_metrics(c, &sepia_font_ppneuemontreal_book);
  width = -1;
  CHECK(lk_sketch_text_width(c, (const uint8_t *)"AV", 2, 125 * 256, &width) ==
            GFX_OP_OK,
        "AV measured at 125 px");
  /* A+V kern is -65 fu; adv(A)=635, adv(V)=616, upm=1000. */
  direct = ((int64_t)(635 - 65 + 616) * 125 * 65536) / 1000;
  CHECK(width == direct, "width is the real advances plus the real kern");
  CHECK(width == 9715712, "AV at 125 px is 148.25 px in Q16");
  right.align = 2; /* LK_TEXT_ALIGN_RIGHT: the first run starts at -width */
  CHECK(lk_text_layout_styled(c, "AV", 2, 0, 0, 125, 0u, 1u, &right) == 2,
        "the same run was laid out for a measured comparison");
  runs = lk_text_runs(c);
  CHECK(runs != 0, "layout wrote runs");
  if (runs != 0) {
    measured = -((int64_t)runs[0].x * 65536 + (int64_t)runs[0].frac_x * 256);
    CHECK(width == measured, "textWidth equals the measured right-aligned run");
  }

  case_name("textWidth refusals: no metrics, malformed, unmapped, bad em");
  lk_text_bind_metrics(c, 0);
  width = 1234;
  CHECK(lk_sketch_text_width(c, (const uint8_t *)"A", 1, 256, &width) ==
            GFX_OP_BAD_ARG && width == 1234,
        "an unbound face refuses without writing the answer");
  lk_text_bind_metrics(c, &sepia_font_ppneuemontreal_book);
  CHECK(lk_sketch_text_width(c, bad_utf8, 2, 256, &width) == GFX_OP_BAD_ARG,
        "malformed UTF-8 is refused, not silently skipped");
  CHECK(lk_sketch_text_width(c, unmapped, 1, 256, &width) == GFX_OP_BAD_ARG,
        "an unmapped glyph is refused, never substituted");
  CHECK(lk_sketch_text_width(c, (const uint8_t *)"A", 1, 0, &width) ==
            GFX_OP_BAD_ARG, "em 0 is not a size");
  CHECK(lk_sketch_text_width(c, (const uint8_t *)"A", -1, 256, &width) ==
            GFX_OP_BAD_ARG, "negative length is refused");
  CHECK(lk_sketch_text_width(c, 0, 1, 256, &width) == GFX_OP_BAD_ARG,
        "NULL bytes are refused");
  CHECK(lk_sketch_text_width(c, (const uint8_t *)"A", 1, 256, 0) ==
            GFX_OP_BAD_ARG, "NULL out is refused");
  CHECK(width == 1234, "no refusal wrote the answer");

  printf("TRANSFORM_DOORS failures=%d width=%d\n", lk_test_failures, width);
  return lk_test_failures != 0;
}
