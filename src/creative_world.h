/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_world.h — the native writer for the AS module's 64-byte World fact
 * block (third_party/leafos/as/world.ts).
 *
 * This is the host side of that ABI, not a copy of the sketch's screen state.
 * Every field comes from a live leafOS core accessor or is honestly zero when
 * this firmware has no such fact (no LK_EV_POWER sample, no bound cover
 * resource title). No fact is inferred from pixels and no capture-derived
 * state crosses this boundary.
 */
#ifndef AP510_CREATIVE_WORLD_H
#define AP510_CREATIVE_WORLD_H

#include <stdint.h>

struct lk_core;

#define CREATIVE_WORLD_BYTES 64U
#define CREATIVE_WORLD_MAGIC 0x574cU /* "WL", the AS world.ts magic */
#define CREATIVE_WORLD_VERSION 1U
#define CREATIVE_WORLD_LABEL_CAP 8U

/*
 * Write the current native core facts into `out`, which must hold
 * CREATIVE_WORLD_BYTES bytes. `logical_tick` is the 60 Hz presentation clock
 * the AS loop sees; it is supplied by the caller, never read from a pixel.
 */
void creative_world_write(uint8_t *out, const struct lk_core *core, uint32_t logical_tick);

#endif /* AP510_CREATIVE_WORLD_H */
