/* user.c — the USER IMAGE: LIKED, playlists, history, and their persistence.
 *
 * The contract, the wire layout, the refusals and the session rule are in
 * include/leafos/leafos_user.h. This file is the implementation and the place
 * where the claims become compile-time facts:
 *
 *   the entry            6 B, and weaver's entry is the same 6 B
 *   a playlist           404 B: name 16 | count 2 | live 1 | pad 1 | 64 x 6
 *   a session            24 B: start 4 | end 4 | first 6 | last 6 | flags 1
 *   the image            head 10 + payload 4800 + crc 4 = 4814 B
 *   the state region     4,848 B, inside LK_USER_ARENA_BYTES, inside the arena
 *   the settings blob    LK_SAVE_LEN is 32 and not one user byte enters it
 *
 * INTEGER ONLY (AGENTS.md §2): no float, no heap, no RNG, and no clock read —
 * the epoch comes from a host through lk_time_set and from nowhere else.
 *
 * A PER-CORE STAGE WINDOW, NOT STATE. lk_user_load validates into this core's
 * 128 B slice of lk_stage_mem and commits field by field only after every
 * check passes, so a refusal writes not one byte of core state (the same
 * discipline weaver's weaver_load uses, and the same "a buffer, not state"
 * role src/pack.c's mount candidate plays). The compact ledger holds every
 * field that can refuse and the counts the commit needs; the CRC covers the
 * payload bytes the commit copies afterwards. It is a window, not a 4.8 KB
 * stack frame or a file-scope buffer, because the device's stack is the
 * smaller budget and two cores in one process must share no stage.
 */
#include "leafos_user.h"

#include "leafos_core.h"
#include "leafos_wire.h"

/* The transport's current entry (lk_queue_release / lk_queue_track), which the
 * record name is VALIDATED against on every read (leafos_user.h "WHICH
 * record"). The header only DECLARES those verbs — this is the pack
 * contract's read side, not pica: nothing here parses a catalog. */
#include "leafos_pack.h"

/* weaver — the ONE ordering concept for the transport (weaver/docs/FORMAT.md).
 * A playlist is a list of the same 6-byte entries a queue holds; playing one
 * is `weaver_append` in the playlist's order, so this file defines no order,
 * no cursor and no notion of "next". */
#include "weaver/weaver.h"

/* ── The claims, as compile-time facts ───────────────────────────────────── */

/* A playlist entry and a weaver entry are the same reference at the same size.
 * WEAVER_PIN (weaver.h) already pins weaver's side at 6; this pins ours
 * against it, so a pin that changes the entry size fails HERE rather than
 * producing a playlist whose tail a queue refuses. */
_Static_assert(sizeof(lk_user_entry_t) == 6u,
               "user: a playlist entry is 6 bytes");
_Static_assert(sizeof(lk_user_entry_t) == (size_t)WEAVER_ENTRY_BYTES,
               "user: a playlist entry is weaver's entry, byte for byte");
_Static_assert(sizeof(weaver_entry_t) == 6u,
               "user: weaver's entry is still 6 bytes (weaver/docs/FORMAT.md)");
/* Equal capacities: a playlist that could hold more entries than the queue can
 * play would have an unreachable tail. */
_Static_assert((int)LK_USER_PLAYLIST_MAX == (int)WEAVER_CAPACITY,
               "user: a playlist holds what a weaver queue can play (64)");

/* The in-core records against the wire's own arithmetic (leafos_user.h). */
_Static_assert(sizeof(lk_user_playlist_t) == (size_t)LK_USER_PLAYLIST_BYTES,
               "user: the core's playlist is the wire's 404 bytes");
_Static_assert(offsetof(lk_user_playlist_t, e) == 20u,
               "user: a playlist's entries start at 20 (name 16 + count 2 + "
               "live 1 + pad 1)");
_Static_assert(sizeof(lk_user_session_t) == (size_t)LK_USER_SESSION_BYTES,
               "user: the core's session is the wire's 24 bytes");
_Static_assert(sizeof(lk_user_state_t) == 4864u,
               "user: the state is 4,864 bytes and LK_USER_ARENA_BYTES does "
               "not grow");
_Static_assert(sizeof(lk_user_state_t) <= (size_t)LK_USER_ARENA_BYTES,
               "user: the state fits the region leafos_core.h budgets");

/* The parse ledger lives in the core's first stage window. 8 playlists x
 * (count, live), 64 session blank/untimed bits and the two history counts:
 * one byte per fact that a refusal can disagree about, never an image copy. */
typedef struct {
  uint16_t pl_count[LK_USER_PLAYLISTS];
  uint8_t pl_live[LK_USER_PLAYLISTS];
  uint8_t hist_blank[LK_USER_HISTORY_MAX / 8u];
  uint8_t hist_untimed[LK_USER_HISTORY_MAX / 8u];
  uint16_t hist_count;
  uint16_t hist_next;
} lk_user_stage_t;
_Static_assert(sizeof(lk_user_stage_t) <= (size_t)LK_USER_STAGE_BYTES,
               "user: the validation ledger fits this core's 128 B window");
_Static_assert(_Alignof(lk_user_stage_t) <= 8u,
               "user: the stage window is 8-aligned on every ABI");

/* THE END-TO-END ARENA ASSERT. state.c pins the whole tail and this is the
 * user half of it: every region, including the stage windows, must fit and no
 * budget may grow to make room for a parse ledger. */
_Static_assert((((sizeof(lk_core) + 7u) & ~(size_t)7u)) +
                       (size_t)LK_COLOR_WORK_BYTES +
                       (size_t)LK_COLOR_FB_BYTES +
                       (size_t)LK_MEDALLION_SMALL_BYTES +
                       (size_t)LK_PACK_ARENA_BYTES +
                       (size_t)LK_USER_ARENA_BYTES +
                       (size_t)LK_SKETCH_ARENA_BYTES +
                       (size_t)LK_STATE_ARENA_BYTES +
                       (size_t)LK_MOTION_ARENA_BYTES +
                       (size_t)LK_STAGE_ARENA_BYTES <=
                   (size_t)LK_CORE_ARENA_BYTES,
               "user: the whole tail, with the stage window, fits the arena");

/* The user image is a SECOND image. The 46-byte settings blob is frozen and
 * this file must never be the reason it moves: no like, no playlist and no
 * session is settings-shaped, so LK_SAVE_LEN stays 32 (46 with head + crc) and
 * this assert is the tripwire for the next person who reaches for it. */
_Static_assert(LK_SAVE_LEN == 32u,
               "user: the LK01 payload is still 32 B (46 with head + crc) — "
               "the user image never adds a byte to it");

/* The session gap in ticks is the 30-minute rule CONVERTED at the fixed tick
 * rate, never a number someone picked: 1800 s x 60 Hz = 108000 ticks. Change
 * the rule (seconds) or the tick rate and this fails rather than silently
 * changing how long a session lives. */
_Static_assert(LK_USER_SESSION_GAP_TICKS ==
                   (LK_USER_SESSION_GAP_S * (uint32_t)LK_TICK_HZ),
               "user: the session gap is 30 minutes x LK_TICK_HZ ticks");

#define LK_USER_U32_MAX 0xFFFFFFFFu
/* Entries begin at byte 20 of a playlist record (name 16 | count 2 | live 1 |
 * pad 1) — static-asserted against offsetof above. */
#define LK_USER_PL_ENTRIES_OFF 20u
/* Sessions begin at byte 8 of a session record (start 4 | end 4). */
#define LK_USER_HIST_ENTRIES_OFF 8u
#define LK_USER_HIST_FLAGS_OFF 20u

/* The session verbs are static and used by lk_time_set (the host clock's view of
 * the gap) before they are defined, so they are declared here once. */
static void user_advance(lk_core *c, lk_user_state_t *u, uint32_t release_id,
                         uint16_t track_no);
static void user_close(lk_user_state_t *u, uint32_t end_s);
/* The ring in AGE order (oldest first) — the one place that maps an index to a
 * slot, shared by lk_history_get and lk_user_save. */
static const lk_user_session_t *hist_age(const lk_user_state_t *u, uint32_t i);

/* ── small freestanding helpers (no libm, no builtin string calls) ───────── */

static void uz(uint8_t *p, size_t n) {
  size_t i;
  for (i = 0; i < n; i++)
    p[i] = 0u;
}

static void copy_bytes(uint8_t *dst, const uint8_t *src, size_t n) {
  size_t i;
  for (i = 0; i < n; i++)
    dst[i] = src[i];
}

static int bytes_equal(const uint8_t *a, const uint8_t *b, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (a[i] != b[i])
      return 0;
  }
  return 1;
}

/* One wire entry (6 B: release_id u32 LE, track_no u16 LE). It takes FIELDS
 * rather than a struct pointer because lk_user_entry_t is packed: an address of
 * a packed member is exactly the aliasing the wire format exists to avoid, and
 * a value copy cannot be misaligned. */
static void put_entry(uint8_t *p, uint32_t release_id, uint16_t track_no) {
  lk_wire_put_u32(p, release_id);
  lk_wire_put_u16(p + 4, (uint32_t)track_no);
}

/* ── the state's addresses ───────────────────────────────────────────────── */

static lk_user_state_t *US(lk_core *c) { return lk_user_state(c); }

static const lk_user_state_t *USC(const lk_core *c) {
  return (const lk_user_state_t *)(const void *)lk_user_state(
      (lk_core *)(void *)c);
}

/* ── status names: the one source of the words ───────────────────────────── */

const char *lk_user_status_name(int32_t status) {
  switch (status) {
  case LK_USER_OK:
    return "";
  case LK_USER_ERR_ARG:
    return "BAD ARGUMENT";
  case LK_USER_ERR_SMALL:
    return "BUFFER TOO SMALL";
  case LK_USER_ERR_FULL:
    return "NO ROOM";
  case LK_USER_ERR_RANGE:
    return "OUT OF RANGE";
  case LK_USER_ERR_DUP:
    return "NAME IN USE";
  case LK_USER_ERR_EMPTY:
    return "NO PLAYLIST";
  case LK_USER_ERR_MAGIC:
    return "NOT A USER IMAGE";
  case LK_USER_ERR_VERSION:
    return "IMAGE TOO NEW";
  case LK_USER_ERR_CRC:
    return "IMAGE CORRUPT";
  case LK_USER_ERR_LENGTH:
    return "IMAGE LENGTH";
  case LK_USER_ERR_STALE:
    return "CLOCK BACKWARDS";
  case LK_USER_ERR_NO_QUEUE:
    return "NO QUEUE";
  case LK_USER_ERR_NOMAP:
    return "NO CATALOG MAP";
  default:
    return "UNKNOWN USER STATUS";
  }
}

/* ── the host clock ──────────────────────────────────────────────────────── */

/* The epoch NOW, derived rather than assumed: the host's reading taken at tick
 * `time_tick`, advanced by the ticks the core has run since at the fixed rate
 * (AGENTS.md §2: the tick IS the clock, the host supplies the anchor). This is
 * why one lk_time_set is enough for a session that lasts a while, and why a
 * session's end is not `start + 1800`. Saturates: a clock past what a u32
 * carries is stored as the latest second it can hold, never wrapped. */
static uint32_t user_now_s(const lk_core *c, const lk_user_state_t *u) {
  uint32_t elapsed_s;
  uint64_t s;
  if (u->time_known == 0u)
    return 0u;
  elapsed_s = (uint32_t)(c->tick - u->time_tick) / (uint32_t)LK_TICK_HZ;
  s = (uint64_t)u->time_s + (uint64_t)elapsed_s;
  return s > (uint64_t)LK_USER_U32_MAX ? LK_USER_U32_MAX : (uint32_t)s;
}

int lk_time_known(const lk_core *c) {
  const lk_user_state_t *u = USC(c);
  if (u == 0)
    return 0;
  return u->time_known != 0u ? 1 : 0;
}

uint32_t lk_time_now(const lk_core *c) {
  const lk_user_state_t *u = USC(c);
  if (u == 0 || u->time_known == 0u)
    return 0u;
  return user_now_s(c, u);
}

int32_t lk_time_set(lk_core *c, int64_t epoch_s) {
  lk_user_state_t *u;
  uint32_t next;
  if (c == 0)
    return LK_USER_ERR_ARG;
  u = US(c);
  if (u == 0)
    return LK_USER_ERR_ARG;
  /* No epoch before 1970 exists in this model: refuse rather than store a
   * negative as a huge u32. */
  if (epoch_s < 0)
    return LK_USER_ERR_RANGE;
  /* SATURATE, never wrap: the latest second a u32 carries. */
  next = epoch_s > (int64_t)LK_USER_U32_MAX ? LK_USER_U32_MAX
                                            : (uint32_t)epoch_s;
  /* A BACKWARDS jump is IGNORED and writes nothing: a clock correction must
   * not reorder history or re-stamp a session that is already running. */
  if (u->time_known != 0u && next < u->time_s)
    return LK_USER_ERR_STALE;
  /* THE HOST CLOCK'S VIEW OF THE SESSION BOUNDARY (see the header). The gap is
   * measured from the epoch of the LAST PLAYBACK ADVANCE, not from the previous
   * lk_time_set: the rule is "30 minutes with no advance", and a host that
   * polls its clock does not restart that clock by doing so.
   *
   * A session that is still UNTIMED (it opened before any host time) has no epoch
   * to measure from, so the FIRST accepted reading ANCHORS it — once, here — and
   * the gap runs from there on later readings. Without this an untimed session
   * could only ever be ended by the tick gap, i.e. never on a host that stops
   * ticking (a sleeping display), and it would never reach HISTORY at all. The
   * record stays UNTIMED (0/0): anchoring gives the BOUNDARY a reference, it does
   * not invent a start epoch.
   *
   * The end recorded is `last advance + 1800 s` — the moment the decided rule
   * says the session ended. That is the rule APPLIED at the last evidence, not a
   * duration invented for a session nobody watched: the tick path answers the
   * same question to within a tick, and both are bounded by one constant. */
  if (u->session_open != 0u) {
    if (u->session_anchor == 0u) {
      u->session_last_s = next;
      u->session_anchor = 1u;
    } else {
      uint32_t gap = (uint32_t)LK_USER_SESSION_GAP_S;
      uint32_t limit = u->session_last_s > (LK_USER_U32_MAX - gap)
                           ? LK_USER_U32_MAX
                           : (uint32_t)(u->session_last_s + gap);
      if (next >= limit)
        user_close(u, limit);
    }
  }
  u->time_s = next;
  u->time_tick = c->tick;
  u->time_known = 1u;
  return LK_USER_OK;
}

/* ── sessions ────────────────────────────────────────────────────────────── */

/* Open or extend the session in progress. A session OPENS on the first
 * advance and every advance moves its last tick, which is what the gap is
 * measured from. The start epoch is taken at open time ONLY when a host time
 * exists; otherwise the session is flagged UNTIMED and keeps no epoch at all
 * (no guess, and no epoch 0 pretending to be a reading). */
static void user_advance(lk_core *c, lk_user_state_t *u, uint32_t release_id,
                         uint16_t track_no) {
  uint32_t now = c->tick;
  if (u->session_open == 0u) {
    u->session_open = 1u;
    u->session_timed = u->time_known;
    u->session_start_s = u->time_known != 0u ? user_now_s(c, u) : 0u;
    u->session_start_tick = now;
    u->session_first.release_id = release_id;
    u->session_first.track_no = track_no;
    u->session_last = u->session_first;
    u->session_last_tick = now;
    u->session_last_s = u->session_start_s;
    u->session_anchor = u->time_known != 0u ? 1u : 0u;
    return;
  }
  u->session_last.release_id = release_id;
  u->session_last.track_no = track_no;
  u->session_last_tick = now;
  u->session_last_s = user_now_s(c, u);
  u->session_anchor = u->time_known != 0u ? 1u : 0u;
}

/* Clear the session in progress. The last TICK is not a field to zero: only a
 * load re-anchors it, at its own call site; a load also replaces the cleared
 * last SECOND with a real reading there. */
static void user_session_clear(lk_user_state_t *u) {
  u->session_open = 0u;
  u->session_timed = 0u;
  u->session_start_s = 0u;
  u->session_start_tick = 0u;
  u->session_last_s = 0u;
  u->session_anchor = 0u;
  u->session_first.release_id = 0u;
  u->session_first.track_no = 0u;
  u->session_last = u->session_first;
}

/* Close the session into the history ring. `end_s` is the caller's answer to
 * "when did this end", because the two observers answer differently: the tick
 * path passes the derived NOW (exact to a second at the fixed rate), the
 * host-clock path passes `last advance + 1800 s` (the rule applied at the last
 * evidence — a bound, never a duration measured from a session nobody watched).
 * An UNTIMED session stores 0/0 and says so in flags.
 *
 * The ring overwrites the OLDEST session when it is full: a listening history
 * is a recency list and dropping the newest would make it a lie. */
static void user_close(lk_user_state_t *u, uint32_t end_s) {
  lk_user_session_t *h;
  if (u->session_open == 0u)
    return;
  h = &u->hist[u->hist_next];
  h->start_s = u->session_timed != 0u ? u->session_start_s : 0u;
  h->end_s = u->session_timed != 0u ? end_s : 0u;
  h->first = u->session_first;
  h->last = u->session_last;
  h->untimed = u->session_timed != 0u ? 0u : (uint8_t)LK_USER_SESSION_UNTIMED;
  h->_pad[0] = 0u;
  h->_pad[1] = 0u;
  h->_pad[2] = 0u;
  u->hist_next = (uint16_t)((u->hist_next + 1u) % (uint16_t)LK_USER_HISTORY_MAX);
  if (u->hist_count < (uint16_t)LK_USER_HISTORY_MAX)
    u->hist_count = (uint16_t)(u->hist_count + 1u);
  user_session_clear(u);
}

int32_t lk_playback_advance(lk_core *c, uint32_t release_id, uint16_t track_no) {
  lk_user_state_t *u;
  if (c == 0)
    return LK_USER_ERR_ARG;
  u = US(c);
  if (u == 0)
    return LK_USER_ERR_ARG;
  user_advance(c, u, release_id, track_no);
  return LK_USER_OK;
}

int32_t lk_history_count(const lk_core *c) {
  const lk_user_state_t *u = USC(c);
  if (u == 0)
    return 0;
  return (int32_t)u->hist_count;
}

int32_t lk_history_get(const lk_core *c, int32_t idx, lk_user_session_t *out) {
  const lk_user_state_t *u = USC(c);
  if (u == 0 || out == 0)
    return LK_USER_ERR_ARG;
  if (idx < 0 || idx >= (int32_t)u->hist_count)
    return LK_USER_ERR_RANGE;
  *out = *hist_age(u, (uint32_t)idx);
  return LK_USER_OK;
}

/* The same list, NEWEST FIRST: the order HISTORY draws (leafos_user.h). It is a
 * READ order and nothing else — the ring still STORES in age order and
 * lk_user_save still WRITES age order, so the image is a function of the
 * sessions and not of this reader (leafos_user.h "Stable bytes"). */
int32_t lk_history_get_recent(const lk_core *c, int32_t idx,
                             lk_user_session_t *out) {
  const lk_user_state_t *u = USC(c);
  if (u == 0 || out == 0)
    return LK_USER_ERR_ARG;
  if (idx < 0 || idx >= (int32_t)u->hist_count)
    return LK_USER_ERR_RANGE;
  *out = *hist_age(u, (uint32_t)((int32_t)u->hist_count - 1 - idx));
  return LK_USER_OK;
}

/* ── the per-tick observer ────────────────────────────────────────────────
 *
 * Two jobs, both of which must happen in the tick and never in a draw body
 * (a frame stays a pure function of state, AGENTS.md §2 D5):
 *
 *   1. notice a TRANSPORT move. The queue's cursor is the playback position;
 *      when it differs from the one this model last saw, playback advanced and
 *      the entry under the cursor is what it advanced to. That keeps a host's
 *      NEXT/PREV from having to also call lk_playback_advance.
 *   2. enforce the SESSION BOUNDARY: LK_USER_SESSION_GAP_TICKS since the last
 *      advance and the session is over.
 */
void lk_user_tick(lk_core *c) {
  lk_user_state_t *u;
  int32_t idx;
  if (c == 0)
    return;
  u = US(c);
  if (u == 0)
    return;
  idx = lk_queue_index(c);
  if (idx < 0) {
    /* No mounted catalog (or an empty queue): there is no playback position,
     * so there is nothing to compare against, and a later mount starts clean. */
    u->session_index = -1;
  } else if (idx != u->session_index) {
    int32_t rel = lk_queue_release(c);
    int32_t trk = lk_queue_track(c);
    u->session_index = idx;
    if (rel >= 0 && trk >= 0)
      user_advance(c, u, (uint32_t)rel, (uint16_t)trk);
  }
  if (u->session_open != 0u &&
      (uint32_t)(c->tick - u->session_last_tick) >= LK_USER_SESSION_GAP_TICKS)
    user_close(u, user_now_s(c, u));
}

void lk_user_reset(lk_core *c) {
  lk_user_state_t *u;
  if (c == 0)
    return;
  u = US(c);
  if (u == 0)
    return;
  uz((uint8_t *)(void *)u, sizeof(*u));
  /* -1 is "no playback position observed yet"; 0 is a REAL position (the first
   * entry), so it cannot be the empty value. */
  u->session_index = -1;
}

/* ── LIKED ───────────────────────────────────────────────────────────────── */

int32_t lk_liked(const lk_core *c, int32_t record_index) {
  const lk_user_state_t *u = USC(c);
  if (u == 0 || record_index < 0 || record_index >= LK_USER_LIKED_RECORDS)
    return 0;
  return (u->liked[(uint32_t)record_index >> 3] &
          (uint8_t)(1u << ((uint32_t)record_index & 7u)))
             ? 1
             : 0;
}

int32_t lk_liked_toggle(lk_core *c, int32_t record_index) {
  lk_user_state_t *u;
  if (c == 0)
    return LK_USER_ERR_ARG;
  u = US(c);
  if (u == 0)
    return LK_USER_ERR_ARG;
  /* THE BOUND. An index at or past LK_USER_LIKED_RECORDS is REFUSED — never
   * modulo-ed onto a record that exists, which would like the wrong track. */
  if (record_index < 0 || record_index >= LK_USER_LIKED_RECORDS)
    return LK_USER_ERR_RANGE;
  u->liked[(uint32_t)record_index >> 3] ^=
      (uint8_t)(1u << ((uint32_t)record_index & 7u));
  return LK_USER_OK;
}

uint32_t lk_liked_mask(const lk_core *c, int32_t word) {
  const lk_user_state_t *u = USC(c);
  size_t off;
  if (u == 0 || word < 0 || word >= (int32_t)(LK_USER_LIKED_BYTES / 4u))
    return 0u;
  off = (size_t)word * 4u;
  return (uint32_t)u->liked[off] | ((uint32_t)u->liked[off + 1u] << 8) |
         ((uint32_t)u->liked[off + 2u] << 16) |
         ((uint32_t)u->liked[off + 3u] << 24);
}

int32_t lk_liked_count(const lk_core *c) {
  const lk_user_state_t *u = USC(c);
  int32_t n = 0;
  uint32_t i;
  if (u == 0)
    return 0;
  for (i = 0; i < (uint32_t)LK_USER_LIKED_RECORDS; i++) {
    if (u->liked[i >> 3] & (uint8_t)(1u << (i & 7u)))
      n++;
  }
  return n;
}

/* ── WHICH record (leafos_user.h "WHICH record") ────────────────────────── */

/* The record the transport's CURRENT entry is, or -1 while unnamed.
 *
 * THE NAME IS VALIDATED HERE, ON EVERY READ, against the entry the transport
 * is on now. That is the whole safety argument: the binding cannot go stale,
 * because "stale" is exactly "the entry changed", and the entry is re-read
 * every time. No caller has to remember an unbind — a BROWSE move, a NEXT, a
 * playlist LOAD, a mount or an unmount all invalidate the name by themselves.
 * Pure read of the user region and the transport: no render, no tick, no
 * allocation, no write. */
int32_t lk_record_current(const lk_core *c) {
  const lk_user_state_t *u = USC(c);
  if (u == 0 || u->rec_bound == 0u)
    return -1;
  if (u->rec_index < 0 || u->rec_index >= (int32_t)LK_USER_LIKED_RECORDS)
    return -1; /* defensive: a corrupt region cannot address the bitset */
  /* The name is a statement about ONE transport entry. If the transport has
   * moved (or is empty), the statement is about a record that is no longer
   * playing and it stops validating. `lk_queue_release` / `lk_queue_track`
   * are -1 with no catalog and on an empty queue, which is why an entry of
   * (-1, -1) reads back as "nothing to be liked". */
  if (lk_queue_release(c) != u->rec_release)
    return -1;
  if (lk_queue_track(c) != u->rec_track)
    return -1;
  return u->rec_index;
}

int32_t lk_record_bind(lk_core *c, int32_t record_index) {
  lk_user_state_t *u;
  if (c == 0)
    return LK_USER_ERR_ARG;
  u = US(c);
  if (u == 0)
    return LK_USER_ERR_ARG;
  /* THE BOUND, the same one lk_liked_toggle enforces: an index the bitset
   * cannot address is REFUSED — never stored, never clamped onto a neighbour
   * record. A refused bind leaves the previous name exactly as it was. */
  if (record_index < 0 || record_index >= (int32_t)LK_USER_LIKED_RECORDS)
    return LK_USER_ERR_RANGE;
  /* The entry the name is FOR, read from the transport at this instant: the
   * pair that lk_record_current compares against. -1/-1 when nothing is
   * mounted, so a name taken before a mount is invalidated by that mount. */
  u->rec_release = lk_queue_release(c);
  u->rec_track = lk_queue_track(c);
  u->rec_index = record_index;
  u->rec_bound = 1u;
  return LK_USER_OK;
}

void lk_record_unbind(lk_core *c) {
  lk_user_state_t *u = US(c);
  if (u == 0)
    return;
  /* The entry pairs are left alone on purpose: `rec_bound` is the one gate
   * lk_record_current reads first, and zeroing it is the whole unbind. */
  u->rec_bound = 0u;
}

/* ── playlists ───────────────────────────────────────────────────────────── */

static lk_user_playlist_t *pl_at(lk_core *c, int32_t idx) {
  lk_user_state_t *u;
  if (c == 0 || idx < 0 || idx >= LK_USER_PLAYLISTS)
    return 0;
  u = US(c);
  if (u == 0)
    return 0;
  return &u->pl[idx];
}

static const lk_user_playlist_t *pl_atc(const lk_core *c, int32_t idx) {
  const lk_user_state_t *u;
  if (c == 0 || idx < 0 || idx >= LK_USER_PLAYLISTS)
    return 0;
  u = USC(c);
  if (u == 0)
    return 0;
  return &u->pl[idx];
}

/* The one live-slot gate, shared by every playlist verb. An unaddressable slot
 * is RANGE before liveness is even asked; an addressable dead slot is EMPTY;
 * only LK_USER_OK lets a verb reach its own checks and writes. Taking a const
 * pointer keeps both accessors' types intact. */
static int32_t pl_live(const lk_user_playlist_t *p) {
  if (p == 0)
    return LK_USER_ERR_RANGE;
  if (p->live == 0u)
    return LK_USER_ERR_EMPTY;
  return LK_USER_OK;
}

int32_t lk_playlist_create(lk_core *c, const char *name, uint32_t len) {
  lk_user_state_t *u;
  uint8_t want[LK_USER_NAME_BYTES];
  uint32_t n, i;
  int32_t slot = -1;
  if (c == 0 || name == 0 || len == 0u)
    return LK_USER_ERR_ARG;
  u = US(c);
  if (u == 0)
    return LK_USER_ERR_ARG;
  /* The name field is 16 bytes and a name longer than the field is TRUNCATED
   * to it: a name is a label, and truncation to the field is the one place it
   * is the contract rather than a silent loss. */
  n = len > (uint32_t)LK_USER_NAME_BYTES ? (uint32_t)LK_USER_NAME_BYTES : len;
  uz(want, sizeof(want));
  copy_bytes(want, (const uint8_t *)name, (size_t)n);
  /* A DUPLICATE NAME IS REFUSED, byte for byte over the padded field: two
   * playlists a user cannot tell apart are a bug the UI would have to explain,
   * so the model refuses the second one instead. */
  for (i = 0; i < (uint32_t)LK_USER_PLAYLISTS; i++) {
    if (u->pl[i].live == 0u)
      continue;
    if (bytes_equal(u->pl[i].name, want, LK_USER_NAME_BYTES))
      return LK_USER_ERR_DUP;
  }
  for (i = 0; i < (uint32_t)LK_USER_PLAYLISTS; i++) {
    if (u->pl[i].live == 0u) {
      slot = (int32_t)i;
      break;
    }
  }
  if (slot < 0)
    return LK_USER_ERR_FULL;
  uz((uint8_t *)(void *)&u->pl[slot], sizeof(u->pl[slot]));
  copy_bytes(u->pl[slot].name, want, LK_USER_NAME_BYTES);
  u->pl[slot].count = 0u;
  u->pl[slot].live = 1u;
  return slot;
}

int32_t lk_playlist_delete(lk_core *c, int32_t idx) {
  lk_user_playlist_t *p;
  int32_t rc;
  if (c == 0)
    return LK_USER_ERR_ARG;
  p = pl_at(c, idx);
  rc = pl_live(p);
  if (rc != LK_USER_OK)
    return rc;
  uz((uint8_t *)(void *)p, sizeof(*p));
  return LK_USER_OK;
}

int32_t lk_playlist_append(lk_core *c, int32_t idx, uint32_t release_id,
                           uint16_t track_no) {
  lk_user_playlist_t *p;
  int32_t rc;
  if (c == 0)
    return LK_USER_ERR_ARG;
  p = pl_at(c, idx);
  rc = pl_live(p);
  if (rc != LK_USER_OK)
    return rc;
  /* A FULL PLAYLIST REFUSES THE APPEND: 64 entries is the queue's own capacity
   * and nothing is truncated, dropped or silently replaced. */
  if (p->count >= (uint16_t)LK_USER_PLAYLIST_MAX)
    return LK_USER_ERR_FULL;
  p->e[p->count].release_id = release_id;
  p->e[p->count].track_no = track_no;
  p->count = (uint16_t)(p->count + 1u);
  return LK_USER_OK;
}

int32_t lk_playlist_remove(lk_core *c, int32_t idx, uint16_t pos) {
  lk_user_playlist_t *p;
  uint16_t i;
  int32_t rc;
  if (c == 0)
    return LK_USER_ERR_ARG;
  p = pl_at(c, idx);
  rc = pl_live(p);
  if (rc != LK_USER_OK)
    return rc;
  if (pos >= p->count)
    return LK_USER_ERR_RANGE;
  for (i = pos; i + 1u < p->count; i++)
    p->e[i] = p->e[i + 1u];
  p->count = (uint16_t)(p->count - 1u);
  p->e[p->count].release_id = 0u;
  p->e[p->count].track_no = 0u;
  return LK_USER_OK;
}

int32_t lk_playlist_move(lk_core *c, int32_t idx, uint16_t from, uint16_t to) {
  lk_user_playlist_t *p;
  lk_user_entry_t e;
  uint16_t i;
  int32_t rc;
  if (c == 0)
    return LK_USER_ERR_ARG;
  p = pl_at(c, idx);
  rc = pl_live(p);
  if (rc != LK_USER_OK)
    return rc;
  if (from >= p->count || to >= p->count)
    return LK_USER_ERR_RANGE;
  if (from == to)
    return LK_USER_OK;
  /* The set is preserved EXACTLY: nothing lost, nothing duplicated — weaver's
   * own weaver_move rule, in one loop and with no temporary array. */
  e = p->e[from];
  if (from < to) {
    for (i = from; i < to; i++)
      p->e[i] = p->e[i + 1u];
  } else {
    for (i = from; i > to; i--)
      p->e[i] = p->e[i - 1u];
  }
  p->e[to] = e;
  return LK_USER_OK;
}

int32_t lk_playlist_count(const lk_core *c) {
  const lk_user_state_t *u = USC(c);
  int32_t n = 0;
  uint32_t i;
  if (u == 0)
    return 0;
  for (i = 0; i < (uint32_t)LK_USER_PLAYLISTS; i++) {
    if (u->pl[i].live != 0u)
      n++;
  }
  return n;
}

int32_t lk_playlist_len(const lk_core *c, int32_t idx) {
  const lk_user_playlist_t *p = pl_atc(c, idx);
  int32_t rc = pl_live(p);
  if (rc != LK_USER_OK)
    return rc;
  return (int32_t)p->count;
}

int32_t lk_playlist_info(const lk_core *c, int32_t idx,
                         lk_user_playlist_info_t *out) {
  const lk_user_playlist_t *p;
  int32_t rc;
  if (c == 0 || out == 0)
    return LK_USER_ERR_ARG;
  p = pl_atc(c, idx);
  rc = pl_live(p);
  if (rc != LK_USER_OK)
    return rc;
  copy_bytes((uint8_t *)(void *)out->name, p->name, LK_USER_NAME_BYTES);
  out->count = p->count;
  out->live = p->live;
  out->_pad = 0u;
  return LK_USER_OK;
}

int32_t lk_playlist_entry(const lk_core *c, int32_t idx, uint16_t pos,
                          lk_user_entry_t *out) {
  const lk_user_playlist_t *p;
  int32_t rc;
  if (c == 0 || out == 0)
    return LK_USER_ERR_ARG;
  p = pl_atc(c, idx);
  rc = pl_live(p);
  if (rc != LK_USER_OK)
    return rc;
  if (pos >= p->count)
    return LK_USER_ERR_RANGE;
  out->release_id = p->e[pos].release_id;
  out->track_no = p->e[pos].track_no;
  return LK_USER_OK;
}

int32_t lk_playlist_load(const lk_core *c, int32_t idx,
                         struct weaver_queue *q) {
  const lk_user_playlist_t *p;
  weaver_queue_t next;
  weaver_queue_t *dq = (weaver_queue_t *)(void *)q;
  uint32_t seed;
  uint8_t mode;
  int shuf;
  uint16_t i;
  int32_t rc;
  if (c == 0 || q == 0)
    return LK_USER_ERR_ARG;
  p = pl_atc(c, idx);
  rc = pl_live(p);
  if (rc != LK_USER_OK)
    return rc;
  if (p->count == 0u)
    return LK_USER_ERR_EMPTY;
  /* A load is not a settings reset (weaver.h): repeat, shuffle and seed are the
   * queue's and survive the replacement — the rule src/pack.c's release change
   * follows. */
  seed = weaver_seed(dq);
  mode = weaver_repeat(dq);
  shuf = weaver_shuffle(dq);
  /* Built in a LOCAL queue and assigned only on success: a refused load leaves
   * the caller's queue exactly as it was (weaver's failure-atomic rule). */
  weaver_init(&next, seed);
  for (i = 0; i < p->count; i++) {
    if (weaver_append(&next, p->e[i].release_id, p->e[i].track_no) != WEAVER_OK)
      return LK_USER_ERR_FULL;
  }
  (void)weaver_set_repeat(&next, mode);
  (void)weaver_set_shuffle(&next, shuf);
  *dq = next;
  return LK_USER_OK;
}

/* ── persistence: the caller's buffer, the size query, named refusals ───── */

uint32_t lk_user_image_size(void) { return (uint32_t)LK_USER_IMAGE_BYTES; }

/* Session i in AGE ORDER (oldest first). The ring's write position is the NEXT
 * slot to fill, so the oldest live slot is (hist_next - hist_count) mod 64:
 * while the ring is not full that is 0 (entries live at [0, count) and
 * hist_next == count), and once it has wrapped it is hist_next itself. Using
 * the count in the arithmetic is what makes one formula say both — and it is
 * what makes save -> load -> save byte-identical, because the image is a
 * function of the SESSIONS and not of where the ring happened to wrap. */
static const lk_user_session_t *hist_age(const lk_user_state_t *u, uint32_t i) {
  uint32_t start = ((uint32_t)u->hist_next + (uint32_t)LK_USER_HISTORY_MAX -
                    (uint32_t)u->hist_count) %
                   (uint32_t)LK_USER_HISTORY_MAX;
  return &u->hist[(size_t)((start + i) % (uint32_t)LK_USER_HISTORY_MAX)];
}

int32_t lk_user_save(const lk_core *c, uint8_t *out, uint32_t cap,
                     uint32_t *needed) {
  const lk_user_state_t *u;
  uint8_t *p;
  uint32_t i, k;
  if (needed != 0)
    *needed = (uint32_t)LK_USER_IMAGE_BYTES;
  if (c == 0)
    return LK_USER_ERR_ARG;
  u = USC(c);
  if (u == 0)
    return LK_USER_ERR_ARG;
  /* The size query: a caller asks without offering a buffer, exactly like
   * pica's art accessor and weaver_save. */
  if (out == 0) {
    if (cap != 0u)
      return LK_USER_ERR_ARG;
    return LK_USER_OK;
  }
  if (cap < (uint32_t)LK_USER_IMAGE_BYTES)
    return LK_USER_ERR_SMALL;
  p = out;
  /* Head: magic 4 | version u16 | payload length u32 (LK01's shape). */
  p[0] = (uint8_t)LK_USER_MAGIC0;
  p[1] = (uint8_t)LK_USER_MAGIC1;
  p[2] = (uint8_t)LK_USER_MAGIC2;
  p[3] = (uint8_t)LK_USER_MAGIC3;
  lk_wire_put_u16(p + 4, LK_USER_VERSION);
  lk_wire_put_u32(p + 6, (uint32_t)LK_USER_PAYLOAD_BYTES);
  p += LK_USER_HEAD_BYTES;
  /* Region 0: LIKED, 32 bytes verbatim — a set of bits, not a record. */
  copy_bytes(p + LK_USER_OFF_LIKED, u->liked, (size_t)LK_USER_LIKED_BYTES);
  /* Region 1: the eight slots, ALL of them and ALL of their entry cells, so a
   * free slot is zeroes rather than whatever the arena held. */
  for (i = 0; i < (uint32_t)LK_USER_PLAYLISTS; i++) {
    const lk_user_playlist_t *s = &u->pl[i];
    uint8_t *q = p + LK_USER_OFF_PLAYLISTS +
                 (size_t)i * (size_t)LK_USER_PLAYLIST_BYTES;
    copy_bytes(q, s->name, (size_t)LK_USER_NAME_BYTES);
    lk_wire_put_u16(q + LK_USER_NAME_BYTES, s->count);
    q[LK_USER_NAME_BYTES + 2u] = s->live != 0u ? 1u : 0u;
    q[LK_USER_NAME_BYTES + 3u] = 0u;
    for (k = 0; k < (uint32_t)LK_USER_PLAYLIST_MAX; k++) {
      uint8_t *w = q + LK_USER_PL_ENTRIES_OFF + (size_t)k * 6u;
      if (s->live != 0u && k < (uint32_t)s->count)
        put_entry(w, s->e[k].release_id, s->e[k].track_no);
      else
        uz(w, 6u);
    }
  }
  /* Region 2: the sessions, in AGE order (see hist_age). */
  for (i = 0; i < (uint32_t)LK_USER_HISTORY_MAX; i++) {
    uint8_t *q =
        p + LK_USER_OFF_HISTORY + (size_t)i * (size_t)LK_USER_SESSION_BYTES;
    if (i < (uint32_t)u->hist_count) {
      const lk_user_session_t *h = hist_age(u, i);
      lk_wire_put_u32(q, h->start_s);
      lk_wire_put_u32(q + 4, h->end_s);
      put_entry(q + LK_USER_HIST_ENTRIES_OFF, h->first.release_id,
                h->first.track_no);
      put_entry(q + LK_USER_HIST_ENTRIES_OFF + 6u, h->last.release_id,
                h->last.track_no);
      q[LK_USER_HIST_FLAGS_OFF] = h->untimed;
      q[LK_USER_HIST_FLAGS_OFF + 1u] = 0u;
      q[LK_USER_HIST_FLAGS_OFF + 2u] = 0u;
      q[LK_USER_HIST_FLAGS_OFF + 3u] = 0u;
    } else {
      uz(q, (size_t)LK_USER_SESSION_BYTES);
    }
  }
  /* Trailer: crc32 over the head AND the payload. */
  lk_wire_put_u32(
      out + LK_USER_HEAD_BYTES + LK_USER_PAYLOAD_BYTES,
      lk_wire_crc32(out, (size_t)LK_USER_HEAD_BYTES + (size_t)LK_USER_PAYLOAD_BYTES));
  return LK_USER_OK;
}

/* The parse ledger: derived from `c`, so two loads cannot share it. Never
 * read after a refusal, never read across a call (see the file header). */
static lk_user_stage_t *USTAGE(lk_core *c) {
  uint8_t *p = lk_stage_mem(c);
  if (p == 0)
    return 0;
  return (lk_user_stage_t *)(void *)p;
}

int32_t lk_user_load(lk_core *c, const uint8_t *in, uint32_t len) {
  lk_user_state_t *u;
  lk_user_stage_t *st;
  const uint8_t *p;
  uint32_t i, k;
  uint32_t n;
  int seen_empty;
  if (c == 0 || in == 0)
    return LK_USER_ERR_ARG;
  u = US(c);
  st = USTAGE(c);
  if (u == 0 || st == 0)
    return LK_USER_ERR_ARG;
  /* EVERY CHECK BEFORE THE FIRST WRITE TO u. A refusal leaves the core exactly
   * as it was — not "mostly", not "except the header". */
  if (len < (uint32_t)LK_USER_IMAGE_BYTES)
    return LK_USER_ERR_LENGTH;
  if (in[0] != (uint8_t)LK_USER_MAGIC0 || in[1] != (uint8_t)LK_USER_MAGIC1 ||
      in[2] != (uint8_t)LK_USER_MAGIC2 || in[3] != (uint8_t)LK_USER_MAGIC3)
    return LK_USER_ERR_MAGIC;
  if (lk_wire_get_u16(in + 4) != LK_USER_VERSION) {
    /* A NEWER image is the interesting case: this build must not guess at a
     * layout it was not compiled for (lk_load's rule, one image over). */
    return LK_USER_ERR_VERSION;
  }
  if (lk_wire_get_u32(in + 6) != (uint32_t)LK_USER_PAYLOAD_BYTES)
    return LK_USER_ERR_LENGTH;
  if (lk_wire_crc32(in, (size_t)LK_USER_HEAD_BYTES + (size_t)LK_USER_PAYLOAD_BYTES) !=
      lk_wire_get_u32(in + LK_USER_HEAD_BYTES + LK_USER_PAYLOAD_BYTES))
    return LK_USER_ERR_CRC;
  p = in + LK_USER_HEAD_BYTES;
  uz((uint8_t *)(void *)st, sizeof(*st));
  for (i = 0; i < (uint32_t)LK_USER_PLAYLISTS; i++) {
    const uint8_t *q = p + LK_USER_OFF_PLAYLISTS +
                       (size_t)i * (size_t)LK_USER_PLAYLIST_BYTES;
    uint32_t count = lk_wire_get_u16(q + LK_USER_NAME_BYTES);
    uint8_t live = q[LK_USER_NAME_BYTES + 2u];
    /* A field that disagrees with its own region is a LENGTH refusal, never a
     * clamp: a crafted count of 200 with 64 slots of storage is corruption, and
     * a clamped entry list would silently drop what the image claims. */
    if (live > 1u)
      return LK_USER_ERR_LENGTH;
    if (count > (uint32_t)LK_USER_PLAYLIST_MAX)
      return LK_USER_ERR_LENGTH;
    if (live == 0u && count != 0u)
      return LK_USER_ERR_LENGTH;
    st->pl_count[i] = (uint16_t)count;
    st->pl_live[i] = live;
  }
  /* Region 2: sessions, oldest first and with NO HOLES. */
  n = 0u;
  seen_empty = 0;
  for (i = 0; i < (uint32_t)LK_USER_HISTORY_MAX; i++) {
    const uint8_t *q =
        p + LK_USER_OFF_HISTORY + (size_t)i * (size_t)LK_USER_SESSION_BYTES;
    uint8_t flags = q[LK_USER_HIST_FLAGS_OFF];
    uint8_t untimed = flags & (uint8_t)LK_USER_SESSION_UNTIMED;
    uint32_t start = lk_wire_get_u32(q);
    uint32_t end = lk_wire_get_u32(q + 4u);
    uint32_t first_id = lk_wire_get_u32(q + LK_USER_HIST_ENTRIES_OFF);
    uint32_t last_id =
        lk_wire_get_u32(q + LK_USER_HIST_ENTRIES_OFF + 6u);
    uint16_t first_no =
        (uint16_t)lk_wire_get_u16(q + LK_USER_HIST_ENTRIES_OFF + 4u);
    uint16_t last_no =
        (uint16_t)lk_wire_get_u16(q + LK_USER_HIST_ENTRIES_OFF + 10u);
    int blank;
    if ((flags & (uint8_t)~LK_USER_SESSION_UNTIMED) != 0u)
      return LK_USER_ERR_LENGTH;
    /* An UNTIMED session must not claim epochs: the image is the only place
     * that can lie about it, and "0" there means UNKNOWN, never 1970. */
    if (untimed != 0u && (start != 0u || end != 0u))
      return LK_USER_ERR_LENGTH;
    blank = start == 0u && end == 0u && untimed == 0u && first_id == 0u &&
            first_no == 0u && last_id == 0u && last_no == 0u;
    if (untimed != 0u)
      st->hist_untimed[i >> 3u] |= (uint8_t)(1u << (i & 7u));
    if (blank)
      st->hist_blank[i >> 3u] |= (uint8_t)(1u << (i & 7u));
    if (blank)
      seen_empty = 1;
    else if (seen_empty)
      return LK_USER_ERR_LENGTH; /* a hole: the count would be a guess */
    else
      n = i + 1u;
  }
  st->hist_count = (uint16_t)n;
  st->hist_next = (uint16_t)(n % (uint32_t)LK_USER_HISTORY_MAX);
  /* COMMIT. Everything the image carries, and NOTHING that is a live fact: the
   * host clock (time_s / time_tick / time_known) and the session in progress are
   * this moment's, so a resume cannot invent an end time for a session the
   * image never carried. */
  copy_bytes(u->liked, p + LK_USER_OFF_LIKED, (size_t)LK_USER_LIKED_BYTES);
  for (i = 0; i < (uint32_t)LK_USER_PLAYLISTS; i++) {
    const uint8_t *q = p + LK_USER_OFF_PLAYLISTS +
                       (size_t)i * (size_t)LK_USER_PLAYLIST_BYTES;
    lk_user_playlist_t *d = &u->pl[i];
    copy_bytes(d->name, q, (size_t)LK_USER_NAME_BYTES);
    d->count = st->pl_count[i];
    d->live = st->pl_live[i];
    d->_pad = 0u;
    for (k = 0; k < (uint32_t)LK_USER_PLAYLIST_MAX; k++) {
      const uint8_t *w = q + LK_USER_PL_ENTRIES_OFF + (size_t)k * 6u;
      d->e[k].release_id = (k < (uint32_t)st->pl_count[i] && d->live != 0u)
                               ? lk_wire_get_u32(w)
                               : 0u;
      d->e[k].track_no =
          (k < (uint32_t)st->pl_count[i] && d->live != 0u)
              ? (uint16_t)lk_wire_get_u16(w + 4u)
              : 0u;
    }
  }
  for (i = 0; i < (uint32_t)LK_USER_HISTORY_MAX; i++) {
    const uint8_t *q =
        p + LK_USER_OFF_HISTORY + (size_t)i * (size_t)LK_USER_SESSION_BYTES;
    lk_user_session_t *d = &u->hist[i];
    d->start_s = lk_wire_get_u32(q);
    d->end_s = lk_wire_get_u32(q + 4u);
    d->first.release_id = lk_wire_get_u32(q + LK_USER_HIST_ENTRIES_OFF);
    d->first.track_no =
        (uint16_t)lk_wire_get_u16(q + LK_USER_HIST_ENTRIES_OFF + 4u);
    d->last.release_id =
        lk_wire_get_u32(q + LK_USER_HIST_ENTRIES_OFF + 6u);
    d->last.track_no =
        (uint16_t)lk_wire_get_u16(q + LK_USER_HIST_ENTRIES_OFF + 10u);
    d->untimed = (uint8_t)((st->hist_untimed[i >> 3u] >> (i & 7u)) & 1u);
    d->_pad[0] = 0u;
    d->_pad[1] = 0u;
    d->_pad[2] = 0u;
  }
  u->hist_count = st->hist_count;
  u->hist_next = st->hist_next;
  /* The session in progress is DROPPED, not closed: the image carries no
   * session in progress, and stamping one from a resume would invent an end. */
  user_session_clear(u);
  u->session_last_tick = c->tick;
  /* The clock is the host's and this moment's: if it is already known, anchor
   * the (now closed) session's clock to it so the NEXT advance measures its gap
   * from a real reading rather than from zero. */
  u->session_last_s = u->time_known != 0u ? user_now_s(c, u) : 0u;
  return LK_USER_OK;
}
