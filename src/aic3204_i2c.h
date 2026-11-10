/* SPDX-License-Identifier: BSD-3-Clause */
/* aic3204_i2c.h — TLV320AIC3204 bring-up as a table-driven I2C sequence.
 *
 * The codec is programmed, never abstracted: the register sequence below is a
 * fixed, ordered list replayed byte for byte, and the only thing the platform
 * supplies is the two I2C primitives in `aic3204_i2c_hal_t` (page select and a
 * single-register write). That vtable is the entire hardware boundary, so the
 * sequence, the page cache and the divider arithmetic run unchanged against a
 * fake I2C in `tests/host/test_aic3204_regs.c` — no #ifdef, no hardware.
 *
 * Provenance: the sequence mirrors V1's shipped register programming
 * (FIRMWARE_0/src/aic3204.c:590-656, three tables run in order a→b→c by
 * run_seq at :658-675; page-select-on-change mirrors codec_write at
 * :362-378). Values differ only where this board's clock tree forces it, and
 * every deviation is called out at the step it affects and justified in
 * docs/AUDIO.md.
 *
 * Purity: no heap, no float, no stdio, no libc call. All arithmetic is
 * unsigned/signed integer over caller-supplied values.
 */
#ifndef AP510_AIC3204_I2C_H
#define AP510_AIC3204_I2C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- device and clock inputs ------------------------------------------- */

/* 7-bit I2C address of the codec on the KIN board (V1 aic3204.h:5). */
#define AIC3204_I2C_ADDR_7BIT ((uint8_t)0x18)

/* Writing register 0x00 on page 0 moves the codec's page pointer; every other
 * write lands in the current page (V1 aic3204.c:362-378). */
#define AIC3204_PAGE_SELECT_REG ((uint8_t)0x00)
#define AIC3204_NO_PAGE ((uint8_t)0xFF) /* "page unknown", invalidates the cache */

/* Codec master clock. The board feeds MCLK from I2S0_MCLK_OUT, which this
 * template programs as HFRC 48 MHz / 4 = 12 MHz (I2S0MCLKOUTCRM.I2S0MCLKOUTCLKDIV
 * = 3, "0=DIV1; 1=DIV2, ..." — apollo510L.h:1486). Integer divider, no PLL. */
#define AIC3204_MCLK_HZ ((uint32_t)12000000)

/* Nominal output rate. See aic3204_plan_dividers() for the exact arithmetic. */
#define AIC3204_FS_HZ ((uint32_t)48000)

/* DAC modulator clock limits (SLAA557 §2.4.6; the same rule V1 cites at
 * FIRMWARE_0/src/aic3204.c:645-649). */
#define AIC3204_DAC_MOD_CLK_MIN_HZ ((uint32_t)280000)
#define AIC3204_DAC_MOD_CLK_MAX_HZ ((uint32_t)6200000)

/* Preferred operating point, borrowed from V1: DAC_MOD_CLK = 3 MHz
 * (12 MHz / (1 * 4)). Only a tie-break; see aic3204_plan_dividers(). */
#define AIC3204_DAC_MOD_CLK_PREFERRED_HZ ((uint32_t)3000000)

/* ---- register addresses used by the sequence --------------------------- */

/* Page 0 */
#define AIC3204_REG_SOFTWARE_RESET ((uint8_t)0x01)
#define AIC3204_REG_CLOCK_MUX ((uint8_t)0x04)
#define AIC3204_REG_PLL_PR ((uint8_t)0x05)
#define AIC3204_REG_NDAC ((uint8_t)0x0B)
#define AIC3204_REG_MDAC ((uint8_t)0x0C)
#define AIC3204_REG_DOSR_MSB ((uint8_t)0x0D)
#define AIC3204_REG_DOSR_LSB ((uint8_t)0x0E)
#define AIC3204_REG_AUDIO_IF_CTRL1 ((uint8_t)0x1B)
#define AIC3204_REG_AUDIO_IF_CTRL2 ((uint8_t)0x1C)
#define AIC3204_REG_AUDIO_IF_CTRL3 ((uint8_t)0x1D)
#define AIC3204_REG_DAC_PRB ((uint8_t)0x3C)
#define AIC3204_REG_DAC_CHANNEL_SETUP1 ((uint8_t)0x3F)
#define AIC3204_REG_DAC_MUTE ((uint8_t)0x40)
#define AIC3204_REG_DAC_L_GAIN ((uint8_t)0x41)
#define AIC3204_REG_DAC_R_GAIN ((uint8_t)0x42)

/* Page 1 */
#define AIC3204_REG_PWR_CFG ((uint8_t)0x01)
#define AIC3204_REG_LDO_CTRL ((uint8_t)0x02)
#define AIC3204_REG_LDAC_ROUTE ((uint8_t)0x03)
#define AIC3204_REG_RDAC_ROUTE ((uint8_t)0x04)
#define AIC3204_REG_HPL_DRIVER ((uint8_t)0x09)
#define AIC3204_REG_HP_COMMON_MODE ((uint8_t)0x0A)
#define AIC3204_REG_HPL_ROUTE ((uint8_t)0x0C)
#define AIC3204_REG_HPR_ROUTE ((uint8_t)0x0D)
#define AIC3204_REG_HPL_GAIN ((uint8_t)0x10)
#define AIC3204_REG_HPR_GAIN ((uint8_t)0x11)
#define AIC3204_REG_HP_POP ((uint8_t)0x14)
#define AIC3204_REG_REF_POWER ((uint8_t)0x7B)

/* NDAC/MDAC power bit (bit 7) — the divider is only running when set. */
#define AIC3204_DIVIDER_POWERED ((uint8_t)0x80)

/* Processing block written to P0R60. P11 (0x0B) is V1's choice and needs
 * resource class 8; P1 (0x01) needs class 1. See aic3204_plan_dividers(). */
#define AIC3204_PRB_P1 ((uint8_t)0x01)
#define AIC3204_PRB_P11 ((uint8_t)0x0B)
#define AIC3204_PRB_RESOURCE_CLASS_MAX ((uint8_t)8)

/* ---- status ------------------------------------------------------------ */

#if !defined(AP510_AIC3204_STATUS_T)
#define AP510_AIC3204_STATUS_T
typedef enum {
    AIC3204_OK = 0,
    AIC3204_ERR_I2C,
    AIC3204_ERR_ARG,
} aic3204_status_t;
#endif /* AP510_AIC3204_STATUS_T */

/* One step of the register sequence. `page` is the codec page the step belongs
 * to; the runner emits a page-select write whenever it changes. */
typedef struct {
    uint8_t page;
    uint8_t reg;
    uint8_t val;
} aic3204_reg_step_t;

/* ---- HAL vtable: the whole hardware boundary --------------------------- */

typedef struct {
    /* Point the codec at `page` (writes AIC3204_PAGE_SELECT_REG on page 0). */
    aic3204_status_t (*select_page)(void *context, uint8_t page);
    /* Write one byte into the currently selected page. */
    aic3204_status_t (*write_reg)(void *context, uint8_t reg, uint8_t value);
    void *context;
} aic3204_i2c_hal_t;

/* What the runner did, for a caller that wants to log or retry precisely. */
typedef struct {
    size_t steps_written;  /* sequence steps completed */
    size_t writes_emitted; /* including page-select writes */
    uint8_t failed_page;   /* AIC3204_NO_PAGE when nothing failed */
    uint8_t failed_reg;
} aic3204_init_report_t;

/* ---- sequence ---------------------------------------------------------- */

/* The full cold-start sequence, V1's tables a, b and c concatenated in the
 * order V1 runs them. Fixed and static on purpose: it is replayed, never
 * generated, so a diff to a register value is visible in review. */
extern const aic3204_reg_step_t aic3204_init_sequence[];
extern const size_t aic3204_init_sequence_count;

/* Replay `steps` through `hal`, emitting a page select only when the page
 * changes (the codec keeps its page pointer; the runner's cache starts
 * invalid). Stops at the first failing write and records it in `report`.
 * `report` may be NULL. */
aic3204_status_t aic3204_i2c_run_sequence(const aic3204_i2c_hal_t *hal,
                                          const aic3204_reg_step_t *steps, size_t count,
                                          aic3204_init_report_t *report);

/* Replay aic3204_init_sequence[]. */
aic3204_status_t aic3204_i2c_init(const aic3204_i2c_hal_t *hal, aic3204_init_report_t *report);

/* ---- divider arithmetic (host-proven) ---------------------------------- */

typedef struct {
    uint8_t ndac;             /* 1..128 */
    uint8_t mdac;             /* 1..128 */
    uint16_t dosr;            /* 1..1024 */
    uint8_t ndac_reg;         /* P0R11 value: ndac | 0x80 */
    uint8_t mdac_reg;         /* P0R12 value: mdac | 0x80 */
    uint8_t dosr_msb;         /* P0R13 */
    uint8_t dosr_lsb;         /* P0R14 */
    uint8_t processing_block; /* P0R60 value */
    uint8_t resource_class;   /* min(8, mdac * dosr / 32) */
    bool class8_available;    /* resource_class == 8 => PRB_P11 is legal */
    uint32_t dac_mod_clk_hz;  /* mclk / (ndac * mdac) */
    uint32_t fs_hz;           /* rate the triple actually produces */
    int32_t error_ppm;        /* (fs_hz - fs_target) * 1e6 / fs_target, rounded */
    bool exact;               /* fs_hz == fs_target */
} aic3204_divider_plan_t;

/* Pick NDAC/MDAC/DOSR for `fs_hz` from `mclk_hz`.
 *
 * DAC_MOD_CLK = MCLK / (NDAC * MDAC); DAC_fs = DAC_MOD_CLK / DOSR, so
 * MCLK = NDAC * MDAC * DOSR * DAC_fs. The search keeps only triples that hit
 * `fs_hz` exactly with DAC_MOD_CLK inside the datasheet window, then prefers
 * (1) the largest resource class, (2) DAC_MOD_CLK closest to V1's 3 MHz,
 * (3) the largest DOSR. If no triple is exact the closest rate is returned
 * with exact = false. Deterministic: same inputs, same plan. */
aic3204_status_t aic3204_plan_dividers(uint32_t mclk_hz, uint32_t fs_hz,
                                       aic3204_divider_plan_t *out);

/* ---- register-image decode (host-proven) ------------------------------- */

/* The registers the arithmetic depends on, as last written. */
typedef struct {
    bool reset_written;
    uint8_t clock_mux;
    uint8_t pll_pr;
    uint8_t ndac_reg;
    uint8_t mdac_reg;
    uint16_t dosr;
    uint8_t audio_if_ctrl1;
    uint8_t audio_if_ctrl2;
    uint8_t audio_if_ctrl3;
    uint8_t processing_block;
    uint8_t dac_channel_setup1;
    uint8_t dac_mute;
    uint8_t p1_pwr_cfg;
    uint8_t p1_hpl_driver;
    uint8_t p1_hpl_route;
    uint8_t p1_hpr_route;
} aic3204_reg_image_t;

/* Fold an ordered step list into the decoded image (last write wins). Lets a
 * test assert on meaning — "the DAC runs at 48 000 Hz" — instead of on a byte
 * list, without a second copy of the sequence. */
void aic3204_decode_image(const aic3204_reg_step_t *steps, size_t count, aic3204_reg_image_t *out);

/* Rate implied by the image's NDAC/MDAC/DOSR at `mclk_hz` (0 if the dividers
 * are not powered or the triple is zero). */
uint32_t aic3204_image_fs_hz(const aic3204_reg_image_t *image, uint32_t mclk_hz);

/* Resource class implied by the image, min(8, mdac * dosr / 32). */
uint8_t aic3204_image_resource_class(const aic3204_reg_image_t *image);

#ifdef __cplusplus
}
#endif

#endif /* AP510_AIC3204_I2C_H */
