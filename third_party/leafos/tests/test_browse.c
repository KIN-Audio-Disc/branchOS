/* test_browse.c — BROWSE grid + kestrel navigation gates.
 *
 * BROWSE is the cursor grid (include/leafos/leafos_browse.h, src/browse.c):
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
 * one LINEAR cell with a clamp, lk_browse_step, asserted at the end of this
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
   * the row boundary instead of wrapping inside it and clamps at the last item.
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
        "and the linear walk clamps at count-1 instead of wrapping");
  CHECK(lk_browse_step(&b, -100, 8) == 0, "and floors at 0");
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
 * Cell geometry: tiles are 52 px in the inscribed square at (42,42), 3
 * columns x 3 visible rows; the viewport follows the cursor with one row of
 * context. Points outside the square are -1 (the caller, not the grid,
 * decides what dead space means). */
static int gate_cell(void) {
  lk_browse_t b;
  lk_browse_init(&b);
  CHECK(lk_browse_view_row(&b) == 0, "cursor rows 0..2: viewport at row 0");
  /* Tile corners: cell (0,0) covers [42,94) x [42,94). */
  CHECK(lk_browse_cell_at(42, 42, 0) == 0, "square origin is cell 0");
  CHECK(lk_browse_cell_at(93, 93, 0) == 0, "tile 0 far corner still cell 0");
  CHECK(lk_browse_cell_at(94, 42, 0) == 1, "tile 1 starts at x 94");
  CHECK(lk_browse_cell_at(42, 94, 0) == 3, "second row starts at y 94");
  CHECK(lk_browse_cell_at(120, 120, 0) == 4, "square centre is cell 4");
  CHECK(lk_browse_cell_at(197, 197, 0) == 8, "square far corner is cell 8");
  CHECK(lk_browse_cell_at(41, 42, 0) == -1, "left of the square: no cell");
  CHECK(lk_browse_cell_at(42, 41, 0) == -1, "above the square: no cell");
  CHECK(lk_browse_cell_at(198, 100, 0) == -1, "right of the square: no cell");
  CHECK(lk_browse_cell_at(100, 198, 0) == -1, "below the square: no cell");
  CHECK(lk_browse_cell_at(0, 0, 0) == -1, "panel origin: no cell");
  /* The viewport follows: cursor row 3 shows rows 2..4, row 7 shows 6..8. */
  lk_browse_set(&b, 9);
  CHECK(lk_browse_view_row(&b) == 2, "cursor row 3: viewport at row 2");
  CHECK(lk_browse_cell_at(42, 42, 2) == 6, "viewport row 2: origin is cell 6");
  lk_browse_set(&b, 21);
  CHECK(lk_browse_view_row(&b) == 6, "cursor row 7: viewport at row 6");
  CHECK(lk_browse_cell_at(42, 42, 6) == 18, "viewport row 6: origin is cell 18");
  CHECK(lk_browse_cell_at(42, 42, -3) == 0, "negative viewport clamps to 0");
  return g_failures;
}

/* ── gate: browse-render ──────────────────────────────────────────────────
 * The render contract (browse.c lk_browse_draw): 52 px tiles in the
 * inscribed square, cursor tile SELECTION at full alpha, every other tile
 * dimmed, empty cells honest holes. No font is bound, so labels draw
 * nothing — this gate is about the tiles, not the ink. */
static int gate_render(void) {
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  const uint8_t *fb;
  int cursor_px, other_px, hole_px, wash_px;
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
  /* Tile centres: cell 1 (cursor) at (120,68), cell 0 at (68,68), cell 8
   * (empty: count is 8) at (172,172), wash at the panel corner. */
  cursor_px = (int)fb[68 * 240 + 120];
  other_px = (int)fb[68 * 240 + 68];
  hole_px = (int)fb[172 * 240 + 172];
  wash_px = (int)fb[5 * 240 + 5];
  CHECK(cursor_px != wash_px, "the cursor tile is inked");
  CHECK(other_px != wash_px, "a non-cursor tile is inked");
  CHECK(hole_px == wash_px, "an empty cell is an honest hole (wash)");
  CHECK(cursor_px != other_px, "cursor and plain tiles differ");
  /* Accent order: the cursor tile is the full token, the plain tile the
   * dimmed one — the cursor byte must be the brighter of the two. RGB222
   * packs rrggbb, and the accent (80,140,255) quantises brighter than its
   * 44/255 dim over black on every channel, so a plain integer compare is
   * the honest assertion. */
  CHECK(cursor_px > other_px, "the cursor tile is the brighter (full accent)");
  /* The viewport follows a far cursor: park on row 6 (cell 18, past the 8
   * demo rows) and the old tiles must be gone — the whole square is wash. */
  lk_browse_set(&c->browse, 18);
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  CHECK((int)fb[68 * 240 + 68] == (int)fb[5 * 240 + 5],
        "a far cursor scrolls the demo rows out (virtual extent)");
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
 * The grid's ITEM SOURCE follows the mounted catalog, and BROWSE enumerates
 * RELEASES, not records (leafos_pack.h): the shipped pack holds TEN records
 * over TEN releases at the kin-engines 7d1a33b pin (676,888 B; it was 213
 * records over 20 releases, 1,382,037 B, at 5f4993e), so the grid must grow
 * from the crate's 8 demo rows to 10 cells and the first HOLE must move with
 * it — cell 8 and cell 9 become drawn tiles, and a cell past the last release
 * becomes the hole. That is the observable difference between "one cell per
 * record" and "one cell per release", which is why this gate reads the frame
 * instead of a count.
 *
 * The tap probe uses the LAST release's cell (release_count - 1), never a
 * literal: at this pin the catalog's second half is cells 8 and 9, and the
 * claim is that a cell past the demo crate's 8 is tappable, not that cell 12
 * exists.
 *
 * It also proves the unmounted path is untouched: before the mount the same
 * frame is the placeholder (cell 8 a hole), and the same holds after an
 * unmount.
 *
 * Fixture: the PIN's fixtures/catalog.seed.pack (committed in the submodule),
 * so no network and no second copy of the image in this repo. No font is
 * bound, so no caption draws — this gate is about the cells. */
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
 * at the 7d1a33b pin. It is what the grid's row count must arm to. */
#define BROWSE_PACK_RELEASES 10

static int gate_pack(void) {
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  const uint8_t *fb;
  uint32_t len;
  uint8_t wash;
  int32_t last;
  /* Tile centres: cell (row 2, col 2) is cell 8 — the first hole of the
   * 8-row demo crate and a drawn tile of a ten-release catalog. The same
   * viewport offset is a cell PAST the last release once the cursor is
   * parked on it (the viewport follows the cursor), which is the hole this
   * gate reads. */
  int cell8_x = LK_BROWSE_X0 + 2 * (int)LK_BROWSE_TILE_PX + 26;
  int cell8_y = LK_BROWSE_Y0 + 2 * (int)LK_BROWSE_TILE_PX + 26;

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
  CHECK((int)fb[(size_t)cell8_y * 240u + (size_t)cell8_x] == (int)wash,
        "unmounted: cell 8 is the demo crate's first hole");

  CHECK(lk_pack_mount(c, g_pack, len) == LK_PACK_OK, "the pack mounts");
  CHECK(lk_pack_release_count(c) == BROWSE_PACK_RELEASES,
        "ten releases (one song each), not a cell per record");
  /* ... and it ARMS the grid's row count, because every input path resolves
   * against it (src/input.c: the tap bound and the absolute select). Without
   * this the grid draws ten cells and taps only reach 8 — the defect
   * `browse-pack` and `pack-reach` exist to catch. */
  CHECK((int)c->reg.crate.count == BROWSE_PACK_RELEASES,
        "the mount arms the grid's row count");
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  CHECK((int)fb[(size_t)cell8_y * 240u + (size_t)cell8_x] != (int)wash,
        "mounted: cell 8 is a release tile (the grid grew past the demo 8)");

  /* A cell in the catalog's SECOND half is tappable: the LAST release's cell
   * selects it and lands on PLAYING (the pre-fix grid stopped at cell 7). The
   * cell comes from the pack's own release count, not a literal: cell 12 is
   * past the end of a ten-release catalog. */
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
          "a tap selects the last release's cell");
    CHECK(lk_pack_current(c) == last, "and it is the current release");
    CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "and it opens PLAYING");
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  }

  /* The grid is still exactly as tall as the catalog: park on the LAST release
   * and a cell past the end is a hole. */
  lk_browse_set(&c->browse, last);
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  {
    int hole_x = LK_BROWSE_X0 + 2 * (int)LK_BROWSE_TILE_PX + 26;
    int hole_y = LK_BROWSE_Y0 + 2 * (int)LK_BROWSE_TILE_PX + 26;
    CHECK((int)fb[(size_t)hole_y * 240u + (size_t)hole_x] == (int)wash,
          "with the cursor on the last release, a cell past it is a hole");
  }

  printf("BROWSE_PACK pack_bytes=%u releases=%d mount_reads=%u\n", len,
         (int)lk_pack_release_count(c), lk_pack_mount_reads(c));
  lk_pack_unmount(c);
  lk_browse_set(&c->browse, 1);
  lk_tick(c, 0, 0);
  fb = lk_frame(c);
  CHECK((int)c->reg.crate.count == 8, "unmount restores the crate's eight rows");
  CHECK((int)fb[(size_t)cell8_y * 240u + (size_t)cell8_x] == (int)wash,
        "and cell 8 is a hole again (the placeholder is back)");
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
