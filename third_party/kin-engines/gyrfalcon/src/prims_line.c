/* prims_line.c — integer Bresenham segment (op line).
 *
 * Ported verbatim from the retired 1-bit `line.c` (battle-tested; the
 * tie-break is the adopted one): the doubled-error term decides x first, so a
 * perfect diagonal steps both axes on the same iteration and a slope-of-one
 * segment is a clean stair. Integer only, no float, no libm (D2).
 *
 * The only change from the mono body is the `int64_t` difference/error term:
 * mono computed `|x1 - x0|` in `int`, which is signed-overflow UB for an
 * extreme endpoint pair (audit §5.3). Widen, do not clamp — every in-range
 * pixel sequence is bit-identical, and an endpoint pair that spans the whole
 * int range still walks per pixel (callers keep geometry in panel range).
 */
#include "gyrfalcon_color.h"

#include "gyrfalcon_internal.h"

static int64_t c_abs64(int64_t v) { return v < 0 ? -v : v; }

void c_line(lk_ccanvas *c, int x0, int y0, int x1, int y1, lk_cpaint p) {
  int64_t dx, dy, err;
  int sx, sy;
  if (c == 0)
    return;
  c_op_begin(c);
  /* TEXEL resolves only through c_blit. */
  if (p.kind == LK_CTEXEL)
    return;

  dx = c_abs64((int64_t)x1 - (int64_t)x0);
  dy = -c_abs64((int64_t)y1 - (int64_t)y0);
  sx = x0 < x1 ? 1 : -1;
  sy = y0 < y1 ? 1 : -1;
  err = dx + dy;

  for (;;) {
    c_plot(c, x0, y0, c_paint_at(p, x0, y0));
    if (x0 == x1 && y0 == y1)
      break;
    {
      int64_t e2 = 2 * err; /* Bresenham's doubled-error decision term */
      if (e2 >= dy) {
        err += dy;
        x0 += sx;
      }
      if (e2 <= dx) {
        err += dx;
        y0 += sy;
      }
    }
  }
}
