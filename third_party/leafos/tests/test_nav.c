/* test_nav.c — the generated page/link table as consumed by the C router.
 *
 * The pinned tables name the pages and the target of every action link;
 * lk_nav_resolve still classifies the finger and lk_nav_stack still owns
 * the back history. This gate proves the C side reads those tables instead
 * of keeping a second count or a second back rule.
 *
 * Usage: leafos-nav-tests --gate nav-generated-table. Exit non-zero on any
 * failure. No heap, no float, no platform headers.
 */
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_nav.h"
#include "leafos_wasm.h"
#include "gyrfalcon_ops.h" /* state_core field ids read from the wire */
#include "harness.h"

static uint8_t g_arena[LK_CORE_ARENA_BYTES];


/* A ring radius, outside the medallion; 0 BAM is the generated view's
 * 12 o'clock back sector. */
#define NAV_RING_RADIUS 130

static int gate_nav_generated_table(void) {
  lk_core *c;
  int i;

  CHECK((int)LK_NAV_PAGE_COUNT == (int)LK_SCREEN_COUNT,
        "generated page count equals the leafos screen count");
  for (i = 0; i < (int)LK_NAV_PAGE_COUNT; i++)
    CHECK(lk_nav_page_ids[i] == (uint8_t)i,
          "each generated page id equals its row index");

  /* Gesture bindings are generated alongside the legacy links; only the
   * SETTINGS row that opted in carries them. */
  CHECK(LK_NAV_GESTURE_SLOTS == 3U, "three fixed gesture slots");
  CHECK(strcmp(lk_nav_page_ring_actions[LK_NAV_SCREEN_SETTINGS][1][0],
               "togglePlay") == 0, "SETTINGS tap names its action");
  CHECK(lk_nav_page_ring_actions[LK_NAV_SCREEN_HOME][LK_NAV_SECTOR_SETTINGS][0][0] == '\0',
        "HOME's shipped ring has no gesture binding");

  for (i = 0; i < (int)LK_NAV_SCREEN_COUNT; i++)
    CHECK(lk_nav_action_links[i][LK_NAV_ACTION_BUMP] == (uint8_t)i,
          "a declared @action names its own page on every generated screen");

  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "LK_PROFILE_KIN_BASE accepts the host arena");
  if (c == 0)
    return lk_test_failures;
  CHECK(c->reg.n_screens == (uint8_t)LK_NAV_PAGE_COUNT,
        "the profile's registry reports the generated page count");
  CHECK(lk_screen(c) == (int)LK_SCREEN_HOME, "init parks at HOME");

  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "a second screen is PLAYING");
  CHECK(lk_pointer_tap(c, 0, NAV_RING_RADIUS) == 0,
        "the PLAYING back-sector ring tap lands");
  CHECK(lk_screen(c) == (int)LK_SCREEN_HOME,
        "the generated BACK link pops to HOME");
  CHECK(lk_nav_depth(c) == 1, "the stack is back at the root");

  printf("NAV_GENERATED pages=%u screens=%d n_screens=%u after_back=%d\n",
         (unsigned)LK_NAV_PAGE_COUNT, (int)LK_SCREEN_COUNT,
         (unsigned)c->reg.n_screens, lk_screen(c));
  return lk_test_failures;
}

/* Phase 3a: the record lives in lk_core, and the generated links are what
 * its HIT fields must equal. SCROLL is recorded without navigating. */
static int gate_nav_record(void) {
  lk_core *c;
  lk_nav_resolve_hit_t expected;
  lk_event ev;
  uint32_t tick_before;
  int screen_before;

  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "the record gate accepts the host arena");
  if (c == 0)
    return lk_test_failures;
  CHECK(c->nav_hit.seq == 0 && c->nav_hit.kind == 0 &&
            c->nav_hit.sector == 0 && c->nav_hit.action == 0 &&
            c->nav_hit.zone == 0 && c->nav_hit.target == 0 &&
            c->nav_hit.angle_bam16 == 0 && c->nav_hit.scroll_steps == 0 &&
            c->nav_hit.radius == 0 && c->nav_scroll_tick == 0,
        "the navigation record starts zeroed");

  expected = lk_nav_resolve((uint8_t)LK_SCREEN_HOME,
                             lk_nav_page_ring_angles[(uint8_t)LK_SCREEN_HOME][2],
                             (uint8_t)LK_NAV_ZONE_RING);
  CHECK(expected.kind == (uint8_t)LK_NAV_RESOLVE_SECTOR,
        "the known angle lands on a generated ring sector");
  CHECK(lk_pointer_tap(c,
                       (int32_t)lk_nav_page_ring_angles[(uint8_t)LK_SCREEN_HOME][2],
                       NAV_RING_RADIUS) == 0,
        "the sector tap lands");
  CHECK(c->nav_hit.seq == 1, "the HIT advances the sequence once");
  CHECK(c->nav_hit.kind == (uint8_t)LK_NAV_HIT_SECTOR,
        "the HIT kind is the leafos ring-sector code");
  CHECK(c->nav_hit.sector == expected.sector,
        "the HIT sector is lk_nav_resolve's sector");
  CHECK(c->nav_hit.action ==
            lk_nav_page_ring_target_actions[expected.screen][expected.sector],
        "a numeric page link carries no action id");
  CHECK(c->nav_hit.zone == (uint8_t)LK_NAV_ZONE_RING,
        "the HIT zone is the ring");
  CHECK(c->nav_hit.target ==
            lk_nav_page_ring_links[(uint8_t)LK_SCREEN_HOME][expected.sector],
        "the HIT target is HOME's own generated link");
  CHECK(c->nav_hit.angle_bam16 ==
            lk_nav_page_ring_angles[(uint8_t)LK_SCREEN_HOME][2],
        "the HIT angle is the clock angle BAM16");
  CHECK(c->nav_hit.scroll_steps == 0, "a HIT is not a SCROLL");
  CHECK(c->nav_hit.radius == (uint16_t)NAV_RING_RADIUS,
        "the HIT carries the observed pointer radius");
  CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING,
        "HOME's declared sector link still navigates");
  CHECK(lk_nav_page_ring_links[(uint8_t)LK_SCREEN_BROWSE][2]
          == (uint8_t)LK_SCREEN_PLAYING,
        "BROWSE keeps its own link to PLAY");

  expected = lk_nav_resolve(
      (uint8_t)LK_SCREEN_PLAYING,
      lk_nav_page_ring_angles[(uint8_t)LK_SCREEN_PLAYING][2],
      (uint8_t)LK_NAV_ZONE_RING);
  CHECK(expected.kind == (uint8_t)LK_NAV_RESOLVE_SECTOR,
        "PLAY's declared angle lands on its own ring sector");
  CHECK(lk_pointer_tap(c,
        (int32_t)lk_nav_page_ring_angles[(uint8_t)LK_SCREEN_PLAYING][2],
        NAV_RING_RADIUS) == 0,
        "the PLAY ring-sector tap lands");
  CHECK(c->nav_hit.seq == 2, "the second HIT advances the sequence");
  CHECK(c->nav_hit.kind == (uint8_t)LK_NAV_HIT_SECTOR,
        "the HIT kind is the leafos ring-sector code");
  CHECK(c->nav_hit.action ==
            lk_nav_page_ring_target_actions[expected.screen][expected.sector],
        "an @target carries its generated action id, not a page id");
  CHECK(c->nav_hit.target == expected.target,
        "the HIT target is the sector's generated link");

  screen_before = lk_screen(c);
  tick_before = lk_tick_index(c);
  ev.type = (uint16_t)LK_EV_ROTATE;
  ev.a = 5;
  ev.b = 0;
  ev.c = 0;
  lk_tick(c, &ev, 1);
  CHECK(c->nav_hit.seq == 3, "the SCROLL advances the sequence");
  CHECK(c->nav_hit.scroll_steps == 5,
        "the SCROLL holds the rotate odometer delta");
  CHECK(c->nav_hit.radius == 0u, "a SCROLL has no pointer radius");
  CHECK(c->nav_scroll_tick == tick_before,
        "the SCROLL holds the tick index the event ran on");
  CHECK(lk_screen(c) == screen_before, "a SCROLL never navigates");
  CHECK(c->nav_hit.kind == (uint8_t)LK_NAV_HIT_SECTOR,
        "a SCROLL leaves the last HIT intact");

  printf("NAV_RECORD seq=%u kind=%u action=%u steps=%d tick=%u screen=%d\n",
         (unsigned)c->nav_hit.seq, (unsigned)c->nav_hit.kind,
         (unsigned)c->nav_hit.action, (int)c->nav_hit.scroll_steps,
         (unsigned)c->nav_scroll_tick, lk_screen(c));
  return lk_test_failures;
}

/* Phase 4: the same eight-tick log the wasm side runs, one line per tick.
 * The frame length comes from the public LK_COLOR_FB_BYTES constant: the
 * core exposes lk_frame() but has no lk_frame_len() accessor. The hash is
 * computed HERE, not through lk_frame_hash, so a toolchain-specific hash
 * implementation cannot make the two sides agree by construction. */
#define PARITY_RING_RADIUS 130

static uint64_t parity_fnv1a(const uint8_t *p, size_t n) {
  uint64_t h = 14695981039346656037ULL;
  size_t i;
  for (i = 0; i < n; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ULL;
  }
  return h;
}

/* The eight state_core nav fields, read from the bytes the core EMITTED —
 * not from c->nav_hit, so the parity line compares the wire both cores ship. */
static uint32_t state_field(const lk_core *c, uint8_t id) {
  const uint8_t *buf = lk_state_mem((lk_core *)(void *)c);
  size_t len = lk_state_core_len(c);
  size_t at = 2u;
  uint32_t value = 0u;
  size_t i;
  if (buf == 0 || len < 2u)
    return 0xffffffffu;
  while (at + 2u <= len) {
    uint8_t width = buf[at + 1u];
    if (at + 2u + width > len)
      return 0xffffffffu;
    if (buf[at] == id) {
      for (i = 0u; i < width && i < 4u; i++)
        value |= (uint32_t)buf[at + 2u + i] << (8u * i);
      return value;
    }
    at += 2u + width;
  }
  return 0xffffffffu;
}

static int parity_log(void) {
  static const lk_event steps[] = {
    { (uint16_t)LK_EV_NONE, 0, 0, 0 },                       /* idle */
    { (uint16_t)LK_EV_TAP, LK_NAV_SECTOR_ANGLE_SETTINGS,
      PARITY_RING_RADIUS, 0 },                                /* HOME @bump */
    { (uint16_t)LK_EV_TAP, LK_NAV_SECTOR_ANGLE_PLAY, PARITY_RING_RADIUS, 0 },
    { (uint16_t)LK_EV_ROTATE, 5, 0, 0 },
    { (uint16_t)LK_EV_LONGPRESS, 0, PARITY_RING_RADIUS, 0 },
    { (uint16_t)LK_EV_TAP, 0, PARITY_RING_RADIUS, 0 },
    { (uint16_t)LK_EV_NONE, 0, 0, 0 },
    { (uint16_t)LK_EV_NONE, 0, 0, 0 },
    { (uint16_t)LK_EV_TAP, 0, PARITY_RING_RADIUS, 0 }         /* pop at root */
  };
  lk_core *c;
  size_t i;

  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "the parity log accepts the host arena");
  if (c == 0)
    return lk_test_failures;

  for (i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
    const uint8_t *fb;
    uint64_t hash;
    if (steps[i].type == (uint16_t)LK_EV_NONE)
      lk_tick(c, 0, 0);
    else
      lk_tick(c, &steps[i], 1);
    fb = lk_frame(c);
    CHECK(fb != 0, "the parity log reads the public frame pointer");
    if (fb == 0)
      break;
    hash = parity_fnv1a(fb, (size_t)LK_COLOR_FB_BYTES);
    printf(
        "PARITY tick=%u screen=%d depth=%d seq=%u kind=%u sector=%u "
        "action=%u zone=%u target=%u angle=%u steps=%d rectick=%u "
        "st_screen=%u st_zone=%u st_angle=%u st_seq=%u st_radius=%u "
        "st_sector=%u st_target=%u st_action=%u "
        "hash=%016llx\n",
        (unsigned)lk_tick_index(c), lk_screen(c), lk_nav_depth(c),
        (unsigned)c->nav_hit.seq, (unsigned)c->nav_hit.kind,
        (unsigned)c->nav_hit.sector, (unsigned)c->nav_hit.action,
        (unsigned)c->nav_hit.zone, (unsigned)c->nav_hit.target,
        (unsigned)c->nav_hit.angle_bam16, (int)c->nav_hit.scroll_steps,
        (unsigned)c->nav_scroll_tick,
        state_field(c, GFX_OP_STATE_CORE_ID_NAV_SCREEN),
        state_field(c, GFX_OP_STATE_CORE_ID_NAV_ZONE),
        state_field(c, GFX_OP_STATE_CORE_ID_NAV_ANGLE_BAM16),
        state_field(c, GFX_OP_STATE_CORE_ID_NAV_SEQ),
        state_field(c, GFX_OP_STATE_CORE_ID_NAV_RADIUS),
        state_field(c, GFX_OP_STATE_CORE_ID_NAV_HIT_SECTOR),
        state_field(c, GFX_OP_STATE_CORE_ID_NAV_HIT_TARGET),
        state_field(c, GFX_OP_STATE_CORE_ID_NAV_HIT_ACTION),
        (unsigned long long)hash);
  }
  return lk_test_failures;
}

/* ONE navigation per nav_hit. With a guest bound, the core records the hit
 * and leaves the screen alone; the guest's screenReq is the only mover. With
 * no guest (the native fallback) the same hit still navigates. */
static int gate_guest_owner(void) {
  lk_core *c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  int32_t guest, fallback;
  CHECK(c != 0, "the owner gate accepts the host arena");
  if (c == 0)
    return lk_test_failures;
  guest = lk_wasm_attach(c);
  CHECK(guest == LK_WASM_BIND_OK, "a caller core can bind a guest");
  CHECK(lk_pointer_tap(c, LK_NAV_SECTOR_ANGLE_BROWSE, PARITY_RING_RADIUS) == 0,
        "the guest-owned ring hit still lands as a fact");
  CHECK(lk_screen(c) == (int)LK_SCREEN_HOME,
        "the C core does NOT navigate a guest-owned hit");
  CHECK(c->nav_hit.seq == 1 && c->nav_hit.target == (uint8_t)LK_SCREEN_BROWSE,
        "the hit record still carries the resolved target");
  CHECK(lk_wasm_screen_req((int32_t)LK_SCREEN_BROWSE) == 0,
        "the one shipped door moves the screen");
  CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "the guest's request landed");
  CHECK(lk_nav_depth(c) == 1,
        "the guest screenReq is a sink: AS owns history, C keeps the root");
  lk_tick(c, 0, 0);
  CHECK(state_field(c, GFX_OP_STATE_CORE_ID_NAV_SCREEN) ==
            (uint32_t)LK_SCREEN_BROWSE,
        "the sink's screen is the state_core fact AS reads next tick");
  CHECK(lk_wasm_detach() == 1, "detach releases the guest slot");
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  CHECK(lk_nav_depth(c) == 2,
        "after detach the native path pushes its own history again");
  CHECK(lk_pointer_tap(c, 0, PARITY_RING_RADIUS) == 0,
        "the native fallback ring hit lands");
  fallback = lk_screen(c);
  CHECK(fallback == (int)LK_SCREEN_HOME,
        "with no guest, the C core still pops the back sector");
  CHECK(lk_nav_depth(c) == 1, "the native pop returns to the root");
  printf("NAV_OWNER guest=%d fallback=%d\n", (int)guest, (int)fallback);
  return lk_test_failures;
}

/* Milestone 4: a ring hold is recorded only where the page declared it. */
static int gate_ring_hold(void) {
  lk_core *c;
  lk_nav_resolve_hit_t expected;
  int32_t angle = (int32_t)lk_nav_page_ring_angles[
      (uint8_t)LK_SCREEN_HOME][LK_NAV_SECTOR_PLAY];

  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "the hold gate accepts the host arena");
  if (c == 0)
    return lk_test_failures;
  expected = lk_nav_resolve((uint8_t)LK_SCREEN_HOME, (uint16_t)angle,
                            (uint8_t)LK_NAV_ZONE_RING);
  CHECK(lk_pointer_hold(c, angle, NAV_RING_RADIUS) == 0,
        "a declared ring hold lands");
  CHECK(c->nav_hit.kind == (uint8_t)LK_NAV_HIT_SECTOR_HOLD,
        "a declared ring hold is recorded as a HOLD hit");
  CHECK(c->nav_hit.sector == expected.sector,
        "the hold names the resolved sector");
  CHECK(c->nav_hit.target == expected.target,
        "the hold carries the page's own target");
  CHECK(lk_screen(c) == (int)LK_SCREEN_HOME,
        "a hold never navigates");
  CHECK(lk_pointer_hold(c,
        (int32_t)lk_nav_page_ring_angles[(uint8_t)LK_SCREEN_HOME][LK_NAV_SECTOR_BROWSE],
        NAV_RING_RADIUS) == -1,
        "a sector without the hold gesture stays silent");
  printf("NAV_HOLD seq=%u sector=%u target=%u screen=%d\n",
         (unsigned)c->nav_hit.seq, (unsigned)c->nav_hit.sector,
         (unsigned)c->nav_hit.target, lk_screen(c));
  return lk_test_failures;
}

/* An @action target records the hit but does not navigate. */
static int gate_action_target(void) {
  lk_core *c;
  int32_t angle = (int32_t)lk_nav_page_ring_angles[
      (uint8_t)LK_SCREEN_HOME][LK_NAV_SECTOR_SETTINGS];
  lk_nav_resolve_hit_t expected;

  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "the action gate accepts the host arena");
  if (c == 0)
    return lk_test_failures;
  expected = lk_nav_resolve((uint8_t)LK_SCREEN_HOME, (uint16_t)angle,
                            (uint8_t)LK_NAV_ZONE_RING);
  CHECK(expected.target == (uint8_t)LK_NAV_LINK_ACTION,
        "the settings sector resolves to the action sentinel");
  CHECK(lk_pointer_tap(c, angle, NAV_RING_RADIUS) == 0,
        "an action tap lands");
  CHECK(c->nav_hit.target == (uint8_t)LK_NAV_LINK_ACTION,
        "the record carries the action sentinel");
  CHECK(c->nav_hit.action == (uint8_t)LK_NAV_ACTION_BUMP,
        "the record carries the generated @bump action id");
  CHECK(lk_screen(c) == (int)LK_SCREEN_HOME,
        "an action tap never navigates");
  printf("NAV_ACTION seq=%u sector=%u target=%u screen=%d\n",
         (unsigned)c->nav_hit.seq, (unsigned)c->nav_hit.sector,
         (unsigned)c->nav_hit.target, lk_screen(c));
  return lk_test_failures;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "--parity-log") == 0)
    return parity_log() != 0 ? 1 : 0;
  if (argc == 3 && strcmp(argv[1], "--gate") == 0) {
    if (strcmp(argv[2], "nav-generated-table") == 0)
      return gate_nav_generated_table() != 0 ? 1 : 0;
    if (strcmp(argv[2], "nav-record") == 0)
      return gate_nav_record() != 0 ? 1 : 0;
    if (strcmp(argv[2], "nav-ring-hold") == 0)
      return gate_ring_hold() != 0 ? 1 : 0;
    if (strcmp(argv[2], "nav-action-target") == 0)
      return gate_action_target() != 0 ? 1 : 0;
    if (strcmp(argv[2], "nav-guest-owner") == 0)
      return gate_guest_owner() != 0 ? 1 : 0;
    printf("unknown gate %s\n", argv[2]);
    return 2;
  }
  if (gate_nav_generated_table() == 0)
    printf("NAV_GENERATED all gates pass\n");
  return lk_test_failures != 0 ? 1 : 0;
}
