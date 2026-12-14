/* SPDX-License-Identifier: BSD-3-Clause */
/* i2s_out.c — I2S0 clock arithmetic, register values and the playback ring.
 *
 * No register is written here: the caller's i2s_out_hal_t receives a fully
 * computed i2s_out_config_t, and the ring hands it half-buffers. Everything in
 * this file is therefore exercised by tests/host/test_i2s_ring.c with no
 * hardware, and the register words are reviewable as values.
 */
#include "i2s_out.h"

#if defined(__arm__)
#include "rtic_bridge.h"
#endif

/* ─── frame geometry ───────────────────────────────────────────────────────*/

/* 16-bit stereo, single phase: two 16-bit subframes per frame, so
 * FPER + 1 = 32 sclks and the fsync is high for half the frame. This is the
 * same 32 BCLK per WCLK cycle V1 produced from its CTimer cascade
 * (FIRMWARE_0/src/aic3204.h:12). */
#define I2S_OUT_FRAME_SCLKS ((uint16_t)(I2S_OUT_CHANNELS * I2S_OUT_BITS_PER_SAMPLE))

static i2s_out_clock_plan_t base_plan(uint32_t fs_hz) {
    i2s_out_clock_plan_t plan;
    plan.fs_target_hz = fs_hz;
    plan.fs_hz = 0;
    plan.error_ppm = 0;
    plan.exact = false;
    plan.use_nco = false;
    plan.ref_hz = 0;
    plan.div_num = 0;
    plan.div_den = 1;
    plan.intdiv = 0;
    plan.fracdiv = 0;
    plan.fsel = 0;
    plan.div3 = false;
    plan.sclk_hz = 0;
    plan.frame_sclks = I2S_OUT_FRAME_SCLKS;
    plan.fper = (uint16_t)(I2S_OUT_FRAME_SCLKS - 1U);
    plan.fwid = (uint16_t)(I2S_OUT_FRAME_SCLKS / 2U);
    return plan;
}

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
    if (remainder * 2 >= den) {
        quotient += (num < 0) ? -1 : 1;
    }
    return (int32_t)quotient;
}

static uint32_t abs_ppm(int32_t value) {
    return (value < 0) ? (uint32_t)(-(int64_t)value) : (uint32_t)value;
}

/* ─── NCO path: sclk = ref / (INTDIV + FRACDIV / 2^32) ────────────────────*/

/* Returns true only when the divisor is exactly representable, i.e. the
 * fractional part fits FRACDIV's Q32 field with no rounding. A rate that needs
 * rounding is not "exact" and is left to the integer ladder. */
static bool nco_plan(uint32_t ref_hz, uint32_t fs_hz, uint16_t frame_sclks,
                     i2s_out_clock_plan_t *plan) {
    if (ref_hz == 0 || fs_hz == 0 || frame_sclks == 0) {
        return false;
    }
    const uint64_t denominator = (uint64_t)fs_hz * (uint64_t)frame_sclks;
    const uint64_t numerator = (uint64_t)ref_hz << 32;
    if ((numerator % denominator) != 0ULL) {
        return false;
    }

    uint64_t divisor_q32 = numerator / denominator;
    uint32_t shift = 0;
    while (shift < 32U && (divisor_q32 & 1ULL) == 0ULL) {
        divisor_q32 >>= 1;
        ++shift;
    }
    /* divisor = divisor_q32 / 2^32; reduce by the common factor of two so the
     * divisor is div_num / div_den with both parts small. shift == 0 would
     * leave a denominator of 2^32, which is not a usable master clock. */
    if (divisor_q32 > 0xFFFFFFFFULL || shift == 0U) {
        return false;
    }

    plan->div_num = (uint32_t)divisor_q32;
    plan->div_den = (uint32_t)((1ULL << 32) >> shift);
    plan->intdiv = plan->div_num / plan->div_den;
    if (plan->intdiv == 0U) {
        return false; /* INTDIV 0 is not a usable master clock */
    }
    const uint32_t remainder = plan->div_num % plan->div_den;
    plan->fracdiv = (uint32_t)(((uint64_t)remainder << 32) / (uint64_t)plan->div_den);

    const uint64_t sclk = ((uint64_t)ref_hz * (uint64_t)plan->div_den) / (uint64_t)plan->div_num;
    if (sclk == 0ULL || (sclk % frame_sclks) != 0ULL) {
        return false;
    }
    plan->sclk_hz = (uint32_t)sclk;
    plan->fs_hz = plan->sclk_hz / frame_sclks;
    plan->exact = (plan->fs_hz == fs_hz);
    plan->error_ppm = ppm_error(plan->fs_hz, fs_hz);
    plan->use_nco = true;
    plan->ref_hz = ref_hz;
    return plan->exact;
}

/* ─── integer path: sclk = CLKCFG.FSEL tap / (DIV3 ? 3 : 1) ───────────────*/

typedef struct {
    uint32_t hz;
    uint32_t fsel;
} fsel_tap_t;

static const fsel_tap_t k_fsel_taps[] = {
    {48000000U, I2S0_FSEL_HFRC_48MHZ}, {24000000U, I2S0_FSEL_HFRC_24MHZ},
    {12000000U, I2S0_FSEL_HFRC_12MHZ}, {6000000U, I2S0_FSEL_HFRC_6MHZ},
    {3000000U, I2S0_FSEL_HFRC_3MHZ},   {1500000U, I2S0_FSEL_HFRC_1_5MHZ},
    {750000U, I2S0_FSEL_HFRC_750KHZ},  {375000U, I2S0_FSEL_HFRC_375KHZ},
};

static i2s_out_clock_plan_t integer_plan(uint32_t fs_hz) {
    i2s_out_clock_plan_t best = base_plan(fs_hz);
    bool have = false;
    bool have_exact = false;

    for (size_t tap = 0; tap < sizeof(k_fsel_taps) / sizeof(k_fsel_taps[0]); ++tap) {
        for (uint32_t div3 = 0; div3 <= 1U; ++div3) {
            const uint32_t sclk = k_fsel_taps[tap].hz / (div3 != 0U ? 3U : 1U);
            if (sclk == 0U) {
                continue;
            }
            const uint32_t produced = sclk / I2S_OUT_FRAME_SCLKS;
            if (produced == 0U) {
                continue;
            }
            const bool exact = (produced == fs_hz) && ((sclk % I2S_OUT_FRAME_SCLKS) == 0U);

            bool better;
            if (!have) {
                better = true;
            } else if (exact != have_exact) {
                better = exact;
            } else if (exact) {
                better = produced == best.fs_hz && sclk < best.sclk_hz;
            } else {
                const int32_t error = ppm_error(produced, fs_hz);
                const int32_t best_error = ppm_error(best.fs_hz, fs_hz);
                if (abs_ppm(error) != abs_ppm(best_error)) {
                    better = abs_ppm(error) < abs_ppm(best_error);
                } else {
                    better = sclk < best.sclk_hz;
                }
            }
            if (!better) {
                continue;
            }

            best.fsel = k_fsel_taps[tap].fsel;
            best.div3 = (div3 != 0U);
            best.sclk_hz = sclk;
            best.fs_hz = produced;
            best.error_ppm = ppm_error(produced, fs_hz);
            best.exact = exact;
            best.use_nco = false;
            best.ref_hz = 0;
            best.div_num = 0;
            best.div_den = 1;
            best.intdiv = 0;
            best.fracdiv = 0;
            have = true;
            have_exact = have_exact || exact;
        }
    }
    return best;
}

i2s_out_clock_plan_t i2s_out_plan_clock(uint32_t fs_hz) {
    i2s_out_clock_plan_t plan = base_plan(fs_hz);
    if (fs_hz == 0U) {
        return plan;
    }
    if (nco_plan(I2S0_HFRC_48MHZ_HZ, fs_hz, plan.frame_sclks, &plan)) {
        return plan;
    }
    return integer_plan(fs_hz);
}

i2s_out_clock_plan_t i2s_out_plan_clock_integer_only(uint32_t fs_hz) {
    i2s_out_clock_plan_t plan = base_plan(fs_hz);
    if (fs_hz == 0U) {
        return plan;
    }
    return integer_plan(fs_hz);
}

/* ─── register values ─────────────────────────────────────────────────────*/

i2s_out_regs_t i2s_out_register_values(const i2s_out_clock_plan_t *plan) {
    i2s_out_regs_t regs;
    regs.clkcfg = 0;
    regs.amqcfg = 0;
    regs.intdiv = 0;
    regs.fracdiv = 0;
    regs.i2sdatacfg = 0;
    regs.i2siocfg = 0;
    regs.dmacfg = 0;
    regs.txfifolowerlimit = 0;
    regs.mclkout_div = 0;
    if (plan == NULL) {
        return regs;
    }

    /* CLKCFG: MCLKEN on; FSEL names the MCLK tap on the integer path and stays
     * on a valid tap on the NCO path, where AMQCFG.MCLKSRC takes precedence. */
    regs.clkcfg = (1U << I2S0_CLKCFG_MCLKEN_Pos);
    if (plan->use_nco) {
        regs.clkcfg |= (I2S0_FSEL_HFRC_48MHZ & I2S0_CLKCFG_FSEL_Msk) << I2S0_CLKCFG_FSEL_Pos;
        regs.clkcfg |= (I2S0_REFFSEL_HFRC_48MHZ & I2S0_CLKCFG_REFFSEL_Msk)
                       << I2S0_CLKCFG_REFFSEL_Pos;
    } else {
        regs.clkcfg |= (plan->fsel & I2S0_CLKCFG_FSEL_Msk) << I2S0_CLKCFG_FSEL_Pos;
        if (plan->div3) {
            regs.clkcfg |= 1U << I2S0_CLKCFG_DIV3_Pos;
        }
    }

    /* AMQCFG: MCLKSRC selects the NCO divider output; ASRCEN = 1 bypasses the
     * ASRC ("0: Enabled. 1: Disabled/Bypassed", apollo510L.h:12526). */
    regs.amqcfg = (1U << I2S0_AMQCFG_ASRCEN_Pos);
    if (plan->use_nco) {
        regs.amqcfg |= 1U << I2S0_AMQCFG_MCLKSRC_NCO_Pos;
    }
    regs.intdiv = plan->use_nco ? plan->intdiv : 0U;
    regs.fracdiv = plan->use_nco ? plan->fracdiv : 0U;

    /* I2SDATACFG: single phase, 2 channels, 16-bit subframes, sample
     * left-justified inside the subframe (JUST = 0), no data delay. */
    regs.i2sdatacfg =
        (I2S0_LEN_16B << I2S0_DATACFG_SSZ1_Pos) | (I2S0_LEN_16B << I2S0_DATACFG_WDLEN1_Pos) |
        (((uint32_t)(I2S_OUT_CHANNELS - 1U) & I2S0_DATACFG_FRLEN1_Msk) << I2S0_DATACFG_FRLEN1_Pos);

    /* I2SIOCFG: SDATA output on, frame period = FPER + 1 sclks, fsync active
     * low (I2S), transmit from the falling edge, master clocks, fsync high
     * for half the frame. */
    regs.i2siocfg = (1U << I2S0_IOCFG_OEN_Pos) |
                    (((uint32_t)plan->fper & I2S0_IOCFG_FPER_Msk) << I2S0_IOCFG_FPER_Pos) |
                    (1U << I2S0_IOCFG_FSP_Pos) | (1U << I2S0_IOCFG_MSL_Pos) |
                    (((uint32_t)plan->fwid & I2S0_IOCFG_FWID_Msk) << I2S0_IOCFG_FWID_Pos);

    /* DMACFG: TX DMA on, one request per half-buffer. A block is 8 samples, so
     * a 128-frame half is 256 samples = 32 blocks. */
    const uint32_t half_samples = (uint32_t)I2S_OUT_HALF_FRAMES * I2S_OUT_CHANNELS;
    const uint32_t blocks = half_samples / I2S0_DMA_BLOCK_SAMPLES;
    regs.dmacfg = (1U << I2S0_DMACFG_TXDMAEN_Pos) |
                  ((blocks & I2S0_DMACFG_TXREQCNT_Msk) << I2S0_DMACFG_TXREQCNT_Pos);

    /* TXLOWERLIMIT 0: TXFFI asserts as soon as the TX FIFO is empty, which is
     * the peripheral-side witness for an underrun. */
    regs.txfifolowerlimit = 0;

    /* I2S0MCLKOUTCRM.I2S0MCLKOUTCLKDIV: HFRC 48 MHz / (3 + 1) = 12 MHz, the
     * codec's MCLK (AIC3204_MCLK_HZ). "0=DIV1; 1=DIV2, ...", apollo510L.h:1486. */
    regs.mclkout_div = 3;
    return regs;
}

i2s_out_config_t i2s_out_build_config(uint32_t fs_hz) {
    i2s_out_config_t config;
    config.clock = i2s_out_plan_clock(fs_hz);
    config.regs = i2s_out_register_values(&config.clock);
    config.half_frames = (uint16_t)I2S_OUT_HALF_FRAMES;
    config.sample_rate_hz = config.clock.fs_hz;
    return config;
}

/* ─── ring ───────────────────────────────────────────────────────────────*/

#define I2S_OUT_RING_MASK (I2S_OUT_RING_FRAMES - 1U)

/* Compiler barrier between a payload copy and the index publication that makes
 * it visible to the other context. Same rule and same shape as
 * native_mailbox.c:11-15, and the reason V1 put __DMB() before its head bump
 * (FIRMWARE_0/src/aic3204.c:1516-1519): without it the index store may be
 * reordered ahead of the sample stores it is supposed to publish. */
static void ring_barrier(void) {
#if defined(__GNUC__) || defined(__clang__)
    __asm volatile("" ::: "memory");
#endif
}

void i2s_out_init(i2s_out_t *out, const i2s_out_hal_t *hal) {
    if (out == NULL) {
        return;
    }
    out->hal = hal;
    out->write_index = 0;
    out->read_index = 0;
    out->half_frames = (uint16_t)I2S_OUT_HALF_FRAMES;
    out->next_half = 0;
    out->running = false;
    out->underruns = 0;
    out->frames_silenced = 0;
    out->half_events = 0;
    out->full_events = 0;
    out->submits = 0;
    out->mailbox_rejects = 0;
    for (size_t i = 0; i < (size_t)I2S_OUT_RING_FRAMES * I2S_OUT_CHANNELS; ++i) {
        out->ring[i] = 0;
    }
    for (size_t h = 0; h < 2; ++h) {
        for (size_t i = 0; i < (size_t)I2S_OUT_HALF_FRAMES * I2S_OUT_CHANNELS; ++i) {
            out->halves[h][i] = 0;
        }
    }
}

size_t i2s_out_queued_frames(const i2s_out_t *out) {
    if (out == NULL) {
        return 0;
    }
    return (size_t)(out->write_index - out->read_index);
}

size_t i2s_out_free_frames(const i2s_out_t *out) {
    if (out == NULL) {
        return 0;
    }
    return (size_t)(I2S_OUT_RING_FRAMES - (out->write_index - out->read_index));
}

size_t i2s_out_write(i2s_out_t *out, const int16_t *interleaved_stereo, size_t frames) {
    if (out == NULL || (interleaved_stereo == NULL && frames != 0)) {
        return 0;
    }
    const size_t free_frames = i2s_out_free_frames(out);
    if (frames > free_frames) {
        frames = free_frames; /* short write, V1 aic3204_write contract */
    }

    const uint32_t write_index = out->write_index;
    for (size_t i = 0; i < frames; ++i) {
        const uint32_t slot = (write_index + (uint32_t)i) & I2S_OUT_RING_MASK;
        out->ring[slot * I2S_OUT_CHANNELS + 0U] = interleaved_stereo[i * I2S_OUT_CHANNELS + 0U];
        out->ring[slot * I2S_OUT_CHANNELS + 1U] = interleaved_stereo[i * I2S_OUT_CHANNELS + 1U];
    }
    /* Publish only after the samples are in place (single producer). */
    ring_barrier();
    out->write_index = write_index + (uint32_t)frames;
    return frames;
}

/* Move up to one half-buffer from the ring into `half`. A shortfall becomes
 * silence and, when `count_underrun`, is reported — never hidden by repeating
 * the previous buffer. */
static uint32_t refill_half(i2s_out_t *out, uint8_t half, bool count_underrun) {
    int16_t *destination = out->halves[half & 1U];
    const uint32_t read_index = out->read_index;
    const uint32_t queued = out->write_index - read_index;
    uint32_t take = queued;
    if (take > (uint32_t)out->half_frames) {
        take = (uint32_t)out->half_frames;
    }

    for (uint32_t i = 0; i < take; ++i) {
        const uint32_t slot = (read_index + i) & I2S_OUT_RING_MASK;
        destination[i * I2S_OUT_CHANNELS + 0U] = out->ring[slot * I2S_OUT_CHANNELS + 0U];
        destination[i * I2S_OUT_CHANNELS + 1U] = out->ring[slot * I2S_OUT_CHANNELS + 1U];
    }
    /* Release the slots only after the copy is complete (single consumer). */
    ring_barrier();
    out->read_index = read_index + take;

    const uint32_t shortfall = (uint32_t)out->half_frames - take;
    for (uint32_t i = take; i < (uint32_t)out->half_frames; ++i) {
        destination[i * I2S_OUT_CHANNELS + 0U] = 0;
        destination[i * I2S_OUT_CHANNELS + 1U] = 0;
    }
    if (shortfall != 0U && count_underrun) {
        ++out->underruns;
        out->frames_silenced += shortfall;
    }
    return shortfall;
}

static bool submit_half(i2s_out_t *out, uint8_t half) {
    if (out->hal == NULL || out->hal->submit == NULL) {
        return false;
    }
    if (out->hal->submit(out->hal->context, out->halves[half & 1U], out->half_frames, half) !=
        I2S_OUT_OK) {
        return false;
    }
    ++out->submits;
    return true;
}

i2s_out_status_t i2s_out_start(i2s_out_t *out, uint32_t fs_hz) {
    if (out == NULL || out->hal == NULL || out->hal->configure == NULL || out->hal->start == NULL ||
        out->hal->submit == NULL || fs_hz == 0U) {
        return I2S_OUT_ERR_ARG;
    }

    out->running = false;
    out->write_index = 0;
    out->read_index = 0;
    out->next_half = 0;
    out->underruns = 0;
    out->frames_silenced = 0;
    out->half_events = 0;
    out->full_events = 0;
    out->submits = 0;
    out->mailbox_rejects = 0;

    const i2s_out_config_t config = i2s_out_build_config(fs_hz);
    if (out->hal->configure(out->hal->context, &config) != I2S_OUT_OK) {
        return I2S_OUT_ERR_HAL;
    }

    /* Prime both descriptors. Priming is silence by design, so it is not an
     * underrun; anything after `start` that runs short is. */
    (void)refill_half(out, 0, false);
    (void)refill_half(out, 1, false);
    if (!submit_half(out, 0) || !submit_half(out, 1)) {
        return I2S_OUT_ERR_HAL;
    }

    if (out->hal->start(out->hal->context) != I2S_OUT_OK) {
        return I2S_OUT_ERR_HAL;
    }
    out->running = true;
    return I2S_OUT_OK;
}

void i2s_out_stop(i2s_out_t *out) {
    if (out == NULL) {
        return;
    }
    if (out->hal != NULL && out->hal->stop != NULL) {
        (void)out->hal->stop(out->hal->context);
    }
    out->running = false;
}

bool i2s_out_dma_event(i2s_out_t *out, native_event_type_t type, native_mailbox_t *mailbox) {
    if (out == NULL || !out->running) {
        return false;
    }

    uint8_t half;
    if (type == NATIVE_EVENT_I2S_HALF) {
        half = 0;
        ++out->half_events;
    } else if (type == NATIVE_EVENT_I2S_FULL) {
        half = 1;
        ++out->full_events;
    } else {
        return false;
    }

    (void)refill_half(out, half, true);
    (void)submit_half(out, half);
    out->next_half = (uint8_t)(half ^ 1U);

    if (mailbox == NULL) {
        return true; /* handled; there was simply nothing to publish to */
    }

    native_event_t event;
    event.type = type;
    event.channel = 0;
    event.frames = out->half_frames;
    event.buffer = (uintptr_t)out->halves[half & 1U];
    event.timestamp = out->half_events + out->full_events;
    /* Step 4: in the image this ISR-side hand-off is the bridge, which is the
     * single producer: it pushes and pends the RTIC hardware task. Host C
     * tests link no Rust archive, so they exercise the same mailbox they pass
     * in directly; that is a host test seam, never a second firmware producer. */
#if defined(__arm__)
    const bool posted = ap510_rtic_post_event(&event);
#else
    const bool posted = native_mailbox_push_from_isr(mailbox, &event);
#endif
    if (!posted) {
        ++out->mailbox_rejects;
        return false;
    }
    return true;
}

bool i2s_out_ready(const i2s_out_t *out) {
    return out != NULL && out->running;
}

uint32_t i2s_out_underruns(const i2s_out_t *out) {
    return (out == NULL) ? 0U : out->underruns;
}

uint32_t i2s_out_frames_silenced(const i2s_out_t *out) {
    return (out == NULL) ? 0U : out->frames_silenced;
}

const int16_t *i2s_out_half_buffer(const i2s_out_t *out, uint8_t half) {
    return (out == NULL) ? NULL : out->halves[half & 1U];
}
