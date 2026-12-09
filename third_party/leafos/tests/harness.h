/* harness.h — the one C test harness.
 *
 * Every C gate in tests/ used to carry its own copy of CHECK (26 files, with
 * drift: `msg` vs varargs, a local `failures` vs a global `g_failures`, and
 * four different failure line formats), its own case_name, its own fresh and
 * its own load_pack. This header is the single definition. A test includes it
 * and keeps only what is genuinely its own.
 *
 * Header-only and `static inline`: each test binary is one translation unit
 * (plus the shared scenes_expect.c), so a per-TU copy of the counter is the
 * whole of the state and two cores in one process still share nothing.
 *
 * No platform headers: stdio/string/stdint/stddef and the public core header.
 */
#ifndef LEAFOS_TESTS_HARNESS_H
#define LEAFOS_TESTS_HARNESS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"

/* THE failure counter. A test reads it for its exit code and its summary
 * line; nothing else counts a failure. */
static int lk_test_failures;

/* 0 prints every failure. A test that sets it to N prints the first N and
 * keeps counting the rest (test_text_stroke.c capped its output at 20). */
static int lk_test_print_limit;

/* 0 prints failures only. Two gates also printed a line for every PASSING
 * check (`ok: <message>`); they set this to 1 and keep that transcript. */
static int lk_test_print_ok;

/* CHECK(cond, fmt, ...) — the one assertion.
 *
 * On failure it counts into lk_test_failures and prints
 *   <file>:<line>: CHECK FAILED: <formatted message>
 * which is every earlier variant's information in one line: the callers that
 * printed only a message keep it, and the callers that printed file:line for
 * the message they passed keep that too.
 *
 * The message after `cond` IS a printf format. A caller whose message is a
 * variable, not a literal, passes "%s", msg so a '%' in the text stays text.
 */
#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      if (lk_test_print_limit == 0 || lk_test_failures < lk_test_print_limit) { \
        printf("%s:%d: CHECK FAILED: ", __FILE__, __LINE__);                   \
        printf(__VA_ARGS__);                                                   \
        printf("\n");                                                          \
      }                                                                        \
      lk_test_failures++;                                                      \
    } else if (lk_test_print_ok) {                                              \
      printf("ok: ");                                                          \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
    }                                                                          \
  } while (0)

/* One case name per line, so a red run names the claim that broke. */
static inline void case_name(const char *name) { printf("CASE %s\n", name); }

/* A core over `arena`: lk_init after scrubbing the arena with `fill`.
 *
 * `fill` is the byte the caller used to memset with (0xAA in the tests that
 * detect an unset field, 0 elsewhere), or -1 to leave the arena exactly as it
 * is. -1 is a real caller: test_text_raster's gate reuses its arenas across
 * cases and must not reset them.
 */
static inline lk_core *fresh(uint8_t *arena, size_t bytes, int fill) {
  if (fill >= 0)
    memset(arena, fill, bytes);
  return lk_init(arena, bytes, &LK_PROFILE_KIN_BASE);
}

/* Read the pinned fixture pack ONCE into buf (cap bytes); *len is both the
 * already-loaded guard and the length the caller later mounts.
 *
 * Returns 1 when bytes were read and 0 when they were not. That is every
 * caller's own convention: `n > 0 ? 1 : 0`, and the image gate's 1/0.
 *
 * expected  non-zero: CHECK the byte count (the callers that pinned the size).
 *           0: this caller asserts the size itself, later (test_pack_bind).
 * count_open_failure
 *           a failed fopen is counted as a failure, for the two callers that
 *           already did; the others only returned 0.
 */
static inline int load_pack(const char *path, uint8_t *buf, size_t cap,
                            uint32_t *len, size_t expected,
                            int count_open_failure) {
  FILE *f;
  size_t n;
  if (*len != 0u)
    return 1;
  f = fopen(path, "rb");
  if (f == 0) {
    printf("CHECK FAILED: cannot open the fixture pack %s\n", path);
    if (count_open_failure)
      lk_test_failures++;
    return 0;
  }
  n = fread(buf, 1, cap, f);
  fclose(f);
  if (n == 0u) {
    if (count_open_failure) {
      printf("CHECK FAILED: the fixture pack is empty\n");
      lk_test_failures++;
    }
    return 0;
  }
  if (expected != 0u)
    CHECK(n == expected, "the pinned fixture is the shipped image's size");
  *len = (uint32_t)n;
  return 1;
}

#endif /* LEAFOS_TESTS_HARNESS_H */
