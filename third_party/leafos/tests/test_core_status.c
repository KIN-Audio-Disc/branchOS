/* test_core_status.c - the status band, the context parameter, named
 * refusals and the navigation stack.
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
#include "leafos_user.h"
#include "leafos_wasm.h"
#include "leafos_abi.generated.h"
#include "leafos_nav.h"
#include "playback.h"
#include "harness.h"
#include "core_fixture.h"

static void run_status_rows(void) {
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
      int x, y, outside = 0;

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
              if (dx * dx + dy * dy > LK_RADIAL_APERTURE_R * LK_RADIAL_APERTURE_R)
                outside += 1;
            }
          }
          CHECK(outside == 0, "the status band paints nothing outside the aperture");
        }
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
      CHECK(lk_selection(ev) == 2 /* LK_NAV_SECTOR_PLAY */,
            "HOME starts parked on the play sector");
      e.type = (uint16_t)LK_EV_ROTATE;
      e.a = 96; /* a full turn at gain 3 = +288, i.e. past the top */
      e.b = 0;
      e.c = 0;
      lk_tick(ev, &e, 1);
      CHECK(lk_volume(ev) == 255, "a HOME turn clamps volume at 255, never wraps");
      CHECK(lk_selection(ev) == 2 /* LK_NAV_SECTOR_PLAY */,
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
      CHECK(lk_selection(wh) == 2 /* LK_NAV_SECTOR_PLAY */,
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

  /* ── navigation stack: back pops exactly ONE (the generated view era) ──────────────
   * Back is the back SECTOR (clock angle 0 = 12 o'clock, LK_NAV_LINK_POP),
   * never long-press. PLAYING reached from BROWSE returns to BROWSE, not
   * HOME; pop at root is refused. The stack is lk_nav_stack_t (the generated view
   * native: depth counts the root, so 1 at HOME — see the browse binary's
   * the generated view-back gate for the screen-id transcript). */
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
}

int main(void) {
  c_cd_perturb_set(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);
  run_status_rows();
  if (lk_test_failures != 0) {
    printf("FAILURES: %d\n", lk_test_failures);
    return 1;
  }
  printf("OK core-status\n");
  return 0;
}
