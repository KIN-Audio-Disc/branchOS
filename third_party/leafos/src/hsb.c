/* hsb.c — HSB -> bytes, bytes -> HSB, and the hue-aware lerp (leafos_hsb.h).
 *
 * THE PROJECTION is the standard six-sector one (the formula p5's
 * `_hsbaToRGBA` uses, from easyrgb.com): hue is scaled by 6, the whole part is
 * the sector and the f-part is the position inside it, three tints are built
 * once —
 *
 *   p = val * (1 - sat)              the "away from the hue" tint
 *   q = val * (1 - sat * f)          the tint at the sector's low end
 *   t = val * (1 - sat * (1 - f))    the tint at its high end
 *
 * — and each sector is a permutation of (val, that pair). Nothing here is a
 * chain of conditionals over channel bytes: the projection stays in Q16 and is
 * rounded ONCE AT THE FINAL BYTE. The tints themselves are built with Q16
 * multiplies, and `q` nests one inside another, so the interior is rounded more
 * than once — that is fine and is what the round-trip guarantee is measured
 * against, but it is not "rounded exactly once" and saying so was wrong.
 *
 * THE INVERSE reads the max channel for brightness, max-min for chroma, and
 * chroma/max for saturation; the hue is the max channel's sector plus the
 * relative position of the other two inside it. Grey (chroma 0) and black
 * (value 0) have no hue to report and both answer 0 — a stated choice, because
 * every hue describes grey and a caller must not have to guess which one this
 * returns.
 *
 * INTEGER ONLY (D2), no libm, no float, no table. The only operations are
 * multiplies, shifts by 16, divisions by a byte or by 6, and wraparound on the
 * hue axis — all exact on every target (D5). Every intermediate that can exceed
 * 32 bits (a Q16 product of two full-scale values is 2^32) is int64.
 *
 * CLAMP AND LERP ARE BORROWED, NOT REBUILT: saturation/brightness clamp with
 * `lk_clamp` and every interpolation goes through `lk_lerp_q16`, both from
 * leafos_math.h. There is one rounding direction in this tree, not two.
 */
#include "leafos_hsb.h"

#include "leafos_math.h"

/* Wrap a hue onto the half-open turn [0, LK_TURN). The axis is circular, so
 * this is a real answer and not a guard: 65536 is 0 and -10923 is 54613. C's %
 * truncates toward zero, hence the single correction for negatives. */
static int32_t wrap_turn(int32_t h) {
  h %= LK_TURN;
  if (h < 0)
    h += LK_TURN;
  return h;
}

/* a * b / 65536 for NON-NEGATIVE Q16 operands, rounded to nearest.
 *
 * The product is 2^32 at full scale, so the multiply is int64; the +32768 bias
 * before the shift is what makes "rounded once at the end" true for the tints
 * as well as for the byte. */
/* lk_q16_mul from leafos_math.h: the SAME idiom was hand-written in draw.c,
 * input.c, layers.c, radial.c and math.c — seven copies of one rounding rule.
 * This module uses the shared one. */
#define q16_mul(a, b) lk_q16_mul((a), (b))

/* Q16 [0, 65536] -> byte 0..255, rounded to nearest (65536 -> 255, not 256). */
static uint8_t q16_to_byte(int32_t v_q16) {
  int32_t v = lk_clamp(v_q16, 0, LK_TURN);
  return (uint8_t)(((int64_t)v * 255 + 32768) >> 16);
}

/* num / den rounded to nearest, for den > 0 and any sign of num. Symmetric
 * about zero: a hue the same distance below the sector base as another is
 * above it moves by the same amount, so the inverse does not bias one
 * direction of the circle. */
static int32_t div_round(int64_t num, int32_t den) {
  if (num >= 0)
    return (int32_t)((num + den / 2) / den);
  return (int32_t)(-((-num + den / 2) / den));
}

lk_rgba lk_hsb_to_rgba(int32_t h_q16, int32_t s_q16, int32_t b_q16, uint8_t a) {
  const int32_t hue = wrap_turn(h_q16);
  const int32_t sat = lk_clamp(s_q16, 0, LK_TURN);
  const int32_t val = lk_clamp(b_q16, 0, LK_TURN);
  /* hue * 6 is the six-sector projection: 0..393210, so the sector is its top
   * 16 bits and the fraction is its low 16 — the f of the easyrgb formula,
   * still in Q16. */
  const int32_t h6 = hue * 6;
  const int32_t sector = h6 >> 16;
  const int32_t frac = h6 & 0xFFFF;
  const int32_t p = q16_mul(val, LK_TURN - sat);
  const int32_t q = q16_mul(val, LK_TURN - q16_mul(sat, frac));
  const int32_t t = q16_mul(val, LK_TURN - q16_mul(sat, LK_TURN - frac));
  int32_t r;
  int32_t g;
  int32_t b;

  /* The six sectors are "which of r/g/b is full, and which way the other two
   * move": exactly the table the projection above is built for. */
  switch (sector) {
  case 0: /* 0/6 turn: red -> yellow, green rising */
    r = val;
    g = t;
    b = p;
    break;
  case 1: /* 1/6 turn: yellow -> green, red falling */
    r = q;
    g = val;
    b = p;
    break;
  case 2: /* 2/6 turn: green -> cyan, blue rising */
    r = p;
    g = val;
    b = t;
    break;
  case 3: /* 3/6 turn: cyan -> blue, green falling */
    r = p;
    g = q;
    b = val;
    break;
  case 4: /* 4/6 turn: blue -> magenta, red rising */
    r = t;
    g = p;
    b = val;
    break;
  default: /* 5/6 turn: magenta -> red, blue falling */
    r = val;
    g = p;
    b = q;
    break;
  }

  {
    lk_rgba out;
    out.r = q16_to_byte(r);
    out.g = q16_to_byte(g);
    out.b = q16_to_byte(b);
    out.a = a;
    return out;
  }
}

void lk_rgba_to_hsb(lk_rgba c, int32_t *h_q16, int32_t *s_q16, int32_t *b_q16) {
  const int32_t r = (int32_t)c.r;
  const int32_t g = (int32_t)c.g;
  const int32_t b = (int32_t)c.b;
  int32_t max = r > g ? r : g;
  int32_t min = r < g ? r : g;
  int32_t chroma;
  int32_t base;
  int32_t frac;
  int32_t h6_q16;

  if (b > max)
    max = b;
  if (b < min)
    min = b;
  chroma = max - min;

  /* Brightness is the max channel, rescaled onto the Q16 axis. */
  *b_q16 = div_round((int64_t)max * LK_TURN, 255);

  /* Black: no chroma to divide, no hue to name. Both documented zeros. */
  if (max == 0) {
    *h_q16 = 0;
    *s_q16 = 0;
    return;
  }
  *s_q16 = div_round((int64_t)chroma * LK_TURN, max);

  /* Grey: every hue describes it equally well, so the answer is 0. */
  if (chroma == 0) {
    *h_q16 = 0;
    return;
  }

  /* H, in Q16 sixths of a turn: the sector the max channel names, plus where
   * inside it the other two channels sit. |g-b| <= chroma when r is the max,
   * so the fraction is within one sector either side of the base — the wrap
   * below is the ONE correction a negative fraction needs (magenta's -1/6
   * becomes +5/6, not 0). */
  if (max == r) {
    base = 0;
    frac = div_round((int64_t)(g - b) * LK_TURN, chroma);
  } else if (max == g) {
    base = 2 * LK_TURN;
    frac = div_round((int64_t)(b - r) * LK_TURN, chroma);
  } else {
    base = 4 * LK_TURN;
    frac = div_round((int64_t)(r - g) * LK_TURN, chroma);
  }
  h6_q16 = base + frac;
  if (h6_q16 < 0)
    h6_q16 += 6 * LK_TURN;

  /* Six sixths of a turn is one turn. */
  *h_q16 = div_round((int64_t)h6_q16, 6);
}

lk_rgba lk_lerp_color_hsb(lk_rgba a, lk_rgba b, int32_t t_q16) {
  int32_t ha;
  int32_t sa;
  int32_t va;
  int32_t hb;
  int32_t sb;
  int32_t vb;
  int32_t dh;

  /* Endpoints answered directly, the lk_lerp_q16/lk_lerp_color contract: a
   * settled fade lands ON its target rather than one conversion-quantum beside
   * it. */
  if (t_q16 <= 0)
    return a;
  if (t_q16 >= LK_TURN)
    return b;

  lk_rgba_to_hsb(a, &ha, &sa, &va);
  lk_rgba_to_hsb(b, &hb, &sb, &vb);

  /* THE SHORT WAY AROUND THE CIRCLE — the reason this function exists. The
   * signed distance is in (-65536, 65536); anything past half a turn is the
   * long way and is corrected by one full turn, so 0 -> 64000 is a 1536-unit
   * step BACKWARDS through the turn rather than a 64000-unit march forwards
   * through teal and green. Exactly half a turn (32768) is left positive: it
   * travels clockwise, which is a stated answer. */
  dh = hb - ha;
  if (dh > LK_TURN / 2)
    dh -= LK_TURN;
  else if (dh < -(LK_TURN / 2))
    dh += LK_TURN;

  {
    const int32_t h = wrap_turn(lk_lerp_q16(ha, ha + dh, t_q16));
    const int32_t s = lk_lerp_q16(sa, sb, t_q16);
    const int32_t v = lk_lerp_q16(va, vb, t_q16);
    /* Alpha has no hue: it is one more linear channel, exactly as in
     * lk_lerp_color. lk_lerp_q16 clamps the weight, so it stays a byte. */
    const uint8_t alpha = (uint8_t)lk_lerp_q16((int32_t)a.a, (int32_t)b.a, t_q16);
    return lk_hsb_to_rgba(h, s, v, alpha);
  }
}

/* One sixth of a turn: the HSL ramp width. HSB uses the same wheel, so a hue
 * named in leafos_hsb.h names the same colour in both spaces. */
#define LK_HSL_SECTOR (LK_TURN / 6)

/* The standard HSL channel ramp, taking p (low) and q (high) and the channel's
 * OWN hue. A channel is high across the middle third of the turn and low for
 * the last sixth, with linear ramps at the two ends — that is what puts red,
 * yellow, green, cyan, blue and magenta on the HSB wheel's six angles. */
static int32_t hsl_channel(int32_t p, int32_t q, int32_t t_q16) {
  int32_t t = wrap_turn(t_q16);

  if (t < LK_HSL_SECTOR)
    return p + (int32_t)(((int64_t)(q - p) * t) / LK_HSL_SECTOR);
  if (t < LK_TURN / 2)
    return q;
  if (t < (2 * LK_TURN) / 3)
    return p + (int32_t)(((int64_t)(q - p) * ((2 * LK_TURN) / 3 - t)) /
                         LK_HSL_SECTOR);
  return p;
}

lk_rgba lk_hsl_to_rgba(int32_t h_q16, int32_t s_q16, int32_t l_q16, uint8_t a) {
  const int32_t hue = wrap_turn(h_q16);
  const int32_t sat = lk_clamp(s_q16, 0, LK_TURN);
  const int32_t light = lk_clamp(l_q16, 0, LK_TURN);
  /* Clamp q and p to the Q16 axis: at l = 65536 the unclamped formula would
   * ask for q > 65536 and a p below white, which would make white depend on
   * hue. The clamps are the standard HSL endpoint rule, not extra rounding. */
  const int32_t q = lk_clamp((light <= LK_TURN / 2)
                                 ? light + q16_mul(light, sat)
                                 : light + sat - q16_mul(LK_TURN - light, sat),
                             0, LK_TURN);
  const int32_t p = lk_clamp(2 * light - q, 0, LK_TURN);
  lk_rgba out;

  /* Red sees the hue a third of a turn ahead, green sees it as-is and blue a
   * third behind. Wrapping is the channel's, not a special case at the seam. */
  out.r = q16_to_byte(hsl_channel(p, q, hue + LK_TURN / 3));
  out.g = q16_to_byte(hsl_channel(p, q, hue));
  out.b = q16_to_byte(hsl_channel(p, q, hue + LK_TURN - LK_TURN / 3));
  out.a = a;
  return out;
}

/* 0..255 -> [0, 65536], rounded once so 255 is the full Q16 axis. Hue is the
 * 256-step p5 byte axis, one quarter of a degree per step after the widening. */
static int32_t byte_to_q16(uint8_t v) {
  return (int32_t)((((int64_t)v * LK_TURN) + 127) / 255);
}

lk_rgba lk_hsb_to_rgba_byte(uint8_t h, uint8_t s, uint8_t b, uint8_t a) {
  return lk_hsb_to_rgba((int32_t)h << 8, byte_to_q16(s), byte_to_q16(b), a);
}

lk_rgba lk_hsl_to_rgba_byte(uint8_t h, uint8_t s, uint8_t l, uint8_t a) {
  return lk_hsl_to_rgba((int32_t)h << 8, byte_to_q16(s), byte_to_q16(l), a);
}
