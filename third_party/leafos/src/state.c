/* state.c — THE STATE CHANNEL: the record this core emits, and the shell's lane.
 *
 * leafOS used to hand a consumer a 64-byte side buffer it parsed itself, so
 * every host that wanted "is it playing" kept a second, hand-mirrored copy of
 * lk_core's own facts. The pin grew a better door: `state_core` and
 * `state_host` (0xCB) are TLV records, and an id plus its width is enough to
 * read one — a field appended later is skipped, not misread. This TU is the
 * ONE emitter, and the ONE reader of the two lanes a sketch sees.
 *
 * Everything here is arithmetic over lk_core's own readers: no field is
 * written, nothing is cached, nothing is allocated, nothing floats. The record
 * is rebuilt from scratch in every tick (tick.c), so a stale record cannot
 * outlive the state it describes.
 */
#include "leafos_core.h"

#include "gyrfalcon_ops.h" /* the generated gfx_record_* walk and field ids */

/* The state lane sits last in the arena tail, so `sizeof(lk_core)` does not
 * move for it. This is the end-to-end budget statement for that region: the
 * same sum src/sketch.c, src/pack.c and src/user.c assert, plus this lane. */
_Static_assert((((sizeof(lk_core) + 7u) & ~(size_t)7u)) +
                       (size_t)LK_COLOR_WORK_BYTES +
                       (size_t)LK_COLOR_FB_BYTES +
                       (size_t)LK_MEDALLION_SMALL_BYTES +
                       (size_t)LK_PACK_ARENA_BYTES +
                       (size_t)LK_USER_ARENA_BYTES +
                       (size_t)LK_SKETCH_ARENA_BYTES +
                       (size_t)LK_STATE_ARENA_BYTES <=
                   (size_t)LK_CORE_ARENA_BYTES,
               "state: lk_core + work + fb + medallion snapshot + pack state "
               "+ user image + the sketch producer + the state channel must "
               "fit LK_CORE_ARENA_BYTES");

/* The two records' bytes are the pin's, so this file computes neither: the
 * writer refuses an id the table does not declare and a width that disagrees
 * with the field's type, and the sum below is the table's own worst case. */
_Static_assert(GFX_OP_STATE_CORE_FIELD_COUNT == 20u,
               "state: the core record is the table's twenty fields");
_Static_assert(GFX_OP_STATE_HOST_FIELD_COUNT == 6u,
               "state: the host record is the table's six fields");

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

void lk_state_emit(lk_core *c) {
  gfx_record_writer w;
  uint8_t *buf;
  size_t i;
  int rc;

  if (c == 0)
    return;
  buf = lk_state_mem(c);
  if (buf == 0)
    return;
  /* The shell's lane is LAST TICK's until this clears it: a record that
   * describes no fact is worse than no record, so the region starts empty and
   * the shell re-appends after the tick it belongs to. */
  for (i = 0u; i < (size_t)LK_STATE_ARENA_BYTES; i++)
    buf[i] = 0u;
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
  /* ids 16..20 (pinned ops.json) carry the CORE's observed nav input for this
   * tick: lk_screen and c->nav_hit. Not raw input_state, not an AS decision;
   * seq 0 means no hit and radius 0 means no pointer geometry. AS classifies
   * the zone from the radius and its own generated boundaries. */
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
  if (rc != GFX_RECORD_OK)
    return;
  buf[1] = (uint8_t)gfx_record_len(&w);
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

size_t lk_state_len(const lk_core *c) {
  size_t core_len = lk_state_core_len(c);

  if (core_len == 0u)
    return 0u;
  return core_len + lk_state_host_len(c);
}

int lk_state_host_append(lk_core *c, const uint8_t *rec, size_t len) {
  uint8_t *buf;
  size_t at;
  size_t end = 0u;
  size_t i;

  if (c == 0 || (rec == 0 && len != 0u))
    return LK_STATE_REFUSED;
  at = lk_state_core_len(c);
  buf = lk_state_mem(c);
  if (at == 0u || buf == 0)
    return LK_STATE_REFUSED;
  if (len > (size_t)GFX_WIRE_EXT_PAYLOAD_MAX ||
      at + 2u + len > (size_t)LK_STATE_ARENA_BYTES)
    return LK_STATE_FULL;
  /* The record must be a well-formed walk BEFORE a byte of it lands: the
   * sketch's reader trusts the length byte, so half a record there would be a
   * fact nobody wrote. */
  if (gfx_record_span(rec, len, &end) != GFX_RECORD_OK || end != len)
    return LK_STATE_MALFORMED;
  for (i = 0u; i < len; i++)
    buf[at + 2u + i] = rec[i];
  buf[at] = (uint8_t)LK_STATE_HOST_LANE;
  buf[at + 1u] = (uint8_t)len;
  return LK_STATE_OK;
}
