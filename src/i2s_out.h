/* SPDX-License-Identifier: BSD-3-Clause */
/* i2s_out.h — I2S0 playback: clock arithmetic, register values, DMA ring.
 *
 * Three separable pieces, all host-testable:
 *
 *  1. `i2s_out_plan_clock()` — the sample-rate relation, in integer arithmetic.
 *     sclk = MCLK / divisor, fs = sclk / (FPER + 1). The divisor is either an
 *     NCO fraction (INTDIV + FRACDIV) or one of CLKCFG.FSEL's integer taps.
 *  2. `i2s_out_register_values()` — the exact words to write into CLKCFG,
 *     AMQCFG, INTDIV, FRACDIV, I2SDATACFG, I2SIOCFG and DMACFG for 16-bit
 *     stereo master mode, so the configuration is reviewable without hardware.
 *  3. The ring — a single-producer frame ring between the application and the
 *     codec, refilled one half-buffer per DMA half/full event and reported
 *     through the existing mailbox event names.
 *
 * Register fields mirror the Apollo510L device header
 * (modules/nsx-ambiq-sdk/.../CMSIS/AmbiqMicro/Include/apollo510L.h, I2S0 at
 * :12292-12800). They are mirrored, not included, so this file compiles in the
 * host tests and in the firmware with no #ifdef and no SDK header.
 *
 * Purity: no heap, no float, no stdio, no libc call. The ring is caller-owned;
 * every function either fills caller storage or returns a value.
 */
#ifndef AP510_I2S_OUT_H
#define AP510_I2S_OUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "native_mailbox.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- geometry ---------------------------------------------------------- */

#define I2S_OUT_FS_HZ ((uint32_t)48000)
#define I2S_OUT_CHANNELS ((uint32_t)2)
#define I2S_OUT_BITS_PER_SAMPLE ((uint32_t)16)

/* One DMA half-buffer. 128 frames at 48 kHz is 2.67 ms per half, 5.33 ms per
 * full buffer — the same 128-frame granularity audio_service.h already
 * declares (AUDIO_DMA_FRAMES). */
#define I2S_OUT_HALF_FRAMES 128U

/* Application-side ring, power of two so the index math is a mask. 1024 frames
 * is 21.3 ms of slack at 48 kHz. */
#define I2S_OUT_RING_FRAMES 1024U

#if (I2S_OUT_RING_FRAMES & (I2S_OUT_RING_FRAMES - 1U)) != 0
#error "I2S_OUT_RING_FRAMES must be a power of two"
#endif
#if (I2S_OUT_HALF_FRAMES & (I2S_OUT_HALF_FRAMES - 1U)) != 0
#error "I2S_OUT_HALF_FRAMES must be a power of two"
#endif
#if (I2S_OUT_RING_FRAMES < 2U * I2S_OUT_HALF_FRAMES)
#error "the ring must hold at least two half-buffers"
#endif

/* ---- I2S0 register fields (mirrored from apollo510L.h) ----------------- */

/* CLKCFG — apollo510L.h:12552-12582. */
#define I2S0_CLKCFG_MCLKEN_Pos (0U)
#define I2S0_CLKCFG_FSEL_Pos (4U)
#define I2S0_CLKCFG_FSEL_Msk (0x1FU)
#define I2S0_CLKCFG_REFFSEL_Pos (16U)
#define I2S0_CLKCFG_REFFSEL_Msk (0x07U)
#define I2S0_CLKCFG_DIV3_Pos (20U)

/* CLKCFG.FSEL encodings used here (apollo510L.h:12557-12572). */
#define I2S0_FSEL_HFRC_24MHZ ((uint32_t)8)
#define I2S0_FSEL_HFRC_12MHZ ((uint32_t)9)
#define I2S0_FSEL_HFRC_6MHZ ((uint32_t)10)
#define I2S0_FSEL_HFRC_3MHZ ((uint32_t)11)
#define I2S0_FSEL_HFRC_1_5MHZ ((uint32_t)12)
#define I2S0_FSEL_HFRC_750KHZ ((uint32_t)13)
#define I2S0_FSEL_HFRC_375KHZ ((uint32_t)14)
#define I2S0_FSEL_HFRC_48MHZ ((uint32_t)22)

/* CLKCFG.REFFSEL: NCO reference source (apollo510L.h:12576-12577). */
#define I2S0_REFFSEL_HFRC_48MHZ ((uint32_t)0)
#define I2S0_REFFSEL_HFRC_48MHZ_GATED ((uint32_t)1)
#define I2S0_REFFSEL_XT_24MHZ ((uint32_t)2)
#define I2S0_REFFSEL_HFRC2_48MHZ ((uint32_t)3)

/* AMQCFG — apollo510L.h:12520-12530. */
#define I2S0_AMQCFG_MCLKSRC_NCO_Pos (0U)
#define I2S0_AMQCFG_ASRCEN_Pos (1U)

/* I2SDATACFG — apollo510L.h:12406-12426. */
#define I2S0_DATACFG_SSZ1_Pos (0U)
#define I2S0_DATACFG_JUST_Pos (3U)
#define I2S0_DATACFG_WDLEN1_Pos (5U)
#define I2S0_DATACFG_FRLEN1_Pos (8U)
#define I2S0_DATACFG_FRLEN1_Msk (0x7FU)
#define I2S0_DATACFG_SSZ2_Pos (16U)
#define I2S0_DATACFG_DATADLY_Pos (19U)
#define I2S0_DATACFG_WDLEN2_Pos (21U)
#define I2S0_DATACFG_FRLEN2_Pos (24U)
#define I2S0_DATACFG_PH_Pos (31U)

/* Sample/channel length codes: 0:8b, 1:12b, 2:16b, 3:20b, 4:24b, 5:32b. */
#define I2S0_LEN_16B ((uint32_t)2)

/* I2SIOCFG — apollo510L.h:12430-12450. */
#define I2S0_IOCFG_OEN_Pos (0U)
#define I2S0_IOCFG_FPER_Pos (4U)
#define I2S0_IOCFG_FPER_Msk (0xFFFU)
#define I2S0_IOCFG_FSP_Pos (16U)
#define I2S0_IOCFG_PRTX_Pos (17U)
#define I2S0_IOCFG_MSL_Pos (18U)
#define I2S0_IOCFG_PRX_Pos (19U)
#define I2S0_IOCFG_FWID_Pos (20U)
#define I2S0_IOCFG_FWID_Msk (0xFFU)

/* DMACFG — apollo510L.h:12587-12615. A DMA "block" is 8 samples. */
#define I2S0_DMACFG_TXDMAEN_Pos (4U)
#define I2S0_DMACFG_TXREQCNT_Pos (8U)
#define I2S0_DMACFG_TXREQCNT_Msk (0xFFU)
#define I2S0_DMA_BLOCK_SAMPLES ((uint32_t)8)

/* Clock source frequencies this plan can name. CLKCFG.REFFSEL offers no 96 MHz
 * reference on this part (apollo510L.h:12576-12577), so the NCO runs from
 * HFRC 48 MHz and 48 MHz is the whole fractional budget. */
#define I2S0_HFRC_48MHZ_HZ ((uint32_t)48000000)

/* ---- clock plan -------------------------------------------------------- */

typedef struct {
    uint32_t fs_target_hz; /* requested rate */
    uint32_t fs_hz;        /* rate the plan actually produces */
    int32_t error_ppm;     /* (fs_hz - fs_target_hz) * 1e6 / fs_target_hz, rounded */
    bool exact;            /* fs_hz == fs_target_hz */
    bool use_nco;          /* true: AMQCFG.MCLKSRC = nco_clk, false: CLKCFG.FSEL tap */
    uint32_t ref_hz;       /* NCO reference frequency (use_nco only) */
    uint32_t div_num;      /* sclk = ref_hz * div_den / div_num (use_nco only) */
    uint32_t div_den;
    uint32_t intdiv;      /* I2S0.INTDIV */
    uint32_t fracdiv;     /* I2S0.FRACDIV, Q32 fraction of one sclk period */
    uint32_t fsel;        /* CLKCFG.FSEL (integer path) */
    bool div3;            /* CLKCFG.DIV3 (integer path) */
    uint32_t sclk_hz;     /* produced bit clock */
    uint16_t frame_sclks; /* sclks per frame = FPER + 1 */
    uint16_t fper;
    uint16_t fwid; /* fsync high width in sclks (half the frame) */
} i2s_out_clock_plan_t;

/* Best plan for `fs_hz`: the NCO fractional divider if it can hit the rate
 * exactly, otherwise the closest integer FSEL tap. */
i2s_out_clock_plan_t i2s_out_plan_clock(uint32_t fs_hz);

/* The same search restricted to the integer CLKCFG.FSEL taps and DIV3 — the
 * path with no fractional jitter. Exposed so the difference between "exact via
 * NCO" and "exact only at 46 875 Hz" is a test, not a claim. */
i2s_out_clock_plan_t i2s_out_plan_clock_integer_only(uint32_t fs_hz);

/* ---- register values --------------------------------------------------- */

typedef struct {
    uint32_t clkcfg;
    uint32_t amqcfg;
    uint32_t intdiv;
    uint32_t fracdiv;
    uint32_t i2sdatacfg;
    uint32_t i2siocfg;
    uint32_t dmacfg;
    uint32_t txfifolowerlimit;
    uint32_t mclkout_div; /* I2S0MCLKOUTCRM.I2S0MCLKOUTCLKDIV (0 = DIV1) */
} i2s_out_regs_t;

/* 16-bit stereo, single-phase, master (MSL = 1), I2S framing (FSP = 1: fsync
 * active low), transmit on the falling edge (PRTX = 0). */
i2s_out_regs_t i2s_out_register_values(const i2s_out_clock_plan_t *plan);

typedef struct {
    i2s_out_clock_plan_t clock;
    i2s_out_regs_t regs;
    uint16_t half_frames;
    uint32_t sample_rate_hz;
} i2s_out_config_t;

/* Build the whole I2S0 configuration for `fs_hz`. */
i2s_out_config_t i2s_out_build_config(uint32_t fs_hz);

/* ---- HAL vtable -------------------------------------------------------- */

typedef enum {
    I2S_OUT_OK = 0,
    I2S_OUT_ERR_ARG,
    I2S_OUT_ERR_HAL,
    I2S_OUT_ERR_STATE,
} i2s_out_status_t;

typedef struct {
    /* Program I2S0 for `config` (registers above, MCLKOUT divider, TX FIFO
     * limits). Called once per start. */
    i2s_out_status_t (*configure)(void *context, const i2s_out_config_t *config);
    /* Enable the TX DMA and the serial transmit path. */
    i2s_out_status_t (*start)(void *context);
    /* Disable TX, flush the FIFO. */
    i2s_out_status_t (*stop)(void *context);
    /* Hand the HAL one half-buffer to transmit. `half` is 0 or 1 so a HAL can
     * pick the matching DMA descriptor. */
    i2s_out_status_t (*submit)(void *context, const int16_t *frames, uint16_t frame_count,
                               uint8_t half);
    void *context;
} i2s_out_hal_t;

/* ---- ring -------------------------------------------------------------- */

typedef struct {
    const i2s_out_hal_t *hal;
    /* Cross-context indices. The application writes write_index, the ISR writes
     * read_index, and each side reads the other. Both are volatile and every
     * update is separated from the payload copy by ring_barrier()
     * (src/i2s_out.c), the same discipline native_mailbox.c:11-15 uses: a plain
     * store could otherwise be published before the samples it describes. */
    volatile uint32_t write_index; /* frames handed in by the application */
    volatile uint32_t read_index;  /* frames consumed by the DMA refill */
    uint16_t half_frames;
    volatile uint8_t next_half;
    bool running;
    /* ISR-written, task-read diagnostics. */
    volatile uint32_t underruns;       /* half-buffer refills that could not be filled */
    volatile uint32_t frames_silenced; /* frames of silence inserted to cover them */
    volatile uint32_t half_events;     /* NATIVE_EVENT_I2S_HALF delivered */
    volatile uint32_t full_events;     /* NATIVE_EVENT_I2S_FULL delivered */
    volatile uint32_t submits;         /* buffers handed to the HAL */
    volatile uint32_t mailbox_rejects; /* events the mailbox refused (it counts its own drops) */
    int16_t ring[I2S_OUT_RING_FRAMES * I2S_OUT_CHANNELS];
    int16_t halves[2][I2S_OUT_HALF_FRAMES * I2S_OUT_CHANNELS];
} i2s_out_t;

void i2s_out_init(i2s_out_t *out, const i2s_out_hal_t *hal);

/* Configure, prime both halves (silence if the ring is empty) and start.
 * Fails without touching the HAL when `hal` or the ring is invalid. */
i2s_out_status_t i2s_out_start(i2s_out_t *out, uint32_t fs_hz);
void i2s_out_stop(i2s_out_t *out);

/* Non-blocking, V1's aic3204_write contract (FIRMWARE_0/src/aic3204.c:1498):
 * returns the number of frames actually queued, which may be fewer than
 * requested and may be zero. Interleaved L,R. */
size_t i2s_out_write(i2s_out_t *out, const int16_t *interleaved_stereo, size_t frames);

/* ISR side. `type` is NATIVE_EVENT_I2S_HALF (first half consumed) or
 * NATIVE_EVENT_I2S_FULL (second half consumed). Refills that half from the
 * ring, submits it, and pushes the same event name into `mailbox` when one is
 * supplied. A refill that runs short inserts silence and increments
 * `underruns` — it never blocks and never silently repeats stale audio.
 * Returns true when the event was handled; when a mailbox is supplied the
 * result also requires the push to have succeeded (a refused push increments
 * `mailbox_rejects`). */
bool i2s_out_dma_event(i2s_out_t *out, native_event_type_t type, native_mailbox_t *mailbox);

bool i2s_out_ready(const i2s_out_t *out);
size_t i2s_out_queued_frames(const i2s_out_t *out);
size_t i2s_out_free_frames(const i2s_out_t *out);
uint32_t i2s_out_underruns(const i2s_out_t *out);
uint32_t i2s_out_frames_silenced(const i2s_out_t *out);
const int16_t *i2s_out_half_buffer(const i2s_out_t *out, uint8_t half);

#ifdef __cplusplus
}
#endif

#endif /* AP510_I2S_OUT_H */
