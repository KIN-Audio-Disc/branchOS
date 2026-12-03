/* test_hit.c — gate `pointer-resolution`.
 *
 * kestrel.h: "RING names the sector under the angle (plus that sector's link
 * target on this screen); WEDGES names the wedge whose spoke region holds the
 * angle; MEDALLION is swallowed (no action) on a screen with a medallion."
 * views.json pins six 60-degree sectors (back, browse, play, playlist,
 * history, settings) and the PLAYING screen: four 90-degree wedges (top back,
 * bottom play_pause holding like, left prev holding rewind, right next
 * holding ff) plus a medallion that swallows the centre. Kestrel names no
 * pixels: the caller classifies the pointer into a zone (medallion / spokes
 * / ring) using radii from the style surface. Each CHECK quotes the
 * property; the name on failure is the property.
 *
 * Hosted test code: stdio is allowed here and nowhere in src/. No float,
 * heap, RNG or clock — every assertion is deterministic integer arithmetic
 * over the public API.
 */
#include <stdio.h>
#include <string.h>

#include "kestrel/kestrel.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s [%s:%d]\n", (msg), __FILE__, __LINE__);         \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

/* Ring angles and targets come from the generated per-page table, so a page
 * changing its own declaration changes what this test asks the resolver. */
static const uint8_t kAllScreens[6] = {
  KESTREL_SCREEN_HOME, KESTREL_SCREEN_BROWSE, KESTREL_SCREEN_PLAY,
  KESTREL_SCREEN_PLAYLIST, KESTREL_SCREEN_HISTORY, KESTREL_SCREEN_SETTINGS
};

int main(void) {
  kestrel_hit_t hit;
  uint8_t i, s;
  static const uint16_t kWedgeAngles[4] = {0U, 16384U, 32768U, 49152U};
  static const uint16_t kWedgeTaps[4] = {
    KESTREL_ACTION_BACK, KESTREL_ACTION_NEXT,
    KESTREL_ACTION_PLAY_PAUSE, KESTREL_ACTION_PREV
  };
  static const uint16_t kWedgeHolds[4] = {
    KESTREL_ACTION_NONE, KESTREL_ACTION_FF,
    KESTREL_ACTION_LIKE, KESTREL_ACTION_REWIND
  };

  /* The medallion is a structural fact: present on play, absent elsewhere. */
  CHECK(kestrel_screen_has_medallion(KESTREL_SCREEN_PLAY) == 1,
        "medallion: play carries a medallion");
  CHECK(kestrel_screen_has_medallion(KESTREL_SCREEN_HOME) == 0,
        "medallion: home carries no medallion");
  CHECK(kestrel_screen_has_medallion(KESTREL_SCREEN_BROWSE) == 0,
        "medallion: browse carries no medallion");
  CHECK(kestrel_screen_has_medallion(KESTREL_SCREEN_PLAYLIST) == 0,
        "medallion: playlist carries no medallion");
  CHECK(kestrel_screen_has_medallion(KESTREL_SCREEN_HISTORY) == 0,
        "medallion: history carries no medallion");
  CHECK(kestrel_screen_has_medallion(KESTREL_SCREEN_SETTINGS) == 0,
        "medallion: settings carries no medallion");
  CHECK(kestrel_screen_has_medallion(KESTREL_SCREEN_COUNT) == 0,
        "medallion: an unknown screen reports no medallion");
  hit = kestrel_resolve(KESTREL_SCREEN_PLAY, 0U, KESTREL_ZONE_MEDALLION);
  CHECK(hit.kind == KESTREL_HIT_NONE,
        "medallion: centre of play resolves to no action");
  hit = kestrel_resolve(KESTREL_SCREEN_PLAY, 32768U, KESTREL_ZONE_MEDALLION);
  CHECK(hit.kind == KESTREL_HIT_NONE,
        "medallion: every angle on the play medallion resolves to no action");
  hit = kestrel_resolve(KESTREL_SCREEN_HOME, 0U, KESTREL_ZONE_MEDALLION);
  CHECK(hit.kind == KESTREL_HIT_WEDGE && hit.tap == KESTREL_ACTION_BACK,
        "medallion: the zone falls through to wedges where no medallion stands");

  /* Each wedge: centre angle in the spoke band names its tap and hold. */
  for (i = 0; i < 4; i++) {
    hit = kestrel_resolve(KESTREL_SCREEN_PLAY, kWedgeAngles[i], KESTREL_ZONE_WEDGES);
    CHECK(hit.kind == KESTREL_HIT_WEDGE, "wedge: spoke band resolves to a wedge");
    CHECK(hit.tap == kWedgeTaps[i], "wedge: tap action names the wedge spoke");
    CHECK(hit.hold == kWedgeHolds[i], "wedge: hold action rides with the wedge");
  }
  /* Spot names: top is back, bottom taps play_pause and holds like. */
  hit = kestrel_resolve(KESTREL_SCREEN_PLAY, 0U, KESTREL_ZONE_WEDGES);
  CHECK(hit.tap == KESTREL_ACTION_BACK, "wedge: play top wedge taps back");
  hit = kestrel_resolve(KESTREL_SCREEN_PLAY, 32768U, KESTREL_ZONE_WEDGES);
  CHECK(hit.tap == KESTREL_ACTION_PLAY_PAUSE && hit.hold == KESTREL_ACTION_LIKE,
        "wedge: play bottom wedge taps play_pause and holds like");
  hit = kestrel_resolve(KESTREL_SCREEN_PLAY, 16384U, KESTREL_ZONE_WEDGES);
  CHECK(hit.tap == KESTREL_ACTION_NEXT && hit.hold == KESTREL_ACTION_FF,
        "wedge: play right wedge taps next and holds ff");
  hit = kestrel_resolve(KESTREL_SCREEN_PLAY, 49152U, KESTREL_ZONE_WEDGES);
  CHECK(hit.tap == KESTREL_ACTION_PREV && hit.hold == KESTREL_ACTION_REWIND,
        "wedge: play left wedge taps prev and holds rewind");

  /* Each sector of each page: the page's own angle names its sector and the
   * resolver returns the page's own target. */
  for (s = 0; s < 6; s++) {
    for (i = 0; i < KESTREL_SECTOR_COUNT; i++) {
      uint8_t screen = kAllScreens[s];
      hit = kestrel_resolve(screen, kestrel_page_ring_angles[screen][i],
                            KESTREL_ZONE_RING);
      CHECK(hit.kind == KESTREL_HIT_SECTOR, "sector: ring resolves to a sector");
      CHECK(hit.sector == i, "sector: ring resolves the sector under a page's angle");
      CHECK(hit.target == kestrel_page_ring_links[screen][i],
            "sector: resolver carries the page's own link target");
      CHECK((kestrel_page_ring_gestures[screen][i] & (uint8_t)KESTREL_GESTURE_TAP) != 0,
            "gesture: every declared sector carries the tap capability");
    }
    if (kAllScreens[s] == (uint8_t)KESTREL_SCREEN_HOME) {
      CHECK((kestrel_page_ring_gestures[KESTREL_SCREEN_HOME][KESTREL_SECTOR_PLAY] &
             (uint8_t)KESTREL_GESTURE_HOLD) != 0,
            "gesture: HOME's play sector declares hold");
      CHECK((kestrel_page_ring_gestures[KESTREL_SCREEN_HOME][KESTREL_SECTOR_BROWSE] &
             (uint8_t)KESTREL_GESTURE_MOTION) != 0,
            "gesture: HOME's browse sector declares motion");
    }
    hit = kestrel_resolve(kAllScreens[s],
                          kestrel_page_ring_angles[kAllScreens[s]][KESTREL_SECTOR_BACK],
                          KESTREL_ZONE_RING);
    CHECK(hit.sector == KESTREL_SECTOR_BACK && hit.target == KESTREL_LINK_POP,
          "sector: back always pops, on every page");
  }
  /* HOME owns its ring: its current browse declaration is read from HOME's
   * row, not borrowed from another page's table. */
  CHECK(kestrel_page_ring_links[KESTREL_SCREEN_HOME][KESTREL_SECTOR_BROWSE]
          == KESTREL_SCREEN_BROWSE,
        "sector: HOME's browse sector is declared by HOME itself");
  CHECK(kestrel_page_ring_links[KESTREL_SCREEN_BROWSE][KESTREL_SECTOR_BROWSE]
          == KESTREL_SCREEN_BROWSE,
        "sector: BROWSE keeps its own ring link");

  /* An unknown screen resolves to no action, never a wild read. */
  hit = kestrel_resolve(KESTREL_SCREEN_COUNT, 0U, KESTREL_ZONE_WEDGES);
  CHECK(hit.kind == KESTREL_HIT_NONE, "unknown screen resolves to no action");
  hit = kestrel_resolve(KESTREL_SCREEN_COUNT, 0U, KESTREL_ZONE_RING);
  CHECK(hit.kind == KESTREL_HIT_NONE, "unknown screen resolves to no action on the ring");

  /* The generated action table has three fixed gesture slots per sector.
   * Only SETTINGS' opted-in row binds them; every legacy row stays unbound. */
  CHECK(KESTREL_GESTURE_SLOTS == 3U, "the action table has exactly three gesture slots");
  CHECK(strcmp(kestrel_page_ring_actions[KESTREL_SCREEN_SETTINGS][1][0],
               "togglePlay") == 0,
        "SETTINGS binds tap to @togglePlay");
  CHECK(strcmp(kestrel_page_ring_actions[KESTREL_SCREEN_SETTINGS][1][1],
               "like") == 0, "SETTINGS binds hold to @like");
  CHECK(strcmp(kestrel_page_ring_actions[KESTREL_SCREEN_SETTINGS][1][2],
               "seekUp") == 0, "SETTINGS binds motion to @seekUp");
  CHECK(kestrel_page_ring_actions[KESTREL_SCREEN_HOME][KESTREL_SECTOR_SETTINGS][0][0] == '\0',
        "HOME keeps its legacy @bump target and no gesture binding");

  if (g_failures != 0) {
    printf("FAILURES: %d (gate pointer-resolution)\n", g_failures);
    return 1;
  }
  printf("OK pointer-resolution\n");
  return 0;
}
