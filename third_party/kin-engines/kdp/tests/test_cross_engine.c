/* test_cross_engine.c — gate `cross-engine-byte-identity`.
 *
 * A flagged frame emitted by kdp is executed by the ONE rasteriser,
 * gyrfalcon's gfx_exec_frame_res, and compared with the same picture emitted
 * directly through gyrfalcon's writers/emitters and run by gfx_exec_frame.
 * Work buffer, cost record (including touched pixels), RGB222 pixels and both
 * frame hashes must agree byte for byte.
 *
 * The flagged frame deliberately carries ONLY fixed-walk core ops. That is a
 * legal flagged frame (ADR owner decision 3) and the one a flag-blind executor
 * can read without guessing: this engine does not change gyrfalcon's decoder
 * or a single pixel source. Length-prefixed extension walk/validation is
 * gated in frame-dialect, where it belongs.
 */
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"
#include "gyrfalcon_ops.h"
#include "gyrfalcon_res.h"
#include "kdp_frame.h"
#include "ops_wire.h"

#define FRAME_CAP 512

static int failures = 0;

#define CHECK(cond, msg)                                                      \
  do {                                                                        \
    if (!(cond)) {                                                            \
      printf("CHECK FAILED: %s [%s:%d]\n", (msg), __FILE__, __LINE__);        \
      failures++;                                                             \
    }                                                                         \
  } while (0)

static uint8_t g_kdp_frame[FRAME_CAP];
static uint8_t g_direct_frame[FRAME_CAP];
static size_t g_kdp_len;
static size_t g_direct_len;
static uint8_t g_work_kdp[LK_COLOR_WORK_BYTES];
static uint8_t g_work_direct[LK_COLOR_WORK_BYTES];
static uint8_t g_fb_kdp[LK_COLOR_FB_BYTES];
static uint8_t g_fb_direct[LK_COLOR_FB_BYTES];
static gfx_res_store g_res;
static int g_handed;

static void note_op(uint8_t opcode, const uint8_t *payload, size_t len,
                    void *ctx) {
  (void)opcode;
  (void)payload;
  (void)len;
  (void)ctx;
  g_handed++;
}

static void reset_canvas(lk_ccanvas *c, uint8_t *work, uint8_t *fb) {
  memset(work, 0, LK_COLOR_WORK_BYTES);
  memset(fb, 0, LK_COLOR_FB_BYTES);
  c_init(c, work, fb, LK_COLOR_W, LK_COLOR_H);
}

static void test_emit(void) {
  kdp_frame_writer kw;
  gfx_op_writer dw;
  uint8_t p[16];
  size_t klen;
  size_t dlen;
  size_t i;

  /* Same picture, two producers. kdp gets raw table payload bytes; the
   * length-prefix decision stays inside its writer. */
  CHECK(kdp_frame_begin(&kw, g_kdp_frame, sizeof(g_kdp_frame), 7U,
                        KDP_FLAG_EXTENSIONS) == KDP_FRAME_OK,
        "kdp begins a flagged frame");
  p[0] = 0x41U; /* clear colour 0x0841, little-endian on the wire */
  p[1] = 0x08U;
  CHECK(kdp_frame_append(&kw, (uint8_t)GFX_OP_CLEAR, p,
                         GFX_OP_CLEAR_PAYLOAD) == KDP_FRAME_OK,
        "kdp appends the clear op");
  gfxi_put_i16(p + GFX_OP_FILL_RECT_X_OFF, 20);
  gfxi_put_i16(p + GFX_OP_FILL_RECT_Y_OFF, 20);
  gfxi_put_u16(p + GFX_OP_FILL_RECT_W_OFF, 60U);
  gfxi_put_u16(p + GFX_OP_FILL_RECT_H_OFF, 50U);
  gfxi_put_u16(p + GFX_OP_FILL_RECT_COLOUR_OFF, 0xF800U);
  CHECK(kdp_frame_append(&kw, (uint8_t)GFX_OP_FILL_RECT, p,
                         GFX_OP_FILL_RECT_PAYLOAD) == KDP_FRAME_OK,
        "kdp appends the rect op");
  gfxi_put_i16(p + GFX_OP_CIRCLE_CX_OFF, 110);
  gfxi_put_i16(p + GFX_OP_CIRCLE_CY_OFF, 110);
  gfxi_put_u16(p + GFX_OP_CIRCLE_R_OFF, 40U);
  gfxi_put_u16(p + GFX_OP_CIRCLE_COLOUR_OFF, 0x07E0U);
  CHECK(kdp_frame_append(&kw, (uint8_t)GFX_OP_CIRCLE, p,
                         GFX_OP_CIRCLE_PAYLOAD) == KDP_FRAME_OK,
        "kdp appends the circle op");
  CHECK(kdp_frame_end(&kw) == KDP_FRAME_OK, "kdp closes the frame");
  klen = kdp_frame_len(&kw);

  CHECK(gfx_op_begin(&dw, g_direct_frame, sizeof(g_direct_frame), 7U) ==
            GFX_OP_OK,
        "gyrfalcon begins the same frame");
  CHECK(gfx_emit_clear(&dw, 0x0841U) == GFX_OP_OK &&
        gfx_emit_fill_rect(&dw, 20, 20, 60, 50, 0xF800U) == GFX_OP_OK &&
        gfx_emit_circle(&dw, 110, 110, 40, 0x07E0U) == GFX_OP_OK,
        "the direct emitters append the same three ops");
  CHECK(gfx_op_end(&dw) == GFX_OP_OK, "gyrfalcon closes the frame");
  dlen = gfx_op_frame_len(&dw);

  g_kdp_len = klen;
  g_direct_len = dlen;
  CHECK(klen == dlen && klen > (size_t)KDP_FRAME_MIN_BYTES,
        "flagged and direct frames have the same length");
  if (klen != dlen || klen <= (size_t)KDP_FRAME_MIN_BYTES) {
    return;
  }
  CHECK(g_kdp_frame[KDP_HDR_FLAGS] == (uint8_t)KDP_FLAG_EXTENSIONS &&
        g_direct_frame[KDP_HDR_FLAGS] == 0U,
        "only the kdp frame carries the dialect flag");
  for (i = 0U; i < dlen; ++i) {
    if (i == (size_t)KDP_HDR_FLAGS) {
      continue;
    }
    CHECK(g_kdp_frame[i] == g_direct_frame[i],
          "flags bit 0 is the ONLY byte difference between the two frames");
    if (g_kdp_frame[i] != g_direct_frame[i]) {
      printf("  first byte difference at %zu: %02x vs %02x\n", i,
             g_kdp_frame[i], g_direct_frame[i]);
      break;
    }
  }
  CHECK(gfx_crc16(g_kdp_frame + KDP_WIRE_HEADER_BYTES,
                  klen - (size_t)KDP_WIRE_HEADER_BYTES - 3U) ==
        kdp_crc16(g_kdp_frame + KDP_WIRE_HEADER_BYTES,
                  klen - (size_t)KDP_WIRE_HEADER_BYTES - 3U),
        "both implementations compute the same CRC over the shared payload");
}

static void test_execute(void) {
  lk_ccanvas via_kdp;
  lk_ccanvas direct;
  gfx_exec_result kdp_result;
  gfx_exec_result direct_result;
  uint64_t kdp_work_hash;
  uint64_t direct_work_hash;
  uint64_t kdp_fb_hash;
  uint64_t direct_fb_hash;
  kdp_frame_result decoded;

  reset_canvas(&via_kdp, g_work_kdp, g_fb_kdp);
  reset_canvas(&direct, g_work_direct, g_fb_direct);
  gfx_res_init(&g_res);

  /* The two public executor forms; with no resource ops in the picture, the
   * caller-owned store cannot change a pixel. */
  kdp_result = gfx_exec_frame_res(&via_kdp, &g_res, g_kdp_frame, g_kdp_len);
  direct_result = gfx_exec_frame(&direct, g_direct_frame, g_direct_len);
  CHECK(kdp_result.status == GFX_EXEC_OK &&
        direct_result.status == GFX_EXEC_OK,
        "both frames execute cleanly");
  CHECK(kdp_result.ops_seen == 3 && kdp_result.ops_drawn == 3 &&
        kdp_result.ops_skipped == 0 &&
        direct_result.ops_seen == 3 && direct_result.ops_drawn == 3 &&
        direct_result.ops_skipped == 0,
        "the same three core ops are seen and drawn by both paths");
  CHECK(direct_result.stats.touched_pixels > 1000,
        "the picture actually marks pixels, so the comparison is meaningful");

  CHECK(kdp_result.stats.gfx_ops == direct_result.stats.gfx_ops &&
        kdp_result.stats.touched_pixels == direct_result.stats.touched_pixels &&
        kdp_result.stats.dirty_lines == direct_result.stats.dirty_lines &&
        kdp_result.stats.panel_bytes == direct_result.stats.panel_bytes,
        "gfx_stats, including touched pixels, are byte-identical");
  CHECK(memcmp(g_work_kdp, g_work_direct, LK_COLOR_WORK_BYTES) == 0,
        "the whole RGB888 work buffer is byte-identical");

  c_quantize_frame(&via_kdp, 0);
  c_quantize_frame(&direct, 0);
  CHECK(memcmp(g_fb_kdp, g_fb_direct, LK_COLOR_FB_BYTES) == 0,
        "every touched pixel of the RGB222 panel frame is identical");

  kdp_work_hash = gfx_hash_frame(g_work_kdp, LK_COLOR_WORK_BYTES);
  direct_work_hash = gfx_hash_frame(g_work_direct, LK_COLOR_WORK_BYTES);
  kdp_fb_hash = gfx_hash_frame(g_fb_kdp, LK_COLOR_FB_BYTES);
  direct_fb_hash = gfx_hash_frame(g_fb_direct, LK_COLOR_FB_BYTES);
  CHECK(kdp_work_hash == direct_work_hash,
        "the work-buffer frame hashes match");
  CHECK(kdp_fb_hash == direct_fb_hash,
        "the packed-frame hashes match");

  g_handed = 0;
  decoded = kdp_frame_decode(g_kdp_frame, g_kdp_len, note_op, NULL);
  CHECK(decoded.status == KDP_FRAME_OK &&
        decoded.flags == KDP_FLAG_EXTENSIONS &&
        decoded.ext_ops == 0 && decoded.ops_skipped == 0 &&
        decoded.ops_seen == 3 && g_handed == 3,
        "kdp's flag-aware decoder accepts the same flagged core-only frame");
  CHECK(strcmp(kdp_frame_flag_blind(g_kdp_frame, g_kdp_len),
               "KDP_FLAG_BLIND_REFUSED_FLAGGED_FRAME") == 0,
        "a flag-blind decoder refuses it by name, without reading its ops");
}

int main(void) {
  test_emit();
  if (g_kdp_len != g_direct_len || g_kdp_len == 0U) {
    return failures == 0 ? 1 : failures;
  }
  test_execute();
  if (failures != 0) {
    printf("FAILURES: %d (gate cross-engine-byte-identity)\n", failures);
    return 1;
  }
  printf("OK cross-engine-byte-identity\n");
  return 0;
}
