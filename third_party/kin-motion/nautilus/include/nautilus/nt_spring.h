/* nt_spring.h — analytical, integer-only damped-spring sampler.
 *
 * This is the SwiftUI-style spring solved in closed form, NOT a fixed-step
 * Euler integrator. The caller owns one struct per spring; there is no heap,
 * no global, no clock and no floating point. `to` and `retarget` compute the
 * coefficients ONCE; `sample` evaluates the closed form at any tick t without
 * walking the ticks in between, so two consumers asking for t=17 and t=3 get
 * the same value the ticking consumer got at those ticks.
 *
 * MODEL (owner decision): m=1, k=(2*pi/T)^2. For bounce b>=0,
 * c=4*pi*(1-b)/T and zeta=1-b; for b<0, c=4*pi/(T*(1+b)) and zeta=1/(1+b).
 * b>0 is underdamped, b=0 critically damped, b<0 overdamped. Q16 bounce is
 * clamped to [-0.75, +1.00] so zeta stays in [0, 4] and every coefficient is
 * finite. Values and velocities are Q16; time is an integer tick count.
 *
 * A spring ends EXACTLY on its target with EXACTLY zero velocity at t=duration;
 * sample(t>=duration) is the target too. A retarget starts a new spring from
 * the CURRENT value and velocity, so an interrupted spring does not restart
 * from its old origin or throw away its momentum.
 *
 * The approximations, their bounded error and the reason they live here are
 * documented in nautilus/README.md; the public contract is integer-only and
 * bit-identical on every host.
 */
#ifndef NT_SPRING_H
#define NT_SPRING_H

#include <stdint.h>

/* Branch ids, returned by nt_spring_branch() and stored in `branch`. */
#define NT_SPRING_UNDERDAMPED 0U
#define NT_SPRING_CRITICAL    1U
#define NT_SPRING_OVERDAMPED  2U

typedef struct {
  /* Public readback, in Q16. `velocity_q16` is Q16 value-units PER TICK. */
  int32_t value_q16;
  int32_t velocity_q16;
  int32_t to_q16;
  int32_t bounce_q16;

  uint16_t elapsed;
  uint16_t duration;
  uint8_t branch;
  uint8_t active;

  /* Precomputed closed-form coefficients. Values are Q16; time rates are Q32
   * so a 65535-tick spring keeps sub-count precision. int64 keeps the
   * intermediates exact after fixed-point multiplication; no member is a
   * pointer or a fractional type. */
  int64_t x0_q16;     /* displacement at t=0, value - target */
  int64_t v0_q16;     /* velocity at t=0, Q16/tick */
  int64_t a_q16;      /* under: x0; critical: x0; over: fast amplitude */
  int64_t b_q16;      /* under: sine coefficient; critical: v0+w*x0; over: slow */
  int64_t decay_q32;  /* under: sigma; critical: omega0; over: r1 (Q32) */
  int64_t rate_q32;   /* under: omega_d; critical: unused; over: r2 (Q32) */
} nt_spring_t;

/* Zero every field. A zeroed spring is settled at value 0. */
void nt_spring_init(nt_spring_t *s);

/* Start a spring from an explicit value and velocity. Returns -1 on a null
 * struct or a zero duration, 0 otherwise. */
int nt_spring_to(nt_spring_t *s, int32_t from_q16, int32_t to_q16,
                 int32_t velocity_q16, uint16_t duration_ticks,
                 int32_t bounce_q16);

/* Restart from the CURRENT value and velocity; the target/duration/bounce are
 * the new spring's inputs. Identical validation to nt_spring_to(). */
int nt_spring_retarget(nt_spring_t *s, int32_t to_q16,
                       uint16_t duration_ticks, int32_t bounce_q16);

/* Closed-form value / velocity at tick t. t>=duration is exact target/0. */
int32_t nt_spring_sample(const nt_spring_t *s, uint16_t elapsed);
int32_t nt_spring_velocity(const nt_spring_t *s, uint16_t elapsed);

/* Advance one tick; snap exactly at the duration and mark settled. */
void nt_spring_tick(nt_spring_t *s);

int nt_spring_settled(const nt_spring_t *s);
int nt_spring_cancel(nt_spring_t *s);
uint8_t nt_spring_branch(const nt_spring_t *s);

#endif /* NT_SPRING_H */
