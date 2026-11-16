/* test_playlist_parity.c — PLAYLIST's FRAME PINS: the numbers the parity row
 * proved, asserted against the shipped draw() from now on.
 *
 * WHY THIS FILE EXISTS. PLAYLIST's row in src/screens/table.h moved from the
 * legacy passes (`menu: lk_playlist_draw`, sequenced by src/draw.c lk_draw) to
 * ONE `draw` hook, src/screens/playlist/page.c lk_playlist_page_draw, and NOT
 * ONE EMISSION CHANGED SUBSTRATE: the list is still the exported painter
 * lk_playlist_draw in src/screens_playlist.c, called and not rewritten (its
 * title, its labels, its counts, its 3 px c_line cursor bar — every one of them
 * byte-identical), and the chrome around it is the layout's wash, cover site,
 * scrim and status band. The claim was absolute (the FRAME DID NOT MOVE) and it
 * was proved the only way a pixel claim can be: BOTH sequences over the SAME
 * model, diffed pixel by pixel.
 *
 * THAT REASON IS DEAD, and this file says so rather than pretending otherwise.
 * `leafos.screens-last-legacy-pass` deleted the four `lk_layer_*` routing
 * functions, the `gfx`/`menu`/`ctrl`/`text` columns and the `face` field of
 * lk_screen_page, so there is no legacy sequence left to diff against. What the
 * parity row leaves behind is a FRAME PIN: for every PLAYLIST state, the
 * numbers the two sequences were MEASURED to agree on before the deletion —
 *
 *   frame     the RGB222 panel hash (lk_frame_hash over the fb)
 *   work      an FNV-1a digest of the whole RGB888 work buffer (finer than the
 *             panel: a difference the dithered quantiser swallows is visible
 *             here)
 *   ops       gfx_ops / touched_pixels / cycles_est for the same frame
 *
 * — and asserts that today's lk_playlist_page_draw still produces them. A red
 * means the picture, the op count or the cost moved. The constants are history,
 * not a baseline: they were captured from the tree BEFORE the deletion with zero
 * differing positions in every state, so this row cannot be re-baselined into
 * agreeing with itself.
 *
 * THE STATES, unchanged from the parity row: an empty image, one row, more rows
 * than the six-row window, the EDIT pane open on its first row, the EDIT pane
 * open on its LAST row of the LAST playlist, a refused delete, a refusal through
 * the screen's own tap, the menu layer hidden, the polar-menu switch off — plus
 * a touched frame, so the SCRIM is exercised at a non-zero alpha. They are built
 * from the model's own verbs (lk_screen_request, lk_playlist_create/_append/
 * _step/_tap, lk_menu_polar_set, lk_tick), never by writing pixels.
 *
 * THE REFUSAL ARM (arm 3) survives intact, and it is stronger than a parity
 * comparison: a refusal writes NOTHING, so the frame a refused core paints must
 * equal its pre-refusal twin's — and that twin is now built by the SAME shipped
 * painter, which makes the arm a statement about the model rather than about a
 * port. Both halves are checked: the model's own refused DELETE (one position
 * past the end, src/user.c) and the refusal the SCREEN's verb reaches (a tap on
 * LIKED, LK_USER_ERR_NOMAP, src/screens_playlist.c tap_list).
 *
 * ARM 2 still measures the two gates (with either switch off the page paints
 * exactly the chrome it owes every screen and nothing else, against a hand-built
 * chrome-only reference). ARM 4 pins the PACKED CURSOR ENCODING on both sides of
 * LK_PLAYLIST_EDIT_BASE: `lk_playlist_cursor_readback` still answers the int as
 * stored, never a decode. ARM 5 is the confinement: HOME's, PLAYING's and
 * BROWSE's frames are pinned BY VALUE as leak detectors and every LK_SCREEN_* id
 * is walked to confirm it names a `draw` hook — the legacy half of that claim is
 * the compile's now, because the columns are gone.
 *
 * WHAT IS *NOT* PROVED HERE, stated rather than implied: the 3 px SELECTION
 * cursor bar is still `c_line` on the canvas — the wire's only line verb (`line`,
 * op 5) carries a frozen RGB565 word and no alpha, which is the PLAYING-divider
 * argument and its teeth arm measures the drift (tests/test_playing_parity.c
 * arm 3). The row names, the counts and the entry handles are
 * `lk_text_draw_styled`, the MSDF façade. All of them are inside
 * lk_playlist_draw, which this change does not touch.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_color.h" /* c_dirty_reset, c_quantize_frame, lk_color_quant_px */
#include "leafos_browse.h"   /* lk_browse_set: the BROWSE confinement frame */
#include "leafos_core.h"     /* lk_core, lk_init, lk_frame_hash, lk_cost */
#include "leafos_sketch.h"   /* lk_sketch_flush: the segment lk_draw closes */
#include "leafos_user.h"     /* lk_playlist_create/append/remove, LK_USER_* */
#include "screens/layout.h"  /* the chrome verbs both sequences call */
#include "screens/table.h"   /* lk_page + lk_playlist_page_draw's declaration */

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

static uint8_t arena_old[LK_CORE_ARENA_BYTES];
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
  lk_playlist_page_draw(c);
  (void)lk_sketch_flush(c);
}

/* ── THE STATES ───────────────────────────────────────────────────────────
 *
 * One function per picture PLAYLIST can be. They are built from the model's own
 * verbs (lk_screen_request, lk_playlist_create/_append/_step/_tap,
 * lk_menu_polar_set, lk_tick), never by writing pixels or a selection field, so
 * the two painters see the same core state by construction. The one exception is
 * `st_delete_refused`'s twin: it exists precisely so a frame can be compared
 * with and without the refused verb.
 *
 * Every state goes through the screen first and then ticks, so the status band's
 * clock and the refusal line are the tick's answer on both cores rather than a
 * coincidence of construction order. */
static void go(lk_core *c) {
  int i;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYLIST);
  for (i = 0; i < 5; i++)
    lk_tick(c, 0, 0);
}

/* `n` live playlists named MIX 1..n, lowest slot first (the model's own claim
 * order). The name is the model's own 16-byte field and its length is explicit —
 * no strlen in a firmware test either. */
static void make_playlists(lk_core *c, int n) {
  int i;
  for (i = 0; i < n; i++) {
    char name[8];
    int32_t len = 0;
    int32_t v = i + 1;
    char digits[4];
    int32_t k = 0;
    name[len++] = 'M';
    name[len++] = 'I';
    name[len++] = 'X';
    name[len++] = ' ';
    while (v > 0 && k < (int32_t)sizeof(digits)) {
      digits[k++] = (char)('0' + (v % 10));
      v /= 10;
    }
    while (k > 0)
      name[len++] = digits[--k];
    (void)lk_playlist_create(c, name, (uint32_t)len);
  }
}

/* `n` entries through the model's own append: release ids and track numbers are
 * the catalog's vocabulary, so the EDIT pane's identity handles are real bytes. */
static void fill_entries(lk_core *c, int32_t slot, int n) {
  int i;
  for (i = 0; i < n; i++)
    (void)lk_playlist_append(c, slot, 40u + (uint32_t)i, (uint16_t)(i + 1));
}

/* The empty image: two rows, LIKED and NEW, and no accent but the first. */
static void st_empty(lk_core *c) { go(c); }

static void st_one_row(lk_core *c) {
  make_playlists(c, 1);
  go(c);
}

/* More rows than the six-row window, with the cursor stepped eight rows down so
 * the viewport FOLLOWS (lk_playlist_draw's `first = cursor - 5`): the top
 * visible row is no longer row 0 and the accent bar is on a scrolled row. */
static void st_many_rows(lk_core *c) {
  make_playlists(c, 8); /* rows = LIKED + 8 + NEW = 10 */
  go(c);
  (void)lk_playlist_step(c, 8);
  lk_tick(c, 0, 0);
}

/* The EDIT pane open on its FIRST row (the first entry), slot 0. */
static void st_edit_first(lk_core *c) {
  make_playlists(c, 3);
  fill_entries(c, 0, 4);
  c->selection = (0 + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE; /* slot 0, cursor 0 */
  go(c);
}

/* The EDIT pane open on the LAST playlist (slot 7) and on its LAST row (CLOSE),
 * so the pane's window follows the cursor as well as the list's. */
static void st_edit_last(lk_core *c) {
  int32_t last;
  make_playlists(c, 8);
  fill_entries(c, 7, 5);
  c->selection = (7 + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE; /* slot 7, cursor 0 */
  go(c);
  last = lk_playlist_edit_rows(c) - 1; /* 5 entries + PLAY + ADD + CLOSE = 8 -> 7 */
  (void)lk_playlist_step(c, last);
  lk_tick(c, 0, 0);
}

/* THE REFUSED DELETE, PRE-REFUSAL HALF. A live playlist with three entries, the
 * EDIT pane open and the cursor on the last entry — the state a delete would be
 * asked for. `st_delete_refused` is this plus the refused verb, so the two frames
 * are the "before" and "after" of a refusal that must write nothing. */
static void st_delete_base(lk_core *c) {
  make_playlists(c, 2);
  fill_entries(c, 0, 3);
  c->selection = (0 + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE + 2; /* entry row 2 */
  go(c);
}

static void st_delete_refused(lk_core *c) {
  st_delete_base(c);
  /* The delete this pane would run, one position past the end: the model's own
   * refusal (LK_USER_ERR_RANGE), which returns before it touches a byte
   * (src/user.c:698-699). */
  (void)lk_playlist_remove(c, 0, 3);
}

/* The refusal the SCREEN's own verb reaches: a tap on LIKED in the LIST pane is
 * LK_USER_ERR_NOMAP and writes nothing (src/screens_playlist.c tap_list). */
static void st_tap_base(lk_core *c) {
  make_playlists(c, 2);
  go(c);
}

static void st_tap_refused(lk_core *c) {
  st_tap_base(c);
  (void)lk_playlist_tap(c, (int32_t)LK_PLAYLIST_ROW_LIKED);
}

static void st_layers_off(lk_core *c) {
  make_playlists(c, 2);
  go(c);
  c->reg.layers[2].visible = 0;
  lk_tick(c, 0, 0);
}

static void st_menu_off(lk_core *c) {
  make_playlists(c, 2);
  go(c);
  lk_menu_polar_set(c, 0);
  lk_tick(c, 0, 0);
}

/* A touched frame: the scrim paints at a non-zero alpha, so the verb between the
 * face and the band is compared as paint and not as a no-op. The stamp is the
 * shipped one (touch at tick + 1, so age 0 on the frame drawn at `tick`). */
static void st_scrim(lk_core *c) {
  make_playlists(c, 3);
  fill_entries(c, 1, 2);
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
 * arms 2 and 3 compare two live frames, so this stays. */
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
 * One row per PLAYLIST state, holding the numbers the pre-deletion parity run
 * MEASURED (the legacy sequence and lk_playlist_page_draw agreed on every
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
    {"empty", st_empty, 0x96ed166b25fb802full, 0x9d3f95345a9e35ebull, 16, 45297, 277222},
    {"one_row", st_one_row, 0x96ed166b25fb802full, 0x9d3f95345a9e35ebull, 16, 45297, 277222},
    {"many_rows", st_many_rows, 0xc783bd0667e09bd0ull, 0x22b8e96385569ce4ull, 16, 45320,
     277360},
    {"edit_first", st_edit_first, 0x96ed166b25fb802full, 0x9d3f95345a9e35ebull, 16, 45297,
     277222},
    {"edit_last", st_edit_last, 0xc783bd0667e09bd0ull, 0x22b8e96385569ce4ull, 16, 45320, 277360},
    {"delete_refused", st_delete_refused, 0x422accf732485fd0ull, 0x2bd6d44c91b658e4ull, 16,
     45320, 277360},
    {"tap_refused", st_tap_refused, 0x96ed166b25fb802full, 0x9d3f95345a9e35ebull, 16, 45297,
     277222},
    {"layers_off", st_layers_off, 0x1575bfa9ad6e1f75ull, 0x697af58a67909c7dull, 5, 45287,
     276172},
    {"menu_off", st_menu_off, 0x1575bfa9ad6e1f75ull, 0x697af58a67909c7dull, 5, 45287, 276172},
    {"scrim", st_scrim, 0x96ed166b25fb802full, 0x9d3f95345a9e35ebull, 17, 69610, 423190},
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

    printf("PLAYLISTPIN %-14s frame=%016llx work=%016llx ops=%d touched=%d "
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
 * lk_layer_menu refused twice before it called the list (layers[2].visible, then
 * menu_polar). The page kept both, in that order, and this arm pins what "off"
 * means: the frame is EXACTLY the chrome the page still owes every screen —
 * wash, scrim, band — on both switches and on both sequences. If the page ever
 * drew the list unconditionally, or skipped a chrome verb when the face was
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
  printf("PLAYLISTGATE %-12s face_off_work_diff=%d panel_diff=%d ops=%d/%d "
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

/* ── ARM 3: A REFUSAL WRITES NOTHING, MEASURED AS A FRAME EQUALITY ───────
 *
 * The invariant (leafos_core.h:1072-1075, tests/test_screens_lists.c
 * `refusal-writes-nothing`): a refused verb leaves the model exactly where it
 * was. This arm turns that into a pixel claim — the core that ran the refused
 * verb paints the frame its pre-refusal twin paints — and checks the returned
 * status and the cursor on the way, because a frame that agreed while the status
 * said OK would be agreeing for the wrong reason.
 *
 * BOTH HBITS ARE CHECKED: the model's own refused DELETE (one position past the
 * end) and the refusal the SCREEN's verb reaches (a tap on LIKED, NOMAP). */
static void one_refusal(const char *name, void (*base)(lk_core *),
                        int32_t (*then)(lk_core *)) {
  lk_core *before;
  lk_core *after;
  struct framecmp d;
  int32_t sel_before;
  int32_t rc;

  memset(arena_old, 0, sizeof(arena_old));
  memset(arena_new, 0, sizeof(arena_new));
  before = lk_init(arena_old, sizeof(arena_old), &LK_PROFILE_KIN_BASE);
  after = lk_init(arena_new, sizeof(arena_new), &LK_PROFILE_KIN_BASE);
  CHECK(before != 0 && after != 0, "%s: both arenas init", name);
  if (before == 0 || after == 0)
    return;
  base(before);
  base(after);
  sel_before = (int32_t)after->selection;
  /* The refused verb, on the AFTER core only, so `before` is the pre-refusal
   * frame this one must equal. */
  rc = then(after);
  CHECK(rc != LK_USER_OK, "%s: the verb must REFUSE (got %d)", name, (int)rc);
  CHECK((int32_t)after->selection == sel_before,
        "%s: the refusal moved the cursor %d -> %d", name, (int)sel_before,
        (int)after->selection);
  CHECK(lk_playlist_cursor(after) == lk_playlist_cursor(before),
        "%s: the refusal moved the pane's cursor row", name);

  paint(before);
  paint(after);
  frame_cmp(before, after, &d);
  printf("PLAYLISTREFUSAL %-14s work_diff=%d panel_diff=%d ops=%d/%d "
         "touched=%d/%d frame=%016llx/%016llx\n",
         name, d.work_diff, d.panel_diff, before->cc.gfx_ops, after->cc.gfx_ops,
         before->cc.touched_pixels, after->cc.touched_pixels,
         (unsigned long long)lk_frame_hash(before),
         (unsigned long long)lk_frame_hash(after));
  CHECK(d.work_diff == 0,
        "%s: a refusal must write nothing, so the frame must equal the "
        "pre-refusal frame — %d work-buffer position(s) differ",
        name, d.work_diff);
  CHECK(d.panel_diff == 0, "%s: %d RGB222 panel byte(s) differ", name,
        d.panel_diff);
  CHECK(before->cc.gfx_ops == after->cc.gfx_ops,
        "%s: gfx_ops moved %d -> %d on a refusal", name, before->cc.gfx_ops,
        after->cc.gfx_ops);
  CHECK(before->cc.touched_pixels == after->cc.touched_pixels,
        "%s: touched_pixels moved %d -> %d on a refusal", name,
        before->cc.touched_pixels, after->cc.touched_pixels);
}

/* The status of the refused verb, returned so a silent success cannot pass as a
 * refusal (one_refusal checks it is not LK_USER_OK). */
static int32_t tap_liked(lk_core *c) {
  int32_t rc = lk_playlist_tap(c, (int32_t)LK_PLAYLIST_ROW_LIKED);
  CHECK(rc == LK_USER_ERR_NOMAP,
        "a tap on LIKED must refuse NOMAP (got %d)", (int)rc);
  return rc;
}

static int32_t remove_past_end(lk_core *c) {
  int32_t len = lk_playlist_len(c, 0);
  int32_t rc = lk_playlist_remove(c, 0, (uint16_t)len);
  CHECK(len == 3, "the refused delete runs against a three-entry playlist "
                  "(got %d)",
        (int)len);
  CHECK(rc == LK_USER_ERR_RANGE,
        "a delete one position past the end must refuse RANGE (got %d)",
        (int)rc);
  CHECK(lk_playlist_len(c, 0) == 3,
        "and leave the playlist at three entries (got %d)",
        (int)lk_playlist_len(c, 0));
  return rc;
}

static void gate_refusals(void) {
  one_refusal("delete_refused", st_delete_base, remove_past_end);
  one_refusal("tap_refused", st_tap_base, tap_liked);
}

/* ── ARM 4: THE PACKED CURSOR ENCODING DOES NOT MOVE ─────────────────────
 *
 * `c->selection` carries two panes in one int and the page neither reads nor
 * writes it. What the readback answers is therefore a frozen wire fact, and this
 * arm pins it on both sides of the boundary: below LK_PLAYLIST_EDIT_BASE the
 * value IS the LIST row, at or above it the value IS the packed slot/row word,
 * and the table's `cursor` slot answers through the same function. */
static void gate_cursor_encoding(void) {
  lk_core *c;
  static const int32_t k_list_rows[] = {0, 1, 5};
  static const int32_t k_packed[] = {LK_PLAYLIST_EDIT_BASE,
                                     LK_PLAYLIST_EDIT_BASE + 3,
                                     7 * LK_PLAYLIST_EDIT_BASE + 42};
  size_t i;

  memset(arena_ref, 0, sizeof(arena_ref));
  c = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "cursor: the arena init");
  if (c == 0)
    return;
  make_playlists(c, 8);
  /* Enough entries in the two slots the packed values name that the pane's
   * CLAMP is not what the assertion would be measuring: slot 0 for the 256 and
   * 259 cases, slot 6 for the 7 * 256 + 42 one. */
  fill_entries(c, 0, 8);
  fill_entries(c, 6, 50);
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYLIST);
  lk_tick(c, 0, 0);

  for (i = 0; i < sizeof(k_list_rows) / sizeof(k_list_rows[0]); i++) {
    c->selection = k_list_rows[i];
    printf("PLAYLISTCURSOR list  selection=%d readback=%d row=%d\n",
           (int)c->selection, (int)lk_playlist_cursor_readback(c),
           (int)lk_playlist_cursor(c));
    CHECK(lk_playlist_cursor_readback(c) == k_list_rows[i],
          "a LIST selection must read back AS STORED (%d -> %d)",
          (int)k_list_rows[i], (int)lk_playlist_cursor_readback(c));
    CHECK(lk_playlist_cursor_readback(c) == c->selection,
          "the readback is the int as stored, never a decode (%d -> %d)",
          (int)c->selection, (int)lk_playlist_cursor_readback(c));
  }
  for (i = 0; i < sizeof(k_packed) / sizeof(k_packed[0]); i++) {
    c->selection = k_packed[i];
    printf("PLAYLISTCURSOR edit  selection=%d readback=%d slot=%d cursor=%d\n",
           (int)c->selection, (int)lk_playlist_cursor_readback(c),
           (int)lk_playlist_open_slot(c), (int)lk_playlist_cursor(c));
    CHECK(lk_playlist_cursor_readback(c) == k_packed[i],
          "a packed EDIT selection must read back AS STORED (%d -> %d)",
          (int)k_packed[i], (int)lk_playlist_cursor_readback(c));
    CHECK(lk_playlist_open_slot(c) == k_packed[i] / LK_PLAYLIST_EDIT_BASE - 1,
          "and decode to slot = selection / 256 - 1 (%d -> %d)",
          (int)k_packed[i], (int)lk_playlist_open_slot(c));
    CHECK(lk_playlist_cursor(c) == k_packed[i] % LK_PLAYLIST_EDIT_BASE,
          "and cursor = selection %% 256 (%d -> %d)", (int)k_packed[i],
          (int)lk_playlist_cursor(c));
  }
  /* The seam the wasm export uses answers the same function, and the table's
   * `cursor` slot still names it. */
  c->selection = LK_PLAYLIST_EDIT_BASE + 2;
  CHECK(lk_screen_cursor(c) == c->selection,
        "the cursor seam must answer the packed int as stored");
  {
    const lk_screen_page *p = lk_page((uint8_t)LK_SCREEN_PLAYLIST);
    CHECK(p != 0 && p->cursor == lk_playlist_cursor_readback,
          "PLAYLIST's readback moved: the packed encoding is not this change's");
  }
}

/* ── ARM 5: THE CONFINEMENT ───────────────────────────────────────────────
 *
 * The lock: no other screen moved. HOME, PLAYING and BROWSE are whole-frame
 * pages like PLAYLIST, so they are the leak detectors — their frames and
 * counters are pinned BY VALUE here. The row-level claim is a WALK over every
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
  printf("PLAYLISTHOME boot frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  CHECK(lk_frame_hash(h) == 0xc5aab6fba0e70ed6ull,
        "HOME's boot frame moved: the PLAYLIST port leaked into another page");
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
  printf("PLAYLISTPLAYING settled frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  /* 0x5ec01eb9adaa8362 is ALSO the committed PLAYING placeholder pin in
   * tests/test_pack_bind.c (PLAYING_PLACEHOLDER) and PLAYING's settled pin in
   * tests/test_browse_parity.c — a third, independent witness that this frame is
   * the tree's, not this test's invention. (Re-pinned for dither 0.) */
  CHECK(lk_frame_hash(h) == 0x5ec01eb9adaa8362ull,
        "PLAYING's settled frame moved: the PLAYLIST port leaked into the third "
        "port");
  CHECK(h->cc.gfx_ops == 72, "PLAYING's gfx_ops moved from 72 (got %d)",
        h->cc.gfx_ops);
  CHECK(h->cc.touched_pixels == 98129,
        "PLAYING's touched_pixels moved from 98129 (got %d)",
        h->cc.touched_pixels);

  /* BROWSE: twelve crate items, cursor on the first cell, five ticks — the
   * state tests/test_browse_parity.c calls `twelve`, so this pin and that row
   * describe the same picture. */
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
  printf("PLAYLISTBROWSE twelve frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  CHECK(lk_frame_hash(h) == 0xdf8738c14f240475ull,
        "BROWSE's twelve-item frame moved: the PLAYLIST port leaked into the "
        "third port (got %016llx)",
        (unsigned long long)lk_frame_hash(h));
  CHECK(h->cc.gfx_ops == 17, "BROWSE's gfx_ops moved from 17 (got %d)",
        h->cc.gfx_ops);
  CHECK(h->cc.touched_pixels == 61498,
        "BROWSE's touched_pixels moved from 61498 (got %d)",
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
  /* And PLAYLIST's row is this file's: the page's hook, not the painter it
   * calls. */
  {
    const lk_screen_page *p = lk_page((uint8_t)LK_SCREEN_PLAYLIST);
    CHECK(p != 0 && p->draw == lk_playlist_page_draw,
          "PLAYLIST's row must name the page's draw hook");
    CHECK(p != 0 && p->cursor == lk_playlist_cursor_readback,
          "PLAYLIST's cursor readback moved: it is not this change's to move");
    /* The face is still the exported painter, and nothing renamed it. */
    CHECK(p != 0 && p->draw != lk_playlist_draw,
          "PLAYLIST's row must name the FRAME, not the face: lk_playlist_draw "
          "is the exported painter the page calls");
  }
}

int main(void) {
  gate_frame_pins();
  gate_two_switches();
  gate_refusals();
  gate_cursor_encoding();
  gate_confinement();
  if (failures != 0) {
    printf("playlist-parity: FAIL (%d check(s))\n", failures);
    return 1;
  }
  printf("playlist-parity: OK (lk_playlist_page_draw still paints the frames "
         "the parity row proved byte for byte: ten states, five pinned columns "
         "each; a refusal paints the pre-refusal frame, the packed cursor "
         "encoding did not move, every row names one draw, and HOME, PLAYING "
         "and BROWSE did not)\n");
  return 0;
}
