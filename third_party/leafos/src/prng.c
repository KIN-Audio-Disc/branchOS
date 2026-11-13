/* prng.c — the core-owned PRNG (LEAFOS §3 D4).
 *
 * All randomness comes from here, seeded per core at init from fixed
 * constants (never the wall clock, never the libc generator). Identical
 * histories therefore draw identical dither / grain / wear. */
#include "leafos_core_registry.h"

uint32_t lk_prng_next(uint32_t *seed) {
  uint32_t x;
  if (seed == 0)
    return 0;
  x = *seed;
  if (x == 0)
    x = 0x9E3779B9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *seed = x;
  return x;
}
