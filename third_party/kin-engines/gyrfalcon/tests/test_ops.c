/* test_ops.c — gate `ops-stream`.
 *
 * Claims gated here, quoted from include/gyrfalcon_ops.h and ops/ops.json:
 *
 *  1. "a frame is a pure function of the ops appended to it": writing the
 *     canonical scene through the emitters and executing it must produce a
 *     work buffer, a cost record and a dirty-line count that are BYTE-for-byte
 *     identical to calling the same engine verbs directly. That is the whole
 *     ops-out thesis — the op layer is a transport for the engine, not a second
 *     renderer — so if this ever fails, nothing above it can be trusted.
 *
 *  2. "a truncated or corrupt frame cannot paint a partial scene": every
 *     rejection path (short frame, wrong version, unknown opcode, truncated
 *     payload, trailing bytes, bad CRC) must leave the canvas byte-identical.
 *     The gate snapshots the work buffer and compares, because "status was
 *     rejected" and "half a scene got drawn anyway" are indistinguishable to a
 *     caller that only reads the status.
 *
 *  3. "nothing is skipped silently": every opcode in the generated layout table
 *     is classified exactly once (supported xor unsupported-with-a-reason), the
 *     classification names no opcode the table does not define, and an op the
 *     build cannot draw is counted and named in the result.
 *
 *  4. "the emitter cannot drift from the wire": the runtime layout row, the
 *     generated `GFX_OP_<OP>_PAYLOAD` macro and the row's own fixed size are
 *     cross-checked against each other, `gfx_op_payload_size` is read back for
 *     every opcode, every field the decoder reads is named by a generated
 *     `_OFF` macro rather than a literal, and the committed byte vector
 *     (ops/vectors/kdp_v3_scene.hex) pins a whole frame so any other host — the
 *     platform's KDP encoder, a browser mirror — can prove it produces the same
 *     bytes. Regenerate it deliberately with:
 *
 *         ./build/host-debug/gyrfalcon-ops-tests --emit
 *
 *     which rewrites the file and prints it; a normal run only compares.
 *
 *  5. "the CRC is CRC-16/CCITT-FALSE ... known-answer 0x29B1 for 123456789"
 *     (ops.json wire.encoding.crc16) and the wire colour conversions are
 *     exact: gfx_rgb565_from_rgba(gfx_rgb565_to_rgba(v)) == v for all 65536
 *     words, so a 565 colour survives a frame unchanged.
 *
 * Hosted test code: stdio/file IO is allowed here and nowhere in src/.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gate.h"
#include "gyrfalcon_ops.h"
#include "gyrfalcon_res.h" /* GFX_RES_LOD_BYTES: the window the wire must address */

#ifndef GYRFALCON_VECTOR_PATH
#define GYRFALCON_VECTOR_PATH "ops/vectors/kdp_v4_scene.hex"
#endif
#ifndef GYRFALCON_VECTOR_CORE_PATH
#define GYRFALCON_VECTOR_CORE_PATH "ops/vectors/kdp_v4_core.hex"
#endif

#define FRAME_CAP 4096

static uint8_t g_work_a[LK_COLOR_WORK_BYTES];
static uint8_t g_work_b[LK_COLOR_WORK_BYTES];
static uint8_t g_frame[FRAME_CAP];
static uint8_t g_frame2[FRAME_CAP];

static const lk_rgba k_transparent = {0U, 0U, 0U, 0U};

/* The generated layout rows, with the macro each row's payload size is ALSO
 * published as (`ident##_PAYLOAD`). This table is the link between ops.json and
 * the C: a row's numeric size, the macro the emitters use, and the runtime
 * `gfx_op_layout` row must all agree, and test_payload_layout proves it. */
typedef struct {
  uint8_t opcode;
  uint16_t fixed;
  uint16_t macro_payload;
  const char *name;
} wire_row;

static const wire_row k_wire[] = {
#define GFX_WIRE_ROW(ident, opcode, fixed, blob, unit, len_off, name) \
  {(uint8_t)(opcode), (uint16_t)(fixed), (uint16_t)(ident##_PAYLOAD), name},
#include "ops_layout.inc"
#undef GFX_WIRE_ROW
};

#define WIRE_ROW_COUNT (sizeof(k_wire) / sizeof(k_wire[0]))

/* ---- The canonical scene ------------------------------------------------
 *
 * Every op this build supports, in a fixed order, with values chosen so that
 * each one actually marks pixels: the rect, the disc and the CD face overlap,
 * the clip clips a fill that would otherwise cover the frame, and the final
 * fill proves `clip_reset` really restored the unclipped state.
 *
 * `with_cd` selects the PORTABLE variant: the same scene minus `cd_disc`, the
 * one supported op that is specific to this engine's effects tier. That second
 * scene is what ops/vectors/kdp_v4_core.hex pins, so a host that emits KDP v4
 * but does not carry the CD face can still prove byte-for-byte conformance
 * against the same table.
 */
#define SCENE_OPS 12
#define SCENE_OPS_CORE 11

static int build_scene_kind(gfx_op_writer *w, int with_cd) {
  static const uint8_t text[] = "KIN ops";
  int ok = 0;

  ok += (gfx_emit_clear(w, 0x0841) == GFX_OP_OK);
  ok += (gfx_emit_fill_rect(w, 10, 20, 30, 40, 0xF800) == GFX_OP_OK);
  ok += (gfx_emit_circle(w, 120, 120, 40, 0x07E0) == GFX_OP_OK);
  ok += (gfx_emit_triangle(w, 60, 60, 180, 60, 120, 170, 0xF81F) == GFX_OP_OK);
  ok += (gfx_emit_round_rect(w, 150, 20, 60, 40, 0x07FF, 12) == GFX_OP_OK);
  ok += (gfx_emit_line(w, 10, 10, 200, 100, 1, 0x001F) == GFX_OP_OK);
  ok += (gfx_emit_text_run(w, 20, 200, 0, 1, 0xFFFF, 0, 0U, 255U,
                           (uint8_t)(sizeof(text) - 1U), text) == GFX_OP_OK);
  if (with_cd != 0) {
    ok += (gfx_emit_cd_disc(w, 120, 120, 60, 0x2000, 0x1000, 128, 0x01, 7) ==
           GFX_OP_OK);
  }
  ok += (gfx_emit_clip(w, 0, 0, 120, 120) == GFX_OP_OK);
  ok += (gfx_emit_fill_rect(w, 0, 0, 240, 240, 0x4208) == GFX_OP_OK);
  ok += (gfx_emit_clip_reset(w) == GFX_OP_OK);
  ok += (gfx_emit_fill_rect(w, 200, 200, 20, 20, 0xFFE0) == GFX_OP_OK);
  return ok;
}

static int build_scene(gfx_op_writer *w) { return build_scene_kind(w, 1); }

static void draw_scene_directly(lk_ccanvas *c) {
  c_clear(c, gfx_rgb565_to_rgba(0x0841));
  c_rect(c, 10, 20, 30, 40, lk_cpaint_solid(gfx_rgb565_to_rgba(0xF800)));
  c_disc(c, 120, 120, 40, lk_cpaint_solid(gfx_rgb565_to_rgba(0x07E0)));
  c_triangle(c, 60, 60, 180, 60, 120, 170,
             lk_cpaint_solid(gfx_rgb565_to_rgba(0xF81F)));
  c_round_rect(c, 150, 20, 60, 40, 12,
               lk_cpaint_solid(gfx_rgb565_to_rgba(0x07FF)));
  c_line(c, 10, 10, 200, 100, lk_cpaint_solid(gfx_rgb565_to_rgba(0x001F)));
  c_text(c, 20, 200, LK_FONT_6X8, "KIN ops", gfx_rgb565_to_rgba(0xFFFF),
         k_transparent, 0);
  c_cd_disc(c, 120, 120, 60, 0x2000, 0x1000, 128, 0x01, 7);
  c_clip_push(c, (lk_rect){0, 0, 120, 120});
  c_rect(c, 0, 0, 240, 240, lk_cpaint_solid(gfx_rgb565_to_rgba(0x4208)));
  c_clip_pop(c);
  c_rect(c, 200, 200, 20, 20, lk_cpaint_solid(gfx_rgb565_to_rgba(0xFFE0)));
}

/* Build a frame; returns its byte length (0 on a writer failure). */
static size_t build_frame_kind(uint8_t *arena, size_t cap, size_t *ops_out,
                               int with_cd) {
  gfx_op_writer w;
  int expected = (with_cd != 0) ? SCENE_OPS : SCENE_OPS_CORE;

  if (gfx_op_begin(&w, arena, cap, 3U) != GFX_OP_OK) {
    return 0U;
  }
  if (build_scene_kind(&w, with_cd) != expected) {
    return 0U;
  }
  if (gfx_op_end(&w) != GFX_OP_OK) {
    return 0U;
  }
  if (ops_out != NULL) {
    *ops_out = (size_t)w.ops;
  }
  return gfx_op_frame_len(&w);
}

static size_t build_frame(uint8_t *arena, size_t cap, size_t *ops_out) {
  return build_frame_kind(arena, cap, ops_out, 1);
}

static void reset_canvas(lk_ccanvas *c, uint8_t *work) {
  memset(work, 0, LK_COLOR_WORK_BYTES);
  c_init(c, work, NULL, LK_COLOR_W, LK_COLOR_H);
}

/* ---- 1. writer + executor == direct engine calls ----------------------- */

static void test_identity(void) {
  lk_ccanvas via_ops;
  lk_ccanvas direct;
  gfx_exec_result result;
  size_t ops = 0U;
  size_t len;

  len = build_frame(g_frame, FRAME_CAP, &ops);
  CHECK(len != 0U, "the canonical scene must emit cleanly");
  CHECK(ops == SCENE_OPS, "the writer counts exactly the content ops");
  if (len == 0U) {
    return;
  }

  reset_canvas(&via_ops, g_work_a);
  reset_canvas(&direct, g_work_b);

  result = gfx_exec_frame(&via_ops, g_frame, len);
  CHECK(result.status == GFX_EXEC_OK, "the canonical frame executes");
  CHECK(result.ops_seen == SCENE_OPS, "every content op is walked");
  CHECK(result.ops_drawn == SCENE_OPS, "every content op is drawn");
  CHECK(result.ops_skipped == 0, "the canonical scene skips nothing");

  draw_scene_directly(&direct);

  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "writer+executor is byte-identical to the same engine verbs called "
        "directly (gyrfalcon_ops.h: the op layer is a transport, not a second "
        "renderer)");
  CHECK(result.stats.gfx_ops == c_stats_get(&direct).gfx_ops,
        "the cost record counts the same public verbs either way");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "the touched-pixel cost is identical either way");
  CHECK(result.stats.dirty_lines == c_stats_get(&direct).dirty_lines,
        "the dirty-line cost is identical either way");

  /* The scene must actually have marked something, or the comparison above
   * would pass on a pair of empty canvases. */
  CHECK(c_stats_get(&direct).touched_pixels > 1000,
        "the canonical scene draws a non-trivial number of pixels");
}

/* ---- 2. rejection leaves the canvas byte-identical --------------------- */

/* Executing `len` bytes over a primer canvas must fail with `want` and leave
 * the canvas untouched. */
static void expect_reject(const char *what, const uint8_t *bytes, size_t len,
                          gfx_exec_status want) {
  lk_ccanvas c;
  gfx_exec_result result;
  static uint8_t before[LK_COLOR_WORK_BYTES];

  reset_canvas(&c, g_work_a);
  c_clear(&c, gfx_rgb565_to_rgba(0x2222));
  memcpy(before, g_work_a, LK_COLOR_WORK_BYTES);

  result = gfx_exec_frame(&c, bytes, len);
  CHECK(result.status == want, what);
  CHECK(memcmp(before, g_work_a, LK_COLOR_WORK_BYTES) == 0,
        "a rejected frame paints no pixel at all");
}

static void test_rejections(void) {
  size_t len;
  size_t i;

  len = build_frame(g_frame, FRAME_CAP, NULL);
  CHECK(len != 0U, "canonical frame builds for the rejection cases");
  if (len == 0U) {
    return;
  }

  expect_reject("a frame shorter than header+END_FRAME+CRC is TOO_SHORT",
                g_frame, 8U, GFX_EXEC_TOO_SHORT);

  memcpy(g_frame2, g_frame, len);
  g_frame2[GFX_WIRE_HDR_VERSION] = 9U;
  expect_reject("an unknown wire version is BAD_VERSION", g_frame2, len,
                GFX_EXEC_BAD_VERSION);

  /* Trailing bytes after END_FRAME: two frames concatenated, or corruption. */
  memcpy(g_frame2, g_frame, len);
  g_frame2[len] = 0x00U;
  expect_reject("trailing bytes after END_FRAME are MALFORMED", g_frame2,
                len + 1U, GFX_EXEC_MALFORMED);

  /* An opcode the table does not define, spliced over the first op. */
  memcpy(g_frame2, g_frame, len);
  g_frame2[GFX_WIRE_HEADER_BYTES] = 0x7FU;
  expect_reject("an opcode outside the table is MALFORMED", g_frame2, len,
                GFX_EXEC_MALFORMED);

  /* Bad CRC: flip a byte INSIDE a payload (the clear colour) so the frame is
   * still structurally valid — otherwise the decoder would reject it as
   * MALFORMED before it ever reached the CRC, and the gate would be proving
   * the wrong thing. */
  memcpy(g_frame2, g_frame, len);
  g_frame2[GFX_WIRE_HEADER_BYTES + 1U] ^= 0xFFU;
  expect_reject("a payload that does not match the CRC is BAD_CRC", g_frame2,
                len, GFX_EXEC_BAD_CRC);

  /* Truncated payload: cut the frame off inside an op. The last op is 3 bytes
   * (opcode + u16 CRC), so removing 4 leaves a dangling fill_rect payload. */
  expect_reject("a truncated op payload is MALFORMED", g_frame, len - 4U,
                GFX_EXEC_MALFORMED);

  /* A text op whose n field claims more bytes than the frame carries. Wire v4
   * has ONE text op, `text_run` (0xCC): `text`, `text_angle` and `text_styled`
   * were retired into it, and its blob length field is byte 12 of the payload
   * (GFX_OP_TEXT_RUN_N_OFF) rather than the retired text's byte 8. */
  memcpy(g_frame2, g_frame, len);
  for (i = GFX_WIRE_HEADER_BYTES; i + 1U < len; ++i) {
    if (g_frame2[i] == (uint8_t)GFX_OP_TEXT_RUN) {
      g_frame2[i + 1U + GFX_OP_TEXT_RUN_N_OFF] = 0xFFU; /* n */
      break;
    }
  }
  CHECK(i + 1U < len, "the canonical scene contains a text_run op to corrupt");
  expect_reject("a blob longer than the frame is MALFORMED", g_frame2, len,
                GFX_EXEC_MALFORMED);

  /* A NULL frame is the empty case, not a crash. */
  expect_reject("a NULL frame is TOO_SHORT", NULL, 64U, GFX_EXEC_TOO_SHORT);
}

/* ---- 3. payload layout: table, macro and runtime row agree ------------- */

static void test_payload_layout(void) {
  static uint8_t probe[64];
  size_t i;

  CHECK(WIRE_ROW_COUNT == gfx_op_layout_count(),
        "the generated rows and the runtime layout table are the same size");
  for (i = 0U; i < WIRE_ROW_COUNT; ++i) {
    const gfx_op_layout *layout = gfx_op_layout_find(k_wire[i].opcode);
    size_t expected;

    CHECK(layout != NULL, "every generated row has a runtime layout row");
    if (layout == NULL) {
      continue;
    }
    CHECK(layout->fixed == k_wire[i].fixed,
          "the runtime row's fixed size matches the generated row");
    CHECK(k_wire[i].macro_payload == k_wire[i].fixed,
          "GFX_OP_<OP>_PAYLOAD (what the emitters use) equals the row's fixed "
          "size — the decoder reads generated _OFF macros, so a reordered or "
          "inserted field moves both together");
    if (layout->blob == GFX_BLOB_TLV) {
      /* A RECORD row's extent comes from OUTSIDE its payload (the flagged
       * walk's u8 length byte), so a zeroed probe is not a size this row
       * answers at all: it is answered against a REAL record below. */
      continue;
    }
    memset(probe, 0, sizeof(probe));
    expected = (size_t)layout->fixed;
    if (layout->blob == GFX_BLOB_CONST) {
      expected += (size_t)layout->unit;
    }
    CHECK(gfx_op_payload_size(layout, probe, sizeof(probe)) == expected,
          "gfx_op_payload_size reads the fixed part back for every opcode");
  }
  /* A blob op's size grows by exactly len_field * unit. */
  memset(probe, 0, sizeof(probe));
  probe[GFX_OP_TEXT_RUN_N_OFF] = 7U;
  CHECK(gfx_op_payload_size(gfx_op_layout_find(GFX_OP_TEXT_RUN), probe,
                            sizeof(probe)) ==
            (size_t)GFX_OP_TEXT_RUN_PAYLOAD + 7U,
        "a text_run payload is fixed + n bytes");
}

/* ---- 3b. skips are counted and named, never silent --------------------- */

static void test_skip_is_reported(void) {
  lk_ccanvas c;
  gfx_op_writer w;
  gfx_exec_result result;
  size_t plain_len;
  static uint8_t with_skip[FRAME_CAP];

  plain_len = build_frame(g_frame, FRAME_CAP, NULL);
  CHECK(plain_len != 0U, "canonical frame builds for the skip case");
  if (plain_len == 0U) {
    return;
  }

  /* The same scene with a blend_mode op spliced in after the clear. blend_mode
   * IS a supported op now, but mode 2 (SRC_IN) is one of the two RESERVED wire
   * values the engine has no verb for, so it must be skipped, counted, named,
   * and change NO pixel. A state op that refuses its payload is exactly the
   * negative control "a skip writes nothing" needs. */
  CHECK(gfx_op_begin(&w, with_skip, FRAME_CAP, 3U) == GFX_OP_OK,
        "skip-case writer opens");
  CHECK(gfx_emit_blend_mode(&w, 2U) == GFX_OP_OK,
        "a reserved blend mode can be emitted even though it cannot be drawn");
  CHECK(build_scene(&w) == SCENE_OPS, "skip-case scene emits");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "skip-case frame closes");

  reset_canvas(&c, g_work_a);
  result = gfx_exec_frame(&c, with_skip, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "an unsupported op is not an error");
  CHECK(result.ops_seen == SCENE_OPS + 1, "the skipped op is still walked");
  CHECK(result.ops_skipped == 1, "the skipped op is counted");
  CHECK(result.first_skipped_opcode == (uint8_t)GFX_OP_BLEND_MODE,
        "the skipped opcode is named");
  CHECK(result.first_skipped_reason != NULL,
        "a skipped op always carries a reason");

  reset_canvas(&c, g_work_b);
  CHECK(gfx_exec_frame(&c, g_frame, plain_len).status == GFX_EXEC_OK,
        "the plain frame executes");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "a skipped op changes no pixel");
}

/* ---- 3c. blend_mode on the wire is the engine's own state verb --------- */

/* A scene that is only correct if the mode reached the engine: MULTIPLY a mid
 * grey onto the same mid grey (a value that is neither the source nor the
 * backdrop), then reset to SRC_OVER and fill an opaque colour that must land
 * verbatim — the reset is half the claim, because a mode that leaked would
 * change that fill too. */
#define BLEND_OPS 5

static int build_blend_scene(gfx_op_writer *w) {
  int ok = 0;
  ok += (gfx_emit_clear(w, 0x8410) == GFX_OP_OK);
  ok += (gfx_emit_blend_mode(w, (uint8_t)LK_BLEND_MULTIPLY) == GFX_OP_OK);
  ok += (gfx_emit_fill_rect(w, 100, 100, 40, 40, 0x8410) == GFX_OP_OK);
  ok += (gfx_emit_blend_mode(w, (uint8_t)LK_BLEND_SRC_OVER) == GFX_OP_OK);
  ok += (gfx_emit_fill_rect(w, 130, 130, 40, 40, 0xF800) == GFX_OP_OK);
  return ok;
}

static void draw_blend_scene_directly(lk_ccanvas *c) {
  const lk_rgba mid = gfx_rgb565_to_rgba(0x8410);

  c_clear(c, mid);
  c_blend_mode(c, LK_BLEND_MULTIPLY);
  c_rect(c, 100, 100, 40, 40, lk_cpaint_solid(mid));
  c_blend_mode(c, LK_BLEND_SRC_OVER);
  c_rect(c, 130, 130, 40, 40, lk_cpaint_solid(gfx_rgb565_to_rgba(0xF800)));
}

static void test_blend_mode_wire(void) {
  lk_ccanvas via_ops;
  lk_ccanvas direct;
  gfx_op_writer w;
  gfx_exec_result result;
  const lk_rgba mid = gfx_rgb565_to_rgba(0x8410);
  const lk_rgba red = gfx_rgb565_to_rgba(0xF800);
  lk_rgba blended;
  lk_rgba replaced;

  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 11U) == GFX_OP_OK,
        "the blend frame opens");
  CHECK(build_blend_scene(&w) == BLEND_OPS, "the blend scene emits every op");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the blend frame closes");

  reset_canvas(&via_ops, g_work_a);
  reset_canvas(&direct, g_work_b);
  result = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "a blend_mode frame executes");
  CHECK(result.ops_drawn == BLEND_OPS && result.ops_skipped == 0,
        "blend_mode is drawable, so a supported mode is drawn, not skipped");

  draw_blend_scene_directly(&direct);
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "writer+executor with blend_mode is byte-identical to c_blend_mode + "
        "the same verbs (ops.json: engine c_blend_mode)");
  CHECK(result.stats.gfx_ops == c_stats_get(&direct).gfx_ops,
        "blend_mode is canvas state, not a draw: the op count matches the "
        "direct path exactly");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "the touched-pixel cost is identical either way");

  /* The mode reached the engine: Cb*Cs/255, which is neither Cb nor Cs. */
  blended = c_get(&via_ops, 105, 105);
  CHECK(blended.r == (int)(((uint32_t)mid.r * mid.r + 127u) / 255u),
        "the wire's MULTIPLY reached c_composite: the channel is Cb*Cs/255");
  CHECK(blended.r != (int)mid.r,
        "MULTIPLY is not the source written verbatim (the mode is not a no-op)");

  /* And the reset op took: an opaque source-over lands the source exactly. */
  replaced = c_get(&via_ops, 140, 140);
  CHECK(replaced.r == red.r && replaced.g == red.g && replaced.b == red.b,
        "the SRC_OVER op before the second fill reset the canvas: the source "
        "lands verbatim");
}

/* ---- 3d. the state channel: a TLV record inside the frame --------------
 *
 * state_core (0xC9) and state_host (0xCB) carry a record instead of fixed
 * fields: repeated (id u8, width u8, value[width]), little-endian, its extent
 * being the flagged walk's u8 length byte. Three claims from ops.json
 * `records` are gated here, and each of them is a claim a consumer depends on:
 *
 *   1. the GENERATED walk and the shared payload arithmetic agree on the
 *      extent, which is the number the length byte has to carry;
 *   2. a reader SKIPS an id its table does not declare by that id's own width
 *      and still reports the record's END, which is what makes a field
 *      appended to ops.json later non-breaking;
 *   3. the executor CONSUMES a record op with no pixel written, and a record
 *      that is not a whole (id, width, value) walk is MALFORMED in pass 1, so
 *      a truncated record can never paint a partial scene.
 */

/* Six-byte header, a `clear`, the record op behind its u8 length byte, and
 * END_FRAME + CRC. The CRC covers the header too in a flagged frame
 * (GFX_CRC_OFFSET), which is what an extension-dialect producer must compute. */
static size_t build_record_frame(uint8_t *frame, const uint8_t *record,
                                 size_t len) {
  size_t at = (size_t)GFX_WIRE_HEADER_BYTES;
  uint16_t crc;

  if (len > 255U) {
    return 0U;
  }
  frame[GFX_WIRE_HDR_VERSION] = (uint8_t)GFX_WIRE_VERSION;
  frame[GFX_WIRE_HDR_FRAME_SEQ] = 1U;
  frame[GFX_WIRE_HDR_CHUNK_INDEX] = 0U;
  frame[GFX_WIRE_HDR_CHUNK_COUNT] = 1U;
  frame[GFX_WIRE_HDR_FLAGS] = (uint8_t)GFX_KDP_EXT_FLAG;
  frame[GFX_WIRE_HDR_RESERVED] = 0U;
  frame[at] = (uint8_t)GFX_OP_CLEAR;
  frame[at + 1U] = 0U;
  frame[at + 2U] = 0U;
  at += 3U;
  frame[at] = (uint8_t)GFX_OP_STATE_CORE;
  frame[at + 1U] = (uint8_t)len;
  if (len != 0U) {
    memcpy(frame + at + 2U, record, len);
  }
  at += 2U + len;
  crc = gfx_crc16(frame + GFX_CRC_OFFSET((uint8_t)GFX_KDP_EXT_FLAG),
                  at - GFX_CRC_OFFSET((uint8_t)GFX_KDP_EXT_FLAG));
  frame[at] = (uint8_t)GFX_OP_END_FRAME;
  frame[at + 1U] = (uint8_t)(crc & 0xFFU);
  frame[at + 2U] = (uint8_t)((crc >> 8) & 0xFFU);
  return at + 3U;
}

static void test_state_records(void) {
  static uint8_t record[256];
  static uint8_t wide[256];
  lk_ccanvas via_ops;
  lk_ccanvas direct;
  gfx_record_writer rw;
  gfx_record_reader rr;
  gfx_record_reader scan;
  gfx_op_writer w;
  gfx_exec_result result;
  const gfx_record_field *field;
  const uint8_t *value;
  uint8_t width;
  size_t len;
  size_t wide_len;
  size_t end = 0U;
  size_t plain_len;
  size_t i;
  int rc;
  uint32_t got_screen = 0U;
  uint32_t got_pos = 0U;
  int32_t got_selection = 0;
  int32_t got_duration = 0;
  uint32_t got_fg = 0U;
  int known = 0;
  int unknown = 0;

  /* ---- 1. encode from the generated table: ids are macros, never numbers -- */
  CHECK(gfx_record_begin_state_core(&rw, record, sizeof(record)) ==
            GFX_RECORD_OK,
        "a state_core record opens on the generated field table");
  CHECK(gfx_record_put_u8(&rw, GFX_OP_STATE_CORE_ID_SCREEN, 2U) == GFX_RECORD_OK,
        "a u8 field encodes by its generated id");
  CHECK(gfx_record_put_i16(&rw, GFX_OP_STATE_CORE_ID_SELECTION, -7) ==
            GFX_RECORD_OK,
        "an i16 field encodes by its generated id");
  CHECK(gfx_record_put_u32(&rw, GFX_OP_STATE_CORE_ID_MEDIA_POS, 123456U) ==
            GFX_RECORD_OK,
        "a u32 field encodes by its generated id");
  CHECK(gfx_record_put_i32(&rw, GFX_OP_STATE_CORE_ID_MEDIA_DUR, -1) ==
            GFX_RECORD_OK,
        "media_dur carries lk_media_duration's -1 = unknown sentinel");
  len = gfx_record_len(&rw);
  CHECK(len == (2U + 1U) + (2U + 2U) + (2U + 4U) + (2U + 4U),
        "every field is its (id, width) header plus the width field_types "
        "declares for the type, derived and not restated");
  CHECK(record[0] == (uint8_t)GFX_OP_STATE_CORE_ID_SCREEN && record[1] == 1U &&
            record[2] == 2U,
        "the first field is (id, width, value) with the id and the width from "
        "the table");
  CHECK(record[3] == (uint8_t)GFX_OP_STATE_CORE_ID_SELECTION &&
            record[4] == 2U && record[5] == 0xF9U && record[6] == 0xFFU,
        "an i16 value is little-endian and two's complement (-7 = F9 FF)");
  CHECK(record[len - 6U] == (uint8_t)GFX_OP_STATE_CORE_ID_MEDIA_DUR &&
            record[len - 5U] == 4U && record[len - 4U] == 0xFFU &&
            record[len - 3U] == 0xFFU && record[len - 2U] == 0xFFU &&
            record[len - 1U] == 0xFFU,
        "and -1 is four 0xFF bytes: the sentinel survives the wire");

  /* A caller that guesses an id, or writes a type the table does not declare
   * for that id, gets a refusal and no bytes: the table is the authority. */
  CHECK(gfx_record_put_u8(&rw, 200U, 1U) == GFX_RECORD_BAD_ARG,
        "an id the record does not declare is refused, not written");
  CHECK(gfx_record_put_u16(&rw, GFX_OP_STATE_CORE_ID_SCREEN, 1U) ==
            GFX_RECORD_BAD_ARG,
        "a width the table does not declare for that id is refused too");
  CHECK(gfx_record_len(&rw) == len, "a refused field wrote nothing at all");

  /* ---- 2. the walk and the shared payload arithmetic agree ---------------- */
  CHECK(gfx_op_layout_find(GFX_OP_STATE_CORE)->blob == GFX_BLOB_TLV &&
            gfx_op_layout_find(GFX_OP_STATE_CORE)->fixed == 0U,
        "a record row declares the TLV blob kind and no fixed payload part");
  CHECK(gfx_op_payload_size(gfx_op_layout_find(GFX_OP_STATE_CORE), record,
                            len) == len,
        "gfx_op_payload_size answers a record's own walk extent -- the number "
        "the flagged walk's u8 length byte must carry");
  CHECK(gfx_record_span(record, len, &end) == GFX_RECORD_OK && end == len,
        "the walk reports the record's END, and it is exactly its extent");

  CHECK(gfx_record_open(&rr, record, len) == GFX_RECORD_OK,
        "the record opens as a whole (id, width, value[width]) walk");
  scan = rr;
  while ((rc = gfx_record_next(&scan, gfx_record_state_core_fields,
                               GFX_RECORD_STATE_CORE_COUNT, &field, &value,
                               &width)) == 1) {
    CHECK(field != NULL, "every id here is one the record declares");
    if (field == NULL) {
      continue;
    }
    if (field->id == (uint8_t)GFX_OP_STATE_CORE_ID_SCREEN) {
      got_screen = gfx_record_get_u(value, width);
    } else if (field->id == (uint8_t)GFX_OP_STATE_CORE_ID_SELECTION) {
      got_selection = gfx_record_get_i(value, width);
    } else if (field->id == (uint8_t)GFX_OP_STATE_CORE_ID_MEDIA_POS) {
      got_pos = gfx_record_get_u(value, width);
    } else if (field->id == (uint8_t)GFX_OP_STATE_CORE_ID_MEDIA_DUR) {
      got_duration = gfx_record_get_i(value, width);
    }
  }
  CHECK(rc == 0 && scan.at == len,
        "the walk ends exactly at the record's extent");
  CHECK(got_screen == 2U && got_selection == -7 && got_pos == 123456U &&
            got_duration == -1,
        "every field reads back at its own width, and -1 sign-extends from the "
        "i32 exactly as lk_media_duration says unknown");

  /* ---- 3. an id this build has no field for is SKIPPED, not fatal --------- */
  CHECK(gfx_record_begin_state_host(&rw, wide, sizeof(wide)) == GFX_RECORD_OK,
        "a state_host record opens on its own generated table");
  CHECK(gfx_record_put_u32(&rw, GFX_OP_STATE_HOST_ID_FG, 0x11223344U) ==
            GFX_RECORD_OK,
        "a host u32 field encodes");
  CHECK(gfx_record_put_str8(&rw, GFX_OP_STATE_HOST_ID_LABEL, "kdp", 3U) ==
            GFX_RECORD_OK,
        "a str8 field encodes: the width byte IS the byte count");
  wide_len = gfx_record_len(&rw);
  CHECK(wide[wide_len - 5U] == (uint8_t)GFX_OP_STATE_HOST_ID_LABEL &&
            wide[wide_len - 4U] == 3U && wide[wide_len - 3U] == 'k' &&
            wide[wide_len - 2U] == 'd' && wide[wide_len - 1U] == 'p',
        "the label is (68, 3, \"kdp\"): the length rides in the width byte, so "
        "any reader can skip it without knowing the label's meaning");
  /* Append a field NO version of this build declares: id 200, width 3. */
  wide[wide_len] = 200U;
  wide[wide_len + 1U] = 3U;
  wide[wide_len + 2U] = 0xAAU;
  wide[wide_len + 3U] = 0xBBU;
  wide[wide_len + 4U] = 0xCCU;
  wide_len += 5U;
  CHECK(gfx_record_span(wide, wide_len, &end) == GFX_RECORD_OK &&
            end == wide_len,
        "a record carrying an id this build does not know still parses whole");
  CHECK(gfx_record_open(&rr, wide, wide_len) == GFX_RECORD_OK,
        "and it opens for reading");
  scan = rr;
  while ((rc = gfx_record_next(&scan, gfx_record_state_host_fields,
                               GFX_RECORD_STATE_HOST_COUNT, &field, &value,
                               &width)) == 1) {
    if (field == NULL) {
      unknown++;
      CHECK(width == 3U, "the unknown id is skipped BY ITS OWN WIDTH");
      continue;
    }
    known++;
    if (field->id == (uint8_t)GFX_OP_STATE_HOST_ID_FG) {
      got_fg = gfx_record_get_u(value, width);
    }
  }
  CHECK(rc == 0 && known == 2 && unknown == 1,
        "both declared fields are read and the undeclared one is skipped: a "
        "field added later does not break a consumer built before it");
  CHECK(got_fg == 0x11223344U,
        "and the fields around the unknown id still read back correctly");

  /* A truncated record is MALFORMED, never a shorter one. */
  CHECK(gfx_record_span(wide, 1U, &end) == GFX_RECORD_MALFORMED,
        "a record that ends inside a field header is malformed");
  wide[0] = (uint8_t)GFX_OP_STATE_HOST_ID_FG;
  wide[1] = 4U; /* a 4-byte value that is not there */
  CHECK(gfx_record_span(wide, 3U, &end) == GFX_RECORD_MALFORMED,
        "a width that overruns the record is malformed, never a truncated read");

  /* ---- 4. the executor CONSUMES a record op and writes no pixel ----------- */
  plain_len = build_record_frame(g_frame, NULL, 0U);
  CHECK(plain_len != 0U, "the control frame (clear + an empty record) builds");
  reset_canvas(&direct, g_work_b);
  CHECK(gfx_exec_frame(&direct, g_frame, plain_len).status == GFX_EXEC_OK,
        "the control frame executes");

  i = build_record_frame(g_frame2, record, len);
  CHECK(i != 0U, "the state_core frame builds");
  reset_canvas(&via_ops, g_work_a);
  result = gfx_exec_frame(&via_ops, g_frame2, i);
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "a frame carrying a state_core record executes and skips nothing");
  CHECK(result.ops_drawn == 2,
        "both ops are CONSUMED -- clear and the state record -- exactly as "
        "palette_set is: state, not a draw");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "and the record wrote NO pixel: the work buffer is byte-identical to "
        "the same frame with an empty record");

  /* ---- 5. a malformed record is MALFORMED in pass 1 ----------------------- */
  result = gfx_exec_frame(&via_ops, g_frame2, i - 4U);
  CHECK(result.status == GFX_EXEC_MALFORMED,
        "cutting the frame inside the record is MALFORMED");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "and the rejected frame painted nothing (validation precedes drawing)");

  /* A record op in the FLAG-CLEAR dialect: 0xC0+ ops carry no length byte
   * there, so the extent is unknowable and the op is MALFORMED by name rather
   * than guessed at from the bytes that follow it. */
  CHECK(gfx_op_begin(&w, g_frame2, FRAME_CAP, 9U) == GFX_OP_OK,
        "a flag-clear frame opens");
  {
    uint8_t *slot = gfx_op_reserve(&w, 0U);
    CHECK(slot != NULL, "a raw op reserves its opcode byte");
    if (slot != NULL) {
      slot[0] = (uint8_t)GFX_OP_STATE_CORE;
    }
  }
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "and closes");
  CHECK(gfx_exec_frame(&via_ops, g_frame2, gfx_op_frame_len(&w)).status ==
            GFX_EXEC_MALFORMED,
        "state_core 0xC9 in a flag-clear frame is MALFORMED: a record's extent "
        "is the extension walk's length byte, and that walk has none");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "and nothing was painted");
}

/* ---- 4. the classification covers the table exactly -------------------- */

static void test_classification(void) {
  size_t count = gfx_op_layout_count();
  size_t i;
  int supported = 0;

  CHECK(count > 0U, "the generated layout table is present");
  for (i = 0U; i < count; ++i) {
    const gfx_op_layout *layout = gfx_op_layout_at(i);
    const char *reason;
    int is_supported;

    CHECK(layout != NULL, "every layout index resolves");
    if (layout == NULL) {
      continue;
    }
    CHECK(gfx_op_layout_find(layout->opcode) == layout,
          "gfx_op_layout_find returns the row for its own opcode");
    is_supported = gfx_op_supported(layout->opcode);
    reason = gfx_op_unsupported_reason(layout->opcode);
    CHECK((is_supported != 0) == (reason == NULL),
          "an opcode is supported xor carries a reason");
    supported += (is_supported != 0);
  }

  /* Pinned deliberately: growing the supported set is a real capability
   * change, and it should move this number in the same commit. 12 -> 20 when
   * the eight state ops (push, pop, fill, no_fill, stroke, no_stroke, ring,
   * arc) got their canvas state and their draw_op cases; 20 -> 21 when
   * `ellipse` (77) became the first draw that consumes the pen's fill;
   * 21 -> 22 when `polygon` (78) became the second, and the first op with a
   * variable payload the executor reads from the row's own count field;
   * 22 -> 23 when `curve` (79) added the tessellated blob, whose fill still
   * arrives through c_polygon rather than through a second fill path;
   * 23 -> 25 when `transform` (67) and `transform_reset` (68) got the stage
   * src/xform.c implements. They are supported as OPS — a matrix in force and a
   * reset — while the primitives the stage cannot map (the extent-defined ones)
   * stay supported and refuse per emission, which is a run-time skip and not a
   * classification one. That split is why the count moves by two and not by a
   * number that tracks the geometry.
   * 25 -> 28 when the pen became usable: `pen_alpha` (80) gave the pen an alpha
   * (one state op, because the fill/stroke payloads are frozen), and `pen_rect`
   * (81) / `pen_disc` (82) gave the fill pen the two shapes a sketch paints
   * most, through the SAME c_rect/c_disc verbs rather than a second span walk.
   * A draw op with no colour is additive; the legacy colour-bearing rows
   * (fill_rect, circle, line ...) keep their payloads and stay the reference
   * the new pair is measured against.
   * 28 -> 29 when `pen_rgb888` (83) gave the pen an 8-BIT colour: one more state
   * op, because the fill/stroke colour fields are frozen and RGB565 cannot
   * carry a runtime palette token (an 8-bit ink that is not a 565 expansion
   * loses its low bits, which is what moved 84 panel bytes in leafOS). Nothing
   * else was added, removed or re-numbered, and every legacy colour-bearing row
   * still quantises through 565 exactly as it did.
   * 29 -> 35 when the RESOURCE STORE landed (include/gyrfalcon_res.h,
   * src/res_store.c, src/ops_exec.c): `blit` (7) stopped being "the renderer
   * has no resource store to blit from", and the four streaming ops plus
   * `font_face` (128..132) stopped being "resource streaming belongs to the
   * host, not the renderer" / "there is no glyph atlas store". Six rows, each
   * of which was a refusal with a reason until the store existed; no opcode,
   * argument order or width moved, and `text` was already supported (it now
   * also resolves a committed atlas before the built-in face). */
  /* 35 -> 37 when text_styled (0xC3) and palette_set (0xC4) gave a p5-shaped
   * call site alignment and 8-bit palette slots without changing `text` (0x06).
   * The styled run calls the SAME c_text verb; the palette is frame state.
   * 37 -> 41 when the four native RGB888 ops (0xC5..0xC8) reached c_line,
   * c_rect_outline, c_point and c_blit_a8 with exact 8-bit ink. Additive only.
   * 41 -> 42 when `sprite` (0xC9) reached the ONE RGB444 art loop behind the
   * medallion rotation, the 1:1 tile and the mirrored/faded reflection. It is
   * a new draw row with a bounded flag/dither enum and the LOD's own box; no
   * existing opcode, payload or engine verb moved.
   * 42 -> 43 when `image` (0xCA) added source-size-aware scaling: the same
   * ONE integer RGB444 loop for leafOS's scaled tile and reflected floor, with
   * explicit reverse/row-fade/footprint selectors and no scaler in the old
   * `blit`/`sprite` rows. Additive again: nothing existing moved. */
  /* wire v3: sprite (0xC9) is gone and `image` carries its angle field, so the
   * drawable count falls by exactly one.
   *
   * wire v4: SIX opcodes were RETIRED into survivors and exactly one row became
   * drawable, so the count falls by five. `pen_rect` (81) became `fill_rect`
   * (2) and `pen_disc` (82) became `circle` (4) — the survivors already carried
   * a wire colour and now pass it through pen_paint, so a second colourless
   * opcode for the same verb was a second place for coverage to drift. `blit`
   * (7) became `image` (0xCA), which already had the scalar, the rotator and
   * (new) the retired 1:1 any-format loop at the LOD's own box. `text` (6),
   * `text_angle` (0xC2) and `text_styled` (0xC3) became `text_run` (0xCC), which
   * had existed since v3 as a reserved row encoding exactly their union — so
   * the one opcode that gained support is the one that had been waiting for it.
   * 42 -> 38. */
  {
    /* THE CENSUS, as a NAMED ROW PER SUPPORTED OPCODE rather than a number
     * beside a string no compiler reads. The count is checked against the
     * generated table in BOTH directions below: every opcode the table marks
     * supported must be named here exactly once, and every name here must be a
     * supported table opcode. That is what would have caught the v3 census
     * still listing `text`, `blit`, `text_styled`, `pen_rect` and `pen_disc` as
     * drawable after wire v4 had retired all five. 38 is the count the
     * classification in src/ops_exec.c carries; the table itself has 42 rows
     * (python3 -c "import json;print(len([o for o in json.load(open('kdp/ops/
     * ops.json'))['ops'] if o.get('opcode') is not None]))" answers 42), the
     * other four being the two gradient ops and the two input ops, each of
     * which names the engine feature it is missing. */
    static const struct {
      const char *name;
      uint8_t opcode;
    } k_supported[] = {
        {"end_frame", GFX_OP_END_FRAME},
        {"clear", GFX_OP_CLEAR},
        {"fill_rect", GFX_OP_FILL_RECT},
        {"round_rect", GFX_OP_ROUND_RECT},
        {"circle", GFX_OP_CIRCLE},
        {"line", GFX_OP_LINE},
        {"triangle", GFX_OP_TRIANGLE},
        {"cd_disc", GFX_OP_CD_DISC},
        {"clip", GFX_OP_CLIP},
        {"clip_reset", GFX_OP_CLIP_RESET},
        {"blend_mode", GFX_OP_BLEND_MODE},
        {"transform", GFX_OP_TRANSFORM},
        {"transform_reset", GFX_OP_TRANSFORM_RESET},
        {"push", GFX_OP_PUSH},
        {"pop", GFX_OP_POP},
        {"fill", GFX_OP_FILL},
        {"no_fill", GFX_OP_NO_FILL},
        {"stroke", GFX_OP_STROKE},
        {"no_stroke", GFX_OP_NO_STROKE},
        {"ring", GFX_OP_RING},
        {"arc", GFX_OP_ARC},
        {"ellipse", GFX_OP_ELLIPSE},
        {"polygon", GFX_OP_POLYGON},
        {"curve", GFX_OP_CURVE},
        {"pen_alpha", GFX_OP_PEN_ALPHA},
        {"pen_rgb888", GFX_OP_PEN_RGB888},
        {"res_declare", GFX_OP_RES_DECLARE},
        {"res_chunk", GFX_OP_RES_CHUNK},
        {"res_commit", GFX_OP_RES_COMMIT},
        {"res_evict", GFX_OP_RES_EVICT},
        {"font_face", GFX_OP_FONT_FACE},
        {"palette_set", GFX_OP_PALETTE_SET},
        {"line_rgba", GFX_OP_LINE_RGBA},
        {"rect_outline_rgba", GFX_OP_RECT_OUTLINE_RGBA},
        {"point_rgba", GFX_OP_POINT_RGBA},
        {"coverage_blit", GFX_OP_COVERAGE_BLIT},
        {"image", GFX_OP_IMAGE},
        {"text_run", GFX_OP_TEXT_RUN},
        {"state_core", GFX_OP_STATE_CORE},
        {"state_host", GFX_OP_STATE_HOST},
    };
    const size_t named = sizeof(k_supported) / sizeof(k_supported[0]);
    size_t j;

    CHECK(supported == 40,
          "exactly forty opcodes are drawable: the v3 forty-two, minus text, "
          "blit, text_styled, pen_rect and pen_disc (retired into text_run, "
          "image, text_run, fill_rect and circle), plus text_run itself, which "
          "stopped being a reserved union row and became the one text op, plus "
          "the two state-record ops (0xC9, 0xCB), which are supported and "
          "consume their record with no pixel written");
    CHECK(named == (size_t)supported,
          "the census names exactly as many opcodes as the table marks "
          "supported - a name missing or a retired name left behind is red");
    for (j = 0U; j < named; ++j) {
      CHECK(gfx_op_layout_find(k_supported[j].opcode) != NULL,
            "every opcode the census names is a row in the layout table");
      CHECK(gfx_op_supported(k_supported[j].opcode) == 1,
            "every opcode the census names is supported by the executor");
      if (j > 0U) {
        CHECK(k_supported[j - 1U].opcode != k_supported[j].opcode,
              "and no opcode is named twice");
      }
    }
    /* The other direction: nothing supported is missing from the census. */
    for (i = 0U; i < count; ++i) {
      const gfx_op_layout *layout = gfx_op_layout_at(i);
      int listed = 0;
      if (layout == NULL || gfx_op_supported(layout->opcode) == 0) {
        continue;
      }
      for (j = 0U; j < named; ++j) {
        if (k_supported[j].opcode == layout->opcode) {
          listed = 1;
          break;
        }
      }
      CHECK(listed != 0,
            "every supported table opcode appears in the census: adding an op "
            "to ops.json and the class table without naming it here is red");
    }
  }

  /* Reverse direction: nothing is classified that the table does not define.
   * 0xFF is a legal opcode value the table must NOT contain. */
  CHECK(gfx_op_layout_find(0x7FU) == NULL, "0x7F is not in the table");
  CHECK(gfx_op_supported(0x7FU) == 0, "an unknown opcode is not supported");
  CHECK(gfx_op_unsupported_reason(0x7FU) != NULL,
        "an unknown opcode has a reason, never NULL");

  /* The classification is ENUMERATED and compared to the table in both
   * directions. Without this, deleting an unsupported row leaves the gate
   * green: classify() would return NULL, gfx_op_supported() 0, and the fallback
   * reason "opcode is not in the KDP v2 table" is non-NULL, so the xor check
   * above passes while the executor tells a lie about a table op. */
  CHECK(gfx_op_class_count() == count,
        "one classification row per wire opcode — a new op in ops.json without "
        "a g_class row is a red gate, not a silent mislabel");
  for (i = 0U; i < count; ++i) {
    const gfx_op_layout *layout = gfx_op_layout_at(i);
    size_t j;
    int found = 0;
    if (layout == NULL) {
      continue;
    }
    for (j = 0U; j < gfx_op_class_count(); ++j) {
      if (gfx_op_class_opcode(j) == layout->opcode) {
        found = 1;
        break;
      }
    }
    CHECK(found != 0, "every table opcode appears in the classification");
  }
  for (i = 0U; i < gfx_op_class_count(); ++i) {
    uint8_t opcode = gfx_op_class_opcode(i);
    CHECK(gfx_op_layout_find(opcode) != NULL,
          "no classification exists for an opcode outside the table");
  }
  CHECK(gfx_op_class_opcode(gfx_op_class_count()) == 0xFFU,
        "an out-of-range classification index is not a valid opcode");
}

/* ---- 4b. the resource wire is FROZEN, and addresses the grown window ----
 *
 * The store's payload window grew to GFX_RES_LOD_BYTES = 65,536 B
 * (include/gyrfalcon_res.h). That is a MEMORY budget and the protocol must not
 * see it: at 001614e the table had 39 rows, `blit` was 0x07 and these five ops
 * were 0x80..0x84 at the payload widths pinned below. `genops --check` proves
 * the generated artefacts match ops/ops.json; this proves ops.json is where it
 * was, so a budget change cannot quietly buy itself a wire change. */
static void test_resource_wire_is_frozen(void) {
  static const struct {
    uint8_t opcode;
    uint16_t fixed;
    const char *name;
  } rows[] = {
      {GFX_OP_RES_DECLARE, 13U, "res_declare"},
      {GFX_OP_RES_CHUNK, 8U, "res_chunk"},
      {GFX_OP_RES_COMMIT, 6U, "res_commit"},
      {GFX_OP_RES_EVICT, 2U, "res_evict"},
      {GFX_OP_FONT_FACE, 6U, "font_face"},
  };
  gfx_op_writer w;
  size_t i;

  /* A row count that moves is a wire change: it must be stated here, not
   * absorbed silently. 39 rows 001614e generated + the eleven additive ops
   * since, MINUS sprite 0xC9 which v3 folded into image, MINUS the six wire v4
   * retired into survivors (text 0x06, blit 0x07, pen_rect 0x51, pen_disc 0x52,
   * text_angle 0xC2, text_styled 0xC3) = 42. `blit`'s 11-byte row is gone, so
   * it is no longer pinned below; its job at the LOD's own box is `image`'s, and
   * gfx_op_layout_find(0x07) now answers NULL. */
  CHECK(gfx_op_layout_count() == 44,
        "the table has 44 wire rows: the 39 rows 001614e generated, plus "
        "text_angle 0xC2, text_styled 0xC3, palette_set 0xC4, line_rgba 0xC5, "
        "rect_outline_rgba 0xC6, point_rgba 0xC7, coverage_blit 0xC8, "
        "image 0xCA, text_run 0xCC and the two input rows, MINUS sprite 0xC9 "
        "(wire v3 folded it into image) and MINUS the six rows wire v4 "
        "retired into survivors, PLUS the two additive state-record rows "
        "state_core 0xC9 (unallocated since v3 folded sprite into image) and "
        "state_host 0xCB");
  CHECK(gfx_op_layout_find(0x07U) == NULL && gfx_op_layout_find(0x06U) == NULL,
        "and the two retired core opcodes are rows the table no longer has: "
        "`text` 0x06 and `blit` 0x07 are wire v4 history");
  for (i = 0U; i < sizeof(rows) / sizeof(rows[0]); ++i) {
    const gfx_op_layout *layout = gfx_op_layout_find(rows[i].opcode);
    CHECK(layout != NULL, "the resource row is in the table");
    if (layout == NULL) {
      continue;
    }
    CHECK(strcmp(layout->name, rows[i].name) == 0,
          "and it is the op whose name the row pins");
    CHECK(layout->fixed == rows[i].fixed,
          "with the fixed payload width it had at 001614e");
  }
  CHECK(GFX_OP_RES_DECLARE_PAYLOAD == 13U &&
            GFX_OP_RES_DECLARE_BYTES_OFF + 4U == GFX_OP_RES_DECLARE_PAYLOAD,
        "res_declare's payload is res, kind, lod, w, h, fmt and a u32 bytes "
        "field, with nothing after it");

  /* Why that width matters HERE: the point of the grown window is that a
   * 65,536 B LOD can be DECLARED, and 65,536 does not fit a u16. The wire's
   * bytes field is a u32, so this budget needed no wire change — which is the
   * claim, and it is one emit and one read to check. */
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 200U) == GFX_OP_OK,
        "the declare frame opens");
  CHECK(gfx_emit_res_declare(&w, 1U, 0U, 0U, 176U, 176U, 0U,
                             (uint32_t)GFX_RES_LOD_BYTES) == GFX_OP_OK,
        "a declare carrying a whole 65,536 B LOD window is emitted");
  CHECK(gfxi_get_u32(g_frame + GFX_WIRE_HEADER_BYTES + 1U +
                     GFX_OP_RES_DECLARE_BYTES_OFF) ==
            (uint32_t)GFX_RES_LOD_BYTES,
        "and the wire's u32 bytes field carries it unmodified, so the grown "
        "window is addressable without moving a single wire byte");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the declare frame closes");
}

/* ---- 4c. text_run is THE ONE TEXT OP, and its two refusals are named ----
 *
 * ops.json `text_run` (0xCC) is the union row that wire v3 reserved and wire v4
 * made the only text op: `text` (0x06), `text_angle` (0xC2) and `text_styled`
 * (0xC3) were all RETIRED into it. Three claims are gated here, and the third
 * is the one a consolidation is most likely to get wrong by "helpfully"
 * approximating:
 *
 *  1. The retirement is complete: none of the three retired opcodes is a table
 *     row, 0xCC is, its payload is the union (text_angle's prefix + align + slot
 *     + n), and an upright run draws the pixels `text` used to draw — compared
 *     byte for byte against the direct c_text call, so the merge is a wire change
 *     and NOT a change to the glyph path.
 *
 *  2. A non-1 `size` is a NAMED, counted skip, not a scaled draw. This engine's
 *     upright text verb has one size; "text_run: `size` other than 1 has no
 *     engine verb". The refusal is deliberate and this gate must not be relaxed
 *     into an approximation — a gate that accepted size 2 would be a frame that
 *     lies about a font size it does not have.
 *
 *  3. A nonzero `angle_bam16` is a NAMED, counted skip: "text_run: the engine
 *     has no rotated-text verb". Same rule: never an upright draw where a
 *     rotated run was asked for.
 *
 * In every skip case the frame CONTINUES (ops_seen counts every op, the op after
 * the skip lands its pixels) and the work buffer is byte-identical to the same
 * frame without the skipped op. */
static void test_text_run_is_the_one_text_op(void) {
  static const uint8_t run[] = "run";
  lk_ccanvas c;
  lk_ccanvas direct;
  gfx_op_writer w;
  gfx_exec_result result;
  gfx_exec_result plain;
  const gfx_op_layout *layout;
  const char *why;
  lk_rgba probe;
  size_t i;

  /* 1. The retirement, and the union row that replaced it. */
  CHECK(gfx_op_layout_find(0x06U) == NULL && gfx_op_layout_find(0xC2U) == NULL &&
            gfx_op_layout_find(0xC3U) == NULL,
        "none of the three RETIRED text opcodes (text 0x06, text_angle 0xC2, "
        "text_styled 0xC3) is a row in the layout table any more");
  layout = gfx_op_layout_find(GFX_OP_TEXT_RUN);
  CHECK(layout != NULL, "text_run is a row in the layout table");
  CHECK((uint8_t)GFX_OP_TEXT_RUN == 0xCCU,
        "and it keeps the additive extension opcode 0xCC v3 gave the union row");
  CHECK(gfx_op_supported((uint8_t)GFX_OP_TEXT_RUN) == 1,
        "wire v4 makes it SUPPORTED: it is the one text op, so an upright run "
        "draws instead of being skipped");
  CHECK(gfx_op_unsupported_reason((uint8_t)GFX_OP_TEXT_RUN) == NULL,
        "a supported opcode carries no reason string");
  CHECK(GFX_OP_TEXT_RUN_PAYLOAD == 13U && GFX_OP_TEXT_RUN_X_OFF == 0U &&
            GFX_OP_TEXT_RUN_Y_OFF == 2U && GFX_OP_TEXT_RUN_FONT_OFF == 4U &&
            GFX_OP_TEXT_RUN_SIZE_OFF == 5U && GFX_OP_TEXT_RUN_COLOUR_OFF == 6U &&
            GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF == 8U &&
            GFX_OP_TEXT_RUN_ALIGN_OFF == 10U &&
            GFX_OP_TEXT_RUN_SLOT_OFF == 11U && GFX_OP_TEXT_RUN_N_OFF == 12U &&
            GFX_OP_TEXT_RUN_EXT_LENGTH(4U) == 17U,
        "the union payload keeps the text_angle prefix (x, y, font, size, "
        "colour, angle) and appends align/slot/n at 10/11/12, so a run carries "
        "its ink, angle, alignment and palette slot on one opcode");

  /* An upright run draws the pixels `text` drew: the merge moved the WIRE, not
   * the glyph path. */
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 23U) == GFX_OP_OK,
        "the upright text_run frame opens");
  CHECK(gfx_emit_clear(&w, 0x0000) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_text_run(&w, 40, 90, 0, 1, 0xFFFF, 0, 0U, 255U, 3U, run) ==
            GFX_OP_OK,
        "one upright text_run op is emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the upright text_run frame closes");

  reset_canvas(&c, g_work_a);
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "an upright run at size 1 executes and skips nothing");

  reset_canvas(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(0x0000));
  c_text(&direct, 40, 90, LK_FONT_6X8, "run", gfx_rgb565_to_rgba(0xFFFF),
         k_transparent, 0);
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "and it is BYTE-IDENTICAL to the direct c_text call the retired `text` "
        "op made: wire v4 consolidated the opcode, not the rasteriser");

  /* 2. size != 1 is a NAMED, counted skip. */
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 24U) == GFX_OP_OK,
        "the scaled-run frame opens");
  CHECK(gfx_emit_clear(&w, 0x0000) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_text_run(&w, 40, 90, 0, 2, 0xFFFF, 0, 0U, 255U, 3U, run) ==
            GFX_OP_OK,
        "a run at `size` 2 is emitted: the wire carries the size, the engine "
        "does not have it");
  CHECK(gfx_emit_fill_rect(&w, 100, 100, 20, 20, 0xF800) == GFX_OP_OK,
        "a drawable op AFTER the unsupported one");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the scaled-run frame closes");
  reset_canvas(&c, g_work_a);
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK,
        "a refused size is NOT a frame error: it is a counted skip");
  CHECK(result.ops_seen == 3 && result.ops_skipped == 1,
        "all three ops are walked and exactly the scaled run is skipped");
  CHECK(result.first_skipped_opcode == (uint8_t)GFX_OP_TEXT_RUN,
        "the skip is NAMED by opcode");
  CHECK(result.first_skipped_reason != NULL &&
            strcmp(result.first_skipped_reason,
                   "text_run: `size` other than 1 has no engine verb") == 0,
        "and its reason is the engine's own sentence: \"text_run: `size` other "
        "than 1 has no engine verb\" - the refusal is deliberate, not a scaled "
        "approximation");
  CHECK(result.ops_drawn == 2, "clear and fill_rect still draw");
  probe = c_get(&c, 105, 105);
  CHECK(probe.r > 100 && probe.g < 60 && probe.b < 60,
        "the fill_rect after the skipped run lands its pixels: a skip does not "
        "truncate the frame");

  /* 3. angle != 0 is a NAMED, counted skip. */
  CHECK(gfx_op_begin(&w, g_frame2, FRAME_CAP, 25U) == GFX_OP_OK,
        "the rotated-run frame opens");
  CHECK(gfx_emit_clear(&w, 0x0000) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_text_run(&w, 40, 90, 0, 1, 0xFFFF, 8192, 0U, 255U, 3U, run) ==
            GFX_OP_OK,
        "a run with a nonzero angle_bam16 is emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the rotated-run frame closes");
  reset_canvas(&c, g_work_a);
  result = gfx_exec_frame(&c, g_frame2, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "a rotated run is a skip, not an error");
  CHECK(result.ops_skipped == 1 && result.ops_drawn == 1,
        "the rotated run is counted skipped and the clear still draws");
  why = result.first_skipped_reason;
  CHECK(why != NULL &&
            strcmp(why, "text_run: the engine has no rotated-text verb") == 0,
        "and it NAMES what is missing (\"text_run: the engine has no "
        "rotated-text verb\") rather than falling back to a mislabel");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) != 0,
        "the rotated run changed no glyph pixel: the canvas is the clear, not "
        "an upright approximation of the run");

  /* 4. A skipped op changes no pixel: the same frame without it is identical. */
  CHECK(gfx_op_begin(&w, g_frame2, FRAME_CAP, 24U) == GFX_OP_OK,
        "the control frame opens");
  CHECK(gfx_emit_clear(&w, 0x0000) == GFX_OP_OK, "control clear emitted");
  CHECK(gfx_emit_fill_rect(&w, 100, 100, 20, 20, 0xF800) == GFX_OP_OK,
        "control fill emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the control frame closes");
  reset_canvas(&c, g_work_b);
  plain = gfx_exec_frame(&c, g_frame2, gfx_op_frame_len(&w));
  CHECK(plain.status == GFX_EXEC_OK && plain.ops_skipped == 0,
        "the control frame skips nothing");
  /* Re-run the scaled-run frame into g_work_a for the comparison. */
  CHECK(gfx_op_begin(&w, g_frame2, FRAME_CAP, 24U) == GFX_OP_OK,
        "the scaled-run frame reopens for the comparison");
  CHECK(gfx_emit_clear(&w, 0x0000) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_text_run(&w, 40, 90, 0, 2, 0xFFFF, 0, 0U, 255U, 3U, run) ==
            GFX_OP_OK,
        "the same scaled run is emitted");
  CHECK(gfx_emit_fill_rect(&w, 100, 100, 20, 20, 0xF800) == GFX_OP_OK,
        "the same fill_rect is emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the frame closes");
  reset_canvas(&c, g_work_a);
  CHECK(gfx_exec_frame(&c, g_frame2, gfx_op_frame_len(&w)).status ==
            GFX_EXEC_OK,
        "the scaled-run frame executes");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "a skipped text_run changes no pixel: the work buffer is byte-identical "
        "to the same frame without it");

  /* 5. The extension opcodes above font_face are the ones the table names. The
   * three retired text rows are NOT among them: this loop is what would have
   * caught a stale whitelist. */
  for (i = 0U; i < gfx_op_layout_count(); ++i) {
    const gfx_op_layout *row = gfx_op_layout_at(i);
    CHECK(row == NULL || row->opcode <= (uint8_t)GFX_OP_FONT_FACE ||
              row->opcode == (uint8_t)GFX_OP_INPUT_DESC ||
              row->opcode == (uint8_t)GFX_OP_INPUT_STATE ||
              row->opcode == (uint8_t)GFX_OP_TEXT_RUN ||
              row->opcode == (uint8_t)GFX_OP_PALETTE_SET ||
              row->opcode == (uint8_t)GFX_OP_LINE_RGBA ||
              row->opcode == (uint8_t)GFX_OP_RECT_OUTLINE_RGBA ||
              row->opcode == (uint8_t)GFX_OP_POINT_RGBA ||
              row->opcode == (uint8_t)GFX_OP_COVERAGE_BLIT ||
              row->opcode == (uint8_t)GFX_OP_IMAGE ||
              row->opcode == (uint8_t)GFX_OP_STATE_CORE ||
              row->opcode == (uint8_t)GFX_OP_STATE_HOST,
          "the only opcodes above font_face are the extension ops the table "
          "names: input_desc, input_state, text_run, palette_set, the four "
          "native RGB888 ops, image (which carries sprite's angle field) and "
          "the two state-record ops");
  }
}

/* ---- 4d. a refusal is a NAME plus ONE clause ---------------------------
 *
 * The reasons used to be essays: "fill_rect is defined by an axis-aligned
 * extent (x,y,w,h): a non-identity transform is not applied to it, so the op is
 * refused rather than drawn untransformed". Every byte of that string is
 * compiled into the shipped leafOS wasm32 module's data section (measured:
 * 2,654 B of the section, docs/OPS_STREAM.md §5.3), so the essays moved into
 * docs/OPS_STREAM.md §5.2 and §5.3 and each reason kept its NAME and the one
 * clause that says what is missing.
 *
 * This gate is what keeps them there. It drives every extent op under a
 * non-identity matrix and requires three things of the reason a producer
 * actually receives: it NAMES the primitive (test_xform.c proves that too, from
 * the canvas side), it stays under REASON_CAP_BYTES, and it carries no second
 * clause. Delete the name and the producer cannot act on the skip; put the
 * essay back and this goes red, which is the only thing that stops the size
 * win from being undone one helpful sentence at a time. */
#define REASON_CAP_BYTES 96

typedef struct {
  const char *name;
  uint8_t opcode;
} extent_row;

/* The extend ops this stage refuses, and the name each reason must carry. */
static const extent_row k_extent[] = {
    {"fill_rect", GFX_OP_FILL_RECT},  {"round_rect", GFX_OP_ROUND_RECT},
    {"circle", GFX_OP_CIRCLE},        {"ellipse", GFX_OP_ELLIPSE},
    {"text_run", GFX_OP_TEXT_RUN},    {"cd_disc", GFX_OP_CD_DISC},
    {"rect_outline_rgba", GFX_OP_RECT_OUTLINE_RGBA},
    {"coverage_blit", GFX_OP_COVERAGE_BLIT},
    {"image", GFX_OP_IMAGE},
};

#define EXTENT_COUNT (sizeof(k_extent) / sizeof(k_extent[0]))

static int emit_extent_op(gfx_op_writer *w, int which) {
  static const uint8_t run[] = "xf";
  switch (which) {
  case 0:
    return gfx_emit_fill_rect(w, 40, 40, 60, 50, 0xF800);
  case 1:
    return gfx_emit_round_rect(w, 40, 40, 60, 50, 0xF800, 8);
  case 2:
    return gfx_emit_circle(w, 70, 70, 20, 0xF800);
  case 3:
    return gfx_emit_ellipse(w, 70, 70, 20, 10);
  case 4:
    /* Wire v4: `text` (0x06), `text_angle` (0xC2) and `text_styled` (0xC3) were
     * retired into `text_run` (0xCC), so the one text row is what an extent
     * refusal must name now. */
    return gfx_emit_text_run(w, 10, 10, 0, 1, 0xFFFF, 0, 0U, 255U, 2U, run);
  case 5:
    return gfx_emit_cd_disc(w, 70, 70, 20, 0, 0xFFFF, 128, 0, 1);
  case 6:
    return gfx_emit_rect_outline_rgba(w, 40, 40, 60, 50, 4, 80, 140, 255, 173);
  case 7: {
    static const uint8_t cov[8] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    return gfx_emit_coverage_blit(w, 40, 40, 4, 2, 4, (uint16_t)sizeof(cov),
                                  80, 140, 255, 173, cov);
  }
  case 8:
    /* The image owns sprite's rotation since wire v3 (angle 0 here). Either
     * branch is an extent-defined draw: under a scale it must refuse by name,
     * not paint untransformed. */
    return gfx_emit_image(w, 7U, 60, 60, 8U, 8U, 0U, 0U, 1U, 255U);
  }
  return GFX_OP_BAD_ARG; /* unreachable: EXTENT_COUNT matches the cases above */
}

/* A reason is one clause when it carries none of the essay's joints. ", so "
 * and "; " are where the consequence clause started; " rather than " is where
 * the justification started; " is defined by " is the definitional preamble the
 * trim deleted outright. */
static int is_name_plus_one_clause(const char *why, const char *name) {
  size_t name_len = strlen(name);

  if (why == NULL || strlen(why) >= (size_t)REASON_CAP_BYTES) {
    return 0;
  }
  if (strncmp(why, name, name_len) != 0 || why[name_len] != ':') {
    return 0;
  }
  return strstr(why, ", so ") == NULL && strstr(why, "; ") == NULL &&
         strstr(why, " rather than ") == NULL &&
         strstr(why, " is defined by ") == NULL;
}

static void test_reason_is_name_plus_one_clause(void) {
  static const uint8_t k_scale[36] = {
      /* a = 2.0, d = 1.0, e = f = 0, third row = {0, 0, 1.0}, all 16.16
       * little-endian: non-identity, so every extent op below is a refusal,
       * and a pure scale rather than a translation (ring/arc would TAKE a
       * translation, which is why the transform here is a scale). */
      0x00, 0x00, 0x02, 0x00, /* a  */
      0x00, 0x00, 0x00, 0x00, /* b  */
      0x00, 0x00, 0x00, 0x00, /* c  */
      0x00, 0x00, 0x01, 0x00, /* d  */
      0x00, 0x00, 0x00, 0x00, /* e  */
      0x00, 0x00, 0x00, 0x00, /* f  */
      0x00, 0x00, 0x00, 0x00, /* m6 */
      0x00, 0x00, 0x00, 0x00, /* m7 */
      0x00, 0x00, 0x01, 0x00  /* m8 */
  };
  lk_ccanvas c;
  gfx_op_writer w;
  gfx_exec_result result;
  size_t i;

  CHECK(sizeof(k_scale) == 36U, "the wire's transform payload is 36 bytes");
  for (i = 0U; i < EXTENT_COUNT; ++i) {
    reset_canvas(&c, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, (uint8_t)(60 + i)) == GFX_OP_OK,
          "the reason-shape frame opens");
    CHECK(gfx_emit_fill(&w, 0xF800) == GFX_OP_OK, "fill pen emitted");
    CHECK(gfx_emit_stroke(&w, 0x07E0, 1) == GFX_OP_OK, "stroke pen emitted");
    CHECK(gfx_emit_transform(&w, k_scale) == GFX_OP_OK, "scale emitted");
    CHECK(emit_extent_op(&w, (int)i) == GFX_OP_OK, "the extent op emitted");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the frame closes");
    result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
    CHECK(result.status == GFX_EXEC_OK, "the frame executes");
    CHECK(result.ops_skipped == 1 &&
              result.first_skipped_opcode == k_extent[i].opcode,
          "the extent op is ONE counted refusal, named by opcode");
    CHECK(is_name_plus_one_clause(result.first_skipped_reason,
                                  k_extent[i].name),
          "and its reason is the op's NAME plus one clause, under 96 bytes: "
          "the essay lives in docs/OPS_STREAM.md §5.2, not in the module");
    if (is_name_plus_one_clause(result.first_skipped_reason, k_extent[i].name)
            == 0 && result.first_skipped_reason != NULL) {
      printf("  reason: %s\n", result.first_skipped_reason);
    }
  }
}

/* ---- 5. clip is frame-scoped, and the host's clip survives ------------- */

static void test_clip_scope(void) {
  lk_ccanvas c;
  gfx_op_writer w;
  gfx_exec_result result;
  lk_rgba probe;

  /* A frame that opens a clip and never resets it. Before the epilogue this
   * left the canvas clipped forever: the next frame started at depth 1, its own
   * clip_reset unwound only to 1, and after GFX_CLIP_MAX frames draws kept the
   * deepest stored rect — a CRC-valid frame could blank the display. */
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 1U) == GFX_OP_OK,
        "the unbalanced-clip frame opens");
  CHECK(gfx_emit_clip(&w, 0, 0, 8, 8) == GFX_OP_OK, "clip emitted");
  CHECK(gfx_emit_fill_rect(&w, 0, 0, 240, 240, 0xF800) == GFX_OP_OK,
        "full-frame fill emitted inside the clip");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the unbalanced-clip frame closes");

  reset_canvas(&c, g_work_b);
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK,
        "an unreset clip is a valid frame, not an error");
  CHECK(result.clip_unwound == 1,
        "the clip the frame left open is reported, not silently forgotten");
  CHECK(c.clip_depth == 0, "the canvas is not left clipped by the frame");

  /* The next frame must draw unclipped. (150,150) is inside the round aperture
   * (|dx| = |dy| = 30 from the centre, 30^2 + 30^2 = 1800 <= 120^2) and far
   * outside the 0,0,8,8 rect the previous frame left open. */
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 2U) == GFX_OP_OK,
        "the following frame opens");
  CHECK(gfx_emit_fill_rect(&w, 140, 140, 20, 20, 0x07E0) == GFX_OP_OK,
        "a rect outside the leaked clip is emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the following frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the following frame executes");
  CHECK(result.clip_unwound == 0, "a balanced frame unwinds nothing");
  probe = c_get(&c, 150, 150);
  CHECK(probe.g > 100,
        "a later frame draws outside a clip an earlier frame left open");

  /* A host-installed clip is the floor: the frame's own clip_reset must not
   * pop it, and the epilogue must not either. */
  reset_canvas(&c, g_work_b);
  c_clip_push(&c, (lk_rect){0, 0, 50, 50});
  CHECK(c.clip_depth == 1, "the host clip is installed");
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 3U) == GFX_OP_OK,
        "the host-clip frame opens");
  CHECK(gfx_emit_clip(&w, 0, 0, 10, 10) == GFX_OP_OK, "guest clip emitted");
  CHECK(gfx_emit_clip_reset(&w) == GFX_OP_OK, "guest clip reset emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the host-clip frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the host-clip frame executes");
  CHECK(c.clip_depth == 1,
        "a frame unwinds only what it pushed: the host's clip survives");
  CHECK(result.clip_unwound == 0,
        "a balanced frame leaves nothing for the epilogue to unwind");
}

/* ---- 6. writer invariants ---------------------------------------------- */

static void test_writer(void) {
  gfx_op_writer w;
  static uint8_t tiny[64];
  size_t after_first;
  size_t len_via_helper;

  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 42U) == GFX_OP_OK,
        "a frame opens");
  CHECK(g_frame[GFX_WIRE_HDR_VERSION] == (uint8_t)GFX_WIRE_VERSION,
        "the header carries the wire version");
  CHECK(g_frame[GFX_WIRE_HDR_FRAME_SEQ] == 42U, "the header carries frame_seq");
  CHECK(g_frame[GFX_WIRE_HDR_CHUNK_INDEX] == 0U &&
            g_frame[GFX_WIRE_HDR_CHUNK_COUNT] == 1U,
        "the default chunking is one chunk, index 0");
  CHECK(g_frame[GFX_WIRE_HDR_FLAGS] == 0U &&
            g_frame[GFX_WIRE_HDR_RESERVED] == 0U,
        "flags and reserved are zero");
  /* Nothing reassembles a split frame, so a chunk declaration is expressible
   * only as the default. This row used to assert the opposite (a transport may
   * set a chunk) — a capability the header advertised and no decoder had. */
  CHECK(gfx_op_set_chunk(&w, 1U, 3U) == GFX_OP_BAD_ARG,
        "a chunk split is refused: no decoder reassembles one");
  CHECK(gfx_op_set_chunk(&w, 0U, 1U) == GFX_OP_OK,
        "the default chunk 0 of 1 stays expressible");
  CHECK(gfx_op_set_chunk(&w, 3U, 3U) == GFX_OP_BAD_ARG,
        "a chunk index outside the count is rejected");
  CHECK(gfx_op_set_chunk(&w, 0U, 0U) == GFX_OP_BAD_ARG,
        "a zero chunk count is rejected");

  CHECK(gfx_op_begin(&w, tiny, sizeof(tiny), 0U) == GFX_OP_OK,
        "a tiny arena still opens");
  after_first = gfx_op_frame_len(&w);
  CHECK(gfx_emit_clear(&w, 0x1234) == GFX_OP_OK, "one op fits the tiny arena");
  CHECK(gfx_op_frame_len(&w) == after_first + 3U,
        "an op costs exactly opcode + payload");

  /* Fill it until an emit fails, then prove the failure wrote nothing. */
  while (gfx_emit_fill_rect(&w, 0, 0, 1, 1, 0xFFFF) == GFX_OP_OK) {
    /* keep going */
  }
  CHECK(w.dropped > 0, "a full arena records the drop");
  CHECK(gfx_op_frame_len(&w) <= sizeof(tiny),
        "the writer never commits past its arena");
  after_first = gfx_op_frame_len(&w);
  CHECK(gfx_emit_fill_rect(&w, 0, 0, 1, 1, 0xFFFF) == GFX_OP_FULL,
        "a rejected op reports FULL");
  CHECK(gfx_op_frame_len(&w) == after_first,
        "a rejected op leaves the length unchanged — no half op, ever");
  CHECK(gfx_op_end(&w) == GFX_OP_FULL,
        "a full arena cannot close a frame either");
  CHECK(gfx_op_end(&w) == GFX_OP_FULL, "and stays open after a failed close");

  /* A NULL blob with a nonzero length is an argument error, not a read. */
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 0U) == GFX_OP_OK,
        "frame opens for the blob cases");
  CHECK(gfx_emit_text_run(&w, 0, 0, 0, 1, 0xFFFF, 0, 0U, 255U, 4U, NULL) ==
            GFX_OP_BAD_ARG,
        "a NULL text_run blob with n 4 is BAD_ARG");
  CHECK(gfx_emit_text_run(&w, 0, 0, 0, 1, 0xFFFF, 0, 0U, 255U, 0U, NULL) ==
            GFX_OP_OK,
        "an empty text_run blob is legal");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "frame closes after the blob cases");
  len_via_helper = gfx_op_frame_len(&w);
  CHECK(len_via_helper == GFX_WIRE_HEADER_BYTES + 14U + 3U,
        "header + text_run(1+13) + END_FRAME(1+2) is the whole frame: wire v4's "
        "one text op is the retired text_angle's 11 bytes plus align/slot/n");
}

/* ---- 7. CRC and wire colour -------------------------------------------- */

static void test_primitives(void) {
  static const uint8_t check[] = "123456789";
  uint32_t v;

  CHECK(gfx_crc16(check, 9U) == 0x29B1U,
        "CRC-16/CCITT-FALSE known-answer 0x29B1 (ops.json wire.encoding)");
  CHECK(gfx_crc16(check, 0U) == 0xFFFFU, "the empty CRC is the init value");

  for (v = 0U; v <= 0xFFFFU; ++v) {
    uint16_t word = (uint16_t)v;
    if (gfx_rgb565_from_rgba(gfx_rgb565_to_rgba(word)) != word) {
      CHECK(0, "RGB565 survives wire -> rgba -> wire for every word");
      break;
    }
  }
  CHECK(gfx_rgb565_to_rgba(0x0000U).r == 0U, "565 black is 0");
  CHECK(gfx_rgb565_to_rgba(0xFFFFU).r == 255U, "565 white is 255");
  CHECK(gfx_rgb565_to_rgba(0xFFFFU).a == 255U,
        "a wire colour is opaque: the wire carries no alpha");
}

/* ---- 8. the committed conformance vector ------------------------------- */

static int hex_digit(char ch) {
  if (ch >= '0' && ch <= '9') {
    return ch - '0';
  }
  if (ch >= 'a' && ch <= 'f') {
    return ch - 'a' + 10;
  }
  if (ch >= 'A' && ch <= 'F') {
    return ch - 'A' + 10;
  }
  return -1;
}

/* Parse `2a 2b 2c` text, with `#` line comments ignored. */
static size_t parse_hex(const char *text, uint8_t *out, size_t cap) {
  const char *p = text;
  size_t n = 0U;
  int hi = -1;

  while (*p != '\0') {
    int digit;
    if (*p == '#') {
      while (*p != '\0' && *p != '\n') {
        ++p;
      }
      continue;
    }
    digit = hex_digit(*p);
    ++p;
    if (digit < 0) {
      continue;
    }
    if (hi < 0) {
      hi = digit;
    } else {
      if (n < cap) {
        out[n++] = (uint8_t)((hi << 4) | digit);
      }
      hi = -1;
    }
  }
  return n;
}

static void frame_to_text(const uint8_t *bytes, size_t len, char *out,
                          size_t cap) {
  size_t i;
  size_t k = 0U;

  out[0] = '\0';
  for (i = 0U; i < len; ++i) {
    int wrote;
    const char *sep = ((i % 16U) == 15U || i + 1U == len) ? "\n" : " ";
    wrote = snprintf(out + k, cap - k, "%02x%s", bytes[i], sep);
    if (wrote < 0) {
      return;
    }
    k += (size_t)wrote;
    if (k >= cap) {
      return;
    }
  }
}

static void test_vector(int emit, int which) {
  static char text[8192];
  static uint8_t wanted[FRAME_CAP];
  const char *path = (which != 0) ? GYRFALCON_VECTOR_CORE_PATH : GYRFALCON_VECTOR_PATH;
  size_t len = build_frame_kind(g_frame, FRAME_CAP, NULL, which == 0);
  size_t got;
  FILE *handle;

  CHECK(len != 0U, "canonical frame builds for the vector");
  if (len == 0U) {
    return;
  }
  frame_to_text(g_frame, len, text, sizeof(text));
  CHECK(strlen(text) > 0U, "the vector text renders");

  if (emit != 0) {
    handle = fopen(path, "w");
    CHECK(handle != NULL, "the vector file can be written");
    if (handle != NULL) {
      fprintf(handle,
              "# KDP v4 conformance vector — generated by `gyrfalcon-ops-tests"
              " --emit`.\n"
              "# Scene: %s.\n"
              "# Any host that emits KDP v4 must reproduce these bytes exactly.\n"
              "# Wire authority: ops/ops.json (v4), header 6 B, "
              "CRC-16/CCITT-FALSE.\n",
              (which != 0) ? "portable core scene (no cd_disc)"
                           : "full scene (every supported op)");
      fputs(text, handle);
      fclose(handle);
      printf("wrote %s (%zu bytes)\n", path, len);
    }
    return;
  }

  handle = fopen(path, "r");
  CHECK(handle != NULL,
        "the committed vector exists (regenerate with --emit / --emit-core)");
  if (handle == NULL) {
    return;
  }
  {
    static char raw[16384];
    size_t n = fread(raw, 1U, sizeof(raw) - 1U, handle);
    raw[n] = '\0';
    fclose(handle);
    got = parse_hex(raw, wanted, sizeof(wanted));
  }

  CHECK(got == len, "the committed vector is the same length as this build's");
  if (got == len) {
    CHECK(memcmp(wanted, g_frame, len) == 0,
          "the committed vector pins every byte of the frame — the wire did "
          "not move");
  }
}

int main(int argc, char **argv) {
  int emit = (argc > 1 && strcmp(argv[1], "--emit") == 0) ? 1 : 0;
  int emit_core = (argc > 1 && strcmp(argv[1], "--emit-core") == 0) ? 1 : 0;

  test_primitives();
  test_payload_layout();
  test_state_records();
  test_writer();
  test_classification();
  test_resource_wire_is_frozen();
  test_text_run_is_the_one_text_op();
  test_reason_is_name_plus_one_clause();
  test_identity();
  test_clip_scope();
  test_skip_is_reported();
  test_blend_mode_wire();
  test_rejections();
  test_vector(emit, 0);
  test_vector(emit_core, 1);

  return gate_finish("ops-stream");
}
