/* kestrel.h — Kestrel: the KIN navigation view table, owned in C.
 *
 * Kestrel owns the navigation view: six named ring sectors, per-screen spoke
 * wedges with tap/hold actions, each page's own sector angles and links, a
 * fixed-capacity screen stack, and the integer hit-test that turns a
 * (BAM16 angle, zone) pointer into an action. Sector names, screens and
 * wedges live in views/views.json; per-page angles, targets and per-gesture
 * @action bindings are copied from the AS page files into
 * views/page-rings.generated.json. The generated half (enums plus rows) is
 * views/generated/views.h. Bindings are metadata for the AS caller: Kestrel
 * resolves links from `target` alone, so a page target navigates even when a
 * gesture is bound; an empty target is how a page binds code only.
 *
 * Kestrel names no pixels: the table carries structure only (a medallion is
 * present or it is not). Radii — the ring band, medallion-r — live in the
 * leafos style surface, and the caller classifies a pointer into a zone
 * before resolving it.
 *
 * Freestanding, integer-only, allocation-free: no float, no heap, no RNG, no
 * clock. A hold gesture is reported, never timed: a wedge hit carries both
 * the tap and the hold action and the caller (which owns the clock) picks.
 */
#ifndef KESTREL_KESTREL_H
#define KESTREL_KESTREL_H

#include <stddef.h>
#include <stdint.h>

#include "views.h"

/* Screen-stack capacity: the deepest navigation path kestrel remembers. */
#define KESTREL_STACK_DEPTH 8

/* Operation outcome: pushed/popped, or refused (stack full / pop at root). */
#define KESTREL_OK 0
#define KESTREL_REFUSED -1

typedef struct {
  uint8_t ids[KESTREL_STACK_DEPTH];
  uint8_t depth;
} kestrel_stack_t;

/* Screens are small ids (kestrel_screen_t). The stack owns no memory: the
 * caller owns the struct, init/push/pop only write its bytes. */
void kestrel_stack_init(kestrel_stack_t *s, uint8_t root);
int kestrel_stack_push(kestrel_stack_t *s, uint8_t screen);
int kestrel_stack_pop(kestrel_stack_t *s);
uint8_t kestrel_stack_current(const kestrel_stack_t *s);
uint8_t kestrel_stack_depth(const kestrel_stack_t *s);

typedef enum {
  KESTREL_HIT_NONE = 0,
  KESTREL_HIT_WEDGE = 1,
  KESTREL_HIT_SECTOR = 2
} kestrel_hit_kind_t;

typedef struct {
  uint8_t kind;    /* KESTREL_HIT_* */
  uint8_t screen;  /* the screen the pointer was resolved on */
  uint16_t tap;    /* wedge tap action (kind == WEDGE) */
  uint16_t hold;   /* wedge hold action, KESTREL_ACTION_NONE when none */
  uint8_t sector;  /* ring sector (kind == SECTOR) */
  uint8_t target;  /* link target screen (kind == SECTOR) */
} kestrel_hit_t;

/* Pointer zones: kestrel names no geometry, so the caller — which owns radii
 * via the style surface — classifies the pointer before calling. MEDALLION
 * is the centred medallion circle, WEDGES the spoke band, RING the sector
 * ring. */
#define KESTREL_ZONE_MEDALLION 0
#define KESTREL_ZONE_WEDGES 1
#define KESTREL_ZONE_RING 2

/* Resolve a pointer: RING names the sector under the angle using THIS
 * page's generated angles and returns THIS page's link target for it;
 * WEDGES names the wedge whose spoke region holds the angle; MEDALLION is
 * swallowed (no action) on a screen with a medallion and falls through to
 * the wedge band elsewhere. An unknown screen resolves to no action. */
kestrel_hit_t kestrel_resolve(uint8_t screen, uint16_t angle_bam, uint8_t zone);

/* Structural fact: 1 where the screen carries a centred medallion (play
 * only), 0 elsewhere; an unknown screen reports 0. Leafos applies
 * medallion-r from the style surface. */
uint8_t kestrel_screen_has_medallion(uint8_t screen);

#endif /* KESTREL_KESTREL_H */
