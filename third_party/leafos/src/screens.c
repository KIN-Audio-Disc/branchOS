/* screens.c — data-driven screens (LEAFOS S2 rule: a new screen is
 * data, not render code) + the navigation stack, which IS kestrel's.
 *
 * The screen table lives in the registry (screens[6], see registry.c).
 * request() PUSHES the destination and arms the entry transition named by
 * the target row; back() POPS exactly one screen via kestrel_stack_pop.
 * What each screen SHOWS is decided by the layer draws reading c->screen.
 *
 * The stack is kestrel_stack_t (kestrel/kestrel.h), overlaid on the raw
 * bytes in lk_core (leafos_core.h keeps no kestrel include so the parity
 * gate can syntax-check it with only the gfx include dir). LK_NAV_DEPTH ==
 * KESTREL_STACK_DEPTH is asserted here, so the two depths cannot drift.
 * Push at full depth drops the OLDEST entry (shift left) rather than
 * refusing: a full stack is a long session, not an error — the only refusal
 * is pop at root, which is kestrel's own KESTREL_REFUSED. prev_screen is
 * kept for the 46-byte save-blob shape (save.c) and mirrors the top of the
 * stack. */
#include "leafos_core.h"

#include "kestrel/kestrel.h"
#include "views.h"

_Static_assert(LK_NAV_DEPTH == KESTREL_STACK_DEPTH,
               "screens: LK_NAV_DEPTH must be kestrel's stack depth");
_Static_assert(KESTREL_SCREEN_COUNT == LK_SCREEN_COUNT,
               "screens: leafos screens mirror kestrel screens 1:1");
_Static_assert(KESTREL_PAGE_COUNT == LK_SCREEN_COUNT,
               "screens: generated pages mirror leafos screens 1:1");
_Static_assert((int)KESTREL_SCREEN_HOME == (int)LK_SCREEN_HOME &&
                   (int)KESTREL_SCREEN_BROWSE == (int)LK_SCREEN_BROWSE &&
                   (int)KESTREL_SCREEN_PLAY == (int)LK_SCREEN_PLAYING &&
                   (int)KESTREL_SCREEN_PLAYLIST == (int)LK_SCREEN_PLAYLIST &&
                   (int)KESTREL_SCREEN_HISTORY == (int)LK_SCREEN_HISTORY &&
                   (int)KESTREL_SCREEN_SETTINGS == (int)LK_SCREEN_SETTINGS,
               "screens: a kestrel link target IS a leafos screen id");
_Static_assert(sizeof(kestrel_stack_t) ==
                   sizeof(((lk_core *)0)->nav_ids) +
                       sizeof(((lk_core *)0)->nav_depth),
               "screens: the core's nav bytes ARE a kestrel stack");

static kestrel_stack_t *nav(lk_core *c) {
  return (kestrel_stack_t *)(void *)c->nav_ids;
}

static const kestrel_stack_t *nav_c(const lk_core *c) {
  return (const kestrel_stack_t *)(const void *)c->nav_ids;
}

/* Depth INCLUDES the root (kestrel native: 1 at root, KESTREL_STACK_DEPTH
 * full). The old bespoke stack counted departures (0 at root); the +1 is
 * the price of the real stack, stated here so no reader subtracts it. */
int lk_nav_depth(const lk_core *c) {
  if (c == 0)
    return 0;
  return (int)kestrel_stack_depth(nav_c(c));
}

int lk_screen_back(lk_core *c) {
  uint8_t to;
  uint8_t from;
  kestrel_stack_t *s;
  if (c == 0)
    return -1;
  s = nav(c);
  if (kestrel_stack_pop(s) == KESTREL_REFUSED)
    return -1; /* at root: pop refused, screen does not move */
  to = kestrel_stack_current(s);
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
  kestrel_stack_t *s;
  if (c == 0)
    return;
  if (id >= c->reg.n_screens) {
    /* Was a bare return: a host asking for a screen that does not exist got the
     * old screen and no explanation. */
    lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
    return;
  }
  if (id == kestrel_stack_current(nav(c)))
    return;
  /* PUSH the destination: the stack names where the finger IS (kestrel
   * native: init parks the root, every arrival pushes). back() pops exactly
   * this one screen. At full depth the oldest NON-ROOT entry is dropped
   * (shift [2..7] down, root stays) rather than refusing the push — a full
   * stack is a long session, not an error. The only refusal is pop at
   * root, which is kestrel's own KESTREL_REFUSED. */
  s = nav(c);
  if (kestrel_stack_push(s, id) == KESTREL_REFUSED) {
    int i;
    for (i = 2; i < (int)KESTREL_STACK_DEPTH; i++)
      s->ids[i - 1] = s->ids[i];
    s->ids[KESTREL_STACK_DEPTH - 1] = id;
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
