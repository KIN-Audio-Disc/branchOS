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
static uint32_t g_swo_diag_final_pwr; /* DEVPWRSTATUS on success */
static uint32_t g_swo_diag_acpr;    /* TPIU ACPR read back after itm_enable */

int swo_debug_diag_step(void) { return g_swo_diag_step; }
int swo_debug_diag_status(void) { return g_swo_diag_status; }
uint32_t swo_debug_diag_dbgpwr(void) { return g_swo_diag_dbgpwr; }
uint32_t swo_debug_diag_final_pwr(void) { return g_swo_diag_final_pwr; }
uint32_t swo_debug_diag_acpr(void) { return g_swo_diag_acpr; }

/*
 * Bounded ITM print callback for am_util_stdio_printf_init().
 *
 * The HAL's am_hal_itm_print() busy-waits forever in
 * am_hal_itm_stimulus_reg_byte_write() when the trace output (TPIU->SWO)
 * is not actually flowing (e.g. a dead trace clock), which hangs the whole
 * application at the first printf.  This wrapper writes each byte to ITM
 * stimulus port 0 with a short per-byte readiness timeout and skips bytes
 * that cannot drain, so a dead SWO path costs time but never blocks boot.
 */
void swo_debug_itm_print(char *pcString) {
    if (pcString == NULL) {
        return;
    }
    for (const char *p = pcString; *p != '\0'; ++p) {
        volatile uint32_t *stim = &ITM->PORT[0].u32;
        uint32_t timeout = 1000U; /* ~1 ms of reads; generous */
        /* The stimulus port reads non-zero when ready (READMEM bit set). */
        while (*stim == 0U) {
            if (timeout == 0U) {
                return; /* trace path dead; drop the rest of this string */
            }
            --timeout;
        }
        *((volatile uint8_t *)stim) = (uint8_t)*p;
    }
}

/*
 * Retarget newlib's _write() so printf() reaches ITM stimulus port 0 (SWO).
 *
 * Without this, printf() goes through newlib's weak _write() stub, which
 * does not route anywhere, so the SWO harness never sees the boot markers
 * no matter how well ITM/TPIU are configured.  The Ambiq
 * am_util_stdio_printf_init() path is separate from newlib's stdio; the app
 * uses newlib printf, so this is the hook that actually matters.  Bounded:
 * never blocks boot on a dead trace path.
 */
int _write(int file, char *ptr, int len) {
    (void)file;
    for (int i = 0; i < len; ++i) {
        volatile uint32_t *stim = &ITM->PORT[0].u32;
        uint32_t timeout = 1000U;
        while (*stim == 0U) {
            if (timeout == 0U) {
                return i; /* trace path dead; report what we emitted */
            }
            --timeout;
        }
        *((volatile uint8_t *)stim) = (uint8_t)ptr[i];
    }
    return len;
}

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

    /*
     * Ungate the ETM trace clock.  am_hal_pwrctrl_low_power_init() sets
     * CLKGEN_MISC_ETMTRACECLKCLKGATEEN for low power, which stops the
     * ITM->TPIU trace clock and silently kills SWO output even though every
     * HAL enable succeeds (the bootloader runs before low-power init, which
     * is why its SWO works and the app's does not).  Clear the gate so the
     * trace clock runs; also make sure the HFRC function clock is ungated.
     */
    CLKGEN->MISC = CLKGEN->MISC & ~(_VAL2FLD(CLKGEN_MISC_ETMTRACECLKCLKGATEEN, 1));
    CLKGEN->MISC = CLKGEN->MISC & ~(_VAL2FLD(CLKGEN_MISC_HFRCFUNCCLKGATEEN, 1));

    g_swo_diag_step = 6;
    if (am_hal_itm_enable() != AM_HAL_STATUS_SUCCESS) {
        g_swo_diag_status = -4;
        goto swo_debug_fail;
    }
    g_swo_diag_acpr = TPI->ACPR;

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

    /*
     * Set DEMCR.TRCENA explicitly.  am_hal_debug_enable() sets it, but the
     * low-power init path can clear it afterwards (am_hal_pwrctrl_periph_
     * disable(DEBUG) clears TRCENA when the debug power domain is dropped),
     * which silently stops the ITM->TPIU trace even though the ITM registers
     * look enabled: the ITM accepts bytes into its FIFO but never transmits
     * them (READMEM stuck, TCR.BUSY=0).  TRCENA is the master trace enable;
     * hold it on for the whole session.
     */
    DCB->DEMCR |= DCB_DEMCR_TRCENA_Msk;

    /* 7. Attach ITM to the stdio driver so printf() flows to SWO. */
    am_util_stdio_printf_init(swo_debug_itm_print);

    /*
     * Keep OTP powered.  The bootloader keeps OTP on and its SWO trace works;
     * powering OTP down afterwards (the BSP's default) can cascade the debug/
     * trace domain down with it on this part, which silently kills the SWO
     * output even though every HAL enable returned success.  Keep both OTP
     * and Crypto up for the whole session so the trace path stays alive.
     */
    (void)otp_was_off;
    (void)crypto_was_off;
    g_swo_diag_final_pwr = PWRCTRL->DEVPWRSTATUS;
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
