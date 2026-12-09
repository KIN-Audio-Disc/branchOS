/* motion.c — the core's bounded registry over the pinned nautilus samplers.
 *
 * The two models are mutually exclusive per slot; the slot's stored kind says
 * which one owns its value. Retargets read the current value/velocity through
 * this file, never through a second store in lk_core.
 */
#include "leafos_core.h"
#include "leafos_motion.h"
#include "gyrfalcon_ops.h" /* the pin's motion_state field ids on the wire */
#include <nautilus/nt_motion.h>
#include <nautilus/nt_spring.h>

_Static_assert(sizeof(nt_motion_t) <= sizeof(((lk_motion_registry *)0)->tween),
               "motion: the pinned tween registry must fit the arena overlay");
_Static_assert(sizeof(nt_spring_t) <= sizeof(((lk_motion_registry *)0)->spring[0]),
               "motion: the pinned analytical spring must fit the arena overlay");
_Static_assert(_Alignof(nt_motion_t) <= _Alignof(uint64_t) &&
                   _Alignof(nt_spring_t) <= _Alignof(uint64_t),
               "motion: an 8-aligned arena cannot hold a stricter overlay");
_Static_assert(sizeof(lk_motion_registry) <= (size_t)LK_MOTION_ARENA_BYTES,
               "motion: registry must fit its own arena budget");
_Static_assert((((sizeof(lk_core) + 7u) & ~(size_t)7u)) +
                       (size_t)LK_COLOR_WORK_BYTES +
                       (size_t)LK_COLOR_FB_BYTES +
                       (size_t)LK_MEDALLION_SMALL_BYTES +
                       (size_t)LK_PACK_ARENA_BYTES +
                       (size_t)LK_USER_ARENA_BYTES +
                       (size_t)LK_SKETCH_ARENA_BYTES +
                       (size_t)LK_STATE_ARENA_BYTES +
                       (size_t)LK_MOTION_ARENA_BYTES +
                       (size_t)LK_STAGE_ARENA_BYTES <=
                   (size_t)LK_CORE_ARENA_BYTES,
               "motion: lk_core + work + fb + medallion + pack + user + sketch "
               "+ state channel + registry + stage must fit LK_CORE_ARENA_BYTES");

static lk_motion_registry *reg(lk_core *c) {
  return c == 0 ? 0 : lk_motion_mem(c);
}

static nt_motion_t *tweens(lk_motion_registry *r) {
  return (nt_motion_t *)(void *)r->tween;
}

static nt_spring_t *spring(lk_motion_registry *r, uint8_t slot) {
  return (nt_spring_t *)(void *)r->spring[slot];
}

static int valid(int32_t slot) {
  return slot >= 0 && slot < (int32_t)LK_MOTION_SLOTS;
}

void lk_motion_init(lk_core *c) {
  lk_motion_registry *r = reg(c);
  uint8_t *p;
  size_t i;
  uint8_t slot;

  if (r == 0)
    return;
  p = (uint8_t *)(void *)r;
  for (i = 0u; i < (size_t)LK_MOTION_ARENA_BYTES; i++)
    p[i] = 0u;
  nt_motion_init(tweens(r));
  for (slot = 0u; slot < (uint8_t)LK_MOTION_SLOTS; slot++) {
    nt_spring_init(spring(r, slot));
    r->kind[slot] = (uint8_t)LK_MOTION_KIND_NONE;
  }
}

void lk_motion_tick(lk_core *c) {
  lk_motion_registry *r = reg(c);
  nt_motion_t *m;
  nt_spring_t *s;
  uint8_t slot;
  int32_t before;
  int32_t after;

  if (r == 0)
    return;
  m = tweens(r);
  for (slot = 0u; slot < (uint8_t)LK_MOTION_SLOTS; slot++) {
    if (r->kind[slot] == (uint8_t)LK_MOTION_KIND_CURVE) {
      before = nt_motion_value(m, slot);
      nt_motion_tick(m);
      after = nt_motion_value(m, slot);
      r->velocity_q16[slot] = m->active[slot] != 0u ? after - before : 0;
      r->prev_q16[slot] = before;
    } else if (r->kind[slot] == (uint8_t)LK_MOTION_KIND_SPRING) {
      s = spring(r, slot);
      nt_spring_tick(s);
      r->velocity_q16[slot] = s->velocity_q16;
      r->prev_q16[slot] = s->value_q16;
    }
  }
}

int lk_motion_to(lk_core *c, int32_t slot, int32_t to_q16,
                 int32_t duration_ticks, int32_t curve) {
  lk_motion_registry *r = reg(c);
  nt_motion_t *m;
  int32_t value;

  if (r == 0 || !valid(slot) || duration_ticks <= 0 ||
      duration_ticks > 65535)
    return -1;
  value = lk_motion_value(c, slot);
  m = tweens(r);
  nt_spring_cancel(spring(r, (uint8_t)slot));
  m->value_q16[slot] = value;
  if (nt_motion_to(m, (uint8_t)slot, to_q16, (uint16_t)duration_ticks,
                   (uint8_t)curve) != 0)
    return -1;
  r->from_q16[slot] = value;
  r->prev_q16[slot] = value;
  r->velocity_q16[slot] = 0;
  r->kind[slot] = (uint8_t)LK_MOTION_KIND_CURVE;
  return 0;
}

int lk_motion_cursor_jump(lk_core *c, int32_t target_q16) {
  lk_motion_registry *r = reg(c);
  nt_motion_t *m;

  if (r == 0)
    return -1;
  m = tweens(r);
  nt_spring_cancel(spring(r, 0u));
  nt_motion_cancel(m, 0u);
  /* CANCEL holds the old value, so write the target into every field a
   * reader can observe and clear the whole sampler state in one command. */
  m->from_q16[0u] = target_q16;
  m->to_q16[0u] = target_q16;
  m->value_q16[0u] = target_q16;
  m->elapsed[0u] = 0u;
  m->duration[0u] = 0u;
  m->curve[0u] = (uint8_t)NT_MOTION_LINEAR;
  m->active[0u] = 0u;
  r->from_q16[0u] = target_q16;
  r->prev_q16[0u] = 0;
  r->velocity_q16[0u] = 0;
  r->kind[0u] = (uint8_t)LK_MOTION_KIND_NONE;
  r->cursor_reset_target_q16 = target_q16;
  r->cursor_reset_generation =
      (uint16_t)(r->cursor_reset_generation + 1u);
  /* One command, one publication: the state lane is rebuilt from these two
   * registry fields, so generation and target are written by the same
   * generated record writers into every record the reader can see. */
  lk_state_publish_cursor_reset(c);
  return 0;
}

int32_t lk_motion_cursor_reset_target(const lk_core *c) {
  const lk_motion_registry *r = reg((lk_core *)(void *)c);

  return r == 0 ? 0 : r->cursor_reset_target_q16;
}

int lk_motion_cursor_reset(lk_core *c) {
  return lk_motion_cursor_jump(c, 0);
}

uint16_t lk_motion_cursor_reset_generation(const lk_core *c) {
  const lk_motion_registry *r = reg((lk_core *)(void *)c);

  return r == 0 ? 0u : r->cursor_reset_generation;
}

int lk_motion_spring(lk_core *c, int32_t slot, int32_t to_q16,
                     int32_t duration_ticks, int32_t bounce_q16) {
  lk_motion_registry *r = reg(c);
  nt_spring_t *s;
  int32_t value;
  int rc;

  if (r == 0 || !valid(slot) || duration_ticks <= 0 ||
      duration_ticks > 65535)
    return -1;
  s = spring(r, (uint8_t)slot);
  value = lk_motion_value(c, slot);
  nt_motion_cancel(tweens(r), (uint8_t)slot);
  if (r->kind[slot] == (uint8_t)LK_MOTION_KIND_SPRING)
    rc = nt_spring_retarget(s, to_q16, (uint16_t)duration_ticks, bounce_q16);
  else
    rc = nt_spring_to(s, value, to_q16, lk_motion_velocity(c, slot),
                      (uint16_t)duration_ticks, bounce_q16);
  if (rc != 0)
    return -1;
  r->from_q16[slot] = value;
  r->prev_q16[slot] = value;
  r->velocity_q16[slot] = s->velocity_q16;
  r->kind[slot] = (uint8_t)LK_MOTION_KIND_SPRING;
  return 0;
}

int lk_motion_cancel(lk_core *c, int32_t slot) {
  lk_motion_registry *r = reg(c);

  if (r == 0 || !valid(slot))
    return -1;
  r->velocity_q16[slot] = 0;
  if (r->kind[slot] == (uint8_t)LK_MOTION_KIND_SPRING)
    nt_spring_cancel(spring(r, (uint8_t)slot));
  else
    nt_motion_cancel(tweens(r), (uint8_t)slot);
  return 0;
}

int32_t lk_motion_value(const lk_core *c, int32_t slot) {
  const lk_motion_registry *r = reg((lk_core *)(void *)c);

  if (r == 0 || !valid(slot))
    return 0;
  if (r->kind[slot] == (uint8_t)LK_MOTION_KIND_SPRING)
    return spring((lk_motion_registry *)r, (uint8_t)slot)->value_q16;
  return nt_motion_value(tweens((lk_motion_registry *)r), (uint8_t)slot);
}

int32_t lk_motion_velocity(const lk_core *c, int32_t slot) {
  const lk_motion_registry *r = reg((lk_core *)(void *)c);

  if (r == 0 || !valid(slot))
    return 0;
  return r->velocity_q16[slot];
}

uint8_t lk_motion_active_mask(const lk_core *c) {
  const lk_motion_registry *r = reg((lk_core *)(void *)c);
  uint8_t mask = 0u;
  uint8_t slot;

  if (r == 0)
    return 0u;
  for (slot = 0u; slot < (uint8_t)LK_MOTION_SLOTS; slot++) {
    if (r->kind[slot] == (uint8_t)LK_MOTION_KIND_SPRING) {
      if (spring((lk_motion_registry *)r, slot)->active != 0u)
        mask |= (uint8_t)(1u << slot);
    } else if (tweens((lk_motion_registry *)r)->active[slot] != 0u) {
      mask |= (uint8_t)(1u << slot);
    }
  }
  return mask;
}

int lk_motion_view(const lk_core *c, int32_t slot, lk_motion_slot_view *out) {
  const lk_motion_registry *r = reg((lk_core *)(void *)c);
  const nt_motion_t *m;
  const nt_spring_t *s;

  if (r == 0 || !valid(slot) || out == 0)
    return -1;
  out->slot = (uint8_t)slot;
  out->kind = r->kind[slot];
  out->from_q16 = r->from_q16[slot];
  out->to_q16 = 0;
  out->value_q16 = lk_motion_value(c, slot);
  out->velocity_q16 = r->velocity_q16[slot];
  out->bounce_q16 = 0;
  out->elapsed_ticks = 0u;
  out->duration_ticks = 0u;
  out->curve = 0u;
  out->branch = 0u;
  out->active = 0u;
  if (out->kind == (uint8_t)LK_MOTION_KIND_SPRING) {
    s = spring((lk_motion_registry *)r, (uint8_t)slot);
    out->to_q16 = s->to_q16;
    out->bounce_q16 = s->bounce_q16;
    out->elapsed_ticks = s->elapsed;
    out->duration_ticks = s->duration;
    out->branch = s->branch;
    out->active = s->active;
  } else {
    m = tweens((lk_motion_registry *)r);
    out->to_q16 = m->to_q16[slot];
    out->elapsed_ticks = m->elapsed[slot];
    out->duration_ticks = m->duration[slot];
    out->curve = m->curve[slot];
    out->active = m->active[slot];
  }
  return 0;
}
