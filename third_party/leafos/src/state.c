/* state.c — THE STATE CHANNEL: the core's records and the shell's lane.
 *
 * leafOS used to hand a consumer a 64-byte side buffer it parsed itself, so
 * every host that wanted "is it playing" kept a second, hand-mirrored copy of
 * lk_core's own facts. The pin grew better doors: `state_core`, `state_host`
 * and `motion_state` are TLV records, and an id plus its width is enough to
 * read one — a field appended later is skipped, not misread. This TU is the
 * ONE emitter, and the ONE reader of the three lanes a sketch sees.
 *
 * Everything here is arithmetic over lk_core's own readers: no field is
 * written, nothing is cached, nothing is allocated, nothing floats. The record
 * is rebuilt from scratch in every tick (tick.c), so a stale record cannot
 * outlive the state it describes.
 */
#include "leafos_core.h"

#include "gyrfalcon_ops.h" /* the generated gfx_record_* walk and field ids */

/* The state lane sits last in the arena tail but for the motion registry and
 * the stage, so `sizeof(lk_core)` does not move for it. This is the
 * end-to-end budget statement for the whole tail: the same sum src/sketch.c
 * and src/motion.c assert, plus this lane and the window after motion. */
#define LK_TAIL_USED_BYTES                                                    \
  ((((sizeof(lk_core) + 7u) & ~(size_t)7u)) +                                \
   (size_t)LK_COLOR_WORK_BYTES + (size_t)LK_COLOR_FB_BYTES +                  \
   (size_t)LK_MEDALLION_SMALL_BYTES + (size_t)LK_PACK_ARENA_BYTES +           \
   (size_t)LK_USER_ARENA_BYTES + (size_t)LK_SKETCH_ARENA_BYTES +              \
   (size_t)LK_STATE_ARENA_BYTES + (size_t)LK_MOTION_ARENA_BYTES)
_Static_assert(LK_TAIL_USED_BYTES + (size_t)LK_STAGE_ARENA_BYTES <=
                   (size_t)LK_CORE_ARENA_BYTES,
               "state: lk_core + work + fb + medallion snapshot + pack state "
               "+ user image + the sketch producer + the state channel + the "
               "motion registry + the stage windows fit LK_CORE_ARENA_BYTES");
/* The reservation is exact on every ABI; the used bytes are exact on the
 * 64-bit host (4,304-byte core), where wasm32 has 40 B more padding slack. */
_Static_assert(LK_CORE_ARENA_BYTES - (size_t)LK_STAGE_ARENA_BYTES == 307232u,
               "state: 307,712 - 480 leaves 307,232 B before staging");
#if UINTPTR_MAX > 0xffffffffu
_Static_assert(sizeof(lk_core) == 4304u,
               "state: the 64-bit host core stays 4,304 bytes");
_Static_assert(LK_TAIL_USED_BYTES == 307232u,
               "state: the host tail uses exactly 307,232 B before staging");
#endif

/* The three records' bytes are the pin's, so this file computes neither: the
 * writer refuses an id the table does not declare and a width that disagrees
 * with the field's type, and the sums below are the table's own worst cases. */
_Static_assert(GFX_OP_STATE_CORE_FIELD_COUNT == 23u,
               "state: the core record is the table's twenty-three fields");
_Static_assert(GFX_OP_STATE_HOST_FIELD_COUNT == 6u,
               "state: the host record is the table's six fields");
_Static_assert(GFX_OP_MOTION_STATE_FIELD_COUNT == 18u,
               "state: the motion record is the table's eighteen fields");

/* What the core can honestly say about the CENTRE's cover: nothing bound, a
 * host-bound source, or the mounted catalog's medallion snapshot (which wins,
 * exactly as the centre composer decides). This is a KIND, not the host's
 * RESOURCE handle: which image the shell bound is state_host's cover field
 * (id 69), and this core must not name a handle it never received. */
#define LK_STATE_COVER_NONE 0u
#define LK_STATE_COVER_BOUND 1u
#define LK_STATE_COVER_PACK 2u

static uint16_t state_cover_id(const lk_core *c) {
  if (lk_pack_medallion_ready(c) != 0)
    return (uint16_t)LK_STATE_COVER_PACK;
  if (c->cover_src != 0)
    return (uint16_t)LK_STATE_COVER_BOUND;
  return (uint16_t)LK_STATE_COVER_NONE;
}

/* A lane's bytes, or 0 when the bytes at `at` are not (opcode, length, record)
 * for `op`. The bound is the region, never a caller's guess, and a truncated
 * record reads as NO LANE rather than as a short one. */
static size_t lane_len(const uint8_t *buf, size_t at, size_t cap, uint8_t op) {
  if (buf == 0 || at + 2u > cap || buf[at] != op)
    return 0u;
  if (2u + (size_t)buf[at + 1u] > cap - at)
    return 0u;
  return 2u + (size_t)buf[at + 1u];
}

/* NO lane is the only honest answer to a lane that could not be built: a
 * length byte of 0 under the opcode would still read as a two-byte lane. */
static void state_clear(lk_core *c) {
  uint8_t *buf = lk_state_mem(c);
  size_t i;

  if (buf == 0)
    return;
  for (i = 0u; i < (size_t)LK_STATE_ARENA_BYTES; i++)
    buf[i] = 0u;
}

/* One motion record: the pin's eighteen ids at their table widths. The slot
 * id names the registry slot, or LK_MOTION_TRANSITION_SLOT on the pseudo-record;
 * the transition fields are the core's transition, repeated so the first
 * record a reader sees carries the honest readback whether a slot is active
 * or not. Generation and its target come from one registry pair, so every
 * record carries both on the command frame and on every later emit. */
static int put_motion(gfx_record_writer *w, const lk_motion_slot_view *v,
                      const lk_core *c, uint8_t mask, uint8_t slot) {
  int rc;

  rc = gfx_record_put_u8(w, GFX_OP_MOTION_STATE_ID_MOTION_SLOT, slot);
  rc |= gfx_record_put_u8(w, GFX_OP_MOTION_STATE_ID_MOTION_CURVE, v->curve);
  rc |= gfx_record_put_u8(w, GFX_OP_MOTION_STATE_ID_MOTION_ACTIVE_MASK, mask);
  rc |= gfx_record_put_u16(w, GFX_OP_MOTION_STATE_ID_MOTION_ELAPSED_TICKS,
                           v->elapsed_ticks);
  rc |= gfx_record_put_u16(w, GFX_OP_MOTION_STATE_ID_MOTION_DURATION_TICKS,
                           v->duration_ticks);
  rc |= gfx_record_put_i32(w, GFX_OP_MOTION_STATE_ID_MOTION_FROM_Q16,
                           v->from_q16);
  rc |= gfx_record_put_i32(w, GFX_OP_MOTION_STATE_ID_MOTION_TO_Q16, v->to_q16);
  rc |= gfx_record_put_i32(w, GFX_OP_MOTION_STATE_ID_MOTION_VALUE_Q16,
                           v->value_q16);
  rc |= gfx_record_put_i32(w, GFX_OP_MOTION_STATE_ID_MOTION_VELOCITY_Q16,
                           v->velocity_q16);
  rc |= gfx_record_put_i32(w, GFX_OP_MOTION_STATE_ID_MOTION_BOUNCE_Q16,
                           v->bounce_q16);
  rc |= gfx_record_put_u8(w, GFX_OP_MOTION_STATE_ID_MOTION_BRANCH, v->branch);
  rc |= gfx_record_put_u8(w, GFX_OP_MOTION_STATE_ID_TRANSITION_ACTIVE,
                          c->tr.active);
  rc |= gfx_record_put_u8(w, GFX_OP_MOTION_STATE_ID_TRANSITION_KIND,
                          c->tr.kind);
  rc |= gfx_record_put_u8(w, GFX_OP_MOTION_STATE_ID_TRANSITION_FROM,
                          c->tr.from);
  rc |= gfx_record_put_u8(w, GFX_OP_MOTION_STATE_ID_TRANSITION_TO, c->tr.to);
  rc |= gfx_record_put_i32(w, GFX_OP_MOTION_STATE_ID_TRANSITION_PROG_Q16,
                           c->tr.prog_q16);
  rc |= gfx_record_put_u16(
      w, GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_GENERATION,
      lk_motion_cursor_reset_generation(c));
  rc |= gfx_record_put_i32(
      w, GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16,
      lk_motion_cursor_reset_target(c));
  return rc;
}

/* The lane is a concatenation of walks, all under ONE opcode/length header:
 * one record per active slot, then the transition pseudo-slot. A reader that
 * knows only the first record still skips unknown ids by their own widths and
 * never mistakes the appended records for fields of the core lane. */
static size_t emit_motion_lane(lk_core *c, uint8_t *buf, size_t at, size_t cap) {
  gfx_record_writer w;
  lk_motion_slot_view v;
  uint8_t mask = lk_motion_active_mask(c);
  size_t total = 0u;
  uint8_t slot;

  if (at + 2u > cap)
    return 0u;
  for (slot = 0u; slot < (uint8_t)LK_MOTION_SLOTS; slot++) {
    if ((mask & (uint8_t)(1u << slot)) == 0u)
      continue;
    if (lk_motion_view(c, (int32_t)slot, &v) != 0)
      return 0u;
    if (gfx_record_begin_motion_state(&w, buf + at + 2u + total,
                                      cap - at - 2u - total) != GFX_RECORD_OK)
      return 0u;
    if (put_motion(&w, &v, c, mask, slot) != GFX_RECORD_OK)
      return 0u;
    total += gfx_record_len(&w);
    if (total > (size_t)GFX_WIRE_EXT_PAYLOAD_MAX)
      return 0u;
  }
  {
    lk_motion_slot_view pseudo = {0};
    pseudo.slot = (uint8_t)LK_MOTION_TRANSITION_SLOT;
    if (gfx_record_begin_motion_state(&w, buf + at + 2u + total,
                                      cap - at - 2u - total) != GFX_RECORD_OK)
      return 0u;
    if (put_motion(&w, &pseudo, c, mask, pseudo.slot) != GFX_RECORD_OK)
      return 0u;
    total += gfx_record_len(&w);
  }
  if (total == 0u || total > (size_t)GFX_WIRE_EXT_PAYLOAD_MAX)
    return 0u;
  buf[at] = (uint8_t)LK_STATE_MOTION_LANE;
  buf[at + 1u] = (uint8_t)total;
  return 2u + total;
}

void lk_state_emit(lk_core *c) {
  gfx_record_writer w;
  uint8_t *buf;
  int rc;

  if (c == 0)
    return;
  buf = lk_state_mem(c);
  if (buf == 0)
    return;
  /* The shell's lane is LAST TICK's until this clears it: a record that
   * describes no fact is worse than no record, so the region starts empty and
   * the shell re-appends after the tick it belongs to. */
  state_clear(c);
  buf[0] = (uint8_t)LK_STATE_CORE_LANE;
  buf[1] = 0u;
  if (gfx_record_begin_state_core(&w, buf + 2u,
                                  (size_t)LK_STATE_ARENA_BYTES - 2u) !=
      GFX_RECORD_OK)
    return;
  /* `|=` of the writer's returns: every refusal code is nonzero, so any
   * refused field leaves the whole lane ABSENT rather than half-written. */
  rc = gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_SCREEN,
                         (uint8_t)lk_screen(c));
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_PLAYING,
                          (uint8_t)(lk_playing(c) != 0 ? 1 : 0));
  rc |= gfx_record_put_i16(&w, GFX_OP_STATE_CORE_ID_SELECTION,
                           (int16_t)lk_selection(c));
  rc |= gfx_record_put_u32(&w, GFX_OP_STATE_CORE_ID_MEDIA_POS,
                           (uint32_t)lk_media_position(c));
  rc |= gfx_record_put_i32(&w, GFX_OP_STATE_CORE_ID_MEDIA_DUR,
                           (int32_t)lk_media_duration(c));
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_SEEK, (uint8_t)lk_seek(c));
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_SCRUB,
                          (uint8_t)(lk_playing_scrub(c) != 0 ? 1 : 0));
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_VOLUME,
                          (uint8_t)lk_volume(c));
  rc |= gfx_record_put_i16(&w, GFX_OP_STATE_CORE_ID_QUEUE_INDEX,
                           (int16_t)lk_queue_index(c));
  rc |= gfx_record_put_u16(&w, GFX_OP_STATE_CORE_ID_QUEUE_COUNT,
                           (uint16_t)lk_queue_count(c));
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_REPEAT,
                          (uint8_t)lk_queue_repeat(c));
  /* 0 = a catalog is mounted, 1 = none: the mount is the only pack fact the
   * core holds. The CODE of a refused mount belongs to whoever attempted it
   * (leafos_wasm.h lk_wasm_pack_status), and a second copy of it here would
   * be a status this TU never saw. */
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_PACK_STATUS,
                          (uint8_t)(lk_pack_mounted(c) != 0 ? 0 : 1));
  rc |= gfx_record_put_u16(&w, GFX_OP_STATE_CORE_ID_PACK_COUNT,
                           (uint16_t)lk_pack_release_count(c));
  rc |= gfx_record_put_u16(&w, GFX_OP_STATE_CORE_ID_COVER_ID,
                           state_cover_id(c));
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_REASON,
                          (uint8_t)lk_reason(c));
  /* ids 16..23 (pinned ops.json) carry the CORE's observed nav input for this
   * tick: lk_screen and c->nav_hit. Not raw input_state, not an AS decision;
   * seq 0 means no hit and radius 0 means no pointer geometry. ids 21..23 are
   * the CORE's resolved sector, target and action bytes from that same hit;
   * AS consumes them instead of resolving geometry a second time. */
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_NAV_SCREEN,
                          (uint8_t)lk_screen(c));
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_NAV_ZONE,
                          c->nav_hit.zone);
  rc |= gfx_record_put_u16(&w, GFX_OP_STATE_CORE_ID_NAV_ANGLE_BAM16,
                           c->nav_hit.angle_bam16);
  rc |= gfx_record_put_u16(&w, GFX_OP_STATE_CORE_ID_NAV_SEQ,
                           c->nav_hit.seq);
  rc |= gfx_record_put_u16(&w, GFX_OP_STATE_CORE_ID_NAV_RADIUS,
                           c->nav_hit.radius);
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_NAV_HIT_SECTOR,
                          c->nav_hit.sector);
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_NAV_HIT_TARGET,
                          c->nav_hit.target);
  rc |= gfx_record_put_u8(&w, GFX_OP_STATE_CORE_ID_NAV_HIT_ACTION,
                          c->nav_hit.action);
  if (rc != GFX_RECORD_OK)
    return;
  buf[1] = (uint8_t)gfx_record_len(&w);
  /* A motion lane that cannot be built is NOT a partial snapshot: refuse the
   * core lane too, so a reader sees no state rather than one lane of two. */
  if (emit_motion_lane(c, buf, lk_state_core_len(c),
                       (size_t)LK_STATE_ARENA_BYTES) == 0u) {
    state_clear(c);
    return;
  }
}

/* An accepted jump arrives between the tick's state emit and the draw. The
 * lane already exists; rebuild it through the same writers as a normal emit,
 * so its generation and target are one record write and the shell lane that
 * sits before it survives. A lane that is not there is not invented here. */
void lk_state_publish_cursor_reset(lk_core *c) {
  uint8_t *buf;
  size_t at;

  if (c == 0)
    return;
  buf = lk_state_mem(c);
  at = lk_state_core_len(c) + lk_state_host_len(c);
  if (buf == 0 || at == 0u || at + 2u > (size_t)LK_STATE_ARENA_BYTES ||
      buf[at] != (uint8_t)LK_STATE_MOTION_LANE)
    return;
  /* A rebuild that cannot fit is a REFUSAL, not a stale snapshot: clear the
   * channel so core_len and state_len both read 0, as on a fresh refused emit. */
  if (emit_motion_lane(c, buf, at, (size_t)LK_STATE_ARENA_BYTES) == 0u)
    state_clear(c);
}

size_t lk_state_core_len(const lk_core *c) {
  if (c == 0)
    return 0u;
  return lane_len(lk_state_mem((lk_core *)(void *)c), 0u,
                  (size_t)LK_STATE_ARENA_BYTES, (uint8_t)LK_STATE_CORE_LANE);
}

size_t lk_state_host_len(const lk_core *c) {
  size_t at;

  if (c == 0)
    return 0u;
  at = lk_state_core_len(c);
  if (at == 0u)
    return 0u;
  return lane_len(lk_state_mem((lk_core *)(void *)c), at,
                  (size_t)LK_STATE_ARENA_BYTES, (uint8_t)LK_STATE_HOST_LANE);
}

size_t lk_state_motion_len(const lk_core *c) {
  size_t at;

  if (c == 0)
    return 0u;
  at = lk_state_core_len(c);
  if (at == 0u)
    return 0u;
  at += lk_state_host_len(c);
  return lane_len(lk_state_mem((lk_core *)(void *)c), at,
                  (size_t)LK_STATE_ARENA_BYTES,
                  (uint8_t)LK_STATE_MOTION_LANE);
}

size_t lk_state_len(const lk_core *c) {
  size_t core_len = lk_state_core_len(c);

  if (core_len == 0u)
    return 0u;
  return core_len + lk_state_host_len(c) + lk_state_motion_len(c);
}

int lk_state_host_append(lk_core *c, const uint8_t *rec, size_t len) {
  uint8_t saved[LK_STATE_ARENA_BYTES];
  uint8_t *buf;
  size_t at;
  size_t host_len = 0u;
  size_t motion_len;
  size_t i;

  if (c == 0 || (rec == 0 && len != 0u))
    return LK_STATE_REFUSED;
  at = lk_state_core_len(c);
  buf = lk_state_mem(c);
  if (at == 0u || buf == 0)
    return LK_STATE_REFUSED;
  motion_len = lane_len(buf, at + lk_state_host_len(c),
                       (size_t)LK_STATE_ARENA_BYTES,
                       (uint8_t)LK_STATE_MOTION_LANE);
  if (len > (size_t)GFX_WIRE_EXT_PAYLOAD_MAX ||
      at + 2u + len + motion_len > (size_t)LK_STATE_ARENA_BYTES)
    return LK_STATE_FULL;
  /* The record must be a well-formed walk BEFORE a byte of it lands: the
   * sketch's reader trusts the length byte, so half a record there would be a
   * fact nobody wrote. */
  {
    size_t end = 0u;
    if (gfx_record_span(rec, len, &end) != GFX_RECORD_OK || end != len)
      return LK_STATE_MALFORMED;
  }
  /* The motion lane is core-owned: keep its bytes while the shell's lane is
   * written BETWEEN the two, so an append cannot erase a motion fact. */
  for (i = 0u; i < motion_len; i++)
    saved[i] = buf[at + lk_state_host_len(c) + i];
  for (i = 0u; i < len; i++)
    buf[at + 2u + i] = rec[i];
  buf[at] = (uint8_t)LK_STATE_HOST_LANE;
  buf[at + 1u] = (uint8_t)len;
  host_len = 2u + len;
  for (i = 0u; i < motion_len; i++)
    buf[at + host_len + i] = saved[i];
  return LK_STATE_OK;
}
