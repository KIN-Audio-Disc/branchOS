/* stack.c — the fixed-capacity screen stack.
 *
 * Eight slots, caller-owned, no allocation. Push past full is refused (the
 * stack keeps its top), pop at the root is refused (the root stays current):
 * underflow can never report a screen that was never pushed.
 */
#include "kestrel/kestrel.h"

void kestrel_stack_init(kestrel_stack_t *s, uint8_t root) {
  uint8_t i;
  for (i = 0; i < KESTREL_STACK_DEPTH; i++) {
    s->ids[i] = 0;
  }
  s->ids[0] = root;
  s->depth = 1;
}

int kestrel_stack_push(kestrel_stack_t *s, uint8_t screen) {
  if (s->depth >= KESTREL_STACK_DEPTH) {
    return KESTREL_REFUSED;
  }
  s->ids[s->depth] = screen;
  s->depth++;
  return KESTREL_OK;
}

int kestrel_stack_pop(kestrel_stack_t *s) {
  if (s->depth <= 1) {
    return KESTREL_REFUSED;
  }
  s->depth--;
  s->ids[s->depth] = 0;
  return KESTREL_OK;
}

uint8_t kestrel_stack_current(const kestrel_stack_t *s) {
  if (s->depth == 0) {
    return 0;
  }
  return s->ids[s->depth - 1];
}

uint8_t kestrel_stack_depth(const kestrel_stack_t *s) {
  return s->depth;
}
