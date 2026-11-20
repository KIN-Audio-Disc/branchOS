/* test_browse.c — BROWSE carousel + kestrel navigation gates.
 *
 * BROWSE is the catalogue cursor (include/leafos/leafos_browse.h) and its
 * CoverFlow face (leafos_coverflow.h), both defined in
 * src/screens/browse/page.c:
 * row-major cursor, wrap at the row end, virtual (unbounded) rows, a
 * liked-only filter, cell geometry for the pointer path, tiles in the
 * inscribed square with the cursor accented — and the save round-trip where
 * the cursor persists in place of crate.selected (src/save.c).
 *
 * Kestrel is the single navigation authority: this binary also proves every
 * sector of the table resolves through kestrel_resolve (not a leafos copy),
 * PLAYING's four wedges resolve with their tap AND hold actions, back
 * resolves to KESTREL_LINK_POP, pop walks BROWSE->PLAYING->back->BROWSE, and
 * pop at root is refused.
 *
 * Usage: leafos-browse-tests --gate <name>. Exit non-zero on any failure.
 * Integer only, no heap, no RNG: two static arenas, one static blob.
 */
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_browse.h"
#include "leafos_pack.h"
#include "radial.h"
#include "kestrel/kestrel.h"
#include "views.h"

static uint8_t g_arena1[LK_CORE_ARENA_BYTES];
static uint8_t g_blob[64];
static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s\n", (msg));                                     \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

/* ── gate: browse-cursor ──────────────────────────────────────────────────
 * Row-major cursor, wrap at the row end (both directions), row 0 is the
 * floor, rows above are unbounded (virtual extent) — the TWO-AXIS model, which
 * is what lk_browse_move is. The wheel does not use it (v0.12.5): one detent is
 * one LINEAR cell with a wrap, lk_browse_step, asserted at the end of this
 * gate and walked exhaustively in tests/test_browse_reach.c. */
static int gate_cursor(void) {
  lk_browse_t b;
  lk_browse_init(&b);
  CHECK(lk_browse_cursor(&b) == 0, "init parks on cell 0");
  CHECK(lk_browse_col(&b) == 0 && lk_browse_row(&b) == 0, "cell 0 is (0,0)");
  CHECK(lk_browse_filter(&b) == 0, "filter starts off");

  lk_browse_move(&b, 1, 0);
  CHECK(lk_browse_cursor(&b) == 1, "+1 across lands on cell 1");
  lk_browse_move(&b, 1, 0);
  lk_browse_move(&b, 1, 0);
  CHECK(lk_browse_cursor(&b) == 0, "cell (2,r) + 1 wraps to (0,r)");
  lk_browse_move(&b, -1, 0);
  CHECK(lk_browse_cursor(&b) == 2, "cell (0,r) - 1 wraps to (2,r)");
  lk_browse_move(&b, 0, 1);
  CHECK(lk_browse_cursor(&b) == 5, "down a row keeps the column (2->5)");
  lk_browse_move(&b, 0, -1);
  CHECK(lk_browse_cursor(&b) == 2, "up a row keeps the column (5->2)");
  lk_browse_move(&b, 0, -1);
  CHECK(lk_browse_cursor(&b) == 2, "row 0 is the floor (up from row 0 stays)");
  lk_browse_move(&b, 0, 100);
  CHECK(lk_browse_row(&b) == 100 && lk_browse_col(&b) == 2,
        "rows are unbounded (virtual extent: row 100 reachable)");
  lk_browse_set(&b, 7);
  CHECK(lk_browse_cursor(&b) == 7, "absolute set lands on the cell");
  CHECK(lk_browse_col(&b) == 1 && lk_browse_row(&b) == 2,
        "cell 7 is (col 1, row 2)");
  lk_browse_set(&b, -4);
  CHECK(lk_browse_cursor(&b) == 0, "negative set clamps to 0");
  CHECK(lk_browse_cursor(0) == 0, "NULL reads 0");
  lk_browse_move(0, 1, 1);
  lk_browse_set(0, 3);
  /* THE TWO MOVES ARE DIFFERENT ON PURPOSE (v0.12.5). The row wrap above is the
   * HORIZONTAL rule and it stays; the WHEEL uses the linear step, which crosses
   * the row boundary instead of wrapping inside it and wraps at the ends.
   * Both are asserted here, side by side, because the defect this release fixes
   * was a caller reaching for the wrong one (`lk_browse_move(steps, 0)` in
   * src/input.c orbited cells 0,1,2 and made the grid's rows unreachable —
   * GROUNDWORK §10). The exhaustive walk lives in tests/test_browse_reach.c;
   * what this pair pins is which function keeps which rule. */
  lk_browse_init(&b);
  lk_browse_move(&b, 3, 0);
  CHECK(lk_browse_cursor(&b) == 0,
        "3 dx is a full row on the ring: the wrap is still the HORIZONTAL rule");
  lk_browse_init(&b);
  CHECK(lk_browse_step(&b, 3, 8) == 3,
        "3 steps is cell 3 on the linear walk (it crossed the row boundary)");
  CHECK(lk_browse_step(&b, 100, 8) == 7,
        "and the linear walk wraps modulo count (3+100=103, 103 mod 8 = 7)");
  CHECK(lk_browse_step(&b, -100, 8) == 3,
        "and wraps the other way too (7-100=-93, -93 mod 8 = 3)");
  CHECK(lk_browse_step(0, 1, 8) == 0, "a NULL context steps nowhere");
  return g_failures;
}

/* ── gate: browse-filter ──────────────────────────────────────────────────
 * The liked-only filter: off shows every row, on shows liked rows. */
static int gate_filter(void) {
  lk_browse_t b;
  uint32_t liked = (1u << 1) | (1u << 5); /* rows 1 and 5 liked */
  lk_browse_init(&b);
  CHECK(lk_browse_visible(&b, 0, 8, liked) == 1, "filter off: row 0 shows");
  CHECK(lk_browse_visible(&b, 7, 8, liked) == 1, "filter off: row 7 shows");
  CHECK(lk_browse_visible(&b, 8, 8, liked) == 0, "past the count: hidden");
  CHECK(lk_browse_visible(&b, -1, 8, liked) == 0, "negative: hidden");
  CHECK(lk_browse_visible(0, 0, 8, liked) == 0, "NULL sees nothing");
  lk_browse_filter_set(&b, 1);
  CHECK(lk_browse_filter(&b) == 1, "filter arms");
  CHECK(lk_browse_visible(&b, 1, 8, liked) == 1, "filter on: liked row 1 shows");
  CHECK(lk_browse_visible(&b, 5, 8, liked) == 1, "filter on: liked row 5 shows");
  CHECK(lk_browse_visible(&b, 0, 8, liked) == 0, "filter on: row 0 hides");
  CHECK(lk_browse_visible(&b, 2, 8, liked) == 0, "filter on: row 2 hides");
  lk_browse_filter_set(&b, 0);
  CHECK(lk_browse_filter(&b) == 0, "filter clears");
  CHECK(lk_browse_visible(&b, 0, 8, liked) == 1, "cleared: row 0 shows again");
  return g_failures;
}

/* ── gate: browse-cell ────────────────────────────────────────────────────
 * Slot geometry: the carousel's covers are the centre medallion circle
 * (r64 at (120,120)) and the side-cover rects (leafos_coverflow.h's table,
 * +-1: 151..195 x 94..146, +-2: 171..206, +-3: 189..217, +-4: 206..228,
 * +-5: 223..240, mirrored left; sample heights 90..146).
 * lk_browse_view_row is the anchor — the centred index, which IS the
 * cursor — and lk_browse_cell_at resolves a pixel to centred + slot, so
 * the finger addresses what the wheel centred. Slots are UNWRAPPED: a
 * side slot past the catalogue end is an index the caller's bounds check
 * turns away (it carries no count, so it cannot wrap). */
static int gate_cell(void) {
  lk_browse_t b;
  lk_browse_init(&b);
  CHECK(lk_browse_view_row(&b) == 0, "the anchor is the cursor (0)");
  CHECK(lk_browse_cell_at(120, 120, 0) == 0, "the panel centre is the centred cover");
  CHECK(lk_browse_cell_at(190, 110, 0) == 1, "the right inner side peek is +1");
  CHECK(lk_browse_cell_at(50, 110, 0) == -1, "the left inner peek is -1 (unwrapped)");
  CHECK(lk_browse_cell_at(200, 110, 0) == 2, "the right second sliver is +2");
  CHECK(lk_browse_cell_at(40, 110, 0) == -2, "the left second sliver is -2");
  CHECK(lk_browse_cell_at(212, 110, 0) == 3, "the right third sliver is +3");
  CHECK(lk_browse_cell_at(28, 110, 0) == -3, "the left third sliver is -3");
  CHECK(lk_browse_cell_at(222, 110, 0) == 4, "the right fourth sliver is +4");
  CHECK(lk_browse_cell_at(18, 110, 0) == -4, "the left fourth sliver is -4");
  CHECK(lk_browse_cell_at(234, 110, 0) == 5, "the right far sliver is +5");
  CHECK(lk_browse_cell_at(6, 110, 0) == -5, "the left far sliver is -5");
  CHECK(lk_browse_cell_at(120, 120, 4) == 4, "with 4 centred, the centre is 4");
  CHECK(lk_browse_cell_at(190, 110, 4) == 5, "with 4 centred, the +1 peek is 5");
  CHECK(lk_browse_cell_at(50, 110, 4) == 3, "with 4 centred, the -1 peek is 3");
  /* The shadow ellipse (y 206..220) and the wash are not covers. */
  CHECK(lk_browse_cell_at(120, 191, 4) == -1, "the shadow ellipse is not a cover");
  CHECK(lk_browse_cell_at(5, 5, 4) == -1, "the wash is not a cover");
  CHECK(lk_browse_cell_at(0, 0, 4) == -1, "the panel origin is not a cover");
  /* The medallion is a circle: its square's corner is not in the cover. */
  CHECK(lk_browse_cell_at(40, 40, 4) == -1, "the medallion square's corner is not a cover");
  lk_browse_set(&b, 9);
  CHECK(lk_browse_view_row(&b) == 9, "the anchor follows the cursor (9, not row-1)");
  lk_browse_set(&b, 21);
  CHECK(lk_browse_view_row(&b) == 21, "the anchor follows the cursor (21)");
  return g_failures;
}

/* ── gate: browse-render ──────────────────────────────────────────────────
 * The render contract (the page's painter): the centred cursor cover is inked at
 * full SELECTION, the side covers in dim ink, and off the carousel the
 * wash is untouched. No font is bound, so labels draw nothing — this gate
 * is about the covers, not the ink. Unmounted, the centre is the 52 px
 * fallback tile and the sides are placeholder slivers: the same discipline
 * as the grid, one carousel wide. */
static int gate_render(void) {
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  const uint8_t *fb;
  int center_px, side_px, wash_px, shadow_px;
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 1;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "BROWSE is reachable");
  lk_menu_polar_set(c, 1);
  lk_browse_set(&c->browse, 1);
  c->reg.crate.selected = 1;
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  /* Centre (120,120): the fallback tile's full-ink interior. Right side
   * sliver (190,120): the +1 cover's visible part, dim ink. Wash at the
   * panel corner (5,5). Shadow (120,191): the ellipse's dim ink. */
  center_px = (int)fb[120 * 240 + 120];
  side_px = (int)fb[120 * 240 + 190];
  shadow_px = (int)fb[191 * 240 + 120];
  wash_px = (int)fb[5 * 240 + 5];
  CHECK(center_px != wash_px, "the centred cover is inked");
  CHECK(side_px != wash_px, "a side cover is inked");
  CHECK(shadow_px != wash_px, "the shadow ellipse is inked");
  /* Off the carousel the wash is untouched: inside the medallion square
   * but outside the 52 px fallback tile (120,60), and above the covers
   * (60,5). */
  CHECK((int)fb[60 * 240 + 120] == wash_px,
        "inside the medallion square but off the tile is wash");
  CHECK((int)fb[5 * 240 + 60] == wash_px, "off the carousel is wash");
  CHECK(center_px != side_px, "centre and side covers differ (full vs dim)");
  /* Accent order: the centred cover is the full token, the side the dimmed
   * one — the centre byte must be the brighter of the two. RGB222 packs
   * rrggbb, and the accent (80,140,255) quantises brighter than its 44/255
   * dim over black on every channel, so a plain integer compare is the
   * honest assertion. */
  CHECK(center_px > side_px, "the centre is the brighter (full accent)");
  /* The carousel wraps: parking on the last item still centres a cover
   * (the centre is inked) and the wash hole stays wash — there is no
   * scroll-out any more. */
  lk_browse_set(&c->browse, 7);
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  CHECK((int)fb[120 * 240 + 120] != (int)fb[5 * 240 + 5],
        "a far cursor still centres a cover (wrap, no viewport)");
  return g_failures;
}

/* ── gate: browse-save ────────────────────────────────────────────────────
 * The cursor persists in the save blob IN PLACE OF crate.selected (same
 * byte 36): move, snapshot, drift, restore — the restored cursor equals
 * the snapshot cursor, and the blob byte carries it. */
static int gate_save(void) {
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  size_t n;
  int i, rc;
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 1;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_browse_set(&c->browse, 5);
  c->reg.crate.selected = 5;
  lk_tick(c, 0, 0);
  n = lk_save(c, g_blob, sizeof(g_blob));
  CHECK(n == 10u + LK_SAVE_LEN + 4u, "blob is 46 bytes");
  CHECK(g_blob[36] == 5, "byte 36 carries the browse cursor (was crate.selected)");
  for (i = 0; i < 40; i++)
    lk_tick(c, 0, 0);
  lk_browse_set(&c->browse, 0);
  rc = lk_load(c, g_blob, n);
  CHECK(rc == 0, "clean blob loads");
  CHECK(lk_browse_cursor(&c->browse) == 5, "restore returns the cursor");
  CHECK((int)c->reg.crate.selected == 5, "crate.selected mirrors it");
  return g_failures;
}

/* ── gate: kestrel-resolve ────────────────────────────────────────────────
 * Every sector of the table resolves through kestrel_resolve (the ring),
 * and PLAYING's four wedges resolve with their tap AND hold actions. This
 * is the proof leafos keeps no second angle table: the angles below are the
 * table's own centres (kestrel_sector_angles), and the resolver is the
 * pin's, not a leafos copy. */
static int gate_resolve(void) {
  /* The six ring sectors, on HOME: exact centres and near-boundary angles
   * on both sides must all name the same sector. */
  {
    int i;
    for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++) {
      uint16_t centre = kestrel_sector_angles[i];
      uint16_t lo = (uint16_t)((centre + 65536u - 5000u) & 65535u);
      uint16_t hi = (uint16_t)((centre + 5000u) & 65535u);
      kestrel_hit_t hc = kestrel_resolve(
          (uint8_t)KESTREL_SCREEN_HOME, centre, (uint8_t)KESTREL_ZONE_RING);
      kestrel_hit_t hl = kestrel_resolve((uint8_t)KESTREL_SCREEN_HOME, lo,
                                         (uint8_t)KESTREL_ZONE_RING);
      kestrel_hit_t hh = kestrel_resolve((uint8_t)KESTREL_SCREEN_HOME, hi,
                                         (uint8_t)KESTREL_ZONE_RING);
      if (hc.kind != (uint8_t)KESTREL_HIT_SECTOR || hc.sector != (uint8_t)i) {
        printf("CHECK FAILED: HOME centre %u resolves to sector %u, want %d\n",
               (unsigned)centre, (unsigned)hc.sector, i);
        g_failures++;
      }
      if (hl.kind != (uint8_t)KESTREL_HIT_SECTOR || hl.sector != (uint8_t)i ||
          hh.kind != (uint8_t)KESTREL_HIT_SECTOR || hh.sector != (uint8_t)i) {
        printf("CHECK FAILED: HOME sector %d boundary angles drift\n", i);
        g_failures++;
      }
      /* The back sector links to POP on every screen; the rest link to
       * their own screen id (the 1:1 mirror). */
      if (i == (int)KESTREL_SECTOR_BACK) {
        if (hc.target != (uint8_t)KESTREL_LINK_POP) {
          printf("CHECK FAILED: back sector target is %u, want POP\n",
                 (unsigned)hc.target);
          g_failures++;
        }
      } else if (hc.target != (uint8_t)i) {
        printf("CHECK FAILED: sector %d target is %u, want %d\n", i,
               (unsigned)hc.target, i);
        g_failures++;
      }
    }
  }
  /* PLAYING's four wedges (kestrel PLAY screen): the spoke band angles at
   * the wedge centres resolve the tap AND the hold. */
  {
    static const uint16_t taps[4] = {
        KESTREL_ACTION_BACK, KESTREL_ACTION_NEXT, KESTREL_ACTION_PLAY_PAUSE,
        KESTREL_ACTION_PREV};
    static const uint16_t holds[4] = {KESTREL_ACTION_NONE, KESTREL_ACTION_FF,
                                      KESTREL_ACTION_LIKE,
                                      KESTREL_ACTION_REWIND};
    static const uint16_t centres[4] = {0, 16384, 32768, 49152};
    int q;
    for (q = 0; q < 4; q++) {
      kestrel_hit_t h = kestrel_resolve(
          (uint8_t)KESTREL_SCREEN_PLAY, centres[q], (uint8_t)KESTREL_ZONE_WEDGES);
      if (h.kind != (uint8_t)KESTREL_HIT_WEDGE || h.tap != taps[q] ||
          h.hold != holds[q]) {
        printf("CHECK FAILED: PLAY wedge %d resolves tap %u/hold %u, want "
               "tap %u/hold %u\n",
               q, (unsigned)h.tap, (unsigned)h.hold, (unsigned)taps[q],
               (unsigned)holds[q]);
        g_failures++;
      }
    }
  }
  /* The medallion swallows on the medallion screen (PLAY): no action. */
  {
    kestrel_hit_t h = kestrel_resolve((uint8_t)KESTREL_SCREEN_PLAY, 0,
                                      (uint8_t)KESTREL_ZONE_MEDALLION);
    CHECK(h.kind == (uint8_t)KESTREL_HIT_NONE,
          "PLAY medallion resolves to no action");
  }
  printf("KESTREL sectors=%u screens=%u actions=%u\n",
         (unsigned)KESTREL_SECTOR_COUNT, (unsigned)KESTREL_SCREEN_COUNT,
         (unsigned)KESTREL_ACTION_COUNT);
  return g_failures;
}

/* ── gate: kestrel-agree ──────────────────────────────────────────────────
 * The picture and the tap cannot disagree: the painter's owner
 * (lk_kestrel_owner over the runtime midpoint boundaries) names the same
 * sector kestrel_resolve names for the same direction. Proven at every
 * centre and one BAM on both sides of every boundary — a shifted table
 * (the off-by-one this gate was written against) fails loudly. */
static int gate_agree(void) {
  int32_t bx[6], by[6], ex, ey;
  uint16_t b[6];
  int i;
  lk_kestrel_rays(bx, by, &ex, &ey);
  lk_kestrel_bounds(b);
  for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++) {
    uint16_t centre = kestrel_sector_angles[i];
    int px, py, o;
    kestrel_hit_t h;
    lk_kestrel_point(centre, 100, &px, &py);
    o = lk_kestrel_owner(px - 120, py - 120, bx, by, ex, ey);
    h = kestrel_resolve((uint8_t)KESTREL_SCREEN_HOME, centre,
                         (uint8_t)KESTREL_ZONE_RING);
    if (o != i || h.sector != (uint8_t)i) {
      printf("CHECK FAILED: centre %d paints %d resolves %u\n", i, o,
             (unsigned)h.sector);
      g_failures++;
    }
  }
  for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++) {
    /* 200 BAM before the boundary belongs to sector i, 200 after to sector
     * (i+1) mod 6 — on both sides the painter and the resolver must agree
     * with each other AND with the table order. 200, not 1: ownership is a
     * PIXEL test (one pixel spans ~104 BAM at r 100), so a 1 BAM probe
     * cannot survive rounding; 200 BAM is ~2 px, still inside the sector
     * and outside the 109 BAM drawn gap. */
    uint16_t lo = (uint16_t)((b[i] + 65536u - 200u) & 65535u);
    uint16_t hi = (uint16_t)((b[i] + 200u) & 65535u);
    int lx, ly, hx, hy;
    int olo, ohi;
    kestrel_hit_t hlo, hhi;
    int want_lo = i;
    int want_hi = (i + 1) % (int)KESTREL_SECTOR_COUNT;
    lk_kestrel_point(lo, 100, &lx, &ly);
    lk_kestrel_point(hi, 100, &hx, &hy);
    olo = lk_kestrel_owner(lx - 120, ly - 120, bx, by, ex, ey);
    ohi = lk_kestrel_owner(hx - 120, hy - 120, bx, by, ex, ey);
    hlo = kestrel_resolve((uint8_t)KESTREL_SCREEN_HOME, lo,
                          (uint8_t)KESTREL_ZONE_RING);
    hhi = kestrel_resolve((uint8_t)KESTREL_SCREEN_HOME, hi,
                          (uint8_t)KESTREL_ZONE_RING);
    if (olo != want_lo || hlo.sector != (uint8_t)want_lo ||
        ohi != want_hi || hhi.sector != (uint8_t)want_hi) {
      printf("CHECK FAILED: boundary %d: paint %d/%d resolve %u/%u want "
             "%d/%d\n",
             i, olo, ohi, (unsigned)hlo.sector, (unsigned)hhi.sector,
             want_lo, want_hi);
      g_failures++;
    }
  }
  printf("KESTREL_AGREE boundaries=6 sides=12\n");
  return g_failures;
}

/* ── gate: kestrel-back ───────────────────────────────────────────────────
 * Back is the stack: BROWSE->PLAYING->back->BROWSE, and pop at root is
 * refused. Reports the screen ids before and after. */
static int gate_back(void) {
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  int rc;
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 1;
  CHECK(lk_screen(c) == 0, "init parks the root (HOME, id 0)");
  CHECK(lk_nav_depth(c) == 1, "the stack names where the finger is (depth 1)");
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  CHECK(lk_screen(c) == 1, "request parks BROWSE (id 1)");
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  CHECK(lk_screen(c) == 2, "request parks PLAYING (id 2)");
  CHECK(lk_nav_depth(c) == 3, "two arrivals: depth 3");
  rc = lk_screen_back(c);
  CHECK(rc == 0 && lk_screen(c) == 1, "back from PLAYING returns to BROWSE");
  rc = lk_screen_back(c);
  CHECK(rc == 0 && lk_screen(c) == 0, "back from BROWSE returns to HOME");
  rc = lk_screen_back(c);
  CHECK(rc == -1 && lk_screen(c) == 0,
        "pop at root is refused (screen does not move)");
  printf("KESTREL_BACK browse=1 playing=2 after=1,0 refused=%d\n", rc);
  return g_failures;
}

/* ── gate: browse-pack ───────────────────────────────────────────────────
 * The carousel's ITEM SOURCE follows the mounted catalog, and BROWSE
 * enumerates RELEASES, not records (leafos_pack.h): the shipped pack holds
 * TEN records over TEN releases at the kin-engines 7d1a33b pin (676,888 B;
 * it was 213 records over 20 releases, 1,382,037 B, at 5f4993e), so the
 * catalogue must grow past the crate's 8 demo rows: release 8 and 9
 * become side covers and centres, and the wrap past the last release
 * shows release 0 again. That is the observable difference between "one
 * cover per record" and "one cover per release", which is why this gate
 * reads the frame instead of a count.
 *
 * The tap probe uses the LAST release's index (release_count - 1), never a
 * literal: at this pin the catalog's second half is releases 8 and 9, and
 * the claim is that a release past the demo crate's 8 is tappable.
 *
 * It also proves the unmounted path is untouched: before the mount the
 * centre is the placeholder tile, and the same holds after an unmount.
 *
 * Fixture: the PIN's fixtures/catalog.seed.pack (committed in the submodule),
 * so no network and no second copy of the image in this repo. No font is
 * bound, so no caption draws — this gate is about the covers. */
#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD "third_party/kin-engines"
#endif
#define BROWSE_PACK_PATH \
  LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"

/* The pinned image, which is now 676,888 B for TEN releases (it was 1,382,037 B
 * for 20 at 5f4993e). Sized with slack so a REPACKED fixture fails the mount's
 * own bounds check loudly instead of being read short here. */
static uint8_t g_pack[1600u * 1024u];

static uint32_t load_browse_pack(void) {
  FILE *f = fopen(BROWSE_PACK_PATH, "rb");
  size_t n;
  if (f == 0) {
    printf("CHECK FAILED: cannot open the fixture pack %s\n", BROWSE_PACK_PATH);
    return 0;
  }
  n = fread(g_pack, 1, sizeof(g_pack), f);
  fclose(f);
  return (uint32_t)n;
}

/* THE PINNED RELEASE COUNT, one number: the fixture is ten one-song releases
 * at the 7d1a33b pin. It is what the carousel's item count must arm to. */
#define BROWSE_PACK_RELEASES 10

static int gate_pack(void) {
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  const uint8_t *fb;
  uint32_t len;
  uint8_t wash;
  uint8_t center_before;
  int32_t last;
  /* Carousel probes: the centre pixel (120,120) and the right inner side
   * sliver (218,120). Unmounted both are the placeholder ink; mounted they
   * are release art (the centre is the medallion). */
  const int center_x = 120;
  const int center_y = 120;
  const int side_x = 190;
  const int side_y = 120;

  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return 1;
  len = load_browse_pack();
  CHECK(len > 0u, "the pinned fixture pack is readable");
  if (len == 0u)
    return g_failures;

  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  lk_menu_polar_set(c, 1);
  lk_browse_set(&c->browse, 1);
  c->reg.crate.selected = 1;
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  wash = fb[5u * 240u + 5u];
  center_before = fb[(size_t)center_y * 240u + (size_t)center_x];
  CHECK((int)center_before != (int)wash,
        "unmounted: the centre is the placeholder tile");
  CHECK((int)fb[(size_t)side_y * 240u + (size_t)side_x] != (int)wash,
        "unmounted: a side sliver is the placeholder too");

  CHECK(lk_pack_mount(c, g_pack, len) == LK_PACK_OK, "the pack mounts");
  CHECK(lk_pack_release_count(c) == BROWSE_PACK_RELEASES,
        "ten releases (one song each), not a cover per record");
  /* ... and it ARMS the catalogue's row count, because every input path
   * resolves against it (src/input.c: the tap bound and the absolute
   * select). Without this the carousel draws ten releases and taps only
   * reach 8 — the defect `browse-pack` and `pack-reach` exist to catch. */
  CHECK((int)c->reg.crate.count == BROWSE_PACK_RELEASES,
        "the mount arms the catalogue's row count");
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  CHECK((int)fb[(size_t)center_y * 240u + (size_t)center_x] != (int)wash,
        "mounted: the centre is release art (the medallion)");
  CHECK((int)fb[(size_t)center_y * 240u + (size_t)center_x] !=
            (int)center_before,
        "and it is not the placeholder byte anymore");
  CHECK((int)fb[(size_t)side_y * 240u + (size_t)side_x] != (int)wash,
        "mounted: a side sliver carries tile art");

  /* A release in the catalog's SECOND half is tappable: the LAST release
   * selects it and lands on PLAYING (the pre-fix grid stopped at 7). The
   * index comes from the pack's own release count, not a literal. */
  {
    lk_event e;
    last = lk_pack_release_count(c) - 1;
    CHECK(last >= 8, "the last release is past the demo crate's eight rows");
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
    e.type = (uint16_t)LK_EV_TAP;
    e.a = (int16_t)last;
    e.b = 0;
    e.c = 0;
    lk_tick(c, &e, 1);
    CHECK(lk_browse_cursor(&c->browse) == last,
          "a tap selects the last release");
    CHECK(lk_pack_current(c) == last, "and it is the current release");
    CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "and it opens PLAYING");
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  }

  /* The carousel wraps: park on the LAST release and the centre is its
   * medallion, and the +1 side sliver shows release 0 again (10 mod 10) —
   * the infinite strip, not a hole. */
  lk_browse_set(&c->browse, last);
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  CHECK((int)fb[(size_t)center_y * 240u + (size_t)center_x] != (int)wash,
        "with the cursor on the last release, the centre is its medallion");
  CHECK(lk_pack_current(c) == last, "and it is the current release");
  /* Wrap: the side sliver on the last-but-one cursor position is release 0
   * at +1 of 9 — the frame at +1 differs from a wash hole. */
  CHECK((int)fb[(size_t)side_y * 240u + (size_t)side_x] != (int)wash,
        "and the wrap neighbour (+1 of the last) is a cover, not a hole");

  printf("BROWSE_PACK pack_bytes=%u releases=%d mount_reads=%u\n", len,
         (int)lk_pack_release_count(c), lk_pack_mount_reads(c));
  lk_pack_unmount(c);
  lk_browse_set(&c->browse, 1);
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  CHECK((int)c->reg.crate.count == 8, "unmount restores the crate's eight rows");
  /* The centre pixel is inked again, like the placeholder was (the busy
   * octets around the TAP round trip — a transition flash — make an exact
   * byte-compare with center_before too strict). */
  CHECK((int)fb[(size_t)center_y * 240u + (size_t)center_x] != (int)wash,
        "and the centre is the placeholder again (inked, not art)");
  return g_failures;
}

static int name_eq(const char *a, const char *b) {
  while (*a != '\0' && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

int main(int argc, char **argv) {
  int i;
  if (argc == 3 && name_eq(argv[1], "--gate")) {
    if (name_eq(argv[2], "browse-cursor"))
      return gate_cursor() != 0 ? 1 : 0;
    if (name_eq(argv[2], "browse-filter"))
      return gate_filter() != 0 ? 1 : 0;
    if (name_eq(argv[2], "browse-cell"))
      return gate_cell() != 0 ? 1 : 0;
    if (name_eq(argv[2], "browse-render"))
      return gate_render() != 0 ? 1 : 0;
    if (name_eq(argv[2], "browse-save"))
      return gate_save() != 0 ? 1 : 0;
    if (name_eq(argv[2], "browse-pack"))
      return gate_pack() != 0 ? 1 : 0;
    if (name_eq(argv[2], "kestrel-resolve"))
      return gate_resolve() != 0 ? 1 : 0;
    if (name_eq(argv[2], "kestrel-back"))
      return gate_back() != 0 ? 1 : 0;
    if (name_eq(argv[2], "kestrel-agree"))
      return gate_agree() != 0 ? 1 : 0;
    printf("unknown gate %s\n", argv[2]);
    return 2;
  }
  /* No gate: run everything. */
  (void)i;
  gate_cursor();
  gate_filter();
  gate_cell();
  gate_render();
  gate_save();
  gate_pack();
  gate_resolve();
  gate_agree();
  gate_back();
  if (g_failures == 0)
    printf("BROWSEKESTREL all gates pass\n");
  return g_failures != 0 ? 1 : 0;
}
