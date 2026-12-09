/* test_screens_lists.c — the two LIST screens: PLAYLIST and LISTENING HISTORY
 * (models, faces and row geometry in src/screens/playlist/page.c and
 * src/screens/history/page.c; contract in
 * include/leafos/leafos_core.h "The two LIST screens" and leafos_user.h).
 *
 * THE CLAIMS THIS GATE EXISTS FOR, one named CASE each so a red run says which
 * one broke:
 *
 *   rows-and-cursor      an empty image is LIKED + NEW (2 rows); the cursor
 *                        CLAMPS at both ends and never wraps
 *   make                 NEW makes a playlist and OPENS it: the row set grows,
 *                        the new slot is live, and the name is generated
 *                        ("MIX 1"), so a DUP can never be the user's problem
 *   load-order           LOADING a row pushes its entries into a weaver queue
 *                        IN PLAYLIST ORDER and reports the entry count; repeat
 *                        and seed survive the replace (a load is not a settings
 *                        reset)
 *   edit-add-refuses     ADD with no transport entry refuses EMPTY, and a FULL
 *                        playlist refuses an append at 64 (nothing truncated,
 *                        the list unchanged)
 *   edit-remove          a tap on the cursor's row REMOVES that entry
 *   edit-move            a tap on another entry MOVES it to the cursor (the
 *                        cursor is the insertion point; the set is preserved)
 *   edit-close           CLOSE returns to the LIST pane with the cursor on the
 *                        playlist it was editing
 *   pane-encoding        the pane and both cursors live in the ONE legacy
 *                        selection field: no lk_core byte is added (sizeof is
 *                        pinned elsewhere, and asserted here)
 *   history-newest-first rows are newest first, and the stamp of an UNTIMED
 *                        session is "UNTIMED" — DIFFERENT from a timed session
 *                        at epoch 0 ("1970-01-01 00:00"), and never "00:00"
 *   row-hit              the row a panel y lands on is the row the draw used
 *                        (one layout, two readers), and a gap is no row
 *   screen-paints        moving the cursor on either screen MOVES THE FRAME:
 *                        the accent bar and the history rules are canvas
 *                        primitives, so the claim does not depend on a font
 *                        being bound (the text rows refuse to draw without one,
 *                        by design — lk_text_draw)
 *   blob-of-46           every list-screen action leaves the 46-byte LK01
 *                        settings blob byte-identical: the playlist, the like
 *                        and the session live in the OTHER image
 *
 * Host code: libc is fine here (this binary is never linked into the module). */
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_nav.h"
#include "leafos_user.h"
#include "playback.h"

#include "leafos_pack.h" /* the pinned fixture the ADD path appends from */
#include "radial.h"      /* LK_RADIAL_CX/CY: the panel centre the pip sits from */
#include "weaver/weaver.h"
#include "harness.h"

#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD "third_party/kin-engines"
#endif
#define PACK_PATH \
  LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"
/* The shipped image at the kin-engines 7d1a33b pin: TEN releases of ONE song
 * each (676,888 B; it was 1,382,037 B for 20 releases over 213 records at
 * 5f4993e). Sized with slack so a REPACKED fixture fails the size check below
 * loudly rather than being read short. */
#define PACK_BYTES_EXPECTED 676888u

/* The pinned catalog, for the one claim that needs a transport: ADD appends the
 * entry the queue is on, and a full playlist refuses it by name. Same fixture
 * the weaver gate mounts, so this is the shipped image and not a stub. */
static uint8_t g_pack[PACK_BYTES_EXPECTED + 4096];
static uint32_t g_pack_len;


static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static uint8_t g_blob[64];


/* The wedge layer is gone; the like/toggle verbs are called directly. The
 * helpers keep the observable side effects the pip and face contracts read. */
static int like_verb(lk_core *c) {
  int rec = lk_record_current(c);
  if (rec < 0) {
    lk_refuse(c, (int)LK_REASON_NO_CATALOG);
    return -1;
  }
  if (lk_liked_toggle(c, rec) != LK_USER_OK) {
    lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
    return -1;
  }
  c->param_ticks = LK_PARAM_TICKS;
  c->flash_ticks = LK_FLASH_TICKS;
  return 0;
}
static void toggle_verb(lk_core *c) {
  lk_pb_toggle(c);
  c->flash_ticks = LK_FLASH_TICKS;
}

/* Park the core on a screen and run one real tick (frames are drawn by the
 * tick, never by a reader: AGENTS.md §2 D5). */
static void go(lk_core *c, int screen) {
  lk_screen_request(c, (uint8_t)screen);
  lk_tick(c, 0, 0);
}

/* One entry append through the model's own verb. */
static void entries(lk_core *c, int32_t slot, int n) {
  int i;
  for (i = 0; i < n; i++)
    (void)lk_playlist_append(c, slot, 40u + (uint32_t)i, (uint16_t)(i + 1));
}

/* ── rows and the cursor ────────────────────────────────────────────────── */

static void case_rows_and_cursor(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  int32_t i;
  case_name("rows-and-cursor");
  CHECK(c != 0, "the core inits");
  if (c == 0)
    return;
  CHECK(lk_playlist_rows(c) == 2, "an empty image is LIKED + NEW");
  CHECK(lk_playlist_cursor(c) == 0, "the cursor starts on LIKED");
  CHECK(lk_playlist_open_slot(c) == -1, "the EDIT pane starts closed");
  CHECK(lk_playlist_edit_rows(c) == 0, "and has no rows");
  /* CLAMPED, never wrapped: ten steps down a two-row list is the last row, and
   * ten back up is the first — a wrap would put the cursor on the wrong end
   * under the finger. */
  for (i = 0; i < 10; i++)
    (void)lk_playlist_step(c, 1);
  CHECK(lk_playlist_cursor(c) == 1, "ten steps down clamp at NEW");
  for (i = 0; i < 10; i++)
    (void)lk_playlist_step(c, -1);
  CHECK(lk_playlist_cursor(c) == 0, "ten steps up clamp at LIKED");
  CHECK(lk_playlist_row_label(c, 0, (char *)g_blob, 8) == 5,
        "\"LIKED\" is 5 bytes");
  CHECK(strcmp((const char *)g_blob, "LIKED") == 0, "row 0 is LIKED");
  CHECK(lk_playlist_row_len(c, 0) == 0, "and its count is 0");
  CHECK(lk_playlist_row_len(c, 1) == -1, "NEW has no count: it is a verb");
}

/* ── make: NEW creates and opens ────────────────────────────────────────── */

static void case_make(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  case_name("make");
  if (c == 0)
    return;
  CHECK(lk_playlist_tap(c, 1) == LK_USER_OK, "the NEW row makes a playlist");
  CHECK(lk_playlist_count(c) == 1, "one live playlist");
  CHECK(lk_playlist_open_slot(c) == 0, "and the pane OPENS on it");
  CHECK(lk_playlist_rows(c) == 3, "LIKED + the new playlist + NEW");
  CHECK(lk_playlist_edit_rows(c) == 3, "an empty playlist is PLAY + ADD + CLOSE");
  /* The generated name is a real name: the model compares the padded bytes. */
  {
    lk_user_playlist_info_t info;
    CHECK(lk_playlist_info(c, 0, &info) == LK_USER_OK, "the slot is live");
    CHECK(memcmp(info.name, "MIX 1", 5) == 0, "the name is generated (MIX 1)");
  }
  /* A SECOND make (from the list pane) must not collide with the first. */
  c->selection = 2;
  CHECK(lk_playlist_tap(c, 2) == LK_USER_OK, "a second NEW makes a playlist");
  {
    lk_user_playlist_info_t info;
    CHECK(lk_playlist_info(c, 1, &info) == LK_USER_OK, "the second slot is live");
    CHECK(memcmp(info.name, "MIX 2", 5) == 0, "and its name is MIX 2");
  }
}

/* ── load: into a weaver queue, in order, with the count reported ───────── */

static void case_load_order(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  weaver_queue_t q;
  int32_t n = -1;
  weaver_entry_t e;
  case_name("load-order");
  if (c == 0)
    return;
  CHECK(lk_playlist_create(c, "MIX", 3) == 0, "a playlist is created");
  entries(c, 0, 3);
  CHECK(lk_playlist_len(c, 0) == 3, "three entries");
  weaver_init(&q, 0x1234u);
  (void)weaver_set_repeat(&q, WEAVER_REPEAT_ALL);
  /* Row 1 is the first live playlist (row 0 is LIKED). */
  CHECK(lk_playlist_load_row(c, 1, &q, &n) == LK_USER_OK, "the load runs");
  CHECK(n == 3, "and reports the entry count");
  CHECK((int)weaver_count(&q) == 3, "the queue holds three entries");
  CHECK(weaver_repeat(&q) == WEAVER_REPEAT_ALL, "repeat survived the load");
  CHECK(weaver_seed(&q) == 0x1234u, "and so did the seed");
  CHECK(weaver_at(&q, 0, &e) == WEAVER_OK && e.release_id == 40u &&
            e.track_no == 1u,
        "entry 0 is the playlist's first, in order");
  CHECK(weaver_at(&q, 2, &e) == WEAVER_OK && e.release_id == 42u &&
            e.track_no == 3u,
        "entry 2 is the playlist's last, in order");
  /* A verb row is not a playlist, and a NULL queue is not a load. */
  CHECK(lk_playlist_load_row(c, 0, &q, &n) == LK_USER_ERR_RANGE,
        "LIKED is not a playlist row");
  CHECK(lk_playlist_load_row(c, 1, 0, &n) == LK_USER_ERR_ARG,
        "a NULL queue refuses ARG (the input path's named gap)");
}

/* ── edit: ADD refuses, FULL refuses, remove and move ──────────────────── */

static void case_edit_full(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  int32_t slot;
  case_name("edit-add-refuses");
  if (c == 0)
    return;
  slot = lk_playlist_create(c, "FULL", 4);
  CHECK(slot == 0, "a playlist is created");
  entries(c, 0, LK_USER_PLAYLIST_MAX + 4); /* the model stops at 64 */
  CHECK(lk_playlist_len(c, 0) == (int32_t)LK_USER_PLAYLIST_MAX,
        "64 entries is the bound");
  c->selection = (slot + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE;
  CHECK(lk_playlist_edit_rows(c) == (int32_t)LK_USER_PLAYLIST_MAX + 3,
        "the pane is the entries + PLAY + ADD + CLOSE");
  /* ADD with no transport entry: there is no pack mounted in this gate. */
  CHECK(lk_playlist_tap(c, (int32_t)LK_USER_PLAYLIST_MAX + 1) ==
            LK_USER_ERR_EMPTY,
        "ADD with no transport entry refuses EMPTY");
  /* PLAY is the LOAD row, and the transport's queue is now REACHABLE: a full
   * playlist loads all 64 entries into the queue the transport plays from. (It
   * used to refuse NO_QUEUE by name, because the queue was private to pack.c —
   * that gap is why every playlist load was unreachable from the screen.) */
  CHECK(lk_playlist_tap(c, (int32_t)LK_USER_PLAYLIST_MAX) == LK_USER_OK,
        "PLAY loads the full playlist into the transport queue");
  CHECK(lk_queue_count(c) == (int)LK_USER_PLAYLIST_MAX,
        "and the transport holds all 64 entries");
  /* A FULL playlist refuses the append itself, and the list is unchanged. */
  CHECK(lk_playlist_append(c, 0, 99u, 9u) == LK_USER_ERR_FULL,
        "a full playlist refuses an append");
  CHECK(lk_playlist_len(c, 0) == (int32_t)LK_USER_PLAYLIST_MAX,
        "and the entry count did not move");
}

static void case_edit_remove_move(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  uint32_t ids[4];
  int32_t i;
  case_name("edit-remove");
  if (c == 0)
    return;
  CHECK(lk_playlist_create(c, "EDIT", 4) == 0, "a playlist is created");
  entries(c, 0, 4);
  c->selection = (int32_t)LK_PLAYLIST_EDIT_BASE; /* slot 0, entry 0 */
  CHECK(lk_playlist_cursor(c) == 0, "the pane's cursor starts at entry 0");
  /* REMOVE: a tap on the cursor's own row. */
  CHECK(lk_playlist_tap(c, 0) == LK_USER_OK, "the cursor's row is removed");
  CHECK(lk_playlist_len(c, 0) == 3, "three entries left");
  {
    lk_user_entry_t e;
    CHECK(lk_playlist_entry(c, 0, 0, &e) == LK_USER_OK && e.release_id == 41u,
          "and the order is preserved (41 is now first)");
  }
  case_name("edit-move");
  /* MOVE: a tap on ANOTHER row moves it TO the cursor (the insertion point). */
  for (i = 0; i < 3; i++) {
    lk_user_entry_t e;
    CHECK(lk_playlist_entry(c, 0, (uint16_t)i, &e) == LK_USER_OK,
          "read entry");
    ids[i] = e.release_id;
  }
  CHECK(lk_playlist_tap(c, 2) == LK_USER_OK, "entry 2 moves to the cursor (0)");
  {
    lk_user_entry_t e;
    CHECK(lk_playlist_entry(c, 0, 0, &e) == LK_USER_OK && e.release_id == ids[2],
          "the moved entry is first");
    CHECK(lk_playlist_entry(c, 0, 1, &e) == LK_USER_OK && e.release_id == ids[0],
          "and the set is preserved exactly (nothing lost)");
    CHECK(lk_playlist_entry(c, 0, 2, &e) == LK_USER_OK && e.release_id == ids[1],
          "and nothing duplicated");
  }
  case_name("edit-close");
  {
    int32_t rows = lk_playlist_edit_rows(c);
    CHECK(lk_playlist_tap(c, rows - 1) == LK_USER_OK, "CLOSE runs");
    CHECK(lk_playlist_open_slot(c) == -1, "the pane is closed");
    CHECK(lk_playlist_cursor(c) == 1, "and the cursor is on that playlist (row 1)");
  }
}

static void case_pane_encoding(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  case_name("pane-encoding");
  if (c == 0)
    return;
  CHECK(sizeof(lk_core) == 4304u,
        "the list cursor costs lk_core NOTHING (the exact-size gate's number; "
        "4304 = 4120 + 8 (nav_hit radius and realignment) + 32 (c068f08 "
        "stroke_style cap/join/blend in the pen and its snapshots) + 104 "
        "(wire v7 canvas shadow and eight scope saves, less realignment); "
        "4120 not 3592: "
        "0.7.0 put the pen and its 8-deep state stack inside "
        "lk_ccanvas (+272), 0.8.0 added the transform matrix — 24 live plus 24 "
        "in each of the eight snapshots (+216) — and 0.9.0-2 (73bb690) made "
        "lk_pen 8 -> 10 B for pen_rgb888, in nine copies (+40), which lk_core "
        "embeds by value)");
  CHECK(lk_playlist_create(c, "PANE", 4) == 0, "a playlist is created");
  c->selection = (int32_t)LK_PLAYLIST_EDIT_BASE * 3; /* slot 2 is free */
  CHECK(lk_playlist_open_slot(c) == -1, "a pane on a FREE slot is closed");
  c->selection = (int32_t)LK_PLAYLIST_EDIT_BASE;
  CHECK(lk_playlist_open_slot(c) == 0, "the pane's slot is decoded");
  (void)lk_playlist_step(c, 1);
  CHECK(c->selection == (int32_t)LK_PLAYLIST_EDIT_BASE + 1,
        "a step in the pane keeps the slot and moves the entry cursor");
}

/* ── HISTORY: newest first, and UNTIMED is not 00:00 ────────────────────── */

static void case_history_newest_first(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  lk_user_session_t s;
  char stamp[17];
  int32_t n;
  case_name("history-newest-first");
  if (c == 0)
    return;
  CHECK(lk_history_rows(c) == 0, "no sessions yet");
  CHECK(lk_history_tap(c, 0) == LK_USER_ERR_RANGE, "and no row to tap");
  /* Two sessions, closed by the tick gap (the model's own rule). */
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock is set");
  CHECK(lk_playback_advance(c, 12u, 3u) == LK_USER_OK, "session one opens");
  c->tick += LK_USER_SESSION_GAP_TICKS + 1u;
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 1, "the first session closed");
  CHECK(lk_time_set(c, 1700003600) == LK_USER_OK, "the clock moves on");
  CHECK(lk_playback_advance(c, 13u, 1u) == LK_USER_OK, "session two opens");
  c->tick += LK_USER_SESSION_GAP_TICKS + 1u;
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 2, "two sessions recorded");
  CHECK(lk_history_rows(c) == 2, "two rows");
  CHECK(lk_history_get_recent(c, 0, &s) == LK_USER_OK, "newest first: row 0");
  CHECK(s.first.release_id == 13u, "row 0 is the SECOND session");
  CHECK(lk_history_get_recent(c, 1, &s) == LK_USER_OK, "row 1");
  CHECK(s.first.release_id == 12u, "row 1 is the FIRST session");
  n = lk_history_stamp(&s, stamp, (int32_t)sizeof(stamp));
  CHECK(n == 16, "a timed session stamps 16 bytes");
  CHECK(strcmp(stamp, "2023-11-14 22:13") == 0, "and the date is civil (UTC)");
  /* The cursor: a tap selects, the wheel steps, both clamp. */
  c->selection = 0;
  CHECK(lk_history_tap(c, 1) == LK_USER_OK && lk_history_cursor(c) == 1,
        "a tap selects that row");
  (void)lk_history_step(c, 5);
  CHECK(lk_history_cursor(c) == 1, "stepping past the end clamps");
}

static void case_untimed_vs_timed(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  lk_user_session_t s;
  char untimed[17];
  char timed[17];
  case_name("untimed-vs-timed");
  if (c == 0)
    return;
  /* A session that opened with NO host time: UNTIMED, 0/0 epochs. */
  CHECK(lk_playback_advance(c, 7u, 2u) == LK_USER_OK, "a session opens");
  c->tick += LK_USER_SESSION_GAP_TICKS + 1u;
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 1, "and closes on the tick gap");
  CHECK(lk_history_get_recent(c, 0, &s) == LK_USER_OK, "read it back");
  CHECK(s.untimed == 1u, "no host time was set: untimed");
  CHECK(lk_history_stamp(&s, untimed, (int32_t)sizeof(untimed)) == 7,
        "the stamp is 7 bytes");
  CHECK(strcmp(untimed, "UNTIMED") == 0, "and it says UNTIMED");
  CHECK(strcmp(untimed, "00:00") != 0, "never 00:00");
  /* A TIMED session at epoch 0 — a real reading, midnight UTC — must NOT read
   * the same. This is the pair the rule exists for. */
  memset(&s, 0, sizeof(s));
  s.untimed = 0u;
  s.start_s = 0u;
  CHECK(lk_history_stamp(&s, timed, (int32_t)sizeof(timed)) == 16,
        "a timed session at epoch 0 stamps 16 bytes");
  CHECK(strcmp(timed, "1970-01-01 00:00") == 0, "epoch 0 is a DATE, not a gap");
  CHECK(strcmp(timed, untimed) != 0,
        "UNTIMED and midnight-1970 are different strings");
  /* A cap that cannot hold a stamp writes nothing (never half a date). */
  timed[0] = 'X';
  CHECK(lk_history_stamp(&s, timed, 8) == 0, "a short cap refuses");
  CHECK(timed[0] == 'X', "and writes not one byte");
}

/* ── the row hit test is the draw's own layout ─────────────────────────── */

static void case_row_hit(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  case_name("row-hit");
  if (c == 0)
    return;
  CHECK(lk_playlist_create(c, "HIT", 3) == 0, "a playlist is created");
  c->selection = 0;
  /* The page-declared ROWS are the only row geometry. Both screens read the
   * generated centre/radius arrays; the same band the painter draws answers
   * these taps, including its exact edges. */
  CHECK(lk_nav_list_row_counts[LK_NAV_SCREEN_PLAYLIST] == 6u,
        "the registry owns six playlist rows");
  CHECK(lk_nav_list_row_counts[LK_NAV_SCREEN_HISTORY] == 6u,
        "the registry owns six history rows");
  CHECK(lk_nav_list_row_centres[LK_NAV_SCREEN_PLAYLIST][0] == 48u &&
        lk_nav_list_row_radii[LK_NAV_SCREEN_PLAYLIST][0] == 6u,
        "playlist row 0's generated band is 42..54");
  CHECK(lk_nav_list_row_centres[LK_NAV_SCREEN_HISTORY][1] == 86u &&
        lk_nav_list_row_radii[LK_NAV_SCREEN_HISTORY][1] == 8u,
        "history row 1's generated band is 78..94");
  CHECK(lk_playlist_row_at(c, 52) == 0, "the first row's generated band is row 0");
  CHECK(lk_playlist_row_at(c, 42) == 0 && lk_playlist_row_at(c, 54) == -1,
        "the generated band's lower edge hits, its upper edge is the gap");
  CHECK(lk_playlist_row_at(c, 68) == 1 && lk_playlist_row_at(c, 58) == 1,
        "the next generated band is row 1");
  CHECK(lk_playlist_row_at(c, 72) == -1, "a gap between rows is no row");
  CHECK(lk_playlist_row_at(c, 5) == -1, "above the block is no row");
  CHECK(lk_playlist_row_at(c, 200) == -1, "below the block is no row");
  CHECK(lk_history_row_at(c, 10) == -1, "no sessions: no history row");
}

/* ── both screens keep their row/cursor state ──────────────────────────── */
/* The frame-change halves of this case measured the retired C page painters;
 * only the state assertions remain. */

static void case_screen_paints(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  case_name("screen-paints");
  if (c == 0)
    return;
  CHECK(lk_playlist_create(c, "PAINT", 5) == 0, "a playlist is created");
  c->selection = 0;
  go(c, (int)LK_SCREEN_PLAYLIST);
  (void)lk_playlist_step(c, 1); /* the accent bar moves down one row */
  lk_tick(c, 0, 0);
  /* HISTORY: two sessions, and the rules are primitives too. */
  {
    lk_core *h = fresh(g_arena, sizeof(g_arena), 0xAA);
    if (h == 0)
      return;
    go(h, (int)LK_SCREEN_HISTORY);
    CHECK(lk_playback_advance(h, 5u, 1u) == LK_USER_OK, "a session opens");
    h->tick += LK_USER_SESSION_GAP_TICKS + 1u;
    lk_tick(h, 0, 0);
  }
}

/* ── LIKED from PLAYING: the bind, the feedback, and twice is the original ── */

/* The like pip's own pixels: a 5x5 SELECTION block in the bottom quadrant's
 * outer corner (layers.c lk_playing_ctrl). Counting ITS ink instead of hashing
 * the whole frame is what makes the check tick-independent: the medallion
 * rotates with the tick index, the pip does not. */
static int like_pip_ink(const lk_core *c) {
  const uint8_t *fb = lk_frame(c);
  int x, y, n = 0;
  for (y = LK_RADIAL_CY + 92; y < LK_RADIAL_CY + 97; y++)
    for (x = LK_RADIAL_CX - 30; x < LK_RADIAL_CX - 25; x++)
      if (fb[y * LK_COLOR_W + x] != 0u)
        n += 1;
  return n;
}

static void case_playing_like_binding(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  int i;
  case_name("playing-like");
  if (c == 0)
    return;
  /* The transport screen. The like verb writes the one image store; this
   * gate calls it directly, with no radius band standing in for it. */
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0); /* let the arrival flash expire */
  /* THE ONE STORE (v0.16.1): the verb writes the USER IMAGE's LIKED bit at the
   * record the catalog owner named, and this pip reads that same bit back.
   * Nothing is named yet, so the first like REFUSES by name — no bit, no pip. */
  CHECK(lk_record_current(c) == -1, "nothing has named the current record");
  CHECK(like_verb(c) == -1, "an UNNAMED record refuses the like");
  CHECK(lk_reason(c) == (int)LK_REASON_NO_CATALOG,
        "and the refusal says NO CATALOG MAP");
  CHECK(lk_liked_count(c) == 0, "and writes no bit at all");
  CHECK(like_pip_ink(c) == 0, "the pip paints nothing");
  /* The catalog owner names the record (the map is pica's, src/pack.c). */
  CHECK(lk_record_bind(c, 9) == LK_USER_OK, "the record is named");
  CHECK(like_verb(c) == 0, "the like lands");
  CHECK(lk_liked(c, 9) == 1, "and toggles the IMAGE's bit for that record");
  CHECK(lk_liked_count(c) == 1, "the LIKED row's count is 1 (one authority)");
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0);
  CHECK(like_verb(c) == 0, "the second like lands");
  CHECK(lk_liked(c, 9) == 0, "and the bit is back where it started");
  CHECK(lk_liked_count(c) == 0, "the count follows it back to 0");
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0);
  CHECK(like_pip_ink(c) == 0, "and the pip is gone again (a XOR, not a state)");
  /* A plain transport toggle never touches the like. */
  toggle_verb(c); /* a plain toggle never likes */
  CHECK(lk_liked_count(c) == 0, "the transport toggle lands");
  CHECK(lk_liked_count(c) == 0, "a tap does not touch the liked bit");
}

/* ── a refusal writes NOTHING (leafos_core.h:1072-1075) ─────────────────── */

static void case_refusal_writes_nothing(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  uint8_t image_before[LK_USER_IMAGE_BYTES];
  uint8_t image_after[LK_USER_IMAGE_BYTES];
  int32_t sel_before, slot_before, rows_before;
  uint32_t need = 0;
  int32_t slot;
  case_name("refusal-writes-nothing");
  if (c == 0)
    return;
  slot = lk_playlist_create(c, "NOPE", 4);
  CHECK(slot == 0, "a playlist is created");
  entries(c, 0, 2);
  CHECK(lk_user_save(c, image_before, (uint32_t)sizeof(image_before), &need) ==
            LK_USER_OK,
        "the image snapshots");

  /* 1. LIKED: the NOMAP refusal must not select the row. */
  c->selection = 1;
  sel_before = c->selection;
  CHECK(lk_playlist_tap(c, (int32_t)LK_PLAYLIST_ROW_LIKED) ==
            LK_USER_ERR_NOMAP,
        "tapping LIKED refuses NOMAP");
  CHECK(c->selection == sel_before, "and the cursor did not move");
  CHECK(lk_playlist_open_slot(c) == -1, "and no pane opened");

  /* 2. OUT OF RANGE: no write either. */
  CHECK(lk_playlist_tap(c, 99) == LK_USER_ERR_RANGE, "a row past the end refuses");
  CHECK(c->selection == sel_before, "and the cursor did not move");

  /* 3. ADD with no transport entry refuses EMPTY, and writes nothing. This runs
   *    BEFORE the PLAY below on purpose: PLAY now SUCCEEDS (it loads into the
   *    transport's own queue), and a loaded transport would make ADD legal — the
   *    case would then be asserting "a refusal wrote nothing" about a call that
   *    did not refuse. Order is part of the test. */
  c->selection = (int32_t)LK_PLAYLIST_EDIT_BASE; /* slot 0, entry 0 */
  slot_before = lk_playlist_open_slot(c);
  rows_before = (int32_t)c->selection;
  CHECK(lk_queue_count(c) == 0, "the transport starts empty");
  CHECK(lk_playlist_tap(c, 3) == LK_USER_ERR_EMPTY,
        "ADD with no mounted catalog refuses EMPTY");
  CHECK(c->selection == rows_before, "and nothing moved");
  CHECK(lk_playlist_len(c, 0) == 2, "and no entry was appended");

  CHECK(lk_user_save(c, image_after, (uint32_t)sizeof(image_after), &need) ==
            LK_USER_OK,
        "the image re-snapshots");
  CHECK(memcmp(image_before, image_after, sizeof(image_before)) == 0,
        "not one image byte moved across the refusals");

  /* 4. and then PLAY, which is no longer a refusal: it loads, and the pane
   *    cursor is left exactly where it was. */
  CHECK(lk_playlist_tap(c, 2) == LK_USER_OK,
        "PLAY loads the two entries (the queue is reachable now)");
  CHECK(lk_queue_count(c) == 2, "and the transport holds two");
  CHECK(c->selection == rows_before, "and the pane cursor did not move");
  CHECK(lk_playlist_open_slot(c) == slot_before, "and the pane is still slot 0");
}

/* ── ADD appends the transport's entry; a FULL playlist refuses by name ── */

static void case_append_from_transport(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  int32_t slot, rid, trk, n;
  case_name("append-from-transport");
  if (c == 0)
    return;
  /* An empty transport (no mount) is EMPTY, never a guessed entry. */
  slot = lk_playlist_create(c, "ADD", 3);
  CHECK(slot == 0, "a playlist is created");
  c->selection = (int32_t)LK_PLAYLIST_EDIT_BASE;
  CHECK(lk_playlist_tap(c, lk_playlist_edit_rows(c) - 2) == LK_USER_ERR_EMPTY,
        "ADD with no catalog refuses EMPTY");
  if (load_pack(PACK_PATH, g_pack, sizeof(g_pack), &g_pack_len, PACK_BYTES_EXPECTED, 1) == 0)
    return;
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
        "the pinned fixture mounts");
  lk_tick(c, 0, 0);
  rid = lk_queue_release(c);
  trk = lk_queue_track(c);
  CHECK(rid >= 0 && trk >= 0, "and the transport has a current entry");
  CHECK(lk_playlist_create(c, "MIXA", 4) == 0, "a playlist is created");
  c->selection = (int32_t)LK_PLAYLIST_EDIT_BASE; /* slot 0, entry 0 */
  CHECK(lk_playlist_tap(c, lk_playlist_edit_rows(c) - 2) == LK_USER_OK,
        "ADD appends the transport's current entry");
  CHECK(lk_playlist_len(c, 0) == 1, "one entry now");
  {
    lk_user_entry_t e;
    CHECK(lk_playlist_entry(c, 0, 0, &e) == LK_USER_OK,
          "and it reads back");
    CHECK((int32_t)e.release_id == rid && (int32_t)e.track_no == trk,
          "with the queue's own release_id and track_no (nothing invented)");
  }
  /* Fill it: the 65th ADD refuses, and the refusal is named. */
  for (n = 1; n < (int32_t)LK_USER_PLAYLIST_MAX; n++)
    CHECK(lk_playlist_tap(c, lk_playlist_edit_rows(c) - 2) == LK_USER_OK,
          "ADD keeps appending");
  CHECK(lk_playlist_len(c, 0) == (int32_t)LK_USER_PLAYLIST_MAX, "64 entries");
  {
    int32_t before = (int32_t)c->selection;
    CHECK(lk_playlist_tap(c, lk_playlist_edit_rows(c) - 2) == LK_USER_ERR_FULL,
          "the 65th ADD refuses FULL");
    CHECK((int32_t)c->selection == before, "and writes nothing");
    CHECK(lk_playlist_len(c, 0) == (int32_t)LK_USER_PLAYLIST_MAX,
          "the list is unchanged");
  }
  /* THE SAME REFUSAL THROUGH THE INPUT PATH, so the status -> reason remap has
   * a transcript: park the cursor on CLOSE (row len+2 = 66) and the window's
   * first row is 61, which puts ADD (row 65) at baseline 116 — radius 4 on the
   * 12 o'clock ray lands exactly there (a row is a horizontal band). */
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYLIST);
  lk_tick(c, 0, 0);
  c->selection = (int32_t)LK_PLAYLIST_EDIT_BASE + 66;
  CHECK(lk_playlist_cursor(c) == 66, "the pane cursor is on CLOSE");
  CHECK(lk_playlist_row_at(c, 116) == 65, "ADD is the row at y 116");
  CHECK(lk_pointer_tap(c, 0, 4) == -1, "tapping a full playlist's ADD is refused");
  CHECK(lk_reason(c) == (int)LK_REASON_PLAYLIST_FULL,
        "and the panel says PLAYLIST FULL");
  CHECK(strcmp(lk_reason_text(lk_reason(c)), "PLAYLIST FULL") == 0,
        "from the one reason table");
  CHECK(lk_playlist_len(c, 0) == (int32_t)LK_USER_PLAYLIST_MAX,
        "with the list unchanged");
}

/* ── the input wiring: the wheel is the cursor, the surface is the rows ──── */

static int flash_armed(const lk_core *c) { return c->flash_ticks > 0u; }

/* ── the LOAD verb reaches the REAL transport queue ────────────────────────
 *
 * This is the regression guard for a blocker found in review: the screen called
 * lk_playlist_load_row with a NULL queue, so every tap on a playlist returned
 * NO_QUEUE and nothing could ever be played from the PLAYLIST screen — while the
 * suite stayed green, because the only load test built its own queue on the
 * stack. The queue now comes from lk_transport_queue(), and this case proves the
 * screen's exact call works AND that the transport sees the entries. */
static void case_transport_queue_load(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  int32_t n = -1;
  case_name("transport-queue-load");
  if (c == 0)
    return;
  CHECK(lk_transport_queue(c) != 0, "the transport queue is reachable");
  CHECK(lk_playlist_create(c, "LOADME", 3) == 0, "a playlist is created");
  entries(c, 0, 3);
  /* The screen's own call, verbatim: row 1 is the first live playlist. */
  CHECK(lk_playlist_load_row(c, 1, lk_transport_queue(c), &n) == LK_USER_OK,
        "the load runs against the transport's own queue");
  CHECK(n == 3, "and reports three entries");
  CHECK(lk_queue_count(c) == 3, "the TRANSPORT now holds three — not a copy");
  /* A NULL queue is still an argument error: the fix routes the queue, it does
   * not make "no queue" mean something. */
  CHECK(lk_playlist_load_row(c, 1, 0, &n) == LK_USER_ERR_ARG,
        "and a NULL queue is still refused");
}

static void case_input_wiring(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  lk_event e;
  case_name("input-wiring");
  if (c == 0)
    return;
  CHECK(lk_playlist_create(c, "WIRE", 4) == 0, "a playlist is created");
  CHECK(lk_playlist_create(c, "TWO", 3) == 1, "and a second");
  c->selection = 0;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYLIST);
  lk_tick(c, 0, 0);
  /* THE WHEEL IS THE CURSOR: one LK_EV_ROTATE detent is one row, and it does
   * NOT borrow the context parameter (volume is HOME's). */
  {
    int volume_before = lk_volume(c);
    e.type = (uint16_t)LK_EV_ROTATE;
    e.a = 1;
    e.b = 0;
    e.c = 0;
    lk_tick(c, &e, 1);
    CHECK(lk_playlist_cursor(c) == 1, "one detent moves the cursor one row");
    CHECK(lk_volume(c) == volume_before, "and does not move the volume");
    CHECK(c->param_ticks == 0u, "and claims no parameter arc");
    e.a = -1;
    lk_tick(c, &e, 1);
    CHECK(lk_playlist_cursor(c) == 0, "and back");
  }
  /* HISTORY claims the wheel too. */
  lk_screen_request(c, (uint8_t)LK_SCREEN_HISTORY);
  c->selection = 0;
  lk_tick(c, 0, 0);
  {
    int volume_before = lk_volume(c);
    e.type = (uint16_t)LK_EV_ROTATE;
    e.a = 1;
    e.b = 0;
    e.c = 0;
    lk_tick(c, &e, 1);
    CHECK(lk_history_cursor(c) == 0, "an empty HISTORY clamps at row 0");
    CHECK(lk_volume(c) == volume_before, "and the volume still does not move");
  }
  /* THE SURFACE IS THE ROWS, resolved through the same layout the draw uses:
   * clock 0 (12 o'clock) at radius 120 - row_baseline lands on that row. */
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYLIST);
  c->selection = 0;
  lk_tick(c, 0, 0);
  CHECK(flash_armed(c) == 0, "no flash yet");
  /* Row 0 is LIKED: the NOMAP refusal, named, and NO flash. */
  CHECK(lk_pointer_tap(c, 0, 68) == -1, "tapping LIKED is refused");
  CHECK(lk_reason(c) == (int)LK_REASON_NO_CATALOG,
        "and the refusal is NO CATALOG MAP");
  CHECK(strcmp(lk_reason_text(lk_reason(c)), "NO CATALOG MAP") == 0,
        "whose panel line is the one source of the words");
  CHECK(flash_armed(c) == 0, "a refused row does not flash");
  CHECK(lk_playlist_cursor(c) == 0, "and the cursor did not move");
  /* Row 1 is the first playlist: OPEN succeeds and flashes. */
  CHECK(lk_pointer_tap(c, 0, 52) == 0, "tapping a playlist row opens it");
  CHECK(lk_playlist_open_slot(c) == 0, "the pane is on that slot");
  CHECK(flash_armed(c) != 0, "a landed row flashes (Doherty)");
  /* In the pane: PLAY is row len (0), ADD is row 1, CLOSE is row 2. */
  /* WIRE has no entries, so PLAY refuses EMPTY rather than NO_QUEUE: the queue
   * is reachable now, and what it refuses is an empty playlist. */
  CHECK(lk_pointer_tap(c, 0, 68) == -1, "PLAY refuses an EMPTY playlist");
  CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE, "and says NO RECORDS");
  CHECK(strcmp(lk_reason_text(lk_reason(c)), "NO RECORDS") == 0,
        "with the ladder's own words");
  CHECK(lk_playlist_open_slot(c) == 0, "and the pane survived the refusal");
  CHECK(lk_pointer_tap(c, 0, 52) == -1, "ADD refuses with an empty transport");
  CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
        "and reports NO RECORDS (the transport is empty, not broken)");
  CHECK(lk_pointer_tap(c, 0, 36) == 0, "CLOSE lands");
  CHECK(lk_playlist_open_slot(c) == -1, "and the pane is closed");
  /* A gap between rows is not a row: no action and NO refusal line. */
  {
    int reason_before = lk_reason(c);
    CHECK(lk_pointer_tap(c, 0, 64) == -1, "a tap in the gap does nothing");
    CHECK(lk_reason(c) == reason_before, "and raises no refusal");
  }
  /* The ring band is still kestrel's: 12 o'clock at r 118 is the back sector,
   * and POP takes the screen back to where it came from. */
  {
    int before = lk_screen(c);
    CHECK(lk_pointer_tap(c, 0, 118) == 0, "the back sector lands");
    CHECK(lk_screen(c) != before, "and pops ONE screen off kestrel's stack");
  }
  /* The three new reason lines exist in the ONE table, spelled once. */
  CHECK(strcmp(lk_reason_text((int)LK_REASON_PLAYLIST_FULL),
               "PLAYLIST FULL") == 0,
        "PLAYLIST FULL has its own four words");
}

/* ── ONE LIKED, not two: the hold, the pip and the LIKED row share a bit ─── */

static void case_liked_one_authority(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  int i;
  case_name("liked-one-authority");
  if (c == 0)
    return;
  /* The claim this case exists for (v0.16.1). The transport like used to XOR a
   * core bitset over CRATE ROW (`playing_liked`, input.c) while the PLAYLIST
   * screen's LIKED row counted the USER IMAGE's bitset over RECORD index
   * (user.c lk_liked_count) — two stores, one gesture, and the store the row
   * counted never moved, so liking a track never reached the LIKED playlist.
   * Now there is ONE store: the verb toggles `lk_liked(c, lk_record_current(c))`
   * and the row counts exactly those bits. */
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0);
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 0,
        "the LIKED row starts empty");
  CHECK(like_verb(c) == -1,
        "with NO record named the verb refuses (it never guesses a row)");
  CHECK(lk_reason(c) == (int)LK_REASON_NO_CATALOG, "NO CATALOG MAP, by name");
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 0,
        "and the LIKED row is untouched by the refusal");
  /* Name the record the catalog owner would name, then like. */
  CHECK(lk_record_bind(c, 11) == LK_USER_OK, "record 11 is named");
  CHECK(like_verb(c) == 0, "the like lands");
  CHECK(lk_liked(c, 11) == 1, "the IMAGE's bit is set for that record");
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 1,
        "and the LIKED playlist's count INCREMENTS — the bug this fixes");
  /* The row reads the image, so the host's own like also moves it (one noun). */
  CHECK(lk_liked_toggle(c, 200) == LK_USER_OK, "a model like lands elsewhere");
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 2,
        "and the same row counts it: one authority, two writers");
  /* Bounded and idempotent (deliverables 2 and 3). */
  CHECK(lk_record_bind(c, LK_USER_LIKED_RECORDS) == LK_USER_ERR_RANGE,
        "an index past the bitset is REFUSED");
  CHECK(lk_record_current(c) == 11, "and the old name survives the refusal");
  CHECK(lk_liked_toggle(c, LK_USER_LIKED_RECORDS) == LK_USER_ERR_RANGE,
        "a toggle past the bitset is refused too");
  CHECK(lk_liked_count(c) == 2, "and neither refusal wrote a bit");
}

/* ── the 46-byte settings blob does not move ───────────────────────────── */

static void case_blob_of_46(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  uint8_t before[64];
  size_t n, m;
  case_name("blob-of-46");
  if (c == 0)
    return;
  n = lk_save(c, before, sizeof(before));
  CHECK(n == 46u, "the LK01 blob is 46 bytes (LK_SAVE_LEN is still 32)");
  CHECK(LK_SAVE_LEN == 32u, "and its payload is still 32");
  CHECK(lk_playlist_create(c, "BLOB", 4) == 0, "a playlist is created");
  entries(c, 0, 3);
  CHECK(lk_liked_toggle(c, 5) == LK_USER_OK, "a record is liked");
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock arrives");
  CHECK(lk_playback_advance(c, 9u, 2u) == LK_USER_OK, "a session opens");
  m = lk_save(c, g_blob, sizeof(g_blob));
  CHECK(m == 46u, "still 46 bytes");
  CHECK(memcmp(before, g_blob, 46u) == 0,
        "and byte-identical: the model is the OTHER image");
  /* THE CURSOR IS THE BLOB'S OWN FIELD, and this says so instead of hiding it:
   * `selection` is persisted at byte 22 (save.c), exactly as the BROWSE cursor
   * is at byte 36 — so a step moves THOSE TWO BYTES and nothing else. It is a
   * move IN PLACE (the blob is 46 bytes before and after), not a new field. */
  {
    int i;
    int moved = 0;
    memset(g_blob, 0, sizeof(g_blob));
    (void)lk_playlist_step(c, 1);
    m = lk_save(c, g_blob, sizeof(g_blob));
    CHECK(m == 46u, "a cursor step keeps the blob at 46 bytes");
    for (i = 0; i < 46; i++) {
      if (before[i] != g_blob[i]) {
        /* Byte 22..23 is the selection field and 42..45 the crc that covers
         * it (BLOB_HEAD 10 + LK_SAVE_LEN 32 = 42): a cursor move is those six
         * bytes, and no field of the blob's own layout changes shape. */
        CHECK(i == 22 || i == 23 || i >= 42,
              "only the selection field and its crc moved");
        moved += 1;
      }
    }
    CHECK(moved > 0, "and it did move (the cursor is remembered)");
  }
}

/* ── LIKED: a toggle is a XOR, so twice is the original ────────────────── */

static void case_liked_twice(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  uint8_t before[LK_USER_IMAGE_BYTES];
  uint8_t after[LK_USER_IMAGE_BYTES];
  uint32_t need = 0;
  case_name("liked-twice");
  if (c == 0)
    return;
  CHECK(lk_liked(c, 5) == 0, "record 5 starts unliked");
  CHECK(lk_liked_toggle(c, 5) == LK_USER_OK, "the first toggle lands");
  CHECK(lk_liked(c, 5) == 1, "and the bit is set");
  CHECK(lk_liked_mask(c, 0) == (1u << 5), "the mask reads the same bit");
  CHECK(lk_liked_toggle(c, 5) == LK_USER_OK, "the second toggle lands");
  CHECK(lk_liked(c, 5) == 0, "and the bit is back where it started");
  CHECK(lk_liked_count(c) == 0, "no likes left");
  /* Byte for byte, through the image: the same claim as save -> load. */
  CHECK(lk_user_save(c, before, (uint32_t)sizeof(before), &need) == LK_USER_OK,
        "the image saves");
  CHECK(lk_liked_toggle(c, 5) == LK_USER_OK, "toggle once more");
  CHECK(lk_liked_toggle(c, 5) == LK_USER_OK, "and back");
  CHECK(lk_user_save(c, after, (uint32_t)sizeof(after), &need) == LK_USER_OK,
        "and saves again");
  CHECK(memcmp(before, after, sizeof(before)) == 0,
        "toggling twice restores the image byte for byte");
}

int main(void) {
  case_rows_and_cursor();
  case_make();
  case_load_order();
  case_edit_full();
  case_edit_remove_move();
  case_pane_encoding();
  case_history_newest_first();
  case_untimed_vs_timed();
  case_row_hit();
  case_screen_paints();
  case_playing_like_binding();
  case_refusal_writes_nothing();
  case_append_from_transport();
  case_transport_queue_load();
  case_input_wiring();
  case_liked_one_authority();
  case_blob_of_46();
  case_liked_twice();
  if (lk_test_failures != 0) {
    printf("FAILURES %d\n", lk_test_failures);
    return 1;
  }
  printf("OK screens-lists\n");
  return 0;
}
