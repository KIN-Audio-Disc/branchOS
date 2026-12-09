/* medallion.c — the one medallion component.
 *
 * This translation unit owns the whole cover/medallion path: binding and
 * clearing a cover, the RGB444 snapshot resample, the 1:1 row band, the hub
 * blit, the angle and circle predicates, the rotating snapshot blit (the
 * shared lk_radial_blit_medallion walk), and the centre composer with the rim,
 * disc and token reader it needs. The definitions moved here from draw.c,
 * layers.c and radial.c; their declarations, signatures and frame bytes did
 * not move. draw.c is now only the frame bracket.
 *
 * Integer-only, no heap, no float, no file-scope mutable state.
 */
#include "leafos_core.h"

#include "gyrfalcon_res.h" /* the caller-owned RGB444 LOD store */
#include "leafos_image.h" /* lk_image_at / lk_image_put: the class owns the
                             RGB222 expansion, the RGB444 store and the
                             destination-pixel quantise */
#include "leafos_pack.h" /* the mounted release's medallion takes precedence */
#include "leafos_sketch.h" /* the rim/disc/pip are sketch ops, flushed before
                              the immediate art is painted */
#include "../cd.h"      /* the scrub plate (PLAYING hold) */
#include "../radial.h"  /* LK_RADIAL_CX/CY and the shared walk's declaration */

/* ── Cover art: the 1:1 row band and the medallion snapshot ───────────────
 *
 * 240x240 RGB222 is 57,600 B and this core's arena headroom is the medallion
 * snapshot now, so a cover can NEVER be copied into core state. lk_core holds
 * a pointer and two ints; the bytes live in memory-mapped flash on the device
 * and in wasm linear memory in the emulator, and they are blitted in place.
 *
 * `c_image` already does the 1:1 pixel work (opaque, stride-aware, one c_plot
 * per source pixel). This unit owns the binding, the row band, the snapshot
 * resample and the rotating draw site. Where the 1:1 blit SITS in the frame —
 * and which screen's row allows it — is the screen path's business. */

void lk_cover_clear(lk_core *c) {
  if (c == 0)
    return;
  c->cover_src = 0;
  c->cover_stride = 0;
  c->cover_h = 0;
}

void lk_cover_bind(lk_core *c, const uint8_t *src, int stride, int h) {
  if (c == 0)
    return;
  if (src == 0) {
    /* NULL unbinds — the documented way to stop drawing a cover. */
    lk_cover_clear(c);
    return;
  }
  /* A stride narrower than one 240-pixel row cannot address it (c_image
   * rejects src_stride < w for the same reason); a negative row count is not
   * a cover. Both leave any existing binding untouched: a rejection must not
   * bind, and it must not silently unbind either. */
  if (stride < LK_COLOR_W)
    return;
  if (h < 0)
    return;
  c->cover_src = src;
  c->cover_stride = stride;
  c->cover_h = h;
  /* The snapshot is refreshed on every accepted bind, so the rotating draw
   * below never reads the full-size source — and a host that mutates the
   * source bytes after binding sees nothing move until it rebinds. */
  lk_cover_resample(c);
}

/* ── The medallion snapshot: area-average + dither at bind time ──────────
 *
 * The bound source (cover_stride bytes per RGB222 row, cover_h rows) is
 * AREA-AVERAGED (box filter, integer) down to the medallion's own 2r
 * resolution and stored UNDITHERED at RGB444 — two bytes per texel, four bits
 * per channel. Per destination texel (u, v):
 *
 *   x0 = u * w / D, x1 = (u+1) * w / D      (floor, D = LK_MEDALLION_D)
 *   y0 = v * h / D, y1 = (v+1) * h / D
 *
 * the box [x0,x1) x [y0,y1) is averaged in EXPANDED RGB888 (each source byte
 * through lk_rgba_from222, i.e. channel * 85) with rounding half up
 * ((sum + n/2) / n), and that average is stored here, at the snapshot's own
 * coordinates, through lk_image_put's RGB444 nearest store ((ch + 8) / 17 —
 * the exact inverse of the nibble * 17 expansion lk_image_at performs).
 *
 * NO QUANTISE HAPPENS HERE, and that is the point. The ordered dither is a
 * PANEL decision, and a snapshot texel does not know which panel pixel it will
 * land on: the medallion rotates, so one texel visits many cells over a turn.
 * The rotating walk quantises at the DESTINATION pixel after the inverse
 * rotation — the rule tile blits and lk_image_draw have always followed. One
 * snapshot, one quantiser, moved. RGB444 keeps four bits per channel instead
 * of rounding to RGB222 before the dither ever sees it.
 *
 * Degenerate bindings draw nothing and leave the snapshot untouched: a NULL
 * core, no source, a stride that cannot address a row, a non-positive row
 * count, or a source narrower/taller than nothing — the guards mirror
 * lk_cover_bind's, because this runs on its behalf. A zero row count is a
 * legal empty cover here (bind accepts h == 0): it simply writes no texels.
 * Integer-only, no allocation; the only state is the snapshot itself. */
void lk_cover_resample(lk_core *c) {
  uint8_t *dst;
  lk_image_mut snap;
  int64_t w, h;
  int u, v;
  lk_image cover;
  if (c == 0 || c->cover_src == 0)
    return;
  if (c->cover_stride < LK_COLOR_W || c->cover_h < 0)
    return;
  dst = lk_med_small(c);
  if (dst == 0)
    return;
  w = (int64_t)c->cover_stride;
  h = (int64_t)c->cover_h;
  /* The source is a bound RGB222 cover, i.e. a handle: the class expands the
   * packed byte (level * 85) and this loop only averages. A binding whose
   * stride or row count cannot be described by a handle draws nothing. */
  cover = lk_image_new(c->cover_src, (int)w, (int)h, LK_FMT_RGB222, 0);
  if (cover.px == 0)
    return;
  /* The snapshot is one tight RGB444 surface, so the store is the class's own
   * nearest-representable write: the inverse of the *17 expansion is defined
   * once (leafos_image.h lk_image_put), not a second time here. */
  snap = lk_image_mut_new(dst, LK_MEDALLION_D, LK_MEDALLION_D, LK_FMT_RGB444, 0);
  for (v = 0; v < LK_MEDALLION_D; v++) {
    const int64_t y0 = (int64_t)v * h / (int64_t)LK_MEDALLION_D;
    const int64_t y1 = (int64_t)(v + 1) * h / (int64_t)LK_MEDALLION_D;
    for (u = 0; u < LK_MEDALLION_D; u++) {
      const int64_t x0 = (int64_t)u * w / (int64_t)LK_MEDALLION_D;
      const int64_t x1 = (int64_t)(u + 1) * w / (int64_t)LK_MEDALLION_D;
      int64_t sr = 0, sg = 0, sb = 0;
      int64_t n = 0;
      int64_t y, x;
      lk_rgba col;
      for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
          const lk_rgba s = lk_image_at(cover, (int)x, (int)y);
          sr += (int64_t)s.r;
          sg += (int64_t)s.g;
          sb += (int64_t)s.b;
          n += 1;
        }
      }
      if (n <= 0)
        continue;
      col.r = (uint8_t)((sr + n / 2) / n);
      col.g = (uint8_t)((sg + n / 2) / n);
      col.b = (uint8_t)((sb + n / 2) / n);
      col.a = 255u;
      (void)lk_image_put(&snap, u, v, col);
    }
  }
}

/* ── The hub cover: the WHOLE cover, scaled into the hub circle ───────────
 *
 * THE MAPPING IS EXACT, INTEGER AND EDGE TO EDGE (nearest neighbour):
 *
 *   d  = 2r + 1                     destination square: [-r, +r] x [-r, +r]
 *   u  = dx + r                     destination column inside that square
 *   v  = dy + r                     destination row    inside that square
 *   sx = u * (cover_w - 1) / (d - 1)          floor, cover_w = LK_COLOR_W
 *   sy = v * (cover_h - 1) / (d - 1)          floor
 *
 * so u == 0 reads the cover's FIRST column and u == d-1 its LAST one (same for
 * rows): the entire source square is reachable inside the hub, which is the
 * property a crop lacks. No destination pixel can address outside the source:
 * u,v <= d-1 and (d-1) = 2r >= 2 for r >= 1 (r <= 0 is a refusal below), so
 * the quotient is bounded without a clamp. At r = 46 the 240-wide cover is
 * sampled every ~2.6 px for 93 destination pixels: a nearest sample, never a
 * blend, so the same state paints the same bytes on every build (no float, no
 * heap, no RNG, no libm, no rounding-mode dependence).
 *
 * The CIRCLE is the clip: only destination pixels with dx^2 + dy^2 <= r^2 are
 * painted, so the hub stays round and the ring's inner lattice pixel is never
 * touched. Each pixel goes through gyrfalcon's `c_point` — the same `c_plot`
 * path the 1:1 blit used through `c_image`: clip stack, round aperture, dirty
 * line mask and gfx_ops counter stay gyrfalcon's, never a second rasteriser.
 *
 * Returns the number of destination ROWS that painted at least one pixel. A
 * NULL core, no binding, a binding whose stride cannot address a row, a
 * non-positive row count, or r <= 0 draws nothing, reads nothing and marks no
 * line dirty. Integer-only, no allocation, no state outside lk_core. */
int lk_cover_blit_hub(lk_core *c, int cx, int cy, int r) {
  const int sw = LK_COLOR_W;
  const int64_t den = 2 * (int64_t)r; /* d - 1: the square's index span */
  const int64_t rr = (int64_t)r * (int64_t)r;
  int64_t dy0, dy1, dy;
  int rows = 0;

  if (c == 0 || c->cover_src == 0)
    return 0;
  if (c->cover_stride < LK_COLOR_W || c->cover_h <= 0 || r <= 0)
    return 0;

  /* Walk the destination square CLIPPED to the panel: a hub that is larger
   * than the panel (or hangs off it) paints only panel pixels, in int64. */
  dy0 = (int64_t)(-r) > -(int64_t)cy ? (int64_t)(-r) : -(int64_t)cy;
  dy1 = (int64_t)r < (int64_t)(LK_COLOR_H - 1 - cy)
            ? (int64_t)r
            : (int64_t)(LK_COLOR_H - 1 - cy);
  for (dy = dy0; dy <= dy1; dy++) {
    const int y = cy + (int)dy;
    const int64_t sy = (dy + (int64_t)r) * (int64_t)(c->cover_h - 1) / den;
    const uint8_t *row;
    int64_t dx0, dx1, dx;
    int painted = 0;

    row = c->cover_src + (size_t)sy * (size_t)c->cover_stride;
    dx0 = (int64_t)(-r) > -(int64_t)cx ? (int64_t)(-r) : -(int64_t)cx;
    dx1 = (int64_t)r < (int64_t)(LK_COLOR_W - 1 - cx)
              ? (int64_t)r
              : (int64_t)(LK_COLOR_W - 1 - cx);
    for (dx = dx0; dx <= dx1; dx++) {
      const int64_t sx =
          (dx + (int64_t)r) * (int64_t)(sw - 1) / den;
      /* The circle is the hub's clip, in the destination's own coordinates,
       * so the band's radius and the cover's rim agree to the pixel. */
      if (dx * dx + dy * dy > rr)
        continue;
      c_point(&c->cc, cx + (int)dx, y,
              lk_rgba_from222(row[(size_t)sx], (uint8_t)255u));
      painted += 1;
    }
    if (painted > 0)
      rows += 1;
  }
  return rows;
}

/* ── The medallion: one radius, one clip, one rotation ───────────────────
 *
 * LK_MEDALLION_R is the only centre radius: the ring's inner edge, the PLAYING
 * hit-test boundary and the art circle are all this value. Everything painted
 * inside it goes through lk_medallion_inside — the one circle predicate — so
 * the clip is a single fact, not three agreeing circles. */

int32_t lk_medallion_angle(const lk_core *c) {
  uint32_t secs;
  if (c == 0)
    return 0;
  /* Whole seconds since boot, one LK_MEDALLION_STEP_BAM step each: the step
   * advances exactly every 60 ticks. Mod 64 keeps the product inside int32
   * (a full turn in 64 s, then it wraps — rotation, not accumulation). */
  secs = (c->tick / 60u) % 64u;
  return (int32_t)(secs * (uint32_t)LK_MEDALLION_STEP_BAM);
}

int lk_medallion_inside(int dx, int dy) {
  /* THE clip (leafos_core.h): the destination lattice rule, the same <= the
   * band predicates and c_disc use. */
  return dx * dx + dy * dy <= LK_MEDALLION_R * LK_MEDALLION_R;
}

void lk_medallion_rect(lk_core *c, int x, int y, int w, int h, lk_rgba px) {
  int yy, xx;
  if (c == 0 || w <= 0 || h <= 0)
    return;
  /* Freeform clipped surface: only medallion pixels reach c_point — outside
   * radius 88 is never painted, never dirtied, never counted. */
  for (yy = y; yy < y + h; yy++) {
    for (xx = x; xx < x + w; xx++) {
      if (!lk_medallion_inside(xx - LK_RADIAL_CX, yy - LK_RADIAL_CY))
        continue;
      c_point(&c->cc, xx, yy, px);
    }
  }
}

/* High ids cannot collide with font-atlas ids (font 1 and its fallbacks).
 * The snapshot is committed under this id, then reused: one committed LOD
 * cannot be redeclared, so the next bind evicts it deliberately. */
#define LK_MED_RES_ID 0xE000u

/* ── The rotated snapshot blit: ONE walk, TWO snapshots ──────────────────
 *
 * The inverse map is written ONCE, here, and both medallion painters hand it
 * the snapshot they own: lk_cover_blit_medallion below (the host-bound cover)
 * and pack.c lk_pack_draw_medallion (the mounted release). The angle is the
 * core's own lk_medallion_angle: one LK_MEDALLION_STEP_BAM step a second,
 * derived from the tick, never from a clock.
 *
 * THE ARITHMETIC IS FUSED ON PURPOSE. `(dx*cos + dy*sin + 32768) >> 16` is
 * load-bearing: lk_bam_sincos is twice the Q15 table (cos 0 is 65534, not
 * 65536), so a truncating shift would shrink every offset by a pixel and the
 * unrotated frame would not match the snapshot. The +32768 is the half-up
 * bias, the sum is int64 so no panel offset overflows, and the shift is 16
 * because both operands are Q16.16. Do NOT split it into lk_q16_mul calls:
 * the committed frame pins move if the rounding changes.
 *
 * The destination square is walked CLIPPED to the panel; the circle is the
 * clip (dx^2 + dy^2 <= r^2), so the ring's inner lattice pixel is never
 * touched; and every pixel goes through ONE c_point, so clip, aperture,
 * dirty-line mask and cost counter stay gyrfalcon's.
 *
 * THE MAP IS INVERSE, hence no holes: the destination offset is rotated
 * BACKWARD by the angle and read out of the snapshot. Rotation preserves the
 * norm, so (u, v) stay inside [0, 2r] up to one pixel of integer rounding at
 * the exact rim, and the clamp absorbs that without moving interior samples.
 *
 * THE SNAPSHOT IS UNDITHERED AT RGB444, AND THE DITHER HAPPENS HERE, AT THE
 * DESTINATION PIXEL (always ordered: dither 1 — the frame writer itself runs
 * dither 0 so ring and text are exact-level). (u, v) is ART space, so a Bayer
 * phase fixed there rotates with the disc; (cx + dx, y) is the panel's own
 * lattice, so quantising after the inverse rotation pins the phase to the
 * panel — the rule lk_image_draw (image.c) and the tile blit (pack.c) keep. */
/* ONE render decision for the two medallion engines. The sprite path owns
 * the inverse rotation and destination Bayer in the executor; the direct path
 * owns them in this loop. Both read the SAME angle and the SAME ordered-dither
 * choice from here, so a divergence is a renderer difference, not a decision
 * one. Angle 0 is a blit, not a centred disc walk, so the sprite gets 1. */
#define LK_MED_DITHER_ORDERED 1u

typedef struct {
  int32_t angle_bam;
  uint8_t sprite;
  uint16_t sprite_angle;
  uint8_t dither;
} medallion_plan_t;

static medallion_plan_t medallion_plan(const lk_core *c, int r) {
  medallion_plan_t p;
  int32_t ang;

  p.angle_bam = lk_medallion_angle(c);
  p.sprite = 0u;
  p.sprite_angle = 1u;
  p.dither = LK_MED_DITHER_ORDERED;
  ang = p.angle_bam;
  if (r == LK_MEDALLION_R && lk_sketch_res_for((lk_core *)(void *)c) != 0) {
    p.sprite = 1u;
    if (ang != 0)
      p.sprite_angle = (uint16_t)ang;
  }
  return p;
}

int lk_radial_blit_medallion(lk_core *c, const uint8_t *snap, int cx, int cy,
                             int r) {
  const int64_t rr = (int64_t)r * (int64_t)r;
  medallion_plan_t plan;
  lk_image tex;
  int dither;
  int32_t ang, sin_q16, cos_q16;
  int64_t dy0, dy1, dy;
  int rows = 0;

  if (c == 0 || snap == 0 || r <= 0)
    return 0;

  plan = medallion_plan(c, r);
  ang = plan.angle_bam;
  /* THE WIRE PATH, when a caller installed a store. The 176x176 snapshot is
   * registered as one RGB444 LOD on the CALLER's bytes — the 1,536 B arena
   * never sees a payload — and sprite 0xC9 owns the inverse rotation, the
   * +32768 fused round, the clamp, the disc and the destination Bayer. Angle
   * 0 is emitted as 1: both maps are the exact identity at this radius, but
   * the op's angle-0 box is a top-left blit, not the centred disc walk.
   * Off-size radii keep the direct loop below: the verb's disc is w/2.
   */
  if (plan.sprite != 0u) {
    gfx_res_store *res = lk_sketch_res_for(c);
    if (res != 0) {
      const uint16_t id = LK_MED_RES_ID;
      const uint16_t side = (uint16_t)(2 * r);
      const uint32_t bytes = (uint32_t)side * (uint32_t)side * 2u;
      int row;
      const char *why = 0;
      gfx_res_evict(res, id);
      if (gfx_res_declare(res, id, GFX_RES_KIND_IMAGE, 0, side, side,
                          GFX_RES_FMT_RGB444, bytes) == 0) {
        for (row = 0; row < (int)side; row++) {
          why = gfx_res_chunk(
              res, id, (uint32_t)((size_t)row * (size_t)side * 2u),
              snap + (size_t)row * (size_t)LK_MEDALLION_D * 2u,
              (uint16_t)((uint32_t)side * 2u));
          if (why != 0)
            break;
        }
        if (why == 0 && gfx_res_commit(res, id, 0u) == 0) {
          if (lk_sketch_sprite(c, id, (int16_t)cx, (int16_t)cy, side, side,
                               plan.sprite_angle, 0u, GFX_SPRITE_DITHER_ORDERED,
                               255u) == GFX_OP_OK) {
            int painted_rows = 0;
            int dy;
            for (dy = -r; dy <= r; dy++) {
              int y = cy + dy;
              if (y >= 0 && y < LK_COLOR_H)
                painted_rows += 1;
            }
            return painted_rows;
          }
        }
      }
    }
  }
  lk_bam_sincos(ang, &sin_q16, &cos_q16);
  /* The snapshot is one tight RGB444 surface (2 B/texel), so the class owns
   * the nibble * 17 expansion — exactly as it does for the pack's wire art. */
  tex = lk_image_new(snap, LK_MEDALLION_D, LK_MEDALLION_D, LK_FMT_RGB444, 0);
  if (tex.px == 0)
    return 0;
  /* Photographic art: always the ordered dither (dither 1). The frame writer
   * (draw.c lk_draw) quantizes with dither 0 so the ring and text snap to
   * exact levels; this medallion pre-quantizes here and the writer snaps the
   * exact levels through. */
  dither = plan.dither;

  dy0 = (int64_t)(-r) > -(int64_t)cy ? (int64_t)(-r) : -(int64_t)cy;
  dy1 = (int64_t)r < (int64_t)(LK_COLOR_H - 1 - cy)
            ? (int64_t)r
            : (int64_t)(LK_COLOR_H - 1 - cy);
  for (dy = dy0; dy <= dy1; dy++) {
    const int y = cy + (int)dy;
    int64_t dx0, dx1, dx;
    int painted = 0;

    dx0 = (int64_t)(-r) > -(int64_t)cx ? (int64_t)(-r) : -(int64_t)cx;
    dx1 = (int64_t)r < (int64_t)(LK_COLOR_W - 1 - cx)
              ? (int64_t)r
              : (int64_t)(LK_COLOR_W - 1 - cx);
    for (dx = dx0; dx <= dx1; dx++) {
      int64_t rx, ry, u, v;
      if (dx * dx + dy * dy > rr)
        continue;
      rx = (dx * (int64_t)cos_q16 + dy * (int64_t)sin_q16 + 32768) >> 16;
      ry = (-dx * (int64_t)sin_q16 + dy * (int64_t)cos_q16 + 32768) >> 16;
      u = rx + (int64_t)LK_MEDALLION_R;
      v = ry + (int64_t)LK_MEDALLION_R;
      if (u < 0)
        u = 0;
      else if (u > (int64_t)LK_MEDALLION_D - 1)
        u = (int64_t)LK_MEDALLION_D - 1;
      if (v < 0)
        v = 0;
      else if (v > (int64_t)LK_MEDALLION_D - 1)
        v = (int64_t)LK_MEDALLION_D - 1;
      /* Snapshot texel (u, v): expanded to 8-bit RGB444 levels by the class,
       * then quantised ONCE at the DESTINATION pixel — the panel coordinate —
       * so the Bayer phase is the panel's and never the art's. The value is an
       * exact quantiser level, so the frame writer keeps it byte for byte. */
      {
        const int x = cx + (int)dx;
        const lk_rgba t = lk_image_at(tex, (int)u, (int)v);
        const uint8_t q = lk_color_quant_px(t.r, t.g, t.b, x, y, dither);
        c_point(&c->cc, x, y, lk_rgba_from222(q, (uint8_t)255u));
      }
      painted += 1;
    }
    if (painted > 0)
      rows += 1;
  }
  return rows;
}

int lk_cover_blit_medallion(lk_core *c, int cx, int cy, int r) {
  if (c == 0 || c->cover_src == 0)
    return 0;
  if (c->cover_stride < LK_COLOR_W || c->cover_h <= 0 || r <= 0)
    return 0;
  /* The rotation itself is ONE walk (lk_radial_blit_medallion), also used by
   * the mounted pack's medallion. This verb owns only the cover's readiness:
   * the binding, its stride and its height are the cover path's facts. */
  return lk_radial_blit_medallion(c, lk_med_small(c), cx, cy, r);
}

int lk_cover_blit_rows(lk_core *c, int x, int y, int y0, int y1) {
  const uint8_t *src;
  int64_t r0, r1, d0, d1;
  size_t row0;
  int rows;

  if (c == 0 || c->cover_src == 0)
    return 0;
  /* An out-of-band binding (only reachable by writing the struct fields
   * directly, not through lk_cover_bind) draws nothing rather than trusting
   * a stride that cannot address a row. */
  if (c->cover_stride < LK_COLOR_W || c->cover_h <= 0)
    return 0;
  /* The origin must be ON the panel. A negative origin is a degenerate
   * placement the contract rejects instead of silently clipping against the
   * panel edge: partial visibility is expressed exactly by the row band. */
  if (x < 0 || y < 0)
    return 0;

  /* Source rows: the request, intersected with the bound row count. A
   * negative y0 would seek before the buffer, so the band starts at row 0;
   * a y1 past the cover is clipped (a taller source is legal). */
  r0 = y0 < 0 ? 0 : (int64_t)y0;
  r1 = y1 < 0 ? 0 : (int64_t)y1;
  if (r1 > (int64_t)c->cover_h)
    r1 = (int64_t)c->cover_h;

  /* Destination rows: source row r lands on panel row y + (r - y0). Keep
   * only the rows that land inside [0, LK_COLOR_H) — exactly where a
   * partially visible cover stops dirtying lines nobody sees. 64-bit so an
   * absurd origin cannot overflow the sum (and cannot wrap into range). */
  d0 = (int64_t)y + (r0 - (int64_t)y0);
  d1 = (int64_t)y + (r1 - (int64_t)y0);
  if (d0 < 0) {
    r0 -= d0;
    d0 = 0;
  }
  if (d1 > (int64_t)LK_COLOR_H) {
    r1 -= d1 - (int64_t)LK_COLOR_H;
    d1 = (int64_t)LK_COLOR_H;
  }
  if (r0 >= r1 || d0 >= d1)
    return 0;

  /* Horizontal: the cover is one full panel row wide. An origin that starts
   * past the right edge draws nothing (an origin inside the panel may still
   * run off the right edge — c_image clips that like any other draw). */
  if (x >= LK_COLOR_W)
    return 0;

  /* Seek with pointer arithmetic: no copy, no scan of the rows before r0. */
  row0 = (size_t)r0;
  if (row0 > (size_t)-1 / (size_t)c->cover_stride)
    return 0; /* the row offset is not representable in size_t: cannot address */
  src = c->cover_src + row0 * (size_t)c->cover_stride;

  rows = (int)(r1 - r0);
  /* d0 is inside [0, 240) by the intersection above, so the cast is exact. */
  c_image(&c->cc, x, (int)d0, LK_COLOR_W, rows, src, c->cover_stride);
  return rows;
}

/* ── The one centre composer ───────────────────────────────────────────────
 *
 * Every screen's centre goes through here instead of owning centre code: the
 * rotating cover by default, the CD plate while a rewind / fast-forward hold
 * is live on PLAYING, the dark disc + rim + pip unbound. Returns 1 when cover
 * art is showing, 0 otherwise. The scrub window is PLAYING-only; when it
 * expires the face returns to the cover on its own.
 *
 * THE MOUNTED CATALOG OWNS THE CENTRE FIRST (leafos_pack.h): a release's own
 * 176x176 medallion, snapshotted at the mount, rotated by the same 1 Hz step.
 * A release with no medallion falls THROUGH to the cover and then to the
 * placeholder disc: "this release has no art" is not a reason to draw a blank. */
static lk_rgba tok(const lk_core *c, int which, int alpha) {
  lk_rgba o;
  o.a = (uint8_t)alpha;
  if (which == LK_TOKEN_TEXT) {
    o.r = c->reg.tokens.fg_r;
    o.g = c->reg.tokens.fg_g;
    o.b = c->reg.tokens.fg_b;
  } else if (which == LK_TOKEN_SELECTION) {
    o.r = c->reg.tokens.ac_r;
    o.g = c->reg.tokens.ac_g;
    o.b = c->reg.tokens.ac_b;
  } else {
    o.r = c->reg.tokens.bg_r;
    o.g = c->reg.tokens.bg_g;
    o.b = c->reg.tokens.bg_b;
  }
  return o;
}

/* THE MEDALLION'S GROUND: THE RIM, AS ONE OP, DRAWN FIRST.
 *
 * disc(90) minus disc(88) — ~1,118 pixels in the old per-pixel walk — is now
 * ONE sketch op: `lk_fill` + `lk_circle` (pen_disc, 82) at LK_MEDALLION_R + 2,
 * the SELECTION token at the accent alpha, emitted BEFORE the art. The filled
 * disc's interior is covered by the art (clip dx^2 + dy^2 <= 88^2), so only
 * the annulus survives — the old ring's pixels, pixel for pixel.
 *
 * pen_disc is the FILL half: with no fill pen it draws NOTHING, and a stroked
 * circle cannot express this annulus (its spokes round to the nearest pixel).
 * The ink is `tok()`, the component's one palette reader: the rim cannot be
 * the one site that disagrees with a Look remap. */
static void medallion_rim(lk_core *c) {
  const lk_rgba sel = tok(c, LK_TOKEN_SELECTION, LEAFOS_STYLE_ACCENT_ALPHA);
  (void)lk_fill(c, sel);
  (void)lk_circle(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY,
                  (uint16_t)(LK_MEDALLION_R + 2));
  /* The art below is IMMEDIATE (c_point/c_disc in the engine), so the ground
   * has to become pixels before it: this flush is the z-order seam. */
  (void)lk_sketch_flush(c);
}

/* The placeholder's disc, one op: BASE at the ground alpha. Same rule as the
 * rim — `lk_fill` + `lk_circle` — and it covers the ground's interior, which
 * is what leaves the annulus in the rim's ink. */
static void medallion_disc(lk_core *c, int which, int alpha, uint16_t r) {
  (void)lk_fill(c, tok(c, which, alpha));
  (void)lk_circle(c, (int16_t)LK_RADIAL_CX, (int16_t)LK_RADIAL_CY, r);
}

int lk_medallion_draw(lk_core *c) {
  int scrub;
  if (c == 0)
    return 0;
  scrub = (c->screen == (uint8_t)LK_SCREEN_PLAYING) && lk_playing_scrub(c);
  /* The rim FIRST: it is the ground the art is painted onto (see above). */
  medallion_rim(c);
  if (scrub != 0) {
    /* The plate is radius 32; the hub between it and the rim is the wash, so
     * the BASE disc restores exactly what the ground disc covered. */
    medallion_disc(c, LK_TOKEN_BASE, LEAFOS_STYLE_GROUND_ALPHA,
                   (uint16_t)LK_MEDALLION_R);
    (void)lk_sketch_flush(c);
    lk_cd_draw(c);
    return 0;
  }
  if (lk_pack_draw_medallion(c, LK_RADIAL_CX, LK_RADIAL_CY,
                             (int)LK_MEDALLION_R) > 0) {
    return 1;
  }
  if (c->cover_src != 0 &&
      lk_cover_blit_medallion(c, LK_RADIAL_CX, LK_RADIAL_CY,
                              (int)LK_MEDALLION_R) > 0) {
    /* Default content: the playing cover, rotating one step a second. */
    return 1;
  }
  /* Unbound: the intentional placeholder — dark disc, rim, pip. Never
   * garbage, never an undithered copy. BASE, the same ink as the unselected
   * sectors — no blend. Both discs and the pip are one sketch op each; the
   * pen's disc is c_disc behind the pen, so the lattice rule is unchanged. */
  medallion_disc(c, LK_TOKEN_BASE, LEAFOS_STYLE_GROUND_ALPHA,
                 (uint16_t)LK_MEDALLION_R);
  medallion_disc(c, LK_TOKEN_TEXT, LEAFOS_STYLE_INK_ALPHA, 4u);
  (void)lk_sketch_flush(c);
  return 0;
}
