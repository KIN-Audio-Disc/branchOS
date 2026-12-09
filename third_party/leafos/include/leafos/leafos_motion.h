/* leafos_motion.h — the core's bounded, caller-owned motion registry.
 *
 * Two slots, each either a named curve tween (nautilus/nt_motion.h) or an
 * analytical spring (nautilus/nt_spring.h). The storage lives in the arena
 * tail, never in lk_core and never in a file-scope static: two cores in one
 * process share nothing. Every value is Q16, every duration a tick count, and
 * retargeting starts from the slot's CURRENT value (and velocity for a spring).
 */
#ifndef LEAFOS_MOTION_H
#define LEAFOS_MOTION_H

#include <stddef.h>
#include <stdint.h>

#define LK_MOTION_SLOTS 2u
#define LK_MOTION_TWEEN_WORDS 36u
#define LK_MOTION_SPRING_WORDS 9u
#define LK_MOTION_ARENA_BYTES 464u

#define LK_MOTION_KIND_NONE 0u
#define LK_MOTION_KIND_CURVE 1u
#define LK_MOTION_KIND_SPRING 2u
/* The transition record's slot id: it names no registry slot. */
#define LK_MOTION_TRANSITION_SLOT 255u

/* Opaque, 8-aligned storage: this header stays compilable without the nautilus
 * include path, like the wheel/polar contexts in leafos_core.h. src/motion.c
 * static-asserts that both pinned types fit before it overlays them. */
typedef struct {
  uint64_t tween[LK_MOTION_TWEEN_WORDS];
  uint64_t spring[LK_MOTION_SLOTS][LK_MOTION_SPRING_WORDS];
  int32_t from_q16[LK_MOTION_SLOTS];
  int32_t prev_q16[LK_MOTION_SLOTS];
  int32_t velocity_q16[LK_MOTION_SLOTS];
  uint8_t kind[LK_MOTION_SLOTS];
  /* Transport verbs bump the generation and set the target together when an
   * instant slot-0 jump is ACCEPTED. A reader observes the event by comparing
   * generations, never by interpreting a zero value or the sampler's slot. */
  uint16_t cursor_reset_generation;
  int32_t cursor_reset_target_q16;
} lk_motion_registry;

typedef struct {
  int32_t from_q16;
  int32_t to_q16;
  int32_t value_q16;
  int32_t velocity_q16;
  int32_t bounce_q16;
  uint16_t elapsed_ticks;
  uint16_t duration_ticks;
  uint8_t slot;
  uint8_t curve;
  uint8_t active;
  uint8_t branch;
  uint8_t kind;
} lk_motion_slot_view;

void lk_motion_init(struct lk_core *c);
void lk_motion_tick(struct lk_core *c);
int lk_motion_to(struct lk_core *c, int32_t slot, int32_t to_q16,
                 int32_t duration_ticks, int32_t curve);
int lk_motion_spring(struct lk_core *c, int32_t slot, int32_t to_q16,
                     int32_t duration_ticks, int32_t bounce_q16);
int lk_motion_cancel(struct lk_core *c, int32_t slot);
int32_t lk_motion_value(const struct lk_core *c, int32_t slot);
int32_t lk_motion_velocity(const struct lk_core *c, int32_t slot);
uint8_t lk_motion_active_mask(const struct lk_core *c);
int lk_motion_view(const struct lk_core *c, int32_t slot,
                   lk_motion_slot_view *out);
/* Core-owned instant cursor jump: set slot 0 DIRECTLY to a Q16 target with
 * no curve, duration or active sampler, then publish generation AND target in
 * the same motion records, through the generated writers, on this command. */
int lk_motion_cursor_jump(struct lk_core *c, int32_t target_q16);
/* The target paired with the last generation: readable on every later emit,
 * so a held event survives hidden pages without a generic-value patch. */
int32_t lk_motion_cursor_reset_target(const struct lk_core *c);
/* NEXT/PREV jump to zero through the same instant path. */
int lk_motion_cursor_reset(struct lk_core *c);
uint16_t lk_motion_cursor_reset_generation(const struct lk_core *c);

#endif /* LEAFOS_MOTION_H */
