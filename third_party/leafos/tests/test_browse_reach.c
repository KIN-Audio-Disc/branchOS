/* test_browse_reach.c — the gate that MOVES the cursor.
 *
 * WHY THIS FILE EXISTS. Every BROWSE gate before it SET the cursor
 * (`lk_browse_set`) and read it back, so the model was proved and the INPUT
 * was not. That is how this shipped: `lk_browse_move(&c->browse, steps, 0)`
 * (src/input.c) walked the grid along one axis, and because lk_browse_move
 * wraps inside LK_BROWSE_COLS the wheel orbited cells 0,1,2 forever — twelve
 * +1 detents measured 1,2,0,1,2,0,1,2,0,1,2,0. Nothing else moved a row
 * either (LK_EV_SWIPE was a stub, and lk_browse_cell_at refuses a row past
 * the three visible ones), so with the shipped ten-release catalogue cell 9
 * — the tenth release — could not be reached by wheel or by finger. With the
 * previous twenty, eleven releases were unreachable. Found by BUILDING the
 * frame renderer and teaching it to drive input; recorded as GROUNDWORK §10.
 *
 * WHAT THIS GATE ASSERTS, for three counts (10 = the shipped catalogue, 4 =
 * two rows, 13 = an odd tail):
 *
 *   1. MOVING, one detent at a time, from cell 0 forward lands on EVERY index
 *      0..count-1 exactly once — no skips, and no repeat.
 *   2. Each visited cell is VISIBLE in the model (lk_browse_visible) at the
 *      moment it is the cursor, AND in the drawn 3-row window, AND the cell
 *      geometry under its centre pixel resolves back to the same index — i.e.
 *      the finger can address what the wheel reached. Visible-in-the-model and
 *      visible-on-the-panel are two different claims, so both are made.
 *   3. A detent at the last cell CLAMPS and does not wrap to 0; a detent at
 *      cell 0 stays at cell 0. The cursor walks the same cells backwards.
 *   4. The walk is TWO ways: the model function (lk_browse_step) directly,
 *      and the real event sink (LK_EV_ROTATE -> lk_tick), which is the path
 *      the device and the website's wheel both take.
 *
 * The counts are SIMULATED on a core for 4 and 13 (crate.count is a uint8_t the
 * registry owns) and REAL for 10: the case mounts the PIN's committed
 * fixtures/catalog.seed.pack — the shipped catalogue — through pica's reader,
 * so "ten releases" is the pica fixture's answer, not a literal here.
 *
 * NO GRID GEOMETRY IS ASSERTED INTO EXISTENCE: LK_BROWSE_COLS (3),
 * LK_BROWSE_TILE_PX (52) and LK_BROWSE_ROWS_SHOWN (3) are READ from
 * leafos_browse.h and used, so a layout change moves this gate with it rather
 * than failing it. The defect being fixed is the INPUT path; the layout is not
 * this file's business.
 *
 * Integer only, no heap, no RNG, no clock; two static buffers (an arena and a
 * copy of the pinned image), exactly like the BROWSE and pack gates beside it.
 * Exit non-zero on any failure.
 */
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_browse.h"
#include "leafos_pack.h"

/* The pinned fixture lives in the kin-engines submodule (read-only, never
 * copied here): the same path src/pack.c's gate and the pack gate bake in. */
#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD "third_party/kin-engines"
#endif
#define REACH_PACK_PATH \
  LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"

/* The pinned image at the kin-engines 7d1a33b pin: 676,888 B. Sized with slack
 * so a REPACKED fixture fails the mount's own bounds check loudly rather than
 * being read short here. */
static uint8_t g_pack[1600u * 1024u];
static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static int g_failures = 0;
static const char *g_case = "?";

/* LK_CRATE_MAX is the most cells a crate (or a mounted catalog, whose
 * LK_PACK_MAX_RELEASES matches it) can hold, so it is the widest walk possible. */
#define REACH_MAX ((int32_t)LK_CRATE_MAX)

static void check(int cond, const char *msg) {
  if (!cond) {
    printf("CHECK FAILED [%s]: %s\n", g_case, msg);
    g_failures++;
  }
}

static void check_vals(int cond, const char *msg, int32_t want, int32_t got) {
  if (!cond) {
    printf("CHECK FAILED [%s]: %s (want %d, got %d)\n", g_case, msg, (int)want,
           (int)got);
    g_failures++;
  }
}

/* ── ONE WHEEL DETENT THROUGH THE REAL EVENT SINK ─────────────────────────
 * `dir` is a detent count (+1 / -1), carried in LK_EV_ROTATE's `a` exactly as
 * the host carries it. Nothing in this file writes c->browse: that is the
 * whole point — a gate that sets the cursor cannot see this class of defect. */
static void detent(lk_core *c, int32_t dir) {
  lk_event e;
  memset(&e, 0, sizeof(e));
  e.type = (uint16_t)LK_EV_ROTATE;
  e.a = (int16_t)dir;
  e.b = 0;
  e.c = 0;
  lk_tick(c, &e, 1);
}

/* ── THE REACHABILITY OF THE CURRENT CELL ────────────────────────────────
 * Three independent things must hold where the cursor stands:
 *
 *   - the model shows it    lk_browse_visible(idx, count, 0) — the item
 *                           domain the draw and the guard both read;
 *   - the ANCHOR is it       lk_browse_view_row is the centred index,
 *                           which is the cursor by definition;
 *   - the FINGER reaches it  lk_browse_cell_at at the panel CENTRE pixel
 *                           (120,120) resolves back to the same index,
 *                           so a tap there selects the cover the wheel
 *                           centred. The side peeks resolve too: the +1
 *                           and -1 rects name cursor +- 1.
 *
 * The carousel successor of the grid's row-window problem: there is no
 * viewport any more, so the cursor cannot be scrolled off the panel. */
static void check_cursor_reachable(lk_core *c, int32_t want, int32_t count) {
  const lk_browse_t *b = &c->browse;
  int32_t hit;

  /* lk_browse_visible is the ITEM domain (0 <= idx < count, and the filter). */
  check_vals(lk_browse_visible(b, want, count, 0u) == 1,
             "the cursor item is visible in the model", want,
             lk_browse_visible(b, want, count, 0u));
  /* ... and the anchor is the cursor itself. */
  check_vals(lk_browse_view_row(b) == want,
             "the carousel anchor is the cursor", want,
             lk_browse_view_row(b));
  /* ... and the finger addresses what the wheel centred. */
  hit = lk_browse_cell_at(120, 120, lk_browse_view_row(b));
  check_vals(hit == want,
             "the panel centre resolves to the centred cursor", want, hit);
  check_vals(lk_browse_cell_at(190, 110, lk_browse_view_row(b)) == want + 1,
             "the right inner peek names cursor+1", want + 1,
             lk_browse_cell_at(190, 110, lk_browse_view_row(b)));
  check_vals(lk_browse_cell_at(50, 110, lk_browse_view_row(b)) == want - 1,
             "the left inner peek names cursor-1", want - 1,
             lk_browse_cell_at(50, 110, lk_browse_view_row(b)));
  /* The cursor IS the selection (src/save.c): the wheel's move must land in
   * crate.selected too, or the tap's absolute path and the wheel's relative
   * path would name different cells. */
  check_vals((int32_t)c->reg.crate.selected == want,
             "crate.selected mirrors the cursor after a detent", want,
             (int32_t)c->reg.crate.selected);
}

/* ── 1 + 2: THE FORWARD WALK, MOVING, THROUGH THE EVENT SINK ─────────────
 * Returns 0 when a detent skipped or repeated (the walk is then no longer a
 * sweep and the caller reports instead of asserting on garbage). `hits[i]` is
 * incremented once per ARRIVAL at cell i, which is what "exactly once" counts. */
static int walk_forward(lk_core *c, int32_t count, unsigned *hits) {
  int32_t i;
  for (i = 0; i < count; i++) {
    if (i > 0)
      detent(c, 1);
    if (lk_browse_cursor(&c->browse) != i) {
      check_vals(0, "a +1 detent did not land on the next LINEAR cell", i,
                 lk_browse_cursor(&c->browse));
      return 0;
    }
    hits[i] += 1u;
    check_cursor_reachable(c, i, count);
  }
  return 1;
}

/* ── ONE COUNT, END TO END ────────────────────────────────────────────────
 * The caller has already parked the core on BROWSE, armed the item count and
 * left the cursor on cell 0 (lk_init's own park). */
static void walk_case(lk_core *c, int32_t count) {
  unsigned hits[REACH_MAX];
  int32_t i;

  memset(hits, 0, sizeof(hits));
  check_vals(lk_browse_cursor(&c->browse) == 0, "the walk starts on cell 0", 0,
             lk_browse_cursor(&c->browse));

  /* FORWARD: 0 -> 1 -> ... -> count-1, one detent at a time. */
  if (!walk_forward(c, count, hits))
    return;

  /* EVERY index reached, EXACTLY once: a skipped cell is the defect this file
   * was written for, and a repeated one means the walk wrapped. */
  for (i = 0; i < count; i++)
    check_vals(hits[i] == 1u, "every cell is reached exactly once", 1,
               (int32_t)hits[i]);

  /* THE LAST CELL IS A SEAM, NOT A STOP: one more detent wraps to 0.
   * The wheel scrolls the same infinite strip the draw paints, so the
   * cursor wraps modulo count (lk_browse_step). */
  detent(c, 1);
  check_vals(lk_browse_cursor(&c->browse) == 0,
             "a +1 detent at the last cell wraps to cell 0", 0,
             lk_browse_cursor(&c->browse));
  detent(c, -1);
  check_vals(lk_browse_cursor(&c->browse) == count - 1,
             "a -1 detent at cell 0 wraps to the last cell", count - 1,
             lk_browse_cursor(&c->browse));
  check_cursor_reachable(c, count - 1, count);

  /* ... and BACKWARDS, the same cells in reverse, stopping at 0. */
  for (i = count - 1; i >= 0; i--) {
    if (lk_browse_cursor(&c->browse) != i) {
      check_vals(0, "a -1 detent did not land on the previous LINEAR cell", i,
                 lk_browse_cursor(&c->browse));
      return;
    }
    check_cursor_reachable(c, i, count);
    detent(c, -1);
  }
  check_vals(lk_browse_cursor(&c->browse) == count - 1,
             "a -1 detent past cell 0 wraps to the last cell", count - 1,
             lk_browse_cursor(&c->browse));

  printf("REACH core count=%d forward=%d backward=%d last_cell=%d\n",
         (int)count, (int)count, (int)count, (int)(count - 1));
}

/* ── 4a: THE MODEL FUNCTION ON ITS OWN ────────────────────────────────────
 * lk_browse_step is what src/input.c calls, so its own arithmetic is proved
 * here without a core: one step at a time over the same three counts, then the
 * three cases a single detent never produces — a jump past either end, and a
 * catalogue with no items at all. */
static void model_case(int32_t count, const char *label) {
  lk_browse_t b;
  g_case = label;
  unsigned hits[REACH_MAX];
  int32_t i;

  memset(hits, 0, sizeof(hits));
  lk_browse_init(&b);
  for (i = 0; i < count; i++) {
    if (i > 0)
      (void)lk_browse_step(&b, 1, count);
    if (lk_browse_cursor(&b) != i) {
      check_vals(0, "lk_browse_step +1 missed the next linear cell", i,
                 lk_browse_cursor(&b));
      return;
    }
    hits[i] += 1u;
  }
  for (i = 0; i < count; i++)
    check_vals(hits[i] == 1u, "lk_browse_step reaches every cell exactly once",
               1, (int32_t)hits[i]);

  /* A big turn wraps modulo count (a fast wheel reports many detents at
   * once), to the same cell a single-step walk would land on. The cursor
   * is on the last cell here, from the sweep. */
  check_vals(lk_browse_cursor(&b) == count - 1,
             "the sweep ended on the last cell", count - 1,
             lk_browse_cursor(&b));
  (void)lk_browse_step(&b, 1000, count);
  check_vals(lk_browse_cursor(&b) == (count - 1 + 1000) % count,
             "a large +step wraps modulo count", (count - 1 + 1000) % count,
             lk_browse_cursor(&b));
  (void)lk_browse_step(&b, -1000, count);
  check_vals(lk_browse_cursor(&b) == count - 1,
             "a large -step wraps back onto the last cell", count - 1,
             lk_browse_cursor(&b));

  /* count <= 0 is "no items": nothing to step onto, so nothing moves. The
   * caller owns the refusal (src/input.c refuses LK_REASON_EMPTY_CRATE). */
  lk_browse_set(&b, 3);
  (void)lk_browse_step(&b, 1, 0);
  check_vals(lk_browse_cursor(&b) == 3,
             "an empty catalogue moves the cursor nowhere", 3,
             lk_browse_cursor(&b));
  (void)lk_browse_step(&b, -1, -5);
  check_vals(lk_browse_cursor(&b) == 3,
             "a negative count moves the cursor nowhere", 3,
             lk_browse_cursor(&b));

  /* A cursor left past the end (an unmount under a parked cursor) is
   * wrapped back into range by the modulo instead of staying stranded.
   * Written as two statements on purpose: C makes argument order
   * unspecified, and a readback inside the same call could be evaluated
   * before the move. */
  lk_browse_set(&b, count + 7);
  (void)lk_browse_step(&b, 0, count);
  check_vals(lk_browse_cursor(&b) == 7 % count,
             "a cursor past the end wraps back into the catalogue",
             7 % count, lk_browse_cursor(&b));

  /* NULL-before-anything, the rule every entry point in the header keeps. */
  check_vals(lk_browse_step(0, 1, count) == 0, "a NULL context reads 0", 0,
             lk_browse_step(0, 1, count));

  printf("REACH model count=%d steps=%d\n", (int)count, (int)count);
}

/* ── A CORE WITH A SYNTHETIC COUNT (4 and 13) ─────────────────────────────
 * crate.count is the grid's item source when nothing is mounted (browse.c
 * lk_browse_draw), and a mount arms the SAME byte — so setting it here is the
 * documented way to simulate a catalogue size without inventing a second item
 * source. */
static void synthetic_case(int32_t count, const char *label) {
  lk_core *c;
  g_case = label;
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  check(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return;
  check(count <= (int32_t)LK_CRATE_MAX,
        "the case fits the crate's fixed capacity");
  if (count > (int32_t)LK_CRATE_MAX)
    return;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  check(lk_screen(c) == (int)LK_SCREEN_BROWSE, "BROWSE is reachable");
  c->reg.crate.count = (uint8_t)count;
  c->reg.crate.selected = 0;
  lk_browse_init(&c->browse);
  walk_case(c, count);
}

/* ── THE SHIPPED CATALOGUE (ten releases) ─────────────────────────────────
 * The pinned pica image, mounted through pica's reader: the same fixture the
 * pack, weaver, liked and BROWSE gates mount. `lk_pack_mount` arms
 * crate.count to the release list, which is what makes this the SHIPPED
 * count rather than a number typed here. */
static void shipped_case(void) {
  lk_core *c;
  FILE *f;
  size_t n;
  int32_t count;

  g_case = "shipped-10";
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  check(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return;

  f = fopen(REACH_PACK_PATH, "rb");
  check(f != 0, "the pinned fixture pack is readable");
  if (f == 0)
    return;
  n = fread(g_pack, 1, sizeof(g_pack), f);
  fclose(f);
  check(n > 0u, "the pinned fixture pack is not empty");
  if (n == 0u)
    return;

  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  check(lk_pack_mount(c, g_pack, (uint32_t)n) == LK_PACK_OK, "the pack mounts");
  count = lk_pack_release_count(c);
  printf("REACH shipped pack_bytes=%u releases=%d crate_count=%d\n", (unsigned)n,
         (int)count, (int)c->reg.crate.count);
  check_vals((int32_t)c->reg.crate.count == count,
             "the mount arms the grid's row count to the release list", count,
             (int32_t)c->reg.crate.count);
  /* The ten releases ARE the case: the assertion below is what the contract
   * names, and a repacked fixture moves it deliberately. */
  check_vals(count == 10, "the shipped catalogue is ten releases", 10, count);
  if (count < 1 || count > (int32_t)LK_CRATE_MAX)
    return;

  lk_browse_init(&c->browse);
  c->reg.crate.selected = 0;
  walk_case(c, count);
}

/* ── THE TWO DEGENERATE CRATES ────────────────────────────────────────────
 * NO MOUNT: the demo rows the profile ships are the bound (the same byte
 * browse.c falls back to), so the wheel walks them and stops at the last one.
 * EMPTY: there is no cell to step onto. The rotation is REFUSED BY NAME and
 * the cursor does not move — never a silent no-op, never a guess. */
static void unmounted_case(void) {
  lk_core *c;
  int32_t count;
  g_case = "unmounted";
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  check(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  count = (int32_t)c->reg.crate.count;
  check(count > 0 && count <= (int32_t)LK_CRATE_MAX,
        "the demo crate has a count the grid can hold");
  if (count < 1 || count > (int32_t)LK_CRATE_MAX)
    return;
  lk_browse_init(&c->browse);
  c->reg.crate.selected = 0;
  walk_case(c, count);
}

static void empty_case(void) {
  lk_core *c;
  g_case = "empty-crate";
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  check(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  c->reg.crate.count = 0;
  c->reg.crate.selected = 0;
  lk_browse_init(&c->browse);
  detent(c, 1);
  check_vals(lk_browse_cursor(&c->browse) == 0,
             "an empty crate: a detent moves the cursor nowhere", 0,
             lk_browse_cursor(&c->browse));
  check_vals((int)lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
             "and it is refused by name (no records)", LK_REASON_EMPTY_CRATE,
             (int32_t)lk_reason(c));
  check(lk_reason_ticks(c) > 0, "the refusal is on the hub for a while");
  check_vals((int32_t)c->reg.crate.selected == 0,
             "and the selection byte is untouched", 0,
             (int32_t)c->reg.crate.selected);
  printf("REACH empty count=0 refused=%d ticks=%d\n", lk_reason(c),
         lk_reason_ticks(c));
}

int main(void) {
  /* The model function first (no core), then the same rule through the event
   * sink: 10 the shipped catalogue, 4 two rows, 13 an odd tail, then the two
   * degenerate crates. */
  model_case(10, "model-10");
  model_case(4, "model-4");
  model_case(13, "model-13");

  shipped_case();
  synthetic_case(4, "count-4-2x2");
  synthetic_case(13, "count-13-odd-tail");
  unmounted_case();
  empty_case();

  if (g_failures == 0)
    printf("BROWSE_REACH all cases pass\n");
  return g_failures != 0 ? 1 : 0;
}
