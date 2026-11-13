/* test_weaver_queue.c — PLAYING's transport is a chaptered queue, not a modulo
 * over the grid (leafos_core.h "PLAYING's transport queue", src/pack.c, and
 * the pin's weaver/docs/FORMAT.md).
 *
 * THE DEFECT THIS GATE EXISTS FOR. `playing_next_prev` (src/input.c) used to
 * compute `sel = (sel + 1) % crate.count`. crate.count is BROWSE's row count:
 * one row per RELEASE. So NEXT moved to the next ALBUM, and on the last
 * release it wrapped to the first. There was no track transport at all — the
 * grid's cursor was doing the job of a playlist.
 *
 * THE CLAIM NOW: a mounted pack loads the CURRENT release's records into a
 * weaver queue in track_no order; NEXT/PREV move that queue's cursor and the
 * queue decides which track plays. A release is a CLOSED SET — three presses
 * from track 1 of a three-track release return to track 1 and nothing leaves
 * the release. With repeat OFF the walk stops at the edge, PARKS the cursor
 * (the track that was playing keeps playing) and reports LK_REASON_QUEUE_END.
 *
 * Cases, one named print each so a red run says which claim broke:
 *
 *   queue-loaded-per-release    the mount loads the current release, in
 *                               track_no order, with the release id attached
 *   repeat-all-stays-in-release three NEXTs with repeat ALL return to track 1
 *                               and the release never moves (the pre-fix
 *                               arithmetic moved crate.selected on every step)
 *   repeat-off-stops-at-last    NEXT at the last track refuses, parks, and
 *                               reports END OF QUEUE; the track is unchanged
 *   repeat-off-stops-at-first   PREV at track 1 does the same at the start
 *   release-change-reloads      moving the grid's selection to another
 *                               release loads THAT release's tracks and keeps
 *                               the repeat mode
 *   empty-queue-refuses         with no pack mounted NEXT/PREV refuse with
 *                               NO RECORDS and move nothing (the demo crate's
 *                               eight placeholder rows are not a playlist)
 *   wedge-drives-the-queue      the real PLAYING right/left wedge taps step
 *                               the queue, restart seek, and leave the release
 *
 * Fixture: the PIN's fixtures/catalog.seed.pack (committed in the submodule,
 * so this gate needs no network). At the kin-engines 7d1a33b pin that image is
 * TEN releases of ONE song each (676,888 B — it was 20 releases over 213
 * records, 1,382,037 B, at 5f4993e), because the catalogue is now ten songs
 * with REAL audio rather than a record-count stress. So there is no
 * multi-track release left in the fixture to walk, and the three-track shape
 * the closed-set claims need is BUILT through weaver's own public API on the
 * transport queue the core hands out (lk_transport_queue, build_three_track_
 * release below) — the queue does not know the catalog, and (release_id,
 * track_no) is just the 6-byte entry the wire defines. The pin-pica -> weaver
 * LOAD path is proven separately, against release 0's real record, in
 * queue-loaded-per-release; these walk cases prove the QUEUE's semantics,
 * which is what src/input.c's next/prev actually step.
 *
 * Host code: libc is fine here (this binary is never linked into the module). */
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_browse.h"
#include "leafos_pack.h"

#include "weaver/weaver.h" /* the one way to build the three-track shape */

#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD "third_party/kin-engines"
#endif

#define PACK_PATH \
  LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"

/* The shipped image at the kin-engines 7d1a33b pin: TEN releases of ONE song
 * each (676,888 B; it was 213 records over 20 releases, 1,382,037 B, at
 * 5f4993e). Release 0 carries exactly one track, so the multi-track walk below
 * is built rather than loaded — see the file comment. */
#define PACK_BYTES_EXPECTED 676888u
#define RELEASE0_TRACKS 1
#define THREE_TRACK_SHAPE 3

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static uint8_t g_pack[PACK_BYTES_EXPECTED + 4096];
static uint32_t g_pack_len;
static int g_failures;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s\n", (msg));                                     \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

/* One case name per line, so a red run names the claim that broke. */
static void case_name(const char *name) { printf("CASE %s\n", name); }

static int load_pack(void) {
  FILE *f;
  size_t n;
  if (g_pack_len != 0u)
    return 1;
  f = fopen(PACK_PATH, "rb");
  if (f == 0) {
    printf("CHECK FAILED: cannot open the fixture pack %s\n", PACK_PATH);
    return 0;
  }
  n = fread(g_pack, 1, sizeof(g_pack), f);
  fclose(f);
  g_pack_len = (uint32_t)n;
  CHECK(n == (size_t)PACK_BYTES_EXPECTED,
        "the pinned fixture is the shipped image's size");
  return n > 0 ? 1 : 0;
}

/* The supported way to reach PLAYING with a release selected: park the grid on
 * `cell` and tap it (BROWSE -> PLAYING, src/input.c). Ticking afterwards is
 * what lets lk_pack_tick reload the queue for the release the grid is on. */
static void open_release(lk_core *c, int cell) {
  lk_event tap;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_browse_set(&c->browse, (int32_t)cell);
  c->reg.crate.selected = (uint8_t)cell;
  tap.type = (uint16_t)LK_EV_TAP;
  tap.a = (int16_t)cell;
  tap.b = 0;
  tap.c = 0;
  lk_tick(c, &tap, 1);
}

/* The left wedge is clock 45056, which is 45056 - 65536 in the signed BAM16
 * the input sink hands to lk_pointer_tap (src/input.c wrap_clock). */
#define WEDGE_LEFT ((int16_t)(45056 - 65536))
#define WEDGE_RIGHT ((int16_t)16384)

/* THE THREE-TRACK SHAPE, built instead of loaded.
 *
 * At this pin the fixture is ten one-song releases, so no release in it has a
 * multi-track record set to walk. The closed-set claims (repeat ALL wraps
 * inside the release, repeat OFF parks at an edge) are the QUEUE's semantics,
 * not the catalog's, and weaver's public API is what expresses them: three
 * entries for the CURRENT release id, track_no 1..3, cursor at position 0.
 * No private struct is reached into — lk_transport_queue hands out the core's
 * own queue for exactly this kind of caller (the PLAYLIST screen's LOAD verb).
 * The pica -> weaver LOAD path is proven separately, on release 0's real
 * record, in queue-loaded-per-release. */
static void build_three_track_release(lk_core *c) {
  weaver_queue_t *q = lk_transport_queue(c);
  uint32_t rel;
  uint16_t t;
  if (q == 0) {
    printf("CHECK FAILED: no transport queue to build the shape in\n");
    g_failures++;
    return;
  }
  rel = (uint32_t)lk_pack_release_id(c, lk_pack_current(c));
  weaver_clear(q); /* repeat/shuffle/seed are kept: a load is not a reset */
  for (t = 1; t <= (uint16_t)THREE_TRACK_SHAPE; t++) {
    if (weaver_append(q, rel, t) != WEAVER_OK) {
      printf("CHECK FAILED: the three-track shape could not be built\n");
      g_failures++;
      return;
    }
  }
  if (weaver_seek(q, 0) != WEAVER_OK) {
    printf("CHECK FAILED: the shape's cursor could not be parked\n");
    g_failures++;
  }
}

/* The wedge the panel actually uses: right = NEXT, left = PREV on PLAYING
 * (kestrel's ACTION_NEXT / ACTION_PREV over the wedge band at r = 100). */
static int wedge(lk_core *c, int16_t clock_bam) {
  lk_event tap;
  tap.type = (uint16_t)LK_EV_TAP;
  tap.a = clock_bam;
  tap.b = 100;
  tap.c = 0;
  lk_tick(c, &tap, 1);
  return 0;
}

int main(void) {
  lk_core *c;

  if (!load_pack())
    return 1;

  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 1;

  /* ── empty-queue-refuses ───────────────────────────────────────────────
   * No pack mounted: the grid is the demo eight placeholder rows, and a
   * placeholder row is not a track. The old arithmetic stepped crate.count
   * here (8 rows, wrapped), which is what made an album counter pass for a
   * transport. */
  {
    int sel0;
    case_name("empty-queue-refuses");
    CHECK(lk_queue_count(c) == 0, "no pack, no queue");
    CHECK(lk_queue_track(c) == -1, "and no current track");
    CHECK(lk_queue_release(c) == -1, "and no current release id");
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    sel0 = (int)c->reg.crate.selected;
    wedge(c, WEDGE_RIGHT); /* right wedge: NEXT */
    CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
          "NEXT with no queue is refused as NO RECORDS");
    CHECK((int)c->reg.crate.selected == sel0,
          "and it moves nothing (the grid's selection is not the transport)");
    CHECK(lk_queue_track(c) == -1, "and no track is invented");
  }

  /* ── queue-loaded-per-release ──────────────────────────────────────────
   * Mounting loads the CURRENT release: album 1's records (one song at this
   * pin), in track_no order, each entry carrying the release id. THIS is the
   * pica -> weaver half of the gate: the count and the track_no are the
   * fixture's own record, not a number this test supplied. */
  {
    int32_t rel;
    case_name("queue-loaded-per-release");
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
    lk_browse_set(&c->browse, 0);
    c->reg.crate.selected = 0;
    CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
          "the pinned fixture mounts");
    lk_tick(c, 0, 0); /* lk_pack_tick: the release the grid is on */
    rel = lk_pack_release_id(c, 0);
    printf("QUEUE release_id=%d count=%d track=%d index=%d repeat=%d\n",
           (int)rel, lk_queue_count(c), lk_queue_track(c), lk_queue_index(c),
           lk_queue_repeat(c));
    printf("QUEUE load_reads=%u (one fill, paid on a selection, not a frame)\n",
           lk_pack_load_reads(c));
    CHECK(lk_queue_count(c) == RELEASE0_TRACKS,
          "release 0 of the fixture is a one-song release (ten songs, one each)");
    CHECK(lk_queue_track(c) == 1, "the cursor starts on track 1");
    CHECK(lk_queue_index(c) == 0, "at playback position 0");
    CHECK(lk_queue_release(c) == rel,
          "and the entry names the release the grid is on");
    CHECK(lk_queue_repeat(c) == (int)LK_QUEUE_REPEAT_ALL,
          "the transport defaults to repeat ALL (it wrapped before the queue)");
  }

  /* ── repeat-all-stays-in-release ───────────────────────────────────────
   * Three NEXTs from track 1 of a three-track release return to track 1.
   * THE PRE-FIX FAILURE: each press moved crate.selected (and the grid's
   * cursor), so the third press was on a different album. The three-track
   * shape is built (build_three_track_release): this pin's fixture has one
   * song per release, and what is under test here is the QUEUE's closed set. */
  {
    int32_t rel0;
    int32_t cell0;
    int i;
    static const int want[THREE_TRACK_SHAPE] = {2, 3, 1};
    case_name("repeat-all-stays-in-release");
    lk_queue_set_repeat(c, (int)LK_QUEUE_REPEAT_ALL);
    build_three_track_release(c);
    rel0 = lk_queue_release(c);
    cell0 = lk_pack_current(c);
    CHECK(rel0 == lk_pack_release_id(c, cell0),
          "the shape names the release the grid is on");
    CHECK(lk_queue_count(c) == THREE_TRACK_SHAPE, "with three tracks");
    CHECK(lk_queue_track(c) == 1, "parked on its track 1");
    CHECK(lk_queue_repeat(c) == (int)LK_QUEUE_REPEAT_ALL,
          "repeat ALL is the mode under test");
    for (i = 0; i < THREE_TRACK_SHAPE; i++) {
      int rc = lk_queue_next(c);
      printf("NEXT_ALL from=%d rc=%d track=%d index=%d release=%d\n", i, rc,
             lk_queue_track(c), lk_queue_index(c), (int)lk_queue_release(c));
      CHECK(rc == 0, "repeat ALL always moves");
      CHECK(lk_queue_track(c) == want[i], "the walk is track 2, 3, then 1");
      CHECK(lk_queue_release(c) == rel0,
            "and it never leaves the release");
    }
    CHECK(lk_queue_track(c) == 1,
          "three presses from track 1 of three return to track 1");
    CHECK(lk_pack_current(c) == cell0,
          "the grid's current release did not move (the transport is not the "
          "grid)");
    CHECK((int)c->reg.crate.count == lk_pack_release_count(c),
          "and crate.count is the release count, untouched by the walk");
  }

  /* ── repeat-off-stops-at-last ──────────────────────────────────────────
   * The cursor is on track 1. OFF: two presses reach the last track, a third
   * refuses, PARKS (the last track keeps playing) and says END OF QUEUE. */
  {
    case_name("repeat-off-stops-at-last");
    lk_queue_set_repeat(c, (int)LK_QUEUE_REPEAT_OFF);
    CHECK(lk_queue_next(c) == 0, "NEXT 1 -> track 2");
    CHECK(lk_queue_next(c) == 0, "NEXT 2 -> track 3");
    CHECK(lk_queue_track(c) == THREE_TRACK_SHAPE, "the last track is playing");
    CHECK(lk_queue_next(c) == -1, "NEXT past the last track is refused");
    CHECK(lk_queue_track(c) == THREE_TRACK_SHAPE,
          "and the cursor PARKS: the last track keeps playing");
    CHECK(lk_queue_index(c) == THREE_TRACK_SHAPE - 1, "at the last position");
  }

  /* ── repeat-off-stops-at-first ─────────────────────────────────────────
   * Back to track 1 (two PREVs from the last track), then PREV refuses. */
  {
    case_name("repeat-off-stops-at-first");
    CHECK(lk_queue_prev(c) == 0, "PREV 1 -> track 2");
    CHECK(lk_queue_prev(c) == 0, "PREV 2 -> track 1");
    CHECK(lk_queue_track(c) == 1, "the first track is playing");
    CHECK(lk_queue_prev(c) == -1, "PREV past the first track is refused");
    CHECK(lk_queue_track(c) == 1, "and the first track keeps playing");
    CHECK(lk_queue_index(c) == 0, "at position 0");
  }

  /* ── repeat-off-reports ────────────────────────────────────────────────
   * "reports it": the refusal is a NAMED one, not a silent no-op, and it has
   * words the panel draws. Driven through the real wedge so the input path is
   * what is measured, not the accessor. */
  {
    case_name("repeat-off-reports");
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    CHECK(lk_queue_track(c) == 1, "still on track 1");
    wedge(c, WEDGE_LEFT); /* left wedge: PREV */
    CHECK(lk_reason(c) == (int)LK_REASON_QUEUE_END,
          "PREV at the start with repeat OFF reports END OF QUEUE");
    CHECK(strcmp(lk_reason_text(lk_reason(c)), "END OF QUEUE") == 0,
          "and the panel line has words");
    CHECK(lk_queue_track(c) == 1, "the track did not move");
    CHECK(lk_reason_ticks(c) > 0, "the line is armed");
  }

  /* ── release-change-reloads ────────────────────────────────────────────
   * Selecting another release loads THAT release's tracks (album 2 of the
   * fixture is seventeen tracks), keeps the repeat mode, and starts at track 1
   * — and a step inside it still cannot leave it. */
  {
    int32_t track0 = lk_queue_track(c);
    int32_t rel1;
    int32_t track1;
    case_name("release-change-reloads");
    lk_queue_set_repeat(c, (int)LK_QUEUE_REPEAT_ALL);
    open_release(c, 1); /* BROWSE cell 1 -> PLAYING on release 1 */
    lk_tick(c, 0, 0);
    rel1 = lk_pack_release_id(c, 1);
    printf("QUEUE release=%d count=%d track=%d repeat=%d\n",
           (int)lk_queue_release(c), lk_queue_count(c), lk_queue_track(c),
           lk_queue_repeat(c));
    CHECK(lk_pack_current(c) == 1, "the grid moved to release 1");
    CHECK(lk_queue_release(c) == rel1,
          "and the queue holds THAT release");
    /* THE TEETH. Both releases are one song at this pin, so a count comparison
     * cannot tell a reload from a no-op: the fixture's second release carries
     * its ONE record at track_no 5 (album_id 3, track 5), so the entry's
     * track_no names the release the queue was re-derived from. */
    CHECK(lk_queue_count(c) == 1, "with that release's one record");
    track1 = lk_queue_track(c);
    printf("RELOAD from_track=%d to_track=%d\n", (int)track0, track1);
    CHECK(track1 == 5,
          "the queue was re-derived from release 1's record, whose track_no is "
          "5 (not a reset to track 1)");
    CHECK(track1 != track0, "so the transport entry actually moved");
    CHECK(lk_queue_repeat(c) == (int)LK_QUEUE_REPEAT_ALL,
          "the repeat mode survived the release change (a load is not a reset)");
    CHECK(lk_queue_next(c) == 0,
          "NEXT inside the new release answers (a closed set of one wraps)");
    CHECK(lk_queue_track(c) == track1, "and lands on the same entry");
    CHECK(lk_queue_release(c) == rel1,
          "and it is still the same release");
  }

  /* ── wedge-drives-the-queue ────────────────────────────────────────────
   * The transport the panel uses: PLAYING's right wedge is NEXT, its left
   * wedge is PREV, a step restarts seek, and the release does not move. This
   * is the wire the old modulo made a lie. */
  {
    int track0;
    int32_t rel0;
    case_name("wedge-drives-the-queue");
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
    lk_browse_set(&c->browse, 0);
    c->reg.crate.selected = 0;
    lk_tick(c, 0, 0); /* back to release 0 + the queue its mount loaded */
    /* The fixture's release 0 is one song: build the three-track shape so a
     * wedge press has somewhere to go (build_three_track_release; the ticks
     * below never change the release, so lk_pack_tick cannot reload it). */
    build_three_track_release(c);
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    track0 = lk_queue_track(c);
    rel0 = lk_queue_release(c);
    lk_seek_set(c, 200);
    CHECK(track0 == 1, "the release starts on track 1");
    CHECK(lk_queue_count(c) == THREE_TRACK_SHAPE, "with three tracks");
    CHECK(rel0 == lk_pack_release_id(c, 0),
          "and the shape names release 0");
    wedge(c, WEDGE_RIGHT); /* right wedge: NEXT */
    CHECK(lk_queue_track(c) == 2, "the right wedge advances the track");
    CHECK(lk_seek(c) == 0, "and restarts seek at the new track");
    CHECK(lk_queue_release(c) == rel0, "without changing the release");
    CHECK(lk_pack_current(c) == 0, "the grid's current release is unchanged");
    wedge(c, WEDGE_LEFT); /* left wedge: PREV */
    CHECK(lk_queue_track(c) == 1, "the left wedge goes back");
    CHECK(lk_queue_release(c) == rel0, "still the same release");
    /* Three presses from track 1 with repeat ALL: back to track 1. */
    wedge(c, WEDGE_RIGHT);
    wedge(c, WEDGE_RIGHT);
    wedge(c, WEDGE_RIGHT);
    CHECK(lk_queue_track(c) == 1, "three wedge presses of NEXT return to 1");
    CHECK(lk_pack_current(c) == 0, "and never leave the release");
  }

  /* ── unmount-empties-the-queue ─────────────────────────────────────────
   * The queue belongs to the mount: unmounting empties it, so NEXT refuses
   * rather than stepping through a window that no longer exists. */
  {
    case_name("unmount-empties-the-queue");
    lk_pack_unmount(c);
    CHECK(lk_queue_count(c) == 0, "unmount empties the queue");
    CHECK(lk_queue_track(c) == -1, "and there is no current track");
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    wedge(c, WEDGE_RIGHT);
    CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
          "NEXT on an unmounted core is refused as NO RECORDS");
    CHECK(lk_queue_track(c) == -1, "and no track is invented");
  }

  if (g_failures != 0) {
    printf("FAILURES: %d\n", g_failures);
    return 1;
  }
  printf("OK queue cases\n");
  return 0;
}
