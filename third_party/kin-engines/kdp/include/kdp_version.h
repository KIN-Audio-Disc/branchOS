/* kdp_version.h — the KDP protocol engine's own pin identity.
 *
 * The wire header byte is 3 as of this engine: v3 added `angle` to `image`
 * (0xCA) and removed `sprite` (0xC9), whose payload image now carries. That is
 * a payload change, not a dialect choice, so it needed a version byte — a v2
 * frame's image payload would read angle as flags. The frame DIALECT is still
 * selected by flags bit 0. See docs/KDP_V0.0.1_ADR.md and its v3 amendment.
 */
#ifndef KDP_VERSION_H
#define KDP_VERSION_H

#define KDP_VERSION_MAJOR 0U
#define KDP_VERSION_MINOR 0U
#define KDP_VERSION_PATCH 1U
#define KDP_VERSION_STRING "0.0.1"

#endif /* KDP_VERSION_H */
