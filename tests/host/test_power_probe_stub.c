/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host stub contract: including power_probe.h without the firmware flag must
 * compile every public call to a no-op with no RTT, HAL or timing dependency.
 * The same header is included by all six hook-site translation units.
 */
#include <stddef.h>

#include "power_probe.h"

_Static_assert(AP510_PWR_UNKNOWN == 0, "state 0 is UNKNOWN");
_Static_assert(AP510_PWR_RADIO == 13, "state 13 is RADIO");
_Static_assert(AP510_POWER_STATE_COUNT == 14, "exclusive vocabulary has 14 states");

int main(void) {
    uint32_t start = POWER_PROBE_NOW();

    power_probe_begin("schema");
    POWER_PROBE_MARK(AP510_PWR_SLEEP_WFI, 0U, 1U, AP510_POWER_UNIT_EVENTS);
    POWER_PROBE_MARK(AP510_PWR_DECODE_BURST, 1U, 64U, AP510_POWER_UNIT_FRAMES);
    POWER_PROBE_MARK(AP510_PWR_I2S_HALF, 1U, 64U, AP510_POWER_UNIT_FRAMES);
    POWER_PROBE_MARK(AP510_PWR_I2S_FULL, 1U, 64U, AP510_POWER_UNIT_FRAMES);
    POWER_PROBE_MARK(AP510_PWR_EMMC_BURST, 1U, 512U, AP510_POWER_UNIT_BYTES);
    POWER_PROBE_MARK(AP510_PWR_PANEL_FRAME, 1U, 1U, AP510_POWER_UNIT_FRAMES);
    POWER_PROBE_MARK(AP510_PWR_PANEL_STATIC, 1U, 1U, AP510_POWER_UNIT_FRAMES);
    POWER_PROBE_MARK(AP510_PWR_RADIO, 1U, 1U, AP510_POWER_UNIT_EVENTS);
    POWER_PROBE_MARK(AP510_PWR_UNKNOWN, 0U, 0U, AP510_POWER_UNIT_NONE);
    /* Without AP510_POWER_PROBE_WFI_SITE the sleep hook compiles to nothing. */
    POWER_PROBE_WFI();
    power_probe_mark((uint8_t)AP510_PWR_DAC_OFF, 0U, 0U, NULL);
    (void)POWER_PROBE_DELTA(start);
    power_probe_end("schema");

    /* The stub returns zero by construction: no clock, no emission. */
    return (POWER_PROBE_NOW() == 0U) ? 0 : 1;
}
