/* layers.c — the page table's fact readers, the ONE centre composer, and the
 * whole-frame seam.
 *
 * WHAT IS HERE NOW. The page table's fact readers, lk_medallion_draw (the
 * composer every screen's centre goes through) and lk_screen_draw_whole (the
 * seam src/draw.c asks). THE PAGE BODIES ARE NOT HERE: docs/SCREEN.md, 'Move
 * one page at a time' moved them into src/screens/<dir>/page.c, one page per
 * change — HOME (home/page.c), BROWSE (browse/page.c), PLAYING
 * (playing/page.c), PLAYLIST (playlist/page.c), HISTORY (history/page.c) and
 * SETTINGS (settings/page.c).
 *
 * The OS keeps ticking underneath (clock, events, motion, transitions,
 * save).
 *
 * Standing contracts (do not break while re-skinning):
 * - Order: the PAGE owns it — wash, art, face, scrim, controls, rows, band,
 *   the order its picture needs — with every emission composited source-over
 *   into the 240x240 working buffer. Alpha is resolved before the quantise
 *   (KIN_SPEC §8: alpha has no hardware meaning, so it never reaches the
 *   panel).
 * - Every composer and fact reader reads core state only — screens stay data
 *   rows, never render code. Axis-aligned 6x8 c_text only applies to the
 *   stubs; the ring and the grid go through the glyph-run engine.
 * - Palette is the THREE SYSTEM COLOURS and nothing else (owner directive
 *   2026-10-31): LK_TOKEN_TEXT (slot 0, fg — every label), LK_TOKEN_BASE
 *   (slot 1, bg — the SOLID backdrop wash, never a gradient) and
 *   LK_TOKEN_SELECTION (slot 2, ac — the selection, so the Look presets
 *   reach the panel and nothing in the frame is a fixed colour). A tint is
 *   an integer blend of two of the three; there is no fourth colour, no
 *   gradient and no second colour system. The dashboard's Theme (tab 9) is
 *   the host's SHELL/stage/PCB chrome and is not a device palette: no layer
 *   here reads a CSS token.
 *
 * THE INDICATOR LAYER (lk_layer_ind) IS NOT IN THIS FILE. Step 2 of the
 * SCREEN.md migration hoisted it — together with the backdrop wash, the cover
 * site and the touch scrim — into src/screens/layout.c, because it is chrome
 * every screen gets rather than a page body. The symbol and its declaration
 * (include/leafos/leafos_core.h) are unchanged, so every caller links as
 * before; only the bezel's `c_rect` and the band's paint sites moved.
 * The palette reader `tok` stays here and a copy of it lives there, which is
 * the pattern its own comment argues for (no export for a four-line struct
 * fill).
 */
#include "leafos_core.h"
#include "leafos_user.h" /* the LIKED store the PLAYING pip reads (v0.16.1) */
#include "cd.h"
#include "radial.h"
#include "layout.h" /* the bezel + status band, hoisted to screens/layout.c */
#include "screens/table.h" /* the row type + `lk_page`, the table's one reader */

#include "kestrel/kestrel.h"
#include "views.h"

#include "leafos_math.h" /* lk_q16_mul: the kit, not a local copy */
/* The medallion's three solid shapes are sketch ops now (lk_fill + lk_circle,
   the rim's ground FIRST, then the disc and the pip) — the p5 verbs a page
   draws with, so the composer stops being the one place in the frame that
   walks pixels by hand. See include/leafos/leafos_sketch.h, lk_circle. */
#include "leafos_sketch.h"

/* ── THE SCREEN PAGE TABLE ────────────────────────────────────────────────
 * What a screen IS — its name, its capabilities, the one page body that draws
 * it — is the row of src/screens/table.h's table (docs/SCREEN.md, 'Why the
 * table is C and not generated'). Nothing below names a screen: every caller
 * asks `lk_page` which page it is looking at, so a seventh screen is a row in
 * that file and NO edit to this file. That was the whole of step 1: the
 * decisions moved, the bodies did not, and no pixel moved.
 *
 * THE PAGE BODIES ARE NOT DECLARED HERE. A row's initialiser needs a
 * declaration before it, and the rows live in src/screens/table.h, so the
 * declarations moved with them. This file reads the table through `lk_page`
 * (the same struct every consumer compiles against).
 *
 * A PAGE IS AN EXTERNAL SYMBOL named `lk_<dir>_draw`, and the row in
 * src/screens/table.h names it: `lk_home_draw` (src/screens/home/page.c),
 * `lk_browse_page_draw` (browse/page.c, which CALLS the exported grid painter
 * lk_browse_draw in src/browse.c), `lk_playing_draw` (playing/page.c),
 * `lk_playlist_page_draw` (playlist/page.c, which calls lk_playlist_draw in
 * src/screens_playlist.c), `lk_history_page_draw` (history/page.c, which calls
 * lk_history_draw in src/screens_history.c) and `lk_settings_page_draw`
 * (settings/page.c, which calls lk_settings_menu below the scrim and
 * lk_settings_ctrl above it). What is left in THIS file is the table's fact
 * readers, the ONE centre composer (lk_medallion_draw) that three pages call,
 * and the seam at the bottom of the file.
 *
 * THE FOUR LEGACY ROUTING PASSES ARE GONE — the gfx, text, menu and ctrl
 * `lk_layer_*` functions — with the `gfx`/`menu`/`ctrl`/`text` columns and the
 * `face` field of lk_screen_page (`leafos.screens-last-legacy-pass`).
 * `draw` is the only frame slot a row has, so there is no second arm for a
 * routing function to reach: src/draw.c is the frame's bracket and the ORDER
 * lives in the six pages. */


/* ── THE PAGE TABLE'S FACTS, READ BY NAME (declared in src/screens/layout.h) ─
 *
 * The table lives in src/screens/table.h and `lk_page` is its only reader, so
 * these functions are where a declared fact is turned into an answer. Every
 * other unit reads them instead of a row's fields, which is what keeps a
 * capability question from becoming a screen test (docs/SCREEN.md, 'the screen
 * test each capability replaces').
 *
 * THE ARC'S VALUE IS RESOLVED HERE, not in the painter, because the row's
 * `arc`/`param` vocabulary is read in this file. src/screens/layout.c paints
 * whatever this returns and chooses no parameter of its own — which is the
 * whole fix for the phantom volume arc: lk_layer_ind used to START at
 * `c->volume` and guard only `param > 0`, so BROWSE, PLAYLIST, HISTORY and
 * SETTINGS (every row that declares LK_ARC_NONE) painted a 90.35-degree volume
 * indicator nobody asked for, and PLAYING painted volume under a row that
 * declares SEEK. */
static const lk_screen_page *page_of(const lk_core *c) {
  if (c == 0)
    return 0;
  return lk_page(c->screen);
}

int lk_screen_arc_value(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  if (p == 0)
    return 0;
  if (p->arc == (uint8_t)LK_ARC_VOLUME)
    return (int)c->volume;
  if (p->arc == (uint8_t)LK_ARC_SEEK)
    return (int)c->seek;
  return 0; /* LK_ARC_NONE: this screen owns no continuous parameter */
}

/* DOES THIS SCREEN OWN THE STATUS BAND'S RING AT ALL? `arc` != LK_ARC_NONE.
 *
 * A SEPARATE QUESTION FROM lk_screen_arc_value, which answers 0 both for
 * "declares none" and for "declares one and it is at zero" — a volume of 0 is
 * not a missing capability. The band needs the ownership question because it
 * paints TWO arcs in one annulus (the parameter clockwise, the battery
 * counter-clockwise) and only the parameter is a declaration: a row that
 * declares none owns no part of the ring, so the battery does not borrow it
 * there (src/screens/layout.c, the battery block). */
int lk_screen_declares_arc(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && p->arc != (uint8_t)LK_ARC_NONE;
}

int lk_screen_wheel_volume(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && p->param == (uint8_t)LK_PARAM_VOLUME;
}

int lk_screen_wheel_seek(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && p->param == (uint8_t)LK_PARAM_SEEK;
}

int lk_screen_wheel_cursor(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && p->param == (uint8_t)LK_PARAM_CURSOR;
}

int lk_screen_steps_rows(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && (p->caps & (uint16_t)LK_CAP_LIST) != 0u;
}

int lk_screen_draws_wedges(const lk_core *c) {
  const lk_screen_page *p = page_of(c);
  return p != 0 && (p->caps & (uint16_t)LK_CAP_WEDGES) != 0u;
}

/* THE CURSOR READBACK'S SEAM (docs/SCREEN.md, 'The cursor'; declared in
 * src/screens/layout.h). The reader (src/tick.c lk_selection, and through it
 * the wasm export lk_wasm_selection) asks the page that owns the encoding,
 * instead of decoding all three encodings itself with a screen test and two
 * capability tests in the middle. The answer is what lk_selection already
 * returned for every screen: the three encodings are untouched, and this
 * function resolves a slot and calls it — it chooses no value of its own.
 *
 * THE FALLBACK IS THE OLD FALL-THROUGH, not a new default. A row with no
 * readback (no row has one today: `cursor` is filled on all six, and
 * tests/test_screen_table.c fails the gate on a row that omits it), an id the
 * table has no row for (`lk_page` answers NULL) and a NULL core all answer what
 * the switch used to: 0 for a NULL core, the legacy field otherwise. The last
 * one keeps an unknown screen from drawing a cursor the old build did not have. */
int32_t lk_screen_cursor(const lk_core *c) {
  const lk_screen_page *p;
  if (c == 0)
    return 0;
  p = page_of(c);
  if (p != 0 && p->cursor != 0)
    return p->cursor(c);
  return c->selection;
}

/* One system colour (LK_TOKEN_*) at `alpha`, read from the registry row. This is
 * layers.c's own reader: radial.c's `token()` is static to that unit, and the
 * alternative — exporting it — would make a renderer internal part of the
 * library surface for a four-line struct fill. There is still ONE palette row;
 * this reads it, it does not copy it.
 *
 * T2: call sites pass a palette ROLE's alpha (LEAFOS_STYLE_*_ALPHA), never a
 * bare number, for the concepts the roles name — ink, ground, accent,
 * accent-dim. What has no role keeps its literal and is pinned by
 * tests/style-allowlist.json instead of being rounded to one. */
static lk_rgba tok(const lk_core *c, int which, int alpha) {
  lk_rgba o;
  o.a = (uint8_t)alpha;
  if (which == LK_TOKEN_TEXT) {
    o.r = c->reg.tokens.fg_r;
    o.g = c->reg.tokens.fg_g;
    o.b = c->reg.tokens.fg_b;
  } else if (which == LK_TOKEN_SELECTION) {
    o.r = c->reg.tokens.ac_r;
    o.g = c->reg.tokens.ac_g;
    o.b = c->reg.tokens.ac_b;
  } else {
    o.r = c->reg.tokens.bg_r;
    o.g = c->reg.tokens.bg_g;
    o.b = c->reg.tokens.bg_b;
  }
  return o;
}

/* ── The one centre composer ───────────────────────────────────────────────
 * Every screen's centre goes through here instead of owning centre code
 * (leafos_core.h: the medallion block): the rotating cover by default, the CD
 * plate while a rewind / fast-forward hold is live on PLAYING, the dark disc
 * + rim + pip unbound. Returns 1 when cover art is showing, 0 otherwise.
 *
 * THE FLIP: the CD plate is a scrub moment, not the ground. lk_cd_draw runs
 * ONLY while the hold window is live (input.c arms it, cd.c counts it); a
 * resting frame never calls it, so the rotating cover owns the centre by
 * default. While scrubbing, the plate owns the centre at medallion scale
 * (LK_CD_SCRUB_R, cd.h — radius 32 inside the 88 clip by construction), and
 * the rim edges the plate instead of the art. Scrub is PLAYING-only: the
 * menu screens never arm the window (input.c clears it on every departure).
 * When the window expires the face returns to the cover on its own. */
/* THE MEDALLION'S GROUND: THE RIM, AS ONE OP, DRAWN FIRST.
 *
 * This used to be a 180x180 per-pixel walk (c_point for every pixel with
 * LK_MEDALLION_R^2 < dx^2 + dy^2 <= (LK_MEDALLION_R+2)^2 — ~1,118 draw calls a
 * frame for a 2 px ring). It is now ONE sketch op: `lk_fill` + `lk_circle`
 * (pen_disc, 82) at LK_MEDALLION_R + 2, the SELECTION token at the accent
 * alpha, emitted BEFORE the art.
 *
 * WHY A FILLED DISC AND NOT A STROKED CIRCLE, and why "first". The annulus is
 * disc(90) minus disc(88); art then paints disc(88) over it (lk_radial_blit_
 * medallion's clip is exactly dx^2 + dy^2 <= 88^2, and the placeholder's own
 * disc is r 88), so the ground disc's interior is covered and only the annulus
 * survives. That is the draw order the composer already had — the rim edges the
 * art — reached from the other side, and it is EXACT: the resulting pixels are
 * the old ring's, pixel for pixel, which is why no frame moved when this landed
 * (the cover-hub gate holds the annulus byte for byte in tests/test_radial.c).
 *
 * The wire has no other circle to reach for. `pen_disc` (82) is the FILL half:
 * with the pen's fill off it draws NOTHING — counted and named, "no fill pen is
 * set: a fill-driven op draws nothing" (gyrfalcon src/ops_exec.c) — so p5's
 * `no_fill(); stroke(ink, 2); circle(...)` is a rim that does not exist, which
 * was measured before this shape was chosen. The wire's stroked circle is
 * `ring` (75), and a stroked circle CANNOT express this annulus: its spokes
 * round to the nearest pixel, so at r 90/t 3 it misses 40 of the 1,132 annulus
 * pixels and paints 567 outside it (measured, every (r,t) 88..92 x 1..4),
 * which is exactly the ``past the composed edge'' spill the old comment here
 * warned about. One op, exact, and the pixels are the ring's.
 *
 * The ink is `tok()`, this file's one palette reader, not a second struct fill
 * pulled off the registry row: the rim is SELECTION at the accent alpha by the
 * same path as every other paint here, so the day the accessor changes (a
 * fourth token, a Look remap) this site cannot be the one that disagrees. */
static void medallion_rim(lk_core *c) {
  const lk_rgba sel = tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA);
  (void)lk_fill(c, sel);
  (void)lk_circle(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                  (uint16_t)(LK_MEDALLION_R + 2));
  /* The art below is IMMEDIATE (c_point/c_disc in the engine), so the ground
   * has to become pixels before it: this flush is the z-order seam the sketch
   * header describes, not housekeeping. */
  (void)lk_sketch_flush(c);
}

/* The placeholder's disc, one op: BASE at the ground alpha. Same rule as the
 * rim — `lk_fill` + `lk_circle` — and it covers the ground's interior, which is
 * what leaves the annulus in the rim's ink. */
static void medallion_disc(lk_core *c, int which, int alpha, uint16_t r) {
  (void)lk_fill(c, tok(c, which, alpha));
  (void)lk_circle(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY, r);
}

int lk_medallion_draw(lk_core *c) {
  int scrub;
  if (c == 0)
    return 0;
  scrub = (c->screen == (uint8_t)LK_SCREEN_PLAYING) && lk_playing_scrub(c);
  /* The rim FIRST: it is the ground the art is painted onto (see above). */
  medallion_rim(c);
  if (scrub != 0) {
    /* The plate is radius 32; the hub between it and the rim is the wash, so the
     * BASE disc restores exactly what the ground disc covered. */
    medallion_disc(c, LK_TOKEN_BASE, LEAFOS_STYLE_GROUND_ALPHA,
                   (uint16_t)LK_MEDALLION_R);
    (void)lk_sketch_flush(c);
    lk_cd_draw(c);
    return 0;
  }
  /* THE MOUNTED CATALOG OWNS THE CENTRE FIRST (leafos_pack.h). When a pack is
   * mounted the centre is the current release's MEDALLION: the pack's own
   * 176x176 artefact, dithered into the medallion snapshot at the mount (and
   * again whenever BROWSE moves to another release), then rotated by the same
   * 1 Hz medallion angle the cover uses. It replaces the host-bound cover — a
   * pack is the album surface, and a host cover is the stand-in for not
   * having one. A release with no medallion falls THROUGH to the cover and
   * then to the placeholder disc: "this release has no art" is not a reason to
   * draw a blank (the tile grid says the same thing, browse.c pack_cell). */
  if (lk_pack_draw_medallion(c, LK_RADIAL_CX, LK_RADIAL_CY,
                             (int)LK_MEDALLION_R) > 0) {
    return 1;
  }
  if (c->cover_src != 0 &&
      lk_cover_blit_medallion(c, LK_RADIAL_CX, LK_RADIAL_CY,
                              (int)LK_MEDALLION_R) > 0) {
    /* Default content: the playing cover, rotating one step a second. */
    return 1;
  }
  /* Unbound: the intentional placeholder — dark disc, rim, pip. Never
   * garbage, never an undithered copy. BASE, the same ink as the unselected
   * sectors — no blend (the 2026-11-01 rule the ring already keeps).
   *
   * Both discs are the same ONE op each as the rim (`lk_fill` + `lk_circle`,
   * pen_disc 82): the BASE disc repaints the ground's interior — the art's job
   * in the two branches above — and the pip is the same verb at r 4. THREE ops
   * instead of 1,120 draw calls, and the same pixels: pen_disc is c_disc behind
   * the pen, so the lattice is the engine's one rule in both spellings. */
  medallion_disc(c, LK_TOKEN_BASE, LEAFOS_STYLE_GROUND_ALPHA,
                 (uint16_t)LK_MEDALLION_R);
  medallion_disc(c, LK_TOKEN_TEXT, LEAFOS_STYLE_INK_ALPHA, 4u);
  (void)lk_sketch_flush(c);
  return 0;
}

/* ── THE WHOLE-FRAME HOOK'S SEAM (docs/SCREEN.md, 'the interface, one struct') ─
 *
 * `draw` is the ONLY frame slot of lk_screen_page: a page whose row names it
 * draws its entire picture in one function and calls the layout's chrome verbs
 * itself, in the order that picture needs. src/draw.c is the bracket around it
 * (dirty reset, this call, one flush, quantise) and the ORDER lives in the six
 * pages; the table is read through ONE accessor (`lk_page`,
 * src/screens/table.h), so lk_draw cannot read `page->draw` for itself without
 * a second copy of the table and a second list of declarations.
 *
 * THIS is the seam instead: run this page's whole frame, and say whether the
 * row had one. 1 = the hook ran (it may have drawn nothing — a page with its
 * content switched off is a page that did its job); 0 = the row names no
 * `draw` (an id the table has no row for, or a NULL core), which is a screen
 * that draws nothing. Nothing here chooses an order, paints a pixel or flushes
 * a segment: the flush is src/draw.c's, so a page cannot leave ops unexecuted.
 *
 * The five legacy columns this replaced are deleted, so `draw` is also the only
 * hook a row CAN name — tests/test_screen_table.c fails the gate on a row
 * without one, and every parity row's confinement arm walks the six ids. */
int lk_screen_draw_whole(lk_core *c) {
  const lk_screen_page *page;
  if (c == 0)
    return 0;
  page = lk_page(c->screen);
  if (page == 0 || page->draw == 0)
    return 0;
  page->draw(c);
  return 1;
}
