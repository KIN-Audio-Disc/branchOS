/* screens/home/page.c — HOME's page: the whole picture, in ONE draw(), and the
 * twelve ring ops it owns:
 *   wash -> cover -> ring ops -> flush -> medallion -> scrim -> labels -> band
 * MENU ONLY: this page draws no wedge glyphs, so no wedge hit region exists
 * for input.c to resolve — the ring sectors are the only controls, and the
 * medallion swallows (docs/SCREEN.md, 'HOME ring, PLAYING wedges').
 * The order is the interaction contract (INTERACTION.md §4c); the ring's geometry,
 * its gap, its ink authority and the two gates on its face are docs/SCREEN.md,
 * "HOME's ring: clock BAM into arc BAM, and the gap that came back" and "The frame
 * each page draws". Integer only, no clock in the draw path (AGENTS.md §2). */
#include "leafos_core.h"

#include "leafos_sketch.h" /* lk_wedge/lk_stroke/lk_arc/lk_sketch_flush */

#include "../layout.h" /* wash, cover site, scrim; layout.h is one hop up */

#include "leafos_math.h" /* lk_q16_mul: the kit, not a local copy */

#include "../../radial.h" /* polar geometry, kestrel readers, both inks */

#include "kestrel/kestrel.h"
#include "views.h" /* KESTREL_SECTOR_COUNT, kestrel_sector_angles/_names */

/* Byte length of a C string: no libc strlen in firmware. */
static int str_len(const char *s) {
  int n = 0;
  while (s != 0 && s[n] != '\0')
    n += 1;
  return n;
}

/* ── The page's own cursor readback (docs/SCREEN.md, 'The cursor') ─────────
 * HOME owns one of `c->selection`'s three encodings: the ring sector while the
 * ring is armed, else the legacy field (the readback's fall-through). */
int32_t lk_home_cursor_readback(const lk_core *c) {
  if (c == 0)
    return 0;
  if (c->menu_polar != 0)
    return (int32_t)c->home_sel;
  return c->selection;
}

/* ── the ring's geometry, as ANGLE and THICKNESS ──────────────────────────
 * The ring is kestrel's and its boundaries are DERIVED (lk_kestrel_bounds), the
 * point a tap resolves on, so there is no second copy. A kestrel angle is CLOCK
 * BAM, an arc angle PANEL BAM:
 *     arc = clock + 270 deg  (mod one turn)   ->   clock + 49152
 * arithmetic on the table's numbers, not a second table. */
#define HOME_ARC_QUARTER_BAM ((uint16_t)((3 * (uint32_t)(LK_TURN / 4)) & 0xFFFFu))

#define HOME_RING_T                                                           \
  ((uint8_t)(LK_RADIAL_RING_OUT - LK_RADIAL_SLICE_IN + 1)) /* 116-91+1 = 26 */

/* ── THE BOUNDARY GAP IS BACK (docs/RADIAL_OS.md §10's sp_rays ornament) ───
 * A thick stroked arc spans `a0..a1` INCLUSIVE, so a wedge carried a
 * full-thickness hairline of its own ink at each boundary: six bright spokes where
 * §10 puts a 0.6-degree wash gap and a dim spike. Inset both ends by
 * LK_RADIAL_GAP_HALF_BAM (109 BAM = 0.6 deg) and draw the separators afterwards in
 * the spike ink; tests/test_home_band_parity.c measures it. */
#define HOME_GAP_HALF_BAM ((uint16_t)LK_RADIAL_GAP_HALF_BAM)

static uint16_t home_arc_angle(uint16_t clock_bam) {
  return (uint16_t)(((uint32_t)clock_bam + (uint32_t)HOME_ARC_QUARTER_BAM) &
                    0xFFFFu);
}


/* 1 when a run at panel-BAM `ang` would read upside down: the reading direction
 * points into the left half exactly when cos < 0 — an angle comparison. */
static int label_backwards(int32_t ang) {
  const int32_t a =
      (ang % (int32_t)LK_TURN + (int32_t)LK_TURN) % (int32_t)LK_TURN;
  return a > (int32_t)(LK_TURN / 4) && a < (int32_t)(3 * (LK_TURN / 4));
}

/* One sector label: tangential at the band's mid radius, flipped by half a turn
 * in the lower half, in the TABLE's vocabulary (kestrel_sector_names, lowercase).
 * Selected reads BASE on the accent, the rest TEXT. */
static int home_label(lk_core *c, int sector, int sel) {
  const char *s;
  int ax, ay, px, py, cap, em;
  int32_t ang, rs, rc;
  lk_text_style_t st;
  if (sector < 0 || sector >= (int)KESTREL_SECTOR_COUNT)
    return 0;
  s = kestrel_sector_names[sector];
  if (s == 0)
    return 0;
  em = LEAFOS_STYLE_TYPE_LABEL_EM_PX;
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  lk_kestrel_point(kestrel_sector_angles[sector], LK_RADIAL_MID_R, &ax, &ay);
  ang = (int32_t)kestrel_sector_angles[sector];
  if (label_backwards(ang) != 0)
    ang = (ang + (int32_t)(LK_TURN / 2)) % (int32_t)LK_TURN;
  /* The pen sits ON the baseline and caps sit ABOVE it, so the baseline is
   * `cap` on the glyph side of the anchor, rotated by the run angle. */
  lk_radial_sincos_q16(ang, &rs, &rc);
  px = ax - (int)lk_q16_mul(cap, rs);
  py = ay + (int)lk_q16_mul(cap, rc);
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  return lk_text_draw_shadowed(
      c, px, py, s, str_len(s), em, (uint16_t)(ang & 0xFFFF),
      (uint8_t)(sector == sel ? LK_TOKEN_BASE : LK_TOKEN_TEXT), &st,
      &c->ring_shadow);
}

/* The hub's second-purpose line: the selected sector's name, upright, em capped
 * at 14 so it fits the 92 px hub, drawn only when the art is not showing. */
static void home_hub_label(lk_core *c, int sel) {
  const char *s;
  int em, cap;
  lk_text_style_t st;
  if (c->cover_src != 0 && c->cover_stride >= LK_COLOR_W && c->cover_h > 0)
    return;
  if (sel < 0 || sel >= (int)KESTREL_SECTOR_COUNT)
    return;
  s = kestrel_sector_names[sel];
  if (s == 0)
    return;
  em = LEAFOS_STYLE_TYPE_LABEL_EM_PX;
  if (em > 14)
    em = 14;
  cap = (em * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  (void)lk_text_draw_styled(c, LK_RADIAL_CX, LK_RADIAL_CY + cap, s,
                            str_len(s), em, 0, (uint8_t)LK_TOKEN_TEXT, &st);
}

/* ── THE RING'S TWELVE OPS: ONE function, so the parity test drives THIS ──
 * Named rather than inlined into lk_home_draw, because
 * tests/test_home_band_parity.c diffs this code against radial.c's reference walk
 * over the same model. It emits ops and nothing else. */
void lk_home_ring(lk_core *c) {
  uint16_t bounds[6];
  uint16_t edge[6];
  int sel;
  int i;

  if (c == 0)
    return;
  sel = (int)c->home_sel;
  if (sel < 0 || sel >= (int)KESTREL_SECTOR_COUNT)
    sel = 0;

  lk_kestrel_bounds(bounds);
  edge[0] = bounds[(int)KESTREL_SECTOR_COUNT - 1];
  for (i = 1; i < (int)KESTREL_SECTOR_COUNT; i++)
    edge[i] = bounds[i - 1];

  /* THE SIX SECTORS: one thick stroked arc each, in the sector's own ink, INSET
   * by the boundary gap at both ends — unsigned BAM16 on the table's numbers. */
  for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++) {
    const uint16_t a0 =
        (uint16_t)(home_arc_angle(edge[i]) + HOME_GAP_HALF_BAM);
    const uint16_t a1 = (uint16_t)(home_arc_angle(edge[(i + 1) %
                                                       (int)KESTREL_SECTOR_COUNT]) -
                                   HOME_GAP_HALF_BAM);
    (void)lk_wedge(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                   (uint16_t)LK_RADIAL_RING_OUT, HOME_RING_T, a0, a1,
                   lk_radial_sector_ink(c, i, sel, 255));
  }
  /* THE SIX SEPARATORS: ang0 == ang1 is ONE radial spoke, drawn AFTER every
   * wedge so the gap each wedge leaves is not filled by its neighbour. */
  for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++) {
    const uint16_t spoke = home_arc_angle(edge[i]);
    (void)lk_stroke(c, lk_radial_spike_ink(c, 255), HOME_RING_T);
    (void)lk_arc(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                 (uint16_t)LK_RADIAL_RING_OUT, spoke, spoke);
  }
}

/* The aperture edge carries NO outline: nothing draws in the rim. */

/* ── HOME's ONE draw: the whole picture, top to bottom ─────────────────────
 *
 *   wash -> cover (a no-op on HOME, CALLED so the sequence is the frame's) ->
 *   twelve ops (six FILLED WEDGES + six STROKED SPOKES, inset by the 0.6-degree
 *   gap, RADIAL_OS §10) -> FLUSH -> medallion -> scrim -> labels -> lk_layer_ind
 *
 * ORDER IS THE CONTRACT, NOT A PREFERENCE: the scrim dims what a touch is about
 * to change and never the labels that name it (INTERACTION.md §4c), so the flush
 * lands BEFORE lk_layout_scrim. The ring (r 91..116) and the medallion (r <= 90)
 * cannot overlap, so their order is free and stated anyway.
 *
 * A FILLED SECTOR IS A THICK STROKED ARC: one op in exact 8-bit ink where the old
 * face walked the annulus one c_point per pixel. The ink authority is radial.c's
 * two ink functions; no palette literal appears here.
 *
 * THE GATES ARE THE LAYER'S: `layers[2].visible` and `menu_polar` own the ring,
 * its labels AND the medallion. Off either, HOME is the wash and the band — the
 * two committed menu-off frames (save_roundtrip, polar_roundtrip). */
void lk_home_draw(lk_core *c) {
  int sel;
  int ring_on;
  int i;

  if (c == 0)
    return;
  sel = (int)c->home_sel;
  if (sel < 0 || sel >= (int)KESTREL_SECTOR_COUNT)
    sel = 0;
  /* The two gates the menu layer carried, kept in one place: the layer's
   * visibility and the polar-menu switch. */
  ring_on = c->reg.layers[2].visible != 0 && c->menu_polar != 0;

  lk_layout_wash(c);
  lk_layout_cover(c);

  if (ring_on) {
    /* The twelve ops, one seam: the wedges (gapped) and their separators. */
    lk_home_ring(c);
    /* Before the scrim, by the interaction contract: the ring becomes pixels
     * here, and the scrim composites OVER them. */
    (void)lk_sketch_flush(c);

    /* The one centre composer, gated with the ring as the menu face gated it. */
    (void)lk_medallion_draw(c);
  }

  lk_layout_scrim(c);

  if (ring_on) {
    home_hub_label(c, sel);
    for (i = 0; i < (int)KESTREL_SECTOR_COUNT; i++)
      (void)home_label(c, i, sel);
  }

  /* 4/5 + 5/5: the band — the unified elapsed/total time (X:XX/X:XX at the
   * band pen, 11 px CENTRE, src/screens/layout.c), pip, battery arc and the
   * value arc this row declares (LK_ARC_VOLUME). HOME paints no hub-local
   * time row of its own: the hub's time IS the band's string, the same
   * string PLAYING shows. The bezel block inside it draws nothing here (the
   * back bar belongs to the five non-HOME screens), and the page paints no second
   * value arc: the declaration owns it. */
  lk_layer_ind(c);
}
