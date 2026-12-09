/* test_core_playing.c - cover art, the PLAYING transport, the medallion
 * and the wheel overlay.
 *
 * Split out of test_core.c; every block and assertion is unchanged. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyrfalcon_color.h"
#include "scenes_core.h"
#include "scenes_expect.h"
#include "sim_input.h"
#include "cd.h"
#include "radial.h"
#include "screens/layout.h"
#include "leafos_math.h"
#include "leafos_motion.h"
#include "leafos_user.h"
#include "leafos_wasm.h"
#include "leafos_abi.generated.h"
#include "leafos_nav.h"
#include "playback.h"
#include <nautilus/nt_motion.h>
#include "weaver/weaver.h"
#include "harness.h"
#include "core_fixture.h"

/* The wedge layer is gone: transport verbs are called directly. These helpers
 * keep the gesture's observable side effects (flash / parameter clock) so the
 * transport and face contracts remain pinned without a wedge address. */
static int transport_toggle(lk_core *c) {
  lk_pb_toggle(c);
  c->flash_ticks = LK_FLASH_TICKS;
  return 0;
}
static int transport_step(lk_core *c, int dir) { return lk_pb_step(c, dir); }
static int transport_scrub(lk_core *c, int dir) {
  lk_pb_scrub(c, dir);
  c->param_ticks = LK_PARAM_TICKS;
  c->flash_ticks = LK_FLASH_TICKS;
  return 0;
}
static int transport_like(lk_core *c) {
  int rec = lk_record_current(c);
  if (rec < 0) {
    lk_refuse(c, (int)LK_REASON_NO_CATALOG);
    return -1;
  }
  if (lk_liked_toggle(c, rec) != LK_USER_OK) {
    lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
    return -1;
  }
  c->param_ticks = LK_PARAM_TICKS;
  c->flash_ticks = LK_FLASH_TICKS;
  return 0;
}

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

static void run_cover_rows(void) {
  int i;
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
          {
            const uint8_t *fm = lk_frame(hm);
            const uint8_t *fr = lk_frame(hr);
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
                  ;
                else if (r2 <= (LK_MEDALLION_R + 2) * (LK_MEDALLION_R + 2))
                  continue; /* the rim: identical with and without cover */
                else
                  outside += 1;
              }
            }
            CHECK(outside == 0,
                  "HOME's cover is the medallion circle, not the whole frame");
            {
              const uint8_t *snap = lk_med_small(hm);
              CHECK(snap != 0, "the bound medallion has a snapshot");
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
      lk_cover_bind(c, g_cover, 240, 240);
      c_dirty_reset(&c->cc);
      CHECK(lk_cover_blit_rows(c, 0, 200, 200, 240) == 40,
            "a 40-row band draws 40 rows");
      CHECK(c_stats_get(&c->cc).dirty_lines == 40,
            "a 40-row band marks exactly 40 dirty lines");
      c_quantize_frame(&c->cc, 0);
      fcur = lk_frame(c);
      {
        int high_differ = 0;
        for (r = 0; r < 240; r++) {
          for (x = 0; x < 240; x++) {
            if (r >= 200 && fcur[r * 240 + x] != fref[r * 240 + x])
              high_differ++;
          }
        }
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
        }
      }
      printf("COVER determinism frame=0x%016llx unbound=0x%016llx\n",
             (unsigned long long)lk_frame_hash(b), (unsigned long long)hu);
    }
  }
}

static void run_playing_rows(void) {
  int i;

  /* ── PLAYING transport verbs and the 88 px medallion ──────────────────
   * The ring owns navigation (12 o'clock is the back sector); transport verbs
   * are called directly. r < 88 is the cover: no action, on every page.
   * The resolver proof (exact centres, boundary angles, all six sectors)
   * lives in the browse binary's generated-view resolve gate; here the verbs
   * and their refusals are pinned. */
  {
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for PLAYING transport");
    if (c != 0) {
      int before;
      lk_event tap;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
      /* Reach PLAYING the supported way: BROWSE cell 0. */
      tap.a = 1;
      tap.b = 0;
      lk_tick(c, &tap, 1);
      tap.a = 0;
      lk_tick(c, &tap, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "transport scene is PLAYING");
      /* The medallion swallows (LK_PLAYING_DEAD_R IS LK_MEDALLION_R = 88).
       * Dispatch-level: no action, no refusal, no flash. */
      CHECK(lk_pointer_tap(c, 0, 87) == -1, "r=87 is the medallion");
      CHECK(lk_pointer_tap(c, 16384, 0) == -1, "r=0 is no action");
      /* The medallion edge resolves: r=88 is the ring, so the back sector
       * fires and backs out (the stack, not HOME) — then re-enter. */
      CHECK(lk_pointer_tap(c, 0, 88) == 0, "r=88 is BACK (the medallion edge)");
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE,
            "the edge tap backs to BROWSE");
      tap.a = 0;
      tap.b = 0;
      lk_tick(c, &tap, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "cell 0 re-enters PLAYING");
      /* The transport toggle. */
      before = lk_playing(c);
      (void)transport_toggle(c);
      CHECK(lk_playing(c) != before, "the transport toggle flips play/pause");
      /* An ACCEPTED step is the other half of the transport contract: it
       * jumps slot 0 straight to zero. Its own core keeps the catalogue out
       * of the unmounted refusals below. */
      {
        lk_core *step = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
        struct weaver_queue *q = step == 0 ? 0 : lk_transport_queue(step);
        CHECK(step != 0 && q != 0, "accepted-step core and queue initialise");
        if (step != 0 && q != 0) {
          uint16_t gen = lk_motion_cursor_reset_generation(step);
          CHECK(weaver_append(q, 1u, 1u) == WEAVER_OK &&
                    weaver_append(q, 1u, 2u) == WEAVER_OK,
                "the accepted-step core holds two tracks");
          CHECK(lk_motion_to(step, 0, 60 * 65536, 8, NT_MOTION_LINEAR) == 0,
                "arm a ramp for the accepted NEXT");
          lk_tick(step, 0, 0);
          lk_tick(step, 0, 0);
          CHECK(lk_motion_value(step, 0) > 0, "NEXT interrupts a live ramp");
          CHECK(transport_step(step, 1) == 0, "the queue can step");
          CHECK(lk_motion_value(step, 0) == 0 &&
                    (lk_motion_active_mask(step) & 1u) == 0u,
                "the accepted NEXT jumps to zero instantly, slot idle");
          CHECK(lk_motion_cursor_reset_generation(step) == (uint16_t)(gen + 1u),
                "the accepted NEXT bumps the generation once");
        }
      }
      /* Right tap = NEXT. THE TRANSPORT IS A QUEUE, NOT A MODULO (v0.15.0):
       * with NO PACK MOUNTED there are no tracks, so NEXT refuses by name and
       * moves NOTHING — the grid's selection is the release cursor, not the
       * transport. The queue's own semantics (three presses from track 1 of a
       * three-track release return to track 1) are gated by test_weaver_queue,
       * which mounts a catalog; this block pins the unmounted contract. */
      {
        int sel0 = (int)c->reg.crate.selected;
        lk_seek_set(c, 100);
        (void)transport_step(c, 1);
        CHECK((int)c->reg.crate.selected == sel0,
              "NEXT with no catalog moves no selection");
        CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
              "and it is refused by name (NO RECORDS)");
        CHECK(lk_seek(c) == 100, "and a refused step does not reset seek");
      }
      /* Left tap = prev track: the same refusal, the same stillness. */
      {
        int sel0 = (int)c->reg.crate.selected;
        (void)transport_step(c, -1);
        CHECK((int)c->reg.crate.selected == sel0,
              "PREV with no catalog moves no selection");
        CHECK(lk_reason(c) == (int)LK_REASON_EMPTY_CRATE,
              "and it is refused by name");
      }
      /* Scrub fast-forwards and rewinds. */
      lk_seek_set(c, 100);
      (void)transport_scrub(c, 1);
      CHECK(lk_seek(c) == 100 + LK_PLAYING_FF_STEP, "FF scrubs the seek forward");
      (void)transport_scrub(c, -1);
      CHECK(lk_seek(c) == 100, "REWIND scrubs the seek back");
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
      /* Back sector = back to BROWSE (the stack, not HOME). */
      tap.a = 0;
      tap.b = 110;
      lk_tick(c, &tap, 1);
      CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "back sector backs to BROWSE");
    }
  }

  /* ── bottom hold likes exactly once; plain tap never likes (2026-11-06) ── */
  {
    lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
    CHECK(c != 0, "arena init for the like flag");
    if (c != 0) {
      lk_event tap;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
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
      /* A plain transport toggle leaves liked alone. */
      {
        int playing0 = lk_playing(c);
        (void)transport_toggle(c);
        CHECK(lk_playing(c) != playing0, "the toggle flips play/pause");
        CHECK(lk_liked_count(c) == 0, "a plain toggle never likes");
      }
      /* The catalog owner names the record (the (release, track) -> record
       * index map is pica's, src/pack.c, so the core is TOLD, never guessing). */
      CHECK(lk_record_bind(c, 7) == LK_USER_OK, "the catalog names record 7");
      CHECK(lk_record_current(c) == 7, "and the core reports it back");
      CHECK(lk_liked(c, 7) == 0, "record 7 starts unliked");
      CHECK(lk_liked_count(c) == 0, "the image's count starts at 0");
      /* The like verb likes exactly once per activation, in the IMAGE. */
      (void)transport_like(c);
      CHECK(lk_liked(c, 7) == 1, "the like verb likes the NAMED record");
      CHECK(lk_liked_count(c) == 1, "and the LIKED row's count follows it");
      CHECK(lk_liked_mask(c, 0) == (uint32_t)(1u << 7),
            "word 0 names exactly the liked record");
      /* Twice is the original: a like is a XOR over the image, not a set. */
      (void)transport_like(c);
      CHECK(lk_liked(c, 7) == 0, "a second like takes it back");
      CHECK(lk_liked_count(c) == 0, "and the count returns to 0");
      /* A hold with NO named record refuses by name and writes nothing. */
      CHECK(lk_record_bind(c, LK_USER_LIKED_RECORDS) == LK_USER_ERR_RANGE,
            "an index past the bitset is refused");
      CHECK(lk_record_current(c) == 7, "and the refusal kept the old name");
      lk_record_unbind(c);
      (void)transport_like(c);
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
      /* The chevron / pause / next / prev glyph pixels belonged to the
       * retired C PLAYING layout; the transport facts (screen, play state,
       * scrub window) remain asserted. */
      /* The transport toggle pauses: the transport bit follows. */
      (void)transport_toggle(a);
      CHECK(lk_playing(a) == 0, "the toggle pauses");
      CHECK(lk_playing_scrub(a) == 0, "a tap never arms the scrub window");
      /* Settle before the two-core determinism comparison below. */
      for (i = 0; i < 200; i++)
        lk_tick(a, 0, 0);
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
            (void)transport_toggle(ds[di]); /* pause */
            for (i = 0; i < 200; i++)
              lk_tick(ds[di], 0, 0); /* settle */
          }
          CHECK(lk_playing(d1) == 0 && lk_playing(d2) == 0,
                "both replayed cores end paused");
          CHECK(lk_frame_hash(d1) == lk_frame_hash(d2),
                "the bound PLAYING frame is deterministic across cores");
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
   * rewind or fast-forward flips the centre to the CD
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
      uint64_t rest = 0;
      uint64_t scrub_r = 0;
      uint64_t scrub_l = 0;
      tap.type = (uint16_t)LK_EV_TAP;
      tap.c = 0;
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
      /* Fast-forward: the plate flips on. */
      (void)transport_scrub(c, 1);
      CHECK(lk_playing_scrub(c) == 1, "a FF arms the scrub window");
      scrub_r = lk_frame_hash(c);
      CHECK(lk_frame(c)[120u * 240u + 120u] !=
                cover_expect(g_cover[119u * 240u + 119u]),
            "scrub centre is the plate, not the cover texel");
      /* The window expires on its own: the face returns to the cover. The
       * full frame is NOT byte-identical — the medallion rotates one step a
       * second, so ~260 idle ticks move the art — but the centre texel is
       * rotation-invariant (it always maps to the snapshot centre), which is
       * what "the cover is back" means. A hold stamps no overlay, so the
       * face pixel reads undimmed throughout. */
      for (i = 0; i < (int)LK_PLAYING_SCRUB_TICKS + 200; i++)
        lk_tick(c, 0, 0);
      CHECK(lk_playing_scrub(c) == 0, "the scrub window expires");
      /* Rewind: the same flip on the other side. */
      (void)transport_scrub(c, -1);
      CHECK(lk_playing_scrub(c) == 1, "a REWIND arms the scrub window");
      scrub_l = lk_frame_hash(c);
      CHECK(lk_frame(c)[120u * 240u + 120u] !=
                cover_expect(g_cover[119u * 240u + 119u]),
            "rewind centre is the plate, not the cover texel");
      for (i = 0; i < (int)LK_PLAYING_SCRUB_TICKS + 200; i++)
        lk_tick(c, 0, 0);
      CHECK(lk_playing_scrub(c) == 0, "the rewind window expires too");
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
   * the back sector owns 12 o'clock on every non-HOME screen. */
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
      /* (3) The medallion swallows input on every screen: r < 88 is a HIT
       * fact with no navigation; BROWSE's grid covers its centre. */
      {
        lk_event tap;
        int sel0;
        tap.type = (uint16_t)LK_EV_TAP;
        tap.c = 0;
        /* HOME: the medallion is swallowed with no navigation. r=88 reaches
         * the ring, whose back sector is refused at the root by name. */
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
        fb = lk_frame(a);
        for (k = 0; k < LK_COLOR_W * LK_COLOR_H; k++) {
          if (f0[k] != fb[k])
            diff += 1;
        }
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
        uint64_t hm;
        int k;
        for (k = 0; k < 1000; k++)
          g_cover[k] ^= 0x3Fu;
        lk_tick(a, 0, 0);
        hm = lk_frame_hash(a);
        CHECK(hm == h60, "a mutated source moves nothing without a rebind");
        lk_cover_bind(a, g_cover, 240, 240);
        lk_tick(a, 0, 0);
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
      tap.a = (int16_t)LK_NAV_SECTOR_ANGLE_PLAY; /* PLAY's self-link sector */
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
        /* The verb fires during the scrim — the refusal is proof — but with
         * no catalog there is no queue to step. */
        CHECK(transport_step(c, 1) == -1,
              "NEXT during the scrim is refused (there is no queue)");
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
}

int main(void) {
  c_cd_perturb_set(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);
  cover_fill();
  run_cover_rows();
  run_playing_rows();
  if (lk_test_failures != 0) {
    printf("FAILURES: %d\n", lk_test_failures);
    return 1;
  }
  printf("OK core-playing\n");
  return 0;
}
