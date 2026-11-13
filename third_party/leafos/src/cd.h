/* cd.h — the CD face adapter (leafos side of the morpho pin).
 *
 * The EFFECT is morpho's: the preset tuples, the k-capture phase lock, the
 * per-tick phase advance and the single op emission all live in
 * morpho/mg_cd_effect.h (the pin). This file owns only what is genuinely
 * leafos's: the face geometry, the preset IDS the wasm host names, and the
 * lk_cd_* verbs the core, the layer and the bridge call.
 *
 * Why an adapter at all: the driver state is a morpho `mg_cd_state` held as
 * opaque words in lk_core (LK_CD_CTX_WORDS) — the same arena-storage pattern
 * as the nautilus wheel and polar contexts. That keeps leafos_core.h
 * compilable with ONLY the gfx include path (tests/leafos-wasm-parity.test.mjs
 * syntax-checks a TU that includes it that way), while morpho stays the one
 * owner of the state.
 *
 * There is deliberately no motion-tuple type here any more. The tuple is
 * morpho's, the host names a preset by id, and src/cd.c static-asserts that
 * the ids below still match morpho's — so a renumbering is a build error
 * rather than a silently different face. */
#ifndef LK_CD_H
#define LK_CD_H

#include <stdint.h>

#include "leafos_core.h"

/* Face geometry: the pressing is a full-aperture data side (LK_CD_CX/R),
 * but the ONLY surface that shows it is PLAYING's centre medallion, so the
 * draw call passes the medallion radius (LK_CD_SCRUB_R), not the pressing
 * radius. LK_CD_R is the fixed pressing geometry, not an effect parameter —
 * morpho takes geometry per draw call, so the panel's numbers stay in the
 * panel's repository. LK_CD_SCRUB_R is at the cover radius
 * (LK_PLAYING_COVER_R, leafos_core.h): the plate is the medallion's flip
 * side, confined to the cover circle, and the rest of the panel keeps the
 * quiet quadrant surface (layers.c lk_playing_face). */
#define LK_CD_CX 120
#define LK_CD_CY 120
#define LK_CD_R 119
#define LK_CD_SCRUB_R 32

/* Preset ids the host names (lk_wasm_cd_preset). These MUST equal morpho's
 * MG_CD_HOVER..MG_CD_SHOWCASE; src/cd.c static-asserts it. */
#define LK_CD_HOVER 0
#define LK_CD_DRIFT 1
#define LK_CD_REVERSE 2
#define LK_CD_SHOWCASE 3

/* Zero the effect context and apply the core's parked defaults (disabled,
 * unit gain, orders+groove+wear 1, key light at +y, no phase). Called once by
 * lk_init; keeping it here means tick.c needs no morpho include. */
void lk_cd_reset(lk_core *c);

/* Host setter (state only, never rendering): the raw op knobs. */
void lk_cd_config(lk_core *c, int enable, int32_t step_bam, int light_bam,
                  int gain, int flags, int seed);

/* Arm a preset BY ID: the device owns the tuples AND the phase lock, the host
 * names one. An unknown id leaves the core untouched (morpho returns NULL for
 * it and nothing is written). */
void lk_cd_apply_preset(lk_core *c, int preset_id, int gain, int flags,
                        int seed);

/* Phase-lock step: per-tick BAM16 advance for (rpm, eye_hz, detune). A pure
 * query over morpho's model — exposed for the gate that pins the three
 * published step values. */
int32_t lk_cd_lock_step(int rpm, int eye_hz, int32_t detune_q16);

/* One field of the driver's state, by index (the read side of lk_cd_config /
 * lk_cd_apply_preset, which are write-only and lossy by design — flags/seed
 * are masked and gain is clamped, so a host that mirrors its own inputs would
 * render a face the device is not running).
 *
 *   0 enable      0/1 (armed vs parked)
 *   1 phase_bam   BAM16 rotation, masked to the low 16 bits (65536 = one turn)
 *   2 step_bam    per-tick advance, BAM16 (may be negative)
 *   3 light_bam   key-light azimuth, BAM16
 *   4 gain        u8, 128 = 1.0
 *   5 flags       the c_cd_disc op word (order/wear/groove/lod)
 *   6 seed        the per-disc wear seed, u8
 *
 * Anything else — and a NULL core — returns -1 (unknown). The phase is a
 * DISPLAY field: it is the driver's accumulated rotation, never something a
 * host may recompute and re-send (that would be the second phase-lock
 * implementation the CD ADR forbids). Pure read: no render, no tick, no
 * allocation, integer-only. */
int32_t lk_cd_field(const lk_core *c, int32_t field);

/* Per-tick advance (called from lk_tick). */
void lk_cd_tick(lk_core *c);

/* Frame draw (called by the centre composer, src/layers.c
 * lk_medallion_draw, from PLAYING's page): emits the op while armed. */
void lk_cd_draw(lk_core *c);

#endif /* LK_CD_H */
