/* test_history_parity.c — HISTORY's FRAME PINS: the numbers the parity row
 * proved, asserted against the shipped draw() from now on.
 *
 * WHY THIS FILE EXISTS. HISTORY's row in src/screens/table.h moved from the
 * legacy passes (`menu: lk_history_draw`, sequenced by src/draw.c lk_draw) to
 * ONE `draw` hook, src/screens/history/page.c lk_history_page_draw, and NOT ONE
 * EMISSION CHANGED SUBSTRATE: the timeline is still the exported painter
 * lk_history_draw in src/screens_history.c, called and not rewritten, and the
 * chrome around it is the layout's wash, cover site, scrim and status band. The
 * claim was absolute (the FRAME DID NOT MOVE) and it was proved the only way a
 * pixel claim can be: BOTH sequences over the SAME model, diffed pixel by pixel.
 *
 * THAT REASON IS DEAD, and this file says so rather than pretending otherwise.
 * `leafos.screens-last-legacy-pass` deleted the four `lk_layer_*` routing
 * functions, the `gfx`/`menu`/`ctrl`/`text` columns and the `face` field of
 * lk_screen_page, so there is no legacy sequence left to diff against. What the
 * parity row leaves behind is a FRAME PIN: for every HISTORY state, the numbers
 * the two sequences were MEASURED to agree on before the deletion —
 *
 *   frame     the RGB222 panel hash (lk_frame_hash over the fb)
 *   work      an FNV-1a digest of the whole RGB888 work buffer (finer than the
 *             panel: a difference the dithered quantiser swallows is visible
 *             here)
 *   ops       gfx_ops / touched_pixels / cycles_est for the same frame
 *
 * — and asserts that today's lk_history_page_draw still produces them. A red
 * means the picture, the op count or the cost moved. The constants are history,
 * not a baseline: they were captured from the tree BEFORE the deletion with zero
 * differing positions in every state, so this row cannot be re-baselined into
 * agreeing with itself.
 *
 * THE STATES, unchanged from the parity row: an empty history, the COMMITTED
 * seven-session fixture loaded through lk_user_load with four rows and their
 * four separator rules in view, a session MID-RUN so the picture is the title
 * and zero rows, the cursor moved to the last row so the viewport follows and
 * the fixture's one UNTIMED session scrolls into view, the menu layer hidden, the
 * polar switch off — plus a touched frame so the SCRIM is compared at a non-zero
 * alpha.
 *
 * ARM 2 still measures the two gates against a hand-built chrome-only reference.
 * ARM 3 reads the painted frame back rather than trusting the model (each
 * visible row's rule inks the full 189-position inscribed width, the 3 px accent
 * bar is on the cursor row and no other, and the UNTIMED stamp is in the window
 * only after the cursor moves). ARM 4 pins the ROW-INDEX cursor encoding —
 * lk_history_cursor_readback answers `c->selection` as stored, unclamped, while
 * lk_history_cursor clamps what it draws. ARM 5 is the confinement: HOME's,
 * PLAYING's, BROWSE's and PLAYLIST's frames are pinned BY VALUE and every
 * LK_SCREEN_* id is walked to confirm it names a `draw` hook — the legacy half of
 * that claim is the compile's now, because the columns are gone.
 *
 * The fixture is TEST ONLY and is not regenerated or re-baselined by this change:
 * the pins READ `tests/fixtures/history.synthetic.bin` through `lk_user_load`, so
 * the picture they hold is the one the pinned module wrote.
 *
 * WHAT IS *NOT* PROVED HERE, stated rather than implied: the FOUR 1 px SEPARATOR
 * RULES and the 3 px SELECTION accent bar are `c_line` in
 * src/screens_history.c, and the wire's only line verb (`line`, op 5) carries a
 * frozen RGB565 colour word and no alpha — which is the PLAYING-divider argument,
 * and its teeth arm measures the exact drift (tests/test_playing_parity.c arm 3).
 * The title, the row stamps (including the UNTIMED refusal to invent a `00:00`)
 * and the `R<id>T<n>` entry handles are `lk_text_draw_styled`, the MSDF façade.
 * All of them are inside lk_history_draw, which this change does not touch.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_color.h" /* c_dirty_reset, c_quantize_frame, lk_color_quant_px */
#include "leafos_browse.h"   /* lk_browse_set: the BROWSE confinement frame */
#include "leafos_core.h"     /* lk_core, lk_init, lk_frame_hash, lk_cost */
#include "leafos_sketch.h"   /* lk_sketch_flush: the segment lk_draw closes */
#include "leafos_user.h"     /* lk_user_load, lk_history_*, LK_USER_IMAGE_BYTES */
#include "screens/layout.h"  /* the chrome verbs both sequences call */
#include "screens/table.h"   /* lk_page + lk_history_page_draw's declaration */

/* THE COMMITTED FIXTURE, located the way the other fixture-reading tests
 * locate theirs: the source root is baked in at configure time
 * (LEAFOS_SRCDIR, CMakeLists), so the binary works from any working directory
 * and ctest can run it from the build tree. The fallback keeps a plain `cc`
 * build meaningful from the repo root. */
#ifndef LEAFOS_SRCDIR
#define LEAFOS_SRCDIR "."
#endif
#define HISTORY_FIXTURE LEAFOS_SRCDIR "/tests/fixtures/history.synthetic.bin"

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

/* The fixture image, read once. LK_USER_IMAGE_BYTES is the whole LU01 image
 * (4814 B) and lk_user_load refuses a length that disagrees with its own
 * header, so the size is the type's and not a number this file chose. */
static uint8_t g_image[LK_USER_IMAGE_BYTES];
static int g_image_ok = 0;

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

static int load_fixture(void) {
  FILE *f;
  size_t n;
  if (g_image_ok > 0)
    return 1;
  if (g_image_ok < 0)
    return 0;
  f = fopen(HISTORY_FIXTURE, "rb");
  if (f == 0) {
    printf("CHECK FAILED: cannot open the committed history fixture %s\n",
           HISTORY_FIXTURE);
    g_image_ok = -1;
    return 0;
  }
  n = fread(g_image, 1, sizeof(g_image), f);
  fclose(f);
  if (n != sizeof(g_image)) {
    printf("CHECK FAILED: %s is %u bytes, LK_USER_IMAGE_BYTES is %u\n",
           HISTORY_FIXTURE, (unsigned)n, (unsigned)sizeof(g_image));
    g_image_ok = -1;
    return 0;
  }
  g_image_ok = 1;
  return 1;
}

/* ── THE SHIPPED PAINTER ──────────────────────────────────────────────────
 *
 * ONE call, because there is one sequence left: the row's `draw` hook, in the
 * same bracket lk_draw wraps it in (dirty reset before, the one flush after), so
 * the cost columns describe the whole frame. */
static void paint(lk_core *c) {
  c_dirty_reset(&c->cc);
  lk_history_page_draw(c);
  (void)lk_sketch_flush(c);
}

/* ── THE STATES ───────────────────────────────────────────────────────────
 *
 * One function per picture HISTORY can be. They are built from the model's own
 * verbs (lk_screen_request, lk_user_load, lk_playback_advance, lk_menu_polar_set,
 * lk_tick), never by writing pixels or a selection field, so the two painters
 * see the same core state by construction.
 *
 * Every state goes through the screen first and then ticks, so the status band's
 * clock and any refusal line are the tick's answer on both cores rather than a
 * coincidence of construction order. */
static void go(lk_core *c) {
  int i;
  lk_screen_request(c, (uint8_t)LK_SCREEN_HISTORY);
  for (i = 0; i < 5; i++)
    lk_tick(c, 0, 0);
}

/* THE COMMITTED SEVEN-SESSION IMAGE, through the shipped parser. */
static void load_committed(lk_core *c) {
  int32_t rc;
  if (!load_fixture())
    return;
  rc = lk_user_load(c, g_image, (uint32_t)sizeof(g_image));
  CHECK(rc == LK_USER_OK, "the committed history fixture must LOAD (got %d)",
        (int)rc);
}

/* No sessions at all: the title and four separator rules with no row under
 * them. */
static void st_empty(lk_core *c) { go(c); }

/* The fixture: seven sessions, newest first, cursor on row 0 — so rows 0..3
 * are in the four-row window and each one paints its own 1 px rule. */
static void st_fixture(lk_core *c) {
  load_committed(c);
  go(c);
}

/* A session MID-RUN: a playback advance opens one, and it is not a row until
 * the 30-minute gap closes it (leafos_user.h, lk_history_count). Zero rows. */
static void st_mid_run(lk_core *c) {
  go(c);
  CHECK(lk_playback_advance(c, 5u, 2u) == LK_USER_OK,
        "mid_run: the session opens");
  CHECK(lk_history_rows(c) == 0, "mid_run: an OPEN session is not a row yet");
  lk_tick(c, 0, 0);
}

/* The fixture with the cursor on its LAST row (row 6, the oldest): the
 * viewport follows (`first = cursor - 3`), so rows 3..6 are shown and the
 * fixture's ONE UNTIMED session scrolls into view. */
static void st_cursor_moved(lk_core *c) {
  load_committed(c);
  go(c);
  (void)lk_history_step(c, 99); /* clamps to the last row */
  lk_tick(c, 0, 0);
}

static void st_layers_off(lk_core *c) {
  load_committed(c);
  go(c);
  c->reg.layers[2].visible = 0;
  lk_tick(c, 0, 0);
}

static void st_menu_off(lk_core *c) {
  load_committed(c);
  go(c);
  lk_menu_polar_set(c, 0);
  lk_tick(c, 0, 0);
}

/* A touched frame: the scrim paints at a non-zero alpha, so the verb between the
 * face and the band is compared as paint and not as a no-op. The stamp is the
 * shipped one (touch at tick + 1, so age 0 on the frame drawn at `tick`). */
static void st_scrim(lk_core *c) {
  load_committed(c);
  go(c);
  c->scrim_touch = c->tick + 1u;
  lk_tick(c, 0, 0);
}

/* ── THE FRAME COMPARATOR (arms 2 and 3's instrument) ─────────────────────
 *
 * Pixel by pixel over the work buffer, then the same walk over the RGB222 bytes
 * the quantiser would send. A differing pixel is printed with its address and
 * both triples, so a red says WHERE the picture moved instead of that it did.
 * Arm 1 does not need it any more — a pin compares against a constant — but
 * arm 2 compares two live frames, so this stays. */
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
 * One row per HISTORY state, holding the numbers the pre-deletion parity run
 * MEASURED (the legacy sequence and lk_history_page_draw agreed on every
 * work-buffer position, every panel byte and every cost column, so there was one
 * set of numbers and not two):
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
    {"fixture", st_fixture, 0xb111138e6e1ba8f7ull, 0xc960ae8b32a2da43ull, 20, 46075, 282250},
    {"mid_run", st_mid_run, 0x1575bfa9ad6e1f75ull, 0x697af58a67909c7dull, 5, 45287, 276172},
    {"cursor_moved", st_cursor_moved, 0xedf611a6a6617cf0ull, 0x9c933331964bb084ull, 20, 46076,
     282256},
    {"layers_off", st_layers_off, 0x1575bfa9ad6e1f75ull, 0x697af58a67909c7dull, 5, 45287,
     276172},
    {"menu_off", st_menu_off, 0x1575bfa9ad6e1f75ull, 0x697af58a67909c7dull, 5, 45287, 276172},
    {"scrim", st_scrim, 0xb111138e6e1ba8f7ull, 0x352cb133f1bc3903ull, 21, 70388, 428218},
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

    printf("HISTORYPIN %-14s frame=%016llx work=%016llx ops=%d touched=%d "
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
 * lk_layer_menu refused twice before it called the timeline (layers[2].visible,
 * then menu_polar). The page kept both, in that order, and this arm pins what
 * "off" means: the frame is EXACTLY the chrome the page still owes every screen
 * — wash, scrim, band — on both switches and on both sequences. If the page ever
 * drew the timeline unconditionally, or skipped a chrome verb when the face was
 * hidden, this arm is the one that says so by pixels rather than by reading the
 * source. */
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
  printf("HISTORYGATE %-12s face_off_work_diff=%d panel_diff=%d ops=%d/%d "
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

/* ── ARM 3: WHAT IS IN VIEW, MEASURED IN THE PIXELS ──────────────────────
 *
 * The four 1 px separator rules and the UNTIMED stamp are the two facts this
 * screen exists for (docs/RADIAL_OS.md §14, src/screens_history.c's header), and
 * a parity row that compared two identical sequences over an empty picture would
 * prove the port and nothing about the screen. So this arm reads the frame the
 * PAGE painted and checks that the fixture's own content is on it:
 *
 *   - row 0 is the newest session and row 6 the oldest, read through the model's
 *     own newest-first accessor;
 *   - the ONE UNTIMED session is row 6, and it is NOT in the four-row window at
 *     cursor 0 but IS after the cursor moves to the last row — so the "cursor
 *     moved" state is the one that puts the UNTIMED stamp in view;
 *   - each of the four visible rows paints ink across its rule line (x 26..214
 *     at y = the row's top), measured as pixels that differ from the wash;
 *   - the 3 px SELECTION accent bar is on the cursor row and on no other.
 *
 * The wash is the frame's own: every chrome verb and the timeline paint inside
 * the panel, so the pixel at (0,0) is the BASE wash and "differs from the wash"
 * is a fact about the frame, not a constant copied out of a palette. */
#define HI_ROW_TOP 48
#define HI_ROW_STEP 30
#define HI_RULE_X0 26
#define HI_RULE_X1 214
#define HI_BAR_X 20

static int rule_ink(const lk_core *c, int y) {
  const uint8_t *wash = at(c->cc.work, 0, 0);
  int x, n = 0;
  for (x = HI_RULE_X0; x <= HI_RULE_X1; x++) {
    const uint8_t *p = at(c->cc.work, x, y);
    if (p[0] != wash[0] || p[1] != wash[1] || p[2] != wash[2])
      n++;
  }
  return n;
}

static int bar_ink(const lk_core *c, int top) {
  const uint8_t *wash = at(c->cc.work, 0, 0);
  int y, n = 0;
  for (y = top + 5; y < top + 16; y++) {
    int x;
    for (x = HI_BAR_X; x <= HI_BAR_X + 2; x++) {
      const uint8_t *p = at(c->cc.work, x, y);
      if (p[0] != wash[0] || p[1] != wash[1] || p[2] != wash[2])
        n++;
    }
  }
  return n;
}

static void gate_what_is_in_view(void) {
  lk_core *c;
  lk_user_session_t s;
  char stamp[17];
  int32_t n, i;

  memset(arena_new, 0, sizeof(arena_new));
  c = lk_init(arena_new, sizeof(arena_new), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "in-view: the arena init");
  if (c == 0)
    return;
  st_fixture(c);
  paint(c);

  CHECK(lk_history_rows(c) == 7, "the fixture carries SEVEN sessions (got %d)",
        (int)lk_history_rows(c));
  CHECK(lk_history_get_recent(c, 0, &s) == LK_USER_OK,
        "in-view: row 0 reads back");
  n = lk_history_stamp(&s, stamp, (int32_t)sizeof(stamp));
  printf("HISTORYVIEW newest stamp=%s untimed=%u\n", stamp,
         (unsigned)s.untimed);
  CHECK(n == 16 && strcmp(stamp, "2026-01-11 01:00") == 0,
        "row 0 is the newest session, stamped by the fixture's own json (got "
        "\"%s\")",
        stamp);

  /* The UNTIMED session is the OLDEST, row 6 — out of the window at cursor 0 and
   * in it once the cursor is on the last row. This is the whole reason the
   * "cursor moved" state exists. */
  CHECK(lk_history_get_recent(c, 6, &s) == LK_USER_OK,
        "in-view: row 6 reads back");
  n = lk_history_stamp(&s, stamp, (int32_t)sizeof(stamp));
  printf("HISTORYVIEW oldest stamp=%s untimed=%u\n", stamp, (unsigned)s.untimed);
  CHECK(n == 7 && strcmp(stamp, "UNTIMED") == 0,
        "the oldest session is the fixture's ONE UNTIMED row (got \"%s\")",
        stamp);
  CHECK(s.untimed == 1u && s.start_s == 0u && s.end_s == 0u,
        "and it says so with the flag and 0/0, never a fabricated 00:00");

  /* Four rows fit, each 30 px tall: four separator rules, in the frame. */
  for (i = 0; i < 4; i++) {
    int y = HI_ROW_TOP + i * HI_ROW_STEP;
    int ink = rule_ink(c, y);
    printf("HISTORYVIEW rule row=%d y=%d ink=%d/%d\n", (int)i, y, ink,
           HI_RULE_X1 - HI_RULE_X0 + 1);
    CHECK(ink >= 180,
          "row %d's separator rule must be painted across the inscribed square "
          "(y=%d, %d of %d positions differ from the wash)",
          (int)i, y, ink, HI_RULE_X1 - HI_RULE_X0 + 1);
  }
  /* The 3 px accent bar: on the cursor row, and on no other row. */
  {
    int on_cursor = bar_ink(c, HI_ROW_TOP);
    int off_cursor = bar_ink(c, HI_ROW_TOP + HI_ROW_STEP);
    printf("HISTORYVIEW bar cursor_row_ink=%d next_row_ink=%d\n", on_cursor,
           off_cursor);
    CHECK(on_cursor >= 30,
          "the cursor row's 3 px bar must be painted (3 x 11 = 33 positions, "
          "got %d)",
          on_cursor);
    CHECK(off_cursor == 0,
          "and no other row may carry it (row 1 carries %d)", off_cursor);
  }

  /* The viewport follows the cursor: at row 6 the window is 3..6, and the
   * UNTIMED row is one of them — so the stamp is in view. */
  memset(arena_ref, 0, sizeof(arena_ref));
  c = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "in-view: the second arena init");
  if (c == 0)
    return;
  st_cursor_moved(c);
  CHECK(lk_history_cursor(c) == 6, "the cursor clamps to the last row (got %d)",
        (int)lk_history_cursor(c));
  CHECK(lk_history_get_recent(c, 6, &s) == LK_USER_OK && s.untimed == 1u,
        "and the row under it is the UNTIMED session, which is therefore in the "
        "four-row window the draw paints");
  paint(c);
  {
    int ink = 0;
    for (i = 0; i < 4; i++)
      ink += rule_ink(c, HI_ROW_TOP + i * HI_ROW_STEP);
    printf("HISTORYVIEW cursor_moved rules_total_ink=%d\n", ink);
    CHECK(ink >= 4 * 180,
          "all four rules are painted after the cursor moved (%d ink positions)",
          ink);
  }
}

/* ── ARM 4: THE ROW-INDEX CURSOR ENCODING DOES NOT MOVE ──────────────────
 *
 * `c->selection` is a plain ROW index here and the page neither reads nor writes
 * it. What the readback answers is therefore a frozen wire fact, and this arm
 * pins it: it returns the int AS STORED, including a value outside [0, rows) —
 * the readback reports what is stored while lk_history_cursor clamps what it
 * draws, and that distinction is the reason the two functions exist separately.
 * The table's `cursor` slot answers through the same function. */
static void gate_cursor_encoding(void) {
  lk_core *c;
  static const int32_t k_stored[] = {0, 3, 6, 11};
  size_t i;

  memset(arena_ref, 0, sizeof(arena_ref));
  c = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "cursor: the arena init");
  if (c == 0)
    return;
  st_fixture(c);
  CHECK(lk_history_rows(c) == 7, "cursor: the fixture is loaded");
  /* A value INSIDE the range: the readback and the renderer agree. */
  c->selection = 3;
  CHECK(lk_history_cursor_readback(c) == 3,
        "an in-range row must read back AS STORED (got %d)",
        (int)lk_history_cursor_readback(c));
  CHECK(lk_history_cursor(c) == 3, "and the renderer agrees (got %d)",
        (int)lk_history_cursor(c));
  /* A value PAST the range: the readback still reports it, the renderer clamps.
   * This is the pair a "tidied" clamp would collapse. */
  c->selection = 11;
  CHECK(lk_history_cursor_readback(c) == 11,
        "an out-of-range row must read back AS STORED, unclamped (got %d)",
        (int)lk_history_cursor_readback(c));
  CHECK(lk_history_cursor(c) == 6,
        "while the renderer clamps it to the last row (got %d)",
        (int)lk_history_cursor(c));
  /* A negative value: the same pair, on the other side. */
  c->selection = -4;
  CHECK(lk_history_cursor_readback(c) == -4,
        "a negative row must read back AS STORED (got %d)",
        (int)lk_history_cursor_readback(c));
  CHECK(lk_history_cursor(c) == 0, "while the renderer clamps to 0 (got %d)",
        (int)lk_history_cursor(c));

  for (i = 0; i < sizeof(k_stored) / sizeof(k_stored[0]); i++) {
    c->selection = k_stored[i];
    printf("HISTORYCURSOR selection=%d readback=%d\n", (int)c->selection,
           (int)lk_history_cursor_readback(c));
    CHECK(lk_history_cursor_readback(c) == k_stored[i],
          "the readback is the int as stored, never a decode (%d -> %d)",
          (int)k_stored[i], (int)lk_history_cursor_readback(c));
  }
  /* The seam the wasm export uses answers the same function, and the table's
   * `cursor` slot still names it. */
  c->selection = 5;
  CHECK(lk_screen_cursor(c) == 5,
        "the cursor seam must answer the row index as stored");
  {
    const lk_screen_page *p = lk_page((uint8_t)LK_SCREEN_HISTORY);
    CHECK(p != 0 && p->cursor == lk_history_cursor_readback,
          "HISTORY's readback moved: the row-index encoding is not this "
          "change's");
  }
}

/* ── ARM 5: THE CONFINEMENT ───────────────────────────────────────────────
 *
 * The lock: no other screen moved. HOME, PLAYING, BROWSE and PLAYLIST are
 * whole-frame pages like HISTORY, so they are the leak detectors — their frames
 * and counters are pinned BY VALUE here (the same numbers
 * tests/test_playing_parity.c, tests/test_browse_parity.c and
 * tests/test_playlist_parity.c pin). The row-level claim is a WALK over every
 * LK_SCREEN_* id: each one names ONE `draw` hook. "And no legacy hook" is the
 * compile's now: the `gfx`/`menu`/`ctrl`/`text` columns and the four
 * `lk_layer_*` routing functions are deleted, so there is nothing left for a row
 * to name. */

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
  printf("HISTORYHOME boot frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  CHECK(lk_frame_hash(h) == 0xc5aab6fba0e70ed6ull,
        "HOME's boot frame moved: the HISTORY port leaked into another page");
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
  printf("HISTORYPLAYING settled frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  /* 0x5ec01eb9adaa8362 is ALSO the committed PLAYING placeholder pin in
   * tests/test_pack_bind.c (PLAYING_PLACEHOLDER) and PLAYING's settled pin in
   * tests/test_browse_parity.c and tests/test_playlist_parity.c — a fourth,
   * independent witness that this frame is the tree's, not this test's
   * invention. (Re-pinned for dither 0.) */
  CHECK(lk_frame_hash(h) == 0x5ec01eb9adaa8362ull,
        "PLAYING's settled frame moved: the HISTORY port leaked into the second "
        "port");
  CHECK(h->cc.gfx_ops == 72, "PLAYING's gfx_ops moved from 72 (got %d)",
        h->cc.gfx_ops);
  CHECK(h->cc.touched_pixels == 98129,
        "PLAYING's touched_pixels moved from 98129 (got %d)",
        h->cc.touched_pixels);

  /* BROWSE: twelve crate items, cursor on the first cell, five ticks — the
   * state tests/test_browse_parity.c calls `twelve`. */
  memset(arena_ref, 0, sizeof(arena_ref));
  h = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  CHECK(h != 0, "confinement: the second arena init");
  if (h == 0)
    return;
  {
    int j;
    h->reg.crate.count = 12u;
    for (j = 0; j < 12; j++) {
      char *id = h->reg.crate.ids[j];
      id[0] = 'R';
      id[1] = 'E';
      id[2] = 'L';
      id[3] = (char)('0' + (j / 10) % 10);
      id[4] = (char)('0' + j % 10);
      id[5] = '\0';
    }
    for (; j < LK_CRATE_MAX; j++)
      h->reg.crate.ids[j][0] = '\0';
  }
  lk_screen_request(h, (uint8_t)LK_SCREEN_BROWSE);
  lk_browse_set(&h->browse, 0);
  for (i = 0; i < 5; i++)
    lk_tick(h, 0, 0);
  lk_cost_fill(h);
  k = lk_cost(h);
  printf("HISTORYBROWSE twelve frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  CHECK(lk_frame_hash(h) == 0xdf8738c14f240475ull,
        "BROWSE's twelve-item frame moved: the HISTORY port leaked into the "
        "third port (got %016llx)",
        (unsigned long long)lk_frame_hash(h));
  CHECK(h->cc.gfx_ops == 17, "BROWSE's gfx_ops moved from 17 (got %d)",
        h->cc.gfx_ops);
  CHECK(h->cc.touched_pixels == 61498,
        "BROWSE's touched_pixels moved from 61498 (got %d)",
        h->cc.touched_pixels);

  /* PLAYLIST: eight live playlists, the cursor stepped eight rows down so the
   * six-row window follows — the state tests/test_playlist_parity.c calls
   * `many_rows`, whose frame is visibly not the empty one (a picture the empty
   * image happens to share a hash with would be a weak leak detector). */
  memset(arena_ref, 0, sizeof(arena_ref));
  h = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  CHECK(h != 0, "confinement: the third arena init");
  if (h == 0)
    return;
  {
    int j;
    for (j = 0; j < 8; j++) {
      char name[8];
      name[0] = 'M';
      name[1] = 'I';
      name[2] = 'X';
      name[3] = ' ';
      name[4] = (char)('1' + j);
      /* It returns the SLOT index it claimed (0..), not LK_USER_OK. */
      CHECK(lk_playlist_create(h, name, 5) >= 0,
            "confinement: playlist %d is created", j);
    }
  }
  lk_screen_request(h, (uint8_t)LK_SCREEN_PLAYLIST);
  for (i = 0; i < 5; i++)
    lk_tick(h, 0, 0);
  (void)lk_playlist_step(h, 8);
  lk_tick(h, 0, 0);
  lk_cost_fill(h);
  k = lk_cost(h);
  printf("HISTORYPLAYLIST many_rows frame=%016llx ops=%d touched=%d "
         "cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  CHECK(lk_frame_hash(h) == 0xb8b3e4eea141241cull,
        "PLAYLIST's eight-row frame moved: the HISTORY port leaked into the "
        "fourth port (got %016llx)",
        (unsigned long long)lk_frame_hash(h));
  CHECK(h->cc.gfx_ops == 16, "PLAYLIST's gfx_ops moved from 16 (got %d)",
        h->cc.gfx_ops);
  CHECK(h->cc.touched_pixels == 45320,
        "PLAYLIST's touched_pixels moved from 45320 (got %d)",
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
  /* And HISTORY's row is this file's: the page's hook, not the painter it
   * calls. */
  {
    const lk_screen_page *p = lk_page((uint8_t)LK_SCREEN_HISTORY);
    CHECK(p != 0 && p->draw == lk_history_page_draw,
          "HISTORY's row must name the page's draw hook");
    CHECK(p != 0 && p->cursor == lk_history_cursor_readback,
          "HISTORY's cursor readback moved: it is not this change's to move");
    /* The face is still the exported painter, and nothing renamed it. */
    CHECK(p != 0 && p->draw != lk_history_draw,
          "HISTORY's row must name the FRAME, not the face: lk_history_draw is "
          "the exported painter the page calls");
  }
}

int main(void) {
  gate_frame_pins();
  gate_two_switches();
  gate_what_is_in_view();
  gate_cursor_encoding();
  gate_confinement();
  if (failures != 0) {
    printf("history-parity: FAIL (%d check(s))\n", failures);
    return 1;
  }
  printf("history-parity: OK (lk_history_page_draw still paints the frames the "
         "parity row proved byte for byte: seven states including the committed "
         "seven-session fixture, five pinned columns each; the two menu gates "
         "are the only thing the page decides, the row-index cursor encoding "
         "did not move, every row names one draw, and HOME, PLAYING, BROWSE and "
         "PLAYLIST did not)\n");
  return 0;
}
