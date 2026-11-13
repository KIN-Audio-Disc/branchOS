/* test_liked_unify.c — ONE LIKED, NOT TWO (v0.16.1).
 *
 * THE BUG THIS GATE EXISTS FOR. The PLAYING hold XORed `playing_liked`, a
 * 32-bit bitset over CRATE ROW inside `lk_core`, while the PLAYLIST screen's
 * LIKED row counted the USER IMAGE's LIKED bitset over RECORD index
 * (`lk_liked_count`, src/user.c). Two stores, one gesture: liking a track on
 * the transport screen never reached the LIKED playlist, and a save carried the
 * empty one. `playing_liked` is GONE; the hold toggles the image's bit for the
 * record the catalog owner NAMED (`lk_record_current` / `lk_record_bind`,
 * leafos_user.h "WHICH record") and every reader — the PLAYING pip, the LIKED
 * row, the wasm readbacks — reads that same bit.
 *
 * THE CLAIMS, one named CASE each so a red run says which one broke:
 *
 *   hold-writes-the-image     the PLAYING bottom HOLD is the only writer of a
 *                             like, and it writes the IMAGE: the bit for the
 *                             NAMED record is set and the PLAYLIST LIKED row's
 *                             count increments (the delivered bug's own check)
 *   no-name-refuses           with no record named the hold REFUSES by name
 *                             (LK_REASON_NO_CATALOG) and writes NOT ONE image
 *                             byte — it never falls back to a crate row, which
 *                             is a RELEASE and not a record index
 *   pip-reads-the-image       the drawn state follows the IMAGE, not the hold:
 *                             a host `lk_liked_toggle` moves the 25 px pip
 *                             without any gesture having happened
 *   twice-is-the-original     a like is a XOR on the image: two holds restore
 *                             the serialized image BYTE FOR BYTE
 *   bounded-no-write          an index at or past LK_USER_LIKED_RECORDS is
 *                             refused by `lk_record_bind` (and by the toggle)
 *                             and neither refusal writes a bit
 *   mounted-unmapped-refuses  with the PINNED catalog mounted but no record
 *                             named, the hold still refuses by name and writes
 *                             nothing: the (release, track) -> record map is
 *                             pica's (src/pack.c), so the core is TOLD
 *   moved-transport-unbinds   a transport step (NEXT) drops the name, so the
 *                             next hold refuses instead of liking the record the
 *                             user just stepped off
 *
 * Host code: libc is fine here (this binary is never linked into the module). */
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_user.h"

#include "leafos_pack.h" /* the pinned fixture the mounted cases mount */
#include "radial.h"      /* LK_RADIAL_CX / LK_RADIAL_CY: the panel centre the pip sits from */

#include "weaver/weaver.h" /* the entry set's own API (see case_moved_transport) */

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

static uint8_t g_pack[PACK_BYTES_EXPECTED + 4096];
static uint32_t g_pack_len;
static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static int g_failures;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s\n", (msg));                                     \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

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
  CHECK(n == (size_t)PACK_BYTES_EXPECTED,
        "the pinned fixture is the shipped image's size");
  g_pack_len = (uint32_t)n;
  return n > 0 ? 1 : 0;
}

static lk_core *fresh(void) {
  memset(g_arena, 0xAA, sizeof(g_arena));
  return lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
}

/* Park the core on PLAYING and let the arrival flash expire, so a pip count
 * reads the like and not the touch. */
static void on_playing(lk_core *c) {
  int i;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0);
}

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

/* The whole user image as bytes: the only honest witness for "nothing was
 * written", because it is what a save persists. */
static void save_image(lk_core *c, uint8_t *out, const char *what) {
  uint32_t need = 0;
  CHECK(lk_user_save(c, out, (uint32_t)LK_USER_IMAGE_BYTES, &need) ==
            LK_USER_OK,
        what);
  CHECK(need == (uint32_t)LK_USER_IMAGE_BYTES, "the image is 4814 bytes");
}

/* ── the delivered bug's own check: hold -> bit -> the LIKED row's count ─── */

static void case_hold_writes_the_image(void) {
  lk_core *c = fresh();
  case_name("hold-writes-the-image");
  if (c == 0)
    return;
  on_playing(c);
  CHECK(lk_liked_count(c) == 0, "the image starts with no likes");
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 0,
        "and the PLAYLIST LIKED row starts at 0");
  /* The catalog owner names the record the transport is on. */
  CHECK(lk_record_bind(c, 42) == LK_USER_OK, "the transport's record is named");
  CHECK(lk_record_current(c) == 42, "and reads back as that record");
  /* The bottom wedge's HOLD, through the real input path (kestrel's
   * `play.bottom: play_pause (hold like)`, input.c wedge_hold). */
  CHECK(lk_pointer_hold(c, 32768, 100) == 0, "the PLAYING bottom HOLD lands");
  CHECK(lk_liked(c, 42) == 1, "record 42 is liked IN THE IMAGE");
  CHECK(lk_liked_count(c) == 1, "the image counts one like");
  CHECK(lk_liked_mask(c, 1) == (1u << 10),
        "and word 1 of the bitset holds bit 42 - 32 = 10");
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 1,
        "the LIKED PLAYLIST's count INCREMENTS: the bug is gone");
  /* Nothing else was liked: a like names ONE record. */
  CHECK(lk_liked(c, 41) == 0 && lk_liked(c, 43) == 0,
        "and its neighbours are untouched");
  /* The host's own toggle is the same store, so the row follows it too. */
  CHECK(lk_liked_toggle(c, 7) == LK_USER_OK, "the host likes record 7");
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 2,
        "and the same row counts it: one authority, two writers");
}

/* ── no name, no like: the refusal is a WORD, not a guess ────────────────── */

static void case_no_name_refuses(void) {
  lk_core *c = fresh();
  uint8_t before[LK_USER_IMAGE_BYTES];
  uint8_t after[LK_USER_IMAGE_BYTES];
  case_name("no-name-refuses");
  if (c == 0)
    return;
  on_playing(c);
  save_image(c, before, "the image snapshots");
  CHECK(lk_record_current(c) == -1, "no record is named on a fresh core");
  CHECK(lk_pointer_hold(c, 32768, 100) == -1,
        "so the hold REFUSES instead of writing a guess");
  CHECK(lk_reason(c) == (int)LK_REASON_NO_CATALOG,
        "and the refusal is NO_CATALOG (the map, by name)");
  CHECK(strcmp(lk_reason_text(lk_reason(c)), "NO CATALOG MAP") == 0,
        "with the ladder's own words on the hub line");
  save_image(c, after, "and the image re-snapshots");
  CHECK(memcmp(before, after, sizeof(before)) == 0,
        "the refusal wrote NOT ONE IMAGE BYTE");
  CHECK(lk_liked_count(c) == 0, "nothing was liked");
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 0,
        "and the LIKED row did not move");
  /* An unbind is a real unbind: the name is not remembered somewhere else. */
  CHECK(lk_record_bind(c, 3) == LK_USER_OK, "record 3 is named");
  lk_record_unbind(c);
  CHECK(lk_record_current(c) == -1, "and unbinding clears it");
}

/* ── the pip is the image's, not the hold's ─────────────────────────────── */

static void case_pip_reads_the_image(void) {
  lk_core *c = fresh();
  int i;
  case_name("pip-reads-the-image");
  if (c == 0)
    return;
  on_playing(c);
  CHECK(like_pip_ink(c) == 0, "the pip is dark: nothing is liked");
  CHECK(lk_record_bind(c, 12) == LK_USER_OK, "record 12 is named");
  /* The HOST writes the like; no gesture happens at all. The pip must move,
   * because layers.c reads lk_liked(c, lk_record_current(c)). */
  CHECK(lk_liked_toggle(c, 12) == LK_USER_OK, "the host likes record 12");
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0);
  CHECK(like_pip_ink(c) == 25, "the pip paints all 25 pixels for it");
  CHECK(lk_liked_toggle(c, 12) == LK_USER_OK, "the host unlikes it again");
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0);
  CHECK(like_pip_ink(c) == 0, "and the pip goes dark with it");
  /* A liked record that is NOT the current one must not paint the pip. */
  CHECK(lk_liked_toggle(c, 13) == LK_USER_OK, "a neighbouring record is liked");
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0);
  CHECK(like_pip_ink(c) == 0, "the pip is about the CURRENT record only");
  /* Nor does an UNNAMED record paint it: unknown is not unliked, and it is not
   * liked either — the mark says what landed on THIS record. */
  CHECK(lk_liked_toggle(c, 12) == LK_USER_OK, "record 12 is liked again");
  lk_record_unbind(c);
  for (i = 0; i < 20; i++)
    lk_tick(c, 0, 0);
  CHECK(like_pip_ink(c) == 0, "with no record named there is nothing to mark");
}

/* ── twice is the original, byte for byte ───────────────────────────────── */

static void case_twice_is_the_original(void) {
  lk_core *c = fresh();
  uint8_t once[LK_USER_IMAGE_BYTES];
  uint8_t twice[LK_USER_IMAGE_BYTES];
  case_name("twice-is-the-original");
  if (c == 0)
    return;
  on_playing(c);
  CHECK(lk_record_bind(c, 60) == LK_USER_OK, "record 60 is named");
  save_image(c, once, "the image snapshots before the like");
  CHECK(lk_pointer_hold(c, 32768, 100) == 0, "the first hold likes it");
  CHECK(lk_pointer_hold(c, 32768, 100) == 0, "the second hold takes it back");
  CHECK(lk_liked(c, 60) == 0, "the bit is clear again");
  CHECK(lk_liked_count(c) == 0, "and the count is 0");
  save_image(c, twice, "the image saves again");
  CHECK(memcmp(once, twice, sizeof(once)) == 0,
        "two holds restore the whole image BYTE FOR BYTE");
}

/* ── bounded: an index the bitset cannot address writes nothing ─────────── */

static void case_bounded_no_write(void) {
  lk_core *c = fresh();
  uint8_t before[LK_USER_IMAGE_BYTES];
  uint8_t after[LK_USER_IMAGE_BYTES];
  case_name("bounded-no-write");
  if (c == 0)
    return;
  on_playing(c);
  CHECK(lk_record_bind(c, 255) == LK_USER_OK,
        "the last addressable record (255) binds");
  CHECK(lk_record_current(c) == 255, "and reads back");
  CHECK(lk_record_bind(c, LK_USER_LIKED_RECORDS) == LK_USER_ERR_RANGE,
        "one past the bitset is REFUSED, never modulo-ed");
  CHECK(lk_record_current(c) == 255, "and the refused bind kept the old name");
  CHECK(lk_record_bind(c, -1) == LK_USER_ERR_RANGE, "so is -1");
  CHECK(lk_record_bind(0, 4) == LK_USER_ERR_ARG, "and a NULL core is ARG");
  save_image(c, before, "the image snapshots");
  CHECK(lk_liked_toggle(c, LK_USER_LIKED_RECORDS) == LK_USER_ERR_RANGE,
        "a toggle past the bound refuses");
  CHECK(lk_liked_toggle(c, -1) == LK_USER_ERR_RANGE, "and so does a negative");
  save_image(c, after, "and the image re-snapshots");
  CHECK(memcmp(before, after, sizeof(before)) == 0,
        "neither refusal wrote a bit");
  CHECK(lk_liked_count(c) == 0, "the image is still empty");
  /* The bound is a READ too: nothing outside it reads as liked. */
  CHECK(lk_liked(c, LK_USER_LIKED_RECORDS) == 0, "past the bound reads 0");
  CHECK(lk_liked_mask(c, 8) == 0u, "and word 8 (past the 8 words) reads 0");
}

/* ── mounted, unmapped: the core is TOLD or it refuses ──────────────────── */

static void case_mounted_unmapped_refuses(void) {
  lk_core *c = fresh();
  uint8_t before[LK_USER_IMAGE_BYTES];
  uint8_t after[LK_USER_IMAGE_BYTES];
  case_name("mounted-unmapped-refuses");
  if (c == 0 || load_pack() == 0)
    return;
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
        "the pinned catalog mounts");
  CHECK(lk_queue_count(c) > 0, "and the transport has tracks on it");
  on_playing(c);
  /* The mount armed the queue, so the transport entry EXISTS — but nothing has
   * turned it into a RECORD index: that map is pica's (src/pack.c), and this
   * build has no accessor for it. So the hold refuses, by name. */
  CHECK(lk_record_current(c) == -1,
        "a mounted catalog does not by itself name a record");
  save_image(c, before, "the image snapshots");
  CHECK(lk_pointer_hold(c, 32768, 100) == -1,
        "so the hold refuses on a mounted core too");
  CHECK(lk_reason(c) == (int)LK_REASON_NO_CATALOG, "NO CATALOG MAP");
  save_image(c, after, "the image re-snapshots");
  CHECK(memcmp(before, after, sizeof(before)) == 0,
        "and the refusal wrote nothing");
  /* Told the index, the same hold lands — the gesture is unchanged. */
  CHECK(lk_record_bind(c, 5) == LK_USER_OK, "the catalog names record 5");
  CHECK(lk_pointer_hold(c, 32768, 100) == 0, "the hold lands");
  CHECK(lk_liked(c, 5) == 1, "into the image, at the NAMED record");
  CHECK(lk_playlist_row_len(c, (int32_t)LK_PLAYLIST_ROW_LIKED) == 1,
        "and the LIKED row counts it");
}

/* ── a moved transport drops the name (no like on the track you left) ────── */

/* Both ways the transport can move are covered here, because the FIRST fix for
 * this only enumerated one of them: a NEXT is a step through input.c, and a
 * BROWSE ROTATION is not a step at all — the wheel moves the release, and
 * src/pack.c's tick observer reloads the queue (queue_load_current) with no
 * input-path call in between. The name is validated against the live transport
 * entry on every read, so neither path can leave it pointing at a record that
 * stopped playing. */
static void case_moved_transport_unbinds(void) {
  lk_core *c = fresh();
  weaver_queue_t *q;
  uint8_t before[LK_USER_IMAGE_BYTES];
  uint8_t after[LK_USER_IMAGE_BYTES];
  case_name("moved-transport-unbinds");
  if (c == 0 || load_pack() == 0)
    return;
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
        "the pinned catalog mounts");
  on_playing(c);
  /* THE FIXTURE AT THIS PIN HAS ONE SONG PER RELEASE, so the queue the mount
   * loads is a single entry and NEXT with repeat ALL would wrap onto the same
   * (release, track) — the transport entry would not move, and "the name is
   * dropped when the entry moves" could not be measured at all. The second and
   * third tracks of the release the transport is ON are appended through the
   * queue's own API (a weaver entry is just (release_id, track_no), and
   * lk_transport_queue is the hand-out src/pack.c already offers a caller).
   * The entry the cursor sits on is still the mount's real one, so the name
   * below is taken for a record the catalog actually holds. */
  q = lk_transport_queue(c);
  CHECK(q != 0, "the core hands out its transport queue while mounted");
  if (q != 0) {
    int32_t rel = lk_queue_release(c);
    CHECK(rel > 0, "the transport is on a real release");
    CHECK(weaver_append(q, (uint32_t)rel, 2u) == WEAVER_OK,
          "a second track of this release is appended");
    CHECK(weaver_append(q, (uint32_t)rel, 3u) == WEAVER_OK,
          "and a third");
    CHECK(lk_queue_track(c) == 1,
          "the cursor stayed on the mount's own entry");
  }
  CHECK(lk_queue_count(c) > 1, "the release has more than one track");
  CHECK(lk_record_bind(c, 5) == LK_USER_OK, "record 5 is named for entry 0");
  /* The right wedge's TAP is NEXT (kestrel's table); it moves the queue cursor
   * in input.c, which drops the name in the same breath. */
  CHECK(lk_pointer_tap(c, 16384, 100) == 0, "the NEXT wedge lands");
  CHECK(lk_record_current(c) == -1,
        "and the name is dropped: it described the PREVIOUS entry");
  save_image(c, before, "the image snapshots");
  CHECK(lk_pointer_hold(c, 32768, 100) == -1,
        "so a hold now refuses instead of liking the old record");
  CHECK(lk_reason(c) == (int)LK_REASON_NO_CATALOG, "NO CATALOG MAP");
  save_image(c, after, "the image re-snapshots");
  CHECK(memcmp(before, after, sizeof(before)) == 0,
        "and no bit was written onto the track the user just left");
  CHECK(lk_liked(c, 5) == 0, "record 5 is not liked");
  CHECK(lk_liked_count(c) == 0, "nothing is liked");
}

/* The hole the first cut shipped, as a CASE: the wheel moves the medallion, the
 * queue reloads on the next tick (src/pack.c queue_load_current), and the name
 * taken for the OLD release must not survive it. No input-path unbind exists on
 * this route to forget — only the validation can catch it. */
static void case_browse_move_invalidates(void) {
  lk_core *c = fresh();
  lk_event e;
  uint8_t before[LK_USER_IMAGE_BYTES];
  uint8_t after[LK_USER_IMAGE_BYTES];
  int32_t release0;
  case_name("browse-move-invalidates");
  if (c == 0 || load_pack() == 0)
    return;
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
        "the pinned catalog mounts");
  CHECK(lk_pack_release_count(c) > 1, "the catalog has more than one release");
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_tick(c, 0, 0);
  release0 = lk_queue_release(c);
  CHECK(release0 > 0, "the transport is on a release");
  CHECK(lk_record_bind(c, 5) == LK_USER_OK, "record 5 is named for it");
  CHECK(lk_record_current(c) == 5, "and validates");
  /* One detent of the wheel on BROWSE moves the grid selection to the next
   * release; the tick after it is what reloads the queue. */
  e.type = (uint16_t)LK_EV_ROTATE;
  e.a = 1;
  e.b = 0;
  e.c = 0;
  lk_tick(c, &e, 1);
  lk_tick(c, 0, 0);
  CHECK(lk_queue_release(c) != release0, "the release changed under the name");
  CHECK(lk_record_current(c) == -1,
        "so the name no longer validates: a new release is a new entry");
  save_image(c, before, "the image snapshots");
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  lk_tick(c, 0, 0);
  CHECK(lk_pointer_hold(c, 32768, 100) == -1,
        "and the hold refuses instead of liking record 5 on the old release");
  CHECK(lk_reason(c) == (int)LK_REASON_NO_CATALOG, "NO CATALOG MAP");
  save_image(c, after, "the image re-snapshots");
  CHECK(lk_liked(c, 5) == 0, "record 5 is not liked");
  CHECK(lk_liked_count(c) == 0, "nothing is liked");
  CHECK(memcmp(before, after, sizeof(before)) == 0, "and no bit was written");
}

/* The BROWSE liked-only FILTER is a map consumer (docs/RADIAL_OS.md §13 gap 2):
 * its mask bit is a CELL and the store's bit is a RECORD, so browse.c and both
 * guards in input.c pass `0u` — "no cell is known to be liked". This CASE pins
 * that consequence so the day a release-grain mask lands, the number has to be
 * changed deliberately instead of being quietly "fixed" back to a noun cross. */
static void case_filter_sees_no_cells(void) {
  lk_core *c = fresh();
  int32_t n;
  int32_t cell;
  case_name("filter-sees-no-cells");
  if (c == 0)
    return;
  n = (int32_t)c->reg.crate.count;
  CHECK(n > 0, "the demo crate has cells");
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_tick(c, 0, 0);
  /* Filter OFF: every cell in range is enterable (the mask is not consulted). */
  CHECK(lk_browse_filter(&c->browse) == 0, "the filter starts off");
  for (cell = 0; cell < n; cell++)
    CHECK(lk_browse_visible(&c->browse, cell, n, 0u) == 1,
          "off, a cell shows whatever the mask says");
  /* Filter ON with the mask the core now passes: nothing is known liked, so no
   * cell is visible — and the same predicate is the tap guard in input.c. */
  lk_browse_filter_set(&c->browse, 1);
  CHECK(lk_browse_filter(&c->browse) == 1, "the filter arms");
  for (cell = 0; cell < n; cell++)
    CHECK(lk_browse_visible(&c->browse, cell, n, 0u) == 0,
          "armed with no cell mask, every cell is hidden: the map is missing");
  /* Nothing the like path does can change this predicate: browse.c passes the
   * literal 0, so a like on any record leaves every cell hidden while the
   * filter is armed. That is the stated cost of the missing map. */
  lk_browse_filter_set(&c->browse, 0);
  CHECK(lk_browse_visible(&c->browse, 0, n, 0u) == 1, "off again: cells return");
}

int main(void) {
  case_hold_writes_the_image();
  case_no_name_refuses();
  case_pip_reads_the_image();
  case_twice_is_the_original();
  case_bounded_no_write();
  case_mounted_unmapped_refuses();
  case_moved_transport_unbinds();
  case_browse_move_invalidates();
  case_filter_sees_no_cells();
  if (g_failures != 0) {
    printf("FAILURES %d\n", g_failures);
    return 1;
  }
  printf("OK liked-unify\n");
  return 0;
}
