/* nt_spring.c — closed-form damped harmonic oscillator, integer only.
 * See nt_spring.h for the public contract and nautilus/README.md for the
 * bounded error of the private sqrt / exp / sincos approximations.
 */
#include <stddef.h>

#include "nautilus/nt_spring.h"

#define NT_Q16 65536LL
#define NT_TAU_Q32 26986075409LL      /* round(2*pi*2^32) */
#define NT_HALF_PI_Q32 6746518852LL   /* floor(TAU_Q32/4) */
#define NT_LN2_Q16 45426LL            /* round(ln 2 * 65536) */
#define NT_INV_LN2_Q16 94548LL        /* round(65536 / ln 2) */
#define NT_NEAR_CRITICAL 64LL         /* Q16 of (1-zeta^2) or (zeta^2-1) */

/* Integer sqrt of a Q16 number: floor(sqrt(a_q16) * 65536). The restoring
 * loop is bit-exact for a 48-bit radicand and cannot overflow. */
static int64_t q16_sqrt(int64_t a_q16) {
  uint64_t remainder;
  uint64_t root = 0U;
  uint64_t bit = 1ULL << 62;

  if (a_q16 <= 0) return 0;
  remainder = (uint64_t)a_q16 << 16;
  while (bit > remainder) bit >>= 2;
  while (bit != 0U) {
    if (remainder >= root + bit) {
      remainder -= root + bit;
      root = (root >> 1) | bit;
    } else {
      root >>= 1;
    }
    bit >>= 2;
  }
  return (int64_t)root;
}

/* exp(-z), z>=0 in Q16 radians, returned in Q16. Split on base 2 so the
 * integer part is an exact shift and only a [0,1) binary exponent needs a
 * series: e^-y with y<=ln2. Ten terms bound the truncation below one Q16
 * count; the result is clamped to [0, 65536]. */
static int64_t q16_exp_neg(int64_t z_q16) {
  int64_t exponent_q16, exponent, frac, y, term, sum;
  int k;

  if (z_q16 <= 0) return NT_Q16;
  if (z_q16 >= (20LL << 16)) return 0;
  exponent_q16 = (z_q16 * NT_INV_LN2_Q16) >> 16;
  exponent = exponent_q16 >> 16;
  frac = exponent_q16 & 0xFFFFLL;
  if (exponent >= 16) return 0;

  y = (frac * NT_LN2_Q16) >> 16;
  sum = NT_Q16;
  term = NT_Q16;
  for (k = 1; k <= 10; k++) {
    term = -((term * y) >> 16) / k;
    sum += term;
  }
  if (exponent > 0) sum >>= exponent;
  if (sum < 0) sum = 0;
  if (sum > NT_Q16) sum = NT_Q16;
  return sum;
}

/* sin(x) for x in [0, pi/2] Q16, coefficients in Q32. The series ends at
 * x^13/13!, whose remainder is far below one Q16 count on that interval. */
static int64_t q16_sin_small(int64_t x_q16) {
  static const int64_t coeff[] = {
    715827883LL, 35791394LL, 852176LL, 11836LL, 108LL, 1LL
  };
  int64_t x2 = (x_q16 * x_q16) >> 16;
  int64_t power = x_q16;
  int64_t sum = x_q16;
  size_t i;

  for (i = 0; i < sizeof(coeff) / sizeof(coeff[0]); i++) {
    power = (power * x2) >> 16;
    if ((i & 1U) == 0U) sum -= (power * coeff[i]) >> 32;
    else sum += (power * coeff[i]) >> 32;
  }
  return sum;
}

/* cos(x) for x in [0, pi/2] Q16, ending at x^12/12!. */
static int64_t q16_cos_small(int64_t x_q16) {
  static const int64_t coeff[] = {
    2147483648LL, 178956971LL, 5965232LL, 106522LL, 1184LL, 9LL
  };
  int64_t x2 = (x_q16 * x_q16) >> 16;
  int64_t power = NT_Q16;
  int64_t sum = NT_Q16;
  size_t i;

  for (i = 0; i < sizeof(coeff) / sizeof(coeff[0]); i++) {
    power = (power * x2) >> 16;
    if ((i & 1U) == 0U) sum -= (power * coeff[i]) >> 32;
    else sum += (power * coeff[i]) >> 32;
  }
  return sum;
}

/* sin/cos of an arbitrary Q32 angle. The modulo is taken in Q32 so a long
 * duration cannot accumulate the rounding error of a Q16 2*pi constant. */
static void q16_sincos(int64_t theta_q32, int64_t *sine, int64_t *cosine) {
  int64_t z = theta_q32 % NT_TAU_Q32;
  int quadrant;
  int64_t rem, x, s, c;

  if (z < 0) z += NT_TAU_Q32;
  quadrant = (int)(z / NT_HALF_PI_Q32);
  if (quadrant > 3) quadrant = 3;
  rem = z - (int64_t)quadrant * NT_HALF_PI_Q32;
  x = rem >> 16;
  s = q16_sin_small(x);
  c = q16_cos_small(x);

  switch (quadrant) {
  case 0: *sine = s;       *cosine = c;       break;
  case 1: *sine = c;       *cosine = -s;      break;
  case 2: *sine = -s;      *cosine = -c;      break;
  default: *sine = -c;     *cosine = s;       break;
  }
}

/* A Q16 amplitude divided by a Q32 rate is itself Q16: (n/2^16)/(d/2^32)*2^16
 * = n*2^32/d. 64-bit intermediate, bounded by the caller's value range. */
static int64_t q32_div(int64_t numerator_q16, int64_t denominator_q32) {
  if (denominator_q32 == 0) return 0;
  return (numerator_q16 << 32) / denominator_q32;
}

static void configure(nt_spring_t *s, int32_t from_q16, int32_t to_q16,
                      int32_t velocity_q16, uint16_t duration,
                      int32_t bounce_q16) {
  int64_t zeta, omega, sigma;
  int64_t x0 = (int64_t)from_q16 - (int64_t)to_q16;
  int64_t v0 = (int64_t)velocity_q16;

  /* Clamping is a domain guard, not a feel change: b outside [-0.75, 1]
   * would give zeta outside [0, 4] and unbounded coefficients. */
  if (bounce_q16 > 65536) bounce_q16 = 65536;
  if (bounce_q16 < -49152) bounce_q16 = -49152;

  if (bounce_q16 >= 0) {
    zeta = 65536LL - (int64_t)bounce_q16; /* zeta = 1 - b */
  } else {
    /* zeta = 1/(1+b), rounded to nearest Q16 count. */
    zeta = ((NT_Q16 * NT_Q16) + (int64_t)(65536 + bounce_q16) / 2) /
           (int64_t)(65536 + bounce_q16);
  }

  /* omega = 2*pi/T in Q32: a 65535-tick spring still has ~411k sub-counts
   * of frequency resolution, which Q16 alone would throw away. */
  omega = (NT_TAU_Q32 + (int64_t)duration / 2) / (int64_t)duration;
  sigma = (zeta * omega) >> 16;
  s->x0_q16 = x0;
  s->v0_q16 = v0;
  s->to_q16 = to_q16;
  s->bounce_q16 = bounce_q16;
  s->duration = duration;
  s->elapsed = 0U;
  s->active = 1U;

  if (zeta < NT_Q16) {
    /* Underdamped: x(t)=e^-sigma t [x0 cos(w_d t) + B sin(w_d t)],
     * B=(v0+sigma*x0)/w_d. Near zeta=1 the sine amplitude diverges, so the
     * critical solution is the well-conditioned limit and is used instead. */
    int64_t one_minus = NT_Q16 - ((zeta * zeta) >> 16);
    int64_t wd = (omega * q16_sqrt(one_minus)) >> 16;
    /* The limit is on zeta's distance from 1, NOT on an absolute wd: a very
     * long spring legitimately has a tiny wd and must still oscillate. */
    if (one_minus <= NT_NEAR_CRITICAL || wd <= 0) {
      s->branch = (uint8_t)NT_SPRING_CRITICAL;
      s->a_q16 = x0;
      s->b_q16 = v0 + ((omega * x0) >> 32);
      s->decay_q32 = omega;
      s->rate_q32 = 0;
      return;
    }
    s->branch = (uint8_t)NT_SPRING_UNDERDAMPED;
    s->a_q16 = x0;
    s->b_q16 = q32_div(v0 + ((sigma * x0) >> 32), wd);
    s->decay_q32 = sigma;
    s->rate_q32 = wd;
    return;
  }

  if (zeta == NT_Q16) {
    s->branch = (uint8_t)NT_SPRING_CRITICAL;
    s->a_q16 = x0;
    s->b_q16 = v0 + ((omega * x0) >> 32);
    s->decay_q32 = omega;
    s->rate_q32 = 0;
    return;
  }

  {
    /* Overdamped: roots r1,r2 = -sigma +- omega*sqrt(zeta^2-1), both < 0.
     * A and B follow from x(0)=x0 and v(0)=v0. Near zeta=1 the two roots
     * merge, so the critical limit is used rather than dividing by ~0. */
    int64_t excess = ((zeta * zeta) >> 16) - NT_Q16;
    int64_t d = (omega * q16_sqrt(excess)) >> 16;
    int64_t r1, r2, amplitude;

    if (excess <= NT_NEAR_CRITICAL || d <= 0) {
      s->branch = (uint8_t)NT_SPRING_CRITICAL;
      s->a_q16 = x0;
      s->b_q16 = v0 + ((omega * x0) >> 32);
      s->decay_q32 = omega;
      s->rate_q32 = 0;
      return;
    }
    r1 = -sigma + d;
    r2 = -sigma - d;
    amplitude = q32_div(v0 - ((r2 * x0) >> 32), r1 - r2);
    s->branch = (uint8_t)NT_SPRING_OVERDAMPED;
    s->a_q16 = amplitude;
    s->b_q16 = x0 - amplitude;
    s->decay_q32 = r1;
    s->rate_q32 = r2;
  }
}

void nt_spring_init(nt_spring_t *s) {
  if (s == 0) return;
  s->value_q16 = 0;
  s->velocity_q16 = 0;
  s->to_q16 = 0;
  s->bounce_q16 = 0;
  s->elapsed = 0U;
  s->duration = 0U;
  s->branch = (uint8_t)NT_SPRING_CRITICAL;
  s->active = 0U;
  s->x0_q16 = 0;
  s->v0_q16 = 0;
  s->a_q16 = 0;
  s->b_q16 = 0;
  s->decay_q32 = 0;
  s->rate_q32 = 0;
}

int nt_spring_to(nt_spring_t *s, int32_t from_q16, int32_t to_q16,
                 int32_t velocity_q16, uint16_t duration_ticks,
                 int32_t bounce_q16) {
  if (s == 0 || duration_ticks == 0U) return -1;
  configure(s, from_q16, to_q16, velocity_q16, duration_ticks, bounce_q16);
  s->value_q16 = nt_spring_sample(s, 0U);
  s->velocity_q16 = nt_spring_velocity(s, 0U);
  return 0;
}

int nt_spring_retarget(nt_spring_t *s, int32_t to_q16,
                       uint16_t duration_ticks, int32_t bounce_q16) {
  int32_t value, velocity;

  if (s == 0 || duration_ticks == 0U) return -1;
  value = s->value_q16;
  velocity = s->velocity_q16;
  return nt_spring_to(s, value, to_q16, velocity, duration_ticks, bounce_q16);
}

int32_t nt_spring_sample(const nt_spring_t *s, uint16_t elapsed) {
  int64_t displacement, e;

  if (s == 0) return 0;
  if (s->duration == 0U || elapsed >= s->duration) return s->to_q16;
  if (elapsed == 0U) return (int32_t)(s->to_q16 + s->x0_q16);

  if (s->branch == (uint8_t)NT_SPRING_UNDERDAMPED) {
    int64_t sine, cosine;
    q16_sincos(s->rate_q32 * (int64_t)elapsed, &sine, &cosine);
    /* sigma is stored positive; the overdamped roots r1/r2 below are negative. */
    e = q16_exp_neg((s->decay_q32 * (int64_t)elapsed) >> 16);
    displacement = (((s->a_q16 * cosine + s->b_q16 * sine) >> 16) * e) >> 16;
  } else if (s->branch == (uint8_t)NT_SPRING_OVERDAMPED) {
    int64_t e1 = q16_exp_neg((-(s->decay_q32) * (int64_t)elapsed) >> 16);
    int64_t e2 = q16_exp_neg((-(s->rate_q32) * (int64_t)elapsed) >> 16);
    displacement = ((s->a_q16 * e1) >> 16) + ((s->b_q16 * e2) >> 16);
  } else {
    int64_t ramp = s->x0_q16 + s->b_q16 * (int64_t)elapsed;
    e = q16_exp_neg((s->decay_q32 * (int64_t)elapsed) >> 16);
    displacement = (ramp * e) >> 16;
  }
  return (int32_t)((int64_t)s->to_q16 + displacement);
}

int32_t nt_spring_velocity(const nt_spring_t *s, uint16_t elapsed) {
  int64_t speed, e;

  if (s == 0) return 0;
  if (s->duration == 0U || elapsed >= s->duration) return 0;
  if (elapsed == 0U) return (int32_t)s->v0_q16; /* exact continuity */

  if (s->branch == (uint8_t)NT_SPRING_UNDERDAMPED) {
    int64_t sine, cosine;
    int64_t sin_coefficient;
    q16_sincos(s->rate_q32 * (int64_t)elapsed, &sine, &cosine);
    e = q16_exp_neg((s->decay_q32 * (int64_t)elapsed) >> 16);
    /* v(t)=e^-sigma t [v0 cos(w_d t) - (sigma*B + x0*w_d) sin(w_d t)] */
    sin_coefficient = ((s->decay_q32 * s->b_q16 +
                        s->x0_q16 * s->rate_q32) >> 32);
    speed = (((s->v0_q16 * cosine) >> 16) -
             ((sin_coefficient * sine) >> 16));
    speed = (speed * e) >> 16;
  } else if (s->branch == (uint8_t)NT_SPRING_OVERDAMPED) {
    int64_t e1 = q16_exp_neg((-(s->decay_q32) * (int64_t)elapsed) >> 16);
    int64_t e2 = q16_exp_neg((-(s->rate_q32) * (int64_t)elapsed) >> 16);
    /* Fold each Q32 rate to Q16/tick before multiplying by the Q16 decay,
     * so a very short, very fast spring cannot overflow the intermediate. */
    speed = ((((s->decay_q32 * s->a_q16) >> 32) * e1) >> 16) +
            ((((s->rate_q32 * s->b_q16) >> 32) * e2) >> 16);
  } else {
    int64_t ramp = s->x0_q16 + s->b_q16 * (int64_t)elapsed;
    e = q16_exp_neg((s->decay_q32 * (int64_t)elapsed) >> 16);
    speed = ((s->b_q16 - ((s->decay_q32 * ramp) >> 32)) * e) >> 16;
  }
  return (int32_t)speed;
}

void nt_spring_tick(nt_spring_t *s) {
  if (s == 0 || s->active == 0U) return;
  if (s->elapsed < s->duration) s->elapsed++;
  if (s->elapsed >= s->duration) {
    s->value_q16 = s->to_q16;
    s->velocity_q16 = 0;
    s->active = 0U;
    return;
  }
  s->value_q16 = nt_spring_sample(s, s->elapsed);
  s->velocity_q16 = nt_spring_velocity(s, s->elapsed);
}

int nt_spring_settled(const nt_spring_t *s) {
  if (s == 0 || s->active == 0U || s->duration == 0U) return 1;
  return s->elapsed >= s->duration ? 1 : 0;
}

int nt_spring_cancel(nt_spring_t *s) {
  if (s == 0) return -1;
  s->active = 0U;
  return 0;
}

uint8_t nt_spring_branch(const nt_spring_t *s) {
  return (s == 0) ? (uint8_t)NT_SPRING_CRITICAL : s->branch;
}
