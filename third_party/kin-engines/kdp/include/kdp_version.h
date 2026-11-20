/* kdp_version.h — the KDP protocol engine's own pin identity.
 *
 * The wire header byte stays 2 for every 0.0.x engine: the frame dialect is
 * selected by flags bit 0, not by a new wire version. See
 * docs/KDP_V0.0.1_ADR.md.
 */
#ifndef KDP_VERSION_H
#define KDP_VERSION_H

#define KDP_VERSION_MAJOR 0U
#define KDP_VERSION_MINOR 0U
#define KDP_VERSION_PATCH 1U
#define KDP_VERSION_STRING "0.0.1"

#endif /* KDP_VERSION_H */
