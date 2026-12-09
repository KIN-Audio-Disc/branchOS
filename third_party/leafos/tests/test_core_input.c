/* test_core_input.c - the event wire, the wheel, the gestures and the
 * generated view HOME ring.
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

static void run_input_rows(void) {
  int i;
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
      CHECK(lk_selection(c) == 2 /* LK_NAV_SECTOR_PLAY */,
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
     * unimplemented, and LONGPRESS is NOT back (2026-11-06, the generated view era:
     * back is the back SECTOR, LK_NAV_LINK_POP). A hold only records a
     * declared ring-sector hold. Hold markers still tick the held counter. */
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

  /* 3b. the generated view HOME ring exact checks (flag + API + input contract). */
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
      CHECK(lk_selection(c) == 2 /* LK_NAV_SECTOR_PLAY */,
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
       * binary's the generated view-resolve gate (through lk_nav_resolve, not a copy). */
      CHECK(lk_selection(c) == 2 /* LK_NAV_SECTOR_PLAY */,
            "a HOME rotate moves no selection");
      CHECK(lk_volume(c) == 255, "48 steps sweep volume 128 -> 272, clamped to 255");
    }
  }
  {
    /* TAP carries a SECTOR INDEX now (v0.12.0, re-homed on the generated view): a = 1 on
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
}

/* The pointer classifier feeds BOTH gestures through one target and one hit
 * writer. These three calls pin the verbs that share it: a ring sector still
 * records a sector HIT and navigates; the medallion still records a swallowed
 * HIT and does not navigate; a declared hold still records the HOLD kind. */
static void run_pointer_target_gate(void) {
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  uint16_t seq;
  CHECK(c != 0, "pointer-target gate inits a core");
  if (c == 0)
    return;
  seq = c->nav_hit.seq;
  CHECK(lk_pointer_tap(c, 10923, 120) == 0,
        "a ring sector tap keeps its verb result");
  CHECK(c->nav_hit.seq == (uint16_t)(seq + 1u) &&
            c->nav_hit.kind == (uint8_t)LK_NAV_HIT_SECTOR &&
            c->nav_hit.sector == 1u && c->nav_hit.zone == LK_NAV_ZONE_RING,
        "the shared writer records the sector fact");
  CHECK(lk_screen(c) == (uint8_t)LK_SCREEN_BROWSE,
        "the sector's generated link still navigates");
  lk_screen_request(c, (uint8_t)LK_SCREEN_HOME);
  seq = c->nav_hit.seq;
  CHECK(lk_pointer_tap(c, 0, 20) == -1,
        "a medallion tap keeps its swallowed result");
  CHECK(c->nav_hit.seq == (uint16_t)(seq + 1u) &&
            c->nav_hit.kind == (uint8_t)LK_NAV_HIT_MEDALLION &&
            c->nav_hit.zone == (uint8_t)LK_NAV_ZONE_MEDALLION,
        "the shared writer records the swallowed fact");
  CHECK(lk_screen(c) == (uint8_t)LK_SCREEN_HOME,
        "a swallowed medallion does not navigate");
  seq = c->nav_hit.seq;
  CHECK(lk_pointer_hold(c, 21845, 120) == 0,
        "a declared sector hold keeps its verb result");
  CHECK(c->nav_hit.seq == (uint16_t)(seq + 1u) &&
            c->nav_hit.kind == (uint8_t)LK_NAV_HIT_SECTOR_HOLD &&
            c->nav_hit.sector == 2u &&
            c->nav_hit.target == (uint8_t)LK_SCREEN_PLAYING,
        "the shared writer records the hold's sector and action target");
}

int main(void) {
  c_cd_perturb_set(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);
  run_input_rows();
  run_pointer_target_gate();
  if (lk_test_failures != 0) {
    printf("FAILURES: %d\n", lk_test_failures);
    return 1;
  }
  printf("OK core-input\n");
  return 0;
}
