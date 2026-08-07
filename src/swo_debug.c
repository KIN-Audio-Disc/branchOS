/* SPDX-License-Identifier: BSD-3-Clause
 *
 * Robust SWO/ITM debug-printf enable for the J-Link SWO harness.
 *
 * See swo_debug.h for the rationale. This implementation mirrors what
 * am_bsp_itm_printf_enable() does (power Crypto, DCU SWO enable, TPIU
 * enable, ITM enable, wire the printf callback) but with bounded waits
 * and no while(1) so a slow/missing power-up can never hang the boot.
 */
#include "swo_debug.h"

#include "am_bsp.h"
#include "am_mcu_apollo.h"
#include "am_util_stdio.h"

/* How long to wait for the Crypto block to report powered + idle before
 * giving up on SWO (microseconds). The HAL enable itself waits CRYPTO_WAIT
 * internally; this is the outer bound for the DCU readiness poll. */
#define SWO_DEBUG_CRYPTO_READY_WAIT_US (5000U)

bool swo_debug_enable(void) {
    bool crypto_was_off = false;
    uint32_t timeout_us = SWO_DEBUG_CRYPTO_READY_WAIT_US;

    /* 1. Ensure the Crypto block is powered. The HAL waits for the NVM
     *    idle signal with a bounded timeout, so this cannot hang. */
    if (PWRCTRL->DEVPWRSTATUS_b.PWRSTCRYPTO == 0) {
        if (am_hal_pwrctrl_periph_enable(AM_HAL_PWRCTRL_PERIPH_CRYPTO) !=
            AM_HAL_STATUS_SUCCESS) {
            return false;
        }
        crypto_was_off = true;
    }

    /* 2. Poll until Crypto is powered AND its host command-interface is
     *    idle (the DCU SWO enable requires both). Bounded; never hangs. */
    while ((PWRCTRL->DEVPWRSTATUS_b.PWRSTCRYPTO == 0) ||
           (CRYPTO->HOSTCCISIDLE_b.HOSTCCISIDLE == 0)) {
        if (timeout_us == 0U) {
            goto swo_debug_fail;
        }
        am_hal_delay_us(10);
        timeout_us = (timeout_us > 10U) ? (timeout_us - 10U) : 0U;
    }

    /* 3. Enable SWO in the Debug Control Unit. */
    if (am_hal_dcu_swo_enable() != AM_HAL_STATUS_SUCCESS) {
        goto swo_debug_fail;
    }

    /* 4. Enable the TPIU and ITM. Both are bounded HAL calls. */
    if (am_hal_tpiu_enable(AM_HAL_TPIU_BAUD_DEFAULT) != AM_HAL_STATUS_SUCCESS) {
        goto swo_debug_fail;
    }
    if (am_hal_itm_enable() != AM_HAL_STATUS_SUCCESS) {
        goto swo_debug_fail;
    }

    /* 5. Route the SWO pin. */
    if (am_hal_gpio_pinconfig(AM_BSP_GPIO_ITM_SWO, g_AM_BSP_GPIO_ITM_SWO)) {
        goto swo_debug_fail;
    }

    /* 6. Attach ITM to the stdio driver so printf() flows to SWO. */
    am_util_stdio_printf_init(am_hal_itm_print);

    /* Keep the Crypto block powered so the SWO path stays usable. */
    (void)crypto_was_off;
    return true;

swo_debug_fail:
    /* Restore the Crypto power state so a failed SWO bring-up leaves the
     * system as it was found (no leaked power domain). */
    if (crypto_was_off) {
        (void)am_hal_pwrctrl_periph_disable(AM_HAL_PWRCTRL_PERIPH_CRYPTO);
    }
    return false;
}
