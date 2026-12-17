/* nt_motion.c — integer Q16 motion sampling. See nt_motion.h. */
#include "nautilus/nt_motion.h"

static int32_t ease_fraction(uint16_t elapsed, uint16_t duration, uint8_t curve) {
  int64_t t;
  if (duration == 0U || elapsed >= duration) return 65536;
  t = ((int64_t)elapsed << 16) / (int64_t)duration; /* Q16 in [0, 65536) */
  if (curve == (uint8_t)NT_MOTION_SMOOTH) {
    /* t*t*(3 - 2t) in Q16; the int64 intermediate cannot overflow. */
    int64_t q = 3 * 65536 - 2 * t;
    return (int32_t)((t * t * q) >> 32);
  }
  if (curve == (uint8_t)NT_MOTION_CUBIC_IN) {
    return (int32_t)((t * t * t) >> 32); /* t^3 */
  }
  if (curve == (uint8_t)NT_MOTION_CUBIC_OUT) {
    int64_t u = 65536 - t; /* 1 - t, in Q16 */
    return (int32_t)(65536 - ((u * u * u) >> 32));
  }
  if (curve == (uint8_t)NT_MOTION_CUBIC_IN_OUT) {
    if (t <= 32768) {
      return (int32_t)((4 * t * t * t) >> 32);
    }
    /* u = 2 - 2t in Q16 (65536 at the join, 0 at the end). The /2 of the
     * standard upper half is the >>33 here. */
    int64_t u = 131072 - 2 * t;
    return (int32_t)(65536 - ((u * u * u) >> 33));
  }
  return (int32_t)t; /* LINEAR and every unknown curve */
}

int32_t nt_motion_ease_q16(int32_t from_q16, int32_t to_q16,
                           uint16_t elapsed, uint16_t duration, uint8_t curve) {
  int32_t fraction = ease_fraction(elapsed, duration, curve);
  int64_t delta = (int64_t)to_q16 - (int64_t)from_q16;
  return (int32_t)((int64_t)from_q16 + ((delta * (int64_t)fraction) >> 16));
}

/* Shortest signed path on the 16-bit clock. The tie at exactly half a turn
 * resolves to -32768 (backwards), matching the fold in the header. */
static int32_t fold_bam16(uint16_t from_bam, uint16_t to_bam) {
  int32_t delta = (int32_t)to_bam - (int32_t)from_bam;
  if (delta > 32767) delta -= 65536;
  else if (delta < -32768) delta += 65536;
  return delta;
}

uint16_t nt_motion_ease_bam16(uint16_t from_bam, uint16_t to_bam,
                              uint16_t elapsed, uint16_t duration, uint8_t curve) {
  int32_t origin = (int32_t)from_bam;
  /* Unwrap first: the signed delta may carry the sample outside [0, 65535],
   * and the Q16 sampler handles a negative or over-range endpoint exactly. */
  return (uint16_t)nt_motion_ease_q16(origin, origin + fold_bam16(from_bam, to_bam),
                                      elapsed, duration, curve);
}

void nt_motion_init(nt_motion_t *m) {
  uint16_t i;
  if (m == 0) return;
  for (i = 0; i < NT_MOTION_SLOTS; i++) {
    m->from_q16[i] = 0;
    m->to_q16[i] = 0;
    m->value_q16[i] = 0;
    m->elapsed[i] = 0;
    m->duration[i] = 0;
    m->active[i] = 0;
    m->curve[i] = (uint8_t)NT_MOTION_LINEAR;
  }
}

int nt_motion_to(nt_motion_t *m, uint8_t id, int32_t to_q16,
                 uint16_t duration_ticks, uint8_t curve) {
  if (m == 0 || id >= (uint8_t)NT_MOTION_SLOTS || duration_ticks == 0U)
    return -1;
  m->from_q16[id] = m->value_q16[id]; /* retarget keeps the current value */
  m->to_q16[id] = to_q16;
  m->elapsed[id] = 0;
  m->duration[id] = duration_ticks;
  /* Registry storage keeps only named curves; an unknown id is LINEAR, the
   * same fallback the pure sampler uses. This is a filter, not a remap: 2..4
   * survive unchanged. */
  switch (curve) {
  case NT_MOTION_LINEAR:
  case NT_MOTION_SMOOTH:
  case NT_MOTION_CUBIC_IN:
  case NT_MOTION_CUBIC_OUT:
  case NT_MOTION_CUBIC_IN_OUT:
    m->curve[id] = (uint8_t)curve;
    break;
  default:
    m->curve[id] = (uint8_t)NT_MOTION_LINEAR;
    break;
  }
  m->active[id] = 1U;
  m->value_q16[id] = nt_motion_ease_q16(m->from_q16[id], m->to_q16[id],
                                        0U, duration_ticks, m->curve[id]);
  return 0;
}

void nt_motion_tick(nt_motion_t *m) {
  uint16_t i;
  if (m == 0) return;
  for (i = 0; i < NT_MOTION_SLOTS; i++) {
    if (m->active[i] == 0U) continue;
    if (m->elapsed[i] < m->duration[i]) m->elapsed[i]++;
    m->value_q16[i] = nt_motion_ease_q16(m->from_q16[i], m->to_q16[i],
                                         m->elapsed[i], m->duration[i],
                                         m->curve[i]);
    if (m->elapsed[i] >= m->duration[i]) m->active[i] = 0U;
  }
}

int32_t nt_motion_value(const nt_motion_t *m, uint8_t id) {
  if (m == 0 || id >= (uint8_t)NT_MOTION_SLOTS) return 0;
  return m->value_q16[id];
}

int nt_motion_settled(const nt_motion_t *m, uint8_t id) {
  if (m == 0 || id >= (uint8_t)NT_MOTION_SLOTS) return 1;
  return m->active[id] == 0U ? 1 : 0;
}

int nt_motion_cancel(nt_motion_t *m, uint8_t id) {
  if (m == 0 || id >= (uint8_t)NT_MOTION_SLOTS) return -1;
  m->active[id] = 0U;
  return 0;
}
