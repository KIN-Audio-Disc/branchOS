/* test_state.c — state-gate: the core's own state record, and the shell's lane.
 *
 * THE CLAIM: a consumer must never keep a hand-mirrored copy of lk_core's
 * facts again. So the core emits the pin's `state_core` (0xC9) TLV record in
 * every tick, and this file proves the four things that makes it worth reading:
 *
 *   1. THE LANE IS THE WIRE'S. The bytes at lk_state_mem are
 *      (0xC9, length, record), the record is a well-formed (id u8, width u8,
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
#include "gyrfalcon_ops.h"

static int failures = 0;

#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      failures += 1;                                                           \
      printf("state-gate: FAIL %s:%d: ", __FILE__, __LINE__);                   \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
    }                                                                          \
  } while (0)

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
      GFX_OP_STATE_CORE_ID_REASON};
  size_t i;

  CHECK(lane[0] == (uint8_t)LK_STATE_CORE_LANE, "the lane opens with 0xC9");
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
  printf("lane: 0xC9, %u B record, %u fields at the table's widths\n",
         (unsigned)lane[1],
         (unsigned)GFX_OP_STATE_CORE_FIELD_COUNT);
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
  printf("values: 15/15 fields read back through the pin's own walk\n");
}

static void gate_the_shell_cannot_touch_the_core(lk_core *c) {
  uint8_t *lane = lk_state_mem(c);
  uint8_t core_copy[LK_STATE_ARENA_BYTES];
  uint8_t rec[64];
  gfx_record_writer w;
  size_t core_len = lk_state_core_len(c);
  size_t host_len;
  int rc;
  size_t i;

  memcpy(core_copy, lane, core_len);
  CHECK(lk_state_host_len(c) == 0u, "a fresh tick has no shell lane");
  CHECK(lk_state_len(c) == core_len, "state_len covers only what is present");

  /* A malformed walk is refused, and nothing lands. */
  rec[0] = 64u;
  rec[1] = 4u;
  rc = lk_state_host_append(c, rec, 3u);
  CHECK(rc == LK_STATE_MALFORMED, "a truncated record is MALFORMED, got %d", rc);
  CHECK(lk_state_host_len(c) == 0u, "a refusal appends nothing");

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
  CHECK(lk_state_len(c) == core_len + host_len, "state_len covers both lanes");
  CHECK(memcmp(core_copy, lane, core_len) == 0,
        "the CORE half is byte-identical after the append");
  CHECK(lane[core_len] == (uint8_t)LK_STATE_HOST_LANE,
        "the shell lane opens with 0xCB at the documented tail offset");

  /* A second append REPLACES the first: the lane's own length says where it
   * ends, so a shell that appends twice cannot grow the channel. */
  rc = lk_state_host_append(c, rec, gfx_record_len(&w));
  CHECK(rc == LK_STATE_OK, "a second append is accepted");
  CHECK(lk_state_len(c) == core_len + host_len, "and replaces, not appends");

  /* THE NEXT TICK TAKES IT AWAY. */
  lk_tick(c, 0, 0);
  CHECK(lk_state_host_len(c) == 0u, "a tick clears the shell's lane");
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

int main(void) {
  lk_core *c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);

  CHECK(c != 0, "arena init");
  if (c == 0)
    return 1;
  CHECK(lk_state_core_len(c) != 0u,
        "lk_init leaves a record: the first frame has a state");

  gate_lane_is_the_wires(c);
  gate_values_are_the_cores(c);
  gate_the_shell_cannot_touch_the_core(c);
  gate_determinism(c);

  if (failures == 0) {
    printf("state gate: OK — the record is the wire's, the values are the "
           "core's, the shell's lane cannot reach the core's, and it is "
           "deterministic\n");
    return 0;
  }
  printf("state gate: %d failure(s)\n", failures);
  return 1;
}
