/* gate.h — the shared CHECK harness for gyrfalcon's per-property gates.
 *
 * `colour-goldens` (tests/test_color.c) is one ctest entry that renders every
 * scene and pins eleven hashes; a failure there says "something moved", not
 * which documented property broke. Each file in this directory is a separate
 * ctest entry for exactly that reason: its name is the claim it proves, and
 * its CHECK messages quote the claim (doc section, not line number, so the
 * message survives a doc edit).
 *
 * Hosted test code: stdio is allowed here and nowhere in src/. No gate uses
 * float, heap, RNG or clock — every assertion below is deterministic integer
 * arithmetic over the public API, so a failure is a property failure and never
 * a timing or ordering artefact.
 */
#ifndef GYRFALCON_TESTS_GATE_H
#define GYRFALCON_TESTS_GATE_H

#include <stdio.h>

static int g_gate_failures = 0;

/* Evaluate `cond`; on failure print the claim and the source location so a
 * red gate points at the property, not at a hash. */
#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s [%s:%d]\n", (msg), __FILE__, __LINE__);         \
      g_gate_failures++;                                                       \
    }                                                                          \
  } while (0)

/* Print the verdict and return the process exit code (0 = gate green). */
static int gate_finish(const char *gate_name) {
  if (g_gate_failures != 0) {
    printf("FAILURES: %d (gate %s)\n", g_gate_failures, gate_name);
    return 1;
  }
  printf("OK %s\n", gate_name);
  return 0;
}

#endif /* GYRFALCON_TESTS_GATE_H */
