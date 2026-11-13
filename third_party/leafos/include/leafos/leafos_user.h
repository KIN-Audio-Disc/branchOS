/* leafos_user.h — the USER IMAGE: LIKED, playlists and history as their own
 * persisted thing (v0.15.0).
 *
 * WHAT THIS IS. The LK01 settings blob (`src/save.c`) is 46 bytes and FROZEN:
 * magic + version + length + a 32-byte payload of settings + crc32. A like, a
 * playlist or a listening session does not fit there and must never creep in —
 * the blob is settings-shaped and a resume is settings-shaped (leafos_pack.h
 * makes the same argument for the transport queue). So user state is a SECOND,
 * SEPARATE image with its own magic, its own version and its own crc, saved and
 * loaded over a CALLER buffer:
 *
 *   magic "LU01" (4) | version u16 | payload len u32 | payload | crc32 (4)
 *
 * The crc covers the head and the payload, exactly like LK01. Byte order is
 * little-endian on every field, and the payload is written and read FIELD BY
 * FIELD (`src/user.c`) — never by casting a struct at the wire — so the image
 * is an ABI-independent byte string, not a memory dump of `lk_core`.
 *
 * THE PAYLOAD, with its three regions in this order:
 *
 *   offset 0     LIKED        bitset over RECORD index, 256 records = 32 B
 *   offset 32    PLAYLISTS    8 x 402..404 B (name 16 | count u16 | live u8 |
 *                             pad u8 | 64 weaver entries x 6 B)
 *   offset 3264  HISTORY      64 x 24 B sessions (start_s u32 | end_s u32 |
 *                             first entry 6 B | last entry 6 B | flags u8 |
 *                             pad 3)
 *
 *   payload  4800 B   image  4814 B
 *
 * `_Static_assert`s at the bottom of this header pin the image size and each
 * region's offset, and `src/user.c` pins the in-core struct against them: a
 * field that moves a region is a build error, not a silent format change.
 *
 * WHY A BITSET OVER RECORD INDEX, AND WHY IT IS THE ONLY LIKED STORE (v0.16.1).
 * A persisted like has to name something that outlives a mount, and the only
 * stable noun the catalog gives us is the RECORD INDEX into the pica image
 * (records are addressed by index through `pica_record_at`). So LIKED is a
 * bitset over record index 0..LK_USER_LIKED_RECORDS-1 — and it is the ONE
 * store. The core used to ALSO keep `playing_liked`, a 32-bit bitset over
 * CRATE ROW written by the PLAYING hold, so liking a track on PLAYING moved a
 * flag the PLAYLIST screen never counted: two stores, one noun, one of them
 * dead. That flag is gone. The PLAYING hold now toggles THIS bitset at
 * `lk_record_current(c)`, the PLAYING pip draws from the same bit, and the
 * LIKED row's count is `lk_liked_count`. One fact, one home.
 *
 * WHICH RECORD (the honest part). A like names a RECORD index; PLAYING knows
 * a (release, track) transport entry. The map between them is `pica_record_at`
 * over the mounted image, i.e. pica's reader, which this build keeps in
 * src/pack.c — so the core does NOT derive it and does NOT accept a lookalike
 * (a crate row is a RELEASE, not a record; using it as an index would toggle
 * an unrelated song's bit and nothing would say so). The catalog owner NAMES
 * the record instead:
 *
 *   lk_record_bind(c, record_index)   "the transport's current entry IS record
 *                                    record_index" — LK_USER_ERR_RANGE for an
 *                                    index outside [0, LK_USER_LIKED_RECORDS),
 *                                    and NOTHING is written on a refusal
 *   lk_record_current(c)             that index, or -1 while UNNAMED
 *   lk_record_unbind(c)              forget it (a moved transport entry)
 *
 * An UNNAMED record is a named refusal, never a guess: the hold answers
 * LK_REASON_NO_CATALOG ("NO CATALOG MAP") and writes no bit, and the PLAYING
 * pip draws nothing because nothing is known — the same discipline as the
 * UNTIMED history session that refuses to invent an epoch.
 *
 * WHY THE PLAYLIST ENTRIES ARE WEAVER ENTRIES. A playlist is an ORDER over
 * catalog references, and this core already has exactly one ordering concept
 * for the transport: weaver's queue (`weaver/docs/FORMAT.md` — 6-byte
 * (release_id, track_no) entries, 64 of them, one cursor, three repeat modes).
 * A playlist therefore stores the SAME 6-byte entry and is played by LOADING it
 * into a weaver queue (`lk_playlist_load`), which copies entry by entry through
 * weaver's own `weaver_append`. There is no second ordering model, no second
 * cursor, and no second definition of "the next track": the playlist is a
 * reference list and weaver owns what "next" means.
 *
 * SCOPING NOTE (why this header names `struct weaver_queue` and nothing else).
 * The type is only FORWARD-DECLARED here, so this header needs no weaver
 * include and no pica include: `src/user.c` is the TU that includes
 * <weaver/weaver.h> and the caller hands over a queue it owns. (The contract
 * for this stage excluded `src/pack.c`, whose header comment still says it is
 * "the one TU that includes <weaver/weaver.h>". It now has a second; the
 * comment there is stale by one sentence and is NOT edited from here.)
 *
 * THE CLOCK IS THE HOST'S, AND IT IS AN EVENT. The core has no clock
 * (AGENTS.md §2: "the tick IS the clock", and a wall-clock read is a host job
 * — LEAFOS D1). A HISTORY session carries epoch seconds, so the host supplies
 * them through `lk_time_set(epoch_s)`:
 *
 *   - it SATURATES: an epoch past what a u32 can hold is stored as UINT32_MAX
 *     rather than wrapping into 1970;
 *   - it REFUSES a NON-MONOTONIC BACKWARDS JUMP (LK_USER_ERR_STALE) and writes
 *     nothing — a clock adjusted backwards must not reorder history;
 *   - a session that began with NO host time is recorded as UNTIMED
 *     (`untimed = 1`, start_s = end_s = 0) and is NEVER stamped with a guessed
 *     epoch. 0 is "no reading", not "1970-01-01T00:00:00Z".
 *
 * THE SESSION BOUNDARY (the decided rule). A session ends after 30 minutes
 * with no playback advance. The core measures that on ITS OWN clock — a
 * TICK-COUNT gap — because that is the only clock it has:
 *
 *   LK_USER_SESSION_GAP_S      1800   (30 minutes, the rule in seconds)
 *   LK_USER_SESSION_GAP_TICKS  108000 (1800 s x 60 Hz, the rule in ticks)
 *
 * `src/user.c` static-asserts that the tick form is exactly the second form
 * times LK_TICK_HZ: the gap is CONVERTED at the fixed tick rate, never assumed
 * to be some round number of ticks. The host clock observes the same boundary
 * — a reading that is LK_USER_SESSION_GAP_S or more past the epoch of the
 * session's LAST PLAYBACK ADVANCE also ends it (a core that was not ticking
 * still had time pass). The end recorded there is `last advance + 1800 s`: the
 * rule APPLIED at the last evidence, which is what the tick path records too,
 * to within a tick. It is neither the reading that noticed the gap (a host
 * polled an hour late must not stretch the session to an hour) nor the previous
 * reading (a host polled second-by-second must not shorten it).
 *
 * A SESSION THAT OPENED BEFORE ANY HOST TIME IS STILL ENDED BY THE HOST CLOCK,
 * because the alternative is a session that no HISTORY can ever show: its start
 * has no epoch to measure from, so the FIRST accepted reading ANCHORS it (once)
 * and the gap runs from there. Anchoring does not make it timed — the record
 * stays `untimed = 1` with start_s = end_s = 0 — it only gives the boundary a
 * reference.
 *
 * INTEGER ONLY, NO HEAP, NO FLOAT, NO RNG, NO CLOCK READ (AGENTS.md §2). The
 * state lives in the arena tail (leafos_core.h `lk_user_mem`, the third region
 * after the medallion snapshot and the mounted catalog), never in a file-scope
 * static, so two cores in one process cannot share a user image.
 */
#ifndef LEAFOS_USER_H
#define LEAFOS_USER_H

#include <stddef.h>
#include <stdint.h>

#include "leafos_core.h"

/* ── The image's header (LK01's shape, LU01's bytes) ────────────────────── */
#define LK_USER_MAGIC0 'L'
#define LK_USER_MAGIC1 'U'
#define LK_USER_MAGIC2 '0'
#define LK_USER_MAGIC3 '1'
#define LK_USER_VERSION 1u

/* ── Capacities (compile-time; nothing here is ever allocated) ──────────── */

/* Playlist slots. Eight is the sector ring's order of magnitude (the HOME ring
 * has six sectors and PLAYLIST is one of them): a slot is 404 B of arena, so
 * the count is a budget, not an accident. */
#define LK_USER_PLAYLISTS 8
/* Entries per playlist — weaver's own WEAVER_CAPACITY, deliberately equal: a
 * playlist that could hold more than the queue could play would be a playlist
 * whose tail is unreachable. `src/user.c` static-asserts the two are equal. */
#define LK_USER_PLAYLIST_MAX 64
/* Name bytes, NUL-padded and NOT required to be NUL-terminated (a 16-byte name
 * fills the field). Compared byte for byte for the duplicate refusal, so
 * "MIX" and "MIX " differ, and two names differing only past byte 15 are the
 * same name — that is what a 16-byte field means. */
#define LK_USER_NAME_BYTES 16
/* LIKED bound: record indices 0..LK_USER_LIKED_RECORDS-1. 256 covers the
 * shipped catalog (213 records) with headroom and costs 32 B. A toggle at or
 * beyond the bound is REFUSED (LK_USER_ERR_RANGE), never modulo-ed onto a
 * different record. */
#define LK_USER_LIKED_RECORDS 256
#define LK_USER_LIKED_BYTES (LK_USER_LIKED_RECORDS / 8)
/* History sessions kept. A ring: when it is full the OLDEST session is
 * overwritten, because a listening history is a recency list and dropping the
 * newest would make it a lie. 64 x 24 B = 1536 B. */
#define LK_USER_HISTORY_MAX 64
/* One entry on the wire: release_id u32 LE, track_no u16 LE — weaver's entry,
 * byte for byte (WEAVER_ENTRY_BYTES is 6, static-asserted in src/user.c). */
#define LK_USER_ENTRY_BYTES 6u

/* ── The session boundary (see the header comment) ──────────────────────── */
#define LK_USER_SESSION_GAP_S 1800u
#define LK_USER_SESSION_GAP_TICKS 108000u /* = 1800 s x LK_TICK_HZ (60) */

/* ── Status codes: every verb returns one of these, never a bare bool ───── */
#define LK_USER_OK 0
#define LK_USER_ERR_ARG (-1)     /* NULL core / NULL buffer / bad argument    */
#define LK_USER_ERR_SMALL (-2)   /* the caller's buffer is too small          */
#define LK_USER_ERR_FULL (-3)    /* no free playlist slot, or 64 entries      */
#define LK_USER_ERR_RANGE (-4)   /* index/position outside its bound          */
#define LK_USER_ERR_DUP (-5)     /* a live playlist already has that name     */
#define LK_USER_ERR_EMPTY (-6)   /* no live playlist at that slot             */
#define LK_USER_ERR_MAGIC (-7)   /* the 4-byte magic is not "LU01"            */
#define LK_USER_ERR_VERSION (-8) /* an image version this build does not know */
#define LK_USER_ERR_CRC (-9)     /* the crc32 does not cover the bytes        */
#define LK_USER_ERR_LENGTH (-10) /* the header's length or a field disagrees  */
#define LK_USER_ERR_STALE (-11)  /* lk_time_set: a backwards clock, ignored   */
/* Two BUILD gaps, named rather than hidden — both are the same missing piece
 * (the pica catalog reader, which lives behind src/pack.c):
 *
 *   NO_QUEUE  the transport's queue is private to src/pack.c, so a screen has
 *             no queue to push a playlist into. A LOAD therefore refuses by
 *             NAME instead of pretending, and the panel says "NO QUEUE".
 *   NOMAP     LIKED is a bitset over RECORD index and this build has no
 *             record -> (release, track) map outside pack.c, so the LIKED row
 *             reports its count and refuses its load by name.
 *
 * Both close with one accessor each in src/pack.c; docs/RADIAL_OS.md §13 says
 * which. They exist as codes so no caller can mistake either for a normal
 * refusal (`OUT OF RANGE` would send a reader hunting for a bad index). */
#define LK_USER_ERR_NO_QUEUE (-12)
#define LK_USER_ERR_NOMAP (-13)

/* The one source of the words: the panel line and a host's log both read it.
 * "" for LK_USER_OK, "UNKNOWN USER STATUS" for a code that is not one here. */
const char *lk_user_status_name(int32_t status);

/* ── The wire's regions (pinned below, and by src/user.c against the core) ─ */
#define LK_USER_HEAD_BYTES 10u /* magic 4 | version 2 | payload len 4 */
#define LK_USER_OFF_LIKED 0u
#define LK_USER_PLAYLIST_BYTES                                                 \
  (LK_USER_NAME_BYTES + 2u + 1u + 1u + (LK_USER_PLAYLIST_MAX * 6u)) /* 404 */
#define LK_USER_OFF_PLAYLISTS                                                  \
  (LK_USER_OFF_LIKED + LK_USER_LIKED_BYTES)                                 /* 32 */
#define LK_USER_SESSION_BYTES 24u /* 4 + 4 + 6 + 6 + 1 + 3 */
#define LK_USER_OFF_HISTORY                                                    \
  (LK_USER_OFF_PLAYLISTS + (LK_USER_PLAYLISTS * LK_USER_PLAYLIST_BYTES))     \
  /* 32 + 3232 = 3264 */
#define LK_USER_PAYLOAD_BYTES                                                  \
  (LK_USER_OFF_HISTORY + (LK_USER_HISTORY_MAX * LK_USER_SESSION_BYTES))      \
  /* 3264 + 1536 = 4800 */
#define LK_USER_IMAGE_BYTES                                                    \
  (LK_USER_HEAD_BYTES + LK_USER_PAYLOAD_BYTES + 4u) /* 4814 */

/* Session flag bits (byte 20 of a session record). */
#define LK_USER_SESSION_UNTIMED 0x01u /* no host time: start/end are NOT epochs */

/* One (release_id, track_no) pair: a REFERENCE into the catalog, packed to the
 * 6 bytes weaver's entry costs so a playlist and a queue agree byte for byte.
 * Written and read field by field; the packing is what makes the two layouts
 * the same size, not a licence to memcpy a struct at a wire. */#if defined(__GNUC__) || defined(__clang__)
#define LK_USER_PACKED __attribute__((packed))
#else
#error "leafos_user needs __attribute__((packed)): the 6-byte entry is the wire"
#endif
typedef struct {
  uint32_t release_id;
  uint16_t track_no;
} LK_USER_PACKED lk_user_entry_t;

/* A playlist as the READ side sees it: the name bytes (NUL-padded, not
 * necessarily NUL-terminated) and how many entries it holds. No entries: an
 * entry is read with lk_playlist_entry, so nothing hands out a pointer into
 * core state. */
typedef struct {
  char name[LK_USER_NAME_BYTES];
  uint16_t count;
  uint8_t live; /* 0 = the slot is free (name and entries are meaningless) */
  uint8_t _pad;
} lk_user_playlist_info_t;

/* A recorded session. `untimed` is the whole point of the type: 1 means NO host
 * time was set when the session began, so start_s and end_s are 0 because they
 * are UNKNOWN — never because the session happened in 1970. */
typedef struct {
  uint32_t start_s; /* host epoch seconds, valid only when untimed == 0 */
  uint32_t end_s;
  lk_user_entry_t first; /* the entry the session opened on */
  lk_user_entry_t last;  /* the entry it was on when it ended           */
  uint8_t untimed;
  uint8_t _pad[3];
} lk_user_session_t;

/* ── The in-core record (the arena tail region, never a wire format) ─────── */
typedef struct {
  uint8_t name[LK_USER_NAME_BYTES];
  uint16_t count;
  uint8_t live;
  uint8_t _pad;
  lk_user_entry_t e[LK_USER_PLAYLIST_MAX];
} lk_user_playlist_t;

typedef struct {
  /* The host clock (lk_time_set). time_s is meaningful only when
   * time_known != 0; 0 with time_known == 0 is "no reading", not 1970.
   * time_tick is the core's own tick index WHEN time_s was accepted: the
   * epoch NOW is time_s advanced by (tick - time_tick)/LK_TICK_HZ, which is
   * how a session that outlives one lk_time_set still gets an honest end
   * without reading a clock (AGENTS.md §2 — the tick IS the clock). */
  uint32_t time_s;
  uint32_t time_tick;
  uint8_t time_known;
  uint8_t session_open;  /* 1 = a session is in progress */
  uint8_t session_timed; /* 1 = session_start_s came from the host clock */
  uint8_t session_anchor; /* 1 = the host clock has a reference for the gap:
                             set when the session opens with a reading known
                             and, for a session that opened UNTIMED, by the
                             first reading that arrives afterwards (ONCE — a
                             host that polls must not restart the clock).
                             Transient, never persisted. */
  uint32_t session_start_s;
  uint32_t session_start_tick;
  uint32_t session_last_tick; /* the tick of the last playback advance */
  uint32_t session_last_s;    /* the epoch at that advance (0 = no clock yet) */
  int32_t session_index;      /* transport position at that advance, -1 = none */
  lk_user_entry_t session_first;
  lk_user_entry_t session_last;
  uint16_t hist_count; /* sessions recorded, 0..LK_USER_HISTORY_MAX */
  uint16_t hist_next;  /* ring write position */
  uint8_t liked[LK_USER_LIKED_BYTES];
  lk_user_playlist_t pl[LK_USER_PLAYLISTS];
  lk_user_session_t hist[LK_USER_HISTORY_MAX];
  /* ── WHICH RECORD the like gesture is about (v0.16.1) ──────────────────
   * NOT part of the image and never on the wire: "WHICH record" asks for the
   * address a like lands on, this is where it is kept, and it is VALIDATED
   * against the transport (below) rather than trusted. Four small fields, not
   * a new arena region.
   *
   * `rec_bound` is 0 = UNNAMED, and the region starts zeroed, so a fresh core
   * needs no init for it (the one value zero cannot hold is "record 0", which
   * it does not have to: 0 means unused, and record 0 is `rec_index == 0` with
   * `rec_bound == 1`). `rec_release` / `rec_track` are the transport ENTRY the
   * name was made for, and they are what makes a stale name impossible: a
   * mount, an unmount, a NEXT, a BROWSE move and a playlist LOAD all change
   * the transport's current entry, so the name stops validating the moment the
   * user is on anything else — with no unbind call anywhere on those paths. */
  uint8_t rec_bound;
  uint8_t rec_pad[3];
  int32_t rec_index;   /* record index 0..LK_USER_LIKED_RECORDS-1       */
  int32_t rec_release; /* release_id of the entry it was named FOR (-1 none) */
  int32_t rec_track;   /* track_no of that entry (-1 none)                   */
} lk_user_state_t;

/* The region itself: past the mounted catalog's state (leafos_core.h
 * lk_user_mem). NULL for a NULL core. A pure address — no render, no tick. */
static inline lk_user_state_t *lk_user_state(lk_core *c) {
  uint8_t *p = lk_user_mem(c);
  if (p == 0)
    return 0;
  return (lk_user_state_t *)(void *)p;
}

/* ── Lifecycle (called by src/tick.c, not by a host) ──────────────────────
 *
 * `lk_user_reset` zeroes the region and establishes the one value zero cannot:
 * an EMPTY image is a real state (no likes, no playlists, no sessions, no host
 * time), and the arena tail is not zeroed by the carve, so it is established
 * here rather than assumed — the same reason lk_pack_reset exists.
 * `lk_user_tick` is the once-per-tick observer: it notices a transport move
 * (one playback advance) and the session boundary (the tick-count gap). It runs
 * inside lk_tick, so a frame stays a pure function of state (AGENTS.md D5). */
void lk_user_reset(lk_core *c);
void lk_user_tick(lk_core *c);

/* ── The host clock: one event, saturating, monotonic ─────────────────────
 *
 * `epoch_s` is UNIX epoch SECONDS as the HOST reads them (a device RTC, the
 * browser's Date.now()/1000). The core never reads a clock: it stores the last
 * value a host handed it and stamps a session from it.
 *
 *   epoch_s < 0                  LK_USER_ERR_RANGE, nothing written (there is
 *                                no epoch before 1970 in this model)
 *   epoch_s > UINT32_MAX         SATURATES to UINT32_MAX, LK_USER_OK (a clock
 *                                past 2106 is stored as "the latest second
 *                                this image can carry", never wrapped)
 *   epoch_s < time_s (known)     LK_USER_ERR_STALE, nothing written — a clock
 *                                adjusted backwards must not reorder history
 *   a session open and this reading >= its last advance + LK_USER_SESSION_GAP_S:
 *                                the session is closed FIRST (see the boundary
 *                                rule above). A session that opened with no host
 *                                time is ANCHORED by the first reading instead
 *                                and closes on a later one; it keeps its
 *                                untimed start either way
 *
 * THE EPOCH NOW IS DERIVED, NOT READ. An accepted reading stores the epoch AND
 * the tick index it arrived at; the core's answer to "what time is it" is
 * `time_s + (tick - time_tick) / LK_TICK_HZ`, saturating at UINT32_MAX. That is
 * why one lk_time_set is enough for a long session and why a session's END is
 * the last evidence advanced by the ticks that actually ran, never
 * `start + 1800` (nobody measured that). A host that wants to-the-second ends
 * calls it whenever it likes; a host that calls it once still gets an honest,
 * bounded answer.
 *
 * A host that never calls it is not broken: sessions record as UNTIMED. */
int32_t lk_time_set(lk_core *c, int64_t epoch_s);

/* 0 until the first accepted lk_time_set, then 1. `lk_time_now` returns the epoch
 * this core would stamp RIGHT NOW — the accepted reading advanced by the ticks
 * that have run since, at the fixed rate (see THE EPOCH NOW IS DERIVED above) —
 * and 0 when nothing was ever set, which is why `lk_time_known` exists: read it
 * first, or 0 is ambiguous between "1970" and "no reading". */
int lk_time_known(const lk_core *c);
uint32_t lk_time_now(const lk_core *c);

/* ── LIKED: a bounded bitset over record index ────────────────────────────
 *
 * `lk_liked` is 1/0 for a record index in [0, LK_USER_LIKED_RECORDS) and 0 for
 * anything outside it (an unliked record and an index past the bound read the
 * same, because a read cannot refuse).
 * `lk_liked_toggle` flips one bit and returns LK_USER_OK, or
 * LK_USER_ERR_RANGE for an index < 0 or >= LK_USER_LIKED_RECORDS — a refused
 * toggle writes NOTHING (no bit moves, no other bit moves either).
 * `lk_liked_mask(word)` reads bits 32*word..32*word+31 (word 0..7); a word
 * outside that range is 0. `lk_liked_count` counts set bits.
 *
 * A toggle is a XOR: toggling the same index twice restores the byte exactly,
 * which is what makes it idempotent across a save -> load (tests/test_user_image.c
 * proves it byte for byte). */
int32_t lk_liked(const lk_core *c, int32_t record_index);
int32_t lk_liked_toggle(lk_core *c, int32_t record_index);
uint32_t lk_liked_mask(const lk_core *c, int32_t word);
int32_t lk_liked_count(const lk_core *c);

/* ── WHICH record: the address a like is written to ───────────────────────
 *
 * `lk_liked_toggle` takes a record index and the PLAYING hold does not have
 * one: it has the transport's current (release_id, track_no) entry. The map
 * from that entry to a record index is `pica_record_at` over the mounted
 * image — pica's reader, which this build keeps behind src/pack.c — so it is
 * NOT derivable here and is not guessed. The party that owns the catalog
 * NAMES it:
 *
 *   lk_record_bind(c, record_index)
 *       "the record the transport is on is `record_index`". LK_USER_OK, or
 *       LK_USER_ERR_ARG for a NULL core, or LK_USER_ERR_RANGE for an index
 *       outside [0, LK_USER_LIKED_RECORDS). A refused bind writes NOTHING, so
 *       a bad index cannot leave a half-set address behind.
 *   lk_record_current(c)
 *       that index, or -1 while the record is UNNAMED (and for a NULL core).
 *       Pure read: no render, no tick, no allocation.
 *   lk_record_unbind(c)
 *       forget it.
 *
 * THE NAME IS VALIDATED, NOT TRUSTED — this is what makes it safe to name it
 * once. A bind records the transport ENTRY it was made for (release_id,
 * track_no) beside the index, and every read compares that pair with the entry
 * the transport is on NOW (`lk_queue_release` / `lk_queue_track`). Anything
 * that moves the transport — NEXT / PREV, a BROWSE move or an absolute select,
 * a released change, a playlist LOAD, a mount, an unmount — therefore
 * invalidates the name BY ITSELF: `lk_record_current` answers -1 and the hold
 * refuses NO CATALOG MAP. There is no list of "paths that must remember to
 * unbind", which is the class of bug the old shape invited: a like written
 * onto the record the user just left.
 *
 * WHY THE HOLD REFUSES INSTEAD OF FALLING BACK TO A CRATE ROW: a crate row is
 * a RELEASE (a set of records), so toggling "bit = row" would silently like a
 * different song — and a like is persisted, so the lie would outlive the
 * session. The driver sees LK_REASON_NO_CATALOG, the hub says NO CATALOG MAP,
 * and no byte of the image moves.
 *
 * WHO CALLS IT. Today: a HOST, through the module's own exports
 * (`lk_wasm_record_bind`, and `lk_wasm_record` to read the answer back), which
 * is what lets the published artefact show a liked record on PLAYING. On the
 * DEVICE the caller has to be `src/pack.c` (the file that owns pica and knows
 * the record ordinal `enumerate_releases` already walks), which this stage's
 * contract excludes: that one call is OPEN, and until it lands a device hold
 * refuses by name rather than writing a like onto an unnamed record
 * (docs/RADIAL_OS.md §13, gap 2).
 */
int32_t lk_record_current(const lk_core *c);
int32_t lk_record_bind(lk_core *c, int32_t record_index);
void lk_record_unbind(lk_core *c);

/* ── Playlists: name, delete, append, remove, move, and play ──────────────
 *
 * A SLOT is live or free. `lk_playlist_create` claims the lowest free slot,
 * stores up to LK_USER_NAME_BYTES name bytes (a longer name is TRUNCATED to
 * the field — a name is a label, and this is the one place truncation is the
 * contract rather than a silent loss; it returns the slot index), and refuses
 * with LK_USER_ERR_DUP when a LIVE playlist already carries those bytes (byte
 * for byte, NUL-padded) and LK_USER_ERR_FULL when no slot is free.
 *
 * Every other verb returns LK_USER_OK, or LK_USER_ERR_EMPTY for a slot that is
 * not live, or LK_USER_ERR_RANGE for an index outside its bound. They are
 * ATOMIC: a refusal writes nothing.
 *
 *   append(idx, release_id, track_no)  at the end; LK_USER_ERR_FULL at 64
 *   remove(idx, pos)                   pos in [0, count); order preserved
 *   move(idx, from, to)                both in [0, count); the set is
 *                                      preserved exactly (nothing lost,
 *                                      nothing duplicated)
 *   delete(idx)                        the slot becomes free again
 *
 * `lk_playlist_load` PLAYS a playlist: it REPLACES `*q` with the playlist's
 * entries in the playlist's order, through weaver's own append, so the queue's
 * cursor starts at 0 and weaver decides what "next" means. repeat, shuffle and
 * seed are KEPT across the load (a load is not a settings reset — weaver.h),
 * and a refusal leaves `*q` exactly as it was: the queue is built in a local
 * and assigned only on success. Refusals: LK_USER_ERR_ARG (NULL queue or
 * core), LK_USER_ERR_EMPTY (not a live playlist), LK_USER_ERR_FULL (weaver
 * refused an entry — impossible while the two capacities agree, and refused
 * rather than ignored if a pin ever makes them disagree).
 *
 * The name/entry readers copy OUT; nothing points into core state. */
int32_t lk_playlist_create(lk_core *c, const char *name, uint32_t len);
int32_t lk_playlist_delete(lk_core *c, int32_t idx);
int32_t lk_playlist_append(lk_core *c, int32_t idx, uint32_t release_id,
                           uint16_t track_no);
int32_t lk_playlist_remove(lk_core *c, int32_t idx, uint16_t pos);
int32_t lk_playlist_move(lk_core *c, int32_t idx, uint16_t from, uint16_t to);
int32_t lk_playlist_count(const lk_core *c);
int32_t lk_playlist_len(const lk_core *c, int32_t idx);
int32_t lk_playlist_info(const lk_core *c, int32_t idx,
                         lk_user_playlist_info_t *out);
int32_t lk_playlist_entry(const lk_core *c, int32_t idx, uint16_t pos,
                          lk_user_entry_t *out);
/* Forward declaration at FILE scope, deliberately: `weaver_queue_t` is weaver's
 * typedef for `struct weaver_queue` (weaver/weaver.h), and naming it here keeps
 * this header free of weaver's and pica's includes while still type-checking
 * every call. src/user.c includes weaver.h; a caller that wants to BUILD the
 * queue it passes includes it too. */
struct weaver_queue;
int32_t lk_playlist_load(const lk_core *c, int32_t idx, struct weaver_queue *q);

/* ── Playback advance, and HISTORY sessions ───────────────────────────────
 *
 * `lk_playback_advance` is the model's INPUT: the player moved to
 * (release_id, track_no). It opens a session when none is open, extends the
 * open one, and is the only thing that keeps a session alive — a session ends
 * LK_USER_SESSION_GAP_TICKS ticks after the last advance (see the header
 * comment), which lk_user_tick measures. The transport cursor is observed too:
 * when the mounted queue's playback position changes between ticks, lk_user_tick
 * calls this same path with the entry under the cursor, so a host driving
 * NEXT/PREV does not have to duplicate the call. No UI draws either one yet.
 *
 * `lk_history_count` is the sessions recorded (0..LK_USER_HISTORY_MAX) and
 * `lk_history_get` copies one out, index 0 = the OLDEST surviving session.
 * A session in progress is NOT in the list: it has no end yet. */
int32_t lk_playback_advance(lk_core *c, uint32_t release_id, uint16_t track_no);
int32_t lk_history_count(const lk_core *c);
int32_t lk_history_get(const lk_core *c, int32_t idx, lk_user_session_t *out);

/* The same record, NEWEST FIRST: index 0 is the most recent surviving session
 * (index count-1 is the oldest). This is the order HISTORY draws
 * (src/screens_history.c), and it is a READ order only — the image is still
 * written in AGE order (lk_user_save), so the wire does not move.
 * LK_USER_ERR_RANGE for an index outside [0, count); LK_USER_ERR_ARG for a
 * NULL out. */
int32_t lk_history_get_recent(const lk_core *c, int32_t idx,
                              lk_user_session_t *out);

/* ── A session's timestamp, as text (the HISTORY screen's stamp) ──────────
 *
 * "YYYY-MM-DD HH:MM" (UTC) for a TIMED session, and the literal "UNTIMED" for
 * one that opened before any host clock — which is the whole point of the flag
 * (the session's 0/0 epochs are UNKNOWN, never 1970). It is never "00:00": an
 * untimed session and a session that began at midnight UTC must not draw the
 * same, and tests/test_screens_lists.c asserts exactly that pair.
 *
 * Integer only, no libm, no libc: the civil date comes from a day count, not
 * from a `struct tm`. Returns the byte count written, or 0 for a NULL out / a
 * cap <= 0 (and then not one byte is written). A string is never truncated into
 * a half date: cap that cannot hold the stamp is 0. */
int32_t lk_history_stamp(const lk_user_session_t *s, char *out, int32_t cap);

/* ── Persistence: a caller buffer, a size query, named refusals ────────────
 *
 * `lk_user_image_size()` is LK_USER_IMAGE_BYTES — a constant, because every
 * region is fixed-capacity: the image does not grow with its contents, so a
 * host can size its flash slot once.
 *
 * `lk_user_save` writes the image into `out` (cap `cap`) and reports the
 * needed size in `needed` (when it is not NULL). The discipline is pica's and
 * weaver's, restated so a caller needs no third idiom:
 *   out == NULL && cap == 0   size query: LK_USER_OK, `*needed` set, NOT ONE
 *                             byte written
 *   LK_USER_ERR_SMALL         cap < needed: `*needed` written, and not one
 *                             image byte
 *   LK_USER_ERR_ARG           NULL core, or out == NULL with cap != 0
 *
 * `lk_user_load` parses an image. Every check happens BEFORE a byte of core
 * state is written, so a refusal leaves the core EXACTLY as it was:
 *   LK_USER_ERR_MAGIC     the 4-byte magic is not "LU01"
 *   LK_USER_ERR_VERSION   a version this build does not know (a NEWER image is
 *                         the interesting case: the core must not guess at a
 *                         layout it was not built for)
 *   LK_USER_ERR_LENGTH    the header's payload length is not the one payload
 *                         size this build writes, or `len` is short of the
 *                         image, or a field in the payload disagrees with its
 *                         own region (a playlist count past 64, a live flag
 *                         that is not 0/1, a session flag byte with a bit this
 *                         build does not know)
 *   LK_USER_ERR_CRC       the crc32 does not cover the bytes
 * A load REPLACES the whole user image: it is a resume, not a merge. An open
 * session is dropped rather than closed, because the image carries no session
 * in progress and stamping one from a resume would invent an end time.
 *
 * The image is written and read field by field, so it is the same bytes on
 * every ABI. `lk_user_save` twice without a change is byte-identical, and
 * save -> load -> save is byte-identical (tests/test_user_image.c pins both). */
uint32_t lk_user_image_size(void);
int32_t lk_user_save(const lk_core *c, uint8_t *out, uint32_t cap,
                     uint32_t *needed);
int32_t lk_user_load(lk_core *c, const uint8_t *in, uint32_t len);

/* ── Pinned geometry: an image that moves is a format change, said out loud ─ */
#if defined(__cplusplus)
#define LK_USER_PIN(cond, msg) static_assert(cond, msg)
#else
#define LK_USER_PIN(cond, msg) _Static_assert(cond, msg)
#endif

LK_USER_PIN(sizeof(lk_user_entry_t) == LK_USER_ENTRY_BYTES,
            "user: an entry is 6 bytes (weaver's entry, docs/FORMAT.md §3)");
LK_USER_PIN(LK_USER_LIKED_BYTES == 32u,
            "user: 256 records of LIKED are 32 bytes");
LK_USER_PIN(LK_USER_PLAYLIST_BYTES == 404u,
            "user: a playlist is name 16 + count 2 + live 1 + pad 1 + 384");
LK_USER_PIN(LK_USER_SESSION_BYTES == 24u,
            "user: a session is start 4 + end 4 + first 6 + last 6 + flags 1 "
            "+ pad 3");
LK_USER_PIN(LK_USER_OFF_LIKED == 0u, "user: LIKED is region 0");
LK_USER_PIN(LK_USER_OFF_PLAYLISTS == 32u,
            "user: playlists start at 32 (LIKED's end)");
LK_USER_PIN(LK_USER_OFF_HISTORY == 3264u,
            "user: history starts at 3264 (32 + 8 x 404)");
LK_USER_PIN(LK_USER_PAYLOAD_BYTES == 4800u,
            "user: the payload is 3264 + 64 x 24");
LK_USER_PIN(LK_USER_IMAGE_BYTES == 4814u,
            "user: the image is head 10 + payload 4800 + crc 4");
LK_USER_PIN(LK_USER_HEAD_BYTES == 10u,
            "user: the head is magic 4 + version 2 + length 4 (LK01's shape)");
LK_USER_PIN(LK_USER_SESSION_GAP_TICKS == 108000u,
            "user: the 30-minute session gap is 108000 ticks at 60 Hz");

#endif /* LEAFOS_USER_H */
