/* lk_text_metrics.h — compatibility forwarding header.
 *
 * Sepia owns the metric ABI now. This header used to restate it because
 * "leafOS must not include sepia"; that rule is obsolete, and a second copy of
 * `sepia_glyph_t` is the exact silent-corruption bug this shape originally
 * defended against. Include the canonical header and let generated
 * `sepia_metrics.h` files compiled afterwards see ONE definition: the legacy
 * NO_TYPES opt-out is defined here for the headers emitted by older bakers.
 */
#ifndef LEAFOS_TEXT_METRICS_H
#define LEAFOS_TEXT_METRICS_H

#include <sepia/sepia_metrics.h>

#ifndef SEPIA_METRICS_NO_TYPES
#define SEPIA_METRICS_NO_TYPES 1
#endif

#endif /* LEAFOS_TEXT_METRICS_H */
