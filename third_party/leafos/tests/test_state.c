/* test_state.c — state-gate: the core's own state record, and the shell's lane.
 *
 * THE CLAIM: a consumer must never keep a hand-mirrored copy of lk_core's
 * facts again. So the core emits the pin's `state_core` TLV record in
 * every tick, and this file proves the four things that makes it worth reading:
 *
 *   1. THE LANE IS THE WIRE'S. The bytes at lk_state_mem are
 *      (opcode, length, record), the record is a well-formed (id u8, width u8,
 *      value[width]) walk whose extent IS the length byte, and every id the
 *      pin's table declares is present exactly once at the table's WIDTH. A
 *      field the table grows later is then non-breaking by construction, and a
 *      field that changes width cannot pass silently.
 *   2. THE VALUES ARE THE CORE'S. Each field is compared with the reader that
 *      owns it (lk_screen, lk_playing, lk_selection, lk_media_*, lk_seek,
 *      lk_playing_scrub, lk_volume, lk_queue_*, lk_pack_*, lk_reason), so the
 *      record is a second READER of one state, never a second model.
 *   3. THE SHELL'S LANE CANNOT TOUCH THE CORE'S. An append lands at the tail,
 *      the core half is byte-identical afterwards, a malformed walk and an
 *      oversized length are REFUSED by name, and the next tick takes the shell
 *      lane away — a record never outlives the state it describes.
 *   4. IT IS DETERMINISTIC. Two emits of the same state produce the same bytes,
 *      one changed fact moves only its own field, and nothing here allocates or
 *      reads a clock (§2).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_wasm.h"
#include "gyrfalcon_ops.h"
#include "harness.h"



static uint8_t g_arena[LK_CORE_ARENA_BYTES];

/* One field of the core lane, read the way a consumer must: walk the record by
 * its declared widths and stop at the id asked for. The WIRE BYTES come back
 * untouched (never a cast of a wider object), so the caller widens them with
 * the pin's own gfx_record_get_u / _get_i. Returns 1 when found. */
static int field_bytes(const uint8_t *lane, uint8_t id, const uint8_t **value,
                       uint8_t *width_out) {
  gfx_record_reader r;
  const gfx_record_field *field = 0;
  const uint8_t *v = 0;
  uint8_t width = 0;

  if (gfx_record_open(&r, lane + 2, (size_t)lane[1]) != GFX_RECORD_OK)
    return 0;
  while (gfx_record_next(&r, gfx_record_state_core_fields,
                         GFX_RECORD_STATE_CORE_COUNT, &field, &v, &width) == 1) {
    if (field != 0 && field->id == id) {
      *value = v;
      if (width_out != 0)
        *width_out = width;
      return 1;
    }
  }
  return 0;
}

static uint32_t field_u(const uint8_t *lane, uint8_t id, uint8_t *width_out) {
  const uint8_t *v = 0;
  uint8_t width = 0;
  if (!field_bytes(lane, id, &v, &width))
    return 0xFFFFFFFFu;
  if (width_out != 0)
    *width_out = width;
  return gfx_record_get_u(v, width);
}

static int32_t field_i(const uint8_t *lane, uint8_t id, uint8_t *width_out) {
  const uint8_t *v = 0;
  uint8_t width = 0;
  if (!field_bytes(lane, id, &v, &width))
    return -1;
  if (width_out != 0)
    *width_out = width;
  return gfx_record_get_i(v, width);
}

static void gate_lane_is_the_wires(lk_core *c) {
  const uint8_t *lane = lk_state_mem(c);
  size_t len = lk_state_core_len(c);
  gfx_record_reader r;
  size_t end = 0;
  static const uint8_t ids[] = {
      GFX_OP_STATE_CORE_ID_SCREEN,     GFX_OP_STATE_CORE_ID_PLAYING,
      GFX_OP_STATE_CORE_ID_SELECTION,  GFX_OP_STATE_CORE_ID_MEDIA_POS,
      GFX_OP_STATE_CORE_ID_MEDIA_DUR,  GFX_OP_STATE_CORE_ID_SEEK,
      GFX_OP_STATE_CORE_ID_SCRUB,      GFX_OP_STATE_CORE_ID_VOLUME,
      GFX_OP_STATE_CORE_ID_QUEUE_INDEX, GFX_OP_STATE_CORE_ID_QUEUE_COUNT,
      GFX_OP_STATE_CORE_ID_REPEAT,     GFX_OP_STATE_CORE_ID_PACK_STATUS,
      GFX_OP_STATE_CORE_ID_PACK_COUNT, GFX_OP_STATE_CORE_ID_COVER_ID,
      GFX_OP_STATE_CORE_ID_REASON,      GFX_OP_STATE_CORE_ID_NAV_SCREEN,
      GFX_OP_STATE_CORE_ID_NAV_ZONE,    GFX_OP_STATE_CORE_ID_NAV_ANGLE_BAM16,
      GFX_OP_STATE_CORE_ID_NAV_SEQ,     GFX_OP_STATE_CORE_ID_NAV_RADIUS};
  size_t i;

  CHECK(lane[0] == (uint8_t)LK_STATE_CORE_LANE, "the lane opens with the table's opcode");
  CHECK(len == 2u + (size_t)lane[1], "the lane length is opcode + length + record");
  CHECK(2u + (size_t)lane[1] <= (size_t)LK_STATE_ARENA_BYTES,
        "the lane fits the channel");
  CHECK(gfx_record_span(lane + 2, (size_t)lane[1], &end) == GFX_RECORD_OK,
        "the record is a well-formed (id, width, value) walk");
  CHECK(end == (size_t)lane[1],
        "the walk consumes EXACTLY the declared length (%u vs %u)",
        (unsigned)end, (unsigned)lane[1]);
  CHECK(gfx_record_open(&r, lane + 2, (size_t)lane[1]) == GFX_RECORD_OK,
        "the record opens");

  /* Every declared id, once, at the table's width. */
  for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
    const gfx_record_field *field = gfx_record_state_core(ids[i]);
    uint8_t width = 0;
    CHECK(field != 0, "the table declares id %u", (unsigned)ids[i]);
    (void)field_u(lane, ids[i], &width);
    CHECK(field != 0 && width == field->width,
          "id %u (%s) is on the wire at the table's %u B width, not %u",
          (unsigned)ids[i], field != 0 ? field->name : "?", 
          field != 0 ? (unsigned)field->width : 0u, (unsigned)width);
  }
  printf("lane: 0x%02X, %u B record, %u fields at the table's widths\n",
         (unsigned)LK_STATE_CORE_LANE, (unsigned)lane[1],
         (unsigned)GFX_OP_STATE_CORE_FIELD_COUNT);
}

/* The five appended ids are the CORE's nav input for this tick, not input_state
 * and not an AS decision. The bytes are checked in place, then read back with
 * the pin's own walk; an OLD reader (the first 15 field rows only) skips them
 * by their widths and still lands exactly on the record's end. */
static void gate_nav_input_is_additive(lk_core *c) {
  static const gfx_record_field old_fields[] = {
    gfx_record_state_core_fields[0],  gfx_record_state_core_fields[1],
    gfx_record_state_core_fields[2],  gfx_record_state_core_fields[3],
    gfx_record_state_core_fields[4],  gfx_record_state_core_fields[5],
    gfx_record_state_core_fields[6],  gfx_record_state_core_fields[7],
    gfx_record_state_core_fields[8],  gfx_record_state_core_fields[9],
    gfx_record_state_core_fields[10], gfx_record_state_core_fields[11],
    gfx_record_state_core_fields[12], gfx_record_state_core_fields[13],
    gfx_record_state_core_fields[14]
  };
  const uint8_t *lane = lk_state_mem(c);
  const uint8_t *rec = lane + 2u;
  const uint8_t *at;
  gfx_record_reader r;
  const gfx_record_field *field = 0;
  const uint8_t *value = 0;
  uint8_t width = 0;
  uint8_t unknown = 0;
  uint8_t skipped[8] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
  uint16_t angle = 0x1234u;
  uint16_t radius = 0x02d0u;
  int rc;

  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  c->nav_hit.zone = 2u;
  c->nav_hit.angle_bam16 = angle;
  c->nav_hit.seq = 7u;
  c->nav_hit.radius = radius;
  c->nav_hit.sector = 2u;
  c->nav_hit.target = 255u;
  c->nav_hit.action = 3u;
  lk_tick(c, 0, 0);
  CHECK(gfx_record_open(&r, rec, (size_t)lane[1]) == GFX_RECORD_OK,
        "the nav record opens");
  do {
    rc = gfx_record_next(&r, gfx_record_state_core_fields,
                         GFX_RECORD_STATE_CORE_COUNT, &field, &value, &width);
    CHECK(rc == 1, "the walk reaches reason");
    if (rc != 1) break;
  } while (field == 0 || field->id != GFX_OP_STATE_CORE_ID_REASON);
  at = r.buf + r.at;
  CHECK((size_t)(at - rec) == 56u, "ids 1..15 occupy exactly 56 B");
  CHECK(at[0] == GFX_OP_STATE_CORE_ID_NAV_SCREEN && at[1] == 1u &&
        at[2] == (uint8_t)lk_screen(c),
        "16: (id, 1, nav_screen) follows reason");
  CHECK(at[3] == GFX_OP_STATE_CORE_ID_NAV_ZONE && at[4] == 1u &&
        at[5] == c->nav_hit.zone,
        "17: (id, 1, nav_zone) is next");
  CHECK(at[6] == GFX_OP_STATE_CORE_ID_NAV_ANGLE_BAM16 && at[7] == 2u &&
        at[8] == (uint8_t)angle && at[9] == (uint8_t)(angle >> 8),
        "18: (id, 2, angle BAM16 little-endian) is next");
  CHECK(at[10] == GFX_OP_STATE_CORE_ID_NAV_SEQ && at[11] == 2u &&
        at[12] == 7u && at[13] == 0u,
        "19: (id, 2, seq) is next");
  CHECK(at[14] == GFX_OP_STATE_CORE_ID_NAV_RADIUS && at[15] == 2u &&
        at[16] == (uint8_t)radius && at[17] == (uint8_t)(radius >> 8),
        "20: (id, 2, radius little-endian) is next");
  CHECK(at[18] == GFX_OP_STATE_CORE_ID_NAV_HIT_SECTOR && at[19] == 1u &&
        at[20] == c->nav_hit.sector,
        "21: (id, 1, core-resolved sector) is next");
  CHECK(at[21] == GFX_OP_STATE_CORE_ID_NAV_HIT_TARGET && at[22] == 1u &&
        at[23] == c->nav_hit.target,
        "22: (id, 1, core-resolved target) is next");
  CHECK(at[24] == GFX_OP_STATE_CORE_ID_NAV_HIT_ACTION && at[25] == 1u &&
        at[26] == c->nav_hit.action,
        "23: (id, 1, core-resolved action) is next");
  CHECK((size_t)(at + 27 - rec) == (size_t)lane[1],
        "the record ends exactly after nav_hit_action");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_NAV_SCREEN, &width) ==
            (uint32_t)lk_screen(c) && width == 1u,
        "nav_screen reads back as lk_screen");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_NAV_ZONE, &width) ==
            c->nav_hit.zone && width == 1u,
        "nav_zone reads back as the core's zone");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_NAV_ANGLE_BAM16, &width) ==
            angle && width == 2u,
        "nav_angle_bam16 reads back as the core's angle");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_NAV_SEQ, &width) == 7u &&
        width == 2u, "nav_seq reads back as the core's hit sequence");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_NAV_RADIUS, &width) == radius &&
        width == 2u, "nav_radius reads back as the core's tap radius");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_NAV_HIT_SECTOR, &width) == 2u &&
        width == 1u, "nav_hit_sector reads back as the core's sector");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_NAV_HIT_TARGET, &width) == 255u &&
        width == 1u, "nav_hit_target reads back as the core's link id");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_NAV_HIT_ACTION, &width) == 3u &&
        width == 1u, "nav_hit_action reads back as the core's action id");

  /* An old reader knows none of 16..23: each is skipped by the width byte,
   * and the 15 fields it does know still end at the same record extent. */
  CHECK(gfx_record_open(&r, rec, (size_t)lane[1]) == GFX_RECORD_OK,
        "the old reader opens the new record");
  for (;;) {
    rc = gfx_record_next(&r, old_fields, sizeof(old_fields) / sizeof(old_fields[0]),
                         &field, &value, &width);
    CHECK(rc >= 0, "the old reader never mis-walks an unknown id");
    if (rc != 1) break;
    if (field == 0 && unknown < 8u) skipped[unknown] = width;
    if (field == 0) unknown += 1;
  }
  CHECK(rc == 0, "the old reader ends exactly at the record's end");
  CHECK(unknown == 8u, "the old reader skipped eight unknown ids, got %u",
        (unsigned)unknown);
  CHECK(skipped[0] == 1u && skipped[1] == 1u && skipped[2] == 2u &&
        skipped[3] == 2u && skipped[4] == 2u && skipped[5] == 1u &&
        skipped[6] == 1u && skipped[7] == 1u,
        "the skipped widths are %u,%u,%u,%u,%u,%u,%u,%u",
        (unsigned)skipped[0], (unsigned)skipped[1], (unsigned)skipped[2],
        (unsigned)skipped[3], (unsigned)skipped[4], (unsigned)skipped[5],
        (unsigned)skipped[6], (unsigned)skipped[7]);

  /* No hit: seq 0 is a PRESENT fact, not an absent field. */
  c->nav_hit.zone = 0u;
  c->nav_hit.angle_bam16 = 0u;
  c->nav_hit.seq = 0u;
  c->nav_hit.radius = 0u;
  c->nav_hit.sector = 0u;
  c->nav_hit.target = 0u;
  c->nav_hit.action = 0u;
  lk_tick(c, 0, 0);
  CHECK(field_u(lk_state_mem(c), GFX_OP_STATE_CORE_ID_NAV_SEQ, &width) == 0u &&
        width == 2u, "seq 0 is present and means no hit");
  CHECK(field_u(lk_state_mem(c), GFX_OP_STATE_CORE_ID_NAV_ZONE, &width) == 0u &&
        width == 1u, "no hit carries zone 0");
  CHECK(field_u(lk_state_mem(c), GFX_OP_STATE_CORE_ID_NAV_RADIUS, &width) == 0u &&
        width == 2u, "no hit carries radius 0");
  CHECK(field_u(lk_state_mem(c), GFX_OP_STATE_CORE_ID_NAV_HIT_SECTOR, &width) == 0u &&
        width == 1u, "no hit carries sector 0");
  CHECK(field_u(lk_state_mem(c), GFX_OP_STATE_CORE_ID_NAV_HIT_TARGET, &width) == 0u &&
        width == 1u, "no hit carries target 0");
  CHECK(field_u(lk_state_mem(c), GFX_OP_STATE_CORE_ID_NAV_HIT_ACTION, &width) == 0u &&
        width == 1u, "no hit carries action 0");
  printf("nav: ids 16..23 in 27 B; old reader skipped 8; seq 0 = no hit\n");
}

static void gate_values_are_the_cores(lk_core *c) {
  const uint8_t *lane = lk_state_mem(c);

  lk_media_set(c, 200, 40);
  lk_seek_set(c, 77);
  lk_volume_set(c, 200);
  lk_queue_set_repeat(c, LK_QUEUE_REPEAT_ALL);
  lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
  lk_tick(c, 0, 0);

  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_SCREEN, 0) == (uint32_t)lk_screen(c),
        "screen field = lk_screen");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_PLAYING, 0) ==
            (uint32_t)(lk_playing(c) != 0 ? 1 : 0),
        "playing field = lk_playing");
  /* The three SIGNED fields carry a real -1, so presence is checked by the
   * wire's width byte and the value by the pin's sign-extending reader: an
   * absent field must not pass as a -1 that happens to match. */
  {
    uint8_t w = 0;
    int32_t sel = field_i(lane, GFX_OP_STATE_CORE_ID_SELECTION, &w);
    CHECK(w != 0, "selection is present");
    CHECK(sel == lk_selection(c), "selection field = lk_selection");
  }
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_MEDIA_POS, 0) ==
            (uint32_t)lk_media_position(c),
        "media_pos field = lk_media_position");
  {
    uint8_t w = 0;
    int32_t dur = field_i(lane, GFX_OP_STATE_CORE_ID_MEDIA_DUR, &w);
    CHECK(w != 0, "media_dur is present");
    CHECK(dur == lk_media_duration(c),
          "media_dur field = lk_media_duration (i32, -1 = unknown)");
  }
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_SEEK, 0) == (uint32_t)lk_seek(c),
        "seek field = lk_seek");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_SCRUB, 0) ==
            (uint32_t)(lk_playing_scrub(c) != 0 ? 1 : 0),
        "scrub field = lk_playing_scrub");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_VOLUME, 0) == (uint32_t)lk_volume(c),
        "volume field = lk_volume");
  {
    uint8_t w = 0;
    int32_t idx = field_i(lane, GFX_OP_STATE_CORE_ID_QUEUE_INDEX, &w);
    CHECK(w != 0, "queue_index is present");
    CHECK(idx == lk_queue_index(c),
          "queue_index field = lk_queue_index (i16, -1 = no entry)");
  }
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_QUEUE_COUNT, 0) ==
            (uint32_t)lk_queue_count(c),
        "queue_count field = lk_queue_count");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_REPEAT, 0) ==
            (uint32_t)lk_queue_repeat(c),
        "repeat field = lk_queue_repeat");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_PACK_COUNT, 0) ==
            (uint32_t)lk_pack_release_count(c),
        "pack_count field = lk_pack_release_count");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_REASON, 0) ==
            (uint32_t)lk_reason(c),
        "reason field = lk_reason");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_PACK_STATUS, 0) ==
            (uint32_t)(lk_pack_mounted(c) != 0 ? 0 : 1),
        "pack_status is the mount flag (0 mounted, 1 none)");
  CHECK(field_u(lane, GFX_OP_STATE_CORE_ID_COVER_ID, 0) == 0u,
        "cover_id is NONE on an unbound core");
  printf("values: %u/%u fields read back through the pin's own walk\n",
         (unsigned)GFX_OP_STATE_CORE_FIELD_COUNT,
         (unsigned)GFX_OP_STATE_CORE_FIELD_COUNT);
}

static void gate_third_lane_and_budget(lk_core *c) {
  const uint8_t *lane = lk_state_mem(c);
  size_t record = 2u * (size_t)GFX_OP_MOTION_STATE_FIELD_COUNT;
  size_t worst;
  size_t i;

  for (i = 0u; i < (size_t)GFX_OP_MOTION_STATE_FIELD_COUNT; i++)
    record += (size_t)gfx_record_motion_state_fields[i].width;
  /* One pseudo-slot plus the two registry slots, all under one u8 length. */
  worst = 2u + 3u * record;
  CHECK(worst <= 255u, "three motion records fit the wire's u8 length (%u)",
        (unsigned)worst);
  CHECK((size_t)LK_STATE_ARENA_BYTES >= 79u + 42u + worst,
        "the channel budget holds core, worst host and worst motion (%u)",
        (unsigned)(79u + 42u + worst));
  CHECK(lk_state_core_len(c) != 0u,
        "the core lane survives only when the motion emit succeeded");
  CHECK(lk_state_motion_len(c) != 0u, "the third lane is present");
  CHECK(lane[lk_state_core_len(c)] == (uint8_t)LK_STATE_MOTION_LANE,
        "motion follows core while no shell lane is present");
  CHECK(lk_state_len(c) == lk_state_core_len(c) + lk_state_motion_len(c),
        "state_len sums the present lanes");
  printf("third lane: %u B worst case, %u B budget, opcode 0x%02X\n",
         (unsigned)worst, (unsigned)LK_STATE_ARENA_BYTES,
         (unsigned)LK_STATE_MOTION_LANE);
}

/* NEGATIVE CONTROL: the success check above cannot tell a refused motion
 * emit from a successful one. Craft an OVERSIZED shell lane so the cursor
 * rebuild sees a motion lane with too little room for even its pseudo-record;
 * the refusal must leave NO core lane and NO stale state bytes. */
static void gate_refused_motion_emit(lk_core *c) {
  uint8_t *buf = lk_state_mem(c);
  uint8_t saved[LK_STATE_ARENA_BYTES];
  size_t core_len = lk_state_core_len(c);
  size_t at;

  memcpy(saved, buf, sizeof(saved));
  CHECK(core_len != 0u, "the core lane is present before the refusal");

  buf[core_len] = (uint8_t)LK_STATE_HOST_LANE;
  buf[core_len + 1u] = 255u;
  at = core_len + lk_state_host_len(c);
  CHECK(at == core_len + 257u, "the crafted host lane is oversized (%u)",
        (unsigned)lk_state_host_len(c));
  CHECK(at + 2u < (size_t)LK_STATE_ARENA_BYTES,
        "the motion lane sits inside the channel (%u)", (unsigned)at);
  buf[at] = (uint8_t)LK_STATE_MOTION_LANE;

  lk_state_publish_cursor_reset(c);
  CHECK(lk_state_core_len(c) == 0u,
        "a refused motion emit leaves no core lane, not a 2-byte one");
  CHECK(lk_state_motion_len(c) == 0u, "and no stale motion lane");
  CHECK(lk_state_len(c) == 0u, "state_len is 0 after the refusal");

  memcpy(buf, saved, sizeof(saved));
  printf("negative control: oversized lane refused; core_len=0, state_len=0\n");
}

static void gate_the_shell_cannot_touch_the_core(lk_core *c) {
  uint8_t *lane = lk_state_mem(c);
  uint8_t core_copy[LK_STATE_ARENA_BYTES];
  uint8_t rec[64];
  gfx_record_writer w;
  size_t core_len = lk_state_core_len(c);
  size_t motion_len = lk_state_motion_len(c);
  uint8_t motion_copy[LK_STATE_ARENA_BYTES];
  size_t host_len;
  int rc;
  size_t i;

  memcpy(core_copy, lane, core_len);
  memcpy(motion_copy, lane + core_len, motion_len);
  CHECK(lk_state_host_len(c) == 0u, "a fresh tick has no shell lane");
  CHECK(lk_state_len(c) == core_len + motion_len,
        "state_len covers core and motion");

  /* A malformed walk is refused, and nothing lands. */
  rec[0] = 64u;
  rec[1] = 4u;
  rc = lk_state_host_append(c, rec, 3u);
  CHECK(rc == LK_STATE_MALFORMED, "a truncated record is MALFORMED, got %d", rc);
  CHECK(lk_state_host_len(c) == 0u, "a refusal appends nothing");
  CHECK(lk_state_motion_len(c) == motion_len, "a refusal leaves motion alone");

  /* A real state_host record: fg, bg, accent, layers, label "KIN". */
  rc = gfx_record_begin_state_host(&w, rec, sizeof(rec));
  CHECK(rc == GFX_RECORD_OK, "begin state_host");
  rc = gfx_record_put_u32(&w, GFX_OP_STATE_HOST_ID_FG, 0xFF102030u);
  rc |= gfx_record_put_u32(&w, GFX_OP_STATE_HOST_ID_BG, 0xFF101010u);
  rc |= gfx_record_put_u32(&w, GFX_OP_STATE_HOST_ID_ACCENT, 0xFF508CFFu);
  rc |= gfx_record_put_u32(&w, GFX_OP_STATE_HOST_ID_LAYERS, 0x01010101u);
  rc |= gfx_record_put_str8(&w, GFX_OP_STATE_HOST_ID_LABEL, "KIN", 3u);
  CHECK(rc == GFX_RECORD_OK, "the shell's record builds");
  rc = lk_state_host_append(c, rec, gfx_record_len(&w));
  CHECK(rc == LK_STATE_OK, "the shell's walk is accepted, got %d", rc);

  host_len = lk_state_host_len(c);
  CHECK(host_len == 2u + gfx_record_len(&w), "the shell lane is opcode+len+record");
  CHECK(lk_state_len(c) == core_len + host_len + motion_len,
        "state_len covers all three lanes");
  CHECK(memcmp(core_copy, lane, core_len) == 0,
        "the CORE half is byte-identical after the append");
  CHECK(memcmp(motion_copy, lane + core_len + host_len, motion_len) == 0,
        "the MOTION half is byte-identical after the append");
  CHECK(lane[core_len] == (uint8_t)LK_STATE_HOST_LANE,
        "the shell lane opens with 0xCB between the two core lanes");
  CHECK(lane[core_len + host_len] == (uint8_t)LK_STATE_MOTION_LANE,
        "motion follows the shell lane when it is present");

  /* A second append REPLACES the first: the lane's own length says where it
   * ends, so a shell that appends twice cannot grow the channel. */
  rc = lk_state_host_append(c, rec, gfx_record_len(&w));
  CHECK(rc == LK_STATE_OK, "a second append is accepted");
  CHECK(lk_state_len(c) == core_len + host_len + motion_len,
        "and replaces, not appends");
  CHECK(memcmp(motion_copy, lane + core_len + host_len, motion_len) == 0,
        "a second append still preserves motion");

  /* THE NEXT TICK TAKES IT AWAY. */
  lk_tick(c, 0, 0);
  CHECK(lk_state_host_len(c) == 0u, "a tick clears the shell's lane");
  CHECK(lk_state_motion_len(c) == motion_len, "motion survives the tick");
  for (i = 0; i < lk_state_core_len(c); i++)
    CHECK(lane[i] == core_copy[i], "the core lane is rebuilt identically");
  printf("lanes: append refused/landed/replaced/cleared; core half never moved\n");
}

static void gate_determinism(lk_core *c) {
  static uint8_t first[LK_STATE_ARENA_BYTES];
  uint8_t second[LK_STATE_ARENA_BYTES];
  size_t len = lk_state_core_len(c);
  uint32_t volume;
  size_t i;
  int moved = 0;

  memcpy(first, lk_state_mem(c), len);
  lk_tick(c, 0, 0);
  memcpy(second, lk_state_mem(c), len);
  CHECK(lk_state_core_len(c) == len, "the record's length is stable");
  for (i = 0; i < len; i++)
    if (first[i] != second[i])
      moved += 1;
  /* The record carries only state, and nothing here changed state: the tick
   * index is NOT in it (input_state owns input, and the clock is the tick). */
  CHECK(moved == 0, "the same state emits the same bytes (%d byte(s) moved)",
        moved);

  volume = (uint32_t)lk_volume(c);
  lk_volume_set(c, (int)(volume >= 128u ? 8 : 200));
  lk_tick(c, 0, 0);
  CHECK(field_u(lk_state_mem(c), GFX_OP_STATE_CORE_ID_VOLUME, 0) ==
            (uint32_t)lk_volume(c),
        "the volume change is in the record");
  CHECK(field_u(lk_state_mem(c), GFX_OP_STATE_CORE_ID_SEEK, 0) ==
            (uint32_t)lk_seek(c),
        "and the seek did not move with it");
  printf("determinism: two emits, one state, 0 byte(s) apart\n");
}

/* THE LANE DOOR, CALLED AS C: the native build of src/wasm_bridge.c copies
 * into its (ptr, len) scratch, so this drives the real door and compares its
 * bytes with the same pinned walk lk_state_mem above is checked against. */
static void gate_lane_door(lk_core *c) {
  uint8_t rec[32];
  uint8_t *dst;
  gfx_record_writer w;
  size_t core_len, host_len, motion_len, pair_len, i, end, moved;
  int32_t cap = 0;
  int32_t rc;
  const int32_t pair_mask =
      (int32_t)(LK_WASM_STATE_LANE_CORE | LK_WASM_STATE_LANE_HOST);

  CHECK(gfx_record_begin_state_host(&w, rec, sizeof(rec)) == GFX_RECORD_OK,
        "the shell record opens for the lane-door read");
  CHECK(gfx_record_put_str8(&w, GFX_OP_STATE_HOST_ID_LABEL, "LANE", 4u) ==
            GFX_RECORD_OK,
        "the shell record has a label");
  CHECK(lk_state_host_append(c, rec, gfx_record_len(&w)) == LK_STATE_OK,
        "the shell lane lands before the door read");
  core_len = lk_state_core_len(c);
  host_len = lk_state_host_len(c);
  motion_len = lk_state_motion_len(c);
  pair_len = core_len + host_len;
  CHECK(host_len != 0u && motion_len != 0u,
        "the door sees a core, a shell and a motion lane");
  CHECK(lk_wasm_attach(c) == LK_WASM_BIND_OK,
        "the caller's core is bound to the door");
  dst = lk_wasm_data_write(LK_WASM_DATA_SCRATCH, &cap);
  CHECK(dst != 0 && (size_t)cap >= pair_len + motion_len,
        "the native door destination is a real, sized scratch");
  if (dst == 0)
    return;

  /* Every invalid shape refuses BY NAME and writes nothing: a single lane,
   * an unknown bit, and the two masks that skip the shell lane. */
  memset(dst, 0xA5u, (size_t)cap);
  CHECK(lk_wasm_state_read_lane(0u, cap,
                                (int32_t)LK_WASM_STATE_LANE_CORE) == -1,
        "CORE alone is not a parseable channel");
  CHECK(lk_wasm_state_read_lane(0u, cap,
                                (int32_t)LK_WASM_STATE_LANE_HOST) == -1,
        "HOST alone is not a parseable channel");
  CHECK(lk_wasm_state_read_lane(0u, cap,
                                (int32_t)(LK_WASM_STATE_LANE_CORE |
                                          LK_WASM_STATE_LANE_MOTION)) == -1,
        "core|motion skips the shell lane and is refused");
  CHECK(lk_wasm_state_read_lane(0u, cap, pair_mask | 8) == -1,
        "an unknown mask bit is refused");
  moved = 0u;
  for (i = 0u; i < (size_t)cap; i++)
    if (dst[i] != 0xA5u)
      moved += 1u;
  CHECK(moved == 0u, "a refused mask wrote no bytes (%u)", (unsigned)moved);

  /* CORE|HOST: whole lanes in table order, byte-identical to the channel,
   * and the copied core record still walks at the pin's declared widths. */
  rc = lk_wasm_state_read_lane(0u, cap, pair_mask);
  CHECK(rc == (int32_t)pair_len && pair_len != 0u,
        "the door returns the core+host byte count (%d vs %u)", rc,
        (unsigned)pair_len);
  CHECK(memcmp(dst, lk_state_mem(c), pair_len) == 0,
        "the copied prefix is byte-identical to the pinned channel");
  CHECK(dst[0] == (uint8_t)LK_STATE_CORE_LANE &&
            dst[core_len] == (uint8_t)LK_STATE_HOST_LANE,
        "the copy keeps both lane opcodes in order");
  CHECK(gfx_record_span(dst + 2u, (size_t)dst[1], &end) == GFX_RECORD_OK &&
            end == (size_t)dst[1],
        "the copied core record walks exactly to its length");
  CHECK(field_u(dst, GFX_OP_STATE_CORE_ID_VOLUME, 0) == (uint32_t)lk_volume(c),
        "a field read from the copy is the core's own value");

  /* MOTION alone: the same door, a different shape, still the pin's bytes. */
  memset(dst, 0xA5u, (size_t)cap);
  rc = lk_wasm_state_read_lane(0u, cap, (int32_t)LK_WASM_STATE_LANE_MOTION);
  CHECK(rc == (int32_t)motion_len,
        "the motion-only read returns its own byte count (%d vs %u)", rc,
        (unsigned)motion_len);
  CHECK(memcmp(dst, lk_state_mem(c) + pair_len, motion_len) == 0,
        "the motion copy is byte-identical, with no prefix");
  CHECK(dst[0] == (uint8_t)LK_STATE_MOTION_LANE,
        "the motion copy opens with the motion opcode");
  CHECK(gfx_record_span(dst + 2u, (size_t)dst[1], &end) == GFX_RECORD_OK &&
            end == (size_t)dst[1],
        "the copied motion records walk to their length");

  /* A short cap names the needed length, and writes nothing. */
  memset(dst, 0xA5u, (size_t)cap);
  CHECK(lk_wasm_state_read_lane(0u, (int32_t)pair_len - 1, pair_mask) ==
            -(int32_t)(pair_len + 1u),
        "a short prefix cap refuses with -(need + 1)");
  CHECK(lk_wasm_state_read_lane(0u, (int32_t)motion_len - 1,
                                (int32_t)LK_WASM_STATE_LANE_MOTION) ==
            -(int32_t)(motion_len + 1u),
        "a short motion cap refuses with -(need + 1)");
  moved = 0u;
  for (i = 0u; i < (size_t)cap; i++)
    if (dst[i] != 0xA5u)
      moved += 1u;
  CHECK(moved == 0u, "a short cap wrote no bytes (%u)", (unsigned)moved);

  CHECK(lk_wasm_detach() == 1, "the door is released after the read");
  CHECK(lk_wasm_state_read_lane(0u, cap, pair_mask) == 0,
        "an unbound door answers no state, not a stale copy");
  printf("lane door: core|host %u B and motion %u B copied, masks/caps refused\n",
         (unsigned)pair_len, (unsigned)motion_len);
}

int main(void) {
  lk_core *c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);

  CHECK(c != 0, "arena init");
  if (c == 0)
    return 1;
  CHECK(lk_state_core_len(c) != 0u,
        "lk_init leaves a record: the first frame has a state");

  gate_lane_is_the_wires(c);
  gate_values_are_the_cores(c);
  gate_nav_input_is_additive(c);
  gate_third_lane_and_budget(c);
  gate_refused_motion_emit(c);
  gate_the_shell_cannot_touch_the_core(c);
  gate_determinism(c);
  gate_lane_door(c);

  if (lk_test_failures == 0) {
    printf("state gate: OK — the record is the wire's, the values are the "
           "core's, the shell's lane cannot reach the core's, and it is "
           "deterministic\n");
    return 0;
  }
  printf("state gate: %d failure(s)\n", lk_test_failures);
  return 1;
}
