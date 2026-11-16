/* test_playing_parity.c — PLAYING's FRAME PINS: the numbers the parity row
 * proved, asserted against the shipped draw() from now on.
 *
 * WHY THIS FILE EXISTS. PLAYING's row in src/screens/table.h moved from the
 * five legacy passes (`gfx` + `ctrl` + `text`, sequenced by src/draw.c lk_draw)
 * to ONE `draw` hook, src/screens/playing/page.c lk_playing_draw. Three of that
 * page's emissions changed substrate on the way — the panel rim from c_ring to
 * lk_stroke + lk_ring, the glyph bars and the LIKED pip from c_rect to lk_fill +
 * lk_box, and one whole face (the CD plate) from a canvas call to op 11 of the
 * wire — and the claim was that NOT ONE PIXEL MOVED. That claim was proved the
 * only way a pixel claim can be: BOTH painters over the SAME model, diffed
 * position by position.
 *
 * THAT REASON IS DEAD, and this file says so rather than pretending otherwise.
 * `leafos.screens-last-legacy-pass` deleted the reference painters
 * (lk_playing_gfx / lk_playing_ctrl / lk_playing_text), the four `lk_layer_*`
 * routing functions, the `gfx`/`menu`/`ctrl`/`text` columns and the `face` field
 * of lk_screen_page, so there is no second painter left to diff against. What
 * the parity row leaves behind is a FRAME PIN: for every PLAYING state, the
 * numbers the two painters were MEASURED to agree on before the deletion —
 *
 *   frame            the RGB222 panel hash (lk_frame_hash over the fb: the
 *                    bytes the panel would receive)
 *   gfx_ops          the draw calls the frame issued
 *   touched_pixels   the pixels the frame touched
 *   cycles_est       the shipped estimator's cost for the frame
 *   work             an FNV-1a digest of the whole RGB888 work buffer, which is
 *                    FINER than the panel: a difference the dithered RGB222
 *                    quantiser swallows is visible here
 *
 * — and asserts that today's lk_playing_draw still produces them. A red means
 * the picture, the op count or the cost moved.
 *
 * THE NUMBERS ARE HISTORY, NOT A BASELINE. They were captured from the tree
 * BEFORE the deletion, in every state, on both painters (zero differing
 * work-buffer positions and zero differing panel bytes in all nine states), so
 * this row cannot be re-baselined into agreeing with itself: re-pinning it is a
 * deliberate edit to a table of constants that were measured somewhere else.
 *
 * THE STATES are the ones the parity row ran, unchanged: at rest, paused, a
 * scrub with the CD plate armed, the same hold with the plate parked, a liked
 * record, each layer switch off, the menu switch off, and a bound cover. They
 * are built from the model's own verbs (lk_screen_request, lk_tick with an
 * event, lk_cd_apply_preset, lk_liked_toggle, the layer flags), never by writing
 * pixels, so the frame each one pins is the picture PLAYING really shows.
 *
 * THE CD FACE IS STILL ONE OP (arm 2). The plate is the only face in the
 * product whose every pixel is an EFFECT's arithmetic, and it moved from a
 * canvas call to op 11: the verb's eight arguments are the canvas call's eight
 * in the same order, the adapter emits the driver's state, and a PARKED face
 * draws and emits nothing. All three are measured against c_cd_disc directly.
 *
 * THE TEETH (arm 3). A pin that cannot fail proves nothing, so the one
 * migration this port REFUSED is still measured: the twelve divider lines drawn
 * through `lk_line` (op 5) instead of c_line. Op 5 is colour-bearing with a
 * frozen RGB565 payload and no alpha, so the SELECTION token (80,140,255) lands
 * as its round trip (82,142,255) — and this arm asserts that it does, channel by
 * channel, that every differing pixel is exactly that round trip, and that the
 * count is NOT zero. If a future wire gives `line` an 8-bit ink, this arm goes
 * red and the dividers can move; if the numbers move for any other reason, the
 * sentence in page.c is stale.
 *
 * THE CONFINEMENT (arm 4). No other screen may move with this one. HOME is
 * pinned here BY VALUE (0x1cc201b9395554f7, 18 ops, 120,177 touched, 726,682
 * cycles) as the leak detector, and the row-level claim is a WALK: every
 * LK_SCREEN_* id names a `draw` hook. The legacy passes have no column left to
 * name, which is why that half of the old walk is now the compile's job.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_color.h" /* c_clear, c_dirty_reset, c_cd_disc, lk_ccanvas */
#include "gyrfalcon_ops.h"   /* gfx_rgb565_from_rgba/to_rgba: the arm-3 prediction */
#include "cd.h"              /* LK_CD_CX/CY/SCRUB_R, lk_cd_draw, lk_cd_field */
#include "leafos_core.h"     /* lk_core, lk_init, LK_CORE_ARENA_BYTES */
#include "leafos_sketch.h"   /* lk_cd_disc, lk_line, lk_sketch_flush, lk_sketch_frame */
#include "leafos_user.h"     /* lk_record_current, lk_liked_toggle */
#include "radial.h"          /* LK_RADIAL_CX/CY/BEZEL_OUT */
#include "screens/layout.h"  /* the chrome verbs the page calls itself */
#include "screens/table.h"   /* lk_page + lk_playing_draw's declaration */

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
 * ONE call, because there is one painter left: the row's `draw` hook, in the
 * same bracket lk_draw wraps it in (dirty reset before, the one flush after),
 * so the cost columns describe the whole frame. */
static void paint(lk_core *c) {
  c_dirty_reset(&c->cc);
  lk_playing_draw(c);
  (void)lk_sketch_flush(c);
}

/* ── THE STATES ───────────────────────────────────────────────────────────
 *
 * One function per picture PLAYING can be. They are all built from the model's
 * own verbs (lk_screen_request, lk_tick with an event, lk_cd_apply_preset,
 * lk_liked_toggle, the layer flags), never by writing pixels, so the two
 * painters see the same core state by construction. */
static void st_rest(lk_core *c) {
  int i;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  for (i = 0; i < 40; i++)
    lk_tick(c, 0, 0);
}

static void st_paused(lk_core *c) {
  st_rest(c);
  c->playing = 0;
}

/* A long press on NEXT: the scrub window arms, the accent lands on the right
 * quadrant's glyph, and the CD plate replaces the cover in the centre. */
static void st_scrub_cd(lk_core *c) {
  lk_event hold;
  int i;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  lk_cd_apply_preset(c, LK_CD_HOVER, 128, 0x17, 42);
  for (i = 0; i < 5; i++)
    lk_tick(c, 0, 0);
  hold.type = (uint16_t)LK_EV_LONGPRESS;
  hold.a = 16384; /* the right quadrant, clock BAM */
  hold.b = 100;
  hold.c = 0;
  lk_tick(c, &hold, 1);
  for (i = 0; i < 10; i++)
    lk_tick(c, 0, 0);
}

/* The same hold with the plate PARKED, so the scrub's rim + hub + accent are
 * compared without the effect op on top of them. */
static void st_scrub_no_cd(lk_core *c) {
  lk_event hold;
  int i;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  for (i = 0; i < 5; i++)
    lk_tick(c, 0, 0);
  hold.type = (uint16_t)LK_EV_LONGPRESS;
  hold.a = 16384;
  hold.b = 100;
  hold.c = 0;
  lk_tick(c, &hold, 1);
  for (i = 0; i < 3; i++)
    lk_tick(c, 0, 0);
}

static void st_liked(lk_core *c) {
  int32_t rec;
  st_rest(c);
  rec = lk_record_current(c);
  if (rec >= 0)
    (void)lk_liked_toggle(c, rec);
}

static void st_no_face(lk_core *c) {
  st_rest(c);
  c->reg.layers[0].visible = 0;
}

static void st_no_rows(lk_core *c) {
  st_rest(c);
  c->reg.layers[1].visible = 0;
}

static void st_menu_off(lk_core *c) {
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  lk_menu_polar_set(c, 0);
  lk_tick(c, 0, 0);
}

static void st_cover(lk_core *c) {
  static uint8_t cover[LK_COLOR_W * LK_COLOR_H];
  int i;
  for (i = 0; i < (int)sizeof(cover); i++)
    cover[i] = (uint8_t)((i * 7) & 0xFF);
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  lk_cover_bind(c, cover, LK_COLOR_W, LK_COLOR_H);
  for (i = 0; i < 40; i++)
    lk_tick(c, 0, 0);
}

/* ── ARM 1: THE FRAME PINS ────────────────────────────────────────────────
 *
 * One row per PLAYING state, holding the numbers the pre-deletion parity run
 * MEASURED (the legacy painter and lk_playing_draw agreed on every work-buffer
 * position, every panel byte and every cost column, so there was one set of
 * numbers and not two):
 *
 *   frame     the RGB222 panel hash — lk_frame_hash over the fb, i.e. the bytes
 *             the panel would receive
 *   work      the FNV-1a digest of the whole RGB888 work buffer, which is the
 *             finer evidence: a difference the dithered quantiser swallows is
 *             visible here
 *   ops       gfx_ops, the draw calls the frame issued
 *   touched   touched_pixels
 *   cycles    cycles_est from the shipped estimator (lk_cost_fill)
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
    {"rest", st_rest, 0x444d03a30920cae5ull, 0x055e56aa69cc114bull, 72, 98129, 599254},
    {"paused", st_paused, 0x2d81acdc17e44202ull, 0x6aa59d2ec63b0496ull, 91, 98098, 600778},
    {"scrub_cd", st_scrub_cd, 0x00b5ec32b99b984cull, 0xbfacd7b30ff8f65full, 73, 101527,
     619732},
    {"scrub_no_cd", st_scrub_no_cd, 0x00b5ec32b99b984cull, 0xbfacd7b30ff8f65full, 73, 101527,
     619732},
    {"liked", st_liked, 0x444d03a30920cae5ull, 0x055e56aa69cc114bull, 72, 98129, 599254},
    {"no_face", st_no_face, 0x5ea456f83c8b074eull, 0x3dfdc2278540880aull, 4, 45262, 275932},
    {"no_rows", st_no_rows, 0x444d03a30920cae5ull, 0x055e56aa69cc114bull, 72, 98129, 599254},
    {"menu_off", st_menu_off, 0x444d03a30920cae5ull, 0x055e56aa69cc114bull, 72, 98129, 599254},
    /* RE-BASELINED 2026-11-16 for the medallion dither move: the snapshot is
     * now UNDITHERED RGB444 and the rotation walk quantises at the DESTINATION
     * pixel, so the one state with a bound cover — the one whose centre is the
     * art — moves, and nothing else here does.
     *   cover  frame 0x2295461f5987d458 -> 0xcac0aeeb7d110597
     *          work  0x4c015c5194374472 -> 0x85b370f2adef97a9
     * Ops, touched and cycles are UNCHANGED (24,383 / 98,080 / 2,786,950): the
     * walk paints the same lattice and only the quantise moved. Measured
     * against HEAD, this frame differs in 1,807 panel bytes and EVERY one is
     * inside the medallion circle (max radius 88, zero outside), which is the
     * walk's own clip. All five columns are still compared: the row keeps its
     * strength. */
    {"cover", st_cover, 0xcac0aeeb7d110597ull, 0x85b370f2adef97a9ull, 24383, 98080, 2786950},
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

    printf("PLAYINGPIN %-12s frame=%016llx work=%016llx ops=%d touched=%d "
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
    CHECK(ops == pin->ops, "%s: gfx_ops moved %d -> %d (the frame must not add "
                           "or drop a draw)",
          pin->name, pin->ops, ops);
    CHECK(touched == pin->touched, "%s: touched_pixels moved %d -> %d",
          pin->name, pin->touched, touched);
    CHECK(cycles == pin->cycles, "%s: cycles_est moved %d -> %d", pin->name,
          pin->cycles, cycles);
  }
}

/* ── ARM 2: THE CD FACE IS ONE OP ─────────────────────────────────────────
 *
 * The plate is the only face in the product whose every pixel is an EFFECT's
 * arithmetic, and it moved from a canvas call to op 11. Two claims, both
 * measured on the plate's own disc, in a cleared work plane:
 *
 *   2a  the VERB's eight arguments are the canvas call's eight, in the same
 *       order — `lk_cd_disc(cx,cy,r,phase,light,gain,flags,seed)` through the
 *       real executor against `c_cd_disc` called directly with those values.
 *       Each value is chosen distinctively so a transposition shows.
 *   2b  the ADAPTER emits the driver's state: `lk_cd_draw` (the shipped path,
 *       which reads morpho's state) against a direct call built from
 *       lk_cd_field's readback — the reader cd.h documents as the honest mirror
 *       of what the device is running.
 */
static void paint_cd_reference(lk_core *c, int32_t phase, int32_t light,
                               int32_t gain, int32_t flags, int32_t seed) {
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  c_cd_disc(&c->cc, LK_CD_CX, LK_CD_CY, LK_CD_SCRUB_R, (int)phase, (int)light,
            (int)gain, (int)flags, (int)seed);
}

static int disc_cmp(const lk_core *a, const lk_core *b) {
  int x, y;
  int n = 0;
  for (y = LK_CD_CY - LK_CD_SCRUB_R; y <= LK_CD_CY + LK_CD_SCRUB_R; y++) {
    for (x = LK_CD_CX - LK_CD_SCRUB_R; x <= LK_CD_CX + LK_CD_SCRUB_R; x++) {
      const uint8_t *pa = at(a->cc.work, x, y);
      const uint8_t *pb = at(b->cc.work, x, y);
      if (pa[0] != pb[0] || pa[1] != pb[1] || pa[2] != pb[2])
        n += 1;
    }
  }
  return n;
}

static void gate_cd_op(void) {
  /* Distinctive values: phase crosses the BAM16 half, light sits in another
   * quadrant, gain is not 128, flags is the documented packed word and seed is
   * not zero — a swap of any two of them paints a different disc. */
  const int32_t phase = 0x8000;
  const int32_t light = 0x2000;
  const int32_t gain = 200;
  const int32_t flags = 0x2B;
  const int32_t seed = 9;
  lk_core *a;
  lk_core *b;

  memset(arena_ref, 0, sizeof(arena_ref));
  memset(arena_new, 0, sizeof(arena_new));
  a = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  b = lk_init(arena_new, sizeof(arena_new), &LK_PROFILE_KIN_BASE);
  CHECK(a != 0 && b != 0, "cd: both arenas init");
  if (a == 0 || b == 0)
    return;

  /* 2a: the verb, in the documented order. */
  paint_cd_reference(a, phase, light, gain, flags, seed);
  c_dirty_reset(&b->cc);
  c_clear(&b->cc, (lk_rgba){0u, 0u, 0u, 255u});
  (void)lk_cd_disc(b, (int16_t)LK_CD_CX, (int16_t)LK_CD_CY,
                   (uint16_t)LK_CD_SCRUB_R, (uint16_t)phase, (uint16_t)light,
                   (uint8_t)gain, (uint8_t)flags, (uint8_t)seed);
  (void)lk_sketch_flush(b);
  {
    int n = disc_cmp(a, b);
    printf("PLAYINGCD verb phase=%d light=%d gain=%d flags=%d seed=%d "
           "differing=%d\n",
           (int)phase, (int)light, (int)gain, (int)flags, (int)seed, n);
    CHECK(n == 0,
          "cd_disc (op 11) must paint what c_cd_disc paints for the same eight "
          "arguments — %d pixel(s) of the plate differ",
          n);
  }

  /* 2b: the adapter, from the driver's own state. */
  lk_cd_reset(b);
  lk_cd_apply_preset(b, LK_CD_DRIFT, 190, 0x2A, 11);
  {
    int i;
    for (i = 0; i < 7; i++)
      lk_tick(b, 0, 0);
  }
  paint_cd_reference(a, lk_cd_field(b, 1), lk_cd_field(b, 3),
                     lk_cd_field(b, 4), lk_cd_field(b, 5), lk_cd_field(b, 6));
  c_dirty_reset(&b->cc);
  c_clear(&b->cc, (lk_rgba){0u, 0u, 0u, 255u});
  lk_cd_draw(b);
  {
    int n = disc_cmp(a, b);
    printf("PLAYINGCD adapter phase=%d light=%d gain=%d flags=%d seed=%d "
           "differing=%d\n",
           (int)lk_cd_field(b, 1), (int)lk_cd_field(b, 3),
           (int)lk_cd_field(b, 4), (int)lk_cd_field(b, 5),
           (int)lk_cd_field(b, 6), n);
    CHECK(n == 0,
          "lk_cd_draw must emit the driver's state as one op — %d pixel(s) of "
          "the plate differ",
          n);
  }

  /* 2c: a PARKED face draws nothing and emits nothing. Both sides are FRESH
   * cores, so "nothing was emitted" is a claim about this call and not about a
   * segment an earlier arm happened to leave closed. */
  {
    lk_core *ref;
    size_t len_before = 0;
    size_t len_after = 0;
    int n;
    memset(arena_old, 0, sizeof(arena_old));
    memset(arena_new, 0, sizeof(arena_new));
    ref = lk_init(arena_old, sizeof(arena_old), &LK_PROFILE_KIN_BASE);
    b = lk_init(arena_new, sizeof(arena_new), &LK_PROFILE_KIN_BASE);
    CHECK(ref != 0 && b != 0, "cd parked: both arenas init");
    if (ref != 0 && b != 0) {
      lk_cd_reset(b); /* the parked defaults: enabled 0 */
      c_dirty_reset(&ref->cc);
      c_clear(&ref->cc, (lk_rgba){0u, 0u, 0u, 255u});
      c_dirty_reset(&b->cc);
      c_clear(&b->cc, (lk_rgba){0u, 0u, 0u, 255u});
      /* lk_init draws a frame of its own, so "emitted nothing" is a claim
       * about THIS call: the closed segment is the same bytes before and after. */
      (void)lk_sketch_frame(b, &len_before);
      lk_cd_draw(b);
      (void)lk_sketch_frame(b, &len_after);
      n = disc_cmp(ref, b);
      printf("PLAYINGCD parked differing=%d closed=%zu->%zu ops=%d/%d\n", n,
             len_before, len_after, ref->cc.gfx_ops, b->cc.gfx_ops);
      CHECK(n == 0, "a parked CD face must paint nothing (%d differ)", n);
      CHECK(len_after == len_before,
            "a parked CD face must close no segment (%zu -> %zu bytes)",
            len_before, len_after);
      CHECK(b->cc.gfx_ops == ref->cc.gfx_ops,
            "a parked CD face must issue no draw call (%d vs %d)",
            b->cc.gfx_ops, ref->cc.gfx_ops);
    }
  }
}

/* ── ARM 3: THE TEETH — THE MIGRATION THIS PORT REFUSED ───────────────────
 *
 * The twelve dividers through `lk_line` (op 5) instead of c_line, on the same
 * core and the same coordinates. Every differing pixel must be the exact token
 * on the old side and its RGB565 round trip on the new side, the count must be
 * non-zero, and the panel must move too — because that is the sentence in
 * page.c that keeps those twelve lines on the canvas. */
static void gate_divider_teeth(void) {
  static const int8_t k_dir[4][2] = {{1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
  lk_core *a;
  lk_core *b;
  lk_rgba ink;
  lk_rgba trip;
  int q, w;
  int work_diff = 0;
  int panel_diff = 0;
  int unexplained = 0;

  memset(arena_ref, 0, sizeof(arena_ref));
  memset(arena_new, 0, sizeof(arena_new));
  a = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  b = lk_init(arena_new, sizeof(arena_new), &LK_PROFILE_KIN_BASE);
  CHECK(a != 0 && b != 0, "teeth: both arenas init");
  if (a == 0 || b == 0)
    return;

  ink.a = (uint8_t)LEAFOS_STYLE_ACCENT_ALPHA;
  ink.r = a->reg.tokens.ac_r;
  ink.g = a->reg.tokens.ac_g;
  ink.b = a->reg.tokens.ac_b;
  trip = gfx_rgb565_to_rgba(gfx_rgb565_from_rgba(ink));

  c_dirty_reset(&a->cc);
  c_clear(&a->cc, (lk_rgba){0u, 0u, 0u, 255u});
  c_dirty_reset(&b->cc);
  c_clear(&b->cc, (lk_rgba){0u, 0u, 0u, 255u});
  for (q = 0; q < 4; q++) {
    int dx = (int)k_dir[q][0];
    int dy = (int)k_dir[q][1];
    for (w = 0; w < 3; w++) {
      const int16_t x0 = (int16_t)(LK_RADIAL_CX + dx * 63 + w);
      const int16_t y0 = (int16_t)(LK_RADIAL_CY + dy * 63);
      const int16_t x1 = (int16_t)(LK_RADIAL_CX + dx * 83 + w);
      const int16_t y1 = (int16_t)(LK_RADIAL_CY + dy * 83);
      c_line(&a->cc, x0, y0, x1, y1, lk_cpaint_solid(ink));
      (void)lk_line(b, x0, y0, x1, y1, 1u, ink);
    }
  }
  (void)lk_sketch_flush(b);

  {
    int x, y;
    for (y = 0; y < LK_COLOR_H; y++) {
      for (x = 0; x < LK_COLOR_W; x++) {
        const uint8_t *pa = at(a->cc.work, x, y);
        const uint8_t *pb = at(b->cc.work, x, y);
        if (pa[0] == pb[0] && pa[1] == pb[1] && pa[2] == pb[2]) {
          if (lk_color_quant_px(pa[0], pa[1], pa[2], x, y, 1) !=
              lk_color_quant_px(pb[0], pb[1], pb[2], x, y, 1))
            panel_diff += 1;
          continue;
        }
        work_diff += 1;
        if (pa[0] != ink.r || pa[1] != ink.g || pa[2] != ink.b ||
            pb[0] != trip.r || pb[1] != trip.g || pb[2] != trip.b)
          unexplained += 1;
        if (lk_color_quant_px(pa[0], pa[1], pa[2], x, y, 1) !=
            lk_color_quant_px(pb[0], pb[1], pb[2], x, y, 1))
          panel_diff += 1;
      }
    }
  }

  printf("PLAYINGTEETH token=%02x%02x%02x roundtrip=%02x%02x%02x "
         "work_diff=%d panel_diff=%d unexplained=%d\n",
         ink.r, ink.g, ink.b, trip.r, trip.g, trip.b, work_diff, panel_diff,
         unexplained);
  CHECK(unexplained == 0,
        "the only difference a `line` migration may make is the token's RGB565 "
        "round trip — %d pixel(s) differ for another reason",
        unexplained);
  CHECK(work_diff > 0,
        "the divider drift has stopped happening (%d differing positions): the "
        "sentence in page.c that keeps the dividers on the canvas is stale, and "
        "they can move to the wire",
        work_diff);
  CHECK(panel_diff > 0,
        "the drift does not reach the panel (%d bytes): re-measure page.c's "
        "claim, which says it does",
        panel_diff);
}

/* ── ARM 4: THE CONFINEMENT ───────────────────────────────────────────────
 *
 * The lock: no other screen moved, and HOME must be exactly what it was. HOME
 * is a whole-frame page like PLAYING, so it is the leak detector, pinned here
 * BY VALUE. The row-level claim is a WALK over every LK_SCREEN_* id: each one
 * names ONE `draw` hook. The legacy passes have no column left to name — the
 * `gfx`/`menu`/`ctrl`/`text` fields of lk_screen_page and the four `lk_layer_*`
 * routing functions are deleted — so "and no legacy hook" is now the build's
 * job rather than this walk's, which is the state
 * `leafos.screens-last-legacy-pass` was supposed to leave. */
static void gate_confinement(void) {
  lk_core *h;
  const lk_cost *k;
  memset(arena_ref, 0, sizeof(arena_ref));
  h = lk_init(arena_ref, sizeof(arena_ref), &LK_PROFILE_KIN_BASE);
  CHECK(h != 0, "confinement: the arena init");
  if (h == 0)
    return;
  lk_tick(h, 0, 0); /* the boot frame: HOME, menu on, nothing bound */
  lk_cost_fill(h);
  k = lk_cost(h);
  printf("PLAYINGHOME frame=%016llx ops=%d touched=%d cycles=%d\n",
         (unsigned long long)lk_frame_hash(h), h->cc.gfx_ops,
         h->cc.touched_pixels, k != 0 ? k->cycles_est : -1);
  CHECK(lk_frame_hash(h) == 0xc5aab6fba0e70ed6ull,
        "HOME's frame moved: the PLAYING port leaked into another page");
  CHECK(h->cc.gfx_ops == 18, "HOME's gfx_ops moved from 18 (got %d)",
        h->cc.gfx_ops);
  CHECK(h->cc.touched_pixels == 120177,
        "HOME's touched_pixels moved from 120177 (got %d)",
        h->cc.touched_pixels);
  CHECK(k != 0 && k->cycles_est == 726682,
        "HOME's cycles_est moved from 726682 (got %d)",
        k != 0 ? k->cycles_est : -1);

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
  /* And PLAYING's row is this file's: the page's own hook, not a painter it
   * calls. */
  {
    const lk_screen_page *p = lk_page((uint8_t)LK_SCREEN_PLAYING);
    CHECK(p != 0 && p->draw == lk_playing_draw,
          "PLAYING's row must name the page's draw hook");
  }
}

int main(void) {
  gate_frame_pins();
  gate_cd_op();
  gate_divider_teeth();
  gate_confinement();
  if (failures != 0) {
    printf("playing-parity: FAIL (%d check(s))\n", failures);
    return 1;
  }
  printf("playing-parity: OK (lk_playing_draw still paints the frames the "
         "parity row proved byte for byte: nine states, five pinned columns "
         "each; the CD plate is one op, the divider drift is measured rather "
         "than assumed, and every row names one draw)\n");
  return 0;
}
