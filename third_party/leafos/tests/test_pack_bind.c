/* test_pack_bind.c — the mounted catalog's gates (leafos_pack.h, src/pack.c).
 *
 * Claims, one gate each:
 *
 *   no-mount-golden  with no pack mounted, BROWSE and PLAYING hash to their
 *                    committed placeholder frames — the placeholder
 *                    carousel and the BASE disc + rim + pip, drawn with NO
 *                    face bound. The same holds after a mount/unmount round
 *                    trip, so the pack path cannot leave a byte behind.
 *   mount            the pinned fixture pack (the pin's
 *                    fixtures/catalog.seed.pack, committed in the submodule, so
 *                    the gate needs no network) mounts through pica's reader:
 *                    releases, ascending ids, a folded title each, both
 *                    artefacts each — and the mount's WINDOW is a small
 *                    fraction of the 676,888 B image.
 *   refusals         a bad magic, a truncated window and a pack with no art
 *                    section each refuse with a NAMED code; a refusal mounts
 *                    NOTHING (the previous mount and the previous frame
 *                    survive), and on an unmounted core the frame is still the
 *                    placeholder.
 *   tiles            BROWSE draws the pack's RELEASES as a carousel: the
 *                    centred release's MEDALLION, tilted/scaled TILE side
 *                    covers around it, the cursor centred. A release whose
 *                    medallion or tile descriptor is corrupt falls back to
 *                    the tile/placeholder — not a blank.
 *   medallion        PLAYING's centre is the current release's MEDALLION in
 *                    the 176x176 snapshot, it rotates one step a second, it
 *                    changes when the BROWSE selection moves, and it is
 *                    replaced by the placeholder when no pack is mounted.
 *   mounted-frames   the COMMITTED full-frame pins for a MOUNTED pack: BROWSE's
 *                    medallion + tile sides (with the real face bound)
 *                    and PLAYING's decoded medallion. The missing half of
 *                    no-mount-golden, which only ever pinned the placeholders.
 *
 * Usage: leafos-pack-tests --gate <name>
 *        leafos-pack-tests --frame browse|playing <out.ppm>
 * Exit non-zero on any failure. Host code: libc is fine here (this binary is
 * never linked into the module).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* THE ONE TABLE: the four pack frames (and the two gates that pin none). */
#include "scenes_expect.h"

#include "leafos_core.h"
#include "leafos_image.h" /* the tile sampler is lk_image_draw (gate: tiles) */
#include "leafos_pack.h"

#include "pica/pica.h" /* the negative fixtures are located THROUGH the reader */

#include "radial.h" /* LK_RADIAL_CX / LK_RADIAL_CY: the panel's centre */

/* The real baked face, for the two review frames and the caption gate. This
 * TU is the one that instantiates the generated tables. */
#define SEPIA_METRICS_IMPLEMENT 1
#include "sepia_metrics.h"

#ifndef LEAFOS_SRCDIR
#define LEAFOS_SRCDIR "."
#endif
#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD LEAFOS_SRCDIR "/third_party/kin-engines"
#endif

#define PACK_PATH LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"
#define FONT_DIR LEAFOS_SRCDIR "/fonts/ppneuemontreal-book"

/* The two committed placeholder frames, drawn with no face bound (BROWSE:
 * screen BROWSE, ring on, cursor on cell 1, no pack, one tick).
 *
 * BROWSE RE-BASELINED 2026-11-09, PLAYING NOT MOVED, for the BARE APERTURE
 * EDGE: the permanent 1 px rim outline at r 118 is gone (radial.c band_bezel
 * paints the ring only while the tap flash lives), so the BROWSE frame moves
 * by exactly one 1 px circle — differencing HEAD against this tree puts all
 * 729 changed pixels in the annulus r 117.32..118.60 around (120,120) and 0
 * outside it; the tiles, cursor, scrim and chrome are byte-identical.
 * PLAYING does not move because the quadrant face draws no band_bezel ring,
 * which is the confinement check that this was a rim and not a repaint.
 *
 * WHAT CHANGED IN THE BLOB: nothing. These two goldens are FRAME hashes, and
 * this change touches no persisted byte — test_core.c's PACKSTATE check still
 * measures exactly ONE differing payload byte between a plain and a mounted
 * core, at blob offset 37, and it is the catalogue's item count (crate.count ==
 * lk_pack_release_count == 10 here), not a pixel. The CRC over it moves with
 * it and is not counted.
 *
 * RE-BASELINED 2026-11-10 FOR THE PHANTOM VOLUME ARC, and only for it. The
 * status band's context arc now reads the page's declared `arc`
 * (docs/SCREEN.md step 3's wiring half) instead of defaulting to `c->volume`,
 * so BROWSE (LK_ARC_NONE) and PLAYING (LK_ARC_SEEK, seek 0) stop painting a
 * 90.35-degree volume arc neither of them owns. Measured by differencing the
 * HEAD frames against these: BROWSE 355 B, PLAYING 350 B, every changed byte
 * in the annulus r 115.4..117.6 around (120,120), 0 B anywhere else — the
 * placeholder tiles, the disc, the rim and the pip are byte-identical.
 *
 * RE-BASELINED AGAIN, BROWSE ONLY, for the battery's quarter arc. The band's
 * second arc (the battery, 12 o'clock counter-clockwise) was unconditional, so
 * BROWSE — which declares arc = LK_ARC_NONE — still carried a 90.00-degree arc
 * at r 117 in its top-left; with no LK_EV_POWER ever arriving, which is the
 * browser's state, that was the hollow UNKNOWN placeholder. It is now gated on
 * the same declaration (src/screens/layout.c, lk_screen_declares_arc), so the
 * four arc=none screens paint no value arc in the bezel band.
 *   BROWSE  0xe88100330e643609 -> 0xc07998f1d62f017b   353 B, all of it in
 *           r 115..118 around (120,120), 0 B outside r 120, 0 B off the arc
 *   PLAYING 0xe672f3462cc6648d   UNCHANGED — the control: PLAYING declares
 *           LK_ARC_SEEK and keeps the battery arc, so it cannot move.
 * Re-pinned from the runner's own PLACEHOLDER printout, never by arithmetic.
 *
 * AND PLAYING MOVES TOO, 2026-11-10, for the placeholder's REMOVAL (layout.c
 * no longer draws the hollow quarter-arc for an unknown battery level). The
 * sentence above called PLAYING "the control ... it cannot move"; that was
 * true only while the placeholder was painted for every arc-DECLARING screen,
 * which is what PLAYING is (LK_ARC_SEEK). It moved:
 *   PLAYING 0xe672f3462cc6648d -> 0x444d03a30920cae5
 * BROWSE did NOT move (0xc07998f1d62f017b, byte-identical) and it is the
 * control now, for the sharper reason: BROWSE declares LK_ARC_NONE, so the
 * declaration branch was already drawing nothing there. */
/* THE NUMBERS ARE ROWS IN tests/scenes_expect.c: pack_browse_placeholder and
 * pack_playing_placeholder. The names stay (they are this file's vocabulary for
 * the two unmounted frames); the copies do not. */
#define BROWSE_PLACEHOLDER sce_expect_frame("pack_browse_placeholder")
#define PLAYING_PLACEHOLDER sce_expect_frame("pack_playing_placeholder")

/* The shipped image, from the pin (676,888 B for TEN releases at the
 * kin-engines 7d1a33b pin — the catalogue was reduced to ten songs with real
 * audio; it was 1,382,037 B for 20 releases at 5f4993e, and 1,103,671 B for 16
 * at 619ce71). The mount must never read anything like this much: that is what
 * "bounded window" means, and the ceiling below is a real gate, not a report. */
#define PACK_BYTES_EXPECTED 676888u
#define PACK_RELEASES_EXPECTED 10
/* The mount's window is linear in RECORDS (the release enumeration walks the
 * record section once, plus the folded-name tables). At the 7d1a33b pin the
 * fixture is TEN records: 26,856 B at the 165-record image (619ce71), 42,116 B
 * at 213 records (5f4993e), 3,098 B measured now — 0.46% of the image. The
 * ceiling stays where it was, because it is a gate and not a report: 48 KiB
 * still fails a mount that starts reading pixels, whatever the catalogue size. */
#define MOUNT_READ_CEILING 49152u

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static int g_failures = 0;

static uint8_t g_pack[PACK_BYTES_EXPECTED + 4096]; /* the fixture, read once  */
static uint8_t g_pack2[PACK_BYTES_EXPECTED + 4096]; /* a mutable copy          */
static uint8_t g_atlas[232 * 232 * 3];
static uint32_t g_pack_len;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s\n", (msg));                                     \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

/* ══ THE DESIGN-GOLDENS SWITCH (LEAFOS_DESIGN_GOLDENS) ═════════════════════
 *
 * The same switch, the same tokens, as tests/test_frame_golden.c,
 * tests/test_core.c and tests/leafos.test.mjs; docs/SCREEN.md states the
 * convention once, for all of them and for scripts/gate.sh.
 *
 * A DESIGN golden pins PIXELS of the shipped composition. Those are the pins a
 * redesign moves, and re-baselining them belongs in the commit that changes the
 * design. OPT-IN: unset, empty or anything outside 1,true,yes,on leaves every
 * pin enforced, which is what the gate did before the switch existed.
 *
 * WHAT IT IS NOT: a way past a property. The rows it excuses are named below
 * one by one, they are the row's PIXEL pins, and the rows that prove
 * correctness (aperture, determinism, parity, integrity, work budgets) have no
 * SKIP_RETURN_CODE and never read this switch.
 *
 * HOW IT IS VISIBLE: ctest's own skip primitive. The binary returns
 * LK_DESIGN_SKIP_EXIT, CMakeLists.txt gives the row SKIP_RETURN_CODE 77, and
 * ctest's DEFAULT summary then reports it — `***Skipped` on the row and a count
 * in "The following tests did not run:". A printf from a passing row is
 * discarded by ctest unless -V, which is why the previous attempt was
 * reverted. */
#define LK_DESIGN_SKIP_EXIT 77

/* Say, by name, that this row's design pin is not being compared, and answer
 * ctest's skip code (SKIP_RETURN_CODE in CMakeLists.txt). */
static int design_goldens_skip(const char *gate) {
  printf("DESIGN SKIP %s (LEAFOS_DESIGN_GOLDENS is on)\n", gate);
  printf("DESIGN MODE: 1 design golden(s) SKIPPED — green does not mean "
         "verified\n");
  return LK_DESIGN_SKIP_EXIT;
}

/* The rows in THIS binary that pin the shipped composition's pixels. Only
 * these answer the switch; everything else in here is correctness and has no
 * SKIP_RETURN_CODE.
 *
 * THE LIST IS THE TABLE'S, NOT A STRING ARRAY HERE: a gate is excusable when it
 * owns a row in tests/scenes_expect.c and EVERY row it owns is SCE_DESIGN
 * (sce_gate_skippable). medallion and medallion-fallback pin no number — they
 * own a frame-0 row each, which is what keeps this list in one place. */
static int design_gate(const char *gate) {
  return sce_gate_owns(gate) && sce_gate_skippable(gate);
}

/* ── The fixture ───────────────────────────────────────────────────────── */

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
  return n > 0 ? 1 : 0;
}

static int load_atlas(void) {
  FILE *f;
  size_t n;
  f = fopen(FONT_DIR "/atlas.rgb", "rb");
  if (f == 0) {
    printf("CHECK FAILED: cannot open %s\n", FONT_DIR "/atlas.rgb");
    return 0;
  }
  n = fread(g_atlas, 1, sizeof(g_atlas), f);
  fclose(f);
  return n == sizeof(g_atlas) ? 1 : 0;
}

static void bind_face(lk_core *c) {
  lk_text_bind_metrics(c, &sepia_font_ppneuemontreal_book);
  (void)lk_text_bind_atlas(c, g_atlas, 232, 232);
}

/* ── The two pinned scenarios ──────────────────────────────────────────── */

static uint64_t browse_placeholder_frame(uint8_t *arena) {
  lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 0;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_menu_polar_set(c, 1);
  lk_browse_set(&c->browse, 1);
  c->reg.crate.selected = 1;
  lk_tick(c, 0, 0);
  return lk_frame_hash(c);
}

static uint64_t playing_placeholder_frame(uint8_t *arena) {
  lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 0;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  lk_tick(c, 0, 0);
  return lk_frame_hash(c);
}

static void hash_str(char *buf, size_t cap, uint64_t h) {
  snprintf(buf, cap, "0x%016llx", (unsigned long long)h);
}

/* ── gate: no-mount-golden ─────────────────────────────────────────────── */

static int gate_no_mount_golden(void) {
  char got[24];
  char want[24];
  uint64_t h;
  lk_core *c;

  memset(g_arena, 0, sizeof(g_arena));
  h = browse_placeholder_frame(g_arena);
  hash_str(got, sizeof(got), h);
  hash_str(want, sizeof(want), BROWSE_PLACEHOLDER);
  printf("PLACEHOLDER browse=%s want=%s\n", got, want);
  CHECK(h == (uint64_t)BROWSE_PLACEHOLDER,
        "with no pack mounted, BROWSE is the committed placeholder frame");

  memset(g_arena, 0, sizeof(g_arena));
  h = playing_placeholder_frame(g_arena);
  hash_str(got, sizeof(got), h);
  hash_str(want, sizeof(want), PLAYING_PLACEHOLDER);
  printf("PLACEHOLDER playing=%s want=%s\n", got, want);
  CHECK(h == (uint64_t)PLAYING_PLACEHOLDER,
        "with no pack mounted, PLAYING is the committed placeholder frame");

  /* A mount/unmount round trip must leave the SAME frame: unmount restores the
   * catalogue's item count and the centre's content, so nothing of the pack
   * survives it. */
  if (load_pack()) {
    memset(g_arena, 0, sizeof(g_arena));
    c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "init for the round trip");
    if (c != 0) {
      lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
      lk_menu_polar_set(c, 1);
      lk_browse_set(&c->browse, 1);
      c->reg.crate.selected = 1;
      lk_tick(c, 0, 0);
      CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
            "the fixture pack mounts");
      lk_tick(c, 0, 0);
      lk_pack_unmount(c);
      lk_tick(c, 0, 0);
      h = lk_frame_hash(c);
      hash_str(got, sizeof(got), h);
      printf("PLACEHOLDER browse_after_roundtrip=%s\n", got);
      CHECK(h == (uint64_t)BROWSE_PLACEHOLDER,
            "a mount/unmount round trip restores the placeholder frame");
      CHECK(lk_pack_mounted(c) == 0, "and the core reads unmounted");
      CHECK((int)c->reg.crate.count == 8,
            "and the catalogue's row count is back to the crate's eight");
    }
  }
  return g_failures;
}

/* ── gate: mount ───────────────────────────────────────────────────────── */

static int gate_mount(void) {
  lk_core *c;
  int32_t i;
  uint32_t reads;
  uint32_t art;
  uint8_t title[LK_PACK_TITLE_MAX];
  uint32_t tlen;

  if (!load_pack())
    return 1;
  printf("PACK bytes=%u expected=%u\n", g_pack_len, PACK_BYTES_EXPECTED);
  CHECK(g_pack_len == PACK_BYTES_EXPECTED,
        "the fixture is the shipped image's size");

  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 1;

  CHECK(lk_pack_mounted(c) == 0, "a fresh core has no pack");
  CHECK(lk_pack_release_count(c) == 0, "and no releases");
  CHECK(lk_pack_current(c) == -1, "and no current release");

  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
        "the pinned fixture pack mounts");
  CHECK(lk_pack_mounted(c) == 1, "the core reads mounted");
  CHECK(lk_pack_release_count(c) == PACK_RELEASES_EXPECTED,
        "TEN releases (one song each), not the record count");
  /* The carousel's ITEM SOURCE follows the catalog. Every INPUT path resolves
   * against crate.count (src/input.c: the pointer tap's cell bound, the
   * absolute select, the wheel's clamp), so leaving it at the demo eight
   * would draw 20 covers and make releases 8..19 untappable — a catalogue whose second
   * half can never become the current release, and so never reach PLAYING's
   * medallion. `reach` below is the gate that measures exactly that. */
  CHECK((int)c->reg.crate.count == (int)PACK_RELEASES_EXPECTED,
        "the mount arms the catalogue's row count to the release list");

  reads = lk_pack_mount_reads(c);
  art = lk_pack_art_reads(c);
  printf("PACK mount_reads=%u art_reads_at_mount=%u pack_bytes=%u\n", reads, art,
         g_pack_len);
  printf("PACK load_reads=%u (the transport's queue fill: weaver walks the "
         "record section twice)\n",
         lk_pack_load_reads(c));
  CHECK(reads > 0u, "the mount read a window");
  CHECK(reads < MOUNT_READ_CEILING,
        "the mount's window is bounded (a fraction of the image, not the "
        "image)");
  CHECK(reads < g_pack_len / 8u, "and it is nowhere near the whole pack");

  /* THE SNAPSHOT IS THE WIRE ARTEFACT, BYTE FOR BYTE, AND NO PER-PIXEL
   * QUANTISE PUT IT THERE. Two measurements, because either alone is cheap to
   * satisfy the wrong way:
   *
   *   BYTES  the surface the centre rotates is byte-identical to the MEDALLION
   *          pica hands out for the current release. A dithered or
   *          pre-quantised intermediate, or an expand-and-store pass that
   *          moved one bit, differs here at once.
   *   COST   the reload that fills it serves one artefact's worth of window
   *          bytes — the 61,952 B of texels plus the descriptor and the size
   *          query in front of them — so the bytes arrive in ONE read rather
   *          than as 30,976 per-pixel visits.
   *
   * The third leg is a SOURCE claim (adoption_source_check): snapshot_load's
   * body carries no lk_color_quant_px, no lk_image_put and no lk_image_at, so
   * there is no second pass for the byte compare above to miss. */
  {
    static uint8_t wire[(size_t)LK_MEDALLION_SMALL_BYTES];
    const uint8_t *snap = lk_med_small(c);
    uint16_t aw = 0;
    uint16_t ah = 0;
    uint16_t afmt = 0;
    uint32_t before;
    uint32_t cost;
    int32_t cur = lk_pack_current(c);
    int32_t moved;
    char msg[192];

    CHECK(lk_pack_medallion_ready(c) == 1,
          "the mount armed the medallion snapshot for the current release");
    CHECK(lk_pack_art(c, cur, LK_PACK_ART_MEDALLION, wire,
                      (uint32_t)sizeof(wire), &aw, &ah, &afmt) == LK_PACK_OK &&
              aw == (uint16_t)LK_MEDALLION_D &&
              ah == (uint16_t)LK_MEDALLION_D && afmt == 1u,
          "the wire MEDALLION is 176x176 RGB444 (the size the snapshot holds)");
    snprintf(msg, sizeof(msg),
             "and the medallion snapshot is BYTE-IDENTICAL to the wire "
             "artefact: 61,952 bytes copied, not 30,976 pixels re-encoded "
             "(differing bytes: %d)",
             memcmp(snap, wire, sizeof(wire)));
    CHECK(memcmp(snap, wire, sizeof(wire)) == 0, msg);

    /* One reload, measured: move the selection, let the tick load it, and put
     * the selection back so the rest of this gate reads the state it expects. */
    before = lk_pack_art_reads(c);
    lk_browse_set(&c->browse, cur == 0 ? 1 : 0);
    lk_pack_tick(c);
    cost = lk_pack_art_reads(c) - before;
    moved = lk_pack_current(c);
    printf("PACK snapshot_reload_reads=%u current=%d of=%d\n", cost,
           (int)moved, (int)cur);
    CHECK(moved != cur, "the tick moved the current release");
    CHECK(lk_pack_medallion_ready(c) == 1,
          "and armed the new release's medallion");
    snprintf(msg, sizeof(msg),
             "the reload served ONE artefact (%u B for a %u B artefact, "
             "descriptor included): no per-pixel pass over the window",
             cost, (unsigned)LK_MEDALLION_SMALL_BYTES);
    CHECK(cost >= (uint32_t)LK_MEDALLION_SMALL_BYTES &&
              cost <= (uint32_t)LK_MEDALLION_SMALL_BYTES + 1024u,
          msg);
    lk_browse_set(&c->browse, cur);
    lk_pack_tick(c);
    CHECK(lk_pack_medallion_ready(c) == 1 && lk_pack_current(c) == cur,
          "and the selection is back on the original release with its "
          "medallion armed");
  }

  for (i = 0; i < (int)PACK_RELEASES_EXPECTED; i++) {
    int32_t id = lk_pack_release_id(c, i);
    CHECK(id > 0, "every release has a positive id");
    if (i > 0)
      CHECK(id > lk_pack_release_id(c, i - 1), "release ids ascend");
    CHECK(lk_pack_has_art(c, i, LK_PACK_ART_TILE) == 1,
          "every release carries TILE art");
    CHECK(lk_pack_has_art(c, i, LK_PACK_ART_MEDALLION) == 1,
          "every release carries MEDALLION art");
    tlen = 0;
    CHECK(lk_pack_release_title(c, i, title, sizeof(title), &tlen) ==
              LK_PACK_OK,
          "every release has a folded title");
    CHECK(tlen > 0u, "and it is not empty");
  }
  /* The documentation's sample: the first release is a pica album id and its
   * caption is the lead track's folded title (lowercase ASCII, as the wire
   * stores it). Printed, because it is the one thing the pack cannot name. */
  tlen = 0;
  if (lk_pack_release_title(c, 0, title, sizeof(title), &tlen) == LK_PACK_OK &&
      tlen > 0u) {
    printf("PACK release0 id=%d title=\"%.*s\"\n", lk_pack_release_id(c, 0),
           (int)tlen, (const char *)title);
  }
  CHECK(lk_pack_current(c) == 0, "the cursor starts on release 0");
  lk_browse_set(&c->browse, 5);
  CHECK(lk_pack_current(c) == 5, "the BROWSE cursor IS the current release");
  lk_browse_set(&c->browse, 99);
  CHECK(lk_pack_current(c) == (int32_t)PACK_RELEASES_EXPECTED - 1,
        "and a cursor past the list clamps to the last release");

  /* The first tile: what a draw actually costs. */
  {
    uint32_t before = lk_pack_art_reads(c);
    int drawn;
    drawn = lk_pack_draw_tile(c, 0, 42, 42);
    printf("PACK first_tile_bytes=%u drawn=%d\n", lk_pack_art_reads(c) - before,
           drawn);
    CHECK(drawn == 1, "the first tile draws");
    CHECK(lk_pack_art_reads(c) - before < 8192u,
          "drawing one tile reads one tile's worth of bytes");
  }
  return g_failures;
}

/* ── gate: refusals ────────────────────────────────────────────────────── */

/* The art section's absolute offset, located THROUGH pica's reader. The
 * negative fixtures need to WRITE one field of a copy, which is a fixture
 * builder's job — but even finding the section goes through pica_open, so this
 * test never grows a second parser. */
struct lk_pack_test_win {
  const uint8_t *b;
  uint32_t n;
};

static int lk_pack_test_read(void *ctx, uint32_t addr, uint8_t *out,
                             uint32_t len) {
  struct lk_pack_test_win *w = (struct lk_pack_test_win *)ctx;
  uint32_t i;
  if (w == 0 || out == 0)
    return -1;
  if (addr > w->n || len > w->n || addr + len > w->n)
    return -1;
  for (i = 0; i < len; i++)
    out[i] = w->b[addr + i];
  return 0;
}

static uint32_t lk_pack_test_cap(void *ctx) {
  return ((struct lk_pack_test_win *)ctx)->n;
}

static uint32_t art_off_of(const uint8_t *bytes, uint32_t len) {
  pica_cat_t cat;
  pica_io_t io;
  struct lk_pack_test_win w;
  w.b = bytes;
  w.n = len;
  io.read = lk_pack_test_read;
  io.write = 0;
  io.erase = 0;
  io.capacity = lk_pack_test_cap;
  io.erase_size = 0;
  io.ctx = &w;
  if (pica_open(&io, 0u, &cat) != PICA_OK)
    return 0u;
  return cat.art_off;
}

static int gate_refusals(void) {
  lk_core *c;
  uint32_t art_off;
  uint64_t mounted_frame;
  int rc;

  if (!load_pack())
    return 1;

  /* ── on an UNMOUNTED core: a refusal binds nothing and the frame is still
   *    the placeholder ─────────────────────────────────────────────────── */
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "init for the refusal gate");
  if (c == 0)
    return 1;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_menu_polar_set(c, 1);
  lk_browse_set(&c->browse, 1);
  c->reg.crate.selected = 1;

  memcpy(g_pack2, g_pack, g_pack_len);
  g_pack2[0] = (uint8_t)'X'; /* "XICA" */
  rc = lk_pack_mount(c, g_pack2, g_pack_len);
  printf("PACK refuse magic=%d name=\"%s\"\n", rc, lk_pack_status_name(rc));
  CHECK(rc == LK_PACK_ERR_MAGIC, "a bad magic refuses with PACK_ERR_MAGIC");
  CHECK(lk_pack_mounted(c) == 0, "and mounts nothing");

  rc = lk_pack_mount(c, g_pack, 64u); /* the header alone, then a cut */
  printf("PACK refuse truncated(64)=%d name=\"%s\"\n", rc,
         lk_pack_status_name(rc));
  CHECK(rc == LK_PACK_ERR_BOUNDS,
        "a truncated window refuses with PACK_ERR_BOUNDS");
  rc = lk_pack_mount(c, g_pack, 47u);
  CHECK(rc == LK_PACK_ERR_BOUNDS, "one byte short of the header still refuses");
  rc = lk_pack_mount(c, g_pack, 0u);
  CHECK(rc == LK_PACK_ERR_ARG, "an empty window is an argument refusal");
  rc = lk_pack_mount(c, 0, g_pack_len);
  CHECK(rc == LK_PACK_ERR_ARG, "a null window is an argument refusal");
  CHECK(lk_pack_mounted(c) == 0, "none of them mounted anything");

  lk_tick(c, 0, 0);
  printf("PACK unmounted_after_refusals=0x%016llx\n",
         (unsigned long long)lk_frame_hash(c));
  CHECK(lk_frame_hash(c) == (uint64_t)BROWSE_PLACEHOLDER,
        "the frame after every refusal is the placeholder, byte for byte");

  /* ── a pack with NO ART SECTION ──────────────────────────────────────── */
  art_off = art_off_of(g_pack, g_pack_len);
  printf("PACK art_off=%u\n", art_off);
  CHECK(art_off != 0u, "the shipped pack carries an art section");
  if (art_off != 0u && art_off + 4u <= g_pack_len) {
    memcpy(g_pack2, g_pack, g_pack_len);
    /* count = 0 at the section's own prefix: the image still opens (a legal
     * "no release has art") and the mount must refuse it by name. */
    g_pack2[art_off + 0u] = 0u;
    g_pack2[art_off + 1u] = 0u;
    g_pack2[art_off + 2u] = 0u;
    g_pack2[art_off + 3u] = 0u;
    rc = lk_pack_mount(c, g_pack2, g_pack_len);
    printf("PACK refuse no_art=%d name=\"%s\"\n", rc, lk_pack_status_name(rc));
    CHECK(rc == LK_PACK_ERR_NO_ART,
          "a pack with no art section refuses with PACK_ERR_NO_ART");
    CHECK(lk_pack_mounted(c) == 0, "and still mounts nothing");
  }

  /* ── on a MOUNTED core: a refusal leaves the mount INTACT ────────────── */
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK, "the good pack mounts");
  lk_tick(c, 0, 0);
  mounted_frame = lk_frame_hash(c);
  CHECK(mounted_frame != (uint64_t)BROWSE_PLACEHOLDER,
        "a mounted pack moves the BROWSE frame");
  memcpy(g_pack2, g_pack, g_pack_len);
  g_pack2[1] = (uint8_t)'X';
  rc = lk_pack_mount(c, g_pack2, g_pack_len);
  CHECK(rc == LK_PACK_ERR_MAGIC, "a bad magic over a live mount refuses");
  CHECK(lk_pack_mounted(c) == 1, "and the previous mount survives");
  CHECK(lk_pack_release_count(c) == PACK_RELEASES_EXPECTED,
        "with its release list intact");
  lk_tick(c, 0, 0);
  printf("PACK mounted_frame_survives=0x%016llx\n",
         (unsigned long long)lk_frame_hash(c));
  CHECK(lk_frame_hash(c) == mounted_frame,
        "and its frame is byte-identical (a refusal writes nothing)");
  return g_failures;
}

/* ── gate: carousel ───────────────────────────────────────────────────── */

/* Count the pixels of one cover that differ from the panel's base wash, and
 * report the cover's own ink signature (an FNV-1a over its bytes). Two
 * covers with equal signatures are the same picture, which is what "a
 * different release" must not be. */
static uint32_t cell_signature(const uint8_t *fb, int x, int y) {
  uint32_t h = 2166136261u;
  int u, v;
  for (v = 0; v < (int)LK_BROWSE_TILE_PX; v++) {
    for (u = 0; u < (int)LK_BROWSE_TILE_PX; u++) {
      h ^= fb[(size_t)(y + v) * LK_COLOR_STRIDE + (size_t)(x + u)];
      h *= 16777619u;
    }
  }
  return h;
}

/* The same hash over an explicit rectangle, for the carousel's slivers —
 * cell_signature's 52 px width would run off the 240 px frame at the
 * right edge. */
static uint32_t rect_signature(const uint8_t *fb, int x, int y, int w,
                               int h) {
  uint32_t s = 2166136261u;
  int u, v;
  for (v = 0; v < h; v++) {
    for (u = 0; u < w; u++) {
      s ^= fb[(size_t)(y + v) * LK_COLOR_STRIDE + (size_t)(x + u)];
      s *= 16777619u;
    }
  }
  return s;
}

/* ── THE ADOPTION, PROVED TWICE ─────────────────────────────────────────
 *
 * lk_image_draw is the tile blit's own pass lifted into the class; this is
 * what keeps it on the shipped path instead of going dead on arrival. Two
 * claims, because either alone is satisfiable by the wrong tree:
 *
 *   PIXELS  lk_pack_draw_tile and lk_image_draw, over the SAME wire bytes at
 *           the same origin, produce the same pixels and the same packed
 *           frame.
 *   SOURCE  src/pack.c's tile body CALLS the class and indexes no wire byte
 *           itself and carries no quantiser; its snapshot body expands
 *           through lk_image_at; and the medallion still plots through the
 *           ONE rotation walk, which a rect draw cannot be.
 *
 * The source half scans this tree the way tests/test_styles.c does, because
 * a live-vs-live pixel comparison cannot tell a call from a copy: the pair
 * would agree while the duplicate loop grew back beside the class. */
static int fn_body(const char *src, const char *sig, char *out, size_t cap) {
  const char *p = strstr(src, sig);
  const char *b;
  int depth = 0;
  size_t n = 0;

  if (p == 0)
    return 0;
  b = strchr(p, '{'); /* the definition's body, not a mention in prose */
  if (b == 0)
    return 0;
  for (; *b != '\0'; b++) {
    if (*b == '{')
      depth++;
    else if (*b == '}') {
      depth--;
      if (depth == 0) {
        out[n] = '\0';
        return 1;
      }
    }
    if (n + 1u >= cap)
      return 0;
    out[n++] = *b;
  }
  return 0;
}

static int adoption_source_check(void) {
  static char body[8192];
  char *src = 0;
  FILE *f;
  long len;

  f = fopen(LEAFOS_SRCDIR "/src/pack.c", "rb");
  CHECK(f != 0, "src/pack.c is readable (LEAFOS_SRCDIR is the source root)");
  if (f == 0)
    return 0;
  if (fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) <= 0 ||
      fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    CHECK(0, "src/pack.c could be measured");
    return 0;
  }
  src = (char *)malloc((size_t)len + 1u);
  if (src == 0 || fread(src, 1u, (size_t)len, f) != (size_t)len) {
    free(src);
    fclose(f);
    CHECK(0, "src/pack.c could be read whole");
    return 0;
  }
  fclose(f);
  src[len] = '\0';

  CHECK(fn_body(src, "int lk_pack_draw_tile(", body, sizeof(body)),
        "src/pack.c still defines lk_pack_draw_tile");
  CHECK(strstr(body, "lk_image_draw(") != 0,
        "THE TILE PATH CALLS lk_image_draw (the class is on the shipped path)");
  CHECK(strstr(body, "g_art[") == 0 && strstr(body, "lk_color_quant_px") == 0,
        "and the duplicate expansion/quantise loop is DELETED, not beside it");

  CHECK(fn_body(src, "static void snapshot_load(", body, sizeof(body)),
        "src/pack.c still defines snapshot_load");
  /* THE SNAPSHOT IS THE WIRE'S BYTES, and the SOURCE half of that claim: the
   * medallion is read into the snapshot itself (no module buffer, no
   * expand-and-store pass), so there is no per-pixel quantiser on the mount
   * path to drift from the wire — the byte equality is measured in
   * gate_mount. */
  CHECK(strstr(body, "lk_med_small(") != 0 && strstr(body, "g_art") == 0,
        "the MEDALLION is read into the arena snapshot, not into a module "
        "buffer");
  CHECK(strstr(body, "lk_color_quant_px") == 0 &&
            strstr(body, "lk_image_put(") == 0 &&
            strstr(body, "lk_image_at(") == 0,
        "and NO per-pixel quantise, store or expand runs on the mount path: "
        "the artefact lands as pica copied it");

  CHECK(fn_body(src, "int lk_pack_draw_medallion(", body, sizeof(body)),
        "src/pack.c still defines lk_pack_draw_medallion");
  CHECK(strstr(body, "lk_radial_blit_medallion(") != 0,
        "the medallion PLOT is still the one rotation walk (radial.c): a rect "
        "draw has no rotation and stops at dx == r - 1");
  free(src);
  return 1;
}

static int adoption_pixels(lk_core *c) {
  static uint8_t art[2u * LK_BROWSE_TILE_PX * LK_BROWSE_TILE_PX];
  static uint8_t ref[(size_t)LK_BROWSE_TILE_PX * LK_BROWSE_TILE_PX * 3u];
  static uint8_t reffb[(size_t)LK_COLOR_W * LK_COLOR_H];
  const int tx = LK_RADIAL_CX - (int)LK_BROWSE_TILE_PX / 2;
  const int ty = LK_RADIAL_CY - (int)LK_BROWSE_TILE_PX / 2;
  uint16_t aw = 0, ah = 0, afmt = 0;
  lk_image img;
  int diff = 0;
  int v;

  if (lk_pack_art(c, 0, LK_PACK_ART_TILE, art, (uint32_t)sizeof(art), &aw, &ah,
                  &afmt) != LK_PACK_OK ||
      aw == 0 || ah == 0 || aw > (uint16_t)LK_BROWSE_TILE_PX ||
      ah > (uint16_t)LK_BROWSE_TILE_PX) {
    CHECK(0, "release 0's TILE art is readable and fits its cell");
    return 0;
  }

  /* The shipped path, then the class over the same bytes at the same origin. */
  CHECK(lk_pack_draw_tile(c, 0, tx, ty) == 1, "the tile draws");
  c_quantize_frame(&c->cc, lk_tokens_dither_get(c));
  memcpy(reffb, c->fb, (size_t)LK_COLOR_W * LK_COLOR_H);
  for (v = 0; v < (int)ah; v++)
    memcpy(ref + (size_t)v * (size_t)aw * 3u,
           c->work + ((size_t)(ty + v) * LK_COLOR_W + (size_t)tx) * 3u,
           (size_t)aw * 3u);

  /* Wipe the rectangle: what follows is one draw and nothing else. */
  for (v = 0; v < (int)ah; v++)
    memset(c->work + ((size_t)(ty + v) * LK_COLOR_W + (size_t)tx) * 3u, 0x7f,
           (size_t)aw * 3u);
  img = lk_image_new(art, (int)aw, (int)ah, LK_FMT_RGB444, 0);
  CHECK(lk_image_draw(c, img, tx, ty, (int)aw, (int)ah, 255) > 0,
        "lk_image_draw paints the same rectangle");

  for (v = 0; v < (int)ah; v++) {
    const size_t at = ((size_t)(ty + v) * LK_COLOR_W + (size_t)tx) * 3u;
    if (memcmp(ref + (size_t)v * (size_t)aw * 3u, c->work + at,
               (size_t)aw * 3u) != 0)
      diff++;
  }
  c_quantize_frame(&c->cc, lk_tokens_dither_get(c));
  printf("TILE adoption rows_differ=%d frame_same=%d (%ux%u art)\n", diff,
         memcmp(reffb, c->fb, (size_t)LK_COLOR_W * LK_COLOR_H) == 0, (unsigned)aw,
         (unsigned)ah);
  CHECK(diff == 0,
        "the class draws the shipped tile byte for byte (no row may differ)");
  CHECK(memcmp(reffb, c->fb, (size_t)LK_COLOR_W * LK_COLOR_H) == 0,
        "and the packed panel frame is the same frame");
  return 1;
}

static int gate_tiles(void) {
  lk_core *c;
  const uint8_t *fb;
  uint32_t center_sig, side_sig, side_sig_before;
  uint8_t wash;

  if (!load_pack() || !load_atlas())
    return 1;

  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "init for the carousel gate");
  if (c == 0)
    return 1;
  bind_face(c);
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_menu_polar_set(c, 1);
  lk_browse_set(&c->browse, 1);
  c->reg.crate.selected = 1;
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK, "the pack mounts");
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  wash = fb[5u * LK_COLOR_STRIDE + 5u];

  /* The centre is the MEDALLION (128x128, cursor on release 1): ink over the
   * whole circle, not a 52 px tile. Sample the circle's top point (120,57)
   * — a tile-only centre would be wash there — and the centre. */
  printf("CAROUSEL center_top=%u center=%u wash=%u\n",
         fb[57u * LK_COLOR_STRIDE + 120u], fb[120u * LK_COLOR_STRIDE + 120u],
         wash);
  CHECK(fb[57u * LK_COLOR_STRIDE + 120u] != wash,
        "the centre is the 128 medallion, not a 52 tile (top of the circle)");
  CHECK(fb[120u * LK_COLOR_STRIDE + 120u] != wash,
        "and the middle of the medallion carries art");
  center_sig = cell_signature(fb, 120 - 26, 120 - 26);

  /* The side slivers carry TILE art: the +1 visible sliver (184..195 at
   * y 120) and the -1 sliver (45..56 at y 120) both differ from the wash. */
  {
    int plus_ink = 0;
    int minus_ink = 0;
    int u, v;
    for (v = 104; v < 136; v++)
      for (u = 184; u < 194; u++)
        if (fb[(size_t)v * LK_COLOR_STRIDE + (size_t)u] != wash)
          plus_ink++;
    for (v = 104; v < 136; v++)
      for (u = 46; u < 56; u++)
        if (fb[(size_t)v * LK_COLOR_STRIDE + (size_t)u] != wash)
          minus_ink++;
    printf("CAROUSEL side_plus_ink=%d side_minus_ink=%d\n", plus_ink,
           minus_ink);
    CHECK(plus_ink > 150, "the +1 side sliver carries tile art");
    CHECK(minus_ink > 150, "the -1 side sliver carries tile art");
  }
  side_sig = rect_signature(fb, 184, 104, 11, 32);
  printf("CAROUSEL side_plus_sig=0x%08x side_minus_sig=0x%08x\n", side_sig,
         rect_signature(fb, 45, 104, 11, 32));

  /* The cursor is the CENTRE: moving it recentres the medallion, so the
   * centre signature changes (a different release's art) and the same move
   * keeps the catalogue. */
  {
    lk_browse_set(&c->browse, 2);
    lk_tick(c, 0, 0);
    fb = lk_frame(c);
    printf("CAROUSEL center_sig_after_move=0x%08x\n",
           cell_signature(fb, 120 - 26, 120 - 26));
    CHECK(cell_signature(fb, 120 - 26, 120 - 26) != center_sig,
          "moving the cursor moves the medallion (the cursor is the centre)");
  }

  /* The LAST release exists: park the cursor on it and the centre is its
   * medallion (it was never under the wheel in the grid era). */
  {
    lk_browse_set(&c->browse, (int)(PACK_RELEASES_EXPECTED - 1));
    lk_tick(c, 0, 0);
    fb = lk_frame(c);
    printf("CAROUSEL last_release center_sig=0x%08x\n",
           cell_signature(fb, 120 - 26, 120 - 26));
    CHECK(cell_signature(fb, 120 - 26, 120 - 26) != center_sig,
          "the last release is reachable: the carousel centres it");
    CHECK(lk_pack_current(c) == (int32_t)PACK_RELEASES_EXPECTED - 1,
          "and it is the current release");
  }

  /* A side sliver follows the cursor too: at cursor 0 the +1 sliver shows
   * release 1's tile; putting the cursor on 1 makes release 1 the CENTRE,
   * and the +1 sliver is release 2's tile — a different picture. */
  {
    lk_browse_set(&c->browse, 0);
    lk_tick(c, 0, 0);
    fb = lk_frame(c);
    side_sig_before = rect_signature(fb, 184, 104, 11, 32);
    lk_browse_set(&c->browse, 1);
    lk_tick(c, 0, 0);
    fb = lk_frame(c);
    printf("CAROUSEL side_sig_before=0x%08x side_sig_after=0x%08x\n",
           side_sig_before, rect_signature(fb, 184, 104, 11, 32));
    CHECK(rect_signature(fb, 184, 104, 11, 32) != side_sig_before,
          "the +1 sliver follows the cursor (release 1 -> release 2)");
  }

  /* THE ADOPTION: the class draws the shipped tile, and the source says the
   * loop that used to do it is gone. */
  adoption_source_check();
  adoption_pixels(c);
  return g_failures;
}

/* ── gate: fallbacks ───────────────────────────────────────────────────
 *
 * Corrupt release 0's MEDALLION descriptor and release 1's TILE descriptor
 * in a copy of the pack (each entry is 36 B: id u32 + MEDALLION 16 +
 * TILE 16 — FORMAT_V2 §7.5; corrupting the `size` field makes pica refuse
 * that artefact for THAT release only). With the cursor on release 0: the
 * centre has no medallion, so it is the TILE fallback (52 px, art, caption
 * band); the +1 side sliver is release 1, whose tile is corrupt, so it
 * draws the placeholder, not a blank. */
static int gate_tile_fallback(void) {
  lk_core *c;
  const uint8_t *fb;
  uint32_t art_off;
  uint32_t desc0;
  uint32_t desc1;
  uint8_t wash;
  int side_ink = 0;
  int center_ink = 0;
  int text_px = 0;
  int u, v;

  if (!load_pack())
    return 1;
  art_off = art_off_of(g_pack, g_pack_len);
  if (art_off == 0u)
    return 1;
  desc0 = art_off + 4u + 0u * 36u + 4u; /* release 0, MEDALLION entry */
  desc1 = art_off + 4u + 1u * 36u + 4u + 16u; /* release 1, TILE entry */
  memcpy(g_pack2, g_pack, g_pack_len);
  g_pack2[desc0 + 4u] = 1u; /* medallion size = 1 */
  g_pack2[desc0 + 5u] = 0u;
  g_pack2[desc0 + 6u] = 0u;
  g_pack2[desc0 + 7u] = 0u;
  g_pack2[desc1 + 4u] = 1u; /* tile size = 1 */
  g_pack2[desc1 + 5u] = 0u;
  g_pack2[desc1 + 6u] = 0u;
  g_pack2[desc1 + 7u] = 0u;

  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "init for the fallback gate");
  if (c == 0)
    return 1;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_menu_polar_set(c, 1);
  lk_browse_set(&c->browse, 0);
  CHECK(lk_pack_mount(c, g_pack2, g_pack_len) == LK_PACK_OK,
        "a pack with one corrupt medallion and one corrupt tile still mounts");
  CHECK(lk_pack_has_art(c, 0, LK_PACK_ART_MEDALLION) == 0,
        "release 0 reports no medallion art");
  CHECK(lk_pack_has_art(c, 0, LK_PACK_ART_TILE) == 1,
        "release 0 keeps its tile");
  CHECK(lk_pack_has_art(c, 1, LK_PACK_ART_TILE) == 0,
        "release 1 reports no tile art");
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  wash = fb[5u * LK_COLOR_STRIDE + 5u];
  /* The centre is the 52 px TILE fallback at (94,94): art + placeholder. */
  for (v = 94; v < 94 + 52; v++)
    for (u = 94; u < 94 + 52; u++)
      if (fb[(size_t)v * LK_COLOR_STRIDE + (size_t)u] != wash)
        center_ink++;
  /* The +1 side sliver (208..228, 104..136) is release 1's placeholder. */
  for (v = 104; v < 136; v++)
    for (u = 208; u < 228; u++)
      if (fb[(size_t)v * LK_COLOR_STRIDE + (size_t)u] != wash)
        side_ink++;
  printf("FALLBACK center_ink=%d side_ink=%d\n", center_ink, side_ink);
  CHECK(center_ink > 200,
        "the medallion-less centre still draws the tile fallback, not a blank");
  CHECK(side_ink > 200,
        "the tile-less +1 cover still draws its placeholder, not a blank");
  /* The CAPTION is text, not decoration: the fallback tile's band (rows
   * 36..50 of the tile at (94,94)) is BASE — black, an exact level — and
   * the glyph pixels are the INK slot. Anything non-zero in that band is
   * caption ink, drawn through the ordinary text engine. */
  for (v = 36; v < 51; v++) {
    for (u = 2; u < (int)LK_BROWSE_TILE_PX - 2; u++) {
      uint8_t p = fb[(size_t)(94 + v) * LK_COLOR_STRIDE +
                     (size_t)(94 + u)];
      if (p != 0x00u)
        text_px++;
    }
  }
  printf("FALLBACK caption_text_px=%d\n", text_px);
  CHECK(text_px > 8, "the fallback tile draws the release's folded title");
  return g_failures;
}

/* ── gate: reach ─────────────────────────────────────────────────────────
 *
 * THE CATALOGUE IS FULLY OPERABLE, and this is the gate that says so —
 * because the render alone does not: BROWSE draws the catalog's release
 * list (coverflow.c) while every INPUT path resolves against
 * src/input.c's own bound (`cell >= c->reg.crate.count`, input.c:395-398
 * and :515-519). With the demo count of 8 and 20 carousel releases, the
 * second half of the catalogue would be painted and untappable (measured:
 * releases 8..15 unreachable; PLAYING could therefore never show their
 * medallions). So this gate drives the two real activation paths — the
 * absolute TAP index and a pointer tap on a painted side cover — for all
 * releases, and then proves the unmounted carousel still refuses index 8.
 */
static int gate_reach(void) {
  lk_core *c;
  int32_t cell;
  int reached = 0;

  if (!load_pack())
    return 1;
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "init for the reach gate");
  if (c == 0)
    return 1;
  lk_menu_polar_set(c, 1);
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK, "the pack mounts");
  CHECK((int)c->reg.crate.count == (int)PACK_RELEASES_EXPECTED,
        "the catalogue arms to the release count");

  /* (1) the absolute select path: one TAP event per cell, index in `a`. */
  for (cell = 0; cell < (int)PACK_RELEASES_EXPECTED; cell++) {
    lk_event e;
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
    lk_browse_set(&c->browse, 0);
    e.type = (uint16_t)LK_EV_TAP;
    e.a = (int16_t)cell;
    e.b = 0;
    e.c = 0;
    lk_tick(c, &e, 1);
    CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING,
          "an absolute tap lands on PLAYING");
    CHECK(lk_browse_cursor(&c->browse) == cell,
          "and the cursor is the cell that was tapped");
    CHECK(lk_pack_current(c) == cell,
          "and that cell is the current release (its medallion is what "
          "PLAYING shows)");
    if (lk_pack_current(c) == cell)
      reached++;
  }
  printf("REACH absolute=%d of %d\n", reached, (int)PACK_RELEASES_EXPECTED);
  CHECK(reached == PACK_RELEASES_EXPECTED,
        "every release is selectable by index");

  /* (2) the pointer path the panel actually uses: park the cursor one
   * before release 8, then sweep the pointer space for a tap that lands
   * on the +1 side cover (release 8). The probe sweeps the pointer space
   * and requires release 8 to be REACHABLE by finger, which is the pre-fix
   * failure (in carousel terms: a side cover must resolve, not just
   * paint). */
  {
    int clock;
    int r;
    int hit = 0;
    for (clock = 0; clock < 65536 && !hit; clock += 16) {
      for (r = 0; r <= 130 && !hit; r += 1) {
        lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
        lk_browse_set(&c->browse, 7);
        (void)lk_pointer_tap(c, clock, r);
        if (lk_screen(c) == (int)LK_SCREEN_PLAYING &&
            lk_pack_current(c) == 8)
          hit = 1;
      }
    }
    printf("REACH pointer_release8_plus1=%d\n", hit);
    CHECK(hit == 1,
          "a pointer tap on the +1 side cover reaches release 8");
  }

  /* (3) after the unmount the catalogue is the demo eight again, and index
   * 8 is a hole that refuses — the pre-pack behaviour, unchanged. */
  lk_pack_unmount(c);
  CHECK((int)c->reg.crate.count == 8, "unmount restores the crate's eight");
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_browse_set(&c->browse, 0);
  {
    lk_event e;
    e.type = (uint16_t)LK_EV_TAP;
    e.a = 8;
    e.b = 0;
    e.c = 0;
    lk_tick(c, &e, 1);
  }
  printf("REACH unmounted_cell8_screen=%d reason=%d\n", lk_screen(c),
         (int)c->reason);
  CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE,
        "with no pack, a tap on cell 8 is refused (it is past the crate)");
  CHECK((int)c->reason == (int)LK_REASON_OUT_OF_RANGE,
        "and the refusal is named, not silent");
  return g_failures;
}

/* ── gate: remount ───────────────────────────────────────────────────────
 * THE UNMOUNT BASELINE SURVIVES A SECOND MOUNT.
 *
 * `lk_pack_mount` remembers the crate's row count so `lk_pack_unmount` can
 * restore it (leafos_pack.h: "Unmounting restores both"). Taking that baseline
 * from `c->reg.crate.count` unconditionally is only correct on the FIRST mount:
 * after one successful mount the byte is the catalog's own release count (20),
 * so a re-mount would remember 20 as "the crate's count" and the unmount would
 * leave a 20-release catalogue on a core with no catalog. The frame after the unmount
 * would then not be the pre-mount frame — and an unmounted core must stay the
 * old core byte for byte (leafos_pack.h: "NO PACK MOUNTED IS THE OLD CORE,
 * BYTE FOR BYTE"). `lk_wasm_pack_bind` maps straight to `lk_pack_mount`, so a
 * page that re-binds a pack is the real-world case.
 *
 * This gate is the one no other gate covers: `mount`/`refusals` issue exactly
 * one successful mount, and the wasm test only ever issues REFUSED binds after
 * its one success. Here: mount, mount, unmount must return to the frame and the
 * crate count from BEFORE the first mount, with the transport empty, twice over
 * so the baseline is proven not to be consumed by an unmount.
 */
static int gate_remount(void) {
  lk_core *c;
  uint64_t before;
  uint64_t mounted;
  int32_t queue_at_mount;
  int pass;

  if (!load_pack())
    return 1;
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "lk_init accepts the full arena for the remount gate");
  if (c == 0)
    return 1;

  /* The exact scenario the pinned no-pack golden uses (browse_placeholder_frame
   * above): BROWSE, ring on, cursor on cell 1. */
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_menu_polar_set(c, 1);
  lk_browse_set(&c->browse, 1);
  c->reg.crate.selected = 1;
  lk_tick(c, 0, 0);
  before = lk_frame_hash(c);
  printf("REMOUNT before=0x%016llx crate=%d\n", (unsigned long long)before,
         (int)c->reg.crate.count);
  CHECK(before == (uint64_t)BROWSE_PLACEHOLDER,
        "the pre-mount frame is the pinned placeholder");
  CHECK((int)c->reg.crate.count == 8, "on the crate's own eight rows");
  CHECK(lk_queue_count(c) == 0, "and the transport is empty");

  for (pass = 0; pass < 2; pass++) {
    /* TWO successful mounts with no unmount between them. */
    CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
          "first mount succeeds");
    CHECK((int)c->reg.crate.count == (int)PACK_RELEASES_EXPECTED,
          "and arms the catalogue to the release count");
    queue_at_mount = lk_queue_count(c);
    CHECK(queue_at_mount > 0, "and fills the transport for the current release");
    lk_tick(c, 0, 0);
    mounted = lk_frame_hash(c);
    CHECK(mounted != before, "a mounted catalog moves the frame");

    CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
          "a second mount over the live one succeeds");
    CHECK((int)c->reg.crate.count == (int)PACK_RELEASES_EXPECTED,
          "and the catalogue is still the release count");
    CHECK(lk_queue_count(c) == queue_at_mount,
          "and the transport is re-derived for the same release");

    lk_pack_unmount(c);
    lk_tick(c, 0, 0);
    printf("REMOUNT pass=%d after_unmount=0x%016llx crate=%d queue=%d\n", pass,
           (unsigned long long)lk_frame_hash(c), (int)c->reg.crate.count,
           lk_queue_count(c));
    CHECK(lk_pack_mounted(c) == 0, "the unmount unmounts");
    CHECK((int)c->reg.crate.count == 8,
          "the unmount restores the crate's own count, not the catalog's");
    CHECK(lk_queue_count(c) == 0, "and empties the transport");
    CHECK(lk_frame_hash(c) == before,
          "and the frame is the pre-mount frame, byte for byte");

    /* A THIRD mount after the unmount: the baseline must be re-read from the
     * now-restored crate, not carried over as a stale armed count. */
    CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK,
          "a mount after an unmount succeeds");
    CHECK((int)c->reg.crate.count == (int)PACK_RELEASES_EXPECTED,
          "and arms the catalogue again");
    lk_pack_unmount(c);
    lk_tick(c, 0, 0);
    CHECK((int)c->reg.crate.count == 8,
          "and its unmount restores the eight again");
    CHECK(lk_frame_hash(c) == before, "with the pre-mount frame again");
  }
  return g_failures;
}

/* ── gate: medallion ───────────────────────────────────────────────────── */

/* How many pixels of the two frames differ inside the medallion circle. */
static int medallion_diff(const uint8_t *a, const uint8_t *b) {
  int dx, dy;
  int n = 0;
  for (dy = -(int)LK_MEDALLION_R; dy <= (int)LK_MEDALLION_R; dy++)
    for (dx = -(int)LK_MEDALLION_R; dx <= (int)LK_MEDALLION_R; dx++) {
      size_t at;
      if (!lk_medallion_inside(dx, dy))
        continue;
      at = (size_t)(LK_RADIAL_CY + dy) * LK_COLOR_STRIDE +
           (size_t)(LK_RADIAL_CX + dx);
      if (a[at] != b[at])
        n++;
    }
  return n;
}

static uint8_t g_frame_a[240 * 240];
static uint8_t g_frame_b[240 * 240];

static int gate_medallion(void) {
  lk_core *c;
  const uint8_t *fb;
  int i;
  int diff;

  if (!load_pack())
    return 1;
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "init for the medallion gate");
  if (c == 0)
    return 1;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  memcpy(g_frame_a, fb, sizeof(g_frame_a));
  printf("MEDALLION placeholder=0x%016llx\n",
         (unsigned long long)lk_frame_hash(c));
  CHECK(lk_frame_hash(c) == (uint64_t)PLAYING_PLACEHOLDER,
        "no pack: PLAYING's centre is still the placeholder disc");

  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK, "the pack mounts");
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  memcpy(g_frame_b, fb, sizeof(g_frame_b));
  printf("MEDALLION bound=0x%016llx diff_vs_placeholder=%d\n",
         (unsigned long long)lk_frame_hash(c), medallion_diff(g_frame_a, g_frame_b));
  CHECK(lk_frame_hash(c) != (uint64_t)PLAYING_PLACEHOLDER,
        "a mounted pack replaces the placeholder in the centre");
  CHECK(medallion_diff(g_frame_a, g_frame_b) > 8000,
        "and it fills the medallion circle with art");

  /* Rotation: one whole second (60 ticks) advances the medallion angle by one
   * step, so the same snapshot is drawn at a different phase. Nothing else on
   * PLAYING moves in an idle tick, so the diff is the rotation. */
  memcpy(g_frame_a, fb, sizeof(g_frame_a));
  for (i = 0; i < 60; i++)
    lk_tick(c, 0, 0);
  fb = lk_frame(c);
  diff = medallion_diff(g_frame_a, fb);
  printf("MEDALLION rotated_diff=%d angle=%d\n", diff, (int)lk_medallion_angle(c));
  CHECK(diff > 100, "the medallion rotates one step per second (1 Hz)");
  CHECK(lk_medallion_angle(c) == LK_MEDALLION_STEP_BAM,
        "the angle after 60 ticks is exactly one step");

  /* The CURRENT release: move the BROWSE cursor and the centre follows. */
  memcpy(g_frame_a, fb, sizeof(g_frame_a));
  lk_browse_set(&c->browse, 6);
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  printf("MEDALLION release6_diff=%d current=%d\n",
         medallion_diff(g_frame_a, fb), lk_pack_current(c));
  CHECK(lk_pack_current(c) == 6, "the cursor names the current release");
  CHECK(medallion_diff(g_frame_a, fb) > 1000,
        "a different release is a different medallion");

  /* Unmount: back to the placeholder, byte for byte. */
  lk_pack_unmount(c);
  lk_tick(c, 0, 0);
  printf("MEDALLION after_unmount=0x%016llx\n",
         (unsigned long long)lk_frame_hash(c));
  CHECK(lk_frame_hash(c) == (uint64_t)PLAYING_PLACEHOLDER,
        "unmounting restores the placeholder frame");
  return g_failures;
}

/* ── gate: medallion-fallback ────────────────────────────────────────────
 *
 * The centre's PRECEDENCE, all three rungs, in one gate (leafos_pack.h,
 * docs/RADIAL_OS.md §8.3): the mounted catalog's medallion, then the host-bound
 * cover, then the placeholder disc. A release whose MEDALLION descriptor is
 * corrupt must fall through to the cover — not blank the centre and not draw
 * the pack's garbage — and with no cover bound it must fall through to the
 * disc, whose frame is the committed PLAYING placeholder.
 */
static uint8_t g_cover[240 * 222];

static void cover_fill(void) {
  int x, y;
  for (y = 0; y < 222; y++)
    for (x = 0; x < 240; x++)
      g_cover[y * 240 + x] =
          (uint8_t)(((x >> 4) & 3u) << 4 | (((y >> 3) & 3u) << 2) |
                    ((x ^ y) & 3u));
}

static int gate_medallion_fallback(void) {
  lk_core *c;
  uint32_t art_off;
  uint32_t med_desc;
  uint64_t h_disc;
  uint64_t h_cover;
  uint64_t h_pack;
  uint64_t h_corrupt;

  if (!load_pack())
    return 1;
  art_off = art_off_of(g_pack, g_pack_len);
  if (art_off == 0u)
    return 1;
  /* Entry 0 (release index 0), MEDALLION descriptor: `count u32`, then 36 B per
   * entry (id u32 + MEDALLION 16 + TILE 16) — FORMAT_V2 §7.5. Corrupt `size`. */
  med_desc = art_off + 4u + 0u * 36u + 4u;
  cover_fill();

  /* Rung 3: no pack, no cover — the disc. */
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "init for the fallback gate");
  if (c == 0)
    return 1;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  lk_browse_set(&c->browse, 0);
  lk_tick(c, 0, 0);
  h_disc = lk_frame_hash(c);
  CHECK(h_disc == (uint64_t)PLAYING_PLACEHOLDER,
        "no pack and no cover: the placeholder disc, byte for byte");

  /* Rung 2: the host-bound cover owns the centre. */
  lk_cover_bind(c, g_cover, 240, 222); /* void: rejects by leaving the binding */
  CHECK(c->cover_src == g_cover, "a cover binds");
  lk_tick(c, 0, 0);
  h_cover = lk_frame_hash(c);
  CHECK(h_cover != h_disc, "the bound cover replaces the disc");

  /* Rung 1: a mounted pack replaces the cover ... */
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK, "the pack mounts");
  lk_tick(c, 0, 0);
  h_pack = lk_frame_hash(c);
  CHECK(h_pack != h_cover, "and its MEDALLION replaces the cover");

  /* ... and a CORRUPT medallion falls back to the cover, not to a blank. */
  memcpy(g_pack2, g_pack, g_pack_len);
  g_pack2[med_desc + 4u] = 1u; /* size = 1: disagrees with 2*w*h */
  g_pack2[med_desc + 5u] = 0u;
  g_pack2[med_desc + 6u] = 0u;
  g_pack2[med_desc + 7u] = 0u;
  lk_pack_unmount(c);
  CHECK(lk_pack_mount(c, g_pack2, g_pack_len) == LK_PACK_OK,
        "a pack with one corrupt MEDALLION still mounts");
  CHECK(lk_pack_has_art(c, 0, LK_PACK_ART_MEDALLION) == 0,
        "the corrupt release reports no medallion");
  CHECK(lk_pack_medallion_ready(c) == 0,
        "so the centre does not read pack art");
  lk_tick(c, 0, 0);
  h_corrupt = lk_frame_hash(c);
  printf("FALLBACK disc=0x%016llx cover=0x%016llx pack=0x%016llx "
         "corrupt=0x%016llx\n",
         (unsigned long long)h_disc, (unsigned long long)h_cover,
         (unsigned long long)h_pack, (unsigned long long)h_corrupt);
  CHECK(h_corrupt == h_cover,
        "a release with no medallion falls through to the bound cover, not a "
        "blank");

  /* And with no cover: the disc. */
  lk_cover_clear(c);
  lk_tick(c, 0, 0);
  CHECK(lk_frame_hash(c) == h_disc,
        "and with no cover either, it falls through to the disc");
  return g_failures;
}

/* ── gate: mounted-frames ────────────────────────────────────────────────
 *
 * THE MISSING HALF OF no-mount-golden. That gate pins the two PLACEHOLDER
 * frames (BROWSE's placeholder tiles, PLAYING's BASE disc + rim + pip) and
 * nothing pinned what a pack BOUND actually draws: no committed golden carried
 * a pack, so every pack-driven pixel was unpinned — the medallion decode, the
 * nine visible tiles, the cursor frame, the crate rows. A decode that shifted
 * one bit moved panel bytes with the whole gate green.
 *
 * WHAT IS PINNED, and it is a literal here, not another core's answer:
 *   BROWSE  the real baked face bound, menu polar on, cursor on release 1,
 *           the pinned fixture pack mounted, one settled tick — the
 *           medallion centre and the tile sides actually draw.
 *   PLAYING the same pack mounted, release 0 current, one settled tick — the
 *           MEDALLION, decoded out of the art section into the 176x176 centre.
 *
 * TEETH, MEASURED IN THIS ROW (no src/ mutation needed to keep them): a frame
 * hash binds pack pixels only if a pack-pixel change moves it, so the gate also
 * edits ONE field of the fixture (release 1's TILE size, release 0's MEDALLION
 * size — the same one-field corruptions tile-fallback and medallion-fallback
 * prove are refused per release) and asserts the frame MOVES off the pin. Both
 * must hold: the pin for the pixels, the perturbation for the claim that the
 * pin reads them.
 *
 * SEEN FAILING, twice, both reverted (src/ carries neither): one BIT of
 * lk_pack_draw_tile's channel word xored (r = ((hi & 15) ^ 1) * 17) moved the
 * BROWSE pin to 0x04f3a8d7f3651c91 while pack-tiles, pack-medallion and
 * pack-no-mount-golden all stayed green; the same bit in the MEDALLION
 * snapshot moved the PLAYING pin to 0x5df18791c1ef76d5, again alone.
 *
 * RE-BASELINED 2026-11-10 for the phantom volume arc, and the TEETH above
 * still hold: the status band's context arc now follows the page's declared
 * `arc` instead of defaulting to `c->volume`, so the volume arc BROWSE and
 * PLAYING never owned is gone from both frames. Measured against HEAD by
 * differencing the two frames: BROWSE 355 B, PLAYING 350 B, every changed byte
 * in the annulus r 115.4..117.6 around (120,120) and 0 B elsewhere — the nine
 * tiles, their captions, the cursor frame and the decoded medallion are
 * byte-identical to the pins they replace.
 *
 * AND AGAIN, BROWSE ONLY, for the battery's quarter arc (layout.c: the band's
 * second arc, gated on lk_screen_declares_arc). BROWSE declares arc = NONE, so
 * the 90.00-degree top-left arc it still carried — the UNKNOWN battery
 * placeholder, the state the browser is always in because no host sends
 * LK_EV_POWER — is gone. Measured on the wasm module: BROWSE 353 differing
 * bytes, all in r 115..118, 0 outside r 120, and PLAYING (which declares
 * LK_ARC_SEEK) byte-identical. The teeth hold: the corrupted-image frames
 * below still differ from these pins by far more than that. */
#define BROWSE_PACK_PIN sce_expect_frame("pack_browse_mounted")
/* RE-BASELINED 2026-11-16 FOR THE MEDALLION DITHER MOVE (draw.c stores the
 * snapshot undithered at RGB444; radial.c lk_radial_blit_medallion quantises at
 * the DESTINATION pixel, so the Bayer phase is the panel's and no longer turns
 * with the disc).
 *
 *   PLAYING 0x11d96cc9d77d0b56 -> 0x1bc55eaac9f5357b
 *   BROWSE  0xcdb755a26b02048e — UNCHANGED, and that is the measurement worth
 *           reading: BROWSE draws the tiles and the cursor frame, not the
 *           centre medallion, so the one path whose pixels move is the one
 *           path whose frame moves. (The contract for this change predicted
 *           both pins; the gate says one.)
 *
 * Measured against HEAD: the mounted PLAYING frame differs in 1,807 panel bytes
 * and every one of them is inside r <= 88 (max radius 88, none outside), which
 * is the rotation walk's own clip. The TEETH below still hold — the corrupted
 * fixtures move both frames far off these pins. The walk itself is unchanged in
 * what it paints: the parity rows' ops and touched-pixel columns are identical
 * across this change, which is why only quantised values moved. */
#define PLAYING_PACK_PIN sce_expect_frame("pack_playing_mounted")

/* One deterministic mounted scenario, run identically by the pin and by the
 * perturbation below: the same body twice is what makes the pair comparable. */
static uint64_t browse_pack_frame(uint8_t *arena, const uint8_t *bytes,
                                  uint32_t len) {
  lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 0;
  bind_face(c);
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_menu_polar_set(c, 1);
  lk_browse_set(&c->browse, 1);
  c->reg.crate.selected = 1;
  CHECK(lk_pack_mount(c, bytes, len) == LK_PACK_OK, "the pack mounts");
  lk_tick(c, 0, 0);
  return lk_frame_hash(c);
}

static uint64_t playing_pack_frame(uint8_t *arena, const uint8_t *bytes,
                                   uint32_t len) {
  lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 0;
  bind_face(c);
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  lk_browse_set(&c->browse, 0);
  CHECK(lk_pack_mount(c, bytes, len) == LK_PACK_OK, "the pack mounts");
  lk_tick(c, 0, 0);
  return lk_frame_hash(c);
}

static int gate_mounted_frames(void) {
  uint32_t art_off;
  uint32_t tile_desc;
  uint32_t med_desc;
  uint64_t h_browse;
  uint64_t h_playing;
  uint64_t h_browse_corrupt;
  uint64_t h_playing_corrupt;

  if (!load_pack() || !load_atlas())
    return 1;

  memset(g_arena, 0, sizeof(g_arena));
  h_browse = browse_pack_frame(g_arena, g_pack, g_pack_len);
  memset(g_arena, 0, sizeof(g_arena));
  h_playing = playing_pack_frame(g_arena, g_pack, g_pack_len);
  printf("MOUNTEDFRAME browse=0x%016llx pin=0x%016llx playing=0x%016llx "
         "pin=0x%016llx releases=%u\n",
         (unsigned long long)h_browse, (unsigned long long)BROWSE_PACK_PIN,
         (unsigned long long)h_playing, (unsigned long long)PLAYING_PACK_PIN,
         (unsigned)g_pack_len);

  /* The pins are pinned, and they are NOT the unmounted placeholders — a pin
   * that equalled PLACEHOLDER would be satisfied by a pack that never bound. */
  CHECK(h_browse == (uint64_t)BROWSE_PACK_PIN,
        "a MOUNTED BROWSE frame is the committed pin: the medallion, the tile "
        "sides and the centred cursor cannot move unseen");
  CHECK(h_playing == (uint64_t)PLAYING_PACK_PIN,
        "a MOUNTED PLAYING frame is the committed pin: the medallion decode "
        "cannot move unseen");
  CHECK(h_browse != (uint64_t)BROWSE_PLACEHOLDER,
        "and the mounted frame is not the unmounted placeholder");
  CHECK(h_playing != (uint64_t)PLAYING_PLACEHOLDER,
        "and the mounted centre is not the placeholder disc");

  /* TEETH: one decoded field, one release, and the pin must move. */
  art_off = art_off_of(g_pack, g_pack_len);
  if (art_off == 0u)
    return g_failures;
  /* `count u32`, then 36 B per entry (id u32 + MEDALLION 16 + TILE 16) —
   * FORMAT_V2 §7.5. Release 2's TILE size (with the cursor on 1, release 2
   * is the +1 side cover, so its tile is on the panel), release 0's
   * MEDALLION size. */
  tile_desc = art_off + 4u + 2u * 36u + 4u + 16u;
  med_desc = art_off + 4u + 0u * 36u + 4u;
  memcpy(g_pack2, g_pack, g_pack_len);
  g_pack2[tile_desc + 4u] = 1u; /* the TILE's size = 1: refused, placeholder */
  g_pack2[tile_desc + 5u] = 0u;
  g_pack2[tile_desc + 6u] = 0u;
  g_pack2[tile_desc + 7u] = 0u;
  memset(g_arena, 0, sizeof(g_arena));
  h_browse_corrupt = browse_pack_frame(g_arena, g_pack2, g_pack_len);

  memcpy(g_pack2, g_pack, g_pack_len);
  g_pack2[med_desc + 4u] = 1u; /* the MEDALLION's size = 1: refused, disc */
  g_pack2[med_desc + 5u] = 0u;
  g_pack2[med_desc + 6u] = 0u;
  g_pack2[med_desc + 7u] = 0u;
  memset(g_arena, 0, sizeof(g_arena));
  h_playing_corrupt = playing_pack_frame(g_arena, g_pack2, g_pack_len);

  printf("MOUNTEDFRAME teeth browse_corrupt=0x%016llx playing_corrupt=0x%016llx\n",
         (unsigned long long)h_browse_corrupt,
         (unsigned long long)h_playing_corrupt);
  CHECK(h_browse_corrupt != h_browse,
        "one refused TILE descriptor moves the pinned BROWSE frame: the pin "
        "reads decoded pack pixels, not just the mount flag");
  CHECK(h_playing_corrupt != h_playing,
        "one refused MEDALLION descriptor moves the pinned PLAYING frame");
  return g_failures;
}

/* ── the review frames ─────────────────────────────────────────────────── */

static int write_ppm(const char *path, const uint8_t *fb) {
  FILE *f = fopen(path, "wb");
  int x, y;
  if (f == 0)
    return -1;
  fprintf(f, "P6\n%d %d\n255\n", LK_COLOR_W, LK_COLOR_H);
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      uint8_t v = fb[(size_t)y * LK_COLOR_STRIDE + (size_t)x];
      uint8_t px[3];
      px[0] = (uint8_t)(((v >> 4) & 3u) * 85u);
      px[1] = (uint8_t)(((v >> 2) & 3u) * 85u);
      px[2] = (uint8_t)((v & 3u) * 85u);
      if (fwrite(px, 1, 3, f) != 3) {
        fclose(f);
        return -1;
      }
    }
  }
  fclose(f);
  return 0;
}

static int frame_main(const char *which, const char *out) {
  lk_core *c;
  int i;
  if (!load_pack() || !load_atlas())
    return 1;
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  if (c == 0)
    return 1;
  bind_face(c);
  lk_menu_polar_set(c, 1);
  if (strcmp(which, "browse") == 0) {
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
    lk_browse_set(&c->browse, 1);
    c->reg.crate.selected = 1;
    if (lk_pack_mount(c, g_pack, g_pack_len) != LK_PACK_OK)
      return 1;
    for (i = 0; i < 3; i++)
      lk_tick(c, 0, 0);
  } else if (strcmp(which, "playing") == 0) {
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    lk_browse_set(&c->browse, 4);
    if (lk_pack_mount(c, g_pack, g_pack_len) != LK_PACK_OK)
      return 1;
    for (i = 0; i < 3; i++)
      lk_tick(c, 0, 0);
  } else {
    printf("unknown frame %s\n", which);
    return 2;
  }
  printf("FRAME %s bytes=%u mount_reads=%u art_reads=%u releases=%d\n", which,
         g_pack_len, lk_pack_mount_reads(c), lk_pack_art_reads(c),
         (int)lk_pack_release_count(c));
  return write_ppm(out, lk_frame(c)) == 0 ? 0 : 1;
}

/* ── main ──────────────────────────────────────────────────────────────── */

int main(int argc, char **argv) {
  if (argc >= 4 && strcmp(argv[1], "--frame") == 0)
    return frame_main(argv[2], argv[3]);
  if (argc >= 3 && strcmp(argv[1], "--gate") == 0) {
    const char *g = argv[2];
    if (design_gate(g))
      return design_goldens_skip(g);
    int rc;
    if (strcmp(g, "no-mount-golden") == 0)
      rc = gate_no_mount_golden();
    else if (strcmp(g, "mount") == 0)
      rc = gate_mount();
    else if (strcmp(g, "refusals") == 0)
      rc = gate_refusals();
    else if (strcmp(g, "tiles") == 0)
      rc = gate_tiles();
    else if (strcmp(g, "tile-fallback") == 0)
      rc = gate_tile_fallback();
    else if (strcmp(g, "medallion") == 0)
      rc = gate_medallion();
    else if (strcmp(g, "medallion-fallback") == 0)
      rc = gate_medallion_fallback();
    else if (strcmp(g, "reach") == 0)
      rc = gate_reach();
    else if (strcmp(g, "remount") == 0)
      rc = gate_remount();
    else if (strcmp(g, "mounted-frames") == 0)
      rc = gate_mounted_frames();
    else {
      printf("unknown gate %s\n", g);
      return 2;
    }
    if (rc == 0)
      printf("PACKGATE %s OK\n", g);
    return rc != 0 ? 1 : 0;
  }
  /* No gate: run everything. */
  gate_no_mount_golden();
  gate_mount();
  gate_refusals();
  gate_tiles();
  gate_tile_fallback();
  gate_medallion();
  gate_medallion_fallback();
  gate_reach();
  gate_remount();
  gate_mounted_frames();
  if (g_failures == 0)
    printf("PACKGATE all gates pass\n");
  return g_failures != 0 ? 1 : 0;
}
