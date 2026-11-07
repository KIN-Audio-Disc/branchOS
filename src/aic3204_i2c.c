/* SPDX-License-Identifier: BSD-3-Clause */
/* aic3204_i2c.c — the AIC3204 cold-start sequence and the divider arithmetic.
 *
 * Nothing here touches a bus: the sequence is replayed through the caller's
 * aic3204_i2c_hal_t, so the same code runs against an I2C controller on the
 * device and against a recording fake in the host test.
 */
#include "aic3204_i2c.h"

/* ─── the sequence ──────────────────────────────────────────────────────────
 *
 * V1 runs three tables in order (FIRMWARE_0/src/aic3204.c:590-656): a reset and
 * clock mux, b dividers plus the audio interface, c routing/drivers/volumes.
 * They are concatenated here so the whole cold start is one replayable list.
 *
 * Deviations from V1, all forced by this board's clock tree and each one
 * justified in docs/AUDIO.md:
 *   P0R0C (MDAC)  0x84 -> 0x85   MDAC 4 -> 5
 *   P0R0E (DOSR)  0x40 -> 0x32   DOSR 64 -> 50
 *   P0R3C (PRB)   0x0B -> 0x01   PRB_P11 -> PRB_P1 (class 8 is not reachable)
 * Everything else is byte-identical to V1.
 */
const aic3204_reg_step_t aic3204_init_sequence[] = {
    /* ── V1 seq_a: reset and clock mux ─────────────────────────────────── */
    /* Software reset (self-clearing), V1 :592. */
    {0, AIC3204_REG_SOFTWARE_RESET, 0x01},
    /* CODEC_CLKIN = MCLK; the codec PLL stays powered down (P=1, R=1), V1
     * :595-596. MCLK is 12 MHz from I2S0_MCLK_OUT, which is 256 * 46.875 kHz
     * and 250 * 48 kHz, so no PLL is needed either way. */
    {0, AIC3204_REG_CLOCK_MUX, 0x00},
    {0, AIC3204_REG_PLL_PR, 0x11},

    /* ── V1 seq_b: dividers and the audio interface ────────────────────── */
    /* NDAC = 1 (V1 :601, unchanged). */
    {0, AIC3204_REG_NDAC, 0x81},
    /* MDAC = 5, powered (V1 used 4: :602). DAC_MOD_CLK = 12 MHz / (1 * 5) =
     * 2.4 MHz, inside the 280 kHz..6.2 MHz window. */
    {0, AIC3204_REG_MDAC, 0x85},
    /* DOSR = 50 (V1 used 64: :603-604), so DAC_fs = 2.4 MHz / 50 = 48 000 Hz
     * exactly. V1's 1 * 4 * 64 = 256 could only give 12 MHz / 256 = 46 875 Hz. */
    {0, AIC3204_REG_DOSR_MSB, 0x00},
    {0, AIC3204_REG_DOSR_LSB, 0x32},

    /* Audio interface 1: I2S mode, 16-bit, WCLK/BCLK are inputs (codec slave),
     * V1 :606-612. Byte-identical: this is the framing V1 proved. */
    {0, AIC3204_REG_AUDIO_IF_CTRL1, 0x00},
    {0, AIC3204_REG_AUDIO_IF_CTRL2, 0x00},
    /* Audio interface 3: BCLK polarity inverted (D3 = 1), V1 :613-619. V1
     * needed it because its DOUT changed on the same edge the codec captured;
     * the I2S0 transmit-edge rule (I2SIOCFG.PRTX = 0, "sdata is transmitted
     * starting from the falling edge") is the same shape, so the proven
     * polarity is preserved. Bit phase is still unproven on this board. */
    {0, AIC3204_REG_AUDIO_IF_CTRL3, 0x08},

    /* Analog block bring-up, V1 :621-630, unchanged. */
    {1, AIC3204_REG_PWR_CFG, 0x08},
    {1, AIC3204_REG_LDO_CTRL, 0x01},
    {1, AIC3204_REG_REF_POWER, 0x01},
    {1, AIC3204_REG_HP_COMMON_MODE, 0x00},
    {1, AIC3204_REG_LDAC_ROUTE, 0x08},
    {1, AIC3204_REG_RDAC_ROUTE, 0x08},

    /* ── V1 seq_c: routing, drivers, volumes ───────────────────────────── */
    {1, AIC3204_REG_HPL_ROUTE, 0x08},
    {1, AIC3204_REG_HPR_ROUTE, 0x08},
    {1, AIC3204_REG_HPL_GAIN, 0x00},
    {1, AIC3204_REG_HPR_GAIN, 0x00},
    /* Slow-charge ramp before the driver powers up, V1 :639-642. */
    {1, AIC3204_REG_HP_POP, 0x25},
    {1, AIC3204_REG_HPL_DRIVER, 0x30},

    /* Processing block: PRB_P1 instead of V1's PRB_P11 (:645-650). The
     * resource class available at this clock tree is MDAC * DOSR / 32 =
     * 5 * 50 / 32 = 7, and P11 requires class 8. P1 needs class 1. */
    {0, AIC3204_REG_DAC_PRB, AIC3204_PRB_P1},
    /* DAC channel setup: LDAC+RDAC on, L->L, R->R, V1 :652. */
    {0, AIC3204_REG_DAC_CHANNEL_SETUP1, 0xD4},
    {0, AIC3204_REG_DAC_MUTE, 0x00},
    {0, AIC3204_REG_DAC_L_GAIN, 0x00},
    {0, AIC3204_REG_DAC_R_GAIN, 0x00},
};

const size_t aic3204_init_sequence_count =
    sizeof(aic3204_init_sequence) / sizeof(aic3204_init_sequence[0]);

/* ─── replay ──────────────────────────────────────────────────────────────*/

static void report_reset(aic3204_init_report_t *report) {
    if (report != NULL) {
        report->steps_written = 0;
        report->writes_emitted = 0;
        report->failed_page = AIC3204_NO_PAGE;
        report->failed_reg = 0;
    }
}

aic3204_status_t aic3204_i2c_run_sequence(const aic3204_i2c_hal_t *hal,
                                          const aic3204_reg_step_t *steps, size_t count,
                                          aic3204_init_report_t *report) {
    report_reset(report);
    if (hal == NULL || hal->select_page == NULL || hal->write_reg == NULL ||
        (steps == NULL && count != 0)) {
        return AIC3204_ERR_ARG;
    }

    uint8_t page = AIC3204_NO_PAGE;
    size_t writes = 0;

    for (size_t i = 0; i < count; ++i) {
        if (steps[i].page != page) {
            if (hal->select_page(hal->context, steps[i].page) != AIC3204_OK) {
                if (report != NULL) {
                    report->writes_emitted = writes;
                    report->failed_page = steps[i].page;
                    report->failed_reg = AIC3204_PAGE_SELECT_REG;
                }
                return AIC3204_ERR_I2C;
            }
            page = steps[i].page;
            ++writes;
        }

        if (hal->write_reg(hal->context, steps[i].reg, steps[i].val) != AIC3204_OK) {
            if (report != NULL) {
                report->writes_emitted = writes;
                report->failed_page = steps[i].page;
                report->failed_reg = steps[i].reg;
            }
            return AIC3204_ERR_I2C;
        }
        ++writes;

        if (report != NULL) {
            report->steps_written = i + 1;
            report->writes_emitted = writes;
        }
    }
    return AIC3204_OK;
}

aic3204_status_t aic3204_i2c_init(const aic3204_i2c_hal_t *hal, aic3204_init_report_t *report) {
    return aic3204_i2c_run_sequence(hal, aic3204_init_sequence, aic3204_init_sequence_count,
                                    report);
}

/* ─── divider arithmetic ──────────────────────────────────────────────────*/

static int32_t ppm_error(uint32_t produced, uint32_t target) {
    if (target == 0) {
        return 0;
    }
    const int64_t diff = (int64_t)produced - (int64_t)target;
    const int64_t den = (int64_t)target;
    const int64_t num = diff * 1000000;
    int64_t quotient = num / den;
    int64_t remainder = num % den;
    if (remainder < 0) {
        remainder = -remainder;
    }
    /* Round half away from zero so a symmetric error reports symmetrically. */
    if (remainder * 2 >= den) {
        quotient += (num < 0) ? -1 : 1;
    }
    return (int32_t)quotient;
}

static uint32_t mod_clk_distance(uint32_t dac_mod_clk_hz) {
    return (dac_mod_clk_hz > AIC3204_DAC_MOD_CLK_PREFERRED_HZ)
               ? dac_mod_clk_hz - AIC3204_DAC_MOD_CLK_PREFERRED_HZ
               : AIC3204_DAC_MOD_CLK_PREFERRED_HZ - dac_mod_clk_hz;
}

static uint8_t resource_class_of(uint32_t mdac, uint32_t dosr) {
    const uint32_t raw = (mdac * dosr) / 32U;
    return (raw > AIC3204_PRB_RESOURCE_CLASS_MAX) ? AIC3204_PRB_RESOURCE_CLASS_MAX : (uint8_t)raw;
}

typedef struct {
    uint32_t ndac;
    uint32_t mdac;
    uint32_t dosr;
    uint32_t dac_mod_clk_hz;
    uint32_t fs_hz;
    int32_t error_ppm;
    bool exact;
} divider_candidate_t;

static uint32_t abs_ppm(int32_t value) {
    return (value < 0) ? (uint32_t)(-(int64_t)value) : (uint32_t)value;
}

/* Exact candidates first; among them the largest resource class, then the
 * DAC_MOD_CLK closest to V1's 3 MHz, then the largest DOSR. Deterministic. */
static bool candidate_better(const divider_candidate_t *a, const divider_candidate_t *b) {
    const uint8_t class_a = resource_class_of(a->mdac, a->dosr);
    const uint8_t class_b = resource_class_of(b->mdac, b->dosr);
    if (class_a != class_b) {
        return class_a > class_b;
    }
    const uint32_t distance_a = mod_clk_distance(a->dac_mod_clk_hz);
    const uint32_t distance_b = mod_clk_distance(b->dac_mod_clk_hz);
    if (distance_a != distance_b) {
        return distance_a < distance_b;
    }
    if (a->dosr != b->dosr) {
        return a->dosr > b->dosr;
    }
    if (a->ndac != b->ndac) {
        return a->ndac < b->ndac;
    }
    return a->mdac < b->mdac;
}

static void candidate_to_plan(const divider_candidate_t *candidate, aic3204_divider_plan_t *out) {
    out->ndac = (uint8_t)candidate->ndac;
    out->mdac = (uint8_t)candidate->mdac;
    out->dosr = (uint16_t)candidate->dosr;
    out->ndac_reg = (uint8_t)(candidate->ndac | AIC3204_DIVIDER_POWERED);
    out->mdac_reg = (uint8_t)(candidate->mdac | AIC3204_DIVIDER_POWERED);
    out->dosr_msb = (uint8_t)((candidate->dosr >> 8) & 0xFFU);
    out->dosr_lsb = (uint8_t)(candidate->dosr & 0xFFU);
    out->resource_class = resource_class_of(candidate->mdac, candidate->dosr);
    out->class8_available = (out->resource_class == AIC3204_PRB_RESOURCE_CLASS_MAX);
    out->processing_block = out->class8_available ? AIC3204_PRB_P11 : AIC3204_PRB_P1;
    out->dac_mod_clk_hz = candidate->dac_mod_clk_hz;
    out->fs_hz = candidate->fs_hz;
    out->error_ppm = candidate->error_ppm;
    out->exact = candidate->exact;
}

aic3204_status_t aic3204_plan_dividers(uint32_t mclk_hz, uint32_t fs_hz,
                                       aic3204_divider_plan_t *out) {
    if (out == NULL || mclk_hz == 0 || fs_hz == 0) {
        return AIC3204_ERR_ARG;
    }

    divider_candidate_t best;
    bool have_best = false;
    bool have_exact = false;

    for (uint32_t ndac = 1; ndac <= 8; ++ndac) {
        for (uint32_t mdac = 1; mdac <= 16; ++mdac) {
            const uint32_t product = ndac * mdac;
            if ((mclk_hz % product) != 0) {
                continue;
            }
            const uint32_t dac_mod_clk_hz = mclk_hz / product;
            if (dac_mod_clk_hz < AIC3204_DAC_MOD_CLK_MIN_HZ ||
                dac_mod_clk_hz > AIC3204_DAC_MOD_CLK_MAX_HZ) {
                continue;
            }

            divider_candidate_t candidate;
            candidate.ndac = ndac;
            candidate.mdac = mdac;
            candidate.dac_mod_clk_hz = dac_mod_clk_hz;

            if ((dac_mod_clk_hz % fs_hz) == 0) {
                const uint32_t dosr = dac_mod_clk_hz / fs_hz;
                if (dosr < 1 || dosr > 1024) {
                    continue;
                }
                candidate.dosr = dosr;
                candidate.fs_hz = fs_hz;
                candidate.error_ppm = 0;
                candidate.exact = true;
                if (!have_exact || candidate_better(&candidate, &best)) {
                    best = candidate;
                    have_best = true;
                    have_exact = true;
                }
                continue;
            }

            if (have_exact) {
                continue; /* exact solutions always win; keep scanning them */
            }
            /* Nearest rate this triple can reach, for the not-exact report. */
            uint32_t dosr = (dac_mod_clk_hz + (fs_hz / 2U)) / fs_hz;
            if (dosr < 1) {
                dosr = 1;
            } else if (dosr > 1024) {
                dosr = 1024;
            }
            candidate.dosr = dosr;
            candidate.fs_hz = dac_mod_clk_hz / dosr;
            candidate.error_ppm = ppm_error(candidate.fs_hz, fs_hz);
            candidate.exact = false;

            bool better;
            if (!have_best) {
                better = true;
            } else if (abs_ppm(candidate.error_ppm) != abs_ppm(best.error_ppm)) {
                better = abs_ppm(candidate.error_ppm) < abs_ppm(best.error_ppm);
            } else {
                better = candidate_better(&candidate, &best);
            }
            if (better) {
                best = candidate;
                have_best = true;
            }
        }
    }

    if (!have_best) {
        return AIC3204_ERR_ARG;
    }
    candidate_to_plan(&best, out);
    return AIC3204_OK;
}

/* ─── register-image decode ───────────────────────────────────────────────*/

static void image_reset(aic3204_reg_image_t *image) {
    image->reset_written = false;
    image->clock_mux = 0;
    image->pll_pr = 0;
    image->ndac_reg = 0;
    image->mdac_reg = 0;
    image->dosr = 0;
    image->audio_if_ctrl1 = 0;
    image->audio_if_ctrl2 = 0;
    image->audio_if_ctrl3 = 0;
    image->processing_block = 0;
    image->dac_channel_setup1 = 0;
    image->dac_mute = 0;
    image->p1_pwr_cfg = 0;
    image->p1_hpl_driver = 0;
    image->p1_hpl_route = 0;
    image->p1_hpr_route = 0;
}

void aic3204_decode_image(const aic3204_reg_step_t *steps, size_t count, aic3204_reg_image_t *out) {
    if (out == NULL) {
        return;
    }
    image_reset(out);
    if (steps == NULL) {
        return;
    }

    for (size_t i = 0; i < count; ++i) {
        const aic3204_reg_step_t step = steps[i];
        if (step.page == 0) {
            switch (step.reg) {
            case AIC3204_REG_SOFTWARE_RESET:
                out->reset_written = (step.val & 0x01U) != 0;
                break;
            case AIC3204_REG_CLOCK_MUX:
                out->clock_mux = step.val;
                break;
            case AIC3204_REG_PLL_PR:
                out->pll_pr = step.val;
                break;
            case AIC3204_REG_NDAC:
                out->ndac_reg = step.val;
                break;
            case AIC3204_REG_MDAC:
                out->mdac_reg = step.val;
                break;
            case AIC3204_REG_DOSR_MSB:
                out->dosr = (uint16_t)(((uint16_t)step.val << 8) | (out->dosr & 0x00FFU));
                break;
            case AIC3204_REG_DOSR_LSB:
                out->dosr = (uint16_t)((out->dosr & 0xFF00U) | step.val);
                break;
            case AIC3204_REG_AUDIO_IF_CTRL1:
                out->audio_if_ctrl1 = step.val;
                break;
            case AIC3204_REG_AUDIO_IF_CTRL2:
                out->audio_if_ctrl2 = step.val;
                break;
            case AIC3204_REG_AUDIO_IF_CTRL3:
                out->audio_if_ctrl3 = step.val;
                break;
            case AIC3204_REG_DAC_PRB:
                out->processing_block = step.val;
                break;
            case AIC3204_REG_DAC_CHANNEL_SETUP1:
                out->dac_channel_setup1 = step.val;
                break;
            case AIC3204_REG_DAC_MUTE:
                out->dac_mute = step.val;
                break;
            default:
                break;
            }
        } else if (step.page == 1) {
            switch (step.reg) {
            case AIC3204_REG_PWR_CFG:
                out->p1_pwr_cfg = step.val;
                break;
            case AIC3204_REG_HPL_DRIVER:
                out->p1_hpl_driver = step.val;
                break;
            case AIC3204_REG_HPL_ROUTE:
                out->p1_hpl_route = step.val;
                break;
            case AIC3204_REG_HPR_ROUTE:
                out->p1_hpr_route = step.val;
                break;
            default:
                break;
            }
        }
    }
}

uint32_t aic3204_image_fs_hz(const aic3204_reg_image_t *image, uint32_t mclk_hz) {
    if (image == NULL || mclk_hz == 0) {
        return 0;
    }
    if ((image->ndac_reg & AIC3204_DIVIDER_POWERED) == 0 ||
        (image->mdac_reg & AIC3204_DIVIDER_POWERED) == 0) {
        return 0;
    }
    const uint32_t ndac = (uint32_t)(image->ndac_reg & 0x7FU);
    const uint32_t mdac = (uint32_t)(image->mdac_reg & 0x7FU);
    if (ndac == 0 || mdac == 0 || image->dosr == 0) {
        return 0;
    }
    return mclk_hz / (ndac * mdac * (uint32_t)image->dosr);
}

uint8_t aic3204_image_resource_class(const aic3204_reg_image_t *image) {
    if (image == NULL) {
        return 0;
    }
    const uint32_t mdac = (uint32_t)(image->mdac_reg & 0x7FU);
    if (mdac == 0) {
        return 0;
    }
    return resource_class_of(mdac, (uint32_t)image->dosr);
}
