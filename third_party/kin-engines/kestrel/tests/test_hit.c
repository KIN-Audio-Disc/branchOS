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

#include "kestrel/kestrel.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s [%s:%d]\n", (msg), __FILE__, __LINE__);         \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

/* Six sector centres at 60 degrees from 12 o'clock (65536 / 6 rounded). */
static const uint16_t kSectorAngles[6] = {0U, 10923U, 21845U, 32768U, 43691U, 54613U};
static const uint8_t kLinkTargets[6] = {
  KESTREL_LINK_POP, KESTREL_SCREEN_BROWSE, KESTREL_SCREEN_PLAY,
  KESTREL_SCREEN_PLAYLIST, KESTREL_SCREEN_HISTORY, KESTREL_SCREEN_SETTINGS
};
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

  /* Each sector: centre angle on the ring names the sector and its link. */
  for (i = 0; i < KESTREL_SECTOR_COUNT; i++) {
    hit = kestrel_resolve(KESTREL_SCREEN_HOME, kSectorAngles[i], KESTREL_ZONE_RING);
    CHECK(hit.kind == KESTREL_HIT_SECTOR, "sector: ring resolves to a sector");
    CHECK(hit.sector == i, "sector: ring resolves the sector under the angle");
    CHECK(hit.target == kLinkTargets[i],
          "sector: ring resolves the sector link target screen");
  }
  /* Back sits at 12 o'clock on the ring of every screen and always pops. */
  for (s = 0; s < 6; s++) {
    hit = kestrel_resolve(kAllScreens[s], 0U, KESTREL_ZONE_RING);
    CHECK(hit.kind == KESTREL_HIT_SECTOR && hit.sector == KESTREL_SECTOR_BACK,
          "sector: back is at 12 o'clock on every screen");
    CHECK(hit.target == KESTREL_LINK_POP, "sector: back pops one screen, never jumps home");
  }

  /* An unknown screen resolves to no action, never a wild read. */
  hit = kestrel_resolve(KESTREL_SCREEN_COUNT, 0U, KESTREL_ZONE_WEDGES);
  CHECK(hit.kind == KESTREL_HIT_NONE, "unknown screen resolves to no action");
  hit = kestrel_resolve(KESTREL_SCREEN_COUNT, 0U, KESTREL_ZONE_RING);
  CHECK(hit.kind == KESTREL_HIT_NONE, "unknown screen resolves to no action on the ring");

  if (g_failures != 0) {
    printf("FAILURES: %d (gate pointer-resolution)\n", g_failures);
    return 1;
  }
  printf("OK pointer-resolution\n");
  return 0;
}
