/* leafos_hsb.h — HSB (hue / saturation / brightness) as a first-class colour
 * space beside lk_rgba, and a HUE-AWARE lerp.
 *
 * WHY THIS EXISTS. `lk_lerp_color` (leafos_math.h) interpolates r, g and b
 * independently. That is the right answer for "fade this panel to that panel"
 * and the WRONG answer for "fade red to yellow": the component-wise midpoint of
 * pure red (255,0,0) and pure yellow (255,255,0) is (255,128,0) — an orange
 * that never leaves the red-yellow edge — while red to CYAN drags the fade
 * through (128,128,128), a flat grey, because the three channels cross in the
 * middle. A two-colour ramp that goes muddy is the defect this header removes.
 *
 * The reference behaviour is p5's `lerpColor`: it converts both ends into the
 * CURRENT colour mode, interpolates there, and converts back — so in HSB mode a
 * lerp travels through HUE and the ramp stays vivid. That is what a 16 px
 * radial fade wants (solid at the outer edge, transparent at the inner one),
 * and it is what lets a style token be authored the way a designer thinks
 * ("that accent, 20 degrees warmer and 15% less saturated") instead of as a
 * byte triple nobody can reason about.
 *
 * The three entry points are therefore: HSB -> bytes, bytes -> HSB, and the
 * lerp that goes through both. There is no HSB colour type: the Q16 triple is
 * the type, because three int32s need no struct and no ABI agreement, and every
 * caller here has them in hand already.
 *
 * INTEGER ONLY (D2). No libm, no float, no table: the projection is the
 * standard six-sector formula in Q16, rounded exactly ONCE, at the byte. Where
 * this kit needs a clamp, a lerp or a wrap it uses `lk_clamp` and
 * `lk_lerp_q16` from leafos_math.h — this file re-derives neither, so there is
 * one rounding direction in the tree and not two.
 *
 * DETERMINISTIC (D5). Pure functions of their arguments: no state, no clock, no
 * host dependency, so a replay repaints pixel for pixel (I1).
 *
 * RELATION TO lk_lerp_color. Both are legal and they answer different
 * questions. `lk_lerp_color` is RGB space: preserve each channel's own
 * trajectory (a hue may pass through grey deliberately, e.g. a scrim). This
 * file is HSB space: preserve the hue path (an accent keeps its identity).
 * Neither is a replacement for the other.
 */
#ifndef LEAFOS_HSB_H
#define LEAFOS_HSB_H

#include <stdint.h>

#include "gyrfalcon_color.h" /* lk_rgba */
#include "leafos_math.h"     /* lk_clamp, lk_lerp_q16, LK_TURN */

/* ---- the domain -----------------------------------------------------------
 *
 * HUE is Q16 turns: 0 is red, and a full turn is LK_TURN (65536), so the axis
 * is [0, 65536) and 65536 IS 0. It is circular — every function here accepts a
 * hue anywhere on the circle and wraps it; 0 and 65536 are the same colour.
 *
 * The six sectors are one sixth of a turn each (10922.67 units), which puts the
 * primaries and secondaries at:
 *
 *     red        0            cyan      32768
 *     yellow 10923            blue      43691   (65536 * 4/6)
 *     green  21845 (65536*2/6) magenta  54613   (65536 * 5/6)
 *
 * i.e. hue in degrees is h_q16 * 360 / 65536. Green is ONE THIRD of the turn,
 * 21845, not 10923: 10923 is 60 degrees, the yellow between red and green.
 *
 * SATURATION and BRIGHTNESS are Q16 in [0, 65536]: 0 = none, 65536 = the whole
 * axis. Out-of-range values are clamped (never wrapped — there is no circle in
 * those two axes), so a caller cannot wrap a brightness past white back to
 * black.
 */

/* HSB -> bytes, alpha written through verbatim.
 *
 * GUARANTEES
 *  - sat = 0 gives a GREY: r == g == b for EVERY hue and brightness.
 *  - bright = 0 gives BLACK (0,0,0) for EVERY hue and saturation.
 *  - (h, 65536, 65536) is the fully saturated, fully bright colour at that hue
 *    — the primaries and secondaries named above are byte-exact.
 *  - hue is wrapped (65536 == 0, -10923 == 54613...), sat and bright are
 *    clamped to [0, 65536].
 *  - 'a' is copied to the result unchanged and never affects r/g/b.
 *  - ROUNDING: the six-sector projection is carried in Q16 throughout and
 *    rounded ONCE, at the final byte conversion, so a tint is not truncated
 *    twice and a sector boundary does not produce a visible step. */
lk_rgba lk_hsb_to_rgba(int32_t h_q16, int32_t s_q16, int32_t b_q16, uint8_t a);

/* bytes -> HSB.
 *
 * GUARANTEES
 *  - bright = max(r,g,b), chroma = max(r,g,b) - min(r,g,b), sat is
 *    0 when bright is 0 (black has no saturation to speak of, and the division
 *    is never attempted).
 *  - hue is 0 for any GREY (chroma == 0): every hue describes grey equally
 *    well and 0 is the documented choice, not an artefact.
 *  - Otherwise the hue is in [0, 65536) and is the sector its max channel
 *    names (red 0, green 21845, blue 43691).
 *  - ROUND TRIP, ONE DIRECTION ONLY: lk_hsb_to_rgba of the result is within ONE
 *    UNIT PER CHANNEL of the input, for every 24-bit colour (verified over all
 *    2^24 by an independent replica).
 *  - The OTHER direction is NOT tight and this header used to claim it was:
 *    hsb -> rgba -> hsb is not within one unit of hue. It cannot be. Eight-bit
 *    channels carry fewer distinct hues than Q16 hue does, and the error is
 *    worst near grey, where a one-unit channel change swings the derived hue by
 *    hundreds of units — at chroma 1 the hue is nearly arbitrary. Treat a hue
 *    recovered from a colour as exact only when the colour is saturated.
 *  - The out-parameters must be non-NULL; all three are always written. */
void lk_rgba_to_hsb(lk_rgba c, int32_t *h_q16, int32_t *s_q16, int32_t *b_q16);

/* Hue-aware colour interpolation a -> b with Q16.16 weight `t_q16`.
 *
 * the difference from lk_lerp_color, stated as the property it exists for:
 * HUE IS LERPED THE SHORT WAY AROUND THE CIRCLE. A lerp from red (0) to a hue
 * just below the turn (64000) travels through 0 — the two are 1536 units
 * apart, not 64000 — so the midpoint lands NEAR THE TURN (64768), not at 32000
 * where a straight numeric interpolation of the hue would put it (a desaturated
 * teal, the colour nobody asked for). Saturation and brightness are plain
 * linear interpolations. The weight is clamped to [0, 65536]. A hue distance of
 * exactly half a turn (32768) is left POSITIVE, so a +half-turn lerp travels
 * clockwise; the mirrored -32768 case is left negative and travels the other
 * way, because only one of the two signs survives the one-turn correction. That
 * asymmetry is stated here rather than papered over: it is a tie-break, not a
 * property, and the gate asserts the direction it actually produces.
 *
 * GUARANTEES
 *  - t = 0 returns `a` EXACTLY (every channel, alpha included) and t = 65536
 *    returns `b` EXACTLY — the same endpoint contract lk_lerp_q16 and
 *    lk_lerp_color give, so a settled fade lands on its target and not one
 *    unit beside it.
 *  - t outside [0, 65536] is clamped: no channel wraps.
 *  - Alpha is interpolated linearly like the other channels (it has no hue).
 *  - A fade between two GREYS has no hue to travel (both report 0) and reduces
 *    to a plain brightness mix; a fade FROM black starts at hue 0, which is the
 *    same documented choice lk_rgba_to_hsb makes for grey.
 *  - The result is always a legal colour on the byte grid: endpoints included,
 *    never a wrapped channel. */
lk_rgba lk_lerp_color_hsb(lk_rgba a, lk_rgba b, int32_t t_q16);

/* HSL, the second cylindrical space p5's colorMode names. The Q16 domain is
 * the HSB one: hue is a wrapped Q16 turn, saturation and lightness clamp to
 * [0, 65536], and a is copied through. l = 0 is black and l = 65536 is white
 * at EVERY hue and saturation; s = 0 is grey for every hue.
 *
 * q = l + l*s when l <= half, else l + s - (65536-l)*s; p = 2*l - q. The six
 * hue sectors are one sixth of a turn each, so the primaries and secondaries
 * sit at the same Q16 angles HSB uses (yellow 10923, green 21845, ...).
 * All products are lk_q16_mul's rounded Q16 products; the final byte is
 * rounded once, never floored twice. */
lk_rgba lk_hsl_to_rgba(int32_t h_q16, int32_t s_q16, int32_t l_q16, uint8_t a);

/* The byte-facing doors used by lk_sketch_color: hue 0..255 is 256 steps per
 * turn (so 43 is roughly yellow and 171 roughly blue), s/b/l are 0..255,
 * and a is copied. Each byte is widened onto the Q16/LK_TURN axis above and
 * the existing HSB/HSL authority does the conversion — there is no second
 * six-sector formula with its own rounding. */
lk_rgba lk_hsb_to_rgba_byte(uint8_t h, uint8_t s, uint8_t b, uint8_t a);
lk_rgba lk_hsl_to_rgba_byte(uint8_t h, uint8_t s, uint8_t l, uint8_t a);

#endif /* LEAFOS_HSB_H */
