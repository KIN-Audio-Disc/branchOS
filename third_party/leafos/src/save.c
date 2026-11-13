/* save.c — registry blob SKETCH (KIN_SPEC §4 / O8).
 *
 * Layout (all multi-byte fields little-endian):
 *   magic "LK01" (4) | version u16 | payload len u32 | payload (32) | crc32 (4)
 * The crc covers magic through payload end. lk_load refuses (negative)
 * on bad magic, newer-than-known version, length mismatch, short input,
 * or crc mismatch — and never mutates the core on refusal. O8 stays
 * OPEN: the ≤4 KB budget is assumed, and this 46-byte sketch fits it.
 *
 * Payload map (32 bytes): tick u32 | prng u32 | screen u8 | prev u8 |
 * playing u8 | volume u8 | selection i16 | motion pos i32 | motion
 * smooth i32 | held u32 | browse cursor u8 | crate count u8 | zero pad
 * to 32. Byte 36 WAS crate.selected: in the kestrel cut BROWSE owns id 1
 * as the cursor grid and its selection IS the crate's, so the byte now
 * carries the browse cursor (clamped to u8) and crate.selected mirrors it
 * on every move and on load. The frame itself is never saved: it is
 * redrawn from state. */
#include "leafos_core.h"

static void put_u16(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
  p[2] = (uint8_t)((v >> 16) & 0xFFu);
  p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t get_u16(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t get_u32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static uint32_t crc_step(uint32_t crc, const uint8_t *buf, size_t n) {
  size_t i;
  int k;
  for (i = 0; i < n; i++) {
    crc ^= buf[i];
    for (k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return crc;
}

#define BLOB_HEAD 10u /* magic 4 + version 2 + len 4 */
#define BLOB_TOTAL (BLOB_HEAD + LK_SAVE_LEN + 4u)

size_t lk_save(const lk_core *c, void *out, size_t cap) {
  uint8_t *p;
  uint32_t crc;
  if (c == 0 || out == 0)
    return 0;
  if (cap < BLOB_TOTAL) {
    lk_refuse((lk_core *)c, (int)LK_REASON_BAD_SAVE);
    return 0;
  }
  p = (uint8_t *)out;
  p[0] = LK_SAVE_MAGIC0;
  p[1] = LK_SAVE_MAGIC1;
  p[2] = LK_SAVE_MAGIC2;
  p[3] = LK_SAVE_MAGIC3;
  put_u16(p + 4, LK_SAVE_VERSION);
  put_u32(p + 6, LK_SAVE_LEN);
  put_u32(p + 10, c->tick);
  put_u32(p + 14, c->prng);
  p[18] = c->screen;
  p[19] = c->prev_screen;
  p[20] = c->playing != 0 ? 1u : 0u;
  p[21] = (uint8_t)c->volume;
  put_u16(p + 22, (uint32_t)(c->selection & 0xFFFF));
  put_u32(p + 24, (uint32_t)c->reg.motion.pos_steps);
  put_u32(p + 28, (uint32_t)c->reg.motion.smooth_q16);
  put_u32(p + 32, c->held_ticks);
  /* The BROWSE cursor persists in place of crate.selected (same byte):
   * an unbounded virtual cursor clamps to the u8 wire, like every other
   * int32-on-a-narrow-wire seam in this tree. */
  {
    int32_t cur = lk_browse_cursor(&c->browse);
    if (cur < 0)
      cur = 0;
    if (cur > 255)
      cur = 255;
    p[36] = (uint8_t)cur;
  }
  p[37] = c->reg.crate.count;
  p[38] = 0;
  p[39] = 0;
  p[40] = 0;
  p[41] = 0;
  crc = crc_step(0xFFFFFFFFu, p, BLOB_HEAD + LK_SAVE_LEN);
  put_u32(p + BLOB_HEAD + LK_SAVE_LEN, crc ^ 0xFFFFFFFFu);
  return BLOB_TOTAL;
}

int lk_load(lk_core *c, const void *in, size_t len) {
  const uint8_t *p;
  uint32_t crc, want;
  if (c == 0 || in == 0)
    return -1;
  if (len != BLOB_TOTAL) {
    lk_refuse(c, (int)LK_REASON_BAD_BLOB);
    return -2;
  }
  p = (const uint8_t *)in;
  if (p[0] != LK_SAVE_MAGIC0 || p[1] != LK_SAVE_MAGIC1 ||
      p[2] != LK_SAVE_MAGIC2 || p[3] != LK_SAVE_MAGIC3) {
    lk_refuse(c, (int)LK_REASON_BAD_BLOB);
    return -3;
  }
  if (get_u16(p + 4) != LK_SAVE_VERSION) {
    /* A NEWER blob is the interesting case: the core must not guess at a layout
     * it was not built for, and the panel says so rather than failing blank. */
    lk_refuse(c, (int)LK_REASON_BAD_VERSION);
    return -4;
  }
  if (get_u32(p + 6) != LK_SAVE_LEN) {
    lk_refuse(c, (int)LK_REASON_BAD_BLOB);
    return -5;
  }
  crc = crc_step(0xFFFFFFFFu, p, BLOB_HEAD + LK_SAVE_LEN);
  want = get_u32(p + BLOB_HEAD + LK_SAVE_LEN);
  if ((crc ^ 0xFFFFFFFFu) != want) {
    lk_refuse(c, (int)LK_REASON_BAD_BLOB);
    return -6;
  }
  /* Commit only after every check passes (failure-atomic sketch). */
  c->tick = get_u32(p + 10);
  c->prng = get_u32(p + 14);
  c->screen = p[18];
  c->prev_screen = p[19];
  c->playing = p[20] != 0 ? 1 : 0;
  c->volume = (int)p[21];
  {
    uint32_t sel = get_u16(p + 22);
    c->selection = (int)(int16_t)sel;
  }
  c->reg.motion.pos_steps = (int32_t)get_u32(p + 24);
  c->reg.motion.smooth_q16 = (int32_t)get_u32(p + 28);
  c->held_ticks = get_u32(p + 32);
  /* Clamp the crate fields: a crafted blob could otherwise restore
   * count = 255 with only LK_CRATE_MAX (32) rows of storage. Byte 36 is
   * the browse cursor now (in place of crate.selected): crate.selected
   * mirrors it so the transport (next/prev/like) and the grid agree on
   * which row is current. */
  {
    uint8_t count = p[37];
    uint8_t sel = p[36];
    if (count > LK_CRATE_MAX)
      count = LK_CRATE_MAX;
    if (count > 0 && sel >= count)
      sel = 0;
    if (count == 0)
      sel = 0;
    c->reg.crate.count = count;
    c->reg.crate.selected = sel;
    lk_browse_set(&c->browse, (int32_t)sel);
  }
  if (c->screen >= c->reg.n_screens)
    c->screen = 0;
  c->tr.active = 0;
  c->tr.prog_q16 = LK_Q16_ONE;
  lk_draw(c);
  lk_cost_fill(c);
  return 0;
}
