/* SPDX-License-Identifier: BSD-3-Clause */
/* test_i2s_ring.c — I2S0 clock arithmetic, register values, and the playback
 * ring with its half/full events wired to the native mailbox.
 *
 * Everything here runs without a device: the I2S peripheral is behind
 * i2s_out_hal_t and the codec behind aic3204_i2c_hal_t, so the arithmetic and
 * the ring are the only things under test.
 */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "aic3204_i2c.h"
#include "audio_board_bindings.h"
#include "audio_service.h"
#include "i2s_out.h"
#include "native_mailbox.h"

/* ─── fake I2S peripheral ─────────────────────────────────────────────────*/

typedef struct {
    i2s_out_config_t last_config;
    uint32_t configure_calls;
    uint32_t start_calls;
    uint32_t stop_calls;
    uint32_t submit_calls;
    uint8_t last_half;
    uint16_t last_frames;
    bool fail_configure;
} fake_i2s_t;

static i2s_out_status_t fake_configure(void *context, const i2s_out_config_t *config) {
    fake_i2s_t *fake = (fake_i2s_t *)context;
    ++fake->configure_calls;
    if (fake->fail_configure) {
        return I2S_OUT_ERR_HAL;
    }
    fake->last_config = *config;
    return I2S_OUT_OK;
}

static i2s_out_status_t fake_start(void *context) {
    fake_i2s_t *fake = (fake_i2s_t *)context;
    ++fake->start_calls;
    return I2S_OUT_OK;
}

static i2s_out_status_t fake_stop(void *context) {
    fake_i2s_t *fake = (fake_i2s_t *)context;
    ++fake->stop_calls;
    return I2S_OUT_OK;
}

static i2s_out_status_t fake_submit(void *context, const int16_t *frames, uint16_t frame_count,
                                    uint8_t half) {
    fake_i2s_t *fake = (fake_i2s_t *)context;
    ++fake->submit_calls;
    fake->last_half = half;
    fake->last_frames = frame_count;
    assert(frames != NULL);
    return I2S_OUT_OK;
}

/* ─── fake codec I2C ──────────────────────────────────────────────────────*/

#define CODEC_WRITE_LOG_CAPACITY 512U

typedef struct {
    uint8_t page;
    uint8_t reg;
    uint8_t value;
    bool page_select;
} codec_write_record_t;

typedef struct {
    uint8_t current_page;
    uint32_t writes; /* every HAL call, page selects included */
    size_t logged;
    codec_write_record_t log[CODEC_WRITE_LOG_CAPACITY];
    /* 1-based HAL call ordinal that must NAK; 0 = never fail. */
    size_t fail_on_write;
} fake_codec_t;

static void codec_log(fake_codec_t *fake, uint8_t page, uint8_t reg, uint8_t value,
                      bool page_select) {
    if (fake->logged < CODEC_WRITE_LOG_CAPACITY) {
        fake->log[fake->logged].page = page;
        fake->log[fake->logged].reg = reg;
        fake->log[fake->logged].value = value;
        fake->log[fake->logged].page_select = page_select;
        ++fake->logged;
    }
}

static aic3204_status_t codec_select_page(void *context, uint8_t page) {
    fake_codec_t *fake = (fake_codec_t *)context;
    ++fake->writes;
    if (fake->fail_on_write != 0U && fake->writes == fake->fail_on_write) {
        return AIC3204_ERR_I2C;
    }
    codec_log(fake, page, AIC3204_PAGE_SELECT_REG, page, true);
    fake->current_page = page;
    return AIC3204_OK;
}

static aic3204_status_t codec_write_reg(void *context, uint8_t reg, uint8_t value) {
    fake_codec_t *fake = (fake_codec_t *)context;
    ++fake->writes;
    if (fake->fail_on_write != 0U && fake->writes == fake->fail_on_write) {
        return AIC3204_ERR_I2C;
    }
    /* The page is part of the wire write; discarding it hid the binding's
     * page-cache behaviour from this test. */
    codec_log(fake, fake->current_page, reg, value, false);
    return AIC3204_OK;
}

/* FNV-1a over every recorded (page, reg, value, page_select) tuple: a full
 * write-stream golden that stays reviewable instead of a 200-entry array. */
static uint32_t codec_write_golden(const fake_codec_t *fake) {
    uint32_t hash = 0x811c9dc5U;
    for (size_t i = 0; i < fake->logged; ++i) {
        const codec_write_record_t *rec = &fake->log[i];
        const uint8_t bytes[4] = {rec->page, rec->reg, rec->value, rec->page_select ? 1U : 0U};
        for (size_t b = 0; b < sizeof(bytes); ++b) {
            hash ^= bytes[b];
            hash *= 0x01000193U;
        }
    }
    return hash;
}

/* ─── storage (the ring is ~5 KiB; keep it off the stack) ─────────────────*/

static i2s_out_t g_ring;
static i2s_out_t g_ring_failing;
static i2s_out_t g_ring_unstarted;
static fake_i2s_t g_i2s;
static fake_codec_t g_codec;
static int16_t g_scratch[I2S_OUT_RING_FRAMES * I2S_OUT_CHANNELS];

static const i2s_out_hal_t g_i2s_hal = {
    .configure = fake_configure,
    .start = fake_start,
    .stop = fake_stop,
    .submit = fake_submit,
    .context = &g_i2s,
};

static const aic3204_i2c_hal_t g_codec_hal = {
    .select_page = codec_select_page,
    .write_reg = codec_write_reg,
    .context = &g_codec,
};

static void reset_fakes(void) {
    memset(&g_i2s, 0, sizeof(g_i2s));
    memset(&g_codec, 0, sizeof(g_codec));
    g_codec.current_page = AIC3204_NO_PAGE;
    i2s_out_init(&g_ring, &g_i2s_hal);
}

/* ─── clock arithmetic ────────────────────────────────────────────────────*/

static void test_48k_is_exact_through_the_nco(void) {
    const i2s_out_clock_plan_t plan = i2s_out_plan_clock(48000U);

    /* sclk = 48 MHz / (31 + 0.5) = 1.536 MHz; fs = 1.536 MHz / 32 = 48 000 Hz.
     * 48 000 000 / (48 000 * 32) = 31.25 = 125 / 4 exactly, so the fractional
     * NCO divisor is exact and the error is zero. */
    assert(plan.use_nco);
    assert(plan.ref_hz == I2S0_HFRC_48MHZ_HZ);
    assert(plan.div_num == 125U);
    assert(plan.div_den == 4U);
    assert(plan.intdiv == 31U);
    assert(plan.fracdiv == 0x40000000U);
    assert(plan.sclk_hz == 1536000U);
    assert(plan.frame_sclks == 32U);
    assert(plan.fper == 31U);
    assert(plan.fwid == 16U);
    assert(plan.fs_hz == 48000U);
    assert(plan.error_ppm == 0);
    assert(plan.exact);
}

static void test_integer_taps_cannot_reach_48k(void) {
    const i2s_out_clock_plan_t plan = i2s_out_plan_clock_integer_only(48000U);

    /* The integer ladder is HFRC / 1, 2, 4, 8, 16, 32, 64, 128 (optionally /3).
     * None of them is a multiple of 48 000 * 32 = 1.536 MHz, so the closest tap
     * is HFRC_1_5MHz: 1 500 000 / 32 = 46 875 Hz. */
    assert(!plan.use_nco);
    assert(plan.fsel == I2S0_FSEL_HFRC_1_5MHZ);
    assert(!plan.div3);
    assert(plan.sclk_hz == 1500000U);
    assert(plan.fs_hz == 46875U);
    assert(!plan.exact);
    /* (46 875 - 48 000) * 1e6 / 48 000 = -23 437.5 ppm, rounded half away. */
    assert(plan.error_ppm == -23438);
}

static void test_integer_ladder_is_exact_at_v1_rate(void) {
    const i2s_out_clock_plan_t plan = i2s_out_plan_clock_integer_only(46875U);
    assert(plan.exact);
    assert(plan.fs_hz == 46875U);
    assert(plan.error_ppm == 0);
    assert(plan.sclk_hz == 1500000U);
    assert(plan.fsel == I2S0_FSEL_HFRC_1_5MHZ);
}

static void test_plan_rejects_zero(void) {
    const i2s_out_clock_plan_t plan = i2s_out_plan_clock(0U);
    assert(plan.fs_hz == 0U);
    assert(!plan.exact);
}

/* ─── register values ─────────────────────────────────────────────────────*/

/* The exact words the asserted plan must produce. Written out independently
 * of i2s_out_register_values() so an arithmetic edit is a red test, not a
 * recomputed golden. Field-by-field decoding below says what each bit means. */
static const i2s_out_regs_t k_expected_regs = {
    .clkcfg = 0x00000161U,
    .amqcfg = 0x00000003U,
    .intdiv = 0x0000001FU,
    .fracdiv = 0x40000000U,
    .i2sdatacfg = 0x00000142U,
    .i2siocfg = 0x010501F1U,
    .dmacfg = 0x00002010U,
    .txfifolowerlimit = 0U,
    .mclkout_div = 3U,
};

static void test_register_values_describe_16_bit_stereo_master(void) {
    const i2s_out_config_t config = i2s_out_build_config(I2S_OUT_FS_HZ);
    const i2s_out_regs_t *regs = &config.regs;

    /* Compare the WHOLE register image, not just the fields decoded above: a
     * reserved bit or an unasserted word cannot drift past this check. */
    assert(memcmp(regs, &k_expected_regs, sizeof(k_expected_regs)) == 0);

    assert(config.sample_rate_hz == 48000U);
    assert(config.half_frames == I2S_OUT_HALF_FRAMES);

    /* CLKCFG: master clock enabled, NCO reference = HFRC 48 MHz. */
    assert(((regs->clkcfg >> I2S0_CLKCFG_MCLKEN_Pos) & 1U) == 1U);
    assert(((regs->clkcfg >> I2S0_CLKCFG_REFFSEL_Pos) & I2S0_CLKCFG_REFFSEL_Msk) ==
           I2S0_REFFSEL_HFRC_48MHZ);
    assert(((regs->clkcfg >> I2S0_CLKCFG_DIV3_Pos) & 1U) == 0U);

    /* AMQCFG: MCLK from the NCO divider, ASRC bypassed. */
    assert(((regs->amqcfg >> I2S0_AMQCFG_MCLKSRC_NCO_Pos) & 1U) == 1U);
    assert(((regs->amqcfg >> I2S0_AMQCFG_ASRCEN_Pos) & 1U) == 1U);
    assert(regs->intdiv == 31U);
    assert(regs->fracdiv == 0x40000000U);

    /* I2SDATACFG: single phase, 16-bit subframes, 2 channels. */
    assert(((regs->i2sdatacfg >> I2S0_DATACFG_SSZ1_Pos) & 0x7U) == I2S0_LEN_16B);
    assert(((regs->i2sdatacfg >> I2S0_DATACFG_WDLEN1_Pos) & 0x7U) == I2S0_LEN_16B);
    assert(((regs->i2sdatacfg >> I2S0_DATACFG_FRLEN1_Pos) & I2S0_DATACFG_FRLEN1_Msk) == 1U);
    assert(((regs->i2sdatacfg >> I2S0_DATACFG_JUST_Pos) & 1U) == 0U);
    assert(((regs->i2sdatacfg >> I2S0_DATACFG_PH_Pos) & 1U) == 0U);

    /* I2SIOCFG: output enabled, 32 sclk frame, I2S framing, master. */
    assert(((regs->i2siocfg >> I2S0_IOCFG_OEN_Pos) & 1U) == 1U);
    assert(((regs->i2siocfg >> I2S0_IOCFG_FPER_Pos) & I2S0_IOCFG_FPER_Msk) == 31U);
    assert(((regs->i2siocfg >> I2S0_IOCFG_FWID_Pos) & I2S0_IOCFG_FWID_Msk) == 16U);
    assert(((regs->i2siocfg >> I2S0_IOCFG_MSL_Pos) & 1U) == 1U);
    assert(((regs->i2siocfg >> I2S0_IOCFG_FSP_Pos) & 1U) == 1U);
    assert(((regs->i2siocfg >> I2S0_IOCFG_PRTX_Pos) & 1U) == 0U);
    assert(((regs->i2siocfg >> I2S0_IOCFG_PRX_Pos) & 1U) == 0U);

    /* DMACFG: TX DMA on, one request per 128-frame half = 32 blocks of 8. */
    assert(((regs->dmacfg >> I2S0_DMACFG_TXDMAEN_Pos) & 1U) == 1U);
    assert(((regs->dmacfg >> I2S0_DMACFG_TXREQCNT_Pos) & I2S0_DMACFG_TXREQCNT_Msk) == 32U);
    assert(regs->txfifolowerlimit == 0U);

    /* The codec's MCLK: HFRC 48 MHz / (I2S0MCLKOUTCLKDIV + 1) = 12 MHz, which
     * is exactly the divider input aic3204_plan_dividers() assumes. */
    assert(I2S0_HFRC_48MHZ_HZ / (regs->mclkout_div + 1U) == AIC3204_MCLK_HZ);
}

/* ─── ring ────────────────────────────────────────────────────────────────*/

static int16_t left_of(uint32_t frame) {
    return (int16_t)(frame & 0x7FFFU);
}
static int16_t right_of(uint32_t frame) {
    return (int16_t)(~(frame & 0x7FFFU));
}

static void fill_frames(uint32_t first, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        g_scratch[i * I2S_OUT_CHANNELS + 0U] = left_of(first + i);
        g_scratch[i * I2S_OUT_CHANNELS + 1U] = right_of(first + i);
    }
}

static void test_ring_wraps_and_preserves_order(void) {
    reset_fakes();
    assert(i2s_out_start(&g_ring, I2S_OUT_FS_HZ) == I2S_OUT_OK);
    assert(i2s_out_ready(&g_ring));
    assert(g_i2s.configure_calls == 1U);
    assert(g_i2s.start_calls == 1U);
    assert(g_i2s.submit_calls == 2U); /* both descriptors primed */
    /* What the HAL actually received is the asserted register image, not a
     * derived copy built by the caller. */
    assert(memcmp(&g_i2s.last_config.regs, &k_expected_regs, sizeof(k_expected_regs)) == 0);
    assert(g_i2s.last_config.sample_rate_hz == 48000U);
    assert(g_i2s.last_config.half_frames == I2S_OUT_HALF_FRAMES);
    assert(i2s_out_queued_frames(&g_ring) == 0U);

    uint32_t pushed = 0;
    for (uint32_t round = 0; round < 10U; ++round) {
        fill_frames(pushed, I2S_OUT_HALF_FRAMES);
        assert(i2s_out_write(&g_ring, g_scratch, I2S_OUT_HALF_FRAMES) == I2S_OUT_HALF_FRAMES);
        pushed += I2S_OUT_HALF_FRAMES;

        const native_event_type_t type =
            ((round & 1U) == 0U) ? NATIVE_EVENT_I2S_HALF : NATIVE_EVENT_I2S_FULL;
        assert(i2s_out_dma_event(&g_ring, type, NULL));

        const uint8_t half = ((round & 1U) == 0U) ? 0U : 1U;
        const int16_t *buffer = i2s_out_half_buffer(&g_ring, half);
        const uint32_t first = pushed - I2S_OUT_HALF_FRAMES;
        for (uint32_t i = 0; i < I2S_OUT_HALF_FRAMES; ++i) {
            assert(buffer[i * I2S_OUT_CHANNELS + 0U] == left_of(first + i));
            assert(buffer[i * I2S_OUT_CHANNELS + 1U] == right_of(first + i));
        }
        assert(i2s_out_underruns(&g_ring) == 0U);
    }

    /* 10 * 128 = 1280 frames moved through a 1024-frame ring: the indices
     * wrapped and the samples still came out in order. */
    assert(pushed == 1280U);
    assert(i2s_out_queued_frames(&g_ring) == 0U);
    assert(i2s_out_free_frames(&g_ring) == I2S_OUT_RING_FRAMES);
    i2s_out_stop(&g_ring);
    assert(!i2s_out_ready(&g_ring));
    assert(g_i2s.stop_calls == 1U);
}

static void test_full_ring_returns_a_short_write(void) {
    reset_fakes();
    assert(i2s_out_start(&g_ring, I2S_OUT_FS_HZ) == I2S_OUT_OK);

    fill_frames(0, I2S_OUT_RING_FRAMES);
    assert(i2s_out_write(&g_ring, g_scratch, I2S_OUT_RING_FRAMES) == I2S_OUT_RING_FRAMES);
    assert(i2s_out_queued_frames(&g_ring) == I2S_OUT_RING_FRAMES);
    assert(i2s_out_free_frames(&g_ring) == 0U);

    /* Non-blocking: the caller learns it queued nothing (V1 aic3204_write). */
    assert(i2s_out_write(&g_ring, g_scratch, 64U) == 0U);
    assert(i2s_out_write(&g_ring, g_scratch, 1U) == 0U);

    /* One half drained frees exactly one half. */
    assert(i2s_out_dma_event(&g_ring, NATIVE_EVENT_I2S_HALF, NULL));
    assert(i2s_out_free_frames(&g_ring) == I2S_OUT_HALF_FRAMES);
    assert(i2s_out_write(&g_ring, g_scratch, I2S_OUT_HALF_FRAMES) == I2S_OUT_HALF_FRAMES);
    assert(i2s_out_write(&g_ring, g_scratch, 1U) == 0U);
}

static void test_underrun_is_counted_and_silenced(void) {
    reset_fakes();
    native_mailbox_t mailbox;
    native_mailbox_init(&mailbox);

    assert(i2s_out_start(&g_ring, I2S_OUT_FS_HZ) == I2S_OUT_OK);
    assert(i2s_out_underruns(&g_ring) == 0U); /* priming is silence by design */

    /* No application data at all: the first refill cannot be filled. */
    assert(i2s_out_dma_event(&g_ring, NATIVE_EVENT_I2S_HALF, &mailbox));
    assert(i2s_out_underruns(&g_ring) == 1U);
    assert(i2s_out_frames_silenced(&g_ring) == I2S_OUT_HALF_FRAMES);

    const int16_t *buffer = i2s_out_half_buffer(&g_ring, 0);
    for (uint32_t i = 0; i < I2S_OUT_HALF_FRAMES * I2S_OUT_CHANNELS; ++i) {
        assert(buffer[i] == 0);
    }

    native_event_t event;
    assert(native_mailbox_pop(&mailbox, &event));
    assert(event.type == NATIVE_EVENT_I2S_HALF);
    assert(event.frames == I2S_OUT_HALF_FRAMES);
    assert(event.buffer != (uintptr_t)0);

    /* A second half with a partial fill reports only the missing frames. */
    fill_frames(0, 32U);
    assert(i2s_out_write(&g_ring, g_scratch, 32U) == 32U);
    assert(i2s_out_dma_event(&g_ring, NATIVE_EVENT_I2S_FULL, &mailbox));
    assert(i2s_out_underruns(&g_ring) == 2U);
    assert(i2s_out_frames_silenced(&g_ring) == I2S_OUT_HALF_FRAMES + (I2S_OUT_HALF_FRAMES - 32U));
    assert(native_mailbox_pop(&mailbox, &event));
    assert(event.type == NATIVE_EVENT_I2S_FULL);
}

static void test_events_use_the_existing_mailbox_names(void) {
    reset_fakes();
    native_mailbox_t mailbox;
    native_mailbox_init(&mailbox);

    assert(i2s_out_start(&g_ring, I2S_OUT_FS_HZ) == I2S_OUT_OK);

    audio_service_t service;
    audio_service_init(&service);
    assert(audio_service_attach_i2s_output(&service, &g_ring, &g_codec_hal) == AUDIO_SERVICE_OK);
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_OK);
    assert(audio_service_hardware_ready(&service));

    fill_frames(0, 2U * I2S_OUT_HALF_FRAMES);
    assert(i2s_out_write(&g_ring, g_scratch, 2U * I2S_OUT_HALF_FRAMES) == 2U * I2S_OUT_HALF_FRAMES);

    assert(i2s_out_dma_event(&g_ring, NATIVE_EVENT_I2S_HALF, &mailbox));
    assert(i2s_out_dma_event(&g_ring, NATIVE_EVENT_I2S_FULL, &mailbox));

    native_event_t event;
    assert(native_mailbox_pop(&mailbox, &event));
    assert(event.type == NATIVE_EVENT_I2S_HALF);
    audio_service_process_native_event(&service, &event);

    assert(native_mailbox_pop(&mailbox, &event));
    assert(event.type == NATIVE_EVENT_I2S_FULL);
    audio_service_process_native_event(&service, &event);

    assert(service.i2s_dma_events == 2U);
    assert(g_ring.half_events == 1U);
    assert(g_ring.full_events == 1U);
    assert(i2s_out_underruns(&g_ring) == 0U);

    /* A full mailbox is reported, not silently swallowed. */
    for (uint32_t i = 0; i < NATIVE_MAILBOX_CAPACITY; ++i) {
        assert(i2s_out_dma_event(&g_ring, NATIVE_EVENT_I2S_HALF, &mailbox));
    }
    assert(!i2s_out_dma_event(&g_ring, NATIVE_EVENT_I2S_HALF, &mailbox));
    assert(g_ring.mailbox_rejects == 1U);
    assert(native_mailbox_dropped(&mailbox) == 1U);
}

static void test_dma_event_ignores_foreign_and_stopped(void) {
    reset_fakes();
    assert(i2s_out_start(&g_ring, I2S_OUT_FS_HZ) == I2S_OUT_OK);
    assert(!i2s_out_dma_event(&g_ring, NATIVE_EVENT_PDM_HALF, NULL));
    assert(!i2s_out_dma_event(&g_ring, NATIVE_EVENT_NONE, NULL));

    i2s_out_stop(&g_ring);
    assert(!i2s_out_dma_event(&g_ring, NATIVE_EVENT_I2S_HALF, NULL));
}

/* ─── readiness ───────────────────────────────────────────────────────────*/

static void test_readiness_needs_codec_and_ring(void) {
    reset_fakes();

    audio_service_t service;
    audio_service_init(&service);
    /* Unbound: nothing can be ready. */
    assert(!audio_service_hardware_ready(&service));
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_UNAVAILABLE);

    i2s_out_init(&g_ring_unstarted, &g_i2s_hal);
    assert(audio_service_attach_i2s_output(&service, &g_ring_unstarted, &g_codec_hal) ==
           AUDIO_SERVICE_OK);
    /* Bound but not started: the codec has not been programmed and the ring is
     * not running, so readiness is still false. */
    assert(!audio_service_hardware_ready(&service));

    assert(audio_service_start_output(&service) == AUDIO_SERVICE_OK);
    assert(audio_service_hardware_ready(&service));
    assert(g_codec.writes > 0U); /* the codec sequence actually ran */
    assert(i2s_out_ready(&g_ring_unstarted));

    assert(service.output.stop != NULL);
    assert(service.output.stop(service.output.context) == AUDIO_SERVICE_OK);
    assert(!audio_service_hardware_ready(&service));
}

static void test_readiness_is_false_when_the_codec_fails(void) {
    reset_fakes();
    g_codec.fail_on_write = 1U; /* the software reset write NAKs */

    audio_service_t service;
    audio_service_init(&service);
    i2s_out_init(&g_ring_failing, &g_i2s_hal);
    assert(audio_service_attach_i2s_output(&service, &g_ring_failing, &g_codec_hal) ==
           AUDIO_SERVICE_OK);
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_BACKEND_ERROR);
    assert(!audio_service_hardware_ready(&service));
    /* The ring was never started because the codec failed first. */
    assert(!i2s_out_ready(&g_ring_failing));
    assert(g_i2s.configure_calls == 0U);
}

static void test_attach_rejects_missing_parts(void) {
    reset_fakes();
    audio_service_t service;
    audio_service_init(&service);
    i2s_out_init(&g_ring_unstarted, &g_i2s_hal);

    assert(audio_service_attach_i2s_output(NULL, &g_ring_unstarted, &g_codec_hal) ==
           AUDIO_SERVICE_BAD_ARGUMENT);
    assert(audio_service_attach_i2s_output(&service, NULL, &g_codec_hal) ==
           AUDIO_SERVICE_BAD_ARGUMENT);
    assert(audio_service_attach_i2s_output(&service, &g_ring_unstarted, NULL) ==
           AUDIO_SERVICE_BAD_ARGUMENT);
}

static void test_start_requires_a_hal(void) {
    fake_i2s_t fake;
    memset(&fake, 0, sizeof(fake));
    i2s_out_t ring;
    const i2s_out_hal_t empty_hal = {0};
    i2s_out_init(&ring, &empty_hal);
    assert(i2s_out_start(&ring, I2S_OUT_FS_HZ) == I2S_OUT_ERR_ARG);
    assert(i2s_out_start(NULL, I2S_OUT_FS_HZ) == I2S_OUT_ERR_ARG);
    i2s_out_init(&ring, NULL);
    assert(i2s_out_start(&ring, I2S_OUT_FS_HZ) == I2S_OUT_ERR_ARG);
    assert(i2s_out_write(NULL, g_scratch, 1U) == 0U);
    assert(i2s_out_write(&ring, NULL, 1U) == 0U);
    assert(i2s_out_queued_frames(NULL) == 0U);
    assert(i2s_out_free_frames(NULL) == 0U);
    assert(i2s_out_underruns(NULL) == 0U);
    assert(!i2s_out_ready(NULL));
    assert(i2s_out_half_buffer(NULL, 0) == NULL);
    (void)fake;
}

/* ── the boot binding path (host half) ────────────────────────────────── */

static void test_boot_binding_installs_both_vtables(void) {
    reset_fakes();
    audio_service_t service;
    audio_service_init(&service);

    /* This is the same helper the firmware boot calls, with recording fakes
     * in place of the public Ambiq HAL. The HAL-selected half of the TU is
     * compiled out here, so there is no board and no fake "ready" boot. */
    assert(audio_board_bindings_ring() == NULL);
    assert(!audio_board_bindings_boot(&service));
    assert(audio_board_bindings_install(&service, &g_ring, &g_i2s_hal, &g_codec_hal) ==
           AUDIO_SERVICE_OK);

    assert(service.output.init != NULL);
    assert(service.output.ready != NULL);
    assert(service.output.write != NULL);
    assert(service.output.context != NULL);
    assert(service.output_ctx.ring == &g_ring);
    assert(service.output_ctx.codec_i2c == &g_codec_hal);
    assert(!audio_board_bindings_ready(&service));

    /* A real start drives both installed vtables: codec registers and the
     * I2S configure/prime/start sequence. */
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_OK);
    assert(g_codec.writes > 0U);
    assert(g_i2s.configure_calls == 1U);
    assert(g_i2s.submit_calls == 2U);
    assert(g_i2s.start_calls == 1U);
    assert(audio_board_bindings_ready(&service));
}

/* The first 30 wire writes of audio_service_start_output(): the independent
 * cold-start golden from tests/host/test_aic3204_regs.c, with the page on
 * every register write. The EQ preset that follows is pinned by the full
 * stream hash below. */
static const codec_write_record_t k_cold_start_writes[] = {
    {0U, AIC3204_PAGE_SELECT_REG, 0U, true},
    {0U, AIC3204_REG_SOFTWARE_RESET, 0x01U, false},
    {0U, AIC3204_REG_CLOCK_MUX, 0x00U, false},
    {0U, AIC3204_REG_PLL_PR, 0x11U, false},
    {0U, AIC3204_REG_NDAC, 0x81U, false},
    {0U, AIC3204_REG_MDAC, 0x85U, false},
    {0U, AIC3204_REG_DOSR_MSB, 0x00U, false},
    {0U, AIC3204_REG_DOSR_LSB, 0x32U, false},
    {0U, AIC3204_REG_AUDIO_IF_CTRL1, 0x00U, false},
    {0U, AIC3204_REG_AUDIO_IF_CTRL2, 0x00U, false},
    {0U, AIC3204_REG_AUDIO_IF_CTRL3, 0x08U, false},
    {1U, AIC3204_PAGE_SELECT_REG, 1U, true},
    {1U, AIC3204_REG_PWR_CFG, 0x08U, false},
    {1U, AIC3204_REG_LDO_CTRL, 0x01U, false},
    {1U, AIC3204_REG_REF_POWER, 0x01U, false},
    {1U, AIC3204_REG_HP_COMMON_MODE, 0x00U, false},
    {1U, AIC3204_REG_LDAC_ROUTE, 0x08U, false},
    {1U, AIC3204_REG_RDAC_ROUTE, 0x08U, false},
    {1U, AIC3204_REG_HPL_ROUTE, 0x08U, false},
    {1U, AIC3204_REG_HPR_ROUTE, 0x08U, false},
    {1U, AIC3204_REG_HPL_GAIN, 0x00U, false},
    {1U, AIC3204_REG_HPR_GAIN, 0x00U, false},
    {1U, AIC3204_REG_HP_POP, 0x25U, false},
    {1U, AIC3204_REG_HPL_DRIVER, 0x30U, false},
    {0U, AIC3204_PAGE_SELECT_REG, 0U, true},
    {0U, AIC3204_REG_DAC_PRB, AIC3204_PRB_P1, false},
    {0U, AIC3204_REG_DAC_CHANNEL_SETUP1, 0xD4U, false},
    {0U, AIC3204_REG_DAC_MUTE, 0x00U, false},
    {0U, AIC3204_REG_DAC_L_GAIN, 0x00U, false},
    {0U, AIC3204_REG_DAC_R_GAIN, 0x00U, false},
};
/* Full audio_service_start_output() wire stream: 30 cold-start writes plus
 * the EQ preset's page selects and coefficient/volume writes. */
#define EXPECTED_CODEC_WRITES 218U
#define EXPECTED_CODEC_GOLDEN 0xCBC6C1FBU

static void test_codec_writes_are_the_programmed_plan(void) {
    reset_fakes();
    audio_service_t service;
    audio_service_init(&service);
    assert(audio_service_attach_i2s_output(&service, &g_ring, &g_codec_hal) == AUDIO_SERVICE_OK);
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_OK);

    const size_t cold = sizeof(k_cold_start_writes) / sizeof(k_cold_start_writes[0]);
    assert(g_codec.logged >= cold);
    for (size_t i = 0; i < cold; ++i) {
        assert(memcmp(&g_codec.log[i], &k_cold_start_writes[i], sizeof(k_cold_start_writes[0])) ==
               0);
    }
    assert(g_codec.logged == EXPECTED_CODEC_WRITES);
    assert(codec_write_golden(&g_codec) == EXPECTED_CODEC_GOLDEN);
    assert(g_i2s.configure_calls == 1U);
    assert(g_i2s.submit_calls == 2U);
    assert(g_i2s.start_calls == 1U);
}

/* A NAK on a later write is reported, not recorded as a success: the binding
 * can fail on the wire, and the write that failed is the one the report names. */
static void test_codec_write_failure_stops_the_binding(void) {
    reset_fakes();
    g_codec.fail_on_write = 13U; /* first register write on page 1 */

    audio_service_t service;
    audio_service_init(&service);
    assert(audio_service_attach_i2s_output(&service, &g_ring, &g_codec_hal) == AUDIO_SERVICE_OK);
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_BACKEND_ERROR);
    assert(!audio_service_hardware_ready(&service));
    assert(g_i2s.configure_calls == 0U); /* the ring never starts on a NAK */
    assert(g_i2s.start_calls == 0U);
    assert(g_codec.logged == 12U); /* 11 page-0 writes + the page-1 select */
    assert(g_codec.log[11].page == 1U && g_codec.log[11].page_select);
    assert(g_codec.writes == 13U); /* the failing write was attempted */
}

/* Integration 3: the player's codec view is a TYPED backend, not a cast of
 * the installed output vtable. The two structs differ where `ready` and
 * `set_volume_db_q8` sit, so a cast would hand the player a volume function
 * pointer where it expects a PCM write. Prove both the layout difference and
 * the behaviour: one write call reaches the live, bounded ring. */
_Static_assert(offsetof(aic3204_backend_t, write) != offsetof(aic3204_output_backend_t, write),
               "player codec backend must not be a cast of the output backend");

static void test_player_codec_backend_is_a_bounded_view(void) {
    aic3204_backend_t backend;
    audio_service_t service;
    memset(&backend, 0, sizeof(backend));
    audio_service_init(&service);
    assert(!audio_board_bindings_player_codec(&service, &backend));
    assert(audio_board_bindings_install(&service, &g_ring, &g_i2s_hal, &g_codec_hal) ==
           AUDIO_SERVICE_OK);
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_OK);
    assert(audio_board_bindings_player_codec(&service, &backend));
    assert(backend.init != NULL && backend.start != NULL && backend.stop != NULL);
    assert(backend.set_volume_db_q8 != NULL && backend.write != NULL);
    assert(backend.context == &service);

    for (size_t i = 0; i < 512U; i++) {
        g_scratch[i] = (int16_t)(i * 37U);
    }
    const size_t frames = 256U;
    const size_t written = backend.write(backend.context, g_scratch, frames);
    assert(written <= frames);
    assert(written == frames);
    assert(i2s_out_queued_frames(&g_ring) == written);
    /* The player owns volume; this field exists only because the vtable is
     * shared, and it changes no samples or hardware state. */
    assert(backend.set_volume_db_q8(backend.context, -256) == AUDIO_SERVICE_OK);
    assert(i2s_out_queued_frames(&g_ring) == written);
}

static void test_boot_binding_refuses_a_missing_half(void) {
    reset_fakes();
    audio_service_t service;
    audio_service_init(&service);

    assert(audio_board_bindings_install(NULL, &g_ring, &g_i2s_hal, &g_codec_hal) ==
           AUDIO_SERVICE_BAD_ARGUMENT);
    assert(audio_board_bindings_install(&service, NULL, &g_i2s_hal, &g_codec_hal) ==
           AUDIO_SERVICE_BAD_ARGUMENT);
    assert(audio_board_bindings_install(&service, &g_ring, NULL, &g_codec_hal) ==
           AUDIO_SERVICE_BAD_ARGUMENT);
    assert(audio_board_bindings_install(&service, &g_ring, &g_i2s_hal, NULL) ==
           AUDIO_SERVICE_BAD_ARGUMENT);

    /* No partial vtable is installed: the service refuses to start and is
     * never ready. Nothing was written to either fake. */
    assert(service.output.init == NULL);
    assert(service.output.ready == NULL);
    assert(audio_service_start_output(&service) == AUDIO_SERVICE_UNAVAILABLE);
    assert(!audio_board_bindings_ready(&service));
    assert(g_codec.writes == 0U);
    assert(g_i2s.configure_calls == 0U);
    assert(g_i2s.submit_calls == 0U);
}

int main(void) {
    test_48k_is_exact_through_the_nco();
    test_integer_taps_cannot_reach_48k();
    test_integer_ladder_is_exact_at_v1_rate();
    test_plan_rejects_zero();
    test_register_values_describe_16_bit_stereo_master();
    test_ring_wraps_and_preserves_order();
    test_full_ring_returns_a_short_write();
    test_underrun_is_counted_and_silenced();
    test_events_use_the_existing_mailbox_names();
    test_dma_event_ignores_foreign_and_stopped();
    test_readiness_needs_codec_and_ring();
    test_readiness_is_false_when_the_codec_fails();
    test_attach_rejects_missing_parts();
    test_start_requires_a_hal();
    test_boot_binding_installs_both_vtables();
    test_codec_writes_are_the_programmed_plan();
    test_codec_write_failure_stops_the_binding();
    test_player_codec_backend_is_a_bounded_view();
    test_boot_binding_refuses_a_missing_half();
    return 0;
}
