/* SPDX-License-Identifier: BSD-3-Clause */
/* test_audio_eq_wiring.c — the preset -> AIC3204 register bridge, the live
 * output_init call site, and the untouched AUDA1777 family.
 *
 * The warm golden is a literal byte list taken from the authority's plan; it
 * is deliberately independent of src/audio_eq.c, so a change to the packing
 * order or to the preset coefficients fails here rather than being absorbed
 * by a second copy of the same arithmetic.
 */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "audio_eq.h"
#include "audio_service.h"
#include "i2s_out.h"

#define FAKE_LOG_CAPACITY 256U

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
    size_t calls;
    size_t fail_on_write;
} fake_i2c_t;

static aic3204_status_t fake_select_page(void *context, uint8_t page) {
    fake_i2c_t *fake = (fake_i2c_t *)context;
    ++fake->calls;
    if (fake->fail_on_write != 0U && fake->calls == fake->fail_on_write) {
        return AIC3204_ERR_I2C;
    }
    assert(fake->count < FAKE_LOG_CAPACITY);
    fake->writes[fake->count++] = (fake_write_t){page, AIC3204_PAGE_SELECT_REG, page, true};
    fake->current_page = page;
    return AIC3204_OK;
}

static aic3204_status_t fake_write_reg(void *context, uint8_t reg, uint8_t value) {
    fake_i2c_t *fake = (fake_i2c_t *)context;
    ++fake->calls;
    if (fake->fail_on_write != 0U && fake->calls == fake->fail_on_write) {
        return AIC3204_ERR_I2C;
    }
    assert(fake->count < FAKE_LOG_CAPACITY);
    fake->writes[fake->count++] =
        (fake_write_t){fake->current_page, reg, value, false};
    return AIC3204_OK;
}

static void fake_init(fake_i2c_t *fake) {
    memset(fake, 0, sizeof(*fake));
    fake->current_page = AIC3204_NO_PAGE;
}

typedef struct {
    uint8_t page;
    uint8_t reg;
    uint8_t val;
    bool is_page_select;
} expected_write_t;

/* Warm: 183 register steps + five page selects = 188 bus writes. */
static const expected_write_t k_expected_warm[] = {
/* 188 writes, 183 steps */
    {0, 0x00, 0x00, true},
    {0, 0x3C, 0x01, false},
    {44, 0x00, 0x2C, true},
    {44, 0x0C, 0x7F, false},
    {44, 0x0D, 0xFF, false},
    {44, 0x0E, 0xFF, false},
    {44, 0x10, 0x83, false},
    {44, 0x11, 0xDF, false},
    {44, 0x12, 0xA7, false},
    {44, 0x14, 0x78, false},
    {44, 0x15, 0x7A, false},
    {44, 0x16, 0xFC, false},
    {44, 0x18, 0x7C, false},
    {44, 0x19, 0xBD, false},
    {44, 0x1A, 0x86, false},
    {44, 0x1C, 0x86, false},
    {44, 0x1D, 0x5B, false},
    {44, 0x1E, 0x7E, false},
    {44, 0x20, 0x7F, false},
    {44, 0x21, 0xFF, false},
    {44, 0x22, 0xFF, false},
    {44, 0x24, 0x00, false},
    {44, 0x25, 0x00, false},
    {44, 0x26, 0x00, false},
    {44, 0x28, 0x00, false},
    {44, 0x29, 0x00, false},
    {44, 0x2A, 0x00, false},
    {44, 0x2C, 0x00, false},
    {44, 0x2D, 0x00, false},
    {44, 0x2E, 0x00, false},
    {44, 0x30, 0x00, false},
    {44, 0x31, 0x00, false},
    {44, 0x32, 0x00, false},
    {44, 0x34, 0x7F, false},
    {44, 0x35, 0xFF, false},
    {44, 0x36, 0xFF, false},
    {44, 0x38, 0x00, false},
    {44, 0x39, 0x00, false},
    {44, 0x3A, 0x00, false},
    {44, 0x3C, 0x00, false},
    {44, 0x3D, 0x00, false},
    {44, 0x3E, 0x00, false},
    {44, 0x40, 0x00, false},
    {44, 0x41, 0x00, false},
    {44, 0x42, 0x00, false},
    {44, 0x44, 0x00, false},
    {44, 0x45, 0x00, false},
    {44, 0x46, 0x00, false},
    {44, 0x48, 0x7F, false},
    {44, 0x49, 0xFF, false},
    {44, 0x4A, 0xFF, false},
    {44, 0x4C, 0x00, false},
    {44, 0x4D, 0x00, false},
    {44, 0x4E, 0x00, false},
    {44, 0x50, 0x00, false},
    {44, 0x51, 0x00, false},
    {44, 0x52, 0x00, false},
    {44, 0x54, 0x00, false},
    {44, 0x55, 0x00, false},
    {44, 0x56, 0x00, false},
    {44, 0x58, 0x00, false},
    {44, 0x59, 0x00, false},
    {44, 0x5A, 0x00, false},
    {44, 0x5C, 0x7F, false},
    {44, 0x5D, 0xFF, false},
    {44, 0x5E, 0xFF, false},
    {44, 0x60, 0x00, false},
    {44, 0x61, 0x00, false},
    {44, 0x62, 0x00, false},
    {44, 0x64, 0x00, false},
    {44, 0x65, 0x00, false},
    {44, 0x66, 0x00, false},
    {44, 0x68, 0x00, false},
    {44, 0x69, 0x00, false},
    {44, 0x6A, 0x00, false},
    {44, 0x6C, 0x00, false},
    {44, 0x6D, 0x00, false},
    {44, 0x6E, 0x00, false},
    {44, 0x70, 0x7F, false},
    {44, 0x71, 0xFF, false},
    {44, 0x72, 0xFF, false},
    {44, 0x74, 0x00, false},
    {44, 0x75, 0x00, false},
    {44, 0x76, 0x00, false},
    {44, 0x78, 0x00, false},
    {44, 0x79, 0x00, false},
    {44, 0x7A, 0x00, false},
    {44, 0x7C, 0x00, false},
    {44, 0x7D, 0x00, false},
    {44, 0x7E, 0x00, false},
    {45, 0x00, 0x2D, true},
    {45, 0x08, 0x00, false},
    {45, 0x09, 0x00, false},
    {45, 0x0A, 0x00, false},
    {45, 0x14, 0x7F, false},
    {45, 0x15, 0xFF, false},
    {45, 0x16, 0xFF, false},
    {45, 0x18, 0x83, false},
    {45, 0x19, 0xDF, false},
    {45, 0x1A, 0xA7, false},
    {45, 0x1C, 0x78, false},
    {45, 0x1D, 0x7A, false},
    {45, 0x1E, 0xFC, false},
    {45, 0x20, 0x7C, false},
    {45, 0x21, 0xBD, false},
    {45, 0x22, 0x86, false},
    {45, 0x24, 0x86, false},
    {45, 0x25, 0x5B, false},
    {45, 0x26, 0x7E, false},
    {45, 0x28, 0x7F, false},
    {45, 0x29, 0xFF, false},
    {45, 0x2A, 0xFF, false},
    {45, 0x2C, 0x00, false},
    {45, 0x2D, 0x00, false},
    {45, 0x2E, 0x00, false},
    {45, 0x30, 0x00, false},
    {45, 0x31, 0x00, false},
    {45, 0x32, 0x00, false},
    {45, 0x34, 0x00, false},
    {45, 0x35, 0x00, false},
    {45, 0x36, 0x00, false},
    {45, 0x38, 0x00, false},
    {45, 0x39, 0x00, false},
    {45, 0x3A, 0x00, false},
    {45, 0x3C, 0x7F, false},
    {45, 0x3D, 0xFF, false},
    {45, 0x3E, 0xFF, false},
    {45, 0x40, 0x00, false},
    {45, 0x41, 0x00, false},
    {45, 0x42, 0x00, false},
    {45, 0x44, 0x00, false},
    {45, 0x45, 0x00, false},
    {45, 0x46, 0x00, false},
    {45, 0x48, 0x00, false},
    {45, 0x49, 0x00, false},
    {45, 0x4A, 0x00, false},
    {45, 0x4C, 0x00, false},
    {45, 0x4D, 0x00, false},
    {45, 0x4E, 0x00, false},
    {45, 0x50, 0x7F, false},
    {45, 0x51, 0xFF, false},
    {45, 0x52, 0xFF, false},
    {45, 0x54, 0x00, false},
    {45, 0x55, 0x00, false},
    {45, 0x56, 0x00, false},
    {45, 0x58, 0x00, false},
    {45, 0x59, 0x00, false},
    {45, 0x5A, 0x00, false},
    {45, 0x5C, 0x00, false},
    {45, 0x5D, 0x00, false},
    {45, 0x5E, 0x00, false},
    {45, 0x60, 0x00, false},
    {45, 0x61, 0x00, false},
    {45, 0x62, 0x00, false},
    {45, 0x64, 0x7F, false},
    {45, 0x65, 0xFF, false},
    {45, 0x66, 0xFF, false},
    {45, 0x68, 0x00, false},
    {45, 0x69, 0x00, false},
    {45, 0x6A, 0x00, false},
    {45, 0x6C, 0x00, false},
    {45, 0x6D, 0x00, false},
    {45, 0x6E, 0x00, false},
    {45, 0x70, 0x00, false},
    {45, 0x71, 0x00, false},
    {45, 0x72, 0x00, false},
    {45, 0x74, 0x00, false},
    {45, 0x75, 0x00, false},
    {45, 0x76, 0x00, false},
    {45, 0x78, 0x7F, false},
    {45, 0x79, 0xFF, false},
    {45, 0x7A, 0xFF, false},
    {45, 0x7C, 0x00, false},
    {45, 0x7D, 0x00, false},
    {45, 0x7E, 0x00, false},
    {46, 0x00, 0x2E, true},
    {46, 0x08, 0x00, false},
    {46, 0x09, 0x00, false},
    {46, 0x0A, 0x00, false},
    {46, 0x0C, 0x00, false},
    {46, 0x0D, 0x00, false},
    {46, 0x0E, 0x00, false},
    {46, 0x10, 0x00, false},
    {46, 0x11, 0x00, false},
    {46, 0x12, 0x00, false},
    {0, 0x00, 0x00, true},
    {0, 0x41, 0x00, false},
    {0, 0x42, 0x00, false},
};

#define EXPECTED_WARM_COUNT (sizeof(k_expected_warm) / sizeof(k_expected_warm[0]))
#define EXPECTED_WARM_STEPS 183U

static void assert_log_matches(const fake_i2c_t *fake, const expected_write_t *expected,
                               size_t count, size_t offset) {
    assert(fake->count == offset + count);
    for (size_t i = 0U; i < count; ++i) {
        const fake_write_t got = fake->writes[offset + i];
        assert(got.page == expected[i].page);
        assert(got.reg == expected[i].reg);
        assert(got.val == expected[i].val);
        assert(got.is_page_select == expected[i].is_page_select);
    }
}

static void test_known_preset_applies_expected_frames(void) {
    fake_i2c_t fake;
    fake_init(&fake);
    const aic3204_i2c_hal_t hal = {
        .select_page = fake_select_page,
        .write_reg = fake_write_reg,
        .context = &fake,
    };
    aic3204_init_report_t report;

    assert(aic3204_eq_apply_preset(&hal, AUDIO_DSP_PRESET_WARM, &report) == AIC3204_OK);
    assert_log_matches(&fake, k_expected_warm, EXPECTED_WARM_COUNT, 0U);
    assert(report.steps_written == EXPECTED_WARM_STEPS);
    assert(report.writes_emitted == EXPECTED_WARM_COUNT);
    assert(report.failed_page == AIC3204_NO_PAGE);
}

static void test_unknown_preset_refuses_without_writes(void) {
    fake_i2c_t fake;
    fake_init(&fake);
    const aic3204_i2c_hal_t hal = {
        .select_page = fake_select_page,
        .write_reg = fake_write_reg,
        .context = &fake,
    };
    aic3204_init_report_t report;

    assert(aic3204_eq_apply_preset(&hal, (audio_dsp_preset_id_t)99, &report) == AIC3204_ERR_ARG);
    assert(fake.calls == 0U);
    assert(fake.count == 0U);
    assert(report.steps_written == 0U);
    assert(report.writes_emitted == 0U);
    assert(report.failed_page == AIC3204_NO_PAGE);
    assert(report.failed_reg == 0U);

    /* A valid id with no vtable is refused the same way: no partial image. */
    assert(aic3204_eq_apply_preset(NULL, AUDIO_DSP_PRESET_WARM, &report) == AIC3204_ERR_ARG);
    assert(fake.calls == 0U);
    assert(fake.count == 0U);
}

static void test_reapplying_the_same_preset_is_byte_identical(void) {
    fake_i2c_t fake;
    fake_init(&fake);
    const aic3204_i2c_hal_t hal = {
        .select_page = fake_select_page,
        .write_reg = fake_write_reg,
        .context = &fake,
    };

    assert(aic3204_eq_apply_preset(&hal, AUDIO_DSP_PRESET_BRIGHT, NULL) == AIC3204_OK);
    const size_t first_count = fake.count;
    const fake_write_t first[FAKE_LOG_CAPACITY];
    memcpy((void *)first, fake.writes, first_count * sizeof(first[0]));

    fake_init(&fake);
    assert(aic3204_eq_apply_preset(&hal, AUDIO_DSP_PRESET_BRIGHT, NULL) == AIC3204_OK);
    assert(fake.count == first_count);
    for (size_t i = 0U; i < first_count; ++i) {
        assert(fake.writes[i].page == first[i].page);
        assert(fake.writes[i].reg == first[i].reg);
        assert(fake.writes[i].val == first[i].val);
        assert(fake.writes[i].is_page_select == first[i].is_page_select);
    }
}

/* ─── live path / other codec family ───────────────────────────────────── */

static i2s_out_status_t fake_configure(void *context, const i2s_out_config_t *config) {
    (void)context;
    (void)config;
    return I2S_OUT_OK;
}
static i2s_out_status_t fake_start(void *context) {
    (void)context;
    return I2S_OUT_OK;
}
static i2s_out_status_t fake_stop(void *context) {
    (void)context;
    return I2S_OUT_OK;
}
static i2s_out_status_t fake_submit(void *context, const int16_t *frames, uint16_t frame_count,
                                    uint8_t half) {
    (void)context;
    (void)frames;
    (void)frame_count;
    (void)half;
    return I2S_OUT_OK;
}

static audio_service_status_t legacy_init(void *context) {
    (void)context;
    return AUDIO_SERVICE_OK;
}
static audio_service_status_t legacy_start(void *context) {
    (void)context;
    return AUDIO_SERVICE_OK;
}
static audio_service_status_t legacy_stop(void *context) {
    (void)context;
    return AUDIO_SERVICE_OK;
}
static audio_service_status_t legacy_volume(void *context, int32_t db_q8) {
    (void)context;
    (void)db_q8;
    return AUDIO_SERVICE_OK;
}
static size_t legacy_write(void *context, const int16_t *pcm, size_t frames) {
    (void)context;
    (void)pcm;
    return frames;
}

static void test_live_path_emits_eq_and_other_family_stays_bound(void) {
    fake_i2c_t fake;
    fake_init(&fake);
    const aic3204_i2c_hal_t hal = {
        .select_page = fake_select_page,
        .write_reg = fake_write_reg,
        .context = &fake,
    };
    const i2s_out_hal_t i2s_hal = {
        .configure = fake_configure,
        .start = fake_start,
        .stop = fake_stop,
        .submit = fake_submit,
        .context = NULL,
    };
    i2s_out_t ring;
    i2s_out_init(&ring, &i2s_hal);

    audio_service_t service;
    audio_service_init(&service);
    assert(audio_service_set_output_eq_preset(&service, AUDIO_DSP_PRESET_WARM) == AUDIO_SERVICE_OK);
    /* An unknown id is refused and cannot change the chosen live preset. */
    assert(audio_service_set_output_eq_preset(&service, (audio_dsp_preset_id_t)99) ==
           AUDIO_SERVICE_BAD_ARGUMENT);
    assert(service.output_ctx.eq_preset == AUDIO_DSP_PRESET_WARM);

    const auda1777_backend_t legacy = {
        .init = legacy_init,
        .start = legacy_start,
        .stop = legacy_stop,
        .set_volume_db_q8 = legacy_volume,
        .write = legacy_write,
        .context = NULL,
    };
    audio_service_bind_auda1777(&service, &legacy);
    assert(service.legacy_codec.init == legacy_init);
    assert(service.legacy_codec.start == legacy_start);
    assert(service.legacy_codec.stop == legacy_stop);
    assert(service.legacy_codec.write == legacy_write);

    assert(audio_service_attach_i2s_output(&service, &ring, &hal) == AUDIO_SERVICE_OK);
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_OK);
    assert(audio_service_hardware_ready(&service));
    assert(service.legacy_codec.init != NULL);

    /* Cold start runs first; the EQ frames are the final 188 bus writes, in
     * exactly the same order as the standalone apply. */
    assert(fake.count >= EXPECTED_WARM_COUNT);
    assert_log_matches(&fake, k_expected_warm, EXPECTED_WARM_COUNT,
                       fake.count - EXPECTED_WARM_COUNT);
}

int main(void) {
    test_known_preset_applies_expected_frames();
    test_unknown_preset_refuses_without_writes();
    test_reapplying_the_same_preset_is_byte_identical();
    test_live_path_emits_eq_and_other_family_stays_bound();
    printf("test_audio_eq_wiring: PASS\n");
    return 0;
}
