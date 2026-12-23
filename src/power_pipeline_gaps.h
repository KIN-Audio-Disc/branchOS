/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * power_pipeline_gaps.h — the named gaps of the SD burst -> PSRAM PASR ->
 * MCU sleep pipeline (KIN-AGENTS/docs/POWER_PIPELINE.md).
 *
 * This header names gaps; it is NOT a measurement report and does NOT claim a
 * linked marker window or a bench result. The locked 14-state vocabulary stays
 * in power_probe.h and the report's blocked map stays in tools/power_report.py.
 * tests/test_power_report.py cross-checks the names below against that map so
 * the two lists cannot drift.
 *
 * NO HARDWARE BENCH HAS RUN. Every measured field in docs/power_budget.json is
 * null. The 0.162 mWh/min vs 5.38 mA at 1.8 V target mismatch remains OPEN
 * for an owner declaration, and the 100 h lower-95%-CI acceptance rule is
 * unproven. The hardware bench (paired PPK2 cell-emulation + rail captures)
 * is the remaining gate for kin.power-pasr-pipeline and kin.power-bench-run.
 */
#ifndef AP510_POWER_PIPELINE_GAPS_H
#define AP510_POWER_PIPELINE_GAPS_H

#include <stddef.h>

#include "power_probe.h"

#define AP510_POWER_BLOCKED_GAP_COUNT 5U
#define AP510_POWER_UNLINKED_GAP_COUNT 4U

/* The five BLOCKED vocabulary states from tools/power_report.py: no state may
 * be promoted to `measured` by a fixture, a neighbouring state or a host test. */
static inline const char *ap510_power_blocked_gap(size_t index) {
    switch (index) {
    case 0U:
        return "PSRAM_PASR_ENTER"; /* state 6: edge; MSPI MR4 backend unbound */
    case 1U:
        return "PSRAM_PASR_EXIT"; /* state 7: edge; MSPI MR4 backend unbound */
    case 2U:
        return "ADC"; /* state 12: PDM binding missing */
    case 3U:
        return "DAC_ON"; /* state 10: I2S/DAC binding not linked into image */
    case 4U:
        return "DAC_OFF"; /* state 11: output_stop does not power DAC down */
    default:
        return NULL;
    }
}

/* Hook sites that exist in source but have no linked+measured window yet. */
static inline const char *ap510_power_unlinked_gap(size_t index) {
    switch (index) {
    case 0U:
        return "RADIO"; /* state 13: src/ble_mini_host.c hook, no capture */
    case 1U:
        return "I2S_HALF"; /* state 3: src/aic3204.c owner-gated, not compiled */
    case 2U:
        return "I2S_FULL"; /* state 4: src/aic3204.c owner-gated, not compiled */
    case 3U:
        return "DECODE_BURST"; /* state 2: src/audio_player.c hook, no capture */
    default:
        return NULL;
    }
}

/* SLEEP_WFI (state 1) has no shipping call site: the old __WFI() site was
 * retired with the deleted legacy host. AP510_POWER_PROBE_WFI_SITE compiles a
 * guarded hook, but enabling it in the image is an owner decision. */
#define AP510_POWER_SLEEP_WFI_GAP "SLEEP_WFI"

/* IDs 6 and 7 are EDGES, not energy intervals. Until a real PASR/MSPI driver
 * emits its own measured window in a linked image, the retention interval
 * between ENTER and EXIT has state UNKNOWN (0) and its budget row stays
 * provenance=blocked with null measured fields. */
#define AP510_POWER_PASR_RETENTION_GAP "UNKNOWN"

#endif /* AP510_POWER_PIPELINE_GAPS_H */
