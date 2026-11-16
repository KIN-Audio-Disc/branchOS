/* test_navbar_dither.c — the navbar dither audit, as a gate.
 *
 * The owner report: BOTH selected and unselected slices show a Bayer
 * pattern. The mechanism, measured here instead of argued: sector ink
 * reaches the work buffer as a source-over blend over the black wash
 * (radial.c lk_radial_sector_ink at alpha 44 / spike at 96, and the
 * selected token verbatim at 80,140,255), none of which is an exact
 * RGB222 level (0/85/170/255), so c_quantize_frame with dither 1
 * (the radialpreview path) Bayer-checkers every slice. The fix: the
 * inks return the nearest exact level at alpha 255 — unselected
 * (0,0,85), spike (0,85,85), selected (85,170,255) for the default
 * token — which for a single composite is exactly what dither 0
 * already printed, so the band-fill frame is unchanged and dither 1
 * goes flat. (The HOME wedge composites repeatedly; those pixels
 * flatten to the single-composite byte and the 8 HOME scene hashes
 * move — re-baselining is outside this change.)
 *
 * This test paints the kestrel HOME band (lk_radial_band_fill with
 * lk_kestrel_rays, sel known) on a black wash, dumps the inks, the
 * work buffer and the dither-1 and dither-0 frames per bucket
 * (selected body, unselected body, spike), and asserts every bucket
 * is one exact work colour and one frame byte at both dither
 * settings. Integer only; the grid_ray re-spelling below is for
 * bucket classification only, never for painting.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_color.h" /* c_clear, c_dirty_reset, c_quantize_frame */
#include "kestrel/kestrel.h"
#include "leafos_core.h" /* lk_core, lk_init, LK_CORE_ARENA_BYTES */
#include "radial.h"      /* band fill, inks, kestrel rays/owner, predicates */
#include "views.h"       /* KESTREL_SECTOR_COUNT */

static int failures = 0;
#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      failures++;                                                              \
      printf("CHECK FAILED: ");                                                \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
    }                                                                          \
  } while (0)

static uint8_t arena[LK_CORE_ARENA_BYTES];
static uint8_t work[LK_COLOR_W * LK_COLOR_H * 3];
static uint8_t fb1[LK_COLOR_W * LK_COLOR_H];
static uint8_t fb0[LK_COLOR_W * LK_COLOR_H];
static uint8_t fbscratch[LK_COLOR_W * LK_COLOR_H];

static void grid_ray(const int32_t *bx, const int32_t *by, int32_t ex,
                     int32_t ey, int j, int n, int32_t *rx, int32_t *ry) {
  if (j <= 0 || j >= n) {
    *rx = ex;
    *ry = ey;
  } else {
    *rx = bx[j];
    *ry = by[j];
  }
}

static int is_exact(unsigned v) {
  return v == 0u || v == 85u || v == 170u || v == 255u;
}

struct bucket {
  int n;
  uint8_t work_set[8][3];
  int nwork;
  uint8_t fb1_set[16];
  int nfb1;
  uint8_t fb0_set[16];
  int nfb0;
  int nonexact_work;
};

static void add_work(struct bucket *b, const uint8_t *p) {
  int i;
  for (i = 0; i < b->nwork; i++)
    if (b->work_set[i][0] == p[0] && b->work_set[i][1] == p[1] &&
        b->work_set[i][2] == p[2])
      return;
  if (b->nwork < 8) {
    b->work_set[b->nwork][0] = p[0];
    b->work_set[b->nwork][1] = p[1];
    b->work_set[b->nwork][2] = p[2];
    b->nwork++;
  }
  if (!is_exact(p[0]) || !is_exact(p[1]) || !is_exact(p[2]))
    b->nonexact_work++;
}
static void add_fb(uint8_t *set, int *n, int cap, uint8_t v) {
  int i;
  for (i = 0; i < *n; i++)
    if (set[i] == v)
      return;
  if (*n < cap)
    set[(*n)++] = v;
}

static void dump_bucket(const char *name, const struct bucket *b) {
  int i;
  printf("NAVDITHER %s n=%d work_distinct=%d nonexact_work=%d fb1_distinct=%d "
         "fb0_distinct=%d work=",
         name, b->n, b->nwork, b->nonexact_work, b->nfb1, b->nfb0);
  for (i = 0; i < b->nwork; i++)
    printf("%s%u,%u,%u", i ? "|" : "", (unsigned)b->work_set[i][0],
           (unsigned)b->work_set[i][1], (unsigned)b->work_set[i][2]);
  printf(" fb1=");
  for (i = 0; i < b->nfb1; i++)
    printf("%s%u", i ? "|" : "", (unsigned)b->fb1_set[i]);
  printf(" fb0=");
  for (i = 0; i < b->nfb0; i++)
    printf("%s%u", i ? "|" : "", (unsigned)b->fb0_set[i]);
  printf("\n");
}

int main(void) {
  lk_core *c;
  lk_rgba sel_ink, unsel_ink, spike_ink;
  int32_t bx[6], by[6], ex = 0, ey = 0;
  const int n = (int)KESTREL_SECTOR_COUNT;
  const int sel = 0; /* HOME: back, the known selected sector */
  struct bucket bsel, bunsel, bspike;
  int dx, dy, painted;
  const int r_in2 = LK_RADIAL_RING_IN * LK_RADIAL_RING_IN;
  const int r_out2 = LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT;
  const int r_slice2 = LK_RADIAL_SLICE_IN * LK_RADIAL_SLICE_IN;

  memset(&bsel, 0, sizeof(bsel));
  memset(&bunsel, 0, sizeof(bunsel));
  memset(&bspike, 0, sizeof(bspike));
  memset(arena, 0, sizeof(arena));
  c = lk_init(arena, (size_t)LK_CORE_ARENA_BYTES, 0);
  if (c == 0) {
    printf("CHECK FAILED: lk_init\n");
    return 1;
  }
  c->home_sel = (uint8_t)sel;

  sel_ink = lk_radial_sector_ink(c, sel, sel, 255);
  unsel_ink = lk_radial_sector_ink(c, 1, sel, 255);
  spike_ink = lk_radial_spike_ink(c, 255);
  printf("NAVDITHER ink selected=%u,%u,%u a=%u unselected=%u,%u,%u a=%u "
         "spike=%u,%u,%u a=%u token=%u,%u,%u\n",
         (unsigned)sel_ink.r, (unsigned)sel_ink.g, (unsigned)sel_ink.b,
         (unsigned)sel_ink.a, (unsigned)unsel_ink.r, (unsigned)unsel_ink.g,
         (unsigned)unsel_ink.b, (unsigned)unsel_ink.a, (unsigned)spike_ink.r,
         (unsigned)spike_ink.g, (unsigned)spike_ink.b, (unsigned)spike_ink.a,
         (unsigned)c->reg.tokens.ac_r, (unsigned)c->reg.tokens.ac_g,
         (unsigned)c->reg.tokens.ac_b);
  printf("NAVDITHER blend selected=(%u*255+127)/255 unselected=(%u*44+127)/255 "
         "spike=(%u*96+127)/255 over wash 0,0,0\n",
         (unsigned)c->reg.tokens.ac_r, (unsigned)c->reg.tokens.ac_r,
         (unsigned)c->reg.tokens.ac_r);

  /* The composed HOME band on the wash, exactly as lk_home_draw washes. */
  lk_kestrel_rays(bx, by, &ex, &ey);
  c->cc.work = work;
  c->cc.fb = fbscratch; /* never alias fb1: quantize-0 would overwrite it */
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  painted = lk_radial_band_fill(c, bx, by, ex, ey, n, sel, -1, 255);
  printf("NAVDITHER band painted=%d sel=%d n=%d\n", painted, sel, n);

  c_quantize_frame(&c->cc, 1); /* radialpreview: Bayer 4x4 */
  memcpy(fb1, c->cc.fb, (size_t)LK_COLOR_W * LK_COLOR_H);
  c_quantize_frame(&c->cc, 0); /* shipped writer: exact snap */
  memcpy(fb0, c->cc.fb, (size_t)LK_COLOR_W * LK_COLOR_H);

  for (dy = -LK_RADIAL_RING_OUT; dy <= LK_RADIAL_RING_OUT; dy++) {
    for (dx = -LK_RADIAL_RING_OUT; dx <= LK_RADIAL_RING_OUT; dx++) {
      const int r2 = dx * dx + dy * dy;
      const int x = LK_RADIAL_CX + dx;
      const int y = LK_RADIAL_CY + dy;
      int k, spike, gap;
      int32_t rax, ray, rbx, rby;
      struct bucket *b;
      const uint8_t *p;
      if (r2 <= r_in2 || r2 > r_out2)
        continue;
      k = lk_kestrel_owner(dx, dy, bx, by, ex, ey);
      if (k < 0)
        continue;
      grid_ray(bx, by, ex, ey, k, n, &rax, &ray);
      grid_ray(bx, by, ex, ey, k + 1, n, &rbx, &rby);
      spike = lk_radial_in_spike(dx, dy, rax, ray) ||
              lk_radial_in_spike(dx, dy, rbx, rby);
      gap = lk_radial_in_gap(dx, dy, r2, rax, ray) ||
            lk_radial_in_gap(dx, dy, r2, rbx, rby);
      if (spike)
        b = &bspike;
      else if (r2 <= r_slice2 || gap)
        continue; /* wash: the gap and the slice annulus */
      else
        b = (k == sel) ? &bsel : &bunsel;
      p = work + ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
      b->n++;
      add_work(b, p);
      add_fb(b->fb1_set, &b->nfb1, 16, fb1[(size_t)y * LK_COLOR_W + x]);
      add_fb(b->fb0_set, &b->nfb0, 16, fb0[(size_t)y * LK_COLOR_W + x]);
    }
  }
  dump_bucket("selected", &bsel);
  dump_bucket("unselected", &bunsel);
  dump_bucket("spike", &bspike);

  CHECK(sel_ink.a == 255u && is_exact(sel_ink.r) && is_exact(sel_ink.g) &&
            is_exact(sel_ink.b),
        "selected ink must be one exact level at alpha 255, got %u,%u,%u a=%u",
        (unsigned)sel_ink.r, (unsigned)sel_ink.g, (unsigned)sel_ink.b,
        (unsigned)sel_ink.a);
  CHECK(unsel_ink.a == 255u && unsel_ink.r == 0u && unsel_ink.g == 0u &&
            unsel_ink.b == 85u,
        "unselected ink must be solid (0,0,85) a=255, got %u,%u,%u a=%u",
        (unsigned)unsel_ink.r, (unsigned)unsel_ink.g, (unsigned)unsel_ink.b,
        (unsigned)unsel_ink.a);
  CHECK(spike_ink.a == 255u && spike_ink.r == 0u && spike_ink.g == 85u &&
            spike_ink.b == 85u,
        "spike ink must be solid (0,85,85) a=255, got %u,%u,%u a=%u",
        (unsigned)spike_ink.r, (unsigned)spike_ink.g, (unsigned)spike_ink.b,
        (unsigned)spike_ink.a);
  CHECK(bsel.n > 0 && bsel.nwork == 1 && bsel.nonexact_work == 0 &&
            bsel.nfb1 == 1 && bsel.nfb0 == 1,
        "selected body must be flat-exact in work, dither-1 and dither-0 "
        "(n=%d work=%d fb1=%d fb0=%d)",
        bsel.n, bsel.nwork, bsel.nfb1, bsel.nfb0);
  CHECK(bunsel.n > 0 && bunsel.nwork == 1 && bunsel.nonexact_work == 0 &&
            bunsel.nfb1 == 1 && bunsel.nfb0 == 1,
        "unselected body must be flat-exact in work, dither-1 and dither-0 "
        "(n=%d work=%d fb1=%d fb0=%d)",
        bunsel.n, bunsel.nwork, bunsel.nfb1, bunsel.nfb0);
  CHECK(bspike.n > 0 && bspike.nwork == 1 && bspike.nonexact_work == 0 &&
            bspike.nfb1 == 1 && bspike.nfb0 == 1,
        "spike must be flat-exact in work, dither-1 and dither-0 "
        "(n=%d work=%d fb1=%d fb0=%d)",
        bspike.n, bspike.nwork, bspike.nfb1, bspike.nfb0);
  /* The shipped dither-0 bytes are the frame the old blend printed: the
   * snap must not move the picture. (0,0,85)->1, (0,85,85)->5,
   * (85,170,255)->27 in packed RGB222. */
  CHECK(bunsel.nfb0 == 1 && bunsel.fb0_set[0] == 1u,
        "unselected dither-0 byte must stay 1, got %d distinct",
        bunsel.nfb0);
  CHECK(bspike.nfb0 == 1 && bspike.fb0_set[0] == 5u,
        "spike dither-0 byte must stay 5, got %d distinct", bspike.nfb0);
  CHECK(bsel.nfb0 == 1 && bsel.fb0_set[0] == 27u,
        "selected dither-0 byte must stay 27, got %d distinct", bsel.nfb0);

  if (failures != 0) {
    printf("navbar-dither: FAIL (%d check(s))\n", failures);
    return 1;
  }
  printf("navbar-dither: OK (selected, unselected and spike are flat-exact "
         "at dither 1; dither-0 bytes unchanged)\n");
  return 0;
}
