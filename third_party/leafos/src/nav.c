/* nav.c — the integer resolver and fixed-capacity stack behind the generated
 * C compatibility view. The ROWS come from src/nav.generated.c, which is
 * derived from the AS page declarations; this file owns only the rules that
 * read those rows. No pixels, no floats, no allocation: a pointer is a BAM16
 * clock angle plus a caller-classified zone, and a circular distance folds at
 * half a turn so the top sector straddling 0 needs no special case. */
#include "leafos_nav.h"

static uint16_t bam_distance(uint16_t a, uint16_t b) {
  uint16_t d = (uint16_t)(a - b);
  if (d > (uint16_t)32768)
    d = (uint16_t)(65536U - d);
  return d;
}

void lk_nav_stack_init(lk_nav_stack_t *s, uint8_t root) {
  uint8_t i;
  for (i = 0; i < LK_NAV_STACK_DEPTH; i++)
    s->ids[i] = 0;
  s->ids[0] = root;
  s->depth = 1;
}

int lk_nav_stack_push(lk_nav_stack_t *s, uint8_t screen) {
  if (s->depth >= LK_NAV_STACK_DEPTH)
    return LK_NAV_REFUSED;
  s->ids[s->depth] = screen;
  s->depth++;
  return LK_NAV_OK;
}

int lk_nav_stack_pop(lk_nav_stack_t *s) {
  if (s->depth <= 1)
    return LK_NAV_REFUSED;
  s->depth--;
  s->ids[s->depth] = 0;
  return LK_NAV_OK;
}

uint8_t lk_nav_stack_current(const lk_nav_stack_t *s) {
  return s->depth == 0 ? 0 : s->ids[s->depth - 1];
}

uint8_t lk_nav_stack_depth(const lk_nav_stack_t *s) {
  return s->depth;
}

uint8_t lk_nav_screen_has_medallion(uint8_t screen) {
  return screen < LK_NAV_SCREEN_COUNT ? lk_nav_screen_medallion[screen] : 0U;
}

/* (screen, angle, zone) -> hit. RING picks the nearest centre on THIS page
 * (first row wins a tie) and returns THIS page's link target. A medallion is
 * swallowed on every page: it is a fact, not a navigation. */
lk_nav_resolve_hit_t lk_nav_resolve(uint8_t screen, uint16_t angle_bam, uint8_t zone) {
  lk_nav_resolve_hit_t hit;
  uint8_t i, n, sector;
  uint16_t best;
  hit.kind = LK_NAV_RESOLVE_NONE;
  hit.screen = screen;
  hit.sector = 0;
  hit.target = screen;
  if (screen >= LK_NAV_SCREEN_COUNT)
    return hit;
  if (zone == LK_NAV_ZONE_RING) {
    n = lk_nav_page_ring_counts[screen];
    if (n == 0U || n > LK_NAV_MAX_SECTORS)
      return hit;
    sector = 0;
    best = bam_distance(angle_bam, lk_nav_page_ring_angles[screen][0]);
    for (i = 1; i < n; i++) {
      uint16_t d = bam_distance(angle_bam, lk_nav_page_ring_angles[screen][i]);
      if (d < best) {
        best = d;
        sector = i;
      }
    }
    hit.kind = LK_NAV_RESOLVE_SECTOR;
    hit.sector = sector;
    hit.target = lk_nav_page_ring_links[screen][sector];
    return hit;
  }
  return hit;
}
