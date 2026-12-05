/* screens.c — data-driven screens (LEAFOS S2 rule: a new screen is
 * data, not render code) + the navigation stack, which IS the generated view's.
 *
 * The screen table lives in the registry (screens[6], see registry.c).
 * request() PUSHES the destination and arms the entry transition named by
 * the target row; back() POPS exactly one screen via lk_nav_stack_pop.
 * What each screen SHOWS is decided by the layer draws reading c->screen.
 *
 * The stack is lk_nav_stack_t (leafos_nav.h (generated from the AS pages)), overlaid on the raw
 * bytes in lk_core (leafos_core.h keeps no navigation include so the parity
 * gate can syntax-check it with only the gfx include dir). LK_NAV_DEPTH ==
 * LK_NAV_STACK_DEPTH is asserted here, so the two depths cannot drift.
 * Push at full depth drops the OLDEST entry (shift left) rather than
 * refusing: a full stack is a long session, not an error — the only refusal
 * is pop at root, which is the generated view's own LK_NAV_REFUSED. prev_screen is
 * kept for the 46-byte save-blob shape (save.c) and mirrors the top of the
 * stack. */
#include "leafos_core.h"

#include "leafos_nav.h"

_Static_assert(LK_NAV_DEPTH == LK_NAV_STACK_DEPTH,
               "screens: LK_NAV_DEPTH must be the generated view's stack depth");
_Static_assert(LK_NAV_SCREEN_COUNT == LK_SCREEN_COUNT,
               "screens: leafos screens mirror the AS page screens 1:1");
_Static_assert(LK_NAV_PAGE_COUNT == LK_SCREEN_COUNT,
               "screens: generated pages mirror leafos screens 1:1");
_Static_assert((int)LK_NAV_SCREEN_HOME == (int)LK_SCREEN_HOME &&
                   (int)LK_NAV_SCREEN_BROWSE == (int)LK_SCREEN_BROWSE &&
                   (int)LK_NAV_SCREEN_PLAY == (int)LK_SCREEN_PLAYING &&
                   (int)LK_NAV_SCREEN_PLAYLIST == (int)LK_SCREEN_PLAYLIST &&
                   (int)LK_NAV_SCREEN_HISTORY == (int)LK_SCREEN_HISTORY &&
                   (int)LK_NAV_SCREEN_SETTINGS == (int)LK_SCREEN_SETTINGS,
               "screens: a the generated view link target IS a leafos screen id");
_Static_assert(sizeof(lk_nav_stack_t) ==
                   sizeof(((lk_core *)0)->nav_ids) +
                       sizeof(((lk_core *)0)->nav_depth),
               "screens: the core's nav bytes ARE a the generated view stack");

static lk_nav_stack_t *nav(lk_core *c) {
  return (lk_nav_stack_t *)(void *)c->nav_ids;
}

static const lk_nav_stack_t *nav_c(const lk_core *c) {
  return (const lk_nav_stack_t *)(const void *)c->nav_ids;
}

/* Depth INCLUDES the root (the generated view native: 1 at root, LK_NAV_STACK_DEPTH
 * full). The old bespoke stack counted departures (0 at root); the +1 is
 * the price of the real stack, stated here so no reader subtracts it. */
int lk_nav_depth(const lk_core *c) {
  if (c == 0)
    return 0;
  return (int)lk_nav_stack_depth(nav_c(c));
}

int lk_screen_back(lk_core *c) {
  uint8_t to;
  uint8_t from;
  lk_nav_stack_t *s;
  if (c == 0)
    return -1;
  s = nav(c);
  if (lk_nav_stack_pop(s) == LK_NAV_REFUSED)
    return -1; /* at root: pop refused, screen does not move */
  to = lk_nav_stack_current(s);
  from = c->screen;
  if (to >= c->reg.n_screens)
    to = (uint8_t)LK_SCREEN_HOME;
  c->prev_screen = from;
  c->screen = to;
  c->hint_ticks = to == (uint8_t)LK_SCREEN_HOME ? 0u : (uint16_t)LK_HINT_TICKS;
  lk_transition_start(c, from, to, c->reg.screens[to].tr);
  return 0;
}

void lk_screen_request(lk_core *c, uint8_t id) {
  uint8_t kind;
  lk_nav_stack_t *s;
  if (c == 0)
    return;
  if (id >= c->reg.n_screens) {
    /* Was a bare return: a host asking for a screen that does not exist got the
     * old screen and no explanation. */
    lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
    return;
  }
  if (id == lk_nav_stack_current(nav(c)))
    return;
  /* PUSH the destination: the stack names where the finger IS (the generated view
   * native: init parks the root, every arrival pushes). back() pops exactly
   * this one screen. At full depth the oldest NON-ROOT entry is dropped
   * (shift [2..7] down, root stays) rather than refusing the push — a full
   * stack is a long session, not an error. The only refusal is pop at
   * root, which is the generated view's own LK_NAV_REFUSED. */
  s = nav(c);
  if (lk_nav_stack_push(s, id) == LK_NAV_REFUSED) {
    int i;
    for (i = 2; i < (int)LK_NAV_STACK_DEPTH; i++)
      s->ids[i - 1] = s->ids[i];
    s->ids[LK_NAV_STACK_DEPTH - 1] = id;
  }
  kind = c->reg.screens[id].tr;
  c->prev_screen = c->screen;
  c->screen = id;
  /* ARM THE WAY OUT. Every arrival on a screen that is not HOME shows the
   * 12 o'clock back control for LK_HINT_TICKS; HOME needs no hint because it
   * is the root. This lives in the screen router because that is the only
   * place that knows an arrival happened. */
  c->hint_ticks = id == (uint8_t)LK_SCREEN_HOME ? 0u : (uint16_t)LK_HINT_TICKS;
  lk_transition_start(c, c->prev_screen, id, kind);
}

/* The guest path's SCREEN SINK. The AS router owns history, so this mover
 * writes the displayed-screen fact the state_core lane emits and the arrival
 * presentation, but never pushes a native stack entry. */
void lk_screen_sink(lk_core *c, uint8_t id) {
  if (c == 0 || id >= c->reg.n_screens || id == c->screen)
    return;
  c->prev_screen = c->screen;
  c->screen = id;
  c->hint_ticks = id == (uint8_t)LK_SCREEN_HOME ? 0u : (uint16_t)LK_HINT_TICKS;
  lk_transition_start(c, c->prev_screen, id, c->reg.screens[id].tr);
}

void lk_screen_tick(lk_core *c) {
  lk_q16 want;
  if (c == 0)
    return;
  /* Motion smoothing chases the verbatim step count (LEAFOS §2.2).
   * 64-bit intermediate with saturation: pos_steps is an unbounded
   * odometer, so the plain multiply wraps past 32767 steps (~341
   * turns). Same shape as lk_radial_input in radial.c. */
  {
    int64_t w = (int64_t)c->reg.motion.pos_steps * (int64_t)LK_Q16_ONE;
    if (w > (int64_t)INT32_MAX)
      w = (int64_t)INT32_MAX;
    else if (w < (int64_t)INT32_MIN)
      w = (int64_t)INT32_MIN;
    want = (lk_q16)w;
  }
  lk_ease_step(&c->reg.motion.smooth_q16, want, c->reg.motion.alpha_q16);
  /* Channel 0 mirrors motion for layer modulation; channel 1 volume. */
  if (c->reg.n_channels > 0)
    lk_ease_step(&c->reg.channels[0].v, want, c->reg.motion.alpha_q16);
  if (c->reg.n_channels > 1)
    lk_ease_step(&c->reg.channels[1].v, c->volume * LK_Q16_ONE,
                 c->reg.channels[1].alpha_q16);
  lk_transition_tick(c);
}
