/* kdp_version.h — the KDP protocol engine's own pin identity.
 *
 * The engine version stays 0.0.1; the WIRE header byte is derived from
 * ops/ops.json (currently 5). v3 gave `image` (0xCA) sprite's angle, v4 folded
 * the seven legacy rows into their survivors, and v5 RESERVES those seven ids
 * and moves `state_core` off sprite's old 0xC9 to 0xCD. Those are payload and
 * opcode-meaning changes, not dialect choices, so each needed a new header
 * byte: a producer from an older version must be refused, never re-read. The
 * frame DIALECT is still selected by flags bit 0.
 */
#ifndef KDP_VERSION_H
#define KDP_VERSION_H

#define KDP_VERSION_MAJOR 0U
#define KDP_VERSION_MINOR 0U
#define KDP_VERSION_PATCH 1U
#define KDP_VERSION_STRING "0.0.1"

#endif /* KDP_VERSION_H */
