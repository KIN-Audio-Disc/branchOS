/* test_browse_parity.c — BROWSE's FRAME PINS: the numbers the parity row
 * proved, asserted against the shipped draw() from now on.
 *
 * WHY THIS FILE EXISTS. BROWSE's row in src/screens/table.h moved from the
 * legacy passes (`menu: lk_browse_draw`, sequenced by src/draw.c lk_draw) to
 * ONE `draw` hook, src/screens/browse/page.c lk_browse_page_draw, and NOT ONE
 * EMISSION CHANGED SUBSTRATE: the exported painter lk_browse_draw in
 * src/browse.c (a 3x3 grid then; the CoverFlow carousel now, src/coverflow.c,
 * behind the same export) was called and not rewritten, and the chrome
 * around it is the layout's wash, cover site, scrim and status band — the same
 * four calls, in the same order. The claim was absolute (the FRAME DID NOT
 * MOVE) and it was proved the only way a pixel claim can be: BOTH sequences
 * over the SAME model, diffed pixel by pixel.
 *
 * THAT REASON IS DEAD, and this file says so rather than pretending otherwise.
 * `leafos.screens-last-legacy-pass` deleted the four `lk_layer_*` routing
 * functions, the `gfx`/`menu`/`ctrl`/`text` columns and the `face` field of
 * lk_screen_page, so there is no legacy sequence left to diff against. What the
 * parity row leaves behind is a FRAME PIN: for every BROWSE state, the numbers
 * the two sequences were MEASURED to agree on before the deletion —
 *
 *   frame     the RGB222 panel hash (lk_frame_hash over the fb)
 *   work      an FNV-1a digest of the whole RGB888 work buffer (finer than the
 *             panel: a difference the dithered quantiser swallows is visible
 *             here)
 *   ops       gfx_ops, touched_pixels and cycles_est from the shipped estimator
 *
 * — and asserts that today's lk_browse_page_draw still produces them. A red
 * means the picture, the op count or the cost moved. The constants are history,
 * not a baseline: they were captured from the tree BEFORE the deletion with
 * zero differing positions in every state, so this row cannot be re-baselined
 * into agreeing with itself.
 *
 * RE-BASELINED FOR THE GRID-TO-CAROUSEL CHANGE (the one change that means to
 * move these pixels). lk_browse_draw now delegates to
 * src/coverflow.c's carousel, so the item-carrying states (one, twelve,
 * cursor_moved, filter_off, last_item, filter_on, scrim) moved and were
 * re-measured from the BROWSEPIN printout; the item-less states (empty,
 * layers_off, menu_off) were not — they paint no cover either way and
 * still match the old constants, which is the confinement check that the
 * move is the cover only. Unmounted the carousel's covers are all the
 * same placeholder ink (labels draw nothing without a face bound), so the
 * five item states now hash the same; the mounted pack's art-carrying
 * twins are pinned in test_pack_bind.c.
 *
 * THE STATES, unchanged from the parity row: an empty catalogue, one item,
 * twelve items, a moved cursor, the filter off, the filter on, the cursor
 * on the last item, the menu layer hidden, the polar-menu switch off —
 * plus a touched frame, so the SCRIM is exercised at a non-zero alpha rather
 * than skipped as a no-op. They are built from the model's own verbs
 * (lk_screen_request, lk_browse_set/_step/_filter_set, lk_menu_polar_set,
 * lk_tick) and from the registry row the host fills, never by writing pixels.
 *
 * ARM 2 still measures the two gates rather than asserting them: with either
 * switch off the page must paint EXACTLY the chrome it owes every screen (wash,
 * cover site, scrim, band) and nothing else, checked against a hand-built
 * chrome-only reference. ARM 3 is the confinement: HOME's boot frame and
 * PLAYING's settled frame are pinned BY VALUE as leak detectors, and every
 * LK_SCREEN_* id is walked to confirm it names a `draw` hook — the legacy half
 * of that claim is the compile's now, because the columns are gone.
 *
 * WHAT IS *NOT* PROVED HERE, stated rather than implied: the pack tile art
 * (lk_pack_draw_tile), the medallion centre and the tilted side covers
 * (src/coverflow.c) and the captions and crate identity handles
 * (lk_text_draw_styled, the MSDF façade) are all still canvas paint and all
 * still inside lk_browse_draw, which still does not touch them. The MOUNTED
 * pack's BROWSE frame is pinned by value in tests/test_pack_bind.c
 * (BROWSE_PLACEHOLDER and the mounted-frames gate), and those pins moved
 * only for the carousel change named above.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_color.h" /* c_dirty_reset, c_clear, c_quantize_frame */
#include "leafos_browse.h"   /* the grid model: lk_browse_set/step/filter_set */
#include "leafos_core.h"     /* lk_core, lk_init, lk_frame_hash, lk_cost */
#include "leafos_sketch.h"   /* lk_sketch_flush: the segment lk_draw closes */
#include "screens/layout.h"  /* the chrome verbs both sequences call */
#include "screens/table.h"   /* lk_page + lk_browse_page_draw's declaration */

static int failures = 0;

#define CHECK(cond, ...)                                                           \
  do {                                                                             \
    if (!(cond)) {                                                                 \
      failures++;                                                                  \
      printf("CHECK FAILED: ");                                                    \
      printf(__VA_ARGS__);                                                         \
      printf("\n");                                                                \
    }                                                                              \
  } while (0)

static uint8_t arena_new[LK_CORE_ARENA_BYTES];
static uint8_t arena_ref[LK_CORE_ARENA_BYTES];

static const uint8_t *at(const uint8_t *plane, int x, int y) {
  return plane + ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
}

/* FNV-1a over the RGB888 work buffer: the fine evidence the panel hash cannot
 * give, because the panel hash is quantised and a difference the dithered RGB222
 * quantiser swallows is visible here. Its value is one of the pinned columns. */
static uint64_t work_digest(const lk_core *c) {
  uint64_t h = 0xcbf29ce484222325ull;
  const uint8_t *p = c->cc.work;
  size_t i;
  for (i = 0; i < (size_t)LK_COLOR_WORK_BYTES; i++) {
    h ^= (uint64_t)p[i];
    h *= 0x100000001b3ull;
  }
  return h;
}

/* ── THE SHIPPED PAINTER ──────────────────────────────────────────────────
 *
 * ONE call, because there is one sequence left: the row's `draw` hook, in the
 * same bracket lk_draw wraps it in (dirty reset before, the one flush after), so
 * the cost columns describe the whole frame. */
static void paint(lk_core *c) {
  c_dirty_reset(&c->cc);
  lk_browse_page_draw(c);
  (void)lk_sketch_flush(c);
}

/* ── THE STATES ───────────────────────────────────────────────────────────
 *
 * One function per picture BROWSE can be. They are built from the model's own
 * verbs (lk_screen_request, lk_browse_set/_step/_filter_set, lk_menu_polar_set,
 * lk_tick) and from the registry row the host fills (crate.count + ids), never
 * by writing pixels, so the two painters see the same core state by
 * construction. The grid's item source with no pack mounted is the crate's
 * count (src/browse.c:330), which is what these states arm. */
static void crate_fill(lk_core *c, uint8_t count) {
  static const char k_prefix[] = "REL";
  int i;
  c->reg.crate.count = count;
  for (i = 0; i < (int)count; i++) {
    char *id = c->reg.crate.ids[i];
    id[0] = k_prefix[0];
    id[1] = k_prefix[1];
    id[2] = k_prefix[2];
    id[3] = (char)('0' + (i / 10) % 10);
    id[4] = (char)('0' + i % 10);
    id[5] = '\0';
  }
  for (; i < LK_CRATE_MAX; i++)
    c->reg.crate.ids[i][0] = '\0';
}

/* The common half: put the core on BROWSE with `count` items and settle it, so
 * the status band's clock and the medallion's angle are the tick's answer on
 * both cores rather than a coincidence of construction order. */
static void st_grid(lk_core *c, uint8_t count, int32_t cursor) {
  int i;
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  crate_fill(c, count);
  lk_browse_set(&c->browse, cursor);
  for (i = 0; i < 5; i++)
    lk_tick(c, 0, 0);
}

static void st_empty(lk_core *c) { st_grid(c, 0u, 0); }

static void st_one(lk_core *c) { st_grid(c, 1u, 0); }

static void st_twelve(lk_core *c) { st_grid(c, 12u, 0); }

/* Off the first row: the cursor's accent leaves cell 0, and it is still inside
 * the first three rows so the viewport does NOT follow yet. */
static void st_cursor_moved(lk_core *c) {
  st_grid(c, 12u, 0);
  lk_browse_move(&c->browse, 1, 1);
  lk_tick(c, 0, 0);
}

static void st_filter_off(lk_core *c) {
  st_grid(c, 12u, 2);
  lk_browse_filter_set(&c->browse, 0);
  lk_tick(c, 0, 0);
}

/* The filter is armed and NO cell is known to be liked — which is the shipped
 * answer (src/browse.c: the cell mask is 0, because the LIKED store is keyed
 * by RECORD and a cell is a RELEASE). Every cell is an honest hole. */
static void st_filter_on(lk_core *c) {
  st_grid(c, 12u, 2);
  lk_browse_filter_set(&c->browse, 1);
  lk_tick(c, 0, 0);
}

/* The last item: the cursor leaves the first three rows, so the viewport
 * follows with one row of context above (lk_browse_view_row -> row - 1) and
 * the top visible row is a hole. */
static void st_last_item(lk_core *c) {
  st_grid(c, 12u, 0);
  (void)lk_browse_step(&c->browse, 11, 12);
  lk_tick(c, 0, 0);
}

static void st_layers_off(lk_core *c) {
  st_grid(c, 12u, 1);
  c->reg.layers[2].visible = 0;
  lk_tick(c, 0, 0);
}

static void st_menu_off(lk_core *c) {
  st_grid(c, 12u, 1);
  lk_menu_polar_set(c, 0);
  lk_tick(c, 0, 0);
}

/* A touched frame: the scrim paints at a non-zero alpha, so the verb between
 * the face and the band is compared as paint and not as a no-op. The stamp is
 * the shipped one (touch at tick + 1, so age 0 on the frame drawn at `tick`). */
static void st_scrim(lk_core *c) {
  st_grid(c, 12u, 4);
  c->scrim_touch = c->tick + 1u;
  lk_tick(c, 0, 0);
}

/* ── THE FRAME COMPARATOR (arm 2's instrument) ────────────────────────────
 *
 * Pixel by pixel over the work buffer, then the same walk over the RGB222
 * bytes the quantiser would send. A differing pixel is printed with its address
 * and both triples, so a red says WHERE the picture moved instead of that it
 * did. Arm 1 does not need it any more — a pin compares against a constant —
 * but arm 2 compares two live frames, so this stays. */
struct framecmp {
  int work_diff;
  int panel_diff;
  int first_x, first_y;
  uint8_t old_px[3], new_px[3];
};

static void frame_cmp(lk_core *a, lk_core *b, struct framecmp *out) {
  int x, y;
  memset(out, 0, sizeof(*out));
  out->first_x = -1;
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      const uint8_t *pa = at(a->cc.work, x, y);
      const uint8_t *pb = at(b->cc.work, x, y);
      uint8_t qa, qb;
      qa = lk_color_quant_px(pa[0], pa[1], pa[2], x, y, 1);
      qb = lk_color_quant_px(pb[0], pb[1], pb[2], x, y, 1);
      if (qa != qb)
        out->panel_diff += 1;
      if (pa[0] == pb[0] && pa[1] == pb[1] && pa[2] == pb[2])
        continue;
      out->work_diff += 1;
      if (out->first_x < 0) {
        out->first_x = x;
        out->first_y = y;
        out->old_px[0] = pa[0];
        out->old_px[1] = pa[1];
        out->old_px[2] = pa[2];
        out->new_px[0] = pb[0];
        out->new_px[1] = pb[1];
        out->new_px[2] = pb[2];
      }
    }
  }
}

/* ── ARM 1: THE FRAME PINS ────────────────────────────────────────────────
 *
 * One row per BROWSE state, holding the numbers the pre-deletion parity run
 * MEASURED (the legacy sequence and lk_browse_page_draw agreed on every
 * work-buffer position, every panel byte and every cost column, so there was
 * one set of numbers and not two):
 *
 *   frame     the RGB222 panel hash — lk_frame_hash over the fb
 *   work      the FNV-1a digest of the whole RGB888 work buffer
 *   ops       gfx_ops / touched_pixels / cycles_est for the same frame
 *
 * Re-pinning a row means editing a constant that was measured somewhere else,
 * which is the point: this table cannot agree with itself. */
struct frame_pin {
  const char *name;
  void (*setup)(lk_core *);
  uint64_t frame;
  uint64_t work;
  int ops;
  int touched;
  int cycles;
};

static const struct frame_pin k_pins[] = {
    {"empty", st_empty, 0x1575bfa9ad6e1f75ull, 0x697af58a67909c7dull, 5, 45287, 276172},
    {"one", st_one, 0xb22e875c05829e29ull, 0xab40245dba4b4ce2ull, 17, 61498, 374518},
    {"twelve", st_twelve, 0xb22e875c05829e29ull, 0xab40245dba4b4ce2ull, 17, 61498, 374518},
    {"cursor_moved", st_cursor_moved, 0xb22e875c05829e29ull, 0xab40245dba4b4ce2ull, 17, 61498,
     374518},
    {"filter_off", st_filter_off, 0xb22e875c05829e29ull, 0xab40245dba4b4ce2ull, 17, 61498,
     374518},
    {"filter_on", st_filter_on, 0xb2d11e442c4bfd8bull, 0x7cc7d69a759a3b14ull, 6, 46626, 284296},
    {"last_item", st_last_item, 0xb22e875c05829e29ull, 0xab40245dba4b4ce2ull, 17, 61498,
     374518},
    {"layers_off", st_layers_off, 0x1575bfa9ad6e1f75ull, 0x697af58a67909c7dull, 5, 45287,
     276172},
    {"menu_off", st_menu_off, 0x1575bfa9ad6e1f75ull, 0x697af58a67909c7dull, 5, 45287, 276172},
    {"scrim", st_scrim, 0xb195f5137d235348ull, 0xe8d231953b99b1b2ull, 18, 74351, 451726},
};

static void gate_frame_pins(void) {
  size_t s;

  for (s = 0; s < sizeof(k_pins) / sizeof(k_pins[0]); s++) {
    const struct frame_pin *pin = &k_pins[s];
    lk_core *c;
    const lk_cost *k;
    uint64_t frame, work;
    int ops, touched, cycles;

    memset(arena_new, 0, sizeof(arena_new));
    c = lk_init(arena_new, sizeof(arena_new), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "%s: the arena init", pin->name);
    if (c == 0)
      continue;
    pin->setup(c);
    paint(c);
    work = work_digest(c);
    c_quantize_frame(&c->cc, c->reg.tokens.dither != 0 ? 1 : 0);
    frame = lk_frame_hash(c);
    lk_cost_fill(c);
    k = lk_cost(c);
    ops = c->cc.gfx_ops;
    touched = c->cc.touched_pixels;
    cycles = k != 0 ? k->cycles_est : -1;

    printf("BROWSEPIN %-13s frame=%016llx work=%016llx ops=%d touched=%d "
           "cycles=%d\n",
           pin->name, (unsigned long long)frame, (unsigned long long)work, ops,
           touched, cycles);

    CHECK(frame == pin->frame,
          "%s: the RGB222 panel bytes moved — frame hash %016llx, pinned "
          "%016llx",
          pin->name, (unsigned long long)frame, (unsigned long long)pin->frame);
    CHECK(work == pin->work,
          "%s: the RGB888 work buffer moved — digest %016llx, pinned %016llx",
          pin->name, (unsigned long long)work, (unsigned long long)pin->work);
    CHECK(ops == pin->ops,
          "%s: gfx_ops moved %d -> %d (the frame must not add or drop a draw)",
          pin->name, pin->ops, ops);
    CHECK(touched == pin->touched, "%s: touched_pixels moved %d -> %d",
          pin->name, pin->touched, touched);
    CHECK(cycles == pin->cycles, "%s: cycles_est moved %d -> %d", pin->name,
          pin->cycles, cycles);
  }
}

/* ── ARM 2: THE TWO GATES ARE THE ONLY THING THE PAGE DECIDES ─────────────
 *
 * lk_layer_menu refused twice before it called the grid (layers[2].visible,
 * then menu_polar). The page kept both, in that order, and this arm pins what
 * "off" means: the frame is EXACTLY the chrome the page still owes every
 * screen — wash, scrim, band — on both switches and on both cores. If the page
 * ever drew the grid unconditionally, or skipped a chrome verb when the face
 * was hidden, this arm is the one that says so by pixels rather than by
 * reading the source. */
static void paint_chrome_only(lk_core *c) {
  c_dirty_reset(&c->cc);
  lk_layout_wash(c);
  lk_layout_cover(c);
  lk_layout_scrim(c);
  lk_layer_ind(c);
  (void)lk_sketch_flush(c);
}

static void one_gate(const char *name, void (*setup)(lk_core *)) {
  lk_core *a;
  lk_core *b;
  struct framecmp d;

  memset(arena_ref, 0, sizeof(arena_ref));
  memset(arena_new, 0, sizeof(arena_new));
  a = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  b = lk_init(arena_new, sizeof(arena_new), &LK_PROFILE_KIN_BASE);
  CHECK(a != 0 && b != 0, "%s: both arenas init", name);
  if (a == 0 || b == 0)
    return;
  setup(a);
  setup(b);
  paint_chrome_only(a);
  paint(b);
  frame_cmp(a, b, &d);
  printf("BROWSEGATE %-10s face_off_work_diff=%d panel_diff=%d ops=%d/%d "
         "touched=%d/%d\n",
         name, d.work_diff, d.panel_diff, a->cc.gfx_ops, b->cc.gfx_ops,
         a->cc.touched_pixels, b->cc.touched_pixels);
  CHECK(d.work_diff == 0,
        "%s: with the face gated off the page must paint the chrome and nothing "
        "else — %d work-buffer position(s) differ",
        name, d.work_diff);
  CHECK(d.panel_diff == 0, "%s: %d RGB222 panel byte(s) differ", name,
        d.panel_diff);
  CHECK(a->cc.gfx_ops == b->cc.gfx_ops, "%s: gfx_ops moved %d -> %d", name,
        a->cc.gfx_ops, b->cc.gfx_ops);
  CHECK(a->cc.touched_pixels == b->cc.touched_pixels,
        "%s: touched_pixels moved %d -> %d", name, a->cc.touched_pixels,
        b->cc.touched_pixels);
}

static void gate_two_switches(void) {
  one_gate("layers_off", st_layers_off);
  one_gate("menu_off", st_menu_off);
}

/* ── ARM 3: THE CONFINEMENT ───────────────────────────────────────────────
 *
 * The lock: no other screen moved. HOME and PLAYING are whole-frame pages like
 * BROWSE, so they are the leak detectors — their frames and counters are pinned
 * BY VALUE here. The row-level claim is a WALK over every LK_SCREEN_* id: each
 * one names ONE `draw` hook. "And no legacy hook" is the compile's now: the
 * `gfx`/`menu`/`ctrl`/`text` columns and the four `lk_layer_*` routing functions
 * are deleted, so there is nothing left for a row to name. */
static void gate_confinement(void) {
  lk_core *h;
  const lk_cost *k;
  int i;

  /* HOME: the boot frame — a fresh core, one tick, nothing bound. */
  memset(arena_ref, 0, sizeof(arena_ref));
  h = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  CHECK(h != 0, "confinement: the arena init");
  if (h == 0)
    return;
  lk_tick(h, 0, 0);
  lk_cost_fill(h);
  k = lk_cost(h);
  printf("BROWSEHOME boot frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  CHECK(lk_frame_hash(h) == 0xc5aab6fba0e70ed6ull,
        "HOME's boot frame moved: the BROWSE port leaked into another page");
  CHECK(h->cc.gfx_ops == 18, "HOME's gfx_ops moved from 18 (got %d)",
        h->cc.gfx_ops);
  CHECK(h->cc.touched_pixels == 120177,
        "HOME's touched_pixels moved from 120177 (got %d)",
        h->cc.touched_pixels);
  CHECK(k != 0 && k->cycles_est == 726682,
        "HOME's cycles_est moved from 726682 (got %d)",
        k != 0 ? k->cycles_est : -1);

  /* PLAYING: settled — the transport screen after forty ticks, PLAYING on,
   * seek 0, nothing bound. */
  lk_screen_request(h, (uint8_t)LK_SCREEN_PLAYING);
  for (i = 0; i < 40; i++)
    lk_tick(h, 0, 0);
  lk_cost_fill(h);
  k = lk_cost(h);
  printf("BROWSEPLAYING settled frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  /* 0x5ec01eb9adaa8362 is ALSO the committed PLAYING placeholder pin in
   * tests/test_pack_bind.c (PLAYING_PLACEHOLDER) — a second, independent
   * witness that this frame is the tree's, not this test's invention.
   * (Re-pinned for the writer's dither 0: text now lands on exact levels.) */
  CHECK(lk_frame_hash(h) == 0x5ec01eb9adaa8362ull,
        "PLAYING's settled frame moved: the BROWSE port leaked into the second "
        "port");
  CHECK(h->cc.gfx_ops == 72, "PLAYING's gfx_ops moved from 72 (got %d)",
        h->cc.gfx_ops);
  CHECK(h->cc.touched_pixels == 98129,
        "PLAYING's touched_pixels moved from 98129 (got %d)",
        h->cc.touched_pixels);

  /* EVERY ROW NAMES `draw`, and it is the only frame slot the struct has. */
  {
    int sid;
    for (sid = 0; sid < (int)LK_SCREEN_COUNT; sid++) {
      const lk_screen_page *p = lk_page((uint8_t)sid);
      CHECK(p != 0 && p->draw != 0,
            "screen %d names no `draw` hook: every row is on the whole-frame "
            "arm now, so a row without one draws a blank screen",
            sid);
    }
  }
  /* And BROWSE's row is this file's: the page's hook, not the painter it
   * calls. */
  {
    const lk_screen_page *p = lk_page((uint8_t)LK_SCREEN_BROWSE);
    CHECK(p != 0 && p->draw == lk_browse_page_draw,
          "BROWSE's row must name the page's draw hook");
    CHECK(p != 0 && p->draw != lk_browse_draw,
          "BROWSE's row must name the FRAME, not the grid: lk_browse_draw is "
          "the exported painter the page calls");
    CHECK(p != 0 && p->cursor == lk_browse_cursor_readback,
          "BROWSE's cursor readback moved: it is not this change's to move");
  }
}

int main(void) {
  gate_frame_pins();
  gate_two_switches();
  gate_confinement();
  if (failures != 0) {
    printf("browse-parity: FAIL (%d check(s))\n", failures);
    return 1;
  }
  printf("browse-parity: OK (lk_browse_page_draw still paints the frames the "
         "parity row proved byte for byte: ten states, five pinned columns "
         "each; the two menu gates are the only thing the page decides, every "
         "row names one draw, and HOME and PLAYING did not move)\n");
  return 0;
}
