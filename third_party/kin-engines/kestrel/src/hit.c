/* hit.c — the integer pointer resolver.
 *
 * A pointer is a BAM16 angle plus a caller-classified zone: kestrel names no
 * pixels, so the caller (which owns radii via the style surface) says whether
 * the touch is on the medallion, in the spoke band, or on the ring. RING
 * names the sector under the angle (plus that sector's link target on this
 * screen); WEDGES names the wedge whose spoke region holds the angle;
 * MEDALLION is swallowed on a screen with a medallion and falls through to
 * the wedge band elsewhere. All arithmetic is unsigned integer; the circular
 * distance folds at half a turn, so wraparound wedges (top straddles angle 0)
 * need no case.
 */
#include "kestrel/kestrel.h"

static uint16_t bam_distance(uint16_t a, uint16_t b) {
  uint16_t d = (uint16_t)(a - b);
  if (d > (uint16_t)32768) {
    d = (uint16_t)(65536U - d);
  }
  return d;
}

uint8_t kestrel_screen_has_medallion(uint8_t screen) {
  if (screen >= KESTREL_SCREEN_COUNT) {
    return 0;
  }
  return kestrel_screen_medallion[screen];
}

kestrel_hit_t kestrel_resolve(uint8_t screen, uint16_t angle_bam, uint8_t zone) {
  kestrel_hit_t hit;
  uint8_t i, n, sector;
  uint16_t best;
  hit.kind = KESTREL_HIT_NONE;
  hit.screen = screen;
  hit.tap = KESTREL_ACTION_NONE;
  hit.hold = KESTREL_ACTION_NONE;
  hit.sector = 0;
  hit.target = screen;
  if (screen >= KESTREL_SCREEN_COUNT) {
    return hit;
  }
  if (zone == KESTREL_ZONE_RING) {
    /* Each page owns its ring: angles and targets come from the generated
     * per-screen row, so changing one page's declaration cannot move another
     * page's sectors. Pick the nearest centre; first row wins a tie. */
    n = kestrel_page_ring_counts[screen];
    if (n == 0U || n > (uint8_t)KESTREL_MAX_SECTORS)
      return hit;
    sector = 0;
    best = bam_distance(angle_bam, kestrel_page_ring_angles[screen][0]);
    for (i = 1; i < n; i++) {
      uint16_t d = bam_distance(angle_bam, kestrel_page_ring_angles[screen][i]);
      if (d < best) {
        best = d;
        sector = i;
      }
    }
    hit.kind = KESTREL_HIT_SECTOR;
    hit.sector = sector;
    hit.target = kestrel_page_ring_links[screen][sector];
    return hit;
  }
  if (zone == KESTREL_ZONE_MEDALLION && kestrel_screen_medallion[screen]) {
    return hit;
  }
  n = kestrel_screen_wedge_counts[screen];
  for (i = 0; i < n; i++) {
    const kestrel_wedge_row_t *w =
        &kestrel_wedges[(uint16_t)kestrel_screen_wedge_offsets[screen] + i];
    if (bam_distance(angle_bam, w->center_bam) <= w->half_width_bam) {
      hit.kind = KESTREL_HIT_WEDGE;
      hit.tap = w->tap;
      hit.hold = w->hold;
      return hit;
    }
  }
  return hit;
}
