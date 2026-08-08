/* SPDX-License-Identifier: BSD-3-Clause
 *
 * Robust SWO/ITM debug-printf enable for the J-Link SWO harness.
 *
 * See swo_debug.h for the rationale. This implementation mirrors what
 * am_bsp_itm_printf_enable() does (power OTP + Crypto, DCU SWO enable,
 * TPIU enable, ITM enable, route the SWO pin, wire the printf callback)
 * but with bounded waits and no while(1) so a slow/missing power-up can
 * never hang the boot.
 */
#include "swo_debug.h"

#include "am_bsp.h"
#include "am_mcu_apollo.h"
#include "am_util_stdio.h"

/* How long to wait for the Crypto block to report powered + idle before
 * giving up on SWO (microseconds). The HAL enable itself waits CRYPTO_WAIT
 * internally; this is the outer bound for the DCU readiness poll. */
#define SWO_DEBUG_CRYPTO_READY_WAIT_US (5000U)

/*
 * Temporary boot diagnostic: records the status of each SWO bring-up step so
 * the orchestrator can read it from the J-Link probe (build with -DDEBUG).
 * This is intentionally simple and kept out of the final build's hot path.
 */
static int g_swo_diag_step;    /* 0=start,1=otp,2=crypto,3=idle,4=dcu,5=tpiu,6=itm,7=pin,8=done */
static int g_swo_diag_status;  /* status of the failing step, 0 otherwise */
static uint32_t g_swo_diag_dbgpwr;  /* PWRSTDBG (bit26) after tpiu_enable */

int swo_debug_diag_step(void) { return g_swo_diag_step; }
int swo_debug_diag_status(void) { return g_swo_diag_status; }
uint32_t swo_debug_diag_dbgpwr(void) { return g_swo_diag_dbgpwr; }

bool swo_debug_enable(void) {
    bool crypto_was_off = false;
    bool otp_was_off = false;
    uint32_t timeout_us = SWO_DEBUG_CRYPTO_READY_WAIT_US;
    uint32_t st;

    g_swo_diag_step = 0;
    g_swo_diag_status = 0;

    /* 1. Power OTP before Crypto, matching am_bsp_itm_printf_enable(): the
     *    DCU SWO enable reads OTP-protected config and fails (or the HAL
     *    hangs) if OTP is powered down. Bounded; never hangs. */
    g_swo_diag_step = 1;
    if (PWRCTRL->DEVPWRSTATUS_b.PWRSTOTP == 0) {
        st = am_hal_pwrctrl_periph_enable(AM_HAL_PWRCTRL_PERIPH_OTP);
        if (st != AM_HAL_STATUS_SUCCESS) {
            g_swo_diag_status = (int)(uint32_t)st;
            return false;
        }
        otp_was_off = true;
    }

    /* 2. Ensure the Crypto block is powered. The HAL waits for the NVM
     *    idle signal with a bounded timeout, so this cannot hang. */
    g_swo_diag_step = 2;
    if (PWRCTRL->DEVPWRSTATUS_b.PWRSTCRYPTO == 0) {
        st = am_hal_pwrctrl_periph_enable(AM_HAL_PWRCTRL_PERIPH_CRYPTO);
        if (st != AM_HAL_STATUS_SUCCESS) {
            g_swo_diag_status = (int)(uint32_t)st;
            goto swo_debug_fail;
        }
        crypto_was_off = true;
    }

    /* 3. Poll until Crypto is powered AND its host command-interface is
     *    idle (the DCU SWO enable requires both). Bounded; never hangs. */
    g_swo_diag_step = 3;
    while ((PWRCTRL->DEVPWRSTATUS_b.PWRSTCRYPTO == 0) ||
           (CRYPTO->HOSTCCISIDLE_b.HOSTCCISIDLE == 0)) {
        if (timeout_us == 0U) {
            g_swo_diag_status = -1; /* timed out waiting for idle */
            goto swo_debug_fail;
        }
        am_hal_delay_us(10);
        timeout_us = (timeout_us > 10U) ? (timeout_us - 10U) : 0U;
    }

    /* 4. Enable SWO in the Debug Control Unit. */
    g_swo_diag_step = 4;
    if (am_hal_dcu_swo_enable() != AM_HAL_STATUS_SUCCESS) {
        g_swo_diag_status = -2;
        goto swo_debug_fail;
    }

    /* 5. Enable the TPIU and ITM. Both are bounded HAL calls. The J-Link
     *    SWO viewer attaches at 1 MHz (1000 kHz), so keep the BSP's 1M
     *    setting rather than the HAL default. */
    g_swo_diag_step = 5;
    if (am_hal_tpiu_enable(AM_HAL_TPIU_BAUD_1M) != AM_HAL_STATUS_SUCCESS) {
        g_swo_diag_status = -3;
        goto swo_debug_fail;
    }
    g_swo_diag_dbgpwr = PWRCTRL->DEVPWRSTATUS_b.PWRSTDBG;

    /*
     * Unlock the CoreSight TPIU now that am_hal_tpiu_enable() has powered the
     * debug domain, so the config registers are writable.  The SDK's
     * am_hal_tpiu_config() (called from am_hal_itm_enable below) writes ACPR
     * (the SWO baud scaler) but never opens the CoreSight software lock; on a
     * part that boots into a locked debug state the scaler write is silently
     * dropped and the TPIU emits SWO at the raw clock instead of 1 MHz.
     */
    TPI->LAR = 0xC5ACCE55UL;
    TPI->LAR = 0xC5ACCE55UL; /* LAR is /W; a second write is harmless */
    g_swo_diag_step = 6;
    if (am_hal_itm_enable() != AM_HAL_STATUS_SUCCESS) {
        g_swo_diag_status = -4;
        goto swo_debug_fail;
    }

    /* 6. Route the SWO pin. The EVB SWO pin is GPIO 28; the SDK's
     *    g_AM_BSP_GPIO_ITM_SWO compiled to a zeroed BSS struct (SDK bug:
     *    AM_HAL_PIN_28_SWO is defined 0 in am_hal_pin.h while the silicon
     *    FNCSEL28_SWO=5), so write the pincfg explicitly: FNCSEL=5 (SWO),
     *    no pull, output disabled, 1x drive. */
    g_swo_diag_step = 7;
    {
        am_hal_gpio_pincfg_t swocfg = {0};
        swocfg.GP.cfg_b.uFuncSel = 5; /* AM_HAL_PIN_28_SWO is broken; silicon FNCSEL28_SWO=5 */
        swocfg.GP.cfg_b.eGPInput = AM_HAL_GPIO_PIN_INPUT_NONE;
        swocfg.GP.cfg_b.eGPRdZero = AM_HAL_GPIO_PIN_RDZERO_READPIN;
        swocfg.GP.cfg_b.eIntDir = AM_HAL_GPIO_PIN_INTDIR_NONE;
        swocfg.GP.cfg_b.eGPOutCfg = AM_HAL_GPIO_PIN_OUTCFG_DISABLE;
        swocfg.GP.cfg_b.eDriveStrength = AM_HAL_GPIO_PIN_DRIVESTRENGTH_0P1X;
        swocfg.GP.cfg_b.ePullup = AM_HAL_GPIO_PIN_PULLUP_NONE;
        swocfg.GP.cfg_b.eCEpol = AM_HAL_GPIO_PIN_CEPOL_ACTIVELOW;
        if (am_hal_gpio_pinconfig(AM_BSP_GPIO_ITM_SWO, swocfg) != AM_HAL_STATUS_SUCCESS) {
            g_swo_diag_status = -5;
            goto swo_debug_fail;
        }
    }

    /* 7. Attach ITM to the stdio driver so printf() flows to SWO. */
    am_util_stdio_printf_init(am_hal_itm_print);

    /* The BSP restores OTP/Crypto to their prior state after the DCU enable;
     * keep Crypto powered here so the SWO path stays usable for the whole
     * session (the original rationale for the custom enable). OTP is
     * restored to the state we found it in. */
    if (otp_was_off) {
        (void)am_hal_pwrctrl_periph_disable(AM_HAL_PWRCTRL_PERIPH_OTP);
    }
    g_swo_diag_step = 8;
    return true;

swo_debug_fail:
    /* Restore the power states so a failed SWO bring-up leaves the system
     * as it was found (no leaked power domain). */
    if (crypto_was_off) {
        (void)am_hal_pwrctrl_periph_disable(AM_HAL_PWRCTRL_PERIPH_CRYPTO);
    }
    if (otp_was_off) {
        (void)am_hal_pwrctrl_periph_disable(AM_HAL_PWRCTRL_PERIPH_OTP);
    }
    return false;
}
