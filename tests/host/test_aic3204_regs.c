/* SPDX-License-Identifier: BSD-3-Clause */
/* test_aic3204_regs.c — replay the AIC3204 cold-start sequence against a fake
 * I2C and assert every register write, in order.
 *
 * The golden below is written out independently of src/aic3204_i2c.c on
 * purpose: it is the artefact that catches an accidental edit to the sequence.
 * Provenance for each value is V1's shipped table
 * (FIRMWARE_0/src/aic3204.c:590-656) or the clock arithmetic this board
 * requires, noted per step.
 */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "aic3204_i2c.h"

#define FAKE_LOG_CAPACITY 128U
#define FAKE_PAGES 8U
#define FAKE_REGS 128U

typedef struct {
    uint8_t page;
    uint8_t reg;
    uint8_t val;
    bool is_page_select;
} fake_write_t;

typedef struct {
    fake_write_t writes[FAKE_LOG_CAPACITY];
    size_t count;
    uint8_t current_page;
    uint8_t regfile[FAKE_PAGES][FAKE_REGS];
    /* 1-based write ordinal that must fail; 0 = never fail. */
    size_t fail_on_write;
    size_t calls;
} fake_i2c_t;

static aic3204_status_t fake_select_page(void *context, uint8_t page) {
    fake_i2c_t *fake = (fake_i2c_t *)context;
    ++fake->calls;
    if (fake->fail_on_write != 0 && fake->calls == fake->fail_on_write) {
        return AIC3204_ERR_I2C;
    }
    if (fake->count < FAKE_LOG_CAPACITY) {
        fake->writes[fake->count].page = page;
        fake->writes[fake->count].reg = AIC3204_PAGE_SELECT_REG;
        fake->writes[fake->count].val = page;
        fake->writes[fake->count].is_page_select = true;
        ++fake->count;
    }
    fake->current_page = page;
    return AIC3204_OK;
}

static aic3204_status_t fake_write_reg(void *context, uint8_t reg, uint8_t value) {
    fake_i2c_t *fake = (fake_i2c_t *)context;
    ++fake->calls;
    if (fake->fail_on_write != 0 && fake->calls == fake->fail_on_write) {
        return AIC3204_ERR_I2C;
    }
    if (fake->count < FAKE_LOG_CAPACITY) {
        fake->writes[fake->count].page = fake->current_page;
        fake->writes[fake->count].reg = reg;
        fake->writes[fake->count].val = value;
        fake->writes[fake->count].is_page_select = false;
        ++fake->count;
    }
    if (fake->current_page < FAKE_PAGES && reg < FAKE_REGS) {
        fake->regfile[fake->current_page][reg] = value;
    }
    return AIC3204_OK;
}

static void fake_init(fake_i2c_t *fake) {
    memset(fake, 0, sizeof(*fake));
    fake->current_page = AIC3204_NO_PAGE;
}

/* The expected wire sequence: page-select writes are marked with
 * is_page_select and carry the page in `val`. */
typedef struct {
    uint8_t page;
    uint8_t reg;
    uint8_t val;
    bool is_page_select;
} expected_write_t;

static const expected_write_t k_expected[] = {
    /* Page 0 (V1 seq_a). */
    {0, AIC3204_PAGE_SELECT_REG, 0, true},
    {0, AIC3204_REG_SOFTWARE_RESET, 0x01, false}, /* V1 :592 */
    {0, AIC3204_REG_CLOCK_MUX, 0x00, false},      /* V1 :595 — CODEC_CLKIN = MCLK */
    {0, AIC3204_REG_PLL_PR, 0x11, false},         /* V1 :596 — P = 1, R = 1, PLL off */
    /* Dividers (V1 seq_b, values changed for 48 kHz). */
    {0, AIC3204_REG_NDAC, 0x81, false},     /* NDAC = 1, powered — V1 :601 */
    {0, AIC3204_REG_MDAC, 0x85, false},     /* MDAC = 5, powered — V1 had 0x84 */
    {0, AIC3204_REG_DOSR_MSB, 0x00, false}, /* DOSR = 50 — V1 had 64 */
    {0, AIC3204_REG_DOSR_LSB, 0x32, false}, /* 12 MHz / 1 / 5 / 50 = 48 000 Hz */
    /* Audio interface (V1 :606-619, byte-identical). */
    {0, AIC3204_REG_AUDIO_IF_CTRL1, 0x00, false}, /* I2S, 16-bit, slave */
    {0, AIC3204_REG_AUDIO_IF_CTRL2, 0x00, false}, /* no data offset */
    {0, AIC3204_REG_AUDIO_IF_CTRL3, 0x08, false}, /* BCLK polarity inverted */
    /* Page 1 analog bring-up (V1 :621-630, byte-identical). */
    {1, AIC3204_PAGE_SELECT_REG, 1, true},
    {1, AIC3204_REG_PWR_CFG, 0x08, false},
    {1, AIC3204_REG_LDO_CTRL, 0x01, false},
    {1, AIC3204_REG_REF_POWER, 0x01, false},
    {1, AIC3204_REG_HP_COMMON_MODE, 0x00, false},
    {1, AIC3204_REG_LDAC_ROUTE, 0x08, false},
    {1, AIC3204_REG_RDAC_ROUTE, 0x08, false},
    /* Page 1 routing/drivers (V1 seq_c, byte-identical). */
    {1, AIC3204_REG_HPL_ROUTE, 0x08, false},
    {1, AIC3204_REG_HPR_ROUTE, 0x08, false},
    {1, AIC3204_REG_HPL_GAIN, 0x00, false},
    {1, AIC3204_REG_HPR_GAIN, 0x00, false},
    {1, AIC3204_REG_HP_POP, 0x25, false},
    {1, AIC3204_REG_HPL_DRIVER, 0x30, false},
    /* Back to page 0: processing block and DAC setup. */
    {0, AIC3204_PAGE_SELECT_REG, 0, true},
    {0, AIC3204_REG_DAC_PRB, AIC3204_PRB_P1, false}, /* class 7 < 8, so not P11 */
    {0, AIC3204_REG_DAC_CHANNEL_SETUP1, 0xD4, false},
    {0, AIC3204_REG_DAC_MUTE, 0x00, false},
    {0, AIC3204_REG_DAC_L_GAIN, 0x00, false},
    {0, AIC3204_REG_DAC_R_GAIN, 0x00, false},
};

static void test_sequence_is_replayed_in_order(void) {
    fake_i2c_t fake;
    fake_init(&fake);
    const aic3204_i2c_hal_t hal = {
        .select_page = fake_select_page,
        .write_reg = fake_write_reg,
        .context = &fake,
    };

    aic3204_init_report_t report;
    assert(aic3204_i2c_init(&hal, &report) == AIC3204_OK);

    const size_t expected_count = sizeof(k_expected) / sizeof(k_expected[0]);
    assert(fake.count == expected_count);
    assert(report.steps_written == aic3204_init_sequence_count);
    assert(report.writes_emitted == expected_count);
    assert(report.failed_page == AIC3204_NO_PAGE);

    for (size_t i = 0; i < expected_count; ++i) {
        assert(fake.writes[i].page == k_expected[i].page);
        assert(fake.writes[i].reg == k_expected[i].reg);
        assert(fake.writes[i].val == k_expected[i].val);
        assert(fake.writes[i].is_page_select == k_expected[i].is_page_select);
    }

    /* Exactly three page switches: 0 -> 1 -> 0. A redundant page write would
     * mean the cache is not doing its job (V1 aic3204.c:362-378). */
    size_t page_selects = 0;
    for (size_t i = 0; i < fake.count; ++i) {
        if (fake.writes[i].is_page_select) {
            ++page_selects;
        }
    }
    assert(page_selects == 3U);
}

static void test_sequence_lands_in_a_decodable_register_file(void) {
    fake_i2c_t fake;
    fake_init(&fake);
    const aic3204_i2c_hal_t hal = {
        .select_page = fake_select_page,
        .write_reg = fake_write_reg,
        .context = &fake,
    };
    assert(aic3204_i2c_init(&hal, NULL) == AIC3204_OK);

    /* The fake's register file is the model: assert on meaning, not on bytes. */
    assert(fake.regfile[0][AIC3204_REG_SOFTWARE_RESET] == 0x01);
    assert(fake.regfile[0][AIC3204_REG_CLOCK_MUX] == 0x00);
    assert(fake.regfile[0][AIC3204_REG_AUDIO_IF_CTRL1] == 0x00);
    assert(fake.regfile[0][AIC3204_REG_DAC_MUTE] == 0x00);
    assert(fake.regfile[1][AIC3204_REG_HPL_DRIVER] == 0x30);
    assert(fake.regfile[1][AIC3204_REG_HPL_ROUTE] == 0x08);

    aic3204_reg_image_t image;
    aic3204_decode_image(aic3204_init_sequence, aic3204_init_sequence_count, &image);
    assert(image.reset_written);
    assert(image.audio_if_ctrl1 == 0x00);
    assert(image.audio_if_ctrl3 == 0x08);
    assert(image.dac_mute == 0x00);
    assert(image.processing_block == AIC3204_PRB_P1);
    assert(image.dac_channel_setup1 == 0xD4);
    assert(image.p1_hpl_driver == 0x30);
    assert(image.p1_hpl_route == 0x08);
    assert(image.p1_hpr_route == 0x08);

    /* Decoded rate and class: 12 MHz / (1 * 5 * 50) = 48 000 Hz, class 7. */
    assert(aic3204_image_fs_hz(&image, AIC3204_MCLK_HZ) == 48000U);
    assert(aic3204_image_resource_class(&image) == 7U);
}

static void test_table_matches_the_divider_arithmetic(void) {
    aic3204_divider_plan_t plan;
    assert(aic3204_plan_dividers(AIC3204_MCLK_HZ, AIC3204_FS_HZ, &plan) == AIC3204_OK);
    assert(plan.exact);
    assert(plan.error_ppm == 0);
    assert(plan.fs_hz == 48000U);
    assert(plan.ndac == 1U);
    assert(plan.mdac == 5U);
    assert(plan.dosr == 50U);
    assert(plan.dac_mod_clk_hz == 2400000U);
    assert(plan.resource_class == 7U);
    assert(!plan.class8_available);
    assert(plan.processing_block == AIC3204_PRB_P1);

    /* The table must be the plan, byte for byte. */
    aic3204_reg_image_t image;
    aic3204_decode_image(aic3204_init_sequence, aic3204_init_sequence_count, &image);
    assert(image.ndac_reg == plan.ndac_reg);
    assert(image.mdac_reg == plan.mdac_reg);
    assert(image.dosr == plan.dosr);
    assert(image.processing_block == plan.processing_block);
    assert(plan.ndac_reg == 0x81);
    assert(plan.mdac_reg == 0x85);
    assert(plan.dosr_msb == 0x00);
    assert(plan.dosr_lsb == 0x32);
}

static void test_v1_rate_would_have_kept_class_eight(void) {
    /* V1's 46 875 Hz from the same 12 MHz: NDAC 1 * MDAC 4 * DOSR 64 = 256
     * gives class 8, which is why V1 could use PRB_P11. At 48 kHz the class
     * drops to 7 and P11 is no longer legal. */
    aic3204_divider_plan_t plan;
    assert(aic3204_plan_dividers(AIC3204_MCLK_HZ, 46875U, &plan) == AIC3204_OK);
    assert(plan.exact);
    assert(plan.fs_hz == 46875U);
    assert(plan.ndac == 1U);
    assert(plan.mdac == 4U);
    assert(plan.dosr == 64U);
    assert(plan.resource_class == 8U);
    assert(plan.class8_available);
    assert(plan.processing_block == AIC3204_PRB_P11);
}

static void test_failed_write_stops_the_sequence(void) {
    fake_i2c_t fake;
    fake_init(&fake);
    /* Fail on the 6th bus transaction: the 5th write is MDAC (P0R0C). */
    fake.fail_on_write = 6U;
    const aic3204_i2c_hal_t hal = {
        .select_page = fake_select_page,
        .write_reg = fake_write_reg,
        .context = &fake,
    };

    aic3204_init_report_t report;
    assert(aic3204_i2c_init(&hal, &report) == AIC3204_ERR_I2C);
    assert(report.failed_page == 0U);
    assert(report.failed_reg == AIC3204_REG_MDAC);
    /* Four steps completed (reset, clock mux, PLL, NDAC); the fifth — MDAC — is
     * the write that NAKed, so it is recorded but not counted as written. */
    assert(report.steps_written == 4U);
    assert(report.writes_emitted == 5U);
    /* The sequence stopped: no page-1 traffic followed the failure. */
    assert(fake.count == 5U);
}

static void test_argument_checks(void) {
    fake_i2c_t fake;
    fake_init(&fake);
    aic3204_init_report_t report;

    assert(aic3204_i2c_init(NULL, &report) == AIC3204_ERR_ARG);
    const aic3204_i2c_hal_t no_write = {
        .select_page = fake_select_page,
        .write_reg = NULL,
        .context = &fake,
    };
    assert(aic3204_i2c_init(&no_write, &report) == AIC3204_ERR_ARG);
    const aic3204_i2c_hal_t no_select = {
        .select_page = NULL,
        .write_reg = fake_write_reg,
        .context = &fake,
    };
    assert(aic3204_i2c_init(&no_select, &report) == AIC3204_ERR_ARG);

    aic3204_divider_plan_t plan;
    assert(aic3204_plan_dividers(0U, 48000U, &plan) == AIC3204_ERR_ARG);
    assert(aic3204_plan_dividers(AIC3204_MCLK_HZ, 0U, &plan) == AIC3204_ERR_ARG);
    assert(aic3204_plan_dividers(AIC3204_MCLK_HZ, AIC3204_FS_HZ, NULL) == AIC3204_ERR_ARG);
}

static void test_unreachable_rate_is_reported_not_hidden(void) {
    /* 12 MHz cannot divide to 44 100 Hz: the plan must say so. */
    aic3204_divider_plan_t plan;
    assert(aic3204_plan_dividers(AIC3204_MCLK_HZ, 44100U, &plan) == AIC3204_OK);
    assert(!plan.exact);
    assert(plan.fs_hz != 44100U);
    assert(plan.error_ppm != 0);
}

int main(void) {
    test_sequence_is_replayed_in_order();
    test_sequence_lands_in_a_decodable_register_file();
    test_table_matches_the_divider_arithmetic();
    test_v1_rate_would_have_kept_class_eight();
    test_failed_write_stops_the_sequence();
    test_argument_checks();
    test_unreachable_rate_is_reported_not_hidden();
    return 0;
}
