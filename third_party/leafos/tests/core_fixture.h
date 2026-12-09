/* core_fixture.h - the fixtures the core test binaries share.
 *
 * Split out of test_core.c when it was divided by subject: two full core
 * arenas and the 240x240 cover-art source. The arenas are one struct so a
 * translation unit that uses only one of them still references the object
 * it lives in (no unused-variable warning under -Werror); the cover helpers
 * are static inline for the same reason.
 *
 * Header-only: each test binary is its own translation unit, so a per-TU
 * copy is the whole of the state.
 */
#ifndef LEAFOS_TESTS_CORE_FIXTURE_H
#define LEAFOS_TESTS_CORE_FIXTURE_H

#include <stdint.h>

#include "leafos_core.h"

/* Two full core arenas (struct + work + fb, see LK_CORE_ARENA_BYTES), plus
 * the cover-art sources:
 *
 * A 240x240 RGB222 cover is 57,600 B and the core's arena headroom is
 * ~13 KiB, so the cover NEVER enters core state: the core holds a pointer
 * and two ints and blits in place. Fixtures are file-scope so no 57 KB stack
 * frame exists under ASan. */
typedef struct {
  uint8_t arena1[LK_CORE_ARENA_BYTES];
  uint8_t arena2[LK_CORE_ARENA_BYTES];
  uint8_t cover[240 * 240];
  /* A guard-padded source for the fast-forward proof: the cover is bound at
   * +48000 (row 200), and the 200 rows BELOW it are poisoned under ASan. */
  uint8_t cover_pad[48000 + 240 * 240];
} core_fixture_blobs;

static core_fixture_blobs g_fixture;

#define g_arena1 g_fixture.arena1
#define g_arena2 g_fixture.arena2
#define g_cover g_fixture.cover
#define g_cover_pad g_fixture.cover_pad

/* A recognisable, position-dependent pattern; low 6 bits only (bits 7..6 are
 * reserved in the RGB222 source byte and ignored by c_image). */
static inline void cover_fill(void) {
  int x, y;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      unsigned r = ((unsigned)x >> 5) & 3u;
      unsigned g = ((unsigned)y >> 5) & 3u;
      unsigned b = (((unsigned)x >> 3) ^ ((unsigned)y >> 3)) & 3u;
      g_cover[y * 240 + x] = (uint8_t)((r << 4) | (g << 2) | b);
    }
  }
}

/* Expected packed byte for one blitted source byte - DERIVED, not copied from
 * a run: c_image expands each 2-bit channel with lk_rgba_from222
 * (channel * 85, i.e. one of {0, 85, 170, 255}) and composites it opaque;
 * every one of those is an EXACT quantiser level (v*3 % 255 == 0) and the
 * ordered-dither path snaps exact levels, so the packed frame byte equals the
 * source byte's low six bits wherever the round aperture admits the pixel. */
static inline uint8_t cover_expect(uint8_t src_byte) {
  return (uint8_t)(src_byte & 0x3Fu);
}

#endif /* LEAFOS_TESTS_CORE_FIXTURE_H */
