/* test_audio_desc.c — the CURRENT RECORD's audio descriptor (leafos_pack.h
 * lk_audio_desc_t, src/pack.c lk_audio_current).
 *
 * WHAT THIS GATE EXISTS FOR. The browser has to turn "what is playing" into
 * `audio/<sha256>.mp3`, and the only place that fact lives is the pack's AUDIO
 * frame (the pin's FORMAT_V2.md §7.6, docs/AUDIO.md). Doing it in TypeScript
 * would be a second pack parser in a consumer — the duplicated authority this
 * workspace keeps deleting. So the core answers, and this gate proves the
 * answer is the TRANSPORT'S record and not a constant:
 *
 *   audio-unmounted-refuses     no mount: 0, and the out param is untouched
 *   audio-current-track         the pinned fixture mounts; the transport is
 *                               loaded on release 0; lk_audio_current returns 1
 *                               with codec MP3, 44100 Hz, 1..2 channels and a
 *                               NON-ZERO asset id. The fixture's audio is real
 *                               (the pin's fixtures/audio/mp3, listed in
 *                               catalog.assets.json),
 *                               so a 0 here would mean the id never reached the
 *                               frame — not "unprovisioned".
 *   audio-follows-the-transport moving the BROWSE selection to another release
 *                               reloads the queue and the descriptor CHANGES:
 *                               the accessor reads the entry under the cursor,
 *                               not the first record the catalog happens to hold
 *                               (the negative control against a hardcoded id)
 *   audio-no-record-refuses     a transport entry whose (release_id, track_no)
 *                               matches no catalog record returns 0 and writes
 *                               NOTHING to the out param (the sentinels survive
 *                               byte for byte) — the same "a refusal writes
 *                               nothing" discipline as pica's own accessors
 *
 * AND THE SAME RECORD'S ORDINAL (leafos_pack.h lk_record_ordinal_current), which
 * is the number lk_record_bind wants. The point of these cases is that the two
 * accessors agree — the ordinal must address the RECORD WHOSE DESCRIPTOR WAS
 * READ, so this file opens the fixture a SECOND time through pica directly and
 * compares the two readers:
 *
 *   ordinal-unmounted-refuses   no mount: -1 (there is no record to number, and
 *                               -1 is never a valid bind)
 *   ordinal-current-record      the mounted entry's ordinal is >= 0, inside the
 *                               record count and inside the LIKED bitset's 256;
 *                               pica_record_at(cat, ordinal) carries the
 *                               transport's own (album_id, track_no); its AUDIO
 *                               frame has the SAME four values lk_audio_current
 *                               reported; and lk_record_bind(ordinal) is
 *                               LK_USER_OK and reads back — the C half of the
 *                               like, with no guessed index
 *   ordinal-follows-transport   moving the BROWSE selection changes the ORDINAL
 *                               (a constant would pass every check above), and
 *                               returning to release 0 restores it
 *   ordinal-no-record-refuses   a fabricated entry that matches no record is -1,
 *                               not record 0 — a host that binds it is refused
 *                               instead of liking a song nobody played
 *
 * Fixture: the PIN's fixtures/catalog.seed.pack (committed in the submodule, so
 * this gate needs no network and no second copy of the image).
 *
 * Host code: libc is fine here (this binary is never linked into the module). */
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_pack.h"
#include "leafos_user.h" /* lk_record_bind: the ordinal is what that wants */

#include "weaver/weaver.h" /* the ONE way to write a fabricated transport entry */
#include "pica/pica.h"     /* the codes the descriptor restates */

#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD "third_party/kin-engines"
#endif

#define PACK_PATH \
  LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"

/* The shipped image at the kin-engines 7d1a33b pin: TEN releases of one song
 * each, every one carrying a real MP3. The old image (20 releases, 213 records)
 * was 1,382,037 B; this one is 676,888 B. */
#define PACK_BYTES_EXPECTED 676888u
/* A release id no record in the fixture carries. The fixture's album_ids are
 * 1, 3, 6, 9, 11, 13, 15, 16, 18, 19; 4096 is not one of them and is not a
 * plausible truncation of one. */
#define NO_SUCH_RELEASE 4096u
/* The sentinel a refusal must not disturb. Not 0: a byte written as zero would
 * then be invisible, and "the id reached the frame" is exactly what we test. */
#define SENTINEL 0xA5u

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

/* Every byte of the out param set to a value the accessor never produces. */
static void poison_desc(lk_audio_desc_t *d) {
  memset(d, (int)SENTINEL, sizeof(*d));
}

static int desc_is_poisoned(const lk_audio_desc_t *d) {
  const uint8_t *p = (const uint8_t *)d;
  size_t i;
  for (i = 0; i < sizeof(*d); i++) {
    if (p[i] != SENTINEL)
      return 0;
  }
  return 1;
}

/* A SECOND, INDEPENDENT READER of the same bytes: pica opened straight on the
 * fixture, with no leafos in the path. The ordinal cases below compare what
 * leafos reports with what pica itself finds at that index, so "the ordinal
 * addresses the record" is proven against the pin's reader and not against
 * leafos' own arithmetic. */
static int fixture_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
  (void)ctx;
  if (addr > g_pack_len || len > g_pack_len || addr + len > g_pack_len)
    return -1;
  memcpy(out, g_pack + addr, len);
  return 0;
}

static int fixture_write(void *ctx, uint32_t addr, const uint8_t *in,
                         uint32_t len) {
  (void)ctx;
  (void)addr;
  (void)in;
  (void)len;
  return -1; /* the fixture is read-only here, like the mounted window */
}

static int fixture_erase(void *ctx, uint32_t addr, uint32_t len) {
  (void)ctx;
  (void)addr;
  (void)len;
  return -1;
}

static uint32_t fixture_capacity(void *ctx) {
  (void)ctx;
  return g_pack_len;
}

static uint32_t fixture_erase_size(void *ctx) {
  (void)ctx;
  return 4096u;
}

static int open_fixture_cat(pica_cat_t *cat) {
  pica_io_t io;
  io.read = fixture_read;
  io.write = fixture_write;
  io.erase = fixture_erase;
  io.capacity = fixture_capacity;
  io.erase_size = fixture_erase_size;
  io.ctx = 0;
  return pica_open(&io, 0u, cat) == PICA_OK ? 1 : 0;
}

int main(void) {
  lk_core *c;
  lk_audio_desc_t d;
  uint32_t first_asset;
  int32_t first_ordinal = -1;

  if (!load_pack())
    return 1;

  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 1;

  /* ── audio-unmounted-refuses ───────────────────────────────────────────
   * No pack: there is no catalog to read a record out of, so the answer is 0
   * and the out param keeps every sentinel byte. */
  {
    case_name("audio-unmounted-refuses");
    poison_desc(&d);
    CHECK(lk_audio_current(c, &d) == 0,
          "no mount: there is no current record to describe");
    CHECK(desc_is_poisoned(&d), "and the out param was NOT written");
    CHECK(lk_audio_current(c, 0) == 0, "a NULL out param is refused, not dereferenced");
  }

  /* ── ordinal-unmounted-refuses ─────────────────────────────────────────
   * No catalog, no record to number: -1, which lk_record_bind refuses by range
   * (its bound is 0..255), so "no ordinal" can never be mistaken for record 0. */
  {
    case_name("ordinal-unmounted-refuses");
    CHECK(lk_record_ordinal_current(c) == -1,
          "no mount: there is no record ordinal to report");
    CHECK(lk_record_ordinal_current(0) == -1,
          "and a NULL core is -1, not a dereference");
    CHECK(lk_record_bind(c, lk_record_ordinal_current(c)) ==
              LK_USER_ERR_RANGE,
          "so binding the refusal is REFUSED, not silently record 0");
  }

  /* ── audio-current-track ───────────────────────────────────────────────
   * The mount loads the CURRENT release's records into the transport queue
   * (src/pack.c queue_load_current -> weaver_load_release), so the descriptor
   * is available as soon as the pack is mounted. */
  {
    case_name("audio-current-track");
    CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
          "the pinned fixture mounts");
    CHECK(lk_pack_release_count(c) > 0, "and it has releases");
    CHECK(lk_queue_count(c) > 0,
          "the mount filled the transport for the current release");

    poison_desc(&d);
    CHECK(lk_audio_current(c, &d) == 1,
          "the transport's record describes its audio");
    CHECK(d.codec == LK_AUDIO_CODEC_MP3, "the codec is MP3 (minimp3 on the device)");
    CHECK(d.sample_rate == 44100u, "44100 Hz, a bare Hz count (the fixture's own)");
    CHECK(d.channels == 1u || d.channels == 2u,
          "mono or stereo, never the 0 that means 'no metadata'");
    CHECK(d.asset != 0u,
          "the asset id is NON-ZERO: the fixture's audio is real, so 0 would "
          "mean the id never reached the frame");
    first_asset = d.asset;
    printf("AUDIO codec=%u channels=%u rate=%u asset=%lu release=%d track=%d\n",
           (unsigned)d.codec, (unsigned)d.channels, (unsigned)d.sample_rate,
           (unsigned long)d.asset, (int)lk_queue_release(c), lk_queue_track(c));

    /* The same descriptor, read twice, is the same four values: nothing in
     * this path is sticky, random or time-dependent. */
    {
      lk_audio_desc_t again;
      poison_desc(&again);
      CHECK(lk_audio_current(c, &again) == 1, "a second read answers");
      CHECK(memcmp(&again, &d, sizeof(d)) == 0,
            "and it is byte-identical (no sticky, no clock, no RNG)");
    }
  }

  /* ── ordinal-current-record ────────────────────────────────────────────
   * THE CROSS-CHECK. The ordinal is the record's index in the CATALOG, so it
   * must address the record whose AUDIO descriptor was just read — verified
   * through pica directly (open_fixture_cat), not through leafos' own
   * arithmetic, and then bound: `lk_record_bind(ordinal)` is LK_USER_OK and
   * `lk_record_current` reads the same number back. That is the host half of
   * the PLAYING like, with no guessed index anywhere in the path. */
  {
    pica_cat_t cat;
    pica_rec_t rec;
    pica_audio_t audio;
    int32_t ordinal = lk_record_ordinal_current(c);
    case_name("ordinal-current-record");
    CHECK(ordinal >= 0, "the mounted transport entry HAS a record ordinal");
    CHECK(ordinal < (int32_t)LK_USER_LIKED_RECORDS,
          "and it is inside the LIKED bitset's bound, so a bind can address it");
    CHECK(open_fixture_cat(&cat) == 1, "the fixture opens under pica directly");
    CHECK(ordinal < (int32_t)cat.record_count,
          "and inside the catalog's record count");
    memset(&rec, 0, sizeof(rec));
    CHECK(pica_record_at(&cat, (uint32_t)ordinal, &rec) == PICA_OK,
          "pica finds a record at that ordinal");
    CHECK(rec.album_id == (uint32_t)lk_queue_release(c),
          "and its album_id IS the transport's release");
    CHECK((int)rec.track_no == lk_queue_track(c),
          "and its track_no IS the transport's track");
    memset(&audio, 0, sizeof(audio));
    CHECK(pica_audio_at(&cat, &rec, &audio) == PICA_OK,
          "that record carries an AUDIO frame");
    CHECK((uint32_t)audio.asset == d.asset,
          "the ordinal addresses the SAME record lk_audio_current described "
          "(the two accessors agree on the asset)");
    CHECK(audio.codec == d.codec && audio.channels == d.channels &&
              audio.sample_rate == d.sample_rate,
          "and on codec, channels and rate: one record, read twice");
    printf("ORDINAL current=%d release=%d track=%d asset=%lu records=%u\n",
           (int)ordinal, (int)lk_queue_release(c), lk_queue_track(c),
           (unsigned long)audio.asset, (unsigned)cat.record_count);

    /* The number is BINDABLE and the name validates: this is why the export
     * exists. Unbind afterwards so the cases below see a clean name. */
    CHECK(lk_record_bind(c, ordinal) == LK_USER_OK,
          "the host can bind the ordinal the catalog reported");
    CHECK(lk_record_current(c) == ordinal, "and reads exactly it back");
    CHECK(lk_liked(c, ordinal) == 0 || lk_liked(c, ordinal) == 1,
          "and the bound index addresses a readable LIKED bit");
    lk_record_unbind(c);
    CHECK(lk_record_current(c) == -1, "unbinding clears it again");
    first_ordinal = ordinal;
  }

  /* ── audio-follows-the-transport ───────────────────────────────────────
   * Move the grid to another release. lk_pack_tick reloads the queue for the
   * release the grid is on, so the descriptor must describe THAT record. The
   * fixture's ten records are ten different songs, so the asset id must move:
   * an accessor that returned a constant would pass every check above and
   * fail this one. */
  {
    lk_audio_desc_t other;
    int32_t other_asset;
    case_name("audio-follows-the-transport");
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
    lk_browse_set(&c->browse, 1);
    c->reg.crate.selected = 1;
    lk_tick(c, 0, 0);
    CHECK(lk_pack_current(c) == 1, "the grid moved to release 1");
    CHECK(lk_queue_release(c) == lk_pack_release_id(c, 1),
          "and the transport loaded THAT release");
    poison_desc(&other);
    CHECK(lk_audio_current(c, &other) == 1,
          "the new current record describes its audio too");
    printf("AUDIO moved release=%d track=%d asset=%lu (was %lu)\n",
           (int)lk_queue_release(c), lk_queue_track(c),
           (unsigned long)other.asset, (unsigned long)first_asset);
    CHECK(other.asset != first_asset,
          "the asset id followed the transport (it is not a constant)");
    other_asset = (int32_t)other.asset;
    CHECK(other_asset != 0, "and it is non-zero as well");

    /* Back to release 0: the descriptor is the one we started with, so the
     * read is a pure function of (catalog, transport entry). */
    lk_browse_set(&c->browse, 0);
    c->reg.crate.selected = 0;
    lk_tick(c, 0, 0);
    poison_desc(&d);
    CHECK(lk_audio_current(c, &d) == 1, "the return to release 0 answers");
    CHECK(d.asset == first_asset, "and it is the release-0 asset again");
  }

  /* ── ordinal-follows-the-transport ─────────────────────────────────────
   * The ordinal is the CURRENT entry's record, not a constant and not the
   * release index: another release is another record (the fixture is one song
   * per release, so the ordinal moves with it), and coming back restores it. */
  {
    int32_t moved;
    case_name("ordinal-follows-the-transport");
    lk_browse_set(&c->browse, 1);
    c->reg.crate.selected = 1;
    lk_tick(c, 0, 0);
    moved = lk_record_ordinal_current(c);
    printf("ORDINAL moved=%d (was %d) release=%d\n", (int)moved,
           (int)first_ordinal, (int)lk_queue_release(c));
    CHECK(moved >= 0, "the moved transport entry has an ordinal too");
    CHECK(moved != first_ordinal,
          "and it CHANGED: the ordinal follows the transport (it is not a "
          "constant, and it is not the release index)");

    lk_browse_set(&c->browse, 0);
    c->reg.crate.selected = 0;
    lk_tick(c, 0, 0);
    CHECK(lk_record_ordinal_current(c) == first_ordinal,
          "returning to release 0 restores the first ordinal");
  }

  /* ── audio-no-record-refuses ───────────────────────────────────────────
   * THE REFUSAL. A transport entry that matches no catalog record is not a
   * descriptor: the accessor returns 0 and writes NOTHING, so a caller that
   * reads the struct after a 0 can never read a half-filled one. The entry is
   * written through weaver's own API on the transport queue the core hands out
   * (lk_transport_queue) — no private struct is reached into, and the state is
   * restored afterwards so the claims above stay valid. */
  {
    weaver_queue_t *q = lk_transport_queue(c);
    uint16_t count_before;
    int32_t rel_before;
    int track_before;
    case_name("audio-no-record-refuses");
    CHECK(q != 0, "the core hands out its transport queue while mounted");
    if (q != 0) {
      count_before = weaver_count(q);
      rel_before = lk_queue_release(c);
      track_before = lk_queue_track(c);

      CHECK(weaver_append(q, NO_SUCH_RELEASE, 1u) == WEAVER_OK,
            "a fabricated entry for a release no record carries is accepted by "
            "the queue (the queue does not know the catalog)");
      CHECK(lk_queue_release(c) == rel_before,
            "appending did not move the cursor off the entry that was playing");
      /* Put the cursor on it: seek takes a playback position. */
      CHECK(weaver_seek(q, (uint16_t)(weaver_count(q) - 1u)) == WEAVER_OK,
            "the cursor moves onto the fabricated entry");

      poison_desc(&d);
      CHECK(lk_audio_current(c, &d) == 0,
            "an entry with NO matching record is refused, not guessed");
      CHECK(desc_is_poisoned(&d),
            "and the out param was NOT written: not one byte describes a record "
            "that does not exist");
      CHECK(lk_record_ordinal_current(c) == -1,
            "and there is NO ordinal: -1, never record 0, so a host that binds "
            "it is refused instead of liking a song nobody played");
      printf("AUDIO refusal release=%d count=%u poisoned=%d ordinal=%d\n",
             (int)lk_queue_release(c), (unsigned)weaver_count(q),
             desc_is_poisoned(&d), (int)lk_record_ordinal_current(c));

      /* Restore: drop the fabricated entry and put the cursor back, so the
       * refusal is proven to have changed nothing it did not own. */
      CHECK(weaver_remove_at(q, (uint16_t)(weaver_count(q) - 1u)) == WEAVER_OK,
            "the fabricated entry is removable");
      CHECK((int)weaver_count(q) == (int)count_before,
            "and the queue is the mount's own again");
      if (track_before > 0) {
        CHECK(weaver_seek(q, 0) == WEAVER_OK, "the cursor is back at position 0");
      }
      CHECK(lk_queue_release(c) == rel_before,
            "with the release the transport was on");
    }
  }

  lk_pack_unmount(c);
  /* After the unmount there is no catalog: the ordinal is -1 again, so an
   * unmount can never leave a stale number for a bind. */
  CHECK(lk_record_ordinal_current(c) == -1,
        "unmounted: no ordinal (the transport entry is gone with the pack)");
  if (g_failures != 0) {
    printf("FAILURES: %d\n", g_failures);
    return 1;
  }
  printf("OK audio-desc cases\n");
  return 0;
}
