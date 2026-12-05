/* test_log_disabled.c — gate `disabled-macro`: ARACHNID_LOG is a true no-op
 * in the default configuration. The ring's bytes and state must not move,
 * and even the arguments must not be evaluated. */
#include <stdio.h>
#include <string.h>

#include "arachnid/arachnid.h"

#if ARACHNID_ENABLED != 0
#error "test_log_disabled.c must be compiled with the default ARACHNID_ENABLED=0"
#endif

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s [%s:%d]\n", (msg), __FILE__, __LINE__);         \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

static volatile uint32_t g_evaluations = 0u;

uint32_t bump(void) {
  g_evaluations++;
  return 0x1234u;
}

int main(void) {
  arachnid_ring_t ring;
  arachnid_record_t rec;
  unsigned char before[sizeof ring];
  unsigned char after[sizeof ring];

  arachnid_ring_init(&ring);
  memcpy(before, &ring, sizeof ring);

  ARACHNID_LOG(&ring, (uint16_t)bump(), 1u, 0x10u, bump(), bump());
  ARACHNID_LOG(&ring, 0u, 0u, 0u, 0u, 0u);

  memcpy(after, &ring, sizeof ring);
  CHECK(memcmp(before, after, sizeof ring) == 0,
        "disabled: ring bytes and atomics are unchanged");
  CHECK(g_evaluations == 0u, "disabled: no argument is evaluated");
  CHECK(arachnid_ring_drain(&ring, &rec) == 0,
        "disabled: no record was written");
  CHECK(arachnid_ring_drops(&ring) == 0u, "disabled: no drops were counted");

  if (g_failures != 0) {
    printf("FAILURES: %d (gate disabled-macro)\n", g_failures);
    return 1;
  }
  printf("OK disabled-macro\n");
  return 0;
}
