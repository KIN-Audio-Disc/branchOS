/* playback.c — the transport's state machine (leafos_core.h "PLAYING's
 * transport queue", leafos_user.h "the per-tick observer").
 *
 * The states are four facts and no enum: the `playing` byte, the queue cursor,
 * the media timeline (duration + position, from which the seek follows) and
 * the scrub window. What a gesture DOES to them is decided here; which gesture
 * reaches which verb is src/input.c's business.
 */
#include "playback.h"

#include <limits.h>

#include "leafos_math.h" /* lk_clamp */

/* ── the transport flag ──────────────────────────────────────────────────── */

void lk_pb_toggle(lk_core *c) {
  if (c == 0)
    return;
  c->playing = c->playing != 0 ? 0 : 1;
}

int lk_playing(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->playing;
}

/* ── the media timeline (the element is the authority) ──────────────────────
 *
 * The pack holds the two int16 fields in `media_pack` (high: duration, low:
 * position). 0xFFFF in the high half — and 0, the fresh-core value — means
 * UNKNOWN: a track the element has not measured has no total to print and no
 * normalised position to derive, so the seek is left alone and the total
 * renders as `--:--` (layers.c), never as `0:00`. Integer only: the rounding
 * is `+ dur/2`, the multiplies are int64 so a long track cannot overflow them,
 * and a position past a known duration clamps to it (an element that
 * overshoots the end still names this track). */
#define LK_MEDIA_UNKNOWN_RAW 0xFFFFu

static uint32_t media_dur_raw(const lk_core *c) {
  return ((uint32_t)c->media_pack >> 16) & 0xFFFFu;
}

void lk_pb_media_store(lk_core *c, uint32_t dur_raw, uint32_t pos_raw) {
  if (c == 0)
    return;
  c->media_pack =
      (int32_t)(((dur_raw & 0xFFFFu) << 16) | (pos_raw & 0xFFFFu));
}

int lk_media_duration(const lk_core *c) {
  uint32_t r;
  if (c == 0)
    return -1;
  r = media_dur_raw(c);
  if (r == 0u || r == (uint32_t)LK_MEDIA_UNKNOWN_RAW)
    return -1;
  return (int)r;
}

int lk_media_position(const lk_core *c) {
  int dur;
  uint32_t pos;
  if (c == 0)
    return 0;
  pos = (uint32_t)c->media_pack & 0xFFFFu;
  dur = lk_media_duration(c);
  if (dur >= 0 && (int)pos > dur)
    return dur;
  return (int)pos;
}

void lk_media_set(lk_core *c, int duration_s, int position_s) {
  uint32_t dur, pos;
  if (c == 0)
    return;
  /* A negative or zero duration is UNKNOWN, not zero: a gauge reporting
   * nonsense does not invent a timeline. Above the field, clamp like every
   * other host input — 65534 s is past the device's whole evening. */
  if (duration_s <= 0) {
    position_s = lk_clamp(position_s, 0, 65534);
    lk_pb_media_store(c, (uint32_t)LK_MEDIA_UNKNOWN_RAW, (uint32_t)position_s);
    return;
  }
  if (duration_s > 65534)
    duration_s = 65534;
  dur = (uint32_t)duration_s;
  position_s = lk_clamp(position_s, 0, duration_s);
  pos = (uint32_t)position_s;
  lk_pb_media_store(c, dur, pos);
  /* The normalised seek FOLLOWS the element, rounded and clamped, one writer.
   * The wheel writes the seek directly (lk_apply_param) and the position
   * follows it back through lk_pb_position_from_seek, so the two never fight:
   * each direction has one door. */
  {
    int64_t v = (int64_t)pos * (int64_t)LK_SEEK_MAX + (int64_t)dur / 2;
    c->seek =
        (uint8_t)lk_clamp((int32_t)(v / (int64_t)dur), 0, LK_SEEK_MAX);
  }
}

void lk_pb_retrack(lk_core *c) {
  if (c == 0)
    return;
  lk_pb_media_store(c, (uint32_t)LK_MEDIA_UNKNOWN_RAW, 0u);
  /* The seek restarts WITH the timeline, here and not at each entry path: a
   * caller that forgot would open the next track already scrubbed, and the
   * BROWSE entry paths were doing exactly that while the step path zeroed it.
   * A scrub the user made on the OLD track must not seek the new one. */
  c->seek = 0;
  c->seek_pending = 0u;
}

void lk_pb_position_from_seek(lk_core *c) {
  int dur;
  int64_t p;
  if (c == 0)
    return;
  dur = lk_media_duration(c);
  if (dur <= 0)
    return;
  p = (int64_t)(int)c->seek * (int64_t)dur + (int64_t)LK_SEEK_MAX / 2;
  lk_pb_media_store(c, (uint32_t)dur, (uint32_t)(p / (int64_t)LK_SEEK_MAX));
}

/* ── the scrub window ─────────────────────────────────────────────────────
 *
 * A FF/REWIND hold moves the seek and arms LK_PLAYING_SCRUB_TICKS, during
 * which the PLAYING centre shows the CD plate (src/cd.c counts it down, since
 * the face is the only surface that reads it). The position is NOT re-derived
 * here: the hold moves the number and the element answers on its next
 * lk_media_set, which is the direction that owns the elapsed time. */
void lk_pb_scrub(lk_core *c, int dir) {
  int step;
  if (c == 0)
    return;
  step = dir > 0 ? (int)LK_PLAYING_FF_STEP : -(int)LK_PLAYING_RW_STEP;
  c->seek = (uint8_t)lk_clamp((int)c->seek + step, 0, LK_SEEK_MAX);
  c->scrub_ticks = (uint16_t)LK_PLAYING_SCRUB_TICKS;
  lk_pb_seek_moved(c);
}

/* ── the pending scrub ────────────────────────────────────────────────────
 *
 * "The user moved the seek" is an EDGE, not a level, so it is armed by one
 * setter and answered ONCE by lk_seek_take, which clears as it answers. The
 * two doors that move the seek by a gesture (the wheel's branch in input.c
 * and lk_pb_scrub above) both come through here; the paths that move it on
 * the HOST's behalf (lk_seek_set, lk_media_set) and the reset on a track
 * change deliberately do not, because echoing a host's own write back to it
 * is a loop. */
void lk_pb_seek_moved(lk_core *c) {
  if (c == 0)
    return;
  c->seek_pending = 1u;
}

int lk_seek_take(lk_core *c) {
  if (c == 0 || c->seek_pending == 0u)
    return -1;
  c->seek_pending = 0u;
  return (int)c->seek;
}

int lk_playing_scrub(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->scrub_ticks > 0u ? 1 : 0;
}

/* ── the entry step (NEXT / PREV) ─────────────────────────────────────────
 *
 * The cursor moves in the QUEUE first — the current release's tracks, which
 * weaver orders — and only when the cursor CANNOT move does the RELEASE move
 * with it. That second step is what keeps NEXT/PREV musical on a singles
 * catalogue: every shipped release holds one track and repeat defaults to ALL,
 * so a queue-only NEXT would wrap onto the same entry forever and the verb
 * would be a dead control. Stepping the BROWSE cursor (the same two writes a
 * cell tap makes, so the medallion, the queue and the grid stay one fact)
 * loads the neighbour release's queue on the next tick; only the catalogue's
 * own ends refuse.
 *
 * An accepted step ALSO jumps slot 0 straight to zero through
 * `lk_motion_cursor_reset`: no curve, no tick of animation, one generation.
 *
 * NO `lk_record_unbind` HERE, and that is the point: the record name is
 * VALIDATED against the transport's current entry on every read
 * (leafos_user.h "WHICH record"), so moving the entry invalidates it. A list
 * of "paths that must remember to unbind" is the shape that once let a BROWSE
 * rotation — not a step at all — write a like onto the record the user left.
 */
int lk_pb_step(lk_core *c, int dir) {
  int rc;
  int32_t before_rel, before_trk;
  if (c == 0)
    return -1;
  if (lk_queue_count(c) <= 0) {
    lk_refuse(c, (int)LK_REASON_EMPTY_CRATE);
    return -1;
  }
  before_rel = lk_queue_release(c);
  before_trk = lk_queue_track(c);
  rc = dir > 0 ? lk_queue_next(c) : lk_queue_prev(c);
  if (rc == 0 && (lk_queue_release(c) != before_rel ||
                  lk_queue_track(c) != before_trk)) {
    lk_pb_retrack(c);
    lk_motion_cursor_reset(c);
    c->param_ticks = LK_PARAM_TICKS;
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
  /* The cursor went nowhere: a one-track release under REPEAT ALL (which wraps
   * onto the same entry), or repeat OFF at the edge (which parks). The verb
   * then walks the CATALOGUE, so the queue reload (lk_pack_tick, next tick),
   * the medallion and the grid cannot disagree about which release is
   * showing. */
  {
    int n = (int)c->reg.crate.count;
    int32_t cur = lk_browse_cursor(&c->browse);
    int32_t nxt = cur + (dir > 0 ? 1 : -1);
    if (n <= 0 || nxt < 0 || nxt >= (int32_t)n) {
      lk_refuse(c, (int)LK_REASON_QUEUE_END);
      return -1;
    }
    lk_browse_set(&c->browse, nxt);
    c->reg.crate.selected = (uint8_t)nxt;
    /* The new release's queue loads on the next tick; the timeline resets now
     * so no frame shows the old track's time under the new medallion. */
    lk_pb_retrack(c);
    lk_motion_cursor_reset(c);
    c->param_ticks = LK_PARAM_TICKS;
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
}

/* ── Albatross product binding (src/playback.h) ──────────────────────────
 *
 * This is the ONE conversion and projection seam. A host that compiled
 * noctilio passes its snapshot; nothing here ticks the authority or installs
 * a second identity. An unresolved pair, an unbound authority and an unknown
 * position each refuse by name instead of drawing a zero timestamp.
 */
int lk_alb_ms_to_s(int64_t ms) {
  if (ms < 0 || ms > (int64_t)INT_MAX * 1000)
    return -1;
  return (int)(ms / 1000);
}

int64_t lk_alb_s_to_ms(int seconds) {
  if (seconds < 0 || seconds > INT_MAX / 1000)
    return -1;
  return (int64_t)seconds * 1000;
}

int lk_alb_bind(lk_core *c, const lk_alb_facts_t *facts) {
  int duration_s, position_s;

  if (c == 0 || facts == 0)
    return LK_ALB_ARG_REFUSED;
  if (facts->status == LK_ALB_IDLE ||
      facts->status == LK_ALB_UNAVAILABLE || facts->has_track == 0u)
    return LK_ALB_NO_AUTHORITY;
  if (facts->release_id == 0u || facts->track_no == 0u)
    return LK_ALB_UNRESOLVED_PAIR;
  position_s = lk_alb_ms_to_s(facts->position_ms);
  if (position_s < 0)
    return LK_ALB_UNKNOWN_TIME;
  duration_s = lk_alb_ms_to_s(facts->duration_ms);
  lk_media_set(c, duration_s, position_s);
  return LK_ALB_OK;
}

int lk_alb_project_playing(lk_core *c, int status) {
  int want;

  if (c == 0)
    return LK_ALB_ARG_REFUSED;
  if (status == LK_ALB_PLAYING)
    want = 1;
  else if (status == LK_ALB_PAUSED)
    want = 0;
  else
    return LK_ALB_NO_AUTHORITY;
  if (lk_playing(c) != want)
    lk_pb_toggle(c);
  return want;
}

const char *lk_alb_refusal_name(int code) {
  switch (code) {
  case LK_ALB_OK:
    return "OK";
  case LK_ALB_UNRESOLVED_PAIR:
    return "UNRESOLVED_PAIR";
  case LK_ALB_NO_AUTHORITY:
    return "NO_AUTHORITY";
  case LK_ALB_UNKNOWN_TIME:
    return "UNKNOWN_TIME";
  case LK_ALB_ARG_REFUSED:
    return "ARG_REFUSED";
  default:
    return "";
  }
}
