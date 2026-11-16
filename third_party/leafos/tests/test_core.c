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
#include "kestrel/kestrel.h"
#include "views.h"

/* Two full core arenas (struct + work + fb, see LK_CORE_ARENA_BYTES). */
static uint8_t g_arena1[LK_CORE_ARENA_BYTES];
static uint8_t g_arena2[LK_CORE_ARENA_BYTES];
static uint8_t g_blob[64];
static int g_failures = 0;

/* ASan detection, both spellings (clang feature test first): the fast-forward
 * proof below poisons the rows a cover must never read, and only an ASan build
 * can make that read fatal. Without ASan the block still runs, but its
 * guarantee is only "no crash" — the printed line says which it was. */
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define LK_TEST_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) && !defined(LK_TEST_ASAN)
#define LK_TEST_ASAN 1
#endif
#ifndef LK_TEST_ASAN
#define LK_TEST_ASAN 0
#endif
#if LK_TEST_ASAN
extern void __asan_poison_memory_region(void const volatile *addr, size_t size);
extern void __asan_unpoison_memory_region(void const volatile *addr,
                                          size_t size);
#endif

/* ── Cover art (P1.2) fixtures ───────────────────────────────────────────
 *
 * A 240x240 RGB222 cover is 57,600 B and the core's arena headroom is
 * ~13 KiB, so the cover NEVER enters core state: the core holds a pointer
 * and two ints and blits in place. Fixtures are file-scope so no 57 KB stack
 * frame exists under ASan. */
static uint8_t g_cover[240 * 240];
/* A guard-padded source for the fast-forward proof: the cover is bound at
 * +48000 (row 200), and the 200 rows BELOW it are poisoned under ASan. */
static uint8_t g_cover_pad[48000 + 240 * 240];

/* A recognisable, position-dependent pattern; low 6 bits only (bits 7..6 are
 * reserved in the RGB222 source byte and ignored by c_image). */
static void cover_fill(void) {
  int x, y;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      unsigned r = ((unsigned)x >> 5) & 3u;
      unsigned g = ((unsigned)y >> 5) & 3u;
      unsigned b = (((unsigned)x >> 3) ^ ((unsigned)y >> 3)) & 3u;
      g_cover[y * 240 + x] = (uint8_t)((r << 4) | (g << 2) | b);
    }
  }
}

/* Expected packed byte for one blitted source byte — DERIVED, not copied from
 * a run: c_image expands each 2-bit channel with lk_rgba_from222
 * (channel * 85, i.e. one of {0, 85, 170, 255}) and composites it opaque;
 * every one of those is an EXACT quantiser level (v*3 % 255 == 0) and the
 * ordered-dither path snaps exact levels, so the packed frame byte equals the
 * source byte's low six bits wherever the round aperture admits the pixel. */
static uint8_t cover_expect(uint8_t src_byte) {
  return (uint8_t)(src_byte & 0x3Fu);
}

/* The medallion snapshot's panel byte for texel (u, v) landing on panel pixel
 * (x, y). The snapshot is UNDITHERED RGB444 (2 B/texel, `(r << 8) | (g << 4) |
 * b` as u16 LE), so this decodes the texel BY HAND — nibble * 17, the inverse
 * of lk_image_put's (ch + 8) / 17 store — and then makes the ONE decision the
 * rotation makes for it: the frame writer's ordered dither at the DESTINATION
 * pixel. That is the property the dither move exists for (the phase is the
 * panel's, not the art's), restated here independently of src/radial.c. */
static uint8_t snap444_quant(const uint8_t *snap, int u, int v, int x, int y,
                             int dither) {
  const size_t at =
      ((size_t)v * (size_t)LK_MEDALLION_D + (size_t)u) * 2u;
  const uint32_t r = (uint32_t)(snap[at + 1u] & 15u) * 17u;
  const uint32_t g = (uint32_t)(snap[at] >> 4) * 17u;
  const uint32_t b = (uint32_t)(snap[at] & 15u) * 17u;
  return lk_color_quant_px(r, g, b, x, y, dither);
}

/* The 14 frame hashes this tree prints with nothing bound. The HOME screens
 * on the pie (boot/idle/rotate/tap/polar_enable) are the radial composition;
 * BROWSE is the cursor grid, PLAYING the quadrant face, and save_roundtrip
 * backdrop hash plus the chrome both non-HOME screens share. The two CD rows
 * switch the menu off (the face is the whole picture). The two CD rows are
 * skipped under LK_CD_PERTURB: that run is the parity gate's negative control
 * and is REQUIRED to move them.
 *
 * RE-MEASURED 2026-10-31 (v0.9.0) for two deliberate frame changes, in the
 * same pass as the wasm pin:
 *   - the backdrop is a SOLID background token (the old `lk_cpaint_gradient`
 *     wash is gone), which moves every row — including the BROWSE/backdrop
 *     hash and both CD scenes;
 *   - the selected sector and the selected bezel tick are the device ACCENT
 *     token instead of the fixed #FF5E00, which moves the HOME and polar rows
 *     (the accent is blue in the default profile).
 * The values are the runner's own printout, not hand-computed: re-pin by
 * running `build/leafos-core-tests` and copying SCENE/POLAR, never by
 * arithmetic.
 *
 * v0.12.0 (2026-11-01) moved the FIVE pie frames a third time for a palette
 * reason: the unselected sectors paint the BASE token instead of alternating
 * 52%/20% tints of SELECTION over BASE (RADIAL_OS §10, owner directive — a tint
 * is a fourth colour, and on a green Look it rendered as three unrelated
 * greens). Every frame that shows the ring moved; the five backdrop/CD frames
 * are unchanged, which is itself the check that the change is confined to the
 * item band.
 *
 * v0.13.0 (2026-11-06) moved BROWSE/PLAYING/CD frames a fourth time for two
 * navigation reasons, re-measured in the same pass as the wasm pin:
 *   - the 12 o'clock back bar (layers.c): one 13x3 SELECTION bar at the top
 *     bezel on every non-HOME screen, so BROWSE, PLAYING ("nowplay" scene),
 *     cd_hover and cd_spin all move while HOME/polar do not;
 *   - the hub hint is "BACK HIGH", not "HOLD BACK" (long-press no longer
 *     navigates): BROWSE and PLAYING move again for the same reason the bar
 *     moves them, which is itself the check that the hint is real ink.
 *
 * v0.13.0 (2026-11-06, second pass) moves the three PLAYING frames a fifth
 * time for the decided-look reason: PLAYING is no longer the bare CD face but
 * the quadrant composition (BASE medallion, SELECTION dividers, TEXT glyphs,
 * 64 px centre medallion; layers.c lk_playing_face). The CD ground stays, so
 * all three frames keep their CD dependence (k_core_scene_cd is unchanged),
 * and HOME/BROWSE/backdrop/polar frames do not move — the confinement check
 * that the quadrant ink lives on PLAYING only.
 *
 * MEDALLION FLIP (dead zone 38, cover by default, CD plate only on a rewind /
 * fast-forward hold; layers.c lk_playing_face) moves the same three PLAYING
 * frames a sixth time, re-measured in the same pass as the wasm pin:
 *   - at rest lk_cd_draw is not called, so `nowplay` (no cover, no hold) is
 *     the bare quadrant composition and is NO LONGER CD-dependent
 *     (k_core_scene_cd[nowplay] is 0 now): the perturbation control must not
 *     require it to move;
 *   - `cd_hover` / `cd_spin` hold the right quadrant before idling, so the
 *     plate is showing and both stay CD-dependent;
 *   - thicker dividers (3 px from r 39.6), recentered glyphs and the touched
 *     quadrant's SELECTION accent move every PLAYING pixel they touch.
 * HOME/BROWSE/backdrop/polar frames do not move again.
 *
 * SCRUB-PLATE CONFINEMENT + PANEL RIM moves the same three PLAYING frames a
 * seventh time, re-measured in the same pass as the wasm pin:
 *   - the plate is medallion-scale (LK_CD_SCRUB_R, cd.h: at the cover radius
 *     32, never panel scale), so `cd_hover` / `cd_spin` keep the plate but
 *     lose the full-panel rainbow — the rest of the panel is the quiet
 *     quadrant surface;
 *   - a quiet 2 px SELECTION rim at r 118..119 (the bezel outline's own
 *     weight, radial.c band_bezel) edges every PLAYING frame, rest or scrub,
 *     so the 240 px circle keeps its silhouette with the plate gone — which
 *     moves `nowplay` too.
 * HOME/BROWSE/backdrop/polar frames do not move a third time, which is the
 * confinement check that the rim lives on PLAYING only.
 *
 * ONE MEDALLION (52) moves every frame with a centre an eighth time,
 * re-measured in the same pass as the wasm pin:
 *   - the hub is 52, not 46 (boot/idle/rotate/tap/polar_enable/move), the
 *     ring starts at 52, and PLAYING's medallion + dividers + rim are 52 —
 *     so to_library/nowplay/cd_hover/cd_spin move for the geometry;
 *   - taps arm the touch scrim (tap_toggle, to_library, nowplay carry its
 *     ink: it holds 128 well past these scenes' short idles);
 *   - save_roundtrip and polar_roundtrip do NOT move: menu off, no touches,
 *     no ring — the backdrop is untouched, which is the confinement check
 *     that the medallion lives in the centre composition only.
 *
 * KESTREL CUT (six sectors, BROWSE grid, no LIBRARY) moves the nine frames
 * with a centre or a ring a tenth time, re-measured in the same pass as the
 * wasm pin:
 *   - HOME is kestrel's six sectors (back/browse/play/playlist/history/
 *     settings from kestrel_sector_angles, selected sector full accent,
 *     the rest dimmed, 1.2 deg gaps, dim spikes, verbatim table labels at
 *     r 103): boot/idle_60/rotate_cw/rotate_seam/tap_toggle/polar_enable/
 *     polar_rotate/polar_settle all move;
 *   - tap_toggle's log (TAP 0 = the back sector) is a refused back now, so
 *     the frame carries the visible refusal line instead of a transport
 *     toggle;
 *   - to_library's log (TAP 1 = the browse sector) lands on the BROWSE
 *     grid: 52 px tiles in the inscribed square, cursor SELECTION-full,
 *     the rest dimmed, honest holes — plus scrim, back bar and BACK HIGH;
 *   - nowplay/save_roundtrip/cd_hover/cd_spin/polar_roundtrip do NOT move:
 *     the PLAYING face, the backdrop and the CD plate are untouched, which
 *     is the confinement check that the cut lives in HOME + BROWSE only.
 *
 * STATUS BAND TO THE RING (the status line leaves the centre) moves NO
 * unbound frame an eleventh time — and that is the check: every committed
 * hash below is drawn with no face bound, and an unbound face lays out no
 * runs, so the relocated line draws nothing there. The frames that DO move
 * are font-bound ones: the bound PLAYING/PAUSED pins in check_playing_text
 * (the BACK HIGH hint moves from the hub line to the 65-degree band arc;
 * the rows do not move) and the wasm TEXT_BOUND_* pins in
 * tests/leafos.test.mjs. New coverage lives in tests/test_layers.c
 * (status-band-placement: the free arc per screen, the placed strings'
 * runs, band/disc/row/content disjointness, armed-vs-cleared wiring) and
 * tests/test_frame_golden.c (frame-golden-status: the re-baselined
 * font-bound per-screen frames).
 *
 * BARE APERTURE EDGE (the permanent rim outline is gone; the ring is drawn
 * only while the tap flash lives) moves the same nine unbound frames a
 * twelfth time, re-measured in the same pass as the wasm pin. WHAT MOVED is
 * one 1 px-wide circle and nothing else: rendering these scenes from HEAD and
 * from this tree and differencing the frames puts EVERY changed pixel in the
 * annulus r 117.32..118.60 around (120,120) — 726..742 px depending on the
 * screen (729 on the measured BROWSE frame, 742 on HOME) — and 0 px anywhere
 * else in the 240x240 frame. So:
 *   - boot/idle_60/tap_toggle/polar_enable (HOME, six-sector ring) and
 *     rotate_cw/rotate_seam/polar_rotate/polar_settle move for that ring;
 *   - to_library (BROWSE grid) moves for the same ring, drawn by radial.c
 *     band_bezel — the grid, tiles, scrim and chrome are byte-identical;
 *   - nowplay/save_roundtrip/cd_hover/cd_spin/polar_roundtrip do NOT move:
 *     PLAYING is the quadrant face, which draws no ring band, and the backdrop
 *     and the CD plate never carried the outline. That is the confinement
 *     check that the rim lived on the ring band only.
 * The values are the runner's own printout, not hand-computed: re-pin by
 * running `build/leafos-core-tests` and copying SCENE/POLAR, never by
 * arithmetic.
 *
 * THE PHANTOM VOLUME ARC (the status band's context arc reads the page's
 * declared `arc`, docs/SCREEN.md step 3's wiring half) moves THREE of these
 * ten frames a thirteenth time, and the three are exactly the ones whose
 * declared arc is not the volume:
 *   - to_library (BROWSE declares LK_ARC_NONE): the 90.35-degree volume arc
 *     the band painted out of `param = c->volume` is GONE. Measured against
 *     HEAD by differencing the two frames: 355 B differ, every one of them in
 *     the annulus r 115.4..117.6 around (120,120), 0 B anywhere else.
 *   - nowplay (PLAYING declares LK_ARC_SEEK, seek 0): the persistent volume
 *     arc is gone for the same reason; 350 B, same annulus, 0 B elsewhere.
 *   - cd_spin (PLAYING, the fast-forward hold's seek): the arc now shows the
 *     SEEK it declares instead of the volume it borrowed; 269 B, same
 *     annulus, 0 B elsewhere (the two arcs overlap where they are equal, so
 *     the symmetric difference is smaller than the arc).
 *   - cd_hover does NOT move, and that is the control: its seek arc was
 *     already on screen (the hold's LK_PARAM_TICKS window was still live), so
 *     the same value is painted by a different mechanism and the frame is
 *     byte-identical.
 * boot/idle_60/rotate_cw/rotate_seam/tap_toggle/save_roundtrip/polar_* do not
 * move either: HOME declares LK_ARC_VOLUME and keeps its arc, and the two
 * menu-off frames paint no band content that the arc sat on.
 *
 * RE-PINNED 2026-11-10 FOR THE BATTERY'S QUARTER ARC, and only to_library. The
 * band's SECOND arc — the battery, 12 o'clock counter-clockwise, a quarter
 * turn, layout.c lk_layer_ind — was unconditional, so a row declaring
 * LK_ARC_NONE still carried a 90.00-degree arc at r 117 even after af63570
 * removed the 90.35-degree volume one (WITH NO BATTERY SAMPLE, which is what
 * the browser has: no LK_EV_POWER, so the level is UNKNOWN and the hollow
 * placeholder is what drew). It is now gated on the same declaration
 * (lk_screen_declares_arc), so the four arc=none screens paint no value arc.
 * Measured on the WASM module (the artefact the browser and the device run),
 * BROWSE/PLAYLIST/HISTORY/SETTINGS: 353 differing bytes, every one in the
 * annulus r 115..118 around (120,120), 0 bytes outside r 120, and HOME +
 * PLAYING are BYTE-IDENTICAL (0 B) — the confinement control, because both
 * declare an arc and keep the battery. Values are the runner's printout below,
 * never arithmetic.
 *
 * RE-PINNED 2026-11-10 A FOURTEENTH TIME, FOR THE PLACEHOLDER'S REMOVAL — and
 * this is a DESIGN change, not confinement: layout.c no longer draws the
 * hollow quarter-arc it painted when a screen DECLARES an arc but no battery
 * sample exists, which is the browser's permanent state (no LK_EV_POWER). An
 * unknown level now draws NOTHING. So the frames that move are the ones that
 * were painting that placeholder — every scene whose row declares an arc —
 * and to_library is the ONE that does not: BROWSE declares LK_ARC_NONE, the
 * declaration branch already drew nothing there, and its hash is byte-
 * identical to the pin above. Thirteen of fourteen move; the exception is the
 * confinement control, and it is the same frame that proved the previous
 * battery change. Values are the runner's own SCENE/POLAR printout. */
/* RE-BASELINED 2026-11-10 (the fifteenth time), FOR THE HOME RING AS SKETCH
 * OPS — a DESIGN change, and the first one where the confinement control is a
 * BLOCK of the table rather than a single frame.
 *
 * src/screens/home/page.c is ONE `draw()` now: the six ring sectors are six
 * filled wedges (a thick stroked arc each, in the sector's own SELECTION ink)
 * and the six boundaries are stroked spokes, all emitted through the sketch
 * verbs into the core's ops buffer and flushed before the medallion and the
 * scrim (docs/API.md, include/leafos/leafos_sketch.h). The band fill it
 * replaces painted a per-pixel gap, a spike triangle and a slice wash, so every
 * frame that shows the ring moves — HOME's eight:
 *   boot, idle_60, polar_enable   0x700c1ef800c435f5 -> 0x838a9e281d055802
 *   rotate_cw, polar_rotate,
 *   polar_settle                  0xb7d3b0aff2802cfa -> 0x3edef64b7f52f0de
 *   rotate_seam                   0x42a57ac465ff948c -> 0xca4e8e4990641595
 *   tap_toggle                    0x4479829a223b8f8d -> 0x109b75d47c2e8e58
 *
 * RE-BASELINED AGAIN 2026-11-10, FOR THE BOUNDARY GAP (the sixteenth time, the
 * same eight frames). The wedges had no inset, so the arc's far-endpoint spoke
 * ran down every sector boundary in the sector's OWN ink — a bright radial
 * hairline where docs/RADIAL_OS.md §10 has a 0.6-degree wash gap and a dim
 * spike. src/screens/home/page.c lk_home_ring now insets each span by
 * LK_RADIAL_GAP_HALF_BAM at both ends, so the separator's spike ink is what the
 * boundary ray carries. tests/test_home_band_parity.c is the row that measures
 * it (old band painter and new wedge path, same model, diffed pixel by pixel):
 *   boot, idle_60, polar_enable   0x838a9e281d055802 -> 0x1cc201b9395554f7
 *   rotate_cw, polar_rotate,
 *   polar_settle                  0x3edef64b7f52f0de -> 0x72eae6312c3ed760
 *   rotate_seam                   0xca4e8e4990641595 -> 0x93b60e799f727b62
 *   tap_toggle                    0x109b75d47c2e8e58 -> 0x7fae15b52ac27137
 * THE SIX OTHER FRAMES DID NOT MOVE, in either re-baseline, and that is the
 * control this change is gated on: to_library 0x3dfe76fbdbe0ea44 (BROWSE, no
 * ring), nowplay 0x5f628cdc960e2036, cd_hover 0x54e453611e3ed5e6, cd_spin
 * 0x215d359e03119d9e (PLAYING, the legacy five passes), save_roundtrip
 * 0x7a0f8e153144c31e and polar_roundtrip 0x08065edaaa294f20 (HOME with the menu
 * off — the sketch emits no op at all there, so the wash + status band are
 * byte-identical). Values are the runner's own printout, never arithmetic. */
/* RE-BASELINED 2026-11-17, FOR THE WHEEL OVERLAY (the seventeenth time),
 * a DESIGN change: the 50% scrim is medallion-only now (one c_disc, r88 at
 * 120,120, r64 on BROWSE) instead of a full-screen 240x240 rect, and it
 * fades ONLY on a wheel turn that changes volume (HOME) or seek (PLAYING).
 * What moves is exactly the overlay's footprint or its stamp:
 *   - rotate_cw, rotate_seam, polar_rotate, polar_settle GAIN the disc
 *     (a rotate is a volume turn on HOME: ops +1, touched +~24k);
 *   - to_library, nowplay LOSE the arrival scrim (a tap navigates and
 *     stamps nothing: ops -1, touched down by the full-screen area);
 *   - cd_hover, cd_spin lose the hold's scrim (a hold stamps nothing);
 *   - save_roundtrip gains the disc (its log rotates on HOME) with an
 *     unchanged frame hash (the disc over dark wash quantises to the same
 *     panel bytes);
 *   - boot, idle_60, tap_toggle, polar_enable, polar_roundtrip do NOT
 *     move: no wheel turn, no overlay. That is the confinement control.
 * The bound synthetic pins move with nowplay (the same log, bound):
 * playing 0xee965981c2038bfb -> 0x8e46263595449965, paused
 * 0x99a1353004ecf4c1 -> 0xe5beab6c976ab9c3. Values are the runner's own
 * SCENE/POLAR and TEXTPLAYING printout, never arithmetic. */
/* THE 14 UNBOUND SCENE HASHES ARE NOT HERE ANY MORE. They are the SCE_SCENE /
 * SCE_POLAR rows in tests/scenes_expect.c — one row per scene, carrying the op
 * stream, the frame the steps draw, and the work numbers (gfx_ops,
 * touched_pixels) this file used to print but nobody pinned. The history above
 * is why those numbers are what they are; the table is where they are. A row
 * that moves fails BY SCENE NAME below, and nothing in this file can re-baseline
 * one. */
/* Which SCENES render the CD face, so the perturbation negative control skips
 * them. `nowplay` is the PLAYING scene at REST (renamed NOW PLAY -> PLAYING
 * 2026-11-06; the scene id stays `nowplay` so the wasm parity log is
 * untouched): since the medallion flip the resting face never calls lk_cd_draw,
 * so `nowplay` is perturb-INVARIANT and this row must say 0 — requiring it to
 * move would be the control crying wolf. `cd_hover` / `cd_spin` hold the
 * fast-forward quadrant before idling, so the plate is showing and both stay
 * CD-dependent exactly like before. */
static const int k_core_scene_cd[10] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1};

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s\n", (msg));                                     \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

/* ══ THE DESIGN-GOLDENS SWITCH (LEAFOS_DESIGN_GOLDENS) ═════════════════════
 *
 * The same switch, and the same tokens, as tests/test_frame_golden.c and
 * tests/leafos.test.mjs; docs/SCREEN.md states the convention once.
 *
 * WHAT IT EXCUSES HERE: the composition pins — the 14 unbound scene hashes
 * and the two bound PLAYING/PAUSED frames. Those are the pins a redesign
 * MOVES, and re-baselining them is a deliberate act in the commit that changes
 * the design. WHERE THEY LIVE NOW: every one of those numbers is a SCE_DESIGN
 * row in tests/scenes_expect.c, which is also where the two bound pins are
 * named; this file reads them and never carries a copy.
 *
 * WHAT IT NEVER EXCUSES, because they live in `--gate status` and never look
 * at this switch: the unbound D5 "two runs agree" comparisons, the per-scene
 * generic invariants (aperture, ground coverage, flush edge, dirty_lines),
 * the text-playing PROPERTIES (band/hub/tab partition, PAUSED ending left of
 * PLAYING), pack persistence, the user image, seam and kestrel checks, and
 * the CD perturb negative control.
 *
 * HOW IT IS VISIBLE: ctest's own skip primitive. The pins are their own row
 * (`golden-frames-core`, --gate design) carrying SKIP_RETURN_CODE 77 in
 * CMakeLists.txt; switched on, this binary returns 77, ctest records the row
 * Skipped and counts it in its DEFAULT summary. Printing to stdout from a
 * passing row is what ctest discards, and is why the previous attempt failed.
 *
 * THE TOKEN PARSER IS NOT HERE ANY MORE: tests/scenes_expect.c owns it once
 * (sce_design_goldens_on), together with the per-row and per-gate answers, so
 * the four binaries that used to restate the same 40 lines cannot drift. */
#define LK_DESIGN_SKIP_EXIT 77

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
   * property below is conditional on it (a saturated gauge closes the ring) and
   * tests/leafos.test.mjs mirrors this same rule from this same line. */
  printf("%sPROP %s screen=%d menu=%d arc=%d ground=%d share=%d/%d lit=%d "
         "max_r2=%d edge_buckets=%d rim_lit=%d rim_buckets=%d/%d outside=%d\n",
         kind, name, (int)c->screen, (int)c->menu_polar,
         (int)lk_screen_arc_value(c), (int)p.ground, p.ground_px, p.aperture_px,
         p.lit, p.max_lit_r2, p.edge_buckets, p.rim_lit, p.rim_buckets,
         SCENE_BUCKETS, p.outside_nonzero);
  CHECK(p.outside_nonzero == 0,
        "nothing is painted outside the 240 px aperture");
  CHECK(p.ground_px * 5 >= p.aperture_px * 2,
        "the frame has a ground covering >= 40% of the aperture, so ink is "
        "measurable against it");
  CHECK(p.max_lit_r2 >= (int)(LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT),
        "the composition is flush at the display edge");
  if (c->screen == (uint8_t)LK_SCREEN_HOME && c->menu_polar != 0) {
    /* Only where the ring is ON SCREEN: a menu-off scene (save_roundtrip,
     * polar_roundtrip) draws no ring at all, and the band's outer edge is then
     * the status band's arcs — that is the documented off state, not a rim
     * regression. */
    CHECK(p.edge_buckets == SCENE_BUCKETS,
          "the item ring is flush at the display edge: its outer two pixels are "
          "lit in every clock bucket");
  }
  if (c->screen == (uint8_t)LK_SCREEN_PLAYING) {
    CHECK(p.rim_buckets == SCENE_BUCKETS,
          "PLAYING carries its panel silhouette: the bezel annulus is a full "
          "circle");
  } else if (lk_screen_arc_value(c) >= 255) {
    /* SATURATED: THE RING IS SUPPOSED TO CLOSE, and this is the assertion the
     * half-turn cap could never have failed. The status ring is a gauge over
     * the whole turn (`LK_TURN * param / 255` in src/screens/layout.c), so the
     * top of the range is a full circle by construction — 359.99 deg, all 24
     * clocks — while a MID-RANGE value is asserted to stay open just below.
     * Both halves are needed: the <= 20 arm catches a permanent outline (the
     * r 118 px that was removed), and this arm catches a gauge that silently
     * stops short of a turn, which is exactly the defect that shipped as "the
     * ring only draws to 180 degrees" (measured before this change: volume 255
     * swept 12 o'clock -> 6 o'clock, 90.0 deg of clock, 13 buckets). A
     * saturated parameter that does not close the ring is a REGRESSION, not a
     * quieter picture, so this is an equality and not a ceiling. */
    CHECK(p.rim_buckets == SCENE_BUCKETS,
          "a saturated parameter CLOSES the status ring: the bezel annulus is "
          "a full circle at volume/seek 255");
  } else {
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

/* TEST 1 — UNBOUND = UNCHANGED (the regression guard).
 *
 * Run every committed scene with NOTHING bound and require the frame hash to
 * equal what this tree shipped before cover art existed, plus that two
 * independent cores agree. This is the hard "additive" requirement: an
 * unbound lk_draw must not touch the canvas beyond the pre-existing wash and
 * layers. CD rows are exempt under the negative-control build. */
static void check_unbound_baseline(int perturb, int compare) {
  int i;
  int matched = 0;
  int expected = 0;
  for (i = 0; i < core_scene_total; i++) {
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    uint64_t ha;
    const sce_expect *want = sce_expect_scene((int)SCE_GROUP_SCENE_CORE, i);
    CHECK(a != 0 && b != 0, "both arenas init for the unbound baseline");
    CHECK(want != 0, "the table has a row for this core scene index");
    if (a == 0 || b == 0 || want == 0)
      continue;
    core_scene_run(i, a);
    core_scene_run(i, b);
    ha = lk_frame_hash(a);
    CHECK(ha == lk_frame_hash(b), "unbound: two runs agree (D5)");
    if (k_core_scene_cd[i] != 0 && perturb != 0)
      continue;
    expected++;
    if (compare == 0) {
      /* A DESIGN pin, and this row (--gate status) leaves it to the
       * golden-frames-core row, which is the one ctest can record Skipped. */
      printf("  GOLDEN %s frame=0x%016llx (design pin: compared in the "
             "golden-frames-core row)\n",
             core_scene_names[i], (unsigned long long)ha);
    } else {
      /* THE ROW, NOT A COPY: the frame AND the two work numbers the runner
       * prints are recorded in tests/scenes_expect.c and asserted here, so a
       * scene whose cost moves fails by name even when its frame does not. */
      gfx_stats s = lk_frame_stats(a);
      if (ha == want->frame)
        matched++;
      else
        printf("  unbound baseline MISS %s got 0x%016llx want 0x%016llx\n",
               want->name, (unsigned long long)ha,
               (unsigned long long)want->frame);
      CHECK(ha == want->frame, "unbound frame matches the table's row");
      if (s.gfx_ops != want->gfx_ops || s.touched_pixels != want->touched_pixels)
        printf("  unbound work MISS %s gfx_ops=%d want=%d touched=%d want=%d\n",
               want->name, s.gfx_ops, want->gfx_ops, s.touched_pixels,
               want->touched_pixels);
      CHECK(s.gfx_ops == want->gfx_ops,
            "the scene's op count is the table's committed number");
      CHECK(s.touched_pixels == want->touched_pixels,
            "the scene's touched-pixel count is the table's committed number");
    }
  }
  for (i = 0; i < polar_scene_total; i++) {
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    uint64_t ha;
    const sce_expect *want = sce_expect_scene((int)SCE_GROUP_SCENE_POLAR, i);
    CHECK(a != 0 && b != 0, "both arenas init for the unbound polar baseline");
    CHECK(want != 0, "the table has a row for this polar scene index");
    if (a == 0 || b == 0 || want == 0)
      continue;
    polar_scene_run(i, a);
    polar_scene_run(i, b);
    ha = lk_frame_hash(a);
    CHECK(ha == lk_frame_hash(b), "unbound polar: two runs agree (D5)");
    expected++;
    if (compare == 0) {
      printf("  GOLDEN %s frame=0x%016llx (design pin: compared in the "
             "golden-frames-core row)\n",
             polar_scene_names[i], (unsigned long long)ha);
    } else {
      gfx_stats s = lk_frame_stats(a);
      if (ha == want->frame)
        matched++;
      else
        printf("  unbound baseline MISS %s got 0x%016llx want 0x%016llx\n",
               want->name, (unsigned long long)ha,
               (unsigned long long)want->frame);
      CHECK(ha == want->frame, "unbound polar frame matches the table's row");
      if (s.gfx_ops != want->gfx_ops || s.touched_pixels != want->touched_pixels)
        printf("  unbound work MISS %s gfx_ops=%d want=%d touched=%d want=%d\n",
               want->name, s.gfx_ops, want->gfx_ops, s.touched_pixels,
               want->touched_pixels);
      CHECK(s.gfx_ops == want->gfx_ops,
            "the polar scene's op count is the table's committed number");
      CHECK(s.touched_pixels == want->touched_pixels,
            "the polar scene's touched-pixel count is the table's committed "
            "number");
    }
  }
  printf("COVER unbound_baseline matched=%d expected=%d perturb=%d\n", matched,
         expected, perturb);
}

/* ── Text layout (docs/GLYPH_RUN.md) ──────────────────────────────────────
 *
 * The layout engine (src/text.c) turns a string + a metrics table into
 * positioned glyph runs. There is no font compiler in this tree yet, so the
 * table below is a FIXTURE in the SHAPE the compiler emits (PP Neue Montreal
 * Book: upm 1000, ascent 958, descent -242): its glyphs, the em dash's wide
 * advance, and a two-pair kern table (A+V, V+a) that the sorted search has to
 * choose between — plus a second record with NO kern table, because the real
 * face keeps its 2691 pairs in GPOS and a zero-pair face must pass through.
 * The generated table is bound by pointer: nothing in src/text.c changes.
 *
 * The fixture is ALSO the parity fixture: every glyph and kern is printed as a
 * TMETRIC/TGLYPH/TKERN line, and tests/leafos.test.mjs writes exactly those
 * numbers into the wasm module's linear memory. One table, two backends, no
 * second definition that could drift.
 *
 * Gate map (GLYPH_RUN §5):
 *   text-run-golden      TGOLDEN  (FNV-1a over the run bytes; pinned in node)
 *   text-run-kerning     TKERNCHK (A+V kerned vs a non-pair's plain sum)
 *   text-run-integer     TINTEGER (on-panel placements, plus no-wrap off-panel)
 *   text-run-rotate      TROTATE  (indices/advances held, placement moved)
 *   text-run-generation  TGEN     (relayout bumps, reads do not)
 *   text-run-parity      TLOG     (raw run bytes, replayed in wasm by node)
 */
static const sepia_glyph_t k_font_glyphs[] = {
    /* codepoint, adv_fu, bear_x_fu, bear_y_fu, atlas_x, atlas_y, w_px, h_px,
     * atlas_index, flags, reserved — the 16 B record the font compiler emits
     * (PP Neue Montreal Book, upm 1000, ascent 958, descent -242), narrowed to
     * what LAYOUT reads (its cells are zero: this fixture measures advances,
     * not pixels — the raster gates use their own synthetic table).
     * atlas_index is the position in the atlas descriptor's glyph array, which
     * is ordered by ASCENDING CODEPOINT — so this array is sorted by codepoint
     * and the indices run 0..17 in order. A generated header drops in as is.
     * The em dash (U+2014) is the WIDE glyph: adv 1081 makes the §3 numerator
     * exceed int32 at em 32, which is the overflow this fixture exists to
     * catch (see the em-dash case below). */
    {32u, 260, 0, 0, 0, 0, 0, 0, 0u, 0u, 0u},        /* space  */
    {65u, 640, 10, -714, 0, 0, 0, 0, 1u, 1u, 0u},    /* A      */
    {66u, 620, 45, -714, 0, 0, 0, 0, 2u, 1u, 0u},    /* B      */
    {67u, 660, 30, -714, 0, 0, 0, 0, 3u, 1u, 0u},    /* C      */
    {69u, 560, 45, -714, 0, 0, 0, 0, 4u, 1u, 0u},    /* E      */
    {76u, 540, 45, -714, 0, 0, 0, 0, 5u, 1u, 0u},    /* L      */
    {79u, 700, 25, -714, 0, 0, 0, 0, 6u, 1u, 0u},    /* O      */
    {83u, 600, 30, -714, 0, 0, 0, 0, 7u, 1u, 0u},    /* S      */
    {86u, 620, 8, -714, 0, 0, 0, 0, 8u, 1u, 0u},     /* V      */
    {87u, 900, 10, -714, 0, 0, 0, 0, 9u, 1u, 0u},    /* W      */
    {97u, 540, 30, -517, 0, 0, 0, 0, 10u, 1u, 0u},   /* a      */
    {101u, 530, 30, -517, 0, 0, 0, 0, 11u, 1u, 0u},  /* e      */
    {105u, 250, 20, -730, 0, 0, 0, 0, 12u, 1u, 0u},  /* i      */
    {108u, 250, 20, -730, 0, 0, 0, 0, 13u, 1u, 0u},  /* l      */
    {110u, 570, 30, -517, 0, 0, 0, 0, 14u, 1u, 0u},  /* n      */
    {111u, 570, 30, -517, 0, 0, 0, 0, 15u, 1u, 0u},  /* o      */
    {118u, 530, 8, -517, 0, 0, 0, 0, 16u, 1u, 0u},   /* v      */
    {8212u, 1081, 0, -494, 0, 0, 0, 0, 17u, 1u, 0u}  /* em dash U+2014 */
};

/* Sorted by (left << 16 | right) — the search key src/text.c builds. A KERN
 * table is optional in the artefact (the real face has none: its kerning is
 * GPOS), so the fixture carries two pairs to exercise the search AND a second
 * font record below carries none, to exercise the pass-through. */
static const sepia_kern_t k_font_kerns[] = {
    {65u, 86u, -40}, /* A V: the classic clash pair */
    {86u, 97u, -30}, /* V a */
};

static const sepia_font_t k_font = {
    k_font_glyphs,
    k_font_kerns,
    (uint32_t)(sizeof(k_font_glyphs) / sizeof(k_font_glyphs[0])),
    (uint32_t)(sizeof(k_font_kerns) / sizeof(k_font_kerns[0])),
    1000, /* upm: the real face's design grid — the one divisor */
    958,  /* ascender_fu, above the baseline */
    -242, /* descender_fu, below it */
    0,    /* linegap_fu */
    1024, /* pxrange_q8: MSDF range 4 px (the sampler's) */
    32,   /* bake_px: the atlas' em size (the sampler's divisor) */
    {0, 0, 0} /* reserved */
};

/* The same face with NO kern table at all: a legal shape (GPOS faces emit one
 * after baking, but a face with no pairs is just a count of 0), which must lay
 * out exactly as the plain sums and must never dereference a NULL array. */
static const sepia_font_t k_font_nokern = {
    k_font_glyphs,
    0,
    (uint32_t)(sizeof(k_font_glyphs) / sizeof(k_font_glyphs[0])),
    0,
    1000,
    958,
    -242,
    0,
    1024,
    32,
    {0, 0, 0}
};

/* FNV-1a 64 over the RAW run bytes: the parity hash of GLYPH_RUN §3. */
static uint64_t text_hash_runs(const lk_core *c) {
  const lk_glyph_run_t *r = lk_text_runs(c);
  int n = lk_text_run_count(c);
  const uint8_t *p = (const uint8_t *)(const void *)r;
  size_t nbytes = (size_t)n * sizeof(lk_glyph_run_t);
  uint64_t h = 14695981039346656037ull;
  size_t i;
  if (r == 0)
    return h;
  for (i = 0; i < nbytes; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ull;
  }
  return h;
}

static void text_hex_into(char *dst, const uint8_t *p, size_t n) {
  static const char k_nib[16] = {'0', '1', '2', '3', '4', '5', '6', '7',
                                 '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
  size_t i;
  for (i = 0; i < n; i++) {
    dst[2 * i] = k_nib[(p[i] >> 4) & 0x0Fu];
    dst[2 * i + 1] = k_nib[p[i] & 0x0Fu];
  }
  dst[2 * n] = '\0';
}

/* Copy the current run array out, so a second layout cannot overwrite the
 * thing under test. Returns the count (0 on a NULL core / NULL runs). */
static int text_snap(const lk_core *c, lk_glyph_run_t *dst) {
  const lk_glyph_run_t *r = lk_text_runs(c);
  int n = lk_text_run_count(c);
  int i;
  if (r == 0 || n < 0)
    return 0;
  for (i = 0; i < n; i++)
    dst[i] = r[i];
  return n;
}

static void check_text_layout(void) {
  enum { RUNBYTES = (int)sizeof(lk_glyph_run_t) };
  static lk_glyph_run_t snap0[LK_TEXT_MAX_RUNS];
  static lk_glyph_run_t snap1[LK_TEXT_MAX_RUNS];
  static char hstr[2 * 64 + 1];
  static char hruns[2 * LK_TEXT_MAX_RUNS * (int)sizeof(lk_glyph_run_t) + 1];
  lk_core *c;
  int n;
  int i;
  uint32_t g1;
  uint32_t g2;
  uint64_t hgold;

  c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "arena init for text layout");
  if (c == 0)
    return;

  /* The arena arithmetic this change has to keep alive: lk_core (run array
   * included) + work + fb must still fit LK_CORE_ARENA_BYTES, which
   * src/draw.c static-asserts. Printed so the headroom is reportable. */
  printf("TEXT headroom=%d sizeof_core=%d run_cap=%d run_bytes=%d "
         "arena=%d\n",
         (int)((size_t)LK_CORE_ARENA_BYTES - sizeof(lk_core) -
               (size_t)LK_COLOR_WORK_BYTES - (size_t)LK_COLOR_FB_BYTES),
         (int)sizeof(lk_core), (int)LK_TEXT_MAX_RUNS,
         (int)(LK_TEXT_MAX_RUNS * (int)sizeof(lk_glyph_run_t)),
         (int)LK_CORE_ARENA_BYTES);

  /* The fixture, announced: node writes these numbers into wasm memory. */
  printf("TMETRIC upm=%d nglyph=%u nkern=%u ascender=%d descender=%d "
         "pxrange=%d bake=%d linegap=%d stride=%d\n",
         (int)k_font.upm, (unsigned)k_font.glyph_count,
         (unsigned)k_font.kern_count, (int)k_font.ascender_fu,
         (int)k_font.descender_fu, (int)k_font.pxrange_q8,
         (int)k_font.bake_px, (int)k_font.linegap_fu,
         (int)sizeof(sepia_glyph_t));
  for (i = 0; i < (int)k_font.glyph_count; i++)
    printf("TGLYPH cp=%u adv=%d bx=%d by=%d ax=%d ay=%d w=%d h=%d atlas=%u "
           "fl=%u\n",
           (unsigned)k_font_glyphs[i].codepoint,
           (int)k_font_glyphs[i].adv_fu, (int)k_font_glyphs[i].bear_x_fu,
           (int)k_font_glyphs[i].bear_y_fu, (int)k_font_glyphs[i].atlas_x,
           (int)k_font_glyphs[i].atlas_y, (int)k_font_glyphs[i].w_px,
           (int)k_font_glyphs[i].h_px,
           (unsigned)k_font_glyphs[i].atlas_index,
           (unsigned)k_font_glyphs[i].flags);
  for (i = 0; i < (int)k_font.kern_count; i++)
    printf("TKERN l=%u r=%u adv=%d\n", (unsigned)k_font_kerns[i].left_cp,
           (unsigned)k_font_kerns[i].right_cp, (int)k_font_kerns[i].kern_fu);

  /* ── NO METRICS, NO RUNS (never a guess) ── */
  {
    lk_core *u = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    CHECK(u != 0, "second arena init for the unbound-metrics check");
    if (u != 0) {
      uint64_t h0 = lk_frame_hash(u);
      int r1 = lk_text_layout(u, "AV Wave", 7, 12, 180, 24, 0u, 3u);
      int r2;
      CHECK(r1 == 0, "an unbound core lays out 0 runs");
      CHECK(lk_text_run_count(u) == 0, "an unbound core leaves the count at 0");
      CHECK(lk_frame_hash(u) == h0,
            "layout draws NOTHING: the frame is byte-identical");
      lk_text_bind_metrics(u, 0);
      r2 = lk_text_layout(u, "AV Wave", 7, 12, 180, 24, 0u, 3u);
      CHECK(r2 == 0, "binding NULL unbinds: still 0 runs");
      /* Bind rejections leave the previous binding untouched. */
      {
        sepia_font_t bad = k_font;
        bad.upm = 0;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == 0, "upm == 0 is rejected (the one divisor)");
        lk_text_bind_metrics(u, &k_font);
        CHECK(u->text_metrics == &k_font, "the fixture binds");
        bad = k_font;
        bad.upm = -2048;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == &k_font,
              "a negative upm is rejected and the binding survives");
        /* The upper bound is a REFUSAL, not a clamp: above LK_TEXT_UPM_MAX one
         * font unit is finer than a Q16 quantum, so the conversion would drop
         * real advance instead of reporting it. */
        bad = k_font;
        bad.upm = LK_TEXT_UPM_MAX + 1;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == &k_font,
              "an upm above the Q16 bound is rejected and the binding survives");
        bad.upm = LK_TEXT_UPM_MAX;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics != 0 && u->text_metrics != &k_font,
              "the finest representable upm is accepted");
        lk_text_bind_metrics(u, &k_font);
        CHECK(u->text_metrics == &k_font, "the fixture binds again");
        bad = k_font;
        bad.kerns = 0; /* count without an array */
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == &k_font,
              "a kern count with a NULL array is rejected");
        bad = k_font;
        bad.glyphs = 0;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == &k_font,
              "a glyph count with a NULL array is rejected");
        /* Out-of-range em is refused, not clamped: em_q8 is the authority. */
        CHECK(lk_text_layout(u, "AV", 2, 10, 10, 0, 0u, 1u) == 0,
              "em 0 lays out nothing");
        CHECK(lk_text_layout(u, "AV", 2, 10, 10, LK_TEXT_EM_PX_MAX + 1, 0u,
                             1u) == 0,
              "an em that cannot fit em_q8 lays out nothing");
        printf("TEXTUNBOUND runs=%d\n", lk_text_run_count(u));
      }
    }
  }

  lk_text_bind_metrics(c, &k_font);
  CHECK(c->text_metrics == &k_font, "the fixture binds on the main core");
  CHECK(lk_text_generation(c) == 1u, "bind bumps the generation");

  /* ── gate: text-run-golden ── */
  n = lk_text_layout(c, "AV Wave", 7, 12, 180, 32, 0u, 3u);
  CHECK(n == 7, "the golden string lays out 7 runs");
  CHECK(lk_text_run_count(c) == n, "run count matches the return value");
  for (i = 0; i < n; i++) {
    const lk_glyph_run_t *r = lk_text_runs(c);
    printf("TPOS i=%d atlas=%u x=%d y=%d fx=%u fy=%u angle=%u em_q8=%u "
           "color=%u flags=%u\n",
           i, (unsigned)r[i].atlas_index, (int)r[i].x, (int)r[i].y,
           (unsigned)r[i].frac_x, (unsigned)r[i].frac_y,
           (unsigned)r[i].angle_bam16, (unsigned)r[i].em_q8,
           (unsigned)r[i].color, (unsigned)r[i].flags);
  }
  hgold = text_hash_runs(c);
  text_hex_into(hstr, (const uint8_t *)"AV Wave", 7u);
  printf("TGOLDEN str=%s em=32 x=12 y=180 ang=0 col=3 runs=%d "
         "hash=0x%016llx\n",
         hstr, n, (unsigned long long)hgold);

  /* ── gate: text-run-kerning ──
   * At upm 1000 and em 200 (of a 255 px ceiling) the kern is a whole pixel of
   * advance: A+V kerns by -40 fu (= -8 px at 200/1000), so V's pen is
   * trunc((640-40)*200/1000) = 120 px from A's, against trunc(640*200/1000) =
   * 128 px for a pair the table does not name (A+O). The expected values are
   * DERIVED here, not read back from the engine. */
  {
    lk_glyph_run_t av[LK_TEXT_MAX_RUNS];
    lk_glyph_run_t ao[LK_TEXT_MAX_RUNS];
    int nav = 0;
    int nao = 0;
    int adv_kerned = -1;
    int adv_plain = -1;
    CHECK(lk_text_layout(c, "AV", 2, 0, 100, 200, 0u, 1u) == 2,
          "AV lays out 2 runs");
    nav = text_snap(c, av);
    CHECK(lk_text_layout(c, "AO", 2, 0, 100, 200, 0u, 1u) == 2,
          "AO lays out 2 runs");
    nao = text_snap(c, ao);
    if (nav == 2 && nao == 2) {
      adv_kerned = (int)av[1].x - (int)av[0].x;
      adv_plain = (int)ao[1].x - (int)ao[0].x;
    }
    CHECK(adv_kerned == (640 - 40) * 200 / 1000,
          "AV advances by adv(A)+kern (derived: (640-40)*200/1000 == 120)");
    CHECK(adv_plain == 640 * 200 / 1000,
          "a non-pair advances by the plain sum (640*200/1000 == 128)");
    CHECK(adv_kerned < adv_plain, "the A+V kern actually pulls the pair in");
    printf("TKERNCHK pair=AV kerned=%d plain=%d kern_fu=%d nonpair=AO "
           "nonpair_adv=%d\n",
           adv_kerned, adv_plain, -40, adv_plain);
  }

  /* ── a face with NO kern table is a pass-through, not an error ──
   * The real face carries no `kern` table (its 2691 pairs live in GPOS), so a
   * count of 0 with a NULL array has to be the ordinary case: same glyphs,
   * same advances, no dereference. */
  {
    lk_core *u = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    CHECK(u != 0, "arena init for the no-kern pass-through");
    if (u != 0) {
      lk_glyph_run_t nk[LK_TEXT_MAX_RUNS];
      int nn = 0;
      int d = -1;
      lk_text_bind_metrics(u, &k_font_nokern);
      CHECK(u->text_metrics == &k_font_nokern, "a face with no kerns binds");
      CHECK(lk_text_layout(u, "Va", 2, 0, 100, 200, 0u, 1u) == 2,
            "Va lays out 2 runs with no kern table");
      nn = text_snap(u, nk);
      if (nn == 2)
        d = (int)nk[1].x - (int)nk[0].x;
      CHECK(d == 620 * 200 / 1000,
            "with no kern table V advances by the plain sum (620*200/1000)");
      printf("TEXTNOKERN nkern=0 adv=%d plain=%d\n", d, 620 * 200 / 1000);
    }
  }

  /* ── the §3 OVERFLOW regression (the corrected conversion) ──
   * The font compiler's face: upm 1000, em dash adv 1081 fu. At em 32 the §3
   * numerator is 1081 * 32 * 65536 = 2,267,021,312, which EXCEEDS INT32_MAX
   * (2,147,483,647) — an int32 implementation of `fu * (em_px << 16)` wraps
   * and emits a garbage pen. The 64-bit form truncates to px_q16 = 2,267,021
   * (34.592 px), so the run after the em dash must sit exactly 34 whole pixels
   * right of the origin. That single position is the regression test. */
  {
    long long num = 1081LL * 32LL * 65536LL;
    long long q16 = num / 1000LL;
    CHECK(num == 2267021312LL, "the em-dash numerator is 2,267,021,312");
    CHECK(num > 2147483647LL, "that numerator overflows int32 (the bug)");
    CHECK(q16 == 2267021LL, "64-bit truncation gives px_q16 2,267,021");
    CHECK(q16 / 65536LL == 34LL, "px_q16 2,267,021 is 34 whole pixels");
    n = lk_text_layout(c, "\xe2\x80\x94" "A", 4, 10, 100, 32, 0u, 1u);
    CHECK(n == 2, "the em dash and A lay out 2 runs");
    CHECK(n == 2 && lk_text_runs(c)[1].x == 10 + 34,
          "the glyph after the em dash sits 34 px along, not a wrapped pen");
    printf("TEXTEMDASH fu=1081 em=32 num=2267021312 px_q16=2267021 px=34 "
           "overflows_int32=1\n");
  }

  /* ── gate: text-run-integer ── */
  {
    const lk_glyph_run_t *r;
    int in_panel = 1;
    int monotone = 1;
    int past_edge = 0;
    n = lk_text_layout(c, "AV Wave", 7, 12, 180, 32, 0u, 3u);
    r = lk_text_runs(c);
    for (i = 0; i < n; i++) {
      if (r[i].x < 0 || r[i].x >= LK_COLOR_W || r[i].y < 0 ||
          r[i].y >= LK_COLOR_H)
        in_panel = 0;
      if (r[i].flags != 0u || r[i].em_q8 != (uint16_t)(32 * 256))
        in_panel = 0;
    }
    printf("TINTEGER case=golden runs=%d in_panel=%d\n", n, in_panel);
    CHECK(in_panel, "every golden run is inside the panel, flags 0, em_q8 set");

    /* The SAME string placed so its tail runs off the right edge: layout must
     * emit every run (the BACKEND clips) and must never wrap a position. */
    n = lk_text_layout(c, "AV Wave", 7, 200, 180, 32, 0u, 3u);
    r = lk_text_runs(c);
    for (i = 0; i < n; i++) {
      if (r[i].x < 0)
        monotone = 0;
      if (i > 0 && r[i].x <= r[i - 1].x)
        monotone = 0;
      if (r[i].x >= LK_COLOR_W)
        past_edge = 1;
    }
    printf("TINTEGER case=offpanel runs=%d in_panel=0 monotone=%d "
           "past_edge=%d\n",
           n, monotone, past_edge);
    CHECK(n == 7, "an off-panel placement still emits every run");
    CHECK(monotone, "off-panel x values stay ordered and non-negative");
    CHECK(past_edge, "layout does NOT clip: a run past 240 is the backend's");
    CHECK(r != 0 && r[n - 1].x > 0, "the last run did not wrap negative");
  }

  /* ── gate: text-run-rotate ──
   * A quarter turn of the PLACEMENT about the text origin: same glyphs, same
   * advances, different positions. cos(16384) is exactly 0 in the committed
   * table, so every rotated run's x is the origin x, exactly — an assertion
   * with no tolerance in it. The advances survive as the y steps, which the
   * Q15-sampled table can move by at most 1 px. */
  {
    int n0;
    int nr;
    int same_glyphs = 1;
    int moved = 0;
    int advances_ok = 1;
    int x_exact = 1;
    n0 = lk_text_layout(c, "AV Wave", 7, 12, 100, 32, 0u, 3u);
    n0 = text_snap(c, snap0);
    nr = lk_text_layout(c, "AV Wave", 7, 12, 100, 32, 16384u, 3u);
    nr = text_snap(c, snap1);
    CHECK(n0 == nr, "rotation changes no run count");
    for (i = 0; i < n0 && i < nr; i++) {
      if (snap0[i].atlas_index != snap1[i].atlas_index ||
          snap0[i].em_q8 != snap1[i].em_q8 ||
          snap0[i].color != snap1[i].color)
        same_glyphs = 0;
      if (snap0[i].x != snap1[i].x || snap0[i].y != snap1[i].y)
        moved = 1;
      if (snap1[i].x != 12)
        x_exact = 0;
      if (snap1[i].angle_bam16 != 16384u)
        same_glyphs = 0;
      if (i > 0) {
        int dx0 = (int)snap0[i].x - (int)snap0[i - 1].x;
        int dy1 = (int)snap1[i].y - (int)snap1[i - 1].y;
        int d = dx0 - dy1;
        if (d < 0)
          d = -d;
        if (d > 1)
          advances_ok = 0;
      }
    }
    CHECK(same_glyphs, "rotation keeps every glyph index, em and colour");
    CHECK(moved, "rotation moves the placement");
    CHECK(x_exact, "a quarter turn puts every run on the origin's x (cos==0)");
    CHECK(advances_ok, "rotation preserves each advance to within 1 px");
    printf("TROTATE runs=%d same_indices=%d moved=%d advances_ok=%d\n", nr,
           same_glyphs, moved, advances_ok);
    /* A full turn IS angle 0 (BAM16 is modular) — byte-identical runs. */
    lk_text_layout(c, "AV Wave", 7, 12, 100, 32, 0u, 3u);
    n = lk_text_layout(c, "AV Wave", 7, 100, 100, 32, 0u, 3u);
    n = text_snap(c, snap0);
    lk_text_layout(c, "AV Wave", 7, 100, 100, 32, 0u, 3u);
    {
      int same = 1;
      CHECK(n == text_snap(c, snap1), "a repeat layout has the same count");
      for (i = 0; i < n; i++) {
        const uint8_t *a = (const uint8_t *)(const void *)&snap0[i];
        const uint8_t *b = (const uint8_t *)(const void *)&snap1[i];
        int k;
        for (k = 0; k < RUNBYTES; k++)
          if (a[k] != b[k])
            same = 0;
      }
      CHECK(same, "relayout of the same input is byte-identical");
    }
  }

  /* ── the run cap: ALL OR NOTHING ── */
  {
    char big[LK_TEXT_MAX_RUNS + 8];
    int len = LK_TEXT_MAX_RUNS + 4; /* 4 runs past the cap */
    for (i = 0; i < len; i++)
      big[i] = 'A';
    n = lk_text_layout(c, big, len, 0, 100, 12, 0u, 1u);
    CHECK(n == 0, "a string past LK_TEXT_MAX_RUNS writes NO runs");
    CHECK(lk_text_run_count(c) == 0, "the overflow leaves the count at 0");
    printf("TEXTOVERFLOW len=%d runs=%d\n", len, n);
  }

  /* ── gate: text-run-generation ── */
  {
    uint32_t g0;
    uint32_t g_l1;
    uint32_t g_reads;
    uint32_t g_l2;
    int reads_changed = 0;
    (void)lk_text_layout(c, "AV", 2, 10, 120, 32, 0u, 1u);
    g0 = lk_text_generation(c);
    (void)lk_text_layout(c, "AV", 2, 10, 120, 32, 0u, 1u);
    g_l1 = lk_text_generation(c);
    CHECK(g_l1 == g0 + 1u, "a relayout bumps the generation, even unchanged");
    g_reads = g_l1;
    for (i = 0; i < 8; i++) {
      (void)lk_text_runs(c);
      (void)lk_text_run_count(c);
      if (lk_text_generation(c) != g_reads)
        reads_changed = 1;
    }
    CHECK(reads_changed == 0, "reads never bump the generation");
    (void)lk_text_layout(c, "AV", 2, 10, 120, 32, 0u, 2u);
    g_l2 = lk_text_generation(c);
    CHECK(g_l2 == g_l1 + 1u, "the next relayout bumps again");
    /* An unbind is a state change too: runs go stale the instant it happens. */
    lk_text_bind_metrics(c, 0);
    CHECK(lk_text_generation(c) == g_l2 + 1u, "an unbind bumps the generation");
    CHECK(lk_text_run_count(c) == 0, "an unbind empties the run array");
    printf("TGEN bind=1 base=%u layout1=%u reads=%u layout2=%u unbind=%u\n",
           (unsigned)g0, (unsigned)g_l1, (unsigned)g_reads, (unsigned)g_l2,
           (unsigned)lk_text_generation(c));
    lk_text_bind_metrics(c, &k_font);
    (void)g1;
    (void)g2;
  }
  g1 = lk_text_generation(c);

  /* ── gate: text-run-parity ──
   * One input log, replayed byte-for-byte by tests/leafos.test.mjs against the
   * wasm module (which binds the SAME TMETRIC/TGLYPH/TKERN table). Each line
   * carries the run bytes, so the comparison is over the parity surface, not
   * over a summary of it. */
  {
    static const struct {
      const char *s;
      int x, y, em;
      unsigned ang;
      unsigned col;
    } k_log[] = {
        {"AV Wave", 12, 180, 32, 0u, 3u},
        {"Va", 60, 100, 48, 0u, 1u},
        {"AV Wave", 12, 100, 32, 16384u, 3u},
        {"AV Wave", 12, 100, 32, 9000u, 2u},
        {"A\xc3\xa9 V", 40, 60, 40, 0u, 5u},
        {"\xe2\x80\x94" "A", 10, 40, 32, 0u, 4u},
        {"AV Wave", 12, 180, 32, 0u, 3u},
        {"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", 4, 60, 12, 0u, 0u},
    };
    int steps = (int)(sizeof(k_log) / sizeof(k_log[0]));
    int step;
    for (step = 0; step < steps; step++) {
      int slen = (int)strlen(k_log[step].s);
      int nruns;
      const lk_glyph_run_t *r;
      nruns = lk_text_layout(c, k_log[step].s, slen, k_log[step].x,
                             k_log[step].y, k_log[step].em,
                             (uint16_t)k_log[step].ang,
                             (uint8_t)k_log[step].col);
      r = lk_text_runs(c);
      text_hex_into(hstr, (const uint8_t *)k_log[step].s, (size_t)slen);
      text_hex_into(hruns, (const uint8_t *)(const void *)r,
                    (size_t)nruns * sizeof(lk_glyph_run_t));
      printf("TLOG step=%d str=%s x=%d y=%d em=%d ang=%u col=%u runs=%d "
             "bytes=%s\n",
             step, hstr, k_log[step].x, k_log[step].y, k_log[step].em,
             k_log[step].ang, k_log[step].col, nruns, hruns);
      (void)g1;
      (void)g2;
    }
  }
}

/* ── PLAYING text rows (T2 text layer, src/layers.c lk_layer_text) ──────────
 *
 * The layer draws nothing without a bound face (an unbound lk_text_draw
 * lays out no runs and writes no byte), so the committed unbound goldens
 * cannot move for it. With a face bound it draws two rows on PLAYING: the
 * transport state (PLAYING/PAUSED from the transport bit) at the label step
 * and the normalised-track time (seek / LK_SEEK_MAX as m:ss) at the
 * label-small step, both in the INK role's slot.
 *
 * The fixture face below is SYNTHETIC on purpose (same rule as
 * tests/test_text_raster.c): one 32x32 cell of a disc distance field shared
 * by every inked glyph, real-Book advances/bearings so the row boxes are
 * honest (PLAYING is 7 advances at em 12, PAUSED 6; the time row is 11 runs
 * at em 9), no kern table. The disc (edge at radius 12 px, the MSDF
 * convention v = 128 + 32 * signed_distance_px, all channels equal) keeps
 * the ink conservative inside each glyph's box the way a real bake's strokes
 * are inside theirs — a formula ramp would fill every box edge to edge and
 * touch chrome the real face clears. What it proves is the layer's
 * geometry — placement, confinement, neutrality, transport following — not
 * the bake, which the provenance gate owns.
 *
 * Three frames, one scene (nowplay), three bindings:
 *   u  unbound: the frame must equal the committed baseline (nothing drew);
 *   p1 bound, playing = 1: ink appears (the TEXT pin below);
 *   p0 bound, playing = 0 (white-box poke before the log): a second pin that
 *      differs from p1 — the ONLY input difference is the transport bit, so
 *      the bit moves the frame — and its state row is one advance shorter.
 * The bound-vs-unbound diff partitions cleanly: hub pixels (r < 88) must be
 * ABSENT — the BACK HIGH hint left the hub for the ring band (the 65-degree
 * arc, right quadrant), so the only hub-inked case is none; annulus pixels
 * are this layer's two rows plus the relocated hint. Every annulus pixel
 * must lie in the band 88 < r < 118, outside the four quadrant glyph boxes,
 * and every checked pixel must be NEUTRAL (r == g == b: white text must not
 * acquire a colour cast from the ordered dither). The hint's own presence
 * on the band is pinned by the right-quadrant box below, not by a hub
 * count. */
#define PLAY_ATLAS_W 64
#define PLAY_ATLAS_H 64

static uint8_t g_play_atlas[PLAY_ATLAS_W * PLAY_ATLAS_H * 3];
static sepia_glyph_t g_play_glyphs[24];
static sepia_font_t g_play_font;
/* The unbound frame, snapshotted: p0 reuses g_arena1, so the live pointer
 * would dangle. File-scope, never a 57 KB stack frame (the cover rule). */
static uint8_t g_play_unbound[240 * 240];
/* The unbound PAUSED frame: the paused variant must diff against a paused
 * baseline, because the transport glyph itself follows the bit (pause bars
 * vs play triangle) and is not this layer's ink. */
static uint8_t g_play_unbound0[240 * 240];

/* codepoint, advance, ink-top: the Book's own numbers for these glyphs. */
static const int16_t k_play_adv[24][3] = {
    {0x0020, 219, 0},    /* space: no ink */
    {0x002F, 373, -715}, /* slash */
    {0x0030, 615, -704}, /* 0 */
    {0x0031, 615, -704}, /* 1 */
    {0x0032, 615, -704}, /* 2 */
    {0x0033, 615, -704}, /* 3 */
    {0x0034, 615, -704}, /* 4 */
    {0x0035, 615, -704}, /* 5 */
    {0x0036, 615, -704}, /* 6 */
    {0x0037, 615, -704}, /* 7 */
    {0x0038, 615, -704}, /* 8 */
    {0x0039, 615, -704}, /* 9 */
    {0x003A, 192, -389}, /* colon */
    {0x0041, 635, -715}, /* A */
    {0x0044, 687, -715}, /* D */
    {0x0045, 603, -715}, /* E */
    {0x0047, 729, -715}, /* G */
    {0x0049, 225, -715}, /* I */
    {0x004C, 549, -715}, /* L */
    {0x004E, 703, -715}, /* N */
    {0x0050, 605, -715}, /* P */
    {0x0053, 616, -715}, /* S */
    {0x0055, 680, -715}, /* U */
    {0x0059, 618, -715}, /* Y */
};

static void play_font_build(void) {
  int x, y, i;
  /* The disc cell: an integer signed distance field with the edge at radius
   * 9 px of the 32 px cell (test_text_raster.c's construction, Q8
   * square-root-free proxy, tighter than its radius-12 reference). All
   * channels equal, so median3 is identity. The tighter disc keeps the ink
   * conservative inside each glyph's box the way a real bake's strokes are
   * inside theirs — a full-bleed field would fill every box edge to edge and
   * touch chrome the real face clears (measured: the state row's
   * bottom-right corner brushes the r 89..90 centre rim). */
  for (y = 0; y < PLAY_ATLAS_H; y++) {
    for (x = 0; x < PLAY_ATLAS_W; x++) {
      size_t p = ((size_t)y * PLAY_ATLAS_W + (size_t)x) * 3u;
      int cx = (x & 31) * 2 + 1 - 32;
      int cy = (y & 31) * 2 + 1 - 32;
      int d2 = cx * cx + cy * cy;
      int r2 = 18 * 18;
      int ring = (d2 - r2) / 72;
      int v2 = 128 - ring * 32;
      unsigned char v;
      if (v2 < 0)
        v2 = 0;
      if (v2 > 255)
        v2 = 255;
      v = (unsigned char)v2;
      g_play_atlas[p + 0] = v;
      g_play_atlas[p + 1] = v;
      g_play_atlas[p + 2] = v;
    }
  }
  for (i = 0; i < 24; i++) {
    sepia_glyph_t *g = &g_play_glyphs[i];
    g->codepoint = (uint16_t)k_play_adv[i][0];
    g->adv_fu = k_play_adv[i][1];
    g->bear_x_fu = 0;
    g->bear_y_fu = k_play_adv[i][2];
    g->atlas_x = 0;
    g->atlas_y = 0;
    g->w_px = 32;
    g->h_px = 32;
    g->atlas_index = (uint16_t)(i + 1);
    g->flags = i == 0 ? 0u : 1u; /* the space has no ink */
    g->reserved = 0u;
  }
  g_play_font.glyphs = g_play_glyphs;
  g_play_font.glyph_count = 24u;
  g_play_font.kerns = 0;
  g_play_font.kern_count = 0u;
  g_play_font.upm = 1000;
  g_play_font.ascender_fu = 958;
  g_play_font.descender_fu = -242;
  g_play_font.linegap_fu = 0;
  g_play_font.pxrange_q8 = 1024;
  g_play_font.bake_px = 32;
  g_play_font.reserved[0] = 0;
  g_play_font.reserved[1] = 0;
  g_play_font.reserved[2] = 0;
}

/* One quadrant glyph box test: the four ink boxes layers.c paints with line
 * primitives (top chevron, bottom transport, side bars). Text must clear
 * all four — geometry, not tint, separates them. */
static int play_in_glyphbox(int x, int y) {
  if (x >= 109 && x <= 131 && y >= 14 && y <= 27)
    return 1;
  if (x >= 110 && x <= 130 && y >= 212 && y <= 232)
    return 1;
  if (x >= 210 && x <= 230 && y >= 110 && y <= 130)
    return 1;
  if (x >= 10 && x <= 30 && y >= 110 && y <= 130)
    return 1;
  return 0;
}

/* Diff two frames: every pixel that the bound frame changed, partitioned
 * into hub (r < 88 — must be empty now that the hint rides the band) and
 * annulus (this layer's rows plus the relocated hint). The hint's own box
 * (the 65-degree arc, right quadrant, around pen (210, 77)) is counted
 * separately so the gate still proves the hint moved rather than vanished.
 * The old time tab's rect (x 132..184, y 203..220) is counted separately too,
 * as a NEGATIVE: the tab is deleted (the unified elapsed/total time rides
 * the 65-degree band arc with the hint, src/screens/layout.c), so that
 * rect must ink NOTHING. Reports the annulus bounds and returns the annulus max-x (the
 * state row's right edge: PLAYING's 7 advances end further right than
 * PAUSED's 6). */
static int play_diff(const uint8_t *bound, const uint8_t *unbound,
                     const char *tag, int *hub_n, int *checked_n, int *tab_n) {
  int x, y;
  int ann = 0;
  int hub = 0;
  int hint_box = 0;
  int tab = 0;
  int checked = 0;
  int bad_box = 0;
  int bad_band = 0;
  int bad_tint = 0;
  int minx = 999;
  int maxx = -1;
  int miny = 999;
  int maxy = -1;
  int minr2 = 1 << 30;
  int maxr2 = -1;
  int state_maxx = -1;
  int state_row_maxx = -1;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      int dx = x - 120;
      int dy = y - 120;
      int r2 = dx * dx + dy * dy;
      uint8_t pb = bound[y * 240 + x];
      if (pb == unbound[y * 240 + x])
        continue;
      if (r2 < 88 * 88) {
        hub++;
      } else {
        int r = (pb >> 4) & 3;
        int g = (pb >> 2) & 3;
        int bl = pb & 3;
        ann++;
        if (x < minx)
          minx = x;
        if (x > maxx)
          maxx = x;
        if (y < miny)
          miny = y;
        if (y > maxy)
          maxy = y;
        if (r2 < minr2)
          minr2 = r2;
        if (r2 > maxr2)
          maxr2 = r2;
        if (y < 120 && x > state_maxx)
          state_maxx = x;
        /* The transport state's right edge: the state row is the only ink
         * in its band (y 15..35, left of the top chevron at x >= 109), so
         * the relocated hint (right quadrant) cannot dominate this max.
         * PLAYING's 7 advances end right of PAUSED's 6. */
        if (y >= 15 && y <= 35 && x < 109 && x > state_row_maxx)
          state_row_maxx = x;
        /* The relocated hint: the 65-degree arc around pen (210, 77).
         * "BACK HIGH" at em 9 spans ~x 201..219, y 59..95; the box below
         * is conservative, and it excludes both corner text rows. */
        if (x >= 195 && x <= 225 && y >= 55 && y <= 100)
          hint_box++;
        /* The deleted time tab's rect: still counted, now asserted EMPTY
         * below — a per-screen tab reappearing here means a second clock
         * came back beside the band's unified time. */
        if (x >= 132 && x <= 184 && y >= 203 && y <= 220) {
          tab++;
        } else {
          /* The band between the medallion (r 88) and the rim (r 118). */
          if (r2 <= 88 * 88 || r2 >= 118 * 118)
            bad_band++;
          /* NEUTRAL: white text stays grey through the ordered dither. */
          if (r != g || g != bl)
            bad_tint++;
        }
        if (play_in_glyphbox(x, y))
          bad_box++;
        checked++;
      }
    }
  }
  printf("TEXTPLAYING %s annulus=%d hub=%d hint_box=%d tab=%d x=[%d,%d] y=[%d,%d] "
         "r2=[%d,%d] state_maxx=%d state_row_maxx=%d\n",
         tag, ann, hub, hint_box, tab, minx, maxx, miny, maxy, minr2, maxr2,
         state_maxx, state_row_maxx);
  CHECK(ann > 0, "a bound face inks the annulus (the rows draw)");
  CHECK(hub == 0, "the hub carries no status ink (the hint left the centre "
                   "for the band)");
  CHECK(hint_box > 0, "the BACK HIGH hint inks the 65-degree band arc");
  CHECK(tab == 0, "the deleted time tab inks nothing (the time is the band's)");
  CHECK(bad_box == 0, "no row pixel lands in a quadrant glyph box");
  CHECK(bad_band == 0, "every row pixel stays in the 88..118 band");
  CHECK(bad_tint == 0, "every row pixel stays NEUTRAL (r==g==b)");
  *hub_n = hub;
  *checked_n = checked;
  *tab_n = tab;
  return state_row_maxx;
}

static void check_playing_text(void) {
  int idx = core_scene_index("nowplay");
  lk_core *u = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  lk_core *p1 = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  uint64_t hu;
  uint64_t h1;
  const uint8_t *fu;
  const uint8_t *f1;
  int hub1 = 0;
  int checked1 = 0;
  int tab1 = 0;
  int maxx1;
  /* The paused variant needs its own arena pair: p0 reuses g_arena1 after
   * u is snapshotted by hash (frames are re-derived from the hash, and the
   * diff below reads p1's frame before g_arena1 is reused). */
  lk_core *p0;
  lk_core *u2;
  uint64_t h0;
  uint64_t hu0;
  uint64_t hu2;
  int hub0 = 0;
  int checked0 = 0;
  int tab0 = 0;
  int maxx0;
  CHECK(u != 0 && p1 != 0, "arenas init for the playing-text gate");
  if (u == 0 || p1 == 0)
    return;
  play_font_build();
  core_scene_run(idx, u);
  hu = lk_frame_hash(u);
  fu = lk_frame(u);
  memcpy(g_play_unbound, fu, sizeof(g_play_unbound));
  fu = g_play_unbound;
  lk_text_bind_metrics(p1, &g_play_font);
  CHECK(lk_text_bind_atlas(p1, g_play_atlas, PLAY_ATLAS_W, PLAY_ATLAS_H) != 0,
        "the synthetic face binds");
  core_scene_run(idx, p1);
  h1 = lk_frame_hash(p1);
  f1 = lk_frame(p1);
  CHECK(h1 != hu, "a bound face moves the PLAYING frame (ink appears)");
  maxx1 = play_diff(f1, fu, "playing", &hub1, &checked1, &tab1);
  /* Paused: the ONLY input difference is the transport bit, poked white-box
   * before the same log so scrim/hint ages cannot confound the comparison.
   * The baseline is a paused UNBOUND core: the bottom glyph follows the bit
   * too, and its pixels are not this layer's ink. */
  p0 = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  CHECK(p0 != 0, "arena init for the paused unbound baseline");
  if (p0 == 0)
    return;
  p0->playing = 0;
  core_scene_run(idx, p0);
  hu0 = lk_frame_hash(p0);
  CHECK(hu0 != hu, "the transport glyph follows the bit (unbound too)");
  memcpy(g_play_unbound0, lk_frame(p0), sizeof(g_play_unbound0));
  p0 = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  CHECK(p0 != 0, "arena init for the paused variant");
  if (p0 == 0)
    return;
  lk_text_bind_metrics(p0, &g_play_font);
  CHECK(lk_text_bind_atlas(p0, g_play_atlas, PLAY_ATLAS_W, PLAY_ATLAS_H) != 0,
        "the synthetic face binds on the paused core");
  p0->playing = 0;
  core_scene_run(idx, p0);
  h0 = lk_frame_hash(p0);
  CHECK(h0 != hu0, "the paused frame carries ink too");
  CHECK(h0 != h1, "the transport bit moves the frame (PLAYING vs PAUSED)");
  maxx0 = play_diff(lk_frame(p0), g_play_unbound0, "paused", &hub0,
                     &checked0, &tab0);
  CHECK(maxx0 < maxx1,
        "PAUSED ends left of PLAYING (6 advances vs 7)");
  printf("TEXTPLAYING hashes unbound=0x%016llx playing=0x%016llx "
         "unbound_paused=0x%016llx paused=0x%016llx checked=%d+%d "
         "hub=%d+%d tab=%d+%d\n",
         (unsigned long long)hu, (unsigned long long)h1,
         (unsigned long long)hu0, (unsigned long long)h0, checked1, checked0,
         hub1, hub0, tab1, tab0);
  /* The bound goldens (T2 text layer, first pin 2026-11-06): the synthetic
   * face above on the nowplay log, playing and paused. Re-pinned for the
   * status relocation (the BACK HIGH hint moved from the hub line to the
   * 65-degree band arc; the rows did not move): playing 0xc9f84c2a73fae79e
   * (was 0xadc84207d14bd603), paused 0x6cb2781fb41bc35d (was
   * 0x087d24c19257ea30). Re-pinned 2026-11-08 for the element's time (the
   * bottom-left normalised row became the bottom-right ELEMENT row on its
   * translucent tab, total `--:--` until the element reports one): playing
   * 0x015af5cf2177ab72, paused 0xcbcc5873bf670399. Re-pinned 2026-11-10 for
   * the phantom volume arc: PLAYING declares LK_ARC_SEEK, so the band's
   * context arc no longer paints the volume under the seek — 350 B differ on
   * each frame, all of them in r 115.4..117.6 around (120,120) and 0 B
   * elsewhere. playing 0x8f23a822fb61780c (was 0x015af5cf2177ab72), paused
   * 0x419c0312e7cf1cdf (was 0xcbcc5873bf670399). Re-pin only when the rows
   * move on purpose — the unbound scene rows in tests/scenes_expect.c cannot
   * move for the layer, so a bound pin moving on its own means the text moved.
   *
   * THE TWO CHECKS THEMSELVES MOVED: they are DESIGN goldens, so they live in
   * check_playing_text_pins() below and run in the golden-frames-core row,
   * which ctest can record as Skipped. Everything else in this function is a
   * PROPERTY and runs in --gate status, enforced in every mode. */
  /* Unbind: metrics NULL + atlas NULL refuses and draws nothing — the frame
   * returns to the exact unbound hash, never garbage. */
  u2 = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  CHECK(u2 != 0, "arena init for the unbind control");
  if (u2 == 0)
    return;
  lk_text_bind_metrics(u2, &g_play_font);
  CHECK(lk_text_bind_atlas(u2, g_play_atlas, PLAY_ATLAS_W, PLAY_ATLAS_H) != 0,
        "the synthetic face binds on the unbind control");
  lk_text_bind_metrics(u2, 0);
  CHECK(lk_text_bind_atlas(u2, 0, 0, 0) != 0, "atlas unbinds");
  core_scene_run(idx, u2);
  hu2 = lk_frame_hash(u2);
  CHECK(hu2 == hu, "unbound-again hashes the unbound frame (no garbage)");
}

/* ── 0b. The mounted catalog persists NOTHING ─────────────────────────────
 *
 * A pack is session state: a pointer into memory the core does not own, the
 * release list derived from it, and one medallion snapshot. So the claims are
 * the ones a determinism reader cares about:
 *
 *  - the 46-byte save blob is BYTE-IDENTICAL before the mount, while a
 *    catalog is mounted, and after it is unmounted — a mounted pack survives
 *    no power cycle and can never be resumed into a dangling window;
 *  - sizeof(lk_core) did not move: the mount lives in the arena TAIL past the
 *    medallion snapshot (leafos_core.h lk_pack_mem), which is why the
 *    exact-size gate still pins 3592 and why a mount cannot grow the struct a
 *    save blob was shaped around;
 *  - a mounted pack DOES move the frame, so the invariant above is not
 *    vacuous.
 *
 * Fixture: the PIN's fixtures/catalog.seed.pack (committed in the submodule).
 * Skipped with a printed reason when the pin is not checked out — this file is
 * also built from tarballs. */
#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD "third_party/kin-engines"
#endif
#define CORE_PACK_PATH \
  LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"

/* ── THE COMPOSITION PINS, alone, for the row ctest can skip ───────────────
 * The 14 unbound scene hashes come from check_unbound_baseline(perturb, 1);
 * this function adds the two BOUND frames (the synthetic face on the nowplay
 * log, PLAYING and PAUSED). Same scenario as check_playing_text() above and
 * the same values — MOVED, not relaxed, so they still fail by name when the
 * switch is off. */
static void check_playing_text_pins(void) {
  const int idx = core_scene_index("nowplay");
  lk_core *c;

  play_font_build();
  c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "arena init for the bound frame pins");
  if (c == 0)
    return;
  lk_text_bind_metrics(c, &g_play_font);
  CHECK(lk_text_bind_atlas(c, g_play_atlas, PLAY_ATLAS_W, PLAY_ATLAS_H) != 0,
        "the synthetic face binds on the pinned core");
  core_scene_run(idx, c);
  CHECK(lk_frame_hash(c) == sce_expect_frame("bound_playing_synthetic"),
        "bound PLAYING pins the synthetic-face golden (scenes_expect.c)");

  c = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "arena init for the paused bound frame pin");
  if (c == 0)
    return;
  lk_text_bind_metrics(c, &g_play_font);
  CHECK(lk_text_bind_atlas(c, g_play_atlas, PLAY_ATLAS_W, PLAY_ATLAS_H) != 0,
        "the synthetic face binds on the paused pinned core");
  c->playing = 0;
  core_scene_run(idx, c);
  CHECK(lk_frame_hash(c) == sce_expect_frame("bound_paused_synthetic"),
        "bound PAUSED pins the synthetic-face golden (scenes_expect.c)");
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

/* The golden-frames-core row: ONLY the composition pins, and ctest's own skip
 * code when the switch is on. 0 = compared and matched, 1 = compared and
 * missed, 77 = not compared (ctest records the row Skipped). */
static int run_design_row(void) {
  /* The table decides, not this file: golden-frames-core is excusable only if
   * EVERY row it owns is SCE_DESIGN (scenes_expect.h sce_gate_skippable). One
   * correctness pin filed under this gate and the row stays enforced. */
  if (sce_gate_skippable("golden-frames-core")) {
    printf("DESIGN SKIP scene-frames: the 14 unbound scene hashes and the "
           "bound PLAYING/PAUSED frames (LEAFOS_DESIGN_GOLDENS is on)\n");
    printf("DESIGN MODE: 1 design golden(s) SKIPPED — green does not mean "
           "verified\n");
    return LK_DESIGN_SKIP_EXIT;
  }
  cover_fill();
  check_unbound_baseline(getenv("LK_CD_PERTURB") != 0 ? 1 : 0, 1);
  check_playing_text_pins();
  if (g_failures == 0) {
    printf("OK golden-frames-core\n");
    return 0;
  }
  printf("FAILURES %d\n", g_failures);
  return 1;
}

static uint8_t g_core_pack[1600u * 1024u];

static void check_pack_persists_nothing(void) {
  uint8_t blob_plain[64];
  uint8_t blob_packed[64];
  size_t n0, n1;
  uint32_t len = 0;
  uint64_t h_plain;
  uint64_t h_packed;
  int32_t releases;
  lk_core *a;
  lk_core *b;
  FILE *f;
  int i;

  f = fopen(CORE_PACK_PATH, "rb");
  if (f == 0) {
    printf("PACKSTATE skipped=\"fixture pack absent\" path=%s\n",
           CORE_PACK_PATH);
    return;
  }
  len = (uint32_t)fread(g_core_pack, 1, sizeof(g_core_pack), f);
  fclose(f);
  CHECK(len > 0u, "the pinned fixture pack is readable");
  if (len == 0u)
    return;

  CHECK(sizeof(lk_core) == 4120u,
        "the mount lives in the arena tail: sizeof(lk_core) is still 4120 "
        "(+272 pen and 8-deep state stack at 0.7.0, +216 transform at 0.8.0: "
        "24 live + 8 scopes x 24, +40 pen_rgb888 at 0.9.0-2: lk_pen 8 -> 10 B "
        "in nine copies)");

  /* TWO CORES, ONE INPUT LOG (AGENTS.md 2 D5). `a` runs the plain core, `b`
   * runs the same ticks with a catalog mounted. Everything the blob carries —
   * tick, prng, screen, volume, selection, the odometer, held ticks, the
   * browse cursor, the crate count — must be byte-identical, because a pack
   * is a window into memory the core does not own and must never be resumable
   * into a dangling pointer. */
  a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  CHECK(a != 0 && b != 0, "both arenas init");
  if (a == 0 || b == 0)
    return;
  CHECK(lk_pack_mount(b, g_core_pack, len) == LK_PACK_OK, "the pack mounts");
  /* TEN releases at the kin-engines 7d1a33b pin (676,888 B, one real-audio song
   * each); it was 20 releases (1,382,037 B) at 5f4993e. The number is the point:
   * it is what the mount arms crate.count to, and the check below pins that the
   * ONLY persisted byte a mount moves is that count. */
  CHECK(lk_pack_release_count(b) == 10, "ten releases (one song each)");
  releases = lk_pack_release_count(b);
  CHECK(lk_pack_mounted(a) == 0, "the control core is unmounted");
  lk_screen_request(a, (uint8_t)LK_SCREEN_BROWSE);
  lk_screen_request(b, (uint8_t)LK_SCREEN_BROWSE);
  for (i = 0; i < 5; i++) {
    lk_tick(a, 0, 0);
    lk_tick(b, 0, 0);
  }
  n0 = lk_save(a, blob_plain, sizeof(blob_plain));
  n1 = lk_save(b, blob_packed, sizeof(blob_packed));
  CHECK(n0 == 10u + LK_SAVE_LEN + 4u, "the blob is still 46 bytes");
  CHECK(n1 == n0, "and the mounted core writes the same length");
  /* The grid's row count IS persisted (save.c packs crate.count at blob
   * offset 37), and a mount arms it to the catalog's release count — that is
   * what makes every release selectable (src/pack.c lk_pack_mount). So the
   * honest claim is exact rather than absolute: the mounted blob differs from
   * the plain one in THAT byte and in NO other. The bare-aperture-edge
   * re-baseline does not touch this: it moves pixels (the r 118 rim outline),
   * no persisted byte, so this check is unchanged and still reads 1 at 37. */
  {
    size_t i;
    size_t diff = 0;
    size_t at = 0;
    /* The blob is head(10) | payload(32) | crc(4). The PAYLOAD is the state;
     * the CRC is a function of it, so it moves whenever a payload byte moves
     * and says nothing of its own. Count the payload only. */
    for (i = 10u; i < 10u + (size_t)LK_SAVE_LEN; i++) {
      if (blob_plain[i] != blob_packed[i]) {
        diff += 1;
        at = i;
      }
    }
    CHECK(memcmp(blob_plain, blob_packed, 10u) == 0,
          "the blob's head (magic, version, length) does not move");
    printf("PACKSTATE payload_diff_bytes=%u at=%u\n", (unsigned)diff,
           (unsigned)at);
    CHECK(diff == 1u && at == 37u,
          "a mounted catalog changes exactly ONE payload byte (37: the grid's "
          "row count)");
    CHECK(blob_packed[37] == (uint8_t)lk_pack_release_count(b),
          "and its value is the release count");
    CHECK(blob_packed[38] == 0u && blob_packed[39] == 0u,
          "the padding beside it is untouched");
    CHECK(blob_packed[10] == blob_plain[10] && blob_packed[14] == blob_plain[14],
          "tick and prng are the plain core's (same input log)");
  }
  h_plain = lk_frame_hash(a);
  h_packed = lk_frame_hash(b);
  CHECK(h_packed != h_plain,
        "while the frames differ — so the invariant has teeth");
  CHECK(h_packed != 0u && h_plain != 0u, "both frames hashed");

  /* Unmount: back to the plain core's frame and the same blob. */
  lk_pack_unmount(b);
  lk_tick(b, 0, 0);
  lk_tick(a, 0, 0);
  n1 = lk_save(b, blob_packed, sizeof(blob_packed));
  n0 = lk_save(a, blob_plain, sizeof(blob_plain));
  CHECK(n1 == n0 && memcmp(blob_plain, blob_packed, n0) == 0,
        "and after the unmount the blob is byte-identical to the plain core's "
        "(the row count is restored)");
  CHECK(lk_frame_hash(b) == lk_frame_hash(a),
        "the unmounted frame is the plain core's frame");
  printf("PACKSTATE blob=%u sizeof_core=%d releases_mounted=%d "
         "plain=0x%016llx packed=0x%016llx\n",
         (unsigned)n0, (int)sizeof(lk_core), (int)releases,
         (unsigned long long)h_plain, (unsigned long long)h_packed);
}

/* ── 0c. THE USER IMAGE IS A SECOND IMAGE (v0.15.0) ───────────────────────
 *
 * The user image (leafos_user.h: LIKED, eight playlists, 64 history sessions)
 * is 4814 bytes over a caller buffer. Two claims follow from "separate", and
 * this check is where they are proved rather than asserted:
 *
 *   1. FILLING IT DOES NOT MOVE ONE SETTINGS BYTE. The LK01 blob is 46 bytes
 *      (10 head + 32 payload + 4 crc) before and after a clock reading, a like,
 *      a playlist with an entry, and a closed history session — byte-identical,
 *      so "persist the playlist" never means "grow the frozen blob".
 *   2. FILLING IT DOES NOT MOVE ONE FRAME BYTE. There is no PLAYLIST and no
 *      HISTORY screen yet (a later stage), so every entry in leafos_user.h is
 *      state-only: the frame hash is unchanged across the same activity.
 *      Committed goldens stay pinned with nothing to re-measure.
 *
 * No tick runs between the two hashes on purpose: the frame depends on the tick
 * index (the medallion angle), so a tick in the middle would prove nothing. */
static void check_user_image_isolated(void) {
  uint8_t blob_before[64];
  uint8_t blob_after[64];
  uint8_t img[LK_USER_IMAGE_BYTES];
  uint32_t need = 0;
  size_t n0, n1;
  uint64_t h_before, h_after;
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  int i;

  CHECK(c != 0, "the arena inits for the user-image isolation check");
  if (c == 0)
    return;
  for (i = 0; i < 3; i++)
    lk_tick(c, 0, 0);
  h_before = lk_frame_hash(c);
  n0 = lk_save(c, blob_before, sizeof(blob_before));
  CHECK(n0 == 10u + LK_SAVE_LEN + 4u, "the settings blob is 46 bytes");
  CHECK(LK_SAVE_LEN == 32u, "and its payload is still 32 (46 with head + crc)");

  /* Fill the user image as far as one core can in a few calls. */
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock is set");
  CHECK(lk_liked_toggle(c, 3) == LK_USER_OK, "a record is liked");
  CHECK(lk_playlist_create(c, "MIX", 3) == 0, "a playlist is created");
  CHECK(lk_playlist_append(c, 0, 1u, 2u) == LK_USER_OK, "and gets an entry");
  CHECK(lk_playback_advance(c, 1u, 2u) == LK_USER_OK, "playback advances");
  CHECK(lk_time_set(c, 1700000000 + (int64_t)LK_USER_SESSION_GAP_S) ==
            LK_USER_OK,
        "a host reading 30 minutes on");
  CHECK(lk_history_count(c) == 1, "closes the session into the history");

  h_after = lk_frame_hash(c);
  n1 = lk_save(c, blob_after, sizeof(blob_after));
  CHECK(h_after == h_before,
        "the user image draws nothing: the frame is byte-identical");
  CHECK(n1 == n0 && memcmp(blob_before, blob_after, n0) == 0,
        "and the settings blob is byte-identical too (user state is a SECOND "
        "image, not a grown LK01)");

  /* The second image is real: it saves, it is its own size, and it carries what
   * was just recorded. */
  CHECK(lk_user_image_size() == (uint32_t)LK_USER_IMAGE_BYTES,
        "the user image has its own size");
  CHECK(lk_user_save(c, img, sizeof(img), &need) == LK_USER_OK,
        "and it saves over a caller buffer");
  CHECK(need == (uint32_t)LK_USER_IMAGE_BYTES && sizeof(img) == need,
        "at exactly that size");
  CHECK(img[0] == 'L' && img[1] == 'U' && img[2] == '0' && img[3] == '1',
        "with its own magic (LU01, not LK01)");
  CHECK((img[LK_USER_HEAD_BYTES + LK_USER_OFF_LIKED] & 0x08u) != 0u,
        "and record 3's bit is in the image's LIKED region");
  printf("USERSTATE blob=%u payload=%u image=%u history=%d playlists=%d "
         "frame=0x%016llx blob_moved=0 frame_moved=0\n",
         (unsigned)n1, (unsigned)LK_SAVE_LEN, (unsigned)need,
         (int)lk_history_count(c), (int)lk_playlist_count(c),
         (unsigned long long)h_after);
}

int main(int argc, char **argv) {
  int i;
  int status_only = 0;

  /* ROWS AND STATES. ctest runs THREE rows out of this binary, and the split
   * is what makes the design-goldens switch honest:
   *   --gate design   the composition pins ONLY (the 14 unbound scene hashes
   *                   and the bound PLAYING/PAUSED frames). Carries
   *                   SKIP_RETURN_CODE 77, so a switched-on run is recorded
   *                   SKIPPED and counted by ctest itself.
   *   --gate status   everything else: every property, every invariant, the D5
   *                   "two runs agree" comparisons. No SKIP_RETURN_CODE and no
   *                   branch on the switch, so it is enforced in every mode.
   *   --gate expect   the table against itself (tests/scenes_expect.c): unique
   *                   names, an answered number, an op stream per scene, and a
   *                   registry that agrees with the rows. No switch.
   * no arguments      everything, which is what a developer runs by hand; the
   *                   switch decides the pins. */
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--gate") == 0 && i + 1 < argc) {
      if (strcmp(argv[i + 1], "status") == 0)
        status_only = 1;
      else if (strcmp(argv[i + 1], "design") == 0)
        return run_design_row();
      else if (strcmp(argv[i + 1], "expect") == 0)
        return run_expect_row();
      else {
        printf("unknown gate '%s' (this binary has: status, design, expect)\n",
               argv[i + 1]);
        return 2;
      }
      i++;
    } else {
      printf("usage: %s [--gate status|design|expect]\n", argv[0]);
      return 2;
    }
  }

  /* Negative-control hook: LK_CD_PERTURB=1 shifts the Bruton input 1nm
   * (a deliberately different rounding in this build). The parity gate
   * runs the binary both ways and requires the CD frames to DIFFER —
   * proving the comparison has teeth rather than passing vacuously. */
  c_cd_perturb_set(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);

  /* 0. THE FIRST TEST: nothing bound means nothing changed. The HASH
   * comparison is a DESIGN pin, so --gate status leaves it to the
   * golden-frames-core row (check_unbound_baseline's `compare`); the D5
   * "two runs agree" checks inside stay enforced either way. */
  cover_fill();
  check_unbound_baseline(getenv("LK_CD_PERTURB") != 0 ? 1 : 0,
                         (status_only || design_goldens_enabled()) ? 0 : 1);

  /* 0b. A mounted catalog persists nothing and does not move the struct. */
  check_pack_persists_nothing();

  /* 0c. The USER IMAGE (v0.15.0) is a SECOND image: filling it moves no
   * settings-blob byte and no frame byte. */
  check_user_image_isolated();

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

  /* 3. scene-specific exact checks. */
  {
    /* Seam crossing sums to +5 in the core (host did the unwrap). */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      core_scene_run(core_scene_index("rotate_seam"), c);
      CHECK(lk_motion_pos(c) == 5, "seam deltas sum to +5");
    }
  }
  {
    /* Full clockwise turn: +96 steps on the odometer, selection frozen
     * (stubbed mapping — the new detent design lands here). */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      core_scene_run(core_scene_index("rotate_cw"), c);
      CHECK(lk_motion_pos(c) == 96, "cw turn totals +96");
      CHECK(lk_selection(c) == 2 /* KESTREL_SECTOR_PLAY */,
            "ROTATE leaves the parked play sector put");
    }
  }
  {
    /* Taps are stubbed: play state never moves (tap meanings belong to
     * the redesigned interaction). */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      lk_event e;
      int before;
      e.type = (uint16_t)LK_EV_TAP;
      e.a = 0;
      e.b = 0;
      e.c = 0;
      before = lk_playing(c);
      lk_tick(c, &e, 1);
      lk_tick(c, &e, 1);
      CHECK(lk_playing(c) == before, "stubbed tap changes nothing");
    }
  }
  {
    /* Event drain is bounded: 20 events set the sticky flag. */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      lk_event ev[20];
      for (i = 0; i < 20; i++) {
        ev[i].type = (uint16_t)LK_EV_TICK_HOLD;
        ev[i].a = 0;
        ev[i].b = 0;
        ev[i].c = 0;
      }
      CHECK(lk_overflow(c) == 0, "overflow starts clear");
      lk_tick(c, ev, 20);
      CHECK(lk_overflow(c) == 1, "over-drain sets sticky overflow");
      lk_overflow_clear(c);
      CHECK(lk_overflow(c) == 0, "overflow clears on request");
    }
  }
  {
    /* Host shim sanity: the seam unwrap folds 95 -> 2 into +3. */
    lk_wheel_cursor w;
    int16_t d;
    lk_wheel_cursor_init(&w, LK_WHEEL_RANGE);
    (void)lk_wheel_observe(&w, 95);
    d = lk_wheel_observe(&w, 2);
    CHECK(d == 3, "host unwrap folds the seam to +3");
  }
  {
    /* ── Wheel: the IQS7222A ABSOLUTE slider, end to end ────────────────
     * The point of this block is that the absolute path is REACHABLE and
     * lands on the same odometer ROTATE feeds: one full turn of absolute
     * Slider Position, pushed as LK_EV_WHEEL_POS events through the normal
     * tick queue, must come out as +96 on motion.pos_steps and as 96 detent
     * edges at 96 detents. Two cores run the same sweep — one through the
     * event queue, one through the direct call the wasm bridge uses — and
     * the results must be identical (`ev_steps == direct_steps`), which is
     * what makes the int16 event path and lk_wasm_wheel_pos one behaviour
     * rather than two.
     *
     * period = 4080 is the datasheet's maximum Slider Resolution (255 * 16;
     * Table A.29) — deliberately NOT a divisor of 98304, so this also
     * exercises the carried remainder: the turn has to land exactly on 96,
     * not 95. */
    enum { SWEEP = 16 }; /* 16 x 255 == 4080 == one full turn */
    lk_core *ev = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *dr = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    int ev_det = 0;
    int i2;
    CHECK(ev != 0 && dr != 0, "both arenas init for the wheel check");
    if (ev != 0 && dr != 0) {
      /* 1. UNCONFIGURED is INERT: period 0 (the default) never divides. */
      {
        lk_event e;
        int moved;
        e.type = (uint16_t)LK_EV_WHEEL_POS;
        e.a = 2000;
        e.b = 1;
        e.c = 0;
        moved = lk_motion_pos(ev);
        lk_tick(ev, &e, 1);
        lk_tick(ev, &e, 1);
        CHECK(lk_motion_pos(ev) == moved,
              "unconfigured wheel (period 0) is inert");
      }
      /* 2. Arm both cores from the sensor configuration. */
      lk_wheel_config(ev, 4080, LK_WHEEL_RANGE, 0);
      lk_wheel_config(dr, 4080, LK_WHEEL_RANGE, 0);

      /* 3. Event path: 0, 255, ... 4080, all touching, one tick each. */
      for (i2 = 0; i2 <= SWEEP; i2++) {
        lk_event e;
        e.type = (uint16_t)LK_EV_WHEEL_POS;
        e.a = (int16_t)(i2 * 255);
        e.b = 1;
        e.c = 0;
        lk_tick(ev, &e, 1);
        /* Direct path: the same sample, straight at the core. */
        (void)lk_wheel_sample(dr, i2 * 255, 1);
      }
      /* 4. Edges: one read consumes the whole turn's clicks. */
      ev_det = lk_wheel_take_detents(ev);
      CHECK(lk_wheel_take_detents(ev) == 0,
            "detent read is read-and-clear (second read is 0)");
      CHECK(lk_motion_pos(ev) == 96, "one absolute turn is +96 grid steps");
      CHECK(lk_motion_pos(dr) == lk_motion_pos(ev),
            "event path and direct path agree on the odometer");
      CHECK(ev_det == 96, "one absolute turn is 96 detent edges at 96");
      CHECK(lk_wheel_take_detents(dr) == ev_det,
            "event path and direct path agree on the edges");
      /* 5. Velocity follows the credited travel (255 units/tick here), and
       *   a release zeroes it without losing the accumulated position. */
      CHECK(lk_wheel_velocity(ev) > 0, "a moving absolute sweep has velocity");
      {
        lk_event e;
        e.type = (uint16_t)LK_EV_WHEEL_POS;
        e.a = 0;
        e.b = 0;
        e.c = 0;
        lk_tick(ev, &e, 1);
      }
      CHECK(lk_wheel_velocity(ev) == 0, "release zeroes velocity");
      CHECK(lk_motion_pos(ev) == 96,
            "release keeps the accumulated position (no phantom step)");
      /* 6. Out-of-range positions are REJECTED, not clamped: a saturated or
       *   corrupt sample must not inject travel. */
      {
        int before = lk_motion_pos(ev);
        CHECK(lk_wheel_sample(ev, -1, 1) == 0, "negative position rejected");
        CHECK(lk_wheel_sample(ev, LK_WHEEL_POS_MAX + 1, 1) == 0,
              "position past the int16 wire limit rejected");
        CHECK(lk_motion_pos(ev) == before, "rejected samples move nothing");
      }
      printf("WHEEL ev_steps=%d ev_detents=%d direct_steps=%d vel_after=%d "
             "period=4080 detents=%d\n",
             lk_motion_pos(ev), ev_det, lk_motion_pos(dr),
             lk_wheel_velocity(ev), LK_WHEEL_RANGE);
    }
  }
  {
    /* IQS7222C slider position (regs 0x14 / 0x15) -> ROTATE: resolution
     * 96 maps 1:1 onto the grid, and the seam still folds (95 -> 2
     * is +3) through the same unwrap machinery. NOTE: reg numbers and the
     * slider-vs-wheel model are A-era detail — re-derive from C's docs
     * (see KIN_SPEC O7); grid math unchanged. */
    lk_wheel_cursor w;
    lk_event e;
    lk_wheel_cursor_init(&w, LK_WHEEL_RANGE);
    e = lk_iqs_slider(&w, 0, 96);
    CHECK(e.type == (uint16_t)LK_EV_ROTATE && e.a == 0,
          "C slider first reading emits no delta");
    e = lk_iqs_slider(&w, 24, 96);
    CHECK(e.a == 24 && e.b == 24, "C slider quarter turn is +24");
    lk_wheel_cursor_init(&w, LK_WHEEL_RANGE);
    (void)lk_iqs_slider(&w, 90, 96);
    e = lk_iqs_slider(&w, 95, 96);
    CHECK(e.a == 5, "C slider 90 -> 95 is +5");
    e = lk_iqs_slider(&w, 2, 96);
    CHECK(e.a == 3, "C slider seam 95 -> 2 folds to +3");
    /* Ring endpoint clamps to grid 95, adjacent to 0 across the seam:
     * from grid 0 the endpoint step is a single -1 wrap. */
    lk_wheel_cursor_init(&w, LK_WHEEL_RANGE);
    (void)lk_iqs_slider(&w, 0, 96);
    e = lk_iqs_slider(&w, 96, 96);
    CHECK(e.a == -1, "C slider endpoint pos == resolution is grid 95");
    /* Live resolution scales: 960-step range, half range is grid 48. */
    lk_wheel_cursor_init(&w, LK_WHEEL_RANGE);
    (void)lk_iqs_slider(&w, 0, 960);
    e = lk_iqs_slider(&w, 480, 960);
    CHECK(e.a == 48, "C slider resolution scales half range to +48");
    /* Zero (unprogrammed 0xB002) falls back to a raw 96 grid. */
    lk_wheel_cursor_init(&w, LK_WHEEL_RANGE);
    (void)lk_iqs_slider(&w, 0, 0);
    e = lk_iqs_slider(&w, 12, 0);
    CHECK(e.a == 12, "C slider zero resolution passes the grid through");
  }
  {
    /* IQS7222C gesture status (regs 0x16 / 0x17, Table A.6) drains to
     * TAP / SWIPE; flick rides as SWIPE with the flick flag, tap +
     * swipe pairs (App. B.2) arrive swipe-first. NOTE: A-era register
     * detail — re-derive from C's docs (see KIN_SPEC O7). */
    lk_event out[2];
    int n;
    n = lk_iqs_gesture(0x00, out, 2);
    CHECK(n == 0, "C gesture idle word drains to nothing");
    n = lk_iqs_gesture((uint16_t)LK_IQS_GEST_TAP, out, 2);
    CHECK(n == 1 && out[0].type == (uint16_t)LK_EV_TAP && out[0].a == 0,
          "C gesture tap bit drains to TAP");
    n = lk_iqs_gesture((uint16_t)LK_IQS_GEST_SWIPE, out, 2);
    CHECK(n == 1 && out[0].type == (uint16_t)LK_EV_SWIPE && out[0].a == 1 &&
              out[0].c == 0,
          "C gesture positive swipe drains to SWIPE +1");
    n = lk_iqs_gesture((uint16_t)(LK_IQS_GEST_SWIPE | LK_IQS_GEST_NEG), out, 2);
    CHECK(n == 1 && out[0].type == (uint16_t)LK_EV_SWIPE && out[0].a == -1 &&
              out[0].c == 0,
          "C gesture negative swipe drains to SWIPE -1");
    n = lk_iqs_gesture((uint16_t)LK_IQS_GEST_FLICK, out, 2);
    CHECK(n == 1 && out[0].type == (uint16_t)LK_EV_SWIPE && out[0].a == 1 &&
              out[0].c == (int16_t)LK_EV_SWIPE_FLICK,
          "C gesture flick drains to SWIPE with the flick flag");
    n = lk_iqs_gesture((uint16_t)(LK_IQS_GEST_FLICK | LK_IQS_GEST_NEG), out, 2);
    CHECK(n == 1 && out[0].a == -1 && out[0].c == (int16_t)LK_EV_SWIPE_FLICK,
          "C gesture negative flick keeps sign and flag");
    n = lk_iqs_gesture((uint16_t)(LK_IQS_GEST_SWIPE | LK_IQS_GEST_TAP), out, 2);
    CHECK(n == 2 && out[0].type == (uint16_t)LK_EV_SWIPE &&
              out[1].type == (uint16_t)LK_EV_TAP,
          "C gesture swipe+tap pair arrives swipe-first (B.2)");
    n = lk_iqs_gesture((uint16_t)(LK_IQS_GEST_SWIPE | LK_IQS_GEST_TAP), out, 1);
    CHECK(n == 1 && out[0].type == (uint16_t)LK_EV_SWIPE,
          "C gesture drain respects a cap of one");
    n = lk_iqs_gesture((uint16_t)LK_IQS_GEST_TAP, 0, 0);
    CHECK(n == 0, "C gesture drain with no room writes nothing");
  }
  {
    /* On-chip gestures drain through the host shim AND carry their live
     * meanings: TAP on HOME activates the sector under the finger (a = -1
     * keeps the parked play sector, whose link ENTERS PLAYING — the
     * transport lives there now, not on the ring), SWIPE/FLICK remain
     * unimplemented, and LONGPRESS is NOT back (2026-11-06, kestrel era:
     * back is the back SECTOR, KESTREL_LINK_POP). A hold only means
     * something on a wedge screen, where it is the hold side of the wedge.
     * Hold markers still tick the held counter. */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      lk_event out[2];
      lk_event hold;
      int n;
      CHECK(lk_screen(c) == 0, "gesture scene starts on home");
      n = lk_iqs_gesture((uint16_t)LK_IQS_GEST_SWIPE, out, 2);
      lk_tick(c, out, n);
      CHECK(lk_screen(c) == 0, "swipe leaves the screen put");
      n = lk_iqs_gesture((uint16_t)(LK_IQS_GEST_FLICK | LK_IQS_GEST_NEG), out,
                         2);
      lk_tick(c, out, n);
      CHECK(lk_screen(c) == 0, "flick leaves the screen put");
      n = lk_iqs_gesture((uint16_t)LK_IQS_GEST_TAP, out, 2);
      lk_tick(c, out, n);
      /* The shim tap carries sector 0 — the back sector — so on HOME it is
       * a refused back, not a transport toggle and not a navigation: the
       * screen stays put, the transport stays put, and the refusal is
       * NAMED (visibly refused, INTERACTION §4b). */
      CHECK(lk_screen(c) == (int)LK_SCREEN_HOME,
            "shim tap (sector 0, back) stays HOME");
      CHECK(lk_playing(c) == 1, "a refused back toggles no transport");
      CHECK(lk_reason(c) == (int)LK_REASON_OUT_OF_RANGE,
            "the root back names its refusal");
      hold = lk_iqs_hold(5);
      CHECK(hold.type == (uint16_t)LK_EV_TICK_HOLD && hold.a == 5,
            "short hold stays a hold marker");
      lk_tick(c, &hold, 1);
      hold = lk_iqs_hold(31);
      CHECK(hold.type == (uint16_t)LK_EV_LONGPRESS && hold.b == 31,
            "long hold becomes LONGPRESS");
      lk_tick(c, &hold, 1);
      CHECK(lk_playing(c) == 1 && lk_screen(c) == (int)LK_SCREEN_HOME,
            "LONGPRESS on HOME parks nothing (swallowed)");
      /* From another screen the same hold is NO LONGER the way back: back is
       * the back SECTOR. LONGPRESS only clears the hold clock. */
      lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
      lk_tick(c, 0, 0);
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "browse is reachable");
      hold = lk_iqs_hold(31);
      lk_tick(c, &hold, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE,
            "LONGPRESS no longer navigates (back is the back sector)");
    }
  }

  /* 3b. kestrel HOME ring exact checks (flag + API + input contract). */
  {
    /* The ring IS the landing screen: ON by default, NULL-safe, toggle
     * round-trips. */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      CHECK(lk_menu_polar(c) == 1, "the ring is the landing screen");
      CHECK(lk_menu_polar(0) == 0, "polar NULL reads OFF");
      lk_menu_polar_set(0, 1);
      lk_menu_polar_set(c, 1);
      CHECK(lk_menu_polar(c) == 1, "polar enables");
      lk_menu_polar_set(c, 0);
      CHECK(lk_menu_polar(c) == 0, "polar disables");
      /* Enabling alone parks the play sector with no motion. */
      polar_scene_run(polar_scene_index("polar_enable"), c);
      CHECK(lk_menu_polar(c) == 1, "enable scene leaves polar on");
      CHECK(lk_selection(c) == 2 /* KESTREL_SECTOR_PLAY */,
            "init parks the play sector");
      CHECK(lk_motion_pos(c) == 0, "enable moves no steps");
    }
  }
  {
    /* ROTATE on HOME pushes the same 96-grid steps verbatim: the grid moves
     * the selection (180 degrees over 4 x 12 steps) and the nearest-item
     * reselect lands on the middle sector. The sectors stay fixed. Motion is
     * still the odometer. */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      polar_scene_run(polar_scene_index("polar_rotate"), c);
      CHECK(lk_menu_polar(c) == 1, "rotate scene leaves polar on");
      CHECK(lk_motion_pos(c) == 48, "radial rotates stay verbatim (+48)");
      /* ROTATION IS THE CONTEXT PARAMETER (v0.12.0). On HOME that is volume:
       * 128 + 48 steps x gain 3 = 272, which CLAMPS to 255. The selection does
       * not move — that is the whole point of the change ("tap the ring, rotate
       * for volume / seek") — and the resolver proof lives in the browse
       * binary's kestrel-resolve gate (through kestrel_resolve, not a copy). */
      CHECK(lk_selection(c) == 2 /* KESTREL_SECTOR_PLAY */,
            "a HOME rotate moves no selection");
      CHECK(lk_volume(c) == 255, "48 steps sweep volume 128 -> 272, clamped to 255");
    }
  }
  {
    /* TAP carries a SECTOR INDEX now (v0.12.0, re-homed on kestrel): a = 1 on
     * HOME is the browse sector, whose link ENTERS the grid — and on BROWSE a
     * ROTATE walks the cursor while HOME's sector stays put. That is the
     * property worth pinning: one ring, one grid, and `lk_selection` reports
     * whichever is on screen rather than a stale field. (The old claim here
     * was "two rings, two nouns" — the crate ring is a grid now, and the
     * ring's geometry is the table's, not the model's.) */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "lk_init accepts the full arena");
    if (c != 0) {
      lk_event e;
      int i;
      lk_menu_polar_set(c, 1);
      e.type = (uint16_t)LK_EV_TAP;
      e.a = 1;
      e.b = 0;
      e.c = 0;
      lk_tick(c, &e, 1);
      e.type = (uint16_t)LK_EV_ROTATE;
      e.a = 1;
      lk_tick(c, &e, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "tap 1 enters browse");
      CHECK(lk_motion_pos(c) == 1, "the rotate still audits on browse");
      /* HOME's sector keeps what the tap selected; the cursor is what the
       * screen reports. Neither is the legacy `c->selection` field. */
      CHECK(lk_home_selection(c) == 1,
            "the BROWSE rotate left HOME's sector where the tap put it");
      CHECK(lk_selection(c) == lk_browse_cursor(&c->browse),
            "selection reports the browse cursor while BROWSE is on screen");
      CHECK(lk_browse_cursor(&c->browse) == 1,
            "one step walks the cursor to cell 1");
      /* ... and the walk is LINEAR (v0.12.5): four more detents cross the row
       * boundary, 1 -> 2 -> 3 -> 4 -> 5, instead of orbiting 2,0,1,2. That is
       * the core-level half of the rule the `browse-reach` gate walks
       * exhaustively; before it, `lk_browse_move(steps, 0)` wrapped inside the
       * three columns and no input could leave row 0 (GROUNDWORK §10). */
      for (i = 0; i < 4; i++)
        lk_tick(c, &e, 1);
      CHECK(lk_browse_cursor(&c->browse) == 5,
            "four more detents cross the grid's row boundary (1 -> 5)");
      CHECK(lk_motion_pos(c) == 5, "and every detent is still on the odometer");
      CHECK(lk_selection(c) == 5,
            "selection followed the cursor past the row boundary");
      CHECK(lk_menu_polar(c) == 1, "ticks keep the menu flag");
    }
  }
  {
    /* Disabling the menu leaves the empty backdrop: a fresh core with the
     * menu off and the same 60 ticks renders the same frame. */
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    CHECK(a != 0 && b != 0, "both arenas init");
    if (a != 0 && b != 0) {
      polar_scene_run(polar_scene_index("polar_roundtrip"), a);
      lk_menu_polar_set(b, 0);
      core_scene_run(core_scene_index("idle_60"), b);
      CHECK(lk_menu_polar(a) == 0, "roundtrip ends polar-off");
      CHECK(lk_frame_hash(a) == lk_frame_hash(b),
            "roundtrip frame == menu-off backdrop");
    }
  }
  {
    /* Settle is exact and stable: +600 idle ticks past the rotate tail
     * agree whether the run got there in one 600-tick idle or in the
     * scene's 120 plus 600 more (snapped, not creeping). The pie is drawn
     * now, so the settle is also visible in the frame; the equality is
     * the claim. The wheel overlay is gone by 180 idle ticks, so neither
     * run carries it at the comparison point. */
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    CHECK(a != 0 && b != 0, "both arenas init");
    if (a != 0 && b != 0) {
      lk_event e;
      uint64_t hs, hl;
      int i;
      polar_scene_run(polar_scene_index("polar_settle"), a);
      for (i = 0; i < 600; i++)
        lk_tick(a, 0, 0); /* +720 in all: past the overlay's 180-tick fade */
      hs = lk_frame_hash(a);
      lk_menu_polar_set(b, 1);      for (i = 0; i < 5; i++)
        lk_tick(b, 0, 0);
      e.type = (uint16_t)LK_EV_ROTATE;
      e.a = 12;
      e.b = 0;
      e.c = 0;
      for (i = 0; i < 4; i++)
        lk_tick(b, &e, 1);
      for (i = 0; i < 600; i++)
        lk_tick(b, 0, 0);
      hl = lk_frame_hash(b);
      CHECK(hs == hl, "settle is exact and stable (+720 == +600 idle)");
      /* The menu is drawn, so a travelling damp would also be visible: the
       * mid-damp frame is asserted to differ from the settled one elsewhere
       * (the golden scenes). The equality above is the model claim. */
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

  /* 4c. CD face exact checks (op cd_disc): phase-lock math, the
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
      uint64_t h1, h2;
      const lk_cost *k;
      core_scene_run(core_scene_index("cd_spin"), c);
      CHECK(lk_frame_stats(c).touched_pixels > 40000,
            "spin frame touches the disc area");
      h1 = lk_frame_hash(c);
      lk_tick(c, 0, 0);
      h2 = lk_frame_hash(c);
      CHECK(h1 != h2, "spin frame moves with phase");
      k = lk_cost(c);
      CHECK(k != 0, "cost report exists");
      if (k != 0)
        CHECK(k->audio_margin > 0, "cd keeps audio headroom");
    }
  }

  /* 4d. cover art (P1.2): binding, row band, draw hook, degenerate cases.
   *
   * The pixel contract these checks rely on is derived in cover_expect(): a
   * blitted RGB222 source byte round-trips to itself (low 6 bits) through
   * work -> c_quantize_frame, because lk_rgba_from222 only ever produces
   * exact quantiser levels and the dither snaps those. */
  {
    /* (2) A bound cover BLITS AT ITS EXACT SOURCE COLOURS.
     *
     * NO SCREEN CARRIES A FULL-FRAME COVER SINCE v0.12.0 (draw.c
     * k_screen_cover is all zeroes: BROWSE is a grid now and PLAYING's
     * visual is the CD face). The pixel claim did not die with the row, so this
     * check calls `lk_cover_blit_rows` — the public verb every screen row used
     * to reach through — instead of naming a screen. That keeps the contract
     * "a blitted RGB222 byte round-trips to itself" under test even though no
     * screen currently asks for it, and when a future screen turns the row back
     * on it inherits a proven path. The bound cover IS still reachable in the
     * product: as HOME's hub, scaled (the block below). */
    lk_core *ref = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *cov = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    uint64_t h_unbound = 0, h_bound = 0;
    CHECK(ref != 0 && cov != 0, "both arenas init for the bound-cover check");
    if (ref != 0 && cov != 0) {
      lk_tick(ref, 0, 0);
      lk_tick(cov, 0, 0);
      h_unbound = lk_frame_hash(ref);
      lk_cover_bind(cov, g_cover, 240, 240);
      CHECK(lk_cover_blit_rows(cov, 0, 0, 0, 240) == 240,
            "an explicit 1:1 blit hands over all 240 rows");
      c_quantize_frame(&cov->cc, 1);
      h_bound = lk_frame_hash(cov);
      CHECK(h_bound != h_unbound, "a bound cover changes the frame when blitted");
      {
        /* Pixels chosen well inside the round aperture (checked by hand:
         * dx^2 + dy^2 <= 120^2 for each). */
        static const int probes[4][2] = {
            {120, 120}, {100, 60}, {160, 180}, {60, 100}};
        const uint8_t *fb = lk_frame(cov);
        int p;
        for (p = 0; p < 4; p++) {
          int px = probes[p][0];
          int py = probes[p][1];
          CHECK(fb[py * 240 + px] == cover_expect(g_cover[py * 240 + px]),
                "cover pixel carries its source colour");
        }
      }
      /* HOME does NOT blit the full cover (the screen capability row says so),
       * but since the 2026-10-31 directives it paints the HUB with the WHOLE
       * cover SCALED into it (the medallion: layers.c lk_medallion_draw ->
       * draw.c lk_cover_blit_medallion; nearest, edge to edge, rotating one
       * step a second). So the frame moves INSIDE the medallion radius only,
       * and every pixel outside the rim stays byte-identical: the clip is the
       * medallion's circle, not a full-frame cover sneaking back in, and the
       * mapping is not a crop (the rim probes below say so). */
      {
        lk_core *hm = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
        lk_core *hr = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
        CHECK(hm != 0 && hr != 0, "both arenas init for the home check");
        if (hm != 0 && hr != 0) {
          lk_screen_request(hm, LK_SCREEN_HOME);
          lk_screen_request(hr, LK_SCREEN_HOME);
          lk_cover_bind(hm, g_cover, 240, 240);
          lk_tick(hm, 0, 0);
          lk_tick(hr, 0, 0);
          CHECK(lk_frame_hash(hm) != lk_frame_hash(hr),
                "a bound cover paints the HOME hub");
          {
            const uint8_t *fm = lk_frame(hm);
            const uint8_t *fr = lk_frame(hr);
            int inside = 0;
            int outside = 0;
            int x, y;
            for (y = 0; y < 240; y++) {
              for (x = 0; x < 240; x++) {
                const int dx = x - 120;
                const int dy = y - 120;
                const int r2 = dx * dx + dy * dy;
                if (fm[y * 240 + x] == fr[y * 240 + x])
                  continue;
                if (r2 <= LK_MEDALLION_R * LK_MEDALLION_R)
                  inside += 1;
                else if (r2 <= (LK_MEDALLION_R + 2) * (LK_MEDALLION_R + 2))
                  continue; /* the rim: identical with and without cover */
                else
                  outside += 1;
              }
            }
            CHECK(inside > 0, "the HOME hub pixels carry the cover");
            CHECK(outside == 0,
                  "HOME's cover is the medallion circle, not the whole frame");
            /* AVERAGED, not cropped and not point-sampled: the hub's centre
             * is the snapshot's centre texel (the average of source rows
             * and columns 120..121), and the hub's RIGHT RIM (120+88) is
             * the snapshot's last column — a 1:1 centre crop could only
             * ever reach source (208,120) there. The snapshot is UNDITHERED
             * RGB444, decoded here by hand, and the panel byte is that texel
             * quantised at the DESTINATION pixel (the rotation's rule since
             * the dither moved out of the snapshot): one texel, one panel
             * cell, one dither. */
            {
              const uint8_t *snap = lk_med_small(hm);
              const int dith = lk_tokens_dither_get(hm);
              CHECK(snap != 0, "the bound medallion has a snapshot");
              if (snap != 0) {
                CHECK(fm[120 * 240 + 120] ==
                          snap444_quant(snap, 88, 88, 120, 120, dith),
                      "the hub centre is the snapshot centre texel, quantised "
                      "at the panel pixel");
                CHECK(fm[120 * 240 + 208] ==
                          snap444_quant(snap, 88, 175, 208, 120, dith),
                      "the hub's right rim is the snapshot's last column, "
                      "quantised at the panel pixel");
              }
            }
          }
        }
      }
    }
  }
  {
    /* (3) THE ROW BAND IS EXACT. One row in, one dirty line, one changed
     * row; then a 40-row band and rows 0..199 untouched. */
    lk_core *ref = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *c = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    CHECK(ref != 0 && c != 0, "both arenas init for the row-band check");
    if (ref != 0 && c != 0) {
      const uint8_t *fref;
      const uint8_t *fcur;
      int r, x;
      lk_screen_request(ref, LK_SCREEN_BROWSE);
      lk_screen_request(c, LK_SCREEN_BROWSE);
      lk_tick(ref, 0, 0);
      lk_tick(c, 0, 0);
      CHECK(lk_frame_hash(ref) == lk_frame_hash(c),
            "row-band reference starts byte-identical");
      fref = lk_frame(ref);
      lk_cover_bind(c, g_cover, 240, 240);

      /* (3a) [100,101): exactly one dirty line, and only row 100 moves. */
      c_dirty_reset(&c->cc);
      CHECK(lk_cover_blit_rows(c, 0, 100, 100, 101) == 1,
            "a one-row band draws one row");
      CHECK(c_stats_get(&c->cc).dirty_lines == 1,
            "a one-row band marks exactly one dirty line");
      CHECK(c_stats_get(&c->cc).touched_pixels > 0,
            "the drawn row resolves pixels");
      /* The writer's dither (draw.c lk_draw: 0), so fcur is comparable to
       * the tick-produced fref — both are the same quantizer's output. */
      c_quantize_frame(&c->cc, 0);
      fcur = lk_frame(c);
      {
        int changed_rows = 0;
        for (r = 0; r < 240; r++) {
          int differ = 0;
          for (x = 0; x < 240; x++) {
            if (fcur[r * 240 + x] != fref[r * 240 + x])
              differ++;
          }
          if (differ != 0)
            changed_rows++;
          if (r == 100)
            CHECK(differ > 0, "the requested row did change");
          else
            CHECK(differ == 0, "every row outside the band is byte-identical");
        }
        CHECK(changed_rows == 1, "exactly one frame row changed");
      }

      /* (3b) [200,240): rows 0..199 untouched, the high band changed. The
       * core is UNBOUND for the redraw so the reset frame is the plain
       * unbound frame (a bound cover redraws with the cover — by design). */
      lk_cover_clear(c);
      lk_tick(c, 0, 0); /* full redraw: back to the unbound frame */
      CHECK(lk_frame_hash(c) == lk_frame_hash(ref),
            "a redraw restores the unbound frame");
      lk_cover_bind(c, g_cover, 240, 240);
      c_dirty_reset(&c->cc);
      CHECK(lk_cover_blit_rows(c, 0, 200, 200, 240) == 40,
            "a 40-row band draws 40 rows");
      CHECK(c_stats_get(&c->cc).dirty_lines == 40,
            "a 40-row band marks exactly 40 dirty lines");
      c_quantize_frame(&c->cc, 0);
      fcur = lk_frame(c);
      {
        int low_differ = 0;
        int high_differ = 0;
        for (r = 0; r < 240; r++) {
          for (x = 0; x < 240; x++) {
            if (fcur[r * 240 + x] != fref[r * 240 + x]) {
              if (r < 200)
                low_differ++;
              else
                high_differ++;
            }
          }
        }
        CHECK(low_differ == 0, "rows 0..199 are untouched by a [200,240) band");
        CHECK(high_differ > 0, "rows 200..239 did change");
      }
    }
  }
  {
    /* (4) FAST-FORWARD IS POINTER ARITHMETIC, NOT A SCAN. The cover is bound
     * at the middle of a guard-padded buffer, and the cover's OWN first 200
     * rows are POISONED under ASan — the source is valid only from row 200
     * onward. Blitting rows [200,240) must read only
     * src + 200*240 .. src + 240*240; any implementation that starts at the
     * bound pointer and walks (a copy, or a scan from row 0) reads the poison
     * and ASan aborts the run. (Without ASan this still proves no crash; the
     * printed line says which guarantee the build carried.) */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    uint8_t *mid = g_cover_pad + 48000; /* 200 rows of guard BELOW the cover */
    int rows;
    CHECK(c != 0, "arena init for the fast-forward check");
    /* Only the rows the blit is allowed to read are initialised. */
    for (i = 200 * 240; i < 240 * 240; i++)
      mid[i] = g_cover[i];
    if (c != 0) {
      lk_screen_request(c, LK_SCREEN_BROWSE);
      lk_tick(c, 0, 0);
      lk_cover_bind(c, mid, 240, 240);
#if LK_TEST_ASAN
      __asan_poison_memory_region(mid, (size_t)(200 * 240));
#endif
      c_dirty_reset(&c->cc);
      rows = lk_cover_blit_rows(c, 0, 200, 200, 240);
#if LK_TEST_ASAN
      __asan_unpoison_memory_region(mid, (size_t)(200 * 240));
#endif
      CHECK(rows == 40, "fast-forward blits the requested 40 rows");
      CHECK(c_stats_get(&c->cc).dirty_lines == 40,
            "fast-forward marks only the visible band");
      /* The blitted bytes are row 200's, not row 0's: source row 200 of the
       * pattern lands at panel row 200. */
      {
        const uint8_t *fb;
        c_quantize_frame(&c->cc, 1);
        fb = lk_frame(c);
        CHECK(fb[205 * 240 + 120] == cover_expect(g_cover[205 * 240 + 120]),
              "the high band carries the high source rows");
      }
      printf("COVER fast_forward rows=%d poisoned_rows=200 asan=%d\n", rows,
             LK_TEST_ASAN);
    }
  }
  {
    /* (5) DEGENERATE: nothing bound, an empty cover, inverted / off-panel
     * bands and fully off-panel origins all draw nothing and mark nothing. */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    uint64_t h0 = 0;
    CHECK(c != 0, "arena init for the degenerate-band check");
    if (c != 0) {
      lk_screen_request(c, LK_SCREEN_BROWSE);
      lk_tick(c, 0, 0);
      h0 = lk_frame_hash(c);

      /* NULL binding (never bound at all). */
      lk_cover_clear(c);
      c_dirty_reset(&c->cc);
      CHECK(lk_cover_blit_rows(c, 0, 0, 0, 240) == 0,
            "unbound core draws nothing");
      CHECK(c_stats_get(&c->cc).dirty_lines == 0,
            "unbound core marks nothing dirty");

      /* Zero-height cover. */
      lk_cover_bind(c, g_cover, 240, 0);
      c_dirty_reset(&c->cc);
      CHECK(lk_cover_blit_rows(c, 0, 0, 0, 240) == 0,
            "zero-height cover draws nothing");
      CHECK(c_stats_get(&c->cc).dirty_lines == 0,
            "zero-height cover marks nothing dirty");

      /* Inverted and empty ranges. */
      lk_cover_bind(c, g_cover, 240, 240);
      c_dirty_reset(&c->cc);
      CHECK(lk_cover_blit_rows(c, 0, 0, 200, 100) == 0,
            "inverted range draws nothing");
      CHECK(lk_cover_blit_rows(c, 0, 0, 5, 5) == 0,
            "empty range draws nothing");
      CHECK(lk_cover_blit_rows(c, 0, 0, 240, 300) == 0,
            "a band past the source rows draws nothing");
      CHECK(c_stats_get(&c->cc).dirty_lines == 0,
            "inverted/empty bands mark nothing dirty");

      /* Vertically off the panel: the whole band, or one row, lands off. A
       * negative origin is rejected outright (partial visibility is a BAND,
       * not a clipped placement). */
      CHECK(lk_cover_blit_rows(c, 0, 240, 0, 240) == 0,
            "y past the panel draws nothing");
      CHECK(lk_cover_blit_rows(c, 0, -240, 0, 240) == 0,
            "y above the panel draws nothing");
      CHECK(lk_cover_blit_rows(c, 0, -1, 0, 1) == 0,
            "a negative y draws nothing");
      /* Horizontally off the panel. */
      CHECK(lk_cover_blit_rows(c, 240, 0, 0, 240) == 0,
            "x past the right edge draws nothing");
      CHECK(lk_cover_blit_rows(c, -1, 0, 0, 240) == 0,
            "a negative x draws nothing");
      CHECK(lk_cover_blit_rows(c, -240, 0, 0, 240) == 0,
            "x left of the panel draws nothing");
      CHECK(c_stats_get(&c->cc).dirty_lines == 0,
            "off-panel origins mark nothing dirty");
      CHECK(lk_frame_hash(c) == h0, "degenerate bands move no frame byte");

      /* Partial visibility is the BAND's job: a band shorter than the cover,
       * placed at the bottom, draws only the rows that fit and dirties only
       * their lines. */
      c_dirty_reset(&c->cc);
      CHECK(lk_cover_blit_rows(c, 0, 200, 0, 240) == 40,
            "a band running off the bottom draws only the rows that fit");
      CHECK(c_stats_get(&c->cc).dirty_lines == 40,
            "a band running off the bottom dirties only its rows");

      /* Unbind -> the next tick is the unbound frame again (byte-identical). */
      lk_cover_clear(c);
      lk_tick(c, 0, 0);
      CHECK(lk_frame_hash(c) == h0, "clearing restores the unbound frame");
    }
  }
  {
    /* (6) BIND REJECTIONS: each leaves the previous binding intact, and the
     * core's own limits differ from the wasm surface's on purpose (a taller
     * source is legal here and clipped by the draw; the wasm entry caps h to
     * keep a host from claiming an absurd row count). */
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for the bind-rejection check");
    if (c != 0) {
      lk_cover_bind(c, g_cover, 240, 240);
      lk_cover_bind(c, g_cover + 1, 239, 240); /* stride < 240 */
      CHECK(c->cover_src == g_cover && c->cover_stride == 240 &&
                c->cover_h == 240,
            "stride < 240 is rejected and the binding survives");
      lk_cover_bind(c, g_cover, 240, -1); /* negative row count */
      CHECK(c->cover_h == 240,
            "negative height is rejected and the binding survives");
      /* h past the panel is LEGAL: a taller source is clipped by the draw.
       * The buffer is real here (g_cover_pad is 440 rows): the bind-time
       * snapshot averages every bound row, so an absurd row count against a
       * 240-row buffer would read past it. The wasm entry still caps h at
       * 1024 for the same reason (wasm_bridge.c). */
      lk_cover_bind(c, g_cover_pad, 240, 440);
      CHECK(c->cover_h == 440, "a taller-than-panel source binds");
      c_dirty_reset(&c->cc);
      CHECK(lk_cover_blit_rows(c, 0, 0, 0, 240) == 240,
            "a taller source draws the panel's rows");
      CHECK(c_stats_get(&c->cc).dirty_lines == 240,
            "the full panel band is dirty");
      /* NULL unbinds (the documented stop). */
      lk_cover_bind(c, 0, 0, 0);
      CHECK(c->cover_src == 0 && c->cover_stride == 0 && c->cover_h == 0,
            "NULL unbinds");
    }
  }
  {
    /* (7) DETERMINISM: the same bound cover over the same log is the same
     * frame twice, and it is NOT the unbound frame.
     *
     * ON HOME SINCE v0.12.0, not PLAYING. No screen blits a full-frame cover any
     * more (draw.c k_screen_cover is all zeroes), so a cover bound on PLAYING is
     * invisible and "bound != unbound" was testing a row that no longer exists.
     * HOME's hub is where a bound cover actually reaches the product — it is
     * scaled into the circle — so that is the frame this claim is made about. */
    lk_core *a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    int same = 1;
    int k;
    uint64_t hu = 0;
    CHECK(a != 0 && b != 0, "both arenas init for cover determinism");
    if (a != 0 && b != 0) {
      const uint8_t *fa, *fb;
      lk_cover_bind(a, g_cover, 240, 240);
      lk_cover_bind(b, g_cover, 240, 240);
      for (i = 0; i < 30; i++) {
        lk_tick(a, 0, 0);
        lk_tick(b, 0, 0);
      }
      CHECK(lk_frame_hash(a) == lk_frame_hash(b),
            "the same bound cover is deterministic across cores");
      fa = lk_frame(a);
      fb = lk_frame(b);
      for (k = 0; k < LK_COLOR_FB_BYTES; k++) {
        if (fa[k] != fb[k]) {
          same = 0;
          break;
        }
      }
      CHECK(same, "the same bound cover gives byte-identical frames");
      /* HOME unbound, same tick count, for the "not the unbound frame" half
       * (fresh core: the arena above was re-initialised). */
      {
        lk_core *u = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
        CHECK(u != 0, "unbound nowplay arena init");
        if (u != 0) {
          for (i = 0; i < 30; i++)
            lk_tick(u, 0, 0);
          hu = lk_frame_hash(u);
          CHECK(hu != lk_frame_hash(b), "a bound cover is not the unbound frame");
        }
      }
      printf("COVER determinism frame=0x%016llx unbound=0x%016llx\n",
             (unsigned long long)lk_frame_hash(b), (unsigned long long)hu);
    }
  }

  /* 4b. TEXT LAYOUT (docs/GLYPH_RUN.md): the six glyph-run gates. No frame
   * is involved — layout draws nothing yet — so this sits beside the scene
   * checks rather than inside them. */
  check_text_layout();

  /* 4c. PLAYING TEXT ROWS (T2 text layer): the state + time rows draw
   * through the MSDF pipeline with a bound face and nothing without one. */
  check_playing_text();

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
      g_failures++;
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
      g_failures++;
    }
    sa = lk_frame_stats(a);
    sb = lk_frame_stats(b);
    CHECK(sa.dirty_lines == sb.dirty_lines && sa.gfx_ops == sb.gfx_ops &&
              sa.touched_pixels == sb.touched_pixels,
          "polar redeterminism counters match");
  }

  /* ── power + status band (v0.12.0) ───────────────────────────────────────
   * The four always-on indicators (clock, play-state, volume, battery) are the
   * first thing in this core that draws WITHOUT a ring asking for it, so the
   * claims to pin are the ones a status band can get wrong:
   *   1. it is INSIDE the aperture (the stub's coordinates were outside it);
   *   2. an UNKNOWN battery is not a full one and not a flat one;
   *   3. an out-of-range sample is clamped, not refused and not trusted;
   *   4. the volume clamp holds at both ends. */
  {
    static uint8_t a1[LK_CORE_ARENA_BYTES];
    static uint8_t a2[LK_CORE_ARENA_BYTES];
    lk_core *unk = lk_init(a1, sizeof(a1), &LK_PROFILE_KIN_BASE);
    lk_core *ful = lk_init(a2, sizeof(a2), &LK_PROFILE_KIN_BASE);
    CHECK(unk != 0 && ful != 0, "both arenas init for the status band");
    if (unk != 0 && ful != 0) {
      lk_event pe;
      int pct = -1, chg = -1;
      int x, y, outside = 0, band_ink = 0;

      /* (1) READBACK: no sample yet means UNKNOWN, and the out-pointers are
       * left untouched (a caller cannot read a zeroed local as "flat"). */
      CHECK(lk_battery(unk, &pct, &chg) == 0, "a fresh core has no battery level");
      CHECK(pct == -1 && chg == -1, "an unknown level writes nothing through the out-pointers");

      /* (3) CLAMP: 150% and -20% are bad sensors, not refusals. */
      pe.type = (uint16_t)LK_EV_POWER;
      pe.a = 150;
      pe.b = 1;
      pe.c = 0;
      lk_tick(unk, &pe, 1);
      CHECK(lk_battery(unk, &pct, &chg) == 1 && pct == 100 && chg == 1,
            "an over-range sample clamps to 100 and marks charging");
      pe.a = -20;
      lk_tick(unk, &pe, 1);
      CHECK(lk_battery(unk, &pct, &chg) == 1 && pct == 0, "a negative sample clamps to 0");

      /* (4) VOLUME: clamped both ends, and the clamp is the stored value. */
      lk_volume_set(unk, 999);
      CHECK(lk_volume(unk) == 255, "volume clamps at 255");
      lk_volume_set(unk, -5);
      CHECK(lk_volume(unk) == 0, "volume clamps at 0");

      /* (1) GEOMETRY: every pixel of the band lies inside the aperture. The
       * ring's own arcs are at r 116 and the play marker in the hub; the check
       * is simply that nothing this layer paints escapes the disc, which is the
       * bug the stub's (16,8) clock would have shipped. */
      {
        static uint8_t a3[LK_CORE_ARENA_BYTES];
        lk_core *g = lk_init(a3, sizeof(a3), &LK_PROFILE_KIN_BASE);
        if (g != 0) {
          lk_tick(g, 0, 0);
          for (y = 0; y < LK_COLOR_H; y++) {
            for (x = 0; x < LK_COLOR_W; x++) {
              int dx = x - LK_RADIAL_CX, dy = y - LK_RADIAL_CY;
              const uint8_t *p =
                  &g->cc.work[((size_t)y * (size_t)LK_COLOR_STRIDE + (size_t)x) * 3u];
              int on = (p[0] != 0u || p[1] != 0u || p[2] != 0u);
              if (!on)
                continue;
              if (dx * dx + dy * dy <= LK_RADIAL_APERTURE_R * LK_RADIAL_APERTURE_R)
                band_ink += 1;
              else
                outside += 1;
            }
          }
          CHECK(outside == 0, "the status band paints nothing outside the aperture");
          CHECK(band_ink > 0, "the status band paints something");
        }
      }

      /* (2) UNKNOWN IS VISIBLE: "I don't know" occupies its place (a hollow
       * quarter-arc) and is NOT the same picture as a known level. */
      if (unk != 0 && ful != 0) {
        uint64_t hu, hf;
        lk_volume_set(unk, 128);
        lk_volume_set(ful, 128);
        lk_tick(unk, 0, 0);
        lk_tick(ful, 0, 0);
        hu = lk_frame_hash(unk);
        hf = lk_frame_hash(ful);
        CHECK(hu != hf, "an unknown battery is not the same picture as level 0");
      }
    }
  }

  /* ── the wheel is the CONTEXT PARAMETER (v0.12.0) ────────────────────────
   * Owner directive: "tap the ring and rotating it is just for actions like
   * volume / seek". The claim to pin is a SPLIT, not a value: a turn moves the
   * screen's continuous number, leaves the selection alone, and clamps instead of
   * wrapping. Both entry points are exercised — LK_EV_ROTATE and the wheel
   * samples a physical panel emits — because they reach the parameter by
   * different roads and a page only ever uses the second. */
  {
    static uint8_t pw1[LK_CORE_ARENA_BYTES];
    static uint8_t pw2[LK_CORE_ARENA_BYTES];
    lk_core *ev = lk_init(pw1, sizeof(pw1), &LK_PROFILE_KIN_BASE);
    lk_core *wh = lk_init(pw2, sizeof(pw2), &LK_PROFILE_KIN_BASE);
    CHECK(ev != 0 && wh != 0, "both arenas init for the context wheel");
    if (ev != 0 && wh != 0) {
      lk_event e;
      int i;

      /* HOME: a turn is volume, and the selection does not move. */
      lk_volume_set(ev, 128);
      CHECK(lk_selection(ev) == 2 /* KESTREL_SECTOR_PLAY */,
            "HOME starts parked on the play sector");
      e.type = (uint16_t)LK_EV_ROTATE;
      e.a = 96; /* a full turn at gain 3 = +288, i.e. past the top */
      e.b = 0;
      e.c = 0;
      lk_tick(ev, &e, 1);
      CHECK(lk_volume(ev) == 255, "a HOME turn clamps volume at 255, never wraps");
      CHECK(lk_selection(ev) == 2 /* KESTREL_SECTOR_PLAY */,
            "a HOME turn moves NO selection");
      CHECK(lk_motion_pos(ev) == 96, "the odometer still counts every step");

      /* The same on the wheel path (what /kin actually sends). */
      lk_wheel_config(wh, 4080, 24, 0);
      for (i = 0; i <= 96; i++) {
        (void)lk_wheel_sample(wh, (i * 4080) / 96, 1);
        lk_tick(wh, 0, 0);
      }
      (void)lk_wheel_sample(wh, 0, 0);
      lk_tick(wh, 0, 0);
      CHECK(lk_volume(wh) > 128, "a WHEEL turn raises volume on HOME");
      CHECK(lk_selection(wh) == 2 /* KESTREL_SECTOR_PLAY */,
            "a WHEEL turn moves NO selection either");

      /* PLAYING: the same gesture is seek, and volume is untouched. */
      lk_screen_request(ev, LK_SCREEN_PLAYING);
      lk_tick(ev, 0, 0);
      lk_seek_set(ev, 0);
      lk_volume_set(ev, 100);
      e.a = 96;
      lk_tick(ev, &e, 1);
      CHECK(lk_seek(ev) == (int)LK_SEEK_MAX, "a PLAYING turn scrubs seek to the end");
      CHECK(lk_volume(ev) == 100, "a PLAYING turn leaves volume alone");

      /* And seek clamps DOWN too. */
      e.a = -96;
      lk_tick(ev, &e, 1);
      CHECK(lk_seek(ev) == 0, "a negative PLAYING turn clamps seek at 0");

      /* BROWSE keeps the cursor: a turn there is the grid walk. */
      lk_screen_request(ev, LK_SCREEN_BROWSE);
      lk_tick(ev, 0, 0);
      {
        int before = lk_selection(ev);
        int vol_before = lk_volume(ev);
        e.a = 1;
        lk_tick(ev, &e, 1);
        CHECK(lk_selection(ev) == before + 1,
              "a BROWSE turn walks the cursor by one");
        CHECK(lk_volume(ev) == vol_before, "a BROWSE turn does not touch volume");
      }
    }
  }

  /* ── refusals are NAMED and VISIBLE (v0.12.0) ─────────────────────────
   * docs/INTERACTION.md §4.5: "a control with a failure that is not shown is
   * worse [than one with no possible failure]" — and the owner's directive was
   * "visibly refused". Every failing verb used to return a bare negative. These
   * checks pin the three parts: the code, the words, and the fact that the words
   * leave on their own. */
  {
    static uint8_t pr[LK_CORE_ARENA_BYTES];
    lk_core *c = lk_init(pr, sizeof(pr), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for refusals");
    if (c != 0) {
      uint8_t blob[64];
      size_t n;
      int i;

      CHECK(lk_reason(c) == (int)LK_REASON_NONE, "a fresh core has refused nothing");
      CHECK(lk_reason_text((int)LK_REASON_NONE)[0] == '\0',
            "the no-refusal label is the empty string, not a word");

      /* A screen id the registry does not have. */
      lk_screen_request(c, 99);
      CHECK(lk_reason(c) == (int)LK_REASON_OUT_OF_RANGE,
            "an unknown screen id is refused by name");
      CHECK(lk_reason_text(lk_reason(c))[0] != '\0',
            "a refusal has words the panel can draw");
      CHECK(lk_reason_ticks(c) > 0, "the refusal line is armed");

      /* It goes away on its own. */
      for (i = 0; i < (int)LK_REASON_TICKS + 2; i++)
        lk_tick(c, 0, 0);
      CHECK(lk_reason(c) == (int)LK_REASON_NONE,
            "a refusal expires without being acknowledged");
      CHECK(lk_reason_ticks(c) == 0, "the countdown is spent");

      /* A corrupt blob names the corruption, and lk_load's code is unchanged. */
      n = lk_save(c, blob, sizeof(blob));
      CHECK(n > 0, "save produces a blob");
      blob[0] = 'X'; /* break the magic */
      CHECK(lk_load(c, blob, n) == -3, "a bad magic still returns -3");
      CHECK(lk_reason(c) == (int)LK_REASON_BAD_BLOB, "a bad magic is refused as BAD_BLOB");

      /* A newer blob is a DIFFERENT refusal, not the same one. */
      n = lk_save(c, blob, sizeof(blob));
      blob[4] = 0x7F;
      blob[5] = 0x00; /* version 127 */
      CHECK(lk_load(c, blob, n) == -4, "a newer version still returns -4");
      CHECK(lk_reason(c) == (int)LK_REASON_BAD_VERSION,
            "a newer blob is refused as BAD_VERSION, not BAD_BLOB");

      /* A tap on an empty grid. */
      c->reg.crate.count = 0;
      lk_screen_request(c, LK_SCREEN_BROWSE);
      lk_tick(c, 0, 0);
      {
        lk_event e;
        e.type = (uint16_t)LK_EV_TAP;
        e.a = 0;
        e.b = 0;
        e.c = 0;
        lk_tick(c, &e, 1);
      }
      CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
            "tapping an empty crate is refused as EMPTY_CRATE");
    }
  }

  /* ── navigation stack: back pops exactly ONE (kestrel era) ──────────────
   * Back is the back SECTOR (clock angle 0 = 12 o'clock, KESTREL_LINK_POP),
   * never long-press. PLAYING reached from BROWSE returns to BROWSE, not
   * HOME; pop at root is refused. The stack is kestrel_stack_t (kestrel
   * native: depth counts the root, so 1 at HOME — see the browse binary's
   * kestrel-back gate for the screen-id transcript). */
  {
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for the nav stack");
    if (c != 0) {
      lk_event tap;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.b = 0;
      tap.c = 0;
      CHECK(lk_screen(c) == (int)LK_SCREEN_HOME, "nav starts at HOME");
      CHECK(lk_nav_depth(c) == 1, "nav starts at the root (depth 1)");
      CHECK(lk_screen_back(c) != 0, "back at HOME is refused");
      CHECK(lk_screen(c) == (int)LK_SCREEN_HOME, "back at HOME moves nothing");
      tap.a = 1;
      lk_tick(c, &tap, 1); /* HOME -> BROWSE */
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "tap 1 enters BROWSE");
      CHECK(lk_nav_depth(c) == 2, "HOME->BROWSE pushes to depth 2");
      tap.a = 0;
      lk_tick(c, &tap, 1); /* BROWSE cell 0 -> PLAYING */
      CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "BROWSE tap enters PLAYING");
      CHECK(lk_nav_depth(c) == 3, "BROWSE->PLAYING pushes to depth 3");
      /* Back via the sector (clock angle 0 = 12 o'clock, bezel radius:
       * the RING zone resolves sector 0, whose link is POP). */
      CHECK(lk_pointer_tap(c, 0, 118) == 0, "tapping 12 o'clock backs out");
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE,
            "PLAYING reached from BROWSE returns to BROWSE, not HOME");
      CHECK(lk_nav_depth(c) == 2, "one back pops exactly one");
      CHECK(lk_screen_back(c) == 0, "second back pops again");
      CHECK(lk_screen(c) == (int)LK_SCREEN_HOME, "BROWSE backs to HOME");
      CHECK(lk_nav_depth(c) == 1, "stack is the root at HOME");
      CHECK(lk_screen_back(c) != 0, "pop refused at root");
      /* Long-press is NOT back: it clears the hold clock and stays put. */
      lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
      lk_tick(c, 0, 0);
      {
        lk_event hold;
        hold.type = (uint16_t)LK_EV_LONGPRESS;
        hold.a = 0;
        hold.b = 31;
        hold.c = 0;
        lk_tick(c, &hold, 1);
      }
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE,
            "LONGPRESS is not back (stays on BROWSE)");
    }
  }

  /* ── PLAYING wedges: kestrel's table, the 88 px medallion ───────────────
   * Clock frame (kestrel's: 0 = top/BACK, 16384 = right/NEXT, 32768 =
   * bottom/PLAY-PAUSE, 49152 = left/PREV). Holds: right = fast-forward,
   * bottom = like, left = rewind. r < 88 is the cover: no action (the
   * medallion swallows it on the medallion screen — kestrel's own rule).
   * The resolver proof (exact centres, boundary angles, all six sectors)
   * lives in the browse binary's kestrel-resolve gate; here the DISPATCH is
   * pinned: every wedge tap/hold through the event queue does its verb. */
  {
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for PLAYING quadrants");
    if (c != 0) {
      int before;
      lk_event tap;
      lk_event hold;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
      hold.type = (uint16_t)LK_EV_LONGPRESS;
      hold.c = 0;
      /* Reach PLAYING the supported way: BROWSE cell 0. */
      tap.a = 1;
      tap.b = 0;
      lk_tick(c, &tap, 1);
      tap.a = 0;
      lk_tick(c, &tap, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "wedge scene is PLAYING");
      /* The medallion swallows (LK_PLAYING_DEAD_R IS LK_MEDALLION_R = 88).
       * Dispatch-level: no action, no refusal, no flash. */
      CHECK(lk_pointer_tap(c, 0, 87) == -1, "r=87 is the medallion");
      CHECK(lk_pointer_tap(c, 16384, 0) == -1, "r=0 is no action");
      /* The medallion edge resolves: r=88 is IN the wedge band, so the top
       * wedge fires and backs out (the stack, not HOME) — then re-enter. */
      CHECK(lk_pointer_tap(c, 0, 88) == 0, "r=88 is BACK (the medallion edge)");
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE,
            "the edge tap backs to BROWSE");
      tap.a = 0;
      tap.b = 0;
      lk_tick(c, &tap, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "cell 0 re-enters PLAYING");
      /* Each TAP quadrant. Bottom toggles transport. */
      before = lk_playing(c);
      tap.a = (int16_t)32768;
      tap.b = 100;
      lk_tick(c, &tap, 1);
      CHECK(lk_playing(c) != before, "bottom tap toggles play/pause");
      /* Right tap = NEXT. THE TRANSPORT IS A QUEUE, NOT A MODULO (v0.15.0):
       * with NO PACK MOUNTED there are no tracks, so NEXT refuses by name and
       * moves NOTHING — the grid's selection is the release cursor, not the
       * transport. The queue's own semantics (three presses from track 1 of a
       * three-track release return to track 1) are gated by test_weaver_queue,
       * which mounts a catalog; this block pins the unmounted contract. */
      {
        int sel0 = (int)c->reg.crate.selected;
        lk_seek_set(c, 100);
        tap.a = (int16_t)16384;
        tap.b = 100;
        lk_tick(c, &tap, 1);
        CHECK((int)c->reg.crate.selected == sel0,
              "right tap with no catalog moves no selection");
        CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
              "and it is refused by name (NO RECORDS)");
        CHECK(lk_seek(c) == 100, "and a refused step does not reset seek");
      }
      /* Left tap = prev track: the same refusal, the same stillness. */
      {
        int sel0 = (int)c->reg.crate.selected;
        tap.a = (int16_t)(45056 - 65536); /* 45056 wraps to int16 -20480 */
        tap.b = 100;
        lk_tick(c, &tap, 1);
        CHECK((int)c->reg.crate.selected == sel0,
              "left tap with no catalog moves no selection");
        CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
              "and it is refused by name");
      }
      /* Each HOLD quadrant. Right hold fast-forwards, left hold rewinds. */
      lk_seek_set(c, 100);
      hold.a = (int16_t)16384;
      hold.b = 100;
      lk_tick(c, &hold, 1);
      CHECK(lk_seek(c) == 100 + LK_PLAYING_FF_STEP, "right hold fast-forwards seek");
      hold.a = (int16_t)(45056 - 65536);
      hold.b = 100;
      lk_tick(c, &hold, 1);
      CHECK(lk_seek(c) == 100, "left hold rewinds seek");
      /* Dead zone: nothing moves, nothing refuses, nothing flashes. */
      {
        int playing0 = lk_playing(c);
        int seek0 = lk_seek(c);
        int sel0 = (int)c->reg.crate.selected;
        tap.a = 0;
        tap.b = 10;
        lk_tick(c, &tap, 1);
        CHECK(lk_playing(c) == playing0 && lk_seek(c) == seek0 &&
                  (int)c->reg.crate.selected == sel0,
              "the cover dead zone is no action");
      }
      /* Top tap = back to BROWSE (the stack, not HOME). */
      tap.a = 0;
      tap.b = 110;
      lk_tick(c, &tap, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "top tap backs to BROWSE");
    }
  }

  /* ── bottom hold likes exactly once; plain tap never likes (2026-11-06) ── */
  {
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for the like flag");
    if (c != 0) {
      lk_event tap;
      lk_event hold;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
      hold.type = (uint16_t)LK_EV_LONGPRESS;
      hold.c = 0;
      tap.a = 1;
      tap.b = 0;
      lk_tick(c, &tap, 1);
      tap.a = 0;
      lk_tick(c, &tap, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "like scene is PLAYING");
      /* THE LIKE'S ONE STORE (v0.16.1): the USER IMAGE's LIKED bitset at the
       * record the catalog owner NAMED. Nothing is named yet on this core, so
       * the head of the case is the REFUSAL, not a guess: the old code XORed a
       * crate row of `playing_liked` here, which is why a like never reached the
       * LIKED playlist (leafos_user.h "WHICH record"). */
      CHECK(lk_record_current(c) == -1, "no record is named on a fresh core");
      CHECK(lk_liked_count(c) == 0, "and the image starts with no likes");
      /* A plain bottom tap toggles transport and leaves liked alone. */
      {
        int playing0 = lk_playing(c);
        tap.a = (int16_t)32768;
        tap.b = 100;
        lk_tick(c, &tap, 1);
        CHECK(lk_playing(c) != playing0, "bottom tap toggles play/pause");
        CHECK(lk_liked_count(c) == 0, "a plain tap never likes");
      }
      /* The catalog owner names the record (the (release, track) -> record
       * index map is pica's, src/pack.c, so the core is TOLD, never guessing). */
      CHECK(lk_record_bind(c, 7) == LK_USER_OK, "the catalog names record 7");
      CHECK(lk_record_current(c) == 7, "and the core reports it back");
      CHECK(lk_liked(c, 7) == 0, "record 7 starts unliked");
      CHECK(lk_liked_count(c) == 0, "the image's count starts at 0");
      /* A bottom hold likes exactly once per activation, in the IMAGE. */
      hold.a = (int16_t)32768;
      hold.b = 100;
      lk_tick(c, &hold, 1);
      CHECK(lk_liked(c, 7) == 1, "bottom hold likes the NAMED record");
      CHECK(lk_liked_count(c) == 1, "and the LIKED row's count follows it");
      CHECK(lk_liked_mask(c, 0) == (uint32_t)(1u << 7),
            "word 0 names exactly the liked record");
      /* Twice is the original: a like is a XOR over the image, not a set. */
      lk_tick(c, &hold, 1);
      CHECK(lk_liked(c, 7) == 0, "a second hold takes it back");
      CHECK(lk_liked_count(c) == 0, "and the count returns to 0");
      /* A hold with NO named record refuses by name and writes nothing. */
      CHECK(lk_record_bind(c, LK_USER_LIKED_RECORDS) == LK_USER_ERR_RANGE,
            "an index past the bitset is refused");
      CHECK(lk_record_current(c) == 7, "and the refusal kept the old name");
      lk_record_unbind(c);
      lk_tick(c, &hold, 1);
      CHECK(lk_liked_count(c) == 0, "an UNNAMED record likes nothing");
      CHECK(lk_reason(c) == (int)LK_REASON_NO_CATALOG,
            "and says NO CATALOG MAP, not a guess");
    }
  }

  /* ── PLAYING quadrant face: four marks, one medallion ──────────────────
   * The decided look (layers.c lk_medallion_draw + lk_playing_ctrl): the ONE
   * 88 px medallion (averaged rotating cover bound, dark disc unbound),
   * 3 px SELECTION dividers from r 89.1 to the aperture, one glyph per
   * quadrant centred on its mid radius (~102 px) in a shared ~22x21 ink box,
   * the touched quadrant's glyph in SELECTION, and the 2 px SELECTION rim
   * at r 89..90. At rest the CD plate is nowhere: lk_cd_draw is not called,
   * so the rest frame owns no CD pixel. No font is bound in this runner, so
   * every assertion reads the work buffer (pre-dither RGB) or the frame
   * hash — the glyphs are line primitives and need no face.
   * Default palette: BASE = black, TEXT = white, SELECTION = (80,140,255).
   *
   *   chevron apex  (120,14)   TEXT white (untouched)
   *   pause bar     (113,222)  TEXT white while playing; the gap (120,222)
   *                               is NOT white then; paused, the play triangle
   *                               covers 110..130 there — in SELECTION, because
   *                               the bottom tap that paused it is the live touch
   *   next bar      (227,120)  TEXT white (untouched)
   *   prev bar      (12,120)   TEXT white (untouched)
   *   divider end   (203,37)   SELECTION (the w=0 ray's endpoint, plotted
   *                               exactly); (205,37) is the w=2 ray's endpoint,
   *                               which the old 2 px divider never painted
   *   divider start (183,57)   SELECTION: r 89.1, just outside the medallion
   *   centre        (120,120)  the averaged cover texel when bound (the
   *                               centre maps to the snapshot centre at any
   *                               rotation), the TEXT pip when unbound
   *   rim           (210,120)  SELECTION in all cases (r = 90)
   * The transport starts playing (lk_init), so the first frame shows pause
   * bars; a bottom tap flips it to the triangle. */
  {
    static uint8_t qa1[LK_CORE_ARENA_BYTES];
    static uint8_t qa2[LK_CORE_ARENA_BYTES];
    lk_core *a = lk_init(qa1, sizeof(qa1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(qa2, sizeof(qa2), &LK_PROFILE_KIN_BASE);
    CHECK(a != 0 && b != 0, "both arenas init for the quadrant face");
    if (a != 0 && b != 0) {
      lk_event tap;
      uint64_t hu;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
      tap.a = 1;
      tap.b = 0;
      lk_tick(a, &tap, 1); /* HOME -> BROWSE */
      tap.a = 0;
      lk_tick(a, &tap, 1); /* BROWSE cell 0 -> PLAYING */
      CHECK(lk_screen(a) == (int)LK_SCREEN_PLAYING, "quadrant scene is PLAYING");
      CHECK(lk_playing_scrub(a) == 0, "no scrub window on arrival");
      /* The four marks, read out of the work buffer (lk_ccanvas work is
       * RGB888 triplets, stride LK_COLOR_STRIDE). */
      {
        const uint8_t *p;
        p = &a->cc.work[((size_t)14 * LK_COLOR_STRIDE + 120u) * 3u];
        CHECK(p[0] == 255u && p[1] == 255u && p[2] == 255u,
              "the back chevron apex is TEXT white");
        p = &a->cc.work[((size_t)222 * LK_COLOR_STRIDE + 113u) * 3u];
        CHECK(p[0] == 255u && p[1] == 255u && p[2] == 255u,
              "pause bars show while playing");
        p = &a->cc.work[((size_t)222 * LK_COLOR_STRIDE + 120u) * 3u];
        CHECK(!(p[0] == 255u && p[1] == 255u && p[2] == 255u),
              "the pause gap is not white while playing");
        p = &a->cc.work[((size_t)120 * LK_COLOR_STRIDE + 227u) * 3u];
        CHECK(p[0] == 255u && p[1] == 255u && p[2] == 255u,
              "the next bar is TEXT white");
        p = &a->cc.work[((size_t)120 * LK_COLOR_STRIDE + 12u) * 3u];
        CHECK(p[0] == 255u && p[1] == 255u && p[2] == 255u,
              "the prev bar is TEXT white");
        p = &a->cc.work[((size_t)37 * LK_COLOR_STRIDE + 203u) * 3u];
        CHECK(p[0] == 80u && p[1] == 140u && p[2] == 255u,
              "the divider end is SELECTION");
        p = &a->cc.work[((size_t)37 * LK_COLOR_STRIDE + 205u) * 3u];
        CHECK(p[0] == 80u && p[1] == 140u && p[2] == 255u,
              "the third divider ray is SELECTION (3 px, not 2)");
        p = &a->cc.work[((size_t)57 * LK_COLOR_STRIDE + 183u) * 3u];
        CHECK(p[0] == 80u && p[1] == 140u && p[2] == 255u,
              "the divider starts outside the 88 medallion");
      }
      /* Bottom tap pauses: the bars become the triangle over 110..130, and
       * the touched quadrant carries the accent — (120,191) is SELECTION,
       * while the untouched chevron stays TEXT white. */
      tap.a = (int16_t)32768;
      tap.b = 100;
      lk_tick(a, &tap, 1);
      CHECK(lk_playing(a) == 0, "bottom tap pauses");
      CHECK(lk_playing_scrub(a) == 0, "a tap never arms the scrub window");
      {
        const uint8_t *p =
            &a->cc.work[((size_t)222 * LK_COLOR_STRIDE + 120u) * 3u];
        CHECK(p[0] == 80u && p[1] == 140u && p[2] == 255u,
              "paused: the touched quadrant's triangle is SELECTION");
        p = &a->cc.work[((size_t)14 * LK_COLOR_STRIDE + 120u) * 3u];
        CHECK(p[0] == 255u && p[1] == 255u && p[2] == 255u,
              "the untouched chevron stays TEXT white");
      }
      /* Settle before reading face pixels: the entry transition is long
       * settled by then too, and arriving on a screen arms no overlay. */
      for (i = 0; i < 200; i++)
        lk_tick(a, 0, 0);
      /* Unbound centre: the placeholder pip (TEXT) inside the medallion. */
      {
        const uint8_t *p =
            &a->cc.work[((size_t)120 * LK_COLOR_STRIDE + 120u) * 3u];
        CHECK(p[0] == 255u && p[1] == 255u && p[2] == 255u,
              "unbound centre is the TEXT pip");
        /* Top of the rim (120,30): r = 90 clears the chevron (y <= 27),
         * the back bar and the arcs, and no divider or glyph crosses it. */
        p = &a->cc.work[((size_t)30 * LK_COLOR_STRIDE + 120u) * 3u];
        CHECK(p[0] == 80u && p[1] == 140u && p[2] == 255u,
              "the medallion rim is SELECTION unbound");
      }
      hu = lk_frame_hash(a);
      /* Bound centre on two FRESH cores with the same log: deterministic, and
       * different from the unbound frame. Fresh cores (rather than replaying
       * core a's longer history) so both end on the same tick with every
       * transient — entry transition, flash, hint, scrim — equally dead. The
       * centre pixel is the scaled texel (119,119) of the g_cover pattern. */
      {
        static uint8_t qd1[LK_CORE_ARENA_BYTES];
        static uint8_t qd2[LK_CORE_ARENA_BYTES];
        lk_core *d1 = lk_init(qd1, sizeof(qd1), &LK_PROFILE_KIN_BASE);
        lk_core *d2 = lk_init(qd2, sizeof(qd2), &LK_PROFILE_KIN_BASE);
        CHECK(d1 != 0 && d2 != 0, "fresh arenas for the bound compare");
        if (d1 != 0 && d2 != 0) {
          lk_core *ds[2];
          int di;
          ds[0] = d1;
          ds[1] = d2;
          for (di = 0; di < 2; di++) {
            lk_cover_bind(ds[di], g_cover, 240, 240);
            tap.a = 1;
            tap.b = 0;
            lk_tick(ds[di], &tap, 1); /* HOME -> BROWSE */
            tap.a = 0;
            lk_tick(ds[di], &tap, 1); /* BROWSE cell 0 -> PLAYING */
            tap.a = (int16_t)32768;
            tap.b = 100;
            lk_tick(ds[di], &tap, 1); /* pause */
            for (i = 0; i < 200; i++)
              lk_tick(ds[di], 0, 0); /* settle */
          }
          CHECK(lk_playing(d1) == 0 && lk_playing(d2) == 0,
                "both replayed cores end paused");
          CHECK(lk_frame_hash(d1) == lk_frame_hash(d2),
                "the bound PLAYING frame is deterministic across cores");
          CHECK(lk_frame_hash(d1) != hu,
                "a bound cover is not the unbound frame");
          {
            const uint8_t *fb = lk_frame(d1);
            const uint8_t *p;
            CHECK(fb[120u * 240u + 120u] ==
                      cover_expect(g_cover[119u * 240u + 119u]),
                  "the medallion centre is the cover's centre texel (scaled)");
            /* The rim edges the art at r 53..54 in every case (bound or
             * not), read pre-dither so the probe is exact. */
            p = &d1->cc.work[((size_t)30 * LK_COLOR_STRIDE + 120u) * 3u];
            CHECK(p[0] == 80u && p[1] == 140u && p[2] == 255u,
                  "the medallion rim is SELECTION bound");
          }
          printf("QUADRANTS unbound=0x%016llx bound=0x%016llx\n",
                 (unsigned long long)hu,
                 (unsigned long long)lk_frame_hash(d1));
        }
      }
    }
  }

  /* ── PLAYING medallion flip: cover at rest, CD plate on scrub ──────────
   * The contract (layers.c lk_medallion_draw): a cover-bound PLAYING frame at
   * rest shows the rotating cover medallion and never calls lk_cd_draw; a
   * rewind (left) or fast-forward (right) hold flips the centre to the CD
   * plate for LK_PLAYING_SCRUB_TICKS, then the face returns to the cover on
   * its own. No font is bound, so the status text draws nothing and the
   * hashes below are the quadrant ink + medallion/plate only. The scrim is
   * given 200 idle ticks to die before any face pixel is read. */
  {
    static uint8_t fa1[LK_CORE_ARENA_BYTES];
    lk_core *c = lk_init(fa1, sizeof(fa1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for the medallion flip");
    if (c != 0) {
      lk_event tap;
      lk_event hold;
      uint64_t rest = 0;
      uint64_t scrub_r = 0;
      uint64_t scrub_l = 0;
      uint64_t back = 0;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
      hold.type = (uint16_t)LK_EV_LONGPRESS;
      hold.c = 0;
      tap.a = 1;
      tap.b = 0;
      lk_tick(c, &tap, 1); /* HOME -> BROWSE */
      tap.a = 0;
      lk_tick(c, &tap, 1); /* BROWSE cell 0 -> PLAYING */
      CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "flip scene is PLAYING");
      lk_cover_bind(c, g_cover, 240, 240);
      for (i = 0; i < 200; i++)
        lk_tick(c, 0, 0); /* settle the transition + flash */
      CHECK(lk_playing_scrub(c) == 0, "the flip scene starts at rest");
      rest = lk_frame_hash(c);
      /* At rest the centre IS the cover medallion (the averaged centre
       * texel), and the held quadrant's accent is gone with its flash. */
      CHECK(lk_frame(c)[120u * 240u + 120u] ==
                cover_expect(g_cover[119u * 240u + 119u]),
            "rest centre is the cover's centre texel");
      {
        const uint8_t *p =
            &c->cc.work[((size_t)120 * LK_COLOR_STRIDE + 227u) * 3u];
        CHECK(p[0] == 255u && p[1] == 255u && p[2] == 255u,
              "rest: the next glyph is TEXT (no stale accent)");
      }
      /* Fast-forward hold (right quadrant): the plate flips on. */
      hold.a = (int16_t)16384;
      hold.b = 100;
      lk_tick(c, &hold, 1);
      CHECK(lk_playing_scrub(c) == 1, "a right hold arms the scrub window");
      scrub_r = lk_frame_hash(c);
      CHECK(scrub_r != rest, "the plate frame differs from the rest frame");
      CHECK(lk_frame(c)[120u * 240u + 120u] !=
                cover_expect(g_cover[119u * 240u + 119u]),
            "scrub centre is the plate, not the cover texel");
      {
        const uint8_t *p =
            &c->cc.work[((size_t)120 * LK_COLOR_STRIDE + 227u) * 3u];
        CHECK(p[0] == 80u && p[1] == 140u && p[2] == 255u,
              "scrub: the held quadrant's glyph is SELECTION");
      }
      /* The window expires on its own: the face returns to the cover. The
       * full frame is NOT byte-identical — the medallion rotates one step a
       * second, so ~260 idle ticks move the art — but the centre texel is
       * rotation-invariant (it always maps to the snapshot centre), which is
       * what "the cover is back" means. A hold stamps no overlay, so the
       * face pixel reads undimmed throughout. */
      for (i = 0; i < (int)LK_PLAYING_SCRUB_TICKS + 200; i++)
        lk_tick(c, 0, 0);
      CHECK(lk_playing_scrub(c) == 0, "the scrub window expires");
      back = lk_frame_hash(c);
      CHECK(back != scrub_r, "expiry leaves the plate frame behind");
      CHECK(lk_frame(c)[120u * 240u + 120u] ==
                cover_expect(g_cover[119u * 240u + 119u]),
            "expiry returns the cover centre");
      /* Rewind hold (left quadrant): same flip, mirrored side. 45056 wraps
       * to int16 -20480 on the wire; the core reinterprets the bits. */
      hold.a = (int16_t)(45056 - 65536);
      hold.b = 100;
      lk_tick(c, &hold, 1);
      CHECK(lk_playing_scrub(c) == 1, "a left hold arms the scrub window");
      scrub_l = lk_frame_hash(c);
      CHECK(scrub_l != rest, "the rewind plate differs from rest too");
      CHECK(lk_frame(c)[120u * 240u + 120u] !=
                cover_expect(g_cover[119u * 240u + 119u]),
            "rewind centre is the plate, not the cover texel");
      {
        const uint8_t *p =
            &c->cc.work[((size_t)120 * LK_COLOR_STRIDE + 12u) * 3u];
        CHECK(p[0] == 80u && p[1] == 140u && p[2] == 255u,
              "rewind: the held quadrant's glyph is SELECTION");
      }
      for (i = 0; i < (int)LK_PLAYING_SCRUB_TICKS + 200; i++)
        lk_tick(c, 0, 0);
      CHECK(lk_playing_scrub(c) == 0, "the rewind window expires too");
      CHECK(lk_frame(c)[120u * 240u + 120u] ==
                cover_expect(g_cover[119u * 240u + 119u]),
            "rewind expiry returns the cover centre as well");
      /* CONFINED TO THE MEDALLION: the scrub frame shows a small disc in
       * the medallion, never a panel-scale plate. The plate draws at
       * LK_CD_SCRUB_R (cd.h), so every plate pixel satisfies r <= 32 —
       * measured here on the bare draw, where no quadrant ink can hide a
       * spill: a panel-scale plate would paint out to r 119. */
      {
        int x, y, plate = 0, escaped = 0;
        c_dirty_reset(&c->cc);
        c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
        lk_cd_draw(c);
        for (y = 0; y < LK_COLOR_H; y++) {
          for (x = 0; x < LK_COLOR_W; x++) {
            const uint8_t *q =
                &c->cc.work[((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u];
            int dx = x - LK_RADIAL_CX, dy = y - LK_RADIAL_CY;
            if (q[0] == 0u && q[1] == 0u && q[2] == 0u)
              continue;
            plate += 1;
            if (dx * dx + dy * dy > LK_CD_SCRUB_R * LK_CD_SCRUB_R)
              escaped += 1;
          }
        }
        CHECK(plate > 0, "the scrub plate paints a small disc");
        CHECK(escaped == 0, "no plate pixel leaves the scrub radius");
        printf("MEDALLION plate=%d escaped=%d\n", plate, escaped);
      }
      printf("MEDALLION rest=0x%016llx ff=0x%016llx rw=0x%016llx\n",
             (unsigned long long)rest, (unsigned long long)scrub_r,
             (unsigned long long)scrub_l);
    }
  }

  /* ── ONE medallion on every screen (LK_MEDALLION_R = 88) ───────────────
   * The contract (leafos_core.h: the medallion block): a single constant
   * defines the clipped draw area; the ring's inner radius equals it; the
   * the back sector owns 12 o'clock on every non-HOME screen; and prims painted
   * inside it are clipped to the circle (draw.c lk_medallion_inside). */
  {
    static uint8_t m1[LK_CORE_ARENA_BYTES];
    static uint8_t m3[LK_CORE_ARENA_BYTES];
    lk_core *c = lk_init(m1, sizeof(m1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for the medallion radius");
    if (c != 0) {
      /* (1) ONE constant, and the ring's inner radius equals it. */
      CHECK(LK_MEDALLION_R == 88, "the medallion radius is 88");
      CHECK(LK_RADIAL_HUB_R == LK_MEDALLION_R,
            "the hub radius IS the medallion radius");
      CHECK(LK_RADIAL_RING_IN == LK_MEDALLION_R,
            "the ring's inner radius IS the medallion radius");
      CHECK(LK_PLAYING_DEAD_R == LK_MEDALLION_R,
            "the PLAYING hit-test radius IS the medallion radius");
      CHECK(LK_PLAYING_COVER_R == LK_MEDALLION_R,
            "the PLAYING art radius IS the medallion radius");
      /* (2) No sector band starts inside it: BASE off the clear plane, fill
       * every sector, and require every painted pixel outside 52. */
      {
        lk_radial_t r;
        int x, y, inside = 0, painted = 0;
        lk_tokens_bg_set(c, 64, 64, 64, 255);
        lk_radial_init(&r, 8);
        c_dirty_reset(&c->cc);
        c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
        (void)lk_radial_fill_sectors(c, &r, -1, 255);
        for (y = 0; y < LK_COLOR_H; y++) {
          for (x = 0; x < LK_COLOR_W; x++) {
            const uint8_t *p =
                &c->cc.work[((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u];
            int dx = x - LK_RADIAL_CX, dy = y - LK_RADIAL_CY;
            if (p[0] == 0u && p[1] == 0u && p[2] == 0u)
              continue;
            painted += 1;
            if (dx * dx + dy * dy <= LK_MEDALLION_R * LK_MEDALLION_R)
              inside += 1;
          }
        }
        CHECK(painted > 0, "the sector fill paints");
        CHECK(inside == 0, "no sector pixel starts inside the medallion");
        printf("MEDALLION ring painted=%d inside=%d\n", painted, inside);
      }
      /* (3) The medallion swallows input on all three screens: a pointer
       * the medallion swallows r < 88 on the medallion screen (kestrel's
       * own rule), the grid covers the centre on BROWSE, and HOME's centre
       * falls through to a refused back (the
       * cover owns the centre on every screen). */
      {
        lk_event tap;
        int sel0;
        tap.type = (uint16_t)LK_EV_TAP;
        tap.c = 0;
        /* HOME: the medallion has no wedge of its own — a centre tap falls
         * through to the top wedge (back), which is refused at the root.
         * No action, no movement, but a NAMED refusal (visibly refused). */
        sel0 = lk_selection(c);
        CHECK(lk_pointer_tap(c, 0, 30) == -1, "HOME swallows r=30");
        CHECK(lk_selection(c) == sel0, "HOME swallow moves no selection");
        CHECK(lk_screen(c) == (int)LK_SCREEN_HOME, "HOME swallow stays put");
        CHECK(lk_pointer_tap(c, 0, 87) == -1, "HOME swallows r=87");
        CHECK(lk_pointer_tap(c, 0, 88) == -1, "r=88 reaches the ring (back refused)");
        CHECK(lk_reason(c) == (int)LK_REASON_OUT_OF_RANGE,
              "the root back names its refusal");
        /* BROWSE: the carousel covers the centre — a centre tap selects the
         * centred cover (the cursor) and enters PLAYING. */
        tap.a = 1;
        tap.b = 0;
        lk_tick(c, &tap, 1);
        CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "tap enters BROWSE");
        CHECK(lk_pointer_tap(c, 8192, 30) == 0, "BROWSE centre tap selects");
        CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING,
              "the cell tap enters PLAYING");
        CHECK((int)c->reg.crate.selected == 0,
              "clock 8192 at r=30 is the centre: the centred cursor (0)");
        /* PLAYING: back out, re-enter at cell 0, then probe the centre. */
        CHECK(lk_screen_back(c) == 0, "back to the grid");
        tap.a = 0;
        tap.b = 0;
        lk_tick(c, &tap, 1);
        CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "cell 0 re-enters PLAYING");
        {
          int playing0 = lk_playing(c);
          int seek0 = lk_seek(c);
          CHECK(lk_pointer_tap(c, 16384, 30) == -1, "PLAYING swallows r=30");
          CHECK(lk_playing(c) == playing0 && lk_seek(c) == seek0,
                "PLAYING swallow changes nothing");
          CHECK(lk_pointer_tap(c, 16384, 87) == -1, "PLAYING swallows r=87");
          CHECK(lk_pointer_hold(c, 16384, 87) == -1, "holds swallow too");
        }
      }
      /* (4) Freeform clipped surface: a rect larger than the medallion paints
       * only the circle (draw.c lk_medallion_inside is the clip). */
      {
        lk_core *g = lk_init(m3, sizeof(m3), &LK_PROFILE_KIN_BASE);
        if (g != 0) {
          lk_rgba red = {255u, 0u, 0u, 255u};
          int x, y, leaked = 0, ink = 0;
          c_dirty_reset(&g->cc);
          c_clear(&g->cc, (lk_rgba){0u, 0u, 0u, 255u});
          lk_medallion_rect(g, 60, 60, 120, 120, red);
          for (y = 0; y < LK_COLOR_H; y++) {
            for (x = 0; x < LK_COLOR_W; x++) {
              const uint8_t *p =
                  &g->cc.work[((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u];
              int dx = x - LK_RADIAL_CX, dy = y - LK_RADIAL_CY;
              int in_med =
                  dx * dx + dy * dy <= LK_MEDALLION_R * LK_MEDALLION_R;
              if (p[0] == 255u && p[1] == 0u && p[2] == 0u)
                ink += 1;
              if (!in_med && (p[0] != 0u || p[1] != 0u || p[2] != 0u))
                leaked += 1;
            }
          }
          CHECK(ink > 0, "the clipped rect paints the medallion");
          CHECK(leaked == 0, "nothing paints outside radius 88");
          printf("MEDALLION clip ink=%d leaked=%d\n", ink, leaked);
        }
      }
    }
  }

  /* ── The medallion rotates one step a second (tick-driven) ─────────────
   * Default content is the playing cover; the step advances exactly every 60
   * ticks. The frame at t equals t+59 and differs from t+60 (same log, same
   * state, only the tick moves) — deterministic, and driven by the tick
   * counter, never a clock. The rotation samples the small averaged buffer,
   * never the full-size source (draw.c lk_cover_blit_medallion): mutating
   * the source after the bind moves nothing until a rebind refreshes the
   * snapshot. */
  {
    static uint8_t r1[LK_CORE_ARENA_BYTES];
    static uint8_t r2[LK_CORE_ARENA_BYTES];
    lk_core *a = lk_init(r1, sizeof(r1), &LK_PROFILE_KIN_BASE);
    lk_core *b = lk_init(r2, sizeof(r2), &LK_PROFILE_KIN_BASE);
    CHECK(a != 0 && b != 0, "both arenas init for medallion rotation");
    if (a != 0 && b != 0) {
      lk_event tap;
      uint64_t h0, h59, h60;
      uint32_t t0;
      int32_t a0, a60;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
      tap.a = 1;
      tap.b = 0;
      lk_tick(a, &tap, 1);
      lk_tick(b, &tap, 1);
      tap.a = 0;
      lk_tick(a, &tap, 1);
      lk_tick(b, &tap, 1);
      CHECK(lk_screen(a) == (int)LK_SCREEN_PLAYING, "rotation scene is PLAYING");
      lk_cover_bind(a, g_cover, 240, 240);
      lk_cover_bind(b, g_cover, 240, 240);
      /* Settle past the entry transition, the flash, the hint and the arrival
       * scrim (all static ink after that), then align to a whole second: the
       * step boundary is what this gate measures. */
      for (i = 0; i < 200; i++) {
        lk_tick(a, 0, 0);
        lk_tick(b, 0, 0);
      }
      while (lk_tick_index(a) % 60u != 0u) {
        lk_tick(a, 0, 0);
        lk_tick(b, 0, 0);
      }
      t0 = lk_tick_index(a);
      a0 = lk_medallion_angle(a);
      h0 = lk_frame_hash(a);
      CHECK(lk_frame_hash(a) == lk_frame_hash(b),
            "rotation start is deterministic");
      /* b stays at t0 as the cross-core reference; only a advances. */
      for (i = 0; i < 59; i++)
        lk_tick(a, 0, 0);
      h59 = lk_frame_hash(a);
      CHECK(h59 == h0, "t+59 is the same frame (no step yet)");
      /* How many bytes the step moves: capture the t0+59 frame (== the t0
       * frame, same angle), step once, and count. */
      {
        static uint8_t f0[LK_COLOR_W * LK_COLOR_H];
        const uint8_t *fb;
        int k, diff = 0;
        (void)memcpy(f0, lk_frame(a), sizeof(f0));
        lk_tick(a, 0, 0);
        h60 = lk_frame_hash(a);
        CHECK(h60 != h0, "t+60 steps the medallion");
        fb = lk_frame(a);
        for (k = 0; k < LK_COLOR_W * LK_COLOR_H; k++) {
          if (f0[k] != fb[k])
            diff += 1;
        }
        CHECK(diff > 0, "the step moves bytes");
        CHECK(lk_frame_hash(b) == h0, "t0 is deterministic across cores");
        printf("MEDALLION_ROT differing_bytes=%d\n", diff);
      }
      a60 = lk_medallion_angle(a);
      CHECK((a60 - a0 == (int32_t)LK_MEDALLION_STEP_BAM) ||
                (a0 == 63 * (int32_t)LK_MEDALLION_STEP_BAM && a60 == 0),
            "the step is exactly one medallion step");
      CHECK(lk_tick_index(a) == t0 + 60u, "sixty ticks elapsed");
      printf("MEDALLION_ROT t=%u h0=0x%016llx h60=0x%016llx ang0=%d ang60=%d\n",
             (unsigned)t0, (unsigned long long)h0, (unsigned long long)h60,
             (int)a0, (int)a60);
      /* The rotation is snapshot-bound: mutating the source after the bind
       * moves nothing (the sampler never reads it); rebinding refreshes the
       * snapshot and the frame moves again. */
      {
        uint64_t hm, hr;
        int k;
        for (k = 0; k < 1000; k++)
          g_cover[k] ^= 0x3Fu;
        lk_tick(a, 0, 0);
        hm = lk_frame_hash(a);
        CHECK(hm == h60, "a mutated source moves nothing without a rebind");
        lk_cover_bind(a, g_cover, 240, 240);
        lk_tick(a, 0, 0);
        hr = lk_frame_hash(a);
        CHECK(hr != h60, "a rebind refreshes the snapshot");
        cover_fill();
        lk_cover_bind(a, g_cover, 240, 240);
      }
    }
  }

  /* ── Cover downscale: area-averaged to the medallion's own resolution ──
   * The bound source is accepted at its own stride/height and box-averaged
   * (integer) down to the medallion's 2r resolution, and stored UNDITHERED at
   * RGB444 — not point-sampled, not pre-quantised to the panel, and not
   * dithered here at all (the dither is the destination pixel's, radial.c).
   * A known 240x240 gradient downscales to 176x176 with the expected averaged
   * values: source byte (x*2)&0x3F (x-only, one row band), dest boxes from
   * x0 = u*240/176, x1 = (u+1)*240/176 (floor). Three probes, each derived by
   * hand from the documented filter (draw.c lk_cover_resample), read as the
   * snapshot's two bytes `(g << 4) | b` then `r`, nibble * 17:
   *
   *   (u,v) = (0,0): box {col 0} — one texel, passes through: (0,0,0).
   *   (u,v) = (2,0): box {cols 2,3} = bytes 4,6: channels (0,0,0) and
   *     (0,85,170); average (0,85,85) = nibbles (0,5,5): 0x55, 0x00. The
   *     nearest source column (3) carries (0,85,170) = 0x5A, so the average
   *     is not the point sample.
   *   (u,v) = (5,0): box {cols 6,7} = bytes 12,14: channels (0,255,0) and
   *     (0,255,170); average (0,255,85) = nibbles (0,15,5): 0xF5, 0x00.
   *     Nearest column (7) is (0,255,170) = 0xFA.
   *
   * Every probe differs from its nearest sample — the average moved it — and
   * equals the hand average at four bits per channel, which is what the
   * undithered snapshot keeps. lk_med_small reads the snapshot the bind wrote
   * (leafos_core.h). */
  {
    static uint8_t g_grad[LK_COLOR_W * LK_COLOR_H];
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    const uint8_t *snap;
    int x, y;
    CHECK(c != 0, "arena init for the cover downscale");
    if (c != 0) {
      for (y = 0; y < LK_COLOR_H; y++)
        for (x = 0; x < LK_COLOR_W; x++)
          g_grad[y * LK_COLOR_W + x] = (uint8_t)((x * 2) & 0x3F);
      lk_cover_bind(c, g_grad, LK_COLOR_W, LK_COLOR_H);
      snap = lk_med_small(c);
      CHECK(snap != 0, "the bind wrote a snapshot");
      if (snap != 0) {
        CHECK(snap[0] == 0x00u && snap[1] == 0x00u,
              "a one-texel box passes through (0,0)");
        CHECK(snap[2u * 2u] == 0x55u && snap[2u * 2u + 1u] == 0x00u,
              "box {2,3} averages to nibbles (0,5,5), not the nearest 0x5A");
        CHECK(snap[5u * 2u] == 0xF5u && snap[5u * 2u + 1u] == 0x00u,
              "box {6,7} averages to nibbles (0,15,5), not the nearest 0xFA");
      }
      printf("DOWNSCALE snap00=%02x%02x snap02=%02x%02x snap05=%02x%02x\n",
             snap != 0 ? snap[1] : 0u, snap != 0 ? snap[0] : 0u,
             snap != 0 ? snap[5] : 0u, snap != 0 ? snap[4] : 0u,
             snap != 0 ? snap[11] : 0u, snap != 0 ? snap[10] : 0u);
      lk_cover_clear(c);
    }
  }

  /* ── The wheel overlay: above the face, below the controls ───────────────
   * A wheel turn that changes a continuous parameter stamps the tick (seek
   * on PLAYING here, volume on HOME); lk_scrim_alpha derives the composite
   * alpha — 64/96/128 over the first ticks, 128 held, then a linear fade to
   * 0 by 180 ticks of inactivity. The layer sits above the face and below
   * the controls (draw.c lk_draw): a control glyph stays bright while the
   * face pixel behind the scrim dims. Taps during the scrim still fire;
   * a tap itself stamps nothing, and neither does arriving on a screen. */
  {
    static uint8_t s1[LK_CORE_ARENA_BYTES];
    lk_core *c = lk_init(s1, sizeof(s1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for the scrim");
    if (c != 0) {
      lk_event tap;
      uint8_t glyph0[3] = {0u, 0u, 0u};
      uint8_t face0[3] = {0u, 0u, 0u};
      int fx = 120, fy = 120;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
      tap.a = 1;
      tap.b = 0;
      lk_tick(c, &tap, 1);
      tap.a = 0;
      lk_tick(c, &tap, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "scrim scene is PLAYING");
      lk_cover_bind(c, g_cover, 240, 240);
      for (i = 0; i < 200; i++)
        lk_tick(c, 0, 0); /* settle; arriving on PLAYING stamps nothing */
      CHECK(lk_scrim_alpha(c) == 0, "an idle core carries no scrim");
      /* Snapshot the settled, unscrimmed pixels: the next glyph (a CONTROL,
       * above the scrim) and the medallion centre (FACE, below it — the
       * centre texel is rotation-invariant, so the dimming claim survives
       * the rotating art). The g_cover centre is (85,0,85): bright enough
       * that halving it is strict on two channels. */
      {
        const uint8_t *pg =
            &c->cc.work[((size_t)120 * LK_COLOR_STRIDE + 227u) * 3u];
        const uint8_t *pf =
            &c->cc.work[((size_t)120 * LK_COLOR_STRIDE + 120u) * 3u];
        glyph0[0] = pg[0];
        glyph0[1] = pg[1];
        glyph0[2] = pg[2];
        face0[0] = pf[0];
        face0[1] = pf[1];
        face0[2] = pf[2];
        fx = 120;
        fy = 120;
        CHECK((int)face0[0] + (int)face0[1] + (int)face0[2] >= 150,
              "the centre art pixel is bright enough to dim visibly");
      }
      /* Turn the wheel: PLAYING's parameter is seek, and a seek turn
       * stamps the tick. (The tap that toggles play stamps nothing.) */
      tap.type = (uint16_t)LK_EV_ROTATE;
      tap.a = 6;
      tap.b = 0;
      lk_tick(c, &tap, 1);
      CHECK(lk_scrim_alpha(c) == 64, "one tick after a wheel turn the scrim is 64");
      lk_tick(c, 0, 0);
      CHECK(lk_scrim_alpha(c) == 96, "the scrim rises to 96");
      lk_tick(c, 0, 0);
      CHECK(lk_scrim_alpha(c) == 128, "the scrim reaches full 50 percent");
      /* The flash is spent after 6 ticks but the scrim holds: the glyph is
       * byte-identical while the face pixel dims. */
      for (i = 0; i < 6; i++)
        lk_tick(c, 0, 0);
      CHECK(lk_scrim_alpha(c) == 128, "the scrim holds at 128");
      {
        const uint8_t *pg =
            &c->cc.work[((size_t)120 * LK_COLOR_STRIDE + 227u) * 3u];
        const uint8_t *pf =
            &c->cc.work[((size_t)fy * LK_COLOR_STRIDE + (size_t)fx) * 3u];
        CHECK(pg[0] == glyph0[0] && pg[1] == glyph0[1] && pg[2] == glyph0[2],
              "the control glyph is undimmed above the scrim");
        CHECK(pf[0] <= face0[0] && pf[1] <= face0[1] && pf[2] <= face0[2],
              "the face pixel dims under the scrim");
        CHECK(pf[0] < face0[0] || pf[1] < face0[1] || pf[2] < face0[2],
              "the dimming is strict on a bright pixel");
        CHECK(pg[0] > pf[0] || pg[1] > pf[1] || pg[2] > pf[2],
              "the glyph is brighter than the scrimmed face");
      }
      /* Fade: at 179 ticks of inactivity the alpha is on its way down; at
       * 180 it is gone. (9 idle ticks have passed since the wheel turn.) */
      for (i = 0; i < 170; i++)
        lk_tick(c, 0, 0);
      CHECK(lk_scrim_alpha(c) == 4, "the scrim fades to 4 by tick 179");
      lk_tick(c, 0, 0);
      CHECK(lk_scrim_alpha(c) == 0, "the scrim is gone by 180 idle ticks");
      /* The negative: a tap on a control stamps NOTHING -- only a wheel
       * turn changing volume/seek fades the overlay. */
      tap.type = (uint16_t)LK_EV_TAP;
      tap.a = (int16_t)32768;
      tap.b = 100;
      lk_tick(c, &tap, 1);
      CHECK(lk_scrim_alpha(c) == 0, "a tap does not arm the wheel overlay");
      tap.type = (uint16_t)LK_EV_ROTATE;
      /* Taps during the scrim still fire: re-arm with a wheel turn, then
       * tap NEXT up-scrim. The tap adds no stamp of its own. */
      tap.a = 6;
      tap.b = 0;
      lk_tick(c, &tap, 1);
      CHECK(lk_scrim_alpha(c) > 0, "the scrim is up again");
      {
        int sel0 = (int)c->reg.crate.selected;
        /* The tap REACHES the handler during the scrim — the refusal is proof
         * it fired — but with no catalog there is no queue to step. */
        CHECK(lk_pointer_tap(c, 16384, 100) == -1,
              "a NEXT tap during the scrim is refused (there is no queue)");
        CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
              "and it says NO RECORDS");
        CHECK((int)c->reg.crate.selected == sel0,
              "the scrimmed tap moves no selection");
        CHECK(lk_scrim_alpha(c) > 0, "under the scrim the tap fired under");
      }
      printf("SCRIM glyph=%u,%u,%u face=%u,%u,%u at=(%d,%d)\n",
             (unsigned)glyph0[0], (unsigned)glyph0[1], (unsigned)glyph0[2],
             (unsigned)face0[0], (unsigned)face0[1], (unsigned)face0[2], fx, fy);
    }
  }

  /* ── The wheel overlay's gate, per screen ───────────────────────────────
   * HOME rotate is VOLUME: it stamps. BROWSE rotate is the CoverFlow
   * CURSOR: it stamps nothing, however far the cursor walks. Screen
   * arrival (the tap that navigates) stamps nothing either. */
  {
    static uint8_t s2[LK_CORE_ARENA_BYTES];
    lk_core *c = lk_init(s2, sizeof(s2), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for the overlay gate");
    if (c != 0) {
      lk_event e;
      int32_t cur0;
      e.type = (uint16_t)LK_EV_ROTATE;
      e.a = 6;
      e.b = 0;
      e.c = 0;
      lk_tick(c, &e, 1);
      CHECK(lk_scrim_alpha(c) > 0, "a HOME wheel turn (volume) arms the overlay");
      for (i = 0; i < 200; i++)
        lk_tick(c, 0, 0);
      CHECK(lk_scrim_alpha(c) == 0, "the overlay fades out by 180 idle ticks");
      e.type = (uint16_t)LK_EV_TAP;
      e.a = 1;
      e.b = 0;
      lk_tick(c, &e, 1); /* the browse sector: arrival on BROWSE */
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "the tap lands on BROWSE");
      CHECK(lk_scrim_alpha(c) == 0, "arriving on a screen arms no overlay");
      cur0 = lk_browse_cursor(&c->browse);
      e.type = (uint16_t)LK_EV_ROTATE;
      e.a = 6;
      lk_tick(c, &e, 1);
      CHECK(lk_browse_cursor(&c->browse) != cur0,
            "the BROWSE wheel moved the cursor");
      CHECK(lk_scrim_alpha(c) == 0,
            "a BROWSE wheel turn (cursor) arms no overlay");
    }
  }

  /* The two BOUND composition pins are the golden-frames-core row's (they
   * need the synthetic face bound). A hand run asks them too — unless the
   * switch is on, in which case the row this binary would report is the one
   * ctest counts as Skipped. */
  if (!status_only) {
    if (design_goldens_enabled())
      printf("DESIGN SKIP bound PLAYING/PAUSED (LEAFOS_DESIGN_GOLDENS is on)\n");
    else
      check_playing_text_pins();
  }

  if (g_failures != 0) {
    printf("FAILURES: %d\n", g_failures);
    return 1;
  }
  printf("OK %d cscenes\n", core_scene_total);
  return 0;
}
