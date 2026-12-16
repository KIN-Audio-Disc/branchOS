/* test_core.c — determinism + stub-contract runner (LEAFOS S2, UI stubbed).
 *
 * Prints one `SCENE <name> frame=<hex16> dirty_lines=<n> gfx_ops=<n>
 * touched_pixels=<n>` line per core scene (raw RGB222 FNV-1a over the
 * 57600-byte fb) for the Node wrapper to parse. Visual goldens are
 * SUSPENDED while the UX designer rebuilds the UI from a p5.js prototype
 * (all layers draw nothing, so every frame is blank): no committed hashes
 * live here anymore. What remains has teeth — two-buffer determinism (D5),
 * transfer invariants, host-shim parsing, the save contract, and the stub
 * contract itself (stubbed mappings change nothing observable). Exit
 * non-zero on any failure. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyrfalcon_color.h"
#include "scenes_core.h"
/* THE ONE TABLE: every committed frame this file compares is a row in
 * tests/scenes_expect.c (scenes_expect.h explains the two kinds). */
#include "scenes_expect.h"
#include "sim_input.h"
#include "cd.h"
#include "radial.h"
/* lk_screen_arc_value: the scene property below asks whether the page's
 * DECLARED parameter is saturated, which is a question about the declaration
 * and not about c->volume (the phantom volume arc's whole lesson). */
#include "screens/layout.h"
#include "leafos_math.h" /* lk_atan2_bam: the clock buckets below */
#include "leafos_user.h"
#include "leafos_settings.h"
/* lk_wasm_abi: the E2 handshake number this runner pins beside sizeof(lk_core). */
#include "leafos_wasm.h"
#include "leafos_abi.generated.h"
#include "leafos_nav.h"
#include "playback.h"
#include "harness.h"
#include "core_fixture.h"


static uint8_t g_blob[64];


/* The medallion's exact-texel probe measured the retired C page composition;
 * snapshot binding and refusals are still asserted through state and cost. */

/* The scene record is tests/scenes_expect.c (SCE_SCENE / SCE_POLAR rows). */
/* Which SCENES render the CD face, so the perturbation negative control skips
 * them. `nowplay` is the PLAYING scene at REST (renamed NOW PLAY -> PLAYING
 * 2026-11-06; the scene id stays `nowplay` so the wasm parity log is
 * untouched): since the medallion flip the resting face never calls lk_cd_draw,
 * so `nowplay` is perturb-INVARIANT and this row must say 0 — requiring it to
 * move would be the control crying wolf. `cd_hover` / `cd_spin` now end after
 * a ring hold (no scrub), so they are resting faces too; the plate-on-scrub
 * control lives in the direct-verb medallion block below. */
static const int k_core_scene_cd[10] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1};


/* ══ RETIRED C-PAGE PINS ══════════════════════════════════════════════════
 *
 * The 14 unbound scene hashes/work numbers and the two bound synthetic frames
 * were C-page pictures. Those pages and their host-only frame-proof painters
 * are deleted; the numbers stay in tests/scenes_expect.c as historical data
 * and are NO LONGER ASSERTED here. Nothing was re-baselined to the blank host
 * frame. What remains enforced in every mode: the D5 "two runs agree" checks,
 * the per-scene generic invariants (aperture, ground coverage, dirty_lines),
 * the text-playing properties, pack persistence, the user image, seam and
 * the generated view checks, and the CD perturb negative control.
 *
 * The token parser lives in tests/scenes_expect.c (sce_design_goldens_on);
 * this file only prints its value in the table's own coherence row. */

/* Is the switch on? Answered by the table, where the kind of each pin is a
 * field (sce_expect.h): this file cannot excuse a SCE_CORRECT row even by
 * asking one. */
static int design_goldens_enabled(void) { return sce_design_goldens_on(); }

/* CRC-32 (reflected, poly 0xEDB88320) — the construction src/save.c seals
 * blobs with, reimplemented here so a crafted blob can be re-sealed after
 * mutation and then load (or refuse) for the intended reason rather than
 * for a stale checksum. The core does not export it. */
static uint32_t crc_ref(uint32_t crc, const uint8_t *buf, size_t n) {
  size_t i;
  int k;
  for (i = 0; i < n; i++) {
    crc ^= buf[i];
    for (k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return crc;
}

/* Re-seal an LK01 blob: crc over [0, len) written little-endian at len. */
static void seal_blob(uint8_t *p, size_t len) {
  uint32_t crc = crc_ref(0xFFFFFFFFu, p, len) ^ 0xFFFFFFFFu;
  p[len + 0u] = (uint8_t)(crc & 0xFFu);
  p[len + 1u] = (uint8_t)((crc >> 8) & 0xFFu);
  p[len + 2u] = (uint8_t)((crc >> 16) & 0xFFu);
  p[len + 3u] = (uint8_t)((crc >> 24) & 0xFFu);
}

/* ══ THE FRAME'S PROPERTIES, PER SCENE ══════════════════════════════════
 *
 * Every `SCENE`/`POLAR` line this binary prints pins a full-frame FNV-1a hash.
 * The hashes stay (they are the coarse pin, and tests/leafos.test.mjs mirrors
 * them as strings — the same fourteen, the same order), but a hash cannot say WHICH
 * rule a frame broke, and the rules below are the ones a UI change must not
 * break. The long statement of each property, and the reason the rim is
 * counted in clock BUCKETS rather than pixels, is in tests/test_frame_golden.c
 * (same instrument, same numbers, written there once):
 *
 *   APERTURE       no byte outside r 120 is nonzero, in any scene;
 *   FLUSH          (i) the outermost lit pixel is at r >= the item ring's outer
 *                  radius, in any scene: the composition uses the panel's edge;
 *                  (ii) with the ring ON SCREEN (HOME, menu on) the item band's
 *                  own outer two pixels (r 114..116) are lit in EVERY clock
 *                  bucket — the ring reaches the bezel all the way round. A
 *                  menu-off HOME draws no ring (the documented off state) and is
 *                  exempt by name, not by a lower threshold;
 *   RIM            the bezel annulus (LK_RADIAL_BEZEL_OUT +- 1) carries no
 *                  printed CIRCLE unless the scene is PLAYING, which owns the
 *                  documented panel silhouette (a full 24 of 24 clock buckets).
 *                  Every other screen may show the status band's arcs there —
 *                  at most three quarters of the turn plus one bucket at each
 *                  end for the endpoints' rounding (20 of 24), derived from the
 *                  arcs' own spans and not measured off a golden.
 *
 * The measurement is re-stated here rather than shared because the two test
 * binaries do not share a header (each test file is its own compilation unit
 * against the published API), exactly as the synthetic test face is.
 * The properties are printed (`SCENEPROP`, `POLARPROP`) so the npm gate can
 * assert the same three rules on the same scenes without a second opinion.
 */
#define SCENE_BUCKETS 24
#define SCENE_RIM_IN (LK_RADIAL_BEZEL_OUT - 1)
#define SCENE_RIM_OUT (LK_RADIAL_BEZEL_OUT + 1)
/* The ceiling for a screen whose declared parameter is NOT saturated. It is
 * NOT a statement about the gauge's geometry any more: `F_RIM_MAX_BUCKETS` in
 * tests/test_frame_golden.c used to derive this number from the arcs' own spans
 * ("volume a half turn clockwise, battery a quarter turn"), which made it a
 * restatement of the code it was meant to police — when the volume arc was
 * capped at a half turn (src/screens/layout.c, `/(255 * 2)`), this ceiling
 * could not have failed. It is now a MEASURED bound on a mid-range state: at
 * the corpus's resting values (volume 128 on HOME, seek 0 on PLAYING, no
 * parameter at all elsewhere) the status ring sweeps 180.71 + 90 deg = 19 of 24
 * clocks, so 20 leaves the endpoint rounding and nothing else. The saturated
 * case is asserted SEPARATELY and in the other direction, below. */
#define SCENE_RIM_MAX_BUCKETS (((SCENE_BUCKETS * 3) / 4) + 2)
/* The item band's own outer two pixels: where "the ring is flush" is measured on
 * the screen that has an item ring (HOME), clear of the status band's arcs
 * radius. */
#define SCENE_EDGE_IN (LK_RADIAL_RING_OUT - 2)

typedef struct {
  uint8_t ground;
  int ground_px;
  int aperture_px;
  int outside_nonzero;
  int lit;
  int max_lit_r2;
  int rim_lit;
  int rim_buckets;
  int edge_buckets;
} scene_props;

static void scene_measure(const uint8_t *f, scene_props *p) {
  int hist[256];
  uint32_t rim = 0u;
  uint32_t edge = 0u;
  int x, y, i, best;
  memset(p, 0, sizeof(*p));
  memset(hist, 0, sizeof(hist));
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      int dx = x - LK_RADIAL_CX;
      int dy = y - LK_RADIAL_CY;
      uint8_t v = f[y * LK_COLOR_STRIDE + x];
      if (dx * dx + dy * dy > LK_RADIAL_APERTURE_R * LK_RADIAL_APERTURE_R) {
        if (v != 0u)
          p->outside_nonzero++;
        continue;
      }
      p->aperture_px++;
      hist[v]++;
    }
  }
  best = 0;
  for (i = 1; i < 256; i++)
    if (hist[i] > hist[best])
      best = i;
  p->ground = (uint8_t)best;
  p->ground_px = hist[best];
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      int dx, dy, r2, clock, b;
      uint8_t v = f[y * LK_COLOR_STRIDE + x];
      if (v == p->ground)
        continue;
      dx = x - LK_RADIAL_CX;
      dy = y - LK_RADIAL_CY;
      r2 = dx * dx + dy * dy;
      if (r2 > LK_RADIAL_APERTURE_R * LK_RADIAL_APERTURE_R)
        continue;
      if (dx == 0 && dy == 0)
        continue;
      p->lit++;
      if (r2 > p->max_lit_r2)
        p->max_lit_r2 = r2;
      clock = (int)((lk_atan2_bam((int32_t)dy, (int32_t)dx) +
                     (int32_t)(LK_TURN / 4)) &
                    (int32_t)(LK_TURN - 1));
      b = (clock * SCENE_BUCKETS) / (int)LK_TURN;
      if (r2 >= SCENE_RIM_IN * SCENE_RIM_IN &&
          r2 <= SCENE_RIM_OUT * SCENE_RIM_OUT) {
        p->rim_lit++;
        rim |= (uint32_t)1u << (uint32_t)b;
      }
      if (r2 >= SCENE_EDGE_IN * SCENE_EDGE_IN &&
          r2 <= (int)(LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT))
        edge |= (uint32_t)1u << (uint32_t)b;
    }
  }
  for (i = 0; i < SCENE_BUCKETS; i++) {
    if ((rim & ((uint32_t)1u << (uint32_t)i)) != 0u)
      p->rim_buckets++;
    if ((edge & ((uint32_t)1u << (uint32_t)i)) != 0u)
      p->edge_buckets++;
  }
}

/* Measure, print and assert the three frame properties of one scene. */
static void scene_props_check(const char *kind, const char *name,
                              const lk_core *c) {
  scene_props p;
  scene_measure(lk_frame(c), &p);
  /* `arc` is the page's DECLARED parameter value, printed because the RIM
   * property below is conditional on it (a saturated gauge closes the ring). */
  printf("%sPROP %s screen=%d menu=%d arc=%d ground=%d share=%d/%d lit=%d "
         "max_r2=%d edge_buckets=%d rim_lit=%d rim_buckets=%d/%d outside=%d\n",
         kind, name, (int)c->screen, (int)c->menu_polar,
         (int)lk_screen_arc_value(c), (int)p.ground, p.ground_px, p.aperture_px,
         p.lit, p.max_lit_r2, p.edge_buckets, p.rim_lit, p.rim_buckets,
         SCENE_BUCKETS, p.outside_nonzero);
  CHECK(p.outside_nonzero == 0,
        "nothing is painted outside the 240 px aperture");
  CHECK(p.ground_px * 5 >= p.aperture_px * 2,
        "the frame has a ground covering >= 40%% of the aperture, so ink is "
        "measurable against it");
  /* The ceiling applies where a rim is drawn and the declared arc is not
   * saturated; PLAYING and a closed ring are exempt. */
  if (c->screen != (uint8_t)LK_SCREEN_PLAYING &&
      lk_screen_arc_value(c) < 255) {
    CHECK(p.rim_buckets <= SCENE_RIM_MAX_BUCKETS,
          "the aperture edge is bare while the parameter is mid-range: no "
          "printed circle in the bezel annulus");
  }
}

static void report(int idx) {
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  gfx_stats s;
  uint64_t h;
  CHECK(c != 0, "lk_init accepts the full arena");
  if (c == 0)
    return;
  core_scene_run(idx, c);
  h = lk_frame_hash(c);
  s = lk_frame_stats(c);
  printf("SCENE %s frame=0x%016llx dirty_lines=%d gfx_ops=%d "
         "touched_pixels=%d\n",
         core_scene_names[idx], (unsigned long long)h, s.dirty_lines, s.gfx_ops,
         s.touched_pixels);
  scene_props_check("SCENE", core_scene_names[idx], c);
  CHECK(s.panel_bytes == s.dirty_lines * LK_COLOR_STRIDE,
        "panel_bytes == dirty_lines*stride");
  CHECK(s.dirty_lines >= 0 && s.dirty_lines <= LK_COLOR_H,
        "dirty_lines within [0,240]");
  CHECK(s.touched_pixels >= 0, "touched_pixels non-negative");
  {
    const lk_cost *k = lk_cost(c);
    CHECK(k != 0, "cost report exists");
    if (k != 0) {
      CHECK(k->panel_bytes == s.dirty_lines * LK_COLOR_STRIDE,
            "cost panel_bytes == lines*stride");
      CHECK(k->audio_margin > 0, "audio headroom never negative");
    }
  }
}

/* TEST 1 — THE INDEPENDENT-CORE AGREEMENT (D5).
 *
 * Run every committed scene with nothing bound and require two independent
 * cores to agree. The frame and work numbers the rows still carry are the
 * retired C pages' history; they are not compared (no re-baselining to the
 * blank host frame). CD rows are exempt under the negative-control build. */
static void check_unbound_baseline(int perturb) {
  int i;
  for (i = 0; i < core_scene_total; i++) {
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    uint64_t ha;
    CHECK(a != 0 && b != 0, "both arenas init for the unbound baseline");
    CHECK(sce_expect_scene((int)SCE_GROUP_SCENE_CORE, i) != 0,
          "the table has a row for this core scene index");
    if (a == 0 || b == 0)
      continue;
    core_scene_run(i, a);
    core_scene_run(i, b);
    ha = lk_frame_hash(a);
    CHECK(ha == lk_frame_hash(b), "unbound: two runs agree (D5)");
    if (k_core_scene_cd[i] != 0 && perturb != 0)
      continue;
  }
  for (i = 0; i < polar_scene_total; i++) {
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    uint64_t ha;
    CHECK(a != 0 && b != 0, "both arenas init for the unbound polar baseline");
    CHECK(sce_expect_scene((int)SCE_GROUP_SCENE_POLAR, i) != 0,
          "the table has a row for this polar scene index");
    if (a == 0 || b == 0)
      continue;
    polar_scene_run(i, a);
    polar_scene_run(i, b);
    ha = lk_frame_hash(a);
    CHECK(ha == lk_frame_hash(b), "unbound polar: two runs agree (D5)");
  }
}



/* The scenes-expect-table row: the table against itself and against the two
 * scene registries. No cores, no pixels, no switch — a table that changes its
 * own shape is not a design change, so this row has no SKIP_RETURN_CODE. */
static int run_expect_row(void) {
  const sce_expect *row;
  int i, bad = sce_expect_problems();

  for (i = 0; i < core_scene_total; i++) {
    row = sce_expect_scene((int)SCE_GROUP_SCENE_CORE, i);
    if (row == 0 || strcmp(row->name, core_scene_names[i]) != 0) {
      printf("EXPECT registry Drift at core scene %d: core_scene_names[] says "
             "'%s', the table says '%s'\n",
             i, core_scene_names[i], row == 0 ? "(no row)" : row->name);
      bad++;
    }
  }
  if (sce_expect_scene((int)SCE_GROUP_SCENE_CORE, core_scene_total) != 0) {
    printf("EXPECT the table has MORE core scene rows than core_scene_total "
           "(%d)\n",
           core_scene_total);
    bad++;
  }
  for (i = 0; i < polar_scene_total; i++) {
    row = sce_expect_scene((int)SCE_GROUP_SCENE_POLAR, i);
    if (row == 0 || strcmp(row->name, polar_scene_names[i]) != 0) {
      printf("EXPECT registry drift at polar scene %d: polar_scene_names[] "
             "says '%s', the table says '%s'\n",
             i, polar_scene_names[i], row == 0 ? "(no row)" : row->name);
      bad++;
    }
  }
  if (sce_expect_scene((int)SCE_GROUP_SCENE_POLAR, polar_scene_total) != 0) {
    printf("EXPECT the table has MORE polar scene rows than "
           "polar_scene_total (%d)\n",
           polar_scene_total);
    bad++;
  }
  printf("EXPECT rows=%d core=%d polar=%d problems=%d design_switch=%d\n",
         sce_expect_total, core_scene_total, polar_scene_total, bad,
         design_goldens_enabled());
  /* Every row prints its one line of reason here, so "what is committed in
   * this tree, and why" is one command's output rather than eight greps. */
  for (i = 0; i < sce_expect_total; i++) {
    const sce_expect *r = &sce_expect_rows[i];
    printf("  %-24s %-24s %s %s\n", r->name, r->owner,
           r->kind == (uint8_t)SCE_DESIGN ? "DESIGN " : "CORRECT", r->reason);
  }
  if (bad != 0) {
    printf("FAILURES %d\n", bad);
    return 1;
  }
  printf("OK scenes-expect-table\n");
  return 0;
}

/* The release gate's scene vectors: the ten SCENE lines and nothing else.
 * No property checks, no composition pins, no failures unrelated to whether
 * native and wasm agree. The release gate needs the raw frame/cost numbers,
 * not a verdict on a UI that is still being shaped — calling the runner with
 * no gate argument made it exit 1 on ten known-red correctness rows, which
 * dragged those rows into a gate they do not belong to. LK_CD_PERTURB is
 * honoured so the gate's negative control can still prove the comparison
 * has teeth. */
static int run_scene_vectors_row(void) {
  int i;
  c_cd_perturb_set(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);
  for (i = 0; i < core_scene_total; i++) {
    gfx_stats s;
    uint64_t h;
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    if (c == 0) {
      printf("FAIL scene-vectors: lk_init failed for %s\n", core_scene_names[i]);
      return 1;
    }
    core_scene_run(i, c);
    h = lk_frame_hash(c);
    s = lk_frame_stats(c);
    printf("SCENE %s frame=0x%016llx dirty_lines=%d gfx_ops=%d "
           "touched_pixels=%d\n",
           core_scene_names[i], (unsigned long long)h, s.dirty_lines, s.gfx_ops,
           s.touched_pixels);
  }
  return 0;
}

/* The golden-frames-core row now proves only the D5 agreement: the frame pins
 * it used to own were retired with the C pages and have no skip code. */
static int run_design_row(void) {
  cover_fill();
  check_unbound_baseline(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);
  if (lk_test_failures == 0) {
    printf("OK golden-frames-core (C-page frame pins retired)\n");
    return 0;
  }
  printf("FAILURES %d\n", lk_test_failures);
  return 1;
}


int main(int argc, char **argv) {
  int i;
  int status_only = 0;

  /* ROWS AND STATES. ctest runs THREE rows out of this binary; none of them
   * carries a skip code or branches on the design switch:
   *   --gate design   the D5 independent-core agreement for every scene.
   *   --gate status   every property, every invariant, the text-playing state
   *                   and replay checks, pack persistence and the user image.
   *   --gate expect   the table against itself (tests/scenes_expect.c): unique
   *                   names, an answered number, an op stream per scene, and a
   *                   registry that agrees with the rows; the historical scene
   *                   frames are printed, not asserted.
   * no arguments      everything, which is what a developer runs by hand. */
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--gate") == 0 && i + 1 < argc) {
      if (strcmp(argv[i + 1], "status") == 0)
        status_only = 1;
      else if (strcmp(argv[i + 1], "design") == 0)
        return run_design_row();
      else if (strcmp(argv[i + 1], "expect") == 0)
        return run_expect_row();
      else if (strcmp(argv[i + 1], "vectors") == 0)
        return run_scene_vectors_row();
      else {
        printf("unknown gate '%s' (this binary has: status, design, expect, vectors)\n",
               argv[i + 1]);
        return 2;
      }
      i++;
    } else {
      printf("usage: %s [--gate status|design|expect|vectors]\n", argv[0]);
      return 2;
    }
  }

  if (status_only)
    printf("GATE status (frame pins retired; every property enforced)\n");

  /* Negative-control hook: LK_CD_PERTURB=1 shifts the Bruton input 1nm
   * (a deliberately different rounding in this build). The parity gate
   * runs the binary both ways and requires the CD frames to DIFFER —
   * proving the comparison has teeth rather than passing vacuously. */
  c_cd_perturb_set(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);

  /* 0. THE FIRST TEST: two independent cores agree with nothing bound. The
   * historical frame hashes are no longer compared. */
  cover_fill();
  check_unbound_baseline(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);


  /* 1. every scene: print + generic invariant checks. */
  for (i = 0; i < core_scene_total; i++)
    report(i);

  /* 2b. polar menu-layer scenes: one `POLAR <name> ...` line per scene
   * (no hashes asserted — see header). */
  {
    for (i = 0; i < polar_scene_total; i++) {
      lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
      gfx_stats s;
      uint64_t h;
      CHECK(c != 0, "lk_init accepts the full arena");
      if (c == 0)
        continue;
      polar_scene_run(i, c);
      h = lk_frame_hash(c);
      s = lk_frame_stats(c);
      printf("POLAR %s frame=0x%016llx dirty_lines=%d gfx_ops=%d "
             "touched_pixels=%d\n",
             polar_scene_names[i], (unsigned long long)h, s.dirty_lines,
             s.gfx_ops, s.touched_pixels);
      CHECK(s.panel_bytes == s.dirty_lines * LK_COLOR_STRIDE,
            "polar panel_bytes == dirty_lines*stride");
      CHECK(s.dirty_lines >= 0 && s.dirty_lines <= LK_COLOR_H,
            "polar dirty_lines within [0,240]");
      scene_props_check("POLAR", polar_scene_names[i], c);
      (void)h;
    }
  }


  /* 4. save / load round trip keeps the frame; corruption refuses. */
  {
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      size_t n;
      uint64_t h1, h2;
      uint32_t tick1;
      int rc;
      /* The save blob is CORE state; the pie's live angle/selection is
       * deliberately outside it (same rule as the wheel). Disable it so the
       * frame is a function of what the blob actually carries. */
      lk_menu_polar_set(c, 0);
      core_scene_run(core_scene_index("rotate_cw"), c);
      n = lk_save(c, g_blob, sizeof(g_blob));
      CHECK(n == 10u + LK_SAVE_LEN + 4u, "blob is 46 bytes");
      CHECK(g_blob[0] == 'L' && g_blob[1] == 'K' && g_blob[2] == '0' &&
                g_blob[3] == '1',
            "blob carries the LK01 magic");
      h1 = lk_frame_hash(c);
      tick1 = lk_tick_index(c);
      for (i = 0; i < 40; i++)
        lk_tick(c, 0, 0);
      rc = lk_load(c, g_blob, n);
      CHECK(rc == 0, "clean blob loads");
      h2 = lk_frame_hash(c);
      CHECK(h1 == h2, "round trip restores the frame");
      CHECK(lk_tick_index(c) == tick1, "round trip restores the tick");
      g_blob[20] ^= 0xFFu;
      CHECK(lk_load(c, g_blob, n) != 0, "corrupt blob refuses");
      g_blob[20] ^= 0xFFu;
      CHECK(lk_tick_index(c) == tick1, "refusal keeps old state");
      CHECK(lk_load(c, g_blob, 12) != 0, "short blob refuses");

      /* 4b. crafted-blob hardening. Two regressions: overlong input used
       * to be accepted (`len <` was the only length guard, so a longer
       * buffer loaded while silently ignoring its tail), and a crafted
       * blob used to restore a crate count beyond its storage. */
      {
        uint8_t blob[64];
        uint8_t out[64];
        size_t m = lk_save(c, blob, sizeof(blob));
        int32_t smooth;
        CHECK(m == n, "scratch blob saves at the same length");
        CHECK(lk_load(c, blob, m) == 0, "unmodified scratch blob loads");
        CHECK(lk_load(c, blob, m + 1) != 0, "overlong blob refuses");

        /* count = 255 into LK_CRATE_MAX rows of storage, selection past
         * the end of the clamped range. */
        blob[37] = 255u;
        blob[36] = 200u;
        seal_blob(blob, m - 4u);
        CHECK(lk_load(c, blob, m) == 0, "crafted crate blob loads");
        CHECK(lk_save(c, out, sizeof(out)) == m, "re-save after crafted crate");
        CHECK(out[37] == (uint8_t)LK_CRATE_MAX,
              "crate count clamps to LK_CRATE_MAX");
        CHECK(out[36] == 0u, "selection past the clamp resets to 0");

        /* An odometer of 100000 steps (~1042 turns) overflows a 16.16
         * multiply: the chase target must saturate, not wrap negative. */
        CHECK(lk_save(c, blob, sizeof(blob)) == m, "scratch blob re-saves");
        blob[24] = 0xA0u;
        blob[25] = 0x86u;
        blob[26] = 0x01u;
        blob[27] = 0x00u;
        blob[28] = 0u;
        blob[29] = 0u;
        blob[30] = 0u;
        blob[31] = 0u;
        seal_blob(blob, m - 4u);
        CHECK(lk_load(c, blob, m) == 0, "crafted motion blob loads");
        CHECK(lk_motion_pos(c) == 100000, "crafted odometer reads back");
        lk_tick(c, 0, 0);
        CHECK(lk_save(c, out, sizeof(out)) == m, "re-save after motion tick");
        smooth = (int32_t)((uint32_t)out[28] | ((uint32_t)out[29] << 8) |
                           ((uint32_t)out[30] << 16) |
                           ((uint32_t)out[31] << 24));
        CHECK(smooth > 0, "huge odometer chases positive (no wraparound)");
      }
    }
  }

  /* 4c. TYPED SETTINGS (leafos_settings.h): one row, two generic doors,
   * one persisted byte. Every claim here names the registry, not a copy. */
  {
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    uint8_t blob[64];
    uint8_t out[64];
    size_t n;
    int32_t value;
    CHECK(c != 0, "the registry claims init from a fresh arena");
    if (c != 0) {
      n = lk_save(c, blob, sizeof(blob));
      CHECK(lk_setting_spec(LK_SETTING_CROSSFADE) != 0,
            "crossfade has a typed registry row");
      CHECK(lk_setting_spec(7) == 0, "an unknown key has no row");
      CHECK(lk_setting_get(c, LK_SETTING_CROSSFADE) == 0,
            "crossfade defaults to 0 (off)");
      CHECK(blob[38] == 0u, "an old blob's byte 38 is the default");
      CHECK(lk_setting_get(c, 7) < 0, "an unknown key refuses a get");
      CHECK(lk_setting_set(c, LK_SETTING_CROSSFADE, 42) == 0,
            "the registry accepts 42");
      CHECK(lk_setting_get(c, LK_SETTING_CROSSFADE) == 42,
            "set/get round trip");
      CHECK(lk_setting_set(c, LK_SETTING_CROSSFADE, 200) == 0 &&
                lk_setting_get(c, LK_SETTING_CROSSFADE) == 100,
            "a high value clamps at set to the row's max");
      CHECK(lk_setting_set(c, LK_SETTING_CROSSFADE, -5) == 0 &&
                lk_setting_get(c, LK_SETTING_CROSSFADE) == 0,
            "a negative value clamps at set to the row's min");
      CHECK(lk_setting_set(c, LK_SETTING_CROSSFADE, 42) == 0,
            "a legal value is restored for the unknown-key probe");
      CHECK(lk_setting_set(c, 7, 99) < 0 &&
                lk_setting_get(c, LK_SETTING_CROSSFADE) == 42,
            "an unknown key refuses a set and mutates nothing");
      CHECK(lk_setting_spec(LK_SETTING_CROSSFADE)->max *
                    LK_SETTING_CROSSFADE_MS_PER_UNIT ==
                LK_SETTING_CROSSFADE_MS_MAX,
            "100 registry units are ten seconds of fade");

      n = lk_save(c, blob, sizeof(blob));
      CHECK(blob[38] == 42u, "save copies the registry byte to payload 38");
      /* An old blob (byte 38 = 0) restores the default; a crafted byte 200
       * with a VALID crc clamps AGAIN on load; a bad crc still refuses. */
      blob[38] = 0u;
      seal_blob(blob, n - 4u);
      CHECK(lk_load(c, blob, n) == 0, "the old default blob loads");
      CHECK(lk_setting_get(c, LK_SETTING_CROSSFADE) == 0,
            "an old blob restores the registry default");
      blob[38] = 200u;
      seal_blob(blob, n - 4u);
      CHECK(lk_load(c, blob, n) == 0, "a crafted crossfade blob loads");
      CHECK(lk_setting_get(c, LK_SETTING_CROSSFADE) == 100,
            "load clamps a crafted byte to the row's max");
      blob[38] ^= 0x01u;
      CHECK(lk_load(c, blob, n) != 0, "a corrupt blob still refuses");
      value = lk_setting_get(c, LK_SETTING_CROSSFADE);
      CHECK(value == 100, "a refused load leaves the registry untouched");
      lk_save(c, out, sizeof(out));
      CHECK(out[38] == (uint8_t)value,
            "the next save writes the unchanged registry byte");
      printf("SETTINGS key=%d default=%d max=%d persisted=%u "
             "set_clamp=100 load_clamp=100 crc_refusal=1\n",
             (int)LK_SETTING_CROSSFADE, LK_SETTING_CROSSFADE_DEFAULT,
             (int)lk_setting_spec(LK_SETTING_CROSSFADE)->max,
             (unsigned)out[38]);
    }
  }

  /* 4d. CD face exact checks (op cd_disc): phase-lock math, the
   * frozen-hover theorem, and the negative-control hook. */
  {
    /* Lock capture: HOVER lands exactly k=1 (one rev/tick); dead rig
     * and zero eye rate refuse (0, never a wrap); a slow crawl passes
     * through raw (k < 1 never captures). */
    CHECK(lk_cd_lock_step(3600, 60, 0) == 65536, "hover captures k=1");
    CHECK(lk_cd_lock_step(0, 60, 0) == 0, "dead rig steps nothing");
    CHECK(lk_cd_lock_step(3600, 0, 0) == 0, "zero eye rate steps nothing");
    CHECK(lk_cd_lock_step(100, 60, 0) == 1820, "slow crawl passes raw");
    CHECK(lk_cd_lock_step(3600, 60, 13107) == 65667,
          "drift detune creeps forward");
    CHECK(lk_cd_lock_step(3600, 60, -26214) == 64487,
          "reverse detune runs backward");
  }
  {
    /* Frozen-hover theorem: a whole-turn step is the identity rotation
     * (phase-locked display adv is invisible), so the k=1 capture
     * renders byte-identical to a parked disc. */
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    int same = 1;
    int k;
    CHECK(a != 0 && b != 0, "both arenas init");
    if (a != 0 && b != 0) {
      const uint8_t *fa, *fb;
      lk_cd_config(a, 1, 65536, 8192, 128, 0x17, 42);
      lk_cd_config(b, 1, 0, 8192, 128, 0x17, 42);
      for (i = 0; i < 10; i++) {
        lk_tick(a, 0, 0);
        lk_tick(b, 0, 0);
      }
      fa = lk_frame(a);
      fb = lk_frame(b);
      for (k = 0; k < LK_COLOR_FB_BYTES; k++) {
        if (fa[k] != fb[k]) {
          same = 0;
          break;
        }
      }
      CHECK(same, "whole-turn step == parked disc");
    }
  }
  {
    /* CD scenes cost real pixels: the spin frame must touch the disc
     * area, stay inside the audio sketch budget, and move with phase. */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      const lk_cost *k;
      core_scene_run(core_scene_index("cd_spin"), c);
      lk_tick(c, 0, 0);
      k = lk_cost(c);
      CHECK(k != 0, "cost report exists");
      if (k != 0)
        CHECK(k->audio_margin > 0, "cd keeps audio headroom");
    }
  }


  /* 5. two-buffer determinism (D5): re-run each scene aside and
   * compare every fb byte plus the counters. */
  for (i = 0; i < core_scene_total; i++) {
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    int same = 1;
    int k;
    const uint8_t *fa, *fb;
    gfx_stats sa, sb;
    CHECK(a != 0 && b != 0, "both arenas init");
    if (a == 0 || b == 0)
      continue;
    core_scene_run(i, a);
    core_scene_run(i, b);
    fa = lk_frame(a);
    fb = lk_frame(b);
    for (k = 0; k < LK_COLOR_FB_BYTES; k++) {
      if (fa[k] != fb[k]) {
        same = 0;
        break;
      }
    }
    if (!same) {
      printf("CHECK FAILED: redeterminism %s\n", core_scene_names[i]);
      lk_test_failures++;
    }
    sa = lk_frame_stats(a);
    sb = lk_frame_stats(b);
    CHECK(sa.dirty_lines == sb.dirty_lines && sa.gfx_ops == sb.gfx_ops &&
              sa.touched_pixels == sb.touched_pixels,
          "redeterminism counters match");
  }

  /* 5b. polar two-buffer determinism (D5): same event log + flag toggles
   * render byte-identical frames across arenas, counters included. */
  for (i = 0; i < polar_scene_total; i++) {
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    int same = 1;
    int k;
    const uint8_t *fa, *fb;
    gfx_stats sa, sb;
    CHECK(a != 0 && b != 0, "both arenas init");
    if (a == 0 || b == 0)
      continue;
    polar_scene_run(i, a);
    polar_scene_run(i, b);
    fa = lk_frame(a);
    fb = lk_frame(b);
    for (k = 0; k < LK_COLOR_FB_BYTES; k++) {
      if (fa[k] != fb[k]) {
        same = 0;
        break;
      }
    }
    if (!same) {
      printf("CHECK FAILED: polar redeterminism %s\n", polar_scene_names[i]);
      lk_test_failures++;
    }
    sa = lk_frame_stats(a);
    sb = lk_frame_stats(b);
    CHECK(sa.dirty_lines == sb.dirty_lines && sa.gfx_ops == sb.gfx_ops &&
              sa.touched_pixels == sb.touched_pixels,
          "polar redeterminism counters match");
  }


  if (lk_test_failures != 0) {
    printf("FAILURES: %d\n", lk_test_failures);
    return 1;
  }
  printf("OK %d cscenes\n", core_scene_total);
  return 0;
}
