/* test_stack.c — gate `screen-stack`.
 *
 * kestrel.h: "Fixed-capacity screen stack: push/pop/current, depth 8, no
 * allocation, pops past root are refused rather than underflowing."
 * Each CHECK quotes the property; the name on failure is the property.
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

int main(void) {
  kestrel_stack_t s;
  int i, rc;

  /* Init plants the root and reports it current at depth 1. */
  kestrel_stack_init(&s, KESTREL_SCREEN_HOME);
  CHECK(kestrel_stack_current(&s) == KESTREL_SCREEN_HOME,
        "init: current is the root screen");
  CHECK(kestrel_stack_depth(&s) == 1, "init: depth is 1");

  /* Push/pop ordering: the stack is last-in, first-out. */
  CHECK(kestrel_stack_push(&s, KESTREL_SCREEN_BROWSE) == KESTREL_OK,
        "push: browse accepted");
  CHECK(kestrel_stack_push(&s, KESTREL_SCREEN_PLAY) == KESTREL_OK,
        "push: play accepted");
  CHECK(kestrel_stack_current(&s) == KESTREL_SCREEN_PLAY,
        "ordering: current is the last screen pushed");
  CHECK(kestrel_stack_depth(&s) == 3, "ordering: depth counts every push");
  CHECK(kestrel_stack_pop(&s) == KESTREL_OK, "pop: accepted above root");
  CHECK(kestrel_stack_current(&s) == KESTREL_SCREEN_BROWSE,
        "ordering: pop returns to the previous screen");
  CHECK(kestrel_stack_pop(&s) == KESTREL_OK, "pop: back to root accepted");
  CHECK(kestrel_stack_current(&s) == KESTREL_SCREEN_HOME,
        "ordering: pop unwinds to the root");

  /* Pop at root is refused and the root stays current. */
  rc = kestrel_stack_pop(&s);
  CHECK(rc == KESTREL_REFUSED, "root: pop at root is refused, not underflow");
  CHECK(kestrel_stack_current(&s) == KESTREL_SCREEN_HOME,
        "root: refused pop leaves the root current");
  CHECK(kestrel_stack_depth(&s) == 1,
        "root: refused pop leaves depth unchanged");

  /* Overflow is refused: depth 8 holds, the 9th push fails and changes nothing. */
  kestrel_stack_init(&s, KESTREL_SCREEN_HOME);
  for (i = 1; i < KESTREL_STACK_DEPTH; i++) {
    CHECK(kestrel_stack_push(&s, (uint8_t)i) == KESTREL_OK,
          "fill: push accepted while below capacity");
  }
  CHECK(kestrel_stack_depth(&s) == KESTREL_STACK_DEPTH,
        "capacity: depth 8 is reachable");
  rc = kestrel_stack_push(&s, KESTREL_SCREEN_SETTINGS);
  CHECK(rc == KESTREL_REFUSED, "capacity: push past 8 is refused");
  CHECK(kestrel_stack_depth(&s) == KESTREL_STACK_DEPTH,
        "capacity: refused push leaves depth unchanged");
  CHECK(kestrel_stack_current(&s) == (uint8_t)(KESTREL_STACK_DEPTH - 1),
        "capacity: refused push leaves the top unchanged");

  if (g_failures != 0) {
    printf("FAILURES: %d (gate screen-stack)\n", g_failures);
    return 1;
  }
  printf("OK screen-stack\n");
  return 0;
}
