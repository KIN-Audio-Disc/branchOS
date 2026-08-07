/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * AIC3204 codec driver — Apollo510D Lite implementation.
 *
 * Apollo510L is the I2S master; the codec is slave. Nominal Fs ≈ 46.875 kHz
 * (BCLK = 1.5 MHz, 32 BCLK per WCLK cycle).
 *
 * Clock chain:
 *   HFRC96 ──NCO (INTDIV/FRACDIV)──▶ I2S module clock = BCLK = 1.5 MHz
 *   BCLK ÷ FPER(32) ──────────────▶ WCLK = 46.875 kHz
 *   HFRC48 ÷ 4 ───────────────────▶ MCLKOUT = 12 MHz → codec CODEC_CLKIN
 *   Codec: NDAC=1, MDAC=4, DOSR=64 → DAC_FS = 46.875 kHz (matches WCLK)
 *
 * The codec register sequence is identical to FIRMWARE_0 (same
 * TLV320AIC3204). Only the transport layer changed:
 *   - I2C via am_hal_iom_blocking_transfer() (IOM modules, not CTimer
 *     bit-banging).
 *   - I2S via the am_hal_i2s_* HAL: NCO-clocked master, ping-pong TX DMA,
 *     ISR refills the completed half from the FIFO and posts
 *     NATIVE_EVENT_I2S_HALF/FULL to the native mailbox.
 *
 * DMA buffer framing: one 32-bit I2S slot per word, 16-bit sample
 * left-justified (bits [31:16]) = standard I2S MSB-first framing. A stereo
 * frame occupies two words (L, R).
 */

#include "aic3204.h"

#include <string.h>

#include "aic3204_dsp.h"
#include "am_mcu_apollo.h"
#include "am_util_delay.h"
#include "am_util_stdio.h"
#include "app_runtime.h"
#include "native_mailbox.h"

/* ───── init instrumentation (compile out for release) ─────────────────── */
#ifndef AIC3204_INIT_DEBUG
#define AIC3204_INIT_DEBUG 0
#endif
#ifndef AIC3204_SETTLE_MS
#define AIC3204_SETTLE_MS 50u
#endif
/* Post-reset probe window: AIC3204_PROBE_ATTEMPTS * 2 ms. The first
 * page-select can NAK while the codec finishes coming out of reset. */
#ifndef AIC3204_PROBE_ATTEMPTS
#define AIC3204_PROBE_ATTEMPTS 250u
#endif
#if AIC3204_INIT_DEBUG
#define AIC3204_DBG(...) am_util_stdio_printf(__VA_ARGS__)
#else
#define AIC3204_DBG(...) ((void)0)
#endif

/* ───── clocks ──────────────────────────────────────────────────────────── */
#define AIC3204_HFRC96_HZ          (96000000u)
#define AIC3204_HFRC48_HZ          (48000000u)
/* BCLK = 46.875 kHz * 32 BCLK/frame = 1.5 MHz; NCO divider = 96/1.5 = 64. */
#define AIC3204_BCLK_NOMINAL_HZ    (1500000u)
#define AIC3204_NCO_DIV_NOMINAL    (64.0)
/* MCLKOUT = HFRC48 / 4 = 12 MHz (codec CODEC_CLKIN). */
#define AIC3204_MCLKOUT_DIV        4u

/* ───── board wiring (fixed I2S pins on the Apollo510D Lite) ────────────── */
#define AIC3204_PIN_BCLK           10u   /* I2S0_CLK  (FNCSEL 12) */
#define AIC3204_PIN_WCLK           12u   /* I2S0_WS    (FNCSEL 12) */
#define AIC3204_PIN_DOUT           13u   /* I2S0_SDOUT (FNCSEL 12) */
#define AIC3204_I2S_FNCSEL         12u
/* MCLKOUT pin comes from the config (default GPIO27, FNCSEL 1 = I2S0_MCLK). */
#define AIC3204_MCLKOUT_FNCSEL     1u

/* I2C SCL/SDA per IOM module (Apollo510L pin mux). */
typedef struct {
    uint8_t scl;
    uint8_t scl_fn;
    uint8_t sda;
    uint8_t sda_fn;
} aic3204_i2c_pins_t;

static const aic3204_i2c_pins_t k_i2c_pins[4] = {
    { 5u, 0u, 6u, 0u },    /* IOM0 */
    { 8u, 1u, 9u, 1u },    /* IOM1 */
    { 25u, 0u, 26u, 0u },  /* IOM2 */
    { 29u, 0u, 30u, 0u },  /* IOM3 */
};

#define I2C_MAX_BURST_BYTES 32u

/* ───── audio FIFO ──────────────────────────────────────────────────────── */
/*
 * Power-of-2 frames. Sized to ride out the longest producer stall (the UI
 * refresh renders and encodes a full frame inline without feeding the codec).
 * 8192 frames at 46.875 kHz buffers ~175 ms (32 KB SRAM).
 */
#define FIFO_SIZE          8192u
#define FIFO_MASK          (FIFO_SIZE - 1u)
#define DMA_FRAMES         128u      /* frames per DMA half (ping/pong) */
#define DMA_WORDS          (DMA_FRAMES * 2u)   /* stereo: L,R words per frame */

static volatile uint32_t g_fifo[FIFO_SIZE] __attribute__((aligned(32)));
static volatile uint32_t g_fifo_head;     /* writer (thread) */
static volatile uint32_t g_fifo_tail;     /* reader (ISR) */
static volatile uint32_t g_fifo_underflows;

/* Ping-pong TX DMA buffers: one 32-bit I2S word per sample slot. */
static uint32_t g_dma_buf[2][DMA_WORDS] __attribute__((aligned(32)));
static uint32_t g_dma_active;             /* 0/1 — half the DMA is playing */

/* ───── driver state ────────────────────────────────────────────────────── */
static void *g_iom_handle;
static void *g_i2s_handle;
static bool  g_running;                   /* clocks + codec brought up */
static uint8_t g_i2c_addr_7;
static uint8_t g_current_page = 0xFFu;    /* invalidate page cache */
static uint32_t g_i2c_module;
static uint32_t g_i2s_module;
static uint32_t g_codec_nreset_pin;

static aic3204_dac_prb_t g_dac_prb = AIC3204_DAC_PRB_P1;
static bool g_dac_prb_valid;
static aic3204_dac_coeff_buffer_t g_dac_active_coeff_buffer =
    AIC3204_DAC_COEFF_BUFFER_A;
static bool g_dac_active_coeff_buffer_valid;
static bool g_dac_adaptive_filtering_enabled;
static bool g_dac_adaptive_filtering_valid;

static volatile uint8_t  g_i2c_error_page = 0xFFu;
static volatile uint8_t  g_i2c_error_reg  = 0xFFu;
static volatile uint32_t g_i2c_error_hw_status;

/* ═══ I²C primitives (am_hal_iom_blocking_transfer) ══════════════════════ */

static void note_i2c_error(uint8_t page, uint8_t reg, uint32_t hw_status)
{
    g_i2c_error_page = page;
    g_i2c_error_reg = reg;
    g_i2c_error_hw_status = hw_status;
}

void aic3204_last_i2c_error(uint8_t *page, uint8_t *reg, uint32_t *hw_status)
{
    if (page != NULL) *page = g_i2c_error_page;
    if (reg != NULL) *reg = g_i2c_error_reg;
    if (hw_status != NULL) *hw_status = g_i2c_error_hw_status;
}

/*
 * Single IOM transaction. `tx`/`tx_len` and `rx`/`rx_len` are mutually
 * exclusive halves of the transfer; the codec register address goes in the
 * transaction "instruction" (offset) so the IOM emits [reg][data…] on the
 * wire, or [reg] then a repeated-start read for RX.
 */
static uint32_t iom_i2c_xfer(uint8_t reg,
                             const uint8_t *tx, size_t tx_len,
                             uint8_t *rx, size_t rx_len)
{
    if (g_iom_handle == NULL) {
        return AM_HAL_STATUS_INVALID_OPERATION;
    }

    am_hal_iom_transfer_t txn;
    memset(&txn, 0, sizeof(txn));

    txn.uPeerInfo.ui32I2CDevAddr = g_i2c_addr_7;
    txn.ui32InstrLen = 1u;
    txn.ui64Instr = reg;
    txn.bContinue = false;
    txn.ui8Priority = 1u;

    if (rx != NULL && rx_len > 0u) {
        txn.ui32NumBytes = (uint32_t)rx_len;
        txn.eDirection = AM_HAL_IOM_RX;
        txn.pui32RxBuffer = (uint32_t *)rx;
    } else {
        txn.ui32NumBytes = (uint32_t)tx_len;
        txn.eDirection = AM_HAL_IOM_TX;
        txn.pui32TxBuffer = (const uint32_t *)tx;
    }

    return am_hal_iom_blocking_transfer(g_iom_handle, &txn);
}

/*
 * The IOM's TX buffer is uint32-based: bytes are packed 4-per-word,
 * little-endian (byte 0 in bits [7:0] of the first word). For single-byte
 * writes the whole word is pushed; the engine only sends TSIZE bytes.
 */
static uint32_t iom_write(uint8_t reg, uint8_t value)
{
    const uint32_t word = (uint32_t)value;
    return iom_i2c_xfer(reg, (const uint8_t *)&word, 1u, NULL, 0u);
}

static uint32_t iom_read(uint8_t reg, uint8_t *value)
{
    uint32_t word = 0u;
    const uint32_t st = iom_i2c_xfer(reg, NULL, 0u, (uint8_t *)&word, 1u);
    if (st == AM_HAL_STATUS_SUCCESS) {
        *value = (uint8_t)(word & 0xFFu);
    }
    return st;
}

static uint32_t iom_write_bytes(uint8_t reg, const uint8_t *values, size_t len)
{
    if (values == NULL || len == 0u || len > I2C_MAX_BURST_BYTES) {
        return AM_HAL_STATUS_INVALID_ARG;
    }

    /* Pack the payload into 32-bit words, little-endian. */
    uint32_t words[I2C_MAX_BURST_BYTES / 4u + 1u];
    const size_t word_count = (len + 3u) / 4u;
    for (size_t i = 0u; i < word_count; ++i) {
        uint32_t word = 0u;
        for (size_t b = 0u; b < 4u && (i * 4u + b) < len; ++b) {
            word |= (uint32_t)values[i * 4u + b] << (8u * b);
        }
        words[i] = word;
    }

    return iom_i2c_xfer(reg, (const uint8_t *)words, len, NULL, 0u);
}

/* ═══ Codec register access with page cache ══════════════════════════════ */

static aic3204_status_t codec_write(uint8_t page, uint8_t reg, uint8_t val)
{
    if (page != g_current_page) {
        uint32_t st = iom_write(0x00, page);
        if (st != AM_HAL_STATUS_SUCCESS) {
            note_i2c_error(page, 0x00, st);
            return AIC3204_ERR_I2C;
        }
        g_current_page = page;
    }
    uint32_t st = iom_write(reg, val);
    if (st != AM_HAL_STATUS_SUCCESS) {
        note_i2c_error(page, reg, st);
        return AIC3204_ERR_I2C;
    }
    return AIC3204_OK;
}

static aic3204_status_t codec_read(uint8_t page, uint8_t reg, uint8_t *val)
{
    if (val == NULL) {
        return AIC3204_ERR_ARG;
    }
    if (page != g_current_page) {
        uint32_t st = iom_write(0x00, page);
        if (st != AM_HAL_STATUS_SUCCESS) {
            note_i2c_error(page, 0x00, st);
            return AIC3204_ERR_I2C;
        }
        g_current_page = page;
    }

    uint32_t st = iom_read(reg, val);
    if (st != AM_HAL_STATUS_SUCCESS) {
        note_i2c_error(page, reg, st);
        return AIC3204_ERR_I2C;
    }
    return AIC3204_OK;
}

static aic3204_status_t codec_write_bytes(uint8_t page, uint8_t reg,
                                          const uint8_t *values, size_t len)
{
    if (values == NULL || len == 0u) {
        return AIC3204_ERR_ARG;
    }
    if (reg >= 128u || len > (128u - reg)) {
        return AIC3204_ERR_ARG;
    }
    if (page != g_current_page) {
        uint32_t st = iom_write(0x00, page);
        if (st != AM_HAL_STATUS_SUCCESS) {
            note_i2c_error(page, 0x00, st);
            return AIC3204_ERR_I2C;
        }
        g_current_page = page;
    }

    while (len > 0u) {
        size_t chunk = len;
        if (chunk > I2C_MAX_BURST_BYTES) {
            chunk = I2C_MAX_BURST_BYTES;
        }

        uint32_t st = iom_write_bytes(reg, values, chunk);
        if (st != AM_HAL_STATUS_SUCCESS) {
            note_i2c_error(page, reg, st);
            return AIC3204_ERR_I2C;
        }

        values += chunk;
        len -= chunk;
        reg = (uint8_t)(reg + chunk);
    }

    return AIC3204_OK;
}

static aic3204_status_t i2c_bringup(uint32_t module, uint32_t freq_hz)
{
    if (module >= (sizeof(k_i2c_pins) / sizeof(k_i2c_pins[0]))) {
        return AIC3204_ERR_ARG;
    }

    uint32_t hw_status = am_hal_iom_initialize(module, &g_iom_handle);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        note_i2c_error(0xFFu, 0xF0u, hw_status);
        return AIC3204_ERR_I2C;
    }
    hw_status = am_hal_iom_power_ctrl(g_iom_handle, AM_HAL_SYSCTRL_WAKE, false);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        note_i2c_error(0xFFu, 0xF1u, hw_status);
        return AIC3204_ERR_I2C;
    }

    am_hal_iom_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.eInterfaceMode = AM_HAL_IOM_I2C_MODE;
    cfg.ui32ClockFreq = freq_hz;
    cfg.pNBTxnBuf = NULL;
    cfg.ui32NBTxnBufLength = 0u;

    hw_status = am_hal_iom_configure(g_iom_handle, &cfg);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        note_i2c_error(0xFFu, 0xF2u, hw_status);
        return AIC3204_ERR_I2C;
    }
    hw_status = am_hal_iom_enable(g_iom_handle);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        note_i2c_error(0xFFu, 0xF3u, hw_status);
        return AIC3204_ERR_I2C;
    }

    /* Mux the SCL/SDA pads to the I2C alternate function. */
    const aic3204_i2c_pins_t *pins = &k_i2c_pins[module];
    am_hal_gpio_pincfg_t scl_cfg = AM_HAL_GPIO_PINCFG_INPUT;
    scl_cfg.GP.cfg_b.uFuncSel = pins->scl_fn;
    (void)am_hal_gpio_pinconfig(pins->scl, scl_cfg);
    am_hal_gpio_pincfg_t sda_cfg = AM_HAL_GPIO_PINCFG_INPUT;
    sda_cfg.GP.cfg_b.uFuncSel = pins->sda_fn;
    (void)am_hal_gpio_pinconfig(pins->sda, sda_cfg);

    return AIC3204_OK;
}

/* Release the IOM claimed by i2c_bringup() so a later init can re-claim it. */
static void i2c_teardown(void)
{
    if (g_iom_handle != NULL) {
        (void)am_hal_iom_disable(g_iom_handle);
        (void)am_hal_iom_power_ctrl(g_iom_handle, AM_HAL_SYSCTRL_DEEPSLEEP,
                                    false);
        (void)am_hal_iom_uninitialize(g_iom_handle);
        g_iom_handle = NULL;
    }
    g_current_page = 0xFFu;
}

/* ═══ Reset + pin mux ════════════════════════════════════════════════════ */

static void gpio_mux_alt_fn(uint32_t pin, uint32_t fncsel)
{
    am_hal_gpio_pincfg_t cfg = AM_HAL_GPIO_PINCFG_OUTPUT_WITH_READ;
    cfg.GP.cfg_b.uFuncSel = fncsel;
    (void)am_hal_gpio_pinconfig(pin, cfg);
}

/* Route the I2S + MCLKOUT pads to their alternate functions. */
static void i2s_pins_config(uint32_t mclk_out_pin)
{
    gpio_mux_alt_fn(AIC3204_PIN_BCLK, AIC3204_I2S_FNCSEL);
    gpio_mux_alt_fn(AIC3204_PIN_WCLK, AIC3204_I2S_FNCSEL);
    gpio_mux_alt_fn(AIC3204_PIN_DOUT, AIC3204_I2S_FNCSEL);
    if (mclk_out_pin != 0u) {
        gpio_mux_alt_fn(mclk_out_pin, AIC3204_MCLKOUT_FNCSEL);
    }
}

static void codec_nreset_low(void)
{
    /* Drive low before enabling the output to avoid a high glitch from the
     * pull-up while the pinmux switches. */
    am_hal_gpio_output_clear(g_codec_nreset_pin);
    (void)am_hal_gpio_pinconfig(g_codec_nreset_pin,
                                am_hal_gpio_pincfg_output_with_read);
}

static void codec_reset_pulse(void)
{
    codec_nreset_low();
    am_util_delay_ms(10);
    am_hal_gpio_output_set(g_codec_nreset_pin);
    am_util_delay_ms(10);
}

/* ═══ Codec register sequence ════════════════════════════════════════════ */

typedef struct { uint8_t page, reg, val; } codec_reg_step_t;

/* MCLK = 12 MHz = 256 * 46.875 kHz, so the codec PLL is unnecessary. */
static const codec_reg_step_t k_init_seq_a[] = {
    /* Reset (self-clearing). */
    {0,   1, 0x01},

    /* Clock mux: CODEC_CLKIN = MCLK. Leave PLL powered down (P=1, R=1). */
    {0,   4, 0x00},
    {0,   5, 0x11},
};

/* Continue with dividers and analog setup. */
static const codec_reg_step_t k_init_seq_b[] = {
    {0,  11, 0x81},   /* NDAC = 1, powered */
    {0,  12, 0x84},   /* MDAC = 4, powered */
    {0,  13, 0x00},   /* DOSR MSB */
    {0,  14, 0x40},   /* DOSR LSB = 64: 12 MHz / 1 / 4 / 64 = 46.875 kHz */

    /* Audio interface: standard I2S, 16-bit, BCLK + WCLK as inputs (codec
     * slave). I2S framing: WCLK low starts the left channel, data presented
     * one BCLK after the WCLK edge. */
    {0,  27, 0x00},
    {0,  28, 0x00},   /* no extra data offset */
    {0,  29, 0x08},   /* BCLK captured on the falling edge */

    /* Analog block bring-up (Page 1). */
    {1,   1, 0x08},   /* AVDD LDO active (don't tie to DVDD) */
    {1,   2, 0x01},   /* enable analog blocks */
    {1, 123, 0x01},   /* reference fast power-up (~40 ms) */
    /* Low-power HP common-mode: full-chip CM = 0.9 V, HPL/HPR CM follows it,
     * HPL/HPR powered from AVDD (P1R10 D1 = 0). */
    {1,  10, 0x00},
    {1,   3, 0x08},   /* Left DAC PTM_P1, Class-AB HP routing */
    {1,   4, 0x08},   /* Right DAC PTM_P1, Class-AB HP routing */
};

/* Final stage: routing, drivers, volumes. */
static const codec_reg_step_t k_init_seq_c[] = {
    {1,  12, 0x08},   /* DAC_L → HPL */
    {1,  13, 0x08},   /* DAC_R → HPR */
    {1,  16, 0x00},   /* HPL gain = 0 dB */
    {1,  17, 0x00},   /* HPR gain = 0 dB */
    /* HP driver startup: slow charge of output cap suppresses turn-on pop.
     * Must be programmed BEFORE the HP power-up below. */
    {1,  20, 0x25},
    {1,   9, 0x30},   /* power HPL + HPR drivers */

    /* PRB_P11: interpolation filter B, stereo, 6 biquads + 1st-order IIR,
     * resource class 8 — the maximum this clock tree affords, since
     * MDAC * DOSR / 32 = 4 * 64 / 32 = 8 (SLAA557 §2.4.6). */
    {0,  60, AIC3204_DAC_PRB_P11},
    /* DAC channel setup: LDAC+RDAC on, L→L, R→R, normal soft-step. */
    {0,  63, 0xD4},
    {0,  64, 0x00},   /* unmute */
    {0,  65, 0x00},   /* L DAC digital gain = 0 dB */
    {0,  66, 0x00},   /* R DAC digital gain = 0 dB */
};

static aic3204_status_t run_seq(const char *tag,
                                const codec_reg_step_t *s, size_t n)
{
    (void)tag;
    for (size_t i = 0; i < n; ++i) {
        aic3204_status_t st = codec_write(s[i].page, s[i].reg, s[i].val);
        if (st != AIC3204_OK) {
            uint8_t ep = 0xFFu, er = 0xFFu;
            uint32_t eh = 0u;
            aic3204_last_i2c_error(&ep, &er, &eh);
            AIC3204_DBG("aic3204: %s[%u] write P%u R%u FAILED "
                        "(p=%u r=%u hw=0x%x)\n",
                        tag, (unsigned)i, s[i].page, s[i].reg,
                        ep, er, (unsigned)eh);
            return st;
        }
    }
    return AIC3204_OK;
}

/* ═══ I2S bringup (am_hal_i2s HAL, ping-pong TX DMA) ═════════════════════ */

static am_hal_i2s_data_format_t g_i2s_data_format;
static am_hal_i2s_io_signal_t g_i2s_io_signal;
static am_hal_i2s_transfer_t g_i2s_transfer;
static am_hal_i2s_config_t g_i2s_config;

/* Reprogram the NCO divider: BCLK = HFRC96 / divider. */
static void i2s_set_nco_divider(double divider)
{
    if (g_i2s_handle == NULL) {
        return;
    }
    uint32_t i = (uint32_t)divider;
    uint64_t q = (uint64_t)((divider - (double)i) * 0x100000000ULL + 0.5);
    if (q == 0x100000000ULL) {
        i += 1u;
        q = 0u;
    }
    if (i < 4u) {
        i = 4u;
    }
    I2Sn(g_i2s_module)->INTDIV = i;
    I2Sn(g_i2s_module)->FRACDIV = (uint32_t)q;
}

static aic3204_status_t i2s_bringup(uint32_t module)
{
    uint32_t hw_status = am_hal_i2s_initialize(module, &g_i2s_handle);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        return AIC3204_ERR_I2C;
    }
    hw_status = am_hal_i2s_power_control(g_i2s_handle, AM_HAL_SYSCTRL_WAKE,
                                         false);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        return AIC3204_ERR_I2C;
    }

    /* Standard I2S: stereo, 16-bit slots, 1-BCLK data delay, left channel on
     * WCLK low, data changes on the falling BCLK edge. */
    g_i2s_data_format.ePhase = AM_HAL_I2S_DATA_PHASE_SINGLE;
    g_i2s_data_format.ui32ChannelNumbersPhase1 = 2u;   /* stereo */
    g_i2s_data_format.ui32ChannelNumbersPhase2 = 0u;
    g_i2s_data_format.eChannelLenPhase1 = AM_HAL_I2S_FRAME_WDLEN_16BITS;
    g_i2s_data_format.eChannelLenPhase2 = AM_HAL_I2S_FRAME_WDLEN_16BITS;
    g_i2s_data_format.eDataDelay = 1u;
    g_i2s_data_format.eSampleLenPhase1 = AM_HAL_I2S_SAMPLE_LENGTH_16BITS;
    g_i2s_data_format.eSampleLenPhase2 = AM_HAL_I2S_SAMPLE_LENGTH_16BITS;
    g_i2s_data_format.eDataJust = AM_HAL_I2S_DATA_JUSTIFIED_LEFT;

    g_i2s_io_signal.sFsyncPulseCfg.eFsyncPulseType =
        AM_HAL_I2S_FSYNC_PULSE_HALF_FRAME_PERIOD;
    g_i2s_io_signal.sFsyncPulseCfg.ui32FsyncPulseWidth = 0u;
    g_i2s_io_signal.eFyncCpol = AM_HAL_I2S_IO_FSYNC_CPOL_LOW;
    g_i2s_io_signal.eRxCpol = AM_HAL_I2S_IO_RX_CPOL_RISING;
    g_i2s_io_signal.eTxCpol = AM_HAL_I2S_IO_TX_CPOL_FALLING;

    g_i2s_transfer.ui32RxTargetAddr = 0u;
    g_i2s_transfer.ui32RxTargetAddrReverse = 0u;
    g_i2s_transfer.ui32RxTotalCount = 0u;
    g_i2s_transfer.ui32TxTargetAddr = (uint32_t)(uintptr_t)g_dma_buf[0];
    g_i2s_transfer.ui32TxTargetAddrReverse = (uint32_t)(uintptr_t)g_dma_buf[1];
    g_i2s_transfer.ui32TxTotalCount = DMA_WORDS;

    g_i2s_config.eMode = AM_HAL_I2S_IO_MODE_MASTER;
    g_i2s_config.eXfer = AM_HAL_I2S_XFER_TX;
    g_i2s_config.eClock = AM_HAL_I2S_CLKSEL_NCO_HFRC_96MHz;
    g_i2s_config.eDiv3 = 0u;
    g_i2s_config.f64NcoDiv = AIC3204_NCO_DIV_NOMINAL;
    g_i2s_config.eASRC = 0u;
    g_i2s_config.eData = &g_i2s_data_format;
    g_i2s_config.eIO = &g_i2s_io_signal;
    g_i2s_config.eTransfer = &g_i2s_transfer;
    g_i2s_config.ui32ClockDivideRatio = 1u;   /* CRM REFCLK = HFRC96 / 1 */
    g_i2s_config.eMclkout = AM_HAL_I2S_MCLKOUT_SEL_HFRC48;
    g_i2s_config.ui32MclkoutDiv = AIC3204_MCLKOUT_DIV;   /* 48/4 = 12 MHz */

    hw_status = am_hal_i2s_configure(g_i2s_handle, &g_i2s_config);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        return AIC3204_ERR_I2C;
    }
    hw_status = am_hal_i2s_dma_configure(g_i2s_handle, &g_i2s_config,
                                         &g_i2s_transfer);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        return AIC3204_ERR_I2C;
    }

    /* Pre-load digital silence into both DMA halves so the first cycles are
     * silent until the ISR pulls real data from the FIFO. */
    for (uint32_t h = 0u; h < 2u; ++h) {
        for (uint32_t i = 0u; i < DMA_WORDS; ++i) {
            g_dma_buf[h][i] = 0u;
        }
    }

    hw_status = am_hal_i2s_enable(g_i2s_handle);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        return AIC3204_ERR_I2C;
    }

    /* configure() asserts TXRST; the HAL requires it cleared before the
     * DMA transfer starts. */
    I2Sn(module)->I2SCTL_b.TXRST = 0;

    NVIC_ClearPendingIRQ(I2S0_IRQn);
    NVIC_SetPriority(I2S0_IRQn, 0);
    NVIC_EnableIRQ(I2S0_IRQn);

    hw_status = am_hal_i2s_dma_transfer_start(g_i2s_handle, &g_i2s_config);
    if (hw_status != AM_HAL_STATUS_SUCCESS) {
        NVIC_DisableIRQ(I2S0_IRQn);
        return AIC3204_ERR_I2C;
    }
    return AIC3204_OK;
}

/* Refill one DMA half (DMA_FRAMES stereo frames) from the FIFO. */
static void i2s_refill_dma_half(uint32_t *buf)
{
    uint32_t tail = g_fifo_tail;
    const uint32_t head = g_fifo_head;
    uint32_t n = head - tail;
    if (n > DMA_FRAMES) {
        n = DMA_FRAMES;
    }

    for (uint32_t i = 0u; i < DMA_FRAMES; ++i) {
        uint32_t word = 0u;   /* digital silence on underrun */
        if (i < n) {
            word = g_fifo[tail & FIFO_MASK];
            tail++;
        }
        const uint32_t l = (word >> 16) & 0xFFFFu;
        const uint32_t r = word & 0xFFFFu;
        buf[2u * i] = l << 16;
        buf[2u * i + 1u] = r << 16;
    }
    if (n < DMA_FRAMES) {
        g_fifo_underflows++;
    }
    g_fifo_tail = tail;
}

/* ═══ I2S ISR ════════════════════════════════════════════════════════════ */

void am_dspi2s0_isr(void)
{
    uint32_t status = 0u;
    (void)am_hal_i2s_interrupt_status_get(g_i2s_handle, &status, true);

    if ((status & AM_HAL_I2S_INT_TXDMACPL) != 0u) {
        /* The half that just finished is g_dma_buf[g_dma_active]; refill it
         * while the DMA moves to the other half, then let the HAL reload. */
        uint32_t *done = g_dma_buf[g_dma_active];
        i2s_refill_dma_half(done);
        g_dma_active ^= 1u;
        (void)am_hal_i2s_interrupt_service(g_i2s_handle,
                                           AM_HAL_I2S_INT_TXDMACPL,
                                           &g_i2s_config);

        native_mailbox_t *mailbox = app_runtime_native_mailbox();
        if (mailbox != NULL) {
            static bool s_event_half;
            native_event_t event;
            event.type = s_event_half ? NATIVE_EVENT_I2S_HALF
                                      : NATIVE_EVENT_I2S_FULL;
            s_event_half = !s_event_half;
            event.channel = (uint8_t)g_i2s_module;
            event.frames = DMA_FRAMES;
            event.buffer = (uintptr_t)done;
            event.timestamp = 0u;
            (void)native_mailbox_push_from_isr(mailbox, &event);
        }
    }
}

/* ═══ DAC DSP helpers ════════════════════════════════════════════════════ */

static bool channel_mask_valid(uint8_t channels)
{
    return (channels & AIC3204_DAC_CHANNEL_STEREO) != 0u &&
           (channels & (uint8_t)~AIC3204_DAC_CHANNEL_STEREO) == 0u;
}

static bool biquad_valid(const aic3204_dac_biquad_t *bq)
{
    return bq != NULL &&
           aic3204_dac_coeff24_valid(bq->n0) &&
           aic3204_dac_coeff24_valid(bq->n1) &&
           aic3204_dac_coeff24_valid(bq->n2) &&
           aic3204_dac_coeff24_valid(bq->d1) &&
           aic3204_dac_coeff24_valid(bq->d2);
}

static bool iir_valid(const aic3204_dac_iir_t *iir)
{
    return iir != NULL &&
           aic3204_dac_coeff24_valid(iir->n0) &&
           aic3204_dac_coeff24_valid(iir->n1) &&
           aic3204_dac_coeff24_valid(iir->d1);
}

static int32_t biquad_coeff_value(const aic3204_dac_biquad_t *bq,
                                  aic3204_biquad_coeff_t coeff)
{
    switch (coeff) {
        case AIC3204_BIQUAD_COEFF_N0: return bq->n0;
        case AIC3204_BIQUAD_COEFF_N1: return bq->n1;
        case AIC3204_BIQUAD_COEFF_N2: return bq->n2;
        case AIC3204_BIQUAD_COEFF_D1: return bq->d1;
        case AIC3204_BIQUAD_COEFF_D2: return bq->d2;
        default: return 0;
    }
}

static aic3204_status_t write_coeff24(aic3204_dac_coeff_buffer_t buffer,
                                      uint8_t coeff_index,
                                      int32_t value)
{
    aic3204_coeff_location_t loc;
    uint8_t packed[3];

    if (!aic3204_dac_coeff24_valid(value) ||
        !aic3204_dac_coeff_location(buffer, coeff_index, &loc)) {
        return AIC3204_ERR_ARG;
    }

    aic3204_dac_pack_coeff24(value, packed);
    return codec_write_bytes(loc.page, loc.reg, packed, sizeof packed);
}

static aic3204_status_t write_biquad_channel(aic3204_dac_coeff_buffer_t buffer,
                                             uint8_t channel,
                                             uint8_t biquad,
                                             const aic3204_dac_biquad_t *bq)
{
    if (!biquad_valid(bq)) {
        return AIC3204_ERR_ARG;
    }

    for (uint8_t c = 0u; c < 5u; ++c) {
        uint8_t coeff_index;
        if (!aic3204_dac_biquad_coeff_index(channel, biquad,
                                            (aic3204_biquad_coeff_t)c,
                                            &coeff_index)) {
            return AIC3204_ERR_ARG;
        }
        aic3204_status_t st =
            write_coeff24(buffer, coeff_index,
                          biquad_coeff_value(bq, (aic3204_biquad_coeff_t)c));
        if (st != AIC3204_OK) {
            return st;
        }
    }

    return AIC3204_OK;
}

static aic3204_status_t write_iir_channel(aic3204_dac_coeff_buffer_t buffer,
                                          uint8_t channel,
                                          const aic3204_dac_iir_t *iir)
{
    const int32_t values[3] = {iir->n0, iir->n1, iir->d1};

    if (!iir_valid(iir)) {
        return AIC3204_ERR_ARG;
    }

    for (uint8_t c = 0u; c < 3u; ++c) {
        uint8_t coeff_index;
        if (!aic3204_dac_iir_coeff_index(channel, c, &coeff_index)) {
            return AIC3204_ERR_ARG;
        }
        aic3204_status_t st =
            write_coeff24(buffer, coeff_index, values[c]);
        if (st != AIC3204_OK) {
            return st;
        }
    }
    return AIC3204_OK;
}

/* ═══ Public API ═════════════════════════════════════════════════════════ */

aic3204_status_t aic3204_init(const aic3204_config_t *config)
{
    if (config == NULL) {
        return AIC3204_ERR_ARG;
    }

    g_fifo_head = 0;
    g_fifo_tail = 0;
    g_fifo_underflows = 0;
    g_dma_active = 0;
    g_current_page = 0xFFu;
    g_i2c_module = config->i2c_module;
    g_i2s_module = config->i2s_module;
    g_i2c_addr_7 = (uint8_t)(config->i2c_addr_7bit & 0x7Fu);
    g_codec_nreset_pin = config->codec_nreset_pin;
    g_dac_prb_valid = false;
    g_dac_active_coeff_buffer = AIC3204_DAC_COEFF_BUFFER_A;
    g_dac_active_coeff_buffer_valid = false;
    g_dac_adaptive_filtering_enabled = false;
    g_dac_adaptive_filtering_valid = false;
    g_i2c_error_page = 0xFFu;
    g_i2c_error_reg = 0xFFu;
    g_i2c_error_hw_status = AM_HAL_STATUS_SUCCESS;

    /* Park the codec in reset, then pulse it. */
    codec_nreset_low();
    am_util_delay_ms(5);
    codec_reset_pulse();

    aic3204_status_t st = i2c_bringup(g_i2c_module, config->i2c_freq_hz);
    if (st != AIC3204_OK) {
        AIC3204_DBG("aic3204: i2c_bringup FAILED\n");
        return st;
    }

    /* Probe the configured address; a NAK'd page-select is tolerated during
     * the codec's cold-start window (retry up to AIC3204_PROBE_ATTEMPTS). */
    uint8_t probe = 0xFFu;
    st = AIC3204_ERR_I2C;
    for (uint32_t attempt = 0u; attempt < AIC3204_PROBE_ATTEMPTS; ++attempt) {
        g_current_page = 0xFFu;
        st = codec_read(0u, 0u, &probe);
        if (st == AIC3204_OK) {
            break;
        }
        am_util_delay_ms(2);
    }
    if (st != AIC3204_OK) {
        uint8_t ep = 0xFFu, er = 0xFFu;
        uint32_t eh = 0u;
        aic3204_last_i2c_error(&ep, &er, &eh);
        AIC3204_DBG("aic3204: no codec ACK at 0x%02x (p=%u r=%u hw=0x%x)\n",
                    (unsigned)g_i2c_addr_7, ep, er, (unsigned)eh);
        i2c_teardown();
        return st;
    }
    AIC3204_DBG("aic3204: codec ACK at 0x%02x\n", (unsigned)g_i2c_addr_7);

    /* Reset and select MCLK as CODEC_CLKIN. */
    st = run_seq("seq_a", k_init_seq_a, sizeof k_init_seq_a / sizeof k_init_seq_a[0]);
    if (st != AIC3204_OK) goto fail;
    am_util_delay_ms(10);

    st = run_seq("seq_b", k_init_seq_b, sizeof k_init_seq_b / sizeof k_init_seq_b[0]);
    if (st != AIC3204_OK) goto fail;

    am_util_delay_ms(AIC3204_SETTLE_MS);   /* reference power-up + analog settle */

    st = run_seq("seq_c", k_init_seq_c, sizeof k_init_seq_c / sizeof k_init_seq_c[0]);
    if (st != AIC3204_OK) goto fail;

    g_dac_prb = AIC3204_DAC_PRB_P11;
    g_dac_prb_valid = true;
    g_dac_active_coeff_buffer = AIC3204_DAC_COEFF_BUFFER_A;
    g_dac_active_coeff_buffer_valid = true;
    st = aic3204_dac_set_adaptive_filtering(true);
    if (st != AIC3204_OK) goto fail;

    /* HP soft-start (P1R20 = 0x25) ramps the output; start the I2S clocks
     * only after it completes so the codec does not see signal before the HP
     * amplifier is settled. */
    am_util_delay_ms(120);

    i2s_pins_config(config->mclk_out_pin);
    st = i2s_bringup(g_i2s_module);
    if (st != AIC3204_OK) goto fail;

    g_running = true;
    AIC3204_DBG("aic3204: I2S DMA running fifo=%u/%u underruns=%u\n",
                (unsigned)g_fifo_head, (unsigned)g_fifo_tail,
                (unsigned)g_fifo_underflows);
    return AIC3204_OK;

fail:
    /* Preserve the captured I2C error while releasing the IOM so the next
     * aic3204_init() can re-claim it. */
    i2c_teardown();
    return st;
}

aic3204_status_t aic3204_dac_set_processing_block(aic3204_dac_prb_t prb)
{
    aic3204_dac_prb_info_t info;

    if (!aic3204_dac_prb_info(prb, &info)) {
        return AIC3204_ERR_ARG;
    }

    /* The chosen block must fit the clock budget MDAC * DOSR / 32 = 8
     * resource cycles (SLAA557 §2.4.6); blocks above class 8 leave the DAC
     * engine under-provisioned. Skip the write when the codec already runs
     * the requested block. */
    if (info.resource_class > 8u) {
        return AIC3204_ERR_ARG;
    }
    if (g_dac_prb_valid && g_dac_prb == prb) {
        return AIC3204_OK;
    }

    aic3204_status_t st = codec_write(0u, 60u, (uint8_t)prb);
    if (st == AIC3204_OK) {
        g_dac_prb = prb;
        g_dac_prb_valid = true;
        g_dac_active_coeff_buffer_valid = false;
    }
    return st;
}

aic3204_status_t aic3204_dac_set_adaptive_filtering(bool enabled)
{
    if (g_dac_adaptive_filtering_valid &&
        g_dac_adaptive_filtering_enabled == enabled) {
        return AIC3204_OK;
    }

    aic3204_status_t st = codec_write(44u, 1u, enabled ? 0x04u : 0x00u);
    if (st == AIC3204_OK) {
        g_dac_adaptive_filtering_enabled = enabled;
        g_dac_adaptive_filtering_valid = true;
        if (!enabled) {
            g_dac_active_coeff_buffer_valid = false;
        }
    }
    return st;
}

aic3204_status_t
aic3204_dac_get_active_coeff_buffer(aic3204_dac_coeff_buffer_t *buffer)
{
    uint8_t v;

    if (buffer == NULL) {
        return AIC3204_ERR_ARG;
    }

    aic3204_status_t st = codec_read(44u, 1u, &v);
    if (st != AIC3204_OK) {
        return st;
    }

    *buffer = ((v & 0x02u) != 0u) ? AIC3204_DAC_COEFF_BUFFER_B
                                  : AIC3204_DAC_COEFF_BUFFER_A;
    g_dac_active_coeff_buffer = *buffer;
    g_dac_active_coeff_buffer_valid = true;
    return AIC3204_OK;
}

aic3204_status_t aic3204_dac_request_coeff_switch(void)
{
    return codec_write(44u, 1u, 0x05u);
}

aic3204_status_t
aic3204_dac_load_biquads(aic3204_dac_coeff_buffer_t buffer,
                         uint8_t channels,
                         uint8_t first_biquad,
                         const aic3204_dac_biquad_t *biquads,
                         uint8_t count)
{
    if (!channel_mask_valid(channels) ||
        count == 0u ||
        biquads == NULL ||
        first_biquad >= AIC3204_DAC_MAX_BIQUADS ||
        count > (AIC3204_DAC_MAX_BIQUADS - first_biquad)) {
        return AIC3204_ERR_ARG;
    }

    for (uint8_t i = 0u; i < count; ++i) {
        if (!biquad_valid(&biquads[i])) {
            return AIC3204_ERR_ARG;
        }
    }

    for (uint8_t i = 0u; i < count; ++i) {
        const uint8_t slot = (uint8_t)(first_biquad + i);
        if ((channels & AIC3204_DAC_CHANNEL_LEFT) != 0u) {
            aic3204_status_t st =
                write_biquad_channel(buffer, AIC3204_DAC_CHANNEL_LEFT,
                                     slot, &biquads[i]);
            if (st != AIC3204_OK) {
                return st;
            }
        }
        if ((channels & AIC3204_DAC_CHANNEL_RIGHT) != 0u) {
            aic3204_status_t st =
                write_biquad_channel(buffer, AIC3204_DAC_CHANNEL_RIGHT,
                                     slot, &biquads[i]);
            if (st != AIC3204_OK) {
                return st;
            }
        }
    }

    return AIC3204_OK;
}

aic3204_status_t
aic3204_dac_load_iir(aic3204_dac_coeff_buffer_t buffer,
                     uint8_t channels,
                     const aic3204_dac_iir_t *left,
                     const aic3204_dac_iir_t *right)
{
    if (!channel_mask_valid(channels)) {
        return AIC3204_ERR_ARG;
    }
    if ((channels & AIC3204_DAC_CHANNEL_LEFT) != 0u && !iir_valid(left)) {
        return AIC3204_ERR_ARG;
    }
    if ((channels & AIC3204_DAC_CHANNEL_RIGHT) != 0u && !iir_valid(right)) {
        return AIC3204_ERR_ARG;
    }

    if ((channels & AIC3204_DAC_CHANNEL_LEFT) != 0u) {
        aic3204_status_t st =
            write_iir_channel(buffer, AIC3204_DAC_CHANNEL_LEFT, left);
        if (st != AIC3204_OK) {
            return st;
        }
    }
    if ((channels & AIC3204_DAC_CHANNEL_RIGHT) != 0u) {
        aic3204_status_t st =
            write_iir_channel(buffer, AIC3204_DAC_CHANNEL_RIGHT, right);
        if (st != AIC3204_OK) {
            return st;
        }
    }

    return AIC3204_OK;
}

aic3204_status_t
aic3204_dac_apply_processing(const aic3204_dac_processing_config_t *config)
{
    aic3204_dac_prb_info_t info;
    aic3204_dac_coeff_buffer_t target = AIC3204_DAC_COEFF_BUFFER_A;

    if (config == NULL ||
        !channel_mask_valid(config->channels) ||
        !aic3204_dac_prb_info(config->prb, &info) ||
        (config->channels & (uint8_t)~info.channels) != 0u) {
        return AIC3204_ERR_ARG;
    }
    if (config->biquad_count > 0u) {
        if (config->first_biquad >= AIC3204_DAC_MAX_BIQUADS ||
            config->first_biquad >= info.biquad_count ||
            config->biquad_count >
                (uint8_t)(AIC3204_DAC_MAX_BIQUADS - config->first_biquad) ||
            config->biquad_count >
                (uint8_t)(info.biquad_count - config->first_biquad)) {
            return AIC3204_ERR_ARG;
        }
        if ((config->channels & AIC3204_DAC_CHANNEL_LEFT) != 0u &&
            config->left_biquads == NULL) {
            return AIC3204_ERR_ARG;
        }
        if ((config->channels & AIC3204_DAC_CHANNEL_RIGHT) != 0u &&
            config->right_biquads == NULL) {
            return AIC3204_ERR_ARG;
        }
    }
    uint8_t iir_channels = 0u;
    if (config->left_iir != NULL &&
        (config->channels & AIC3204_DAC_CHANNEL_LEFT) != 0u) {
        iir_channels |= AIC3204_DAC_CHANNEL_LEFT;
    }
    if (config->right_iir != NULL &&
        (config->channels & AIC3204_DAC_CHANNEL_RIGHT) != 0u) {
        iir_channels |= AIC3204_DAC_CHANNEL_RIGHT;
    }
    if (iir_channels != 0u && !info.has_first_order_iir) {
        return AIC3204_ERR_ARG;
    }

    aic3204_status_t st = aic3204_dac_set_processing_block(config->prb);
    if (st != AIC3204_OK) {
        return st;
    }

    if (config->switch_live) {
        st = aic3204_dac_set_adaptive_filtering(true);
        if (st != AIC3204_OK) {
            return st;
        }

        aic3204_dac_coeff_buffer_t active = g_dac_active_coeff_buffer;
        if (!g_dac_active_coeff_buffer_valid) {
            st = aic3204_dac_get_active_coeff_buffer(&active);
            if (st != AIC3204_OK) {
                return st;
            }
        }
        target = (active == AIC3204_DAC_COEFF_BUFFER_A)
            ? AIC3204_DAC_COEFF_BUFFER_B
            : AIC3204_DAC_COEFF_BUFFER_A;
    }

    if (config->biquad_count > 0u) {
        if ((config->channels & AIC3204_DAC_CHANNEL_LEFT) != 0u) {
            st = aic3204_dac_load_biquads(target,
                                          AIC3204_DAC_CHANNEL_LEFT,
                                          config->first_biquad,
                                          config->left_biquads,
                                          config->biquad_count);
            if (st != AIC3204_OK) {
                return st;
            }
        }
        if ((config->channels & AIC3204_DAC_CHANNEL_RIGHT) != 0u) {
            st = aic3204_dac_load_biquads(target,
                                          AIC3204_DAC_CHANNEL_RIGHT,
                                          config->first_biquad,
                                          config->right_biquads,
                                          config->biquad_count);
            if (st != AIC3204_OK) {
                return st;
            }
        }
    }

    if (iir_channels != 0u) {
        st = aic3204_dac_load_iir(target, iir_channels,
                                  config->left_iir, config->right_iir);
        if (st != AIC3204_OK) {
            return st;
        }
    }

    if (config->switch_live) {
        st = aic3204_dac_request_coeff_switch();
        if (st == AIC3204_OK) {
            g_dac_active_coeff_buffer = target;
            g_dac_active_coeff_buffer_valid = true;
        }
    }
    return st;
}

size_t aic3204_write(const int16_t *samples, size_t frames)
{
    if (samples == NULL || frames == 0u) {
        return 0u;
    }
    uint32_t head = g_fifo_head;
    const uint32_t used = head - g_fifo_tail;
    if (used >= FIFO_SIZE) {
        return 0u;
    }
    const uint32_t free = FIFO_SIZE - used;
    if (frames > free) {
        frames = free;
    }

    size_t pushed = 0;
    while (pushed < frames) {
        uint16_t l = (uint16_t)samples[2 * pushed + 0];
        uint16_t r = (uint16_t)samples[2 * pushed + 1];
        g_fifo[head & FIFO_MASK] = ((uint32_t)l << 16) | (uint32_t)r;

        /* Single-producer: the ISR only reads head, never writes it, so a
         * plain store is enough. */
        __DMB();
        g_fifo_head = head + 1u;
        head++;
        ++pushed;
    }
    return pushed;
}

void aic3204_set_hp_volume_db(int8_t db)
{
    if (db < -6) db = -6;
    if (db > 29) db = 29;
    /* P1R16/R17 encode -6..+29 dB in 1 dB steps, two's-complement style:
     * 0x00 = 0 dB, 0x01 = +1 dB, …, 0x1D = +29 dB,
     * 0x3F = -1 dB, …, 0x3A = -6 dB (mask is bits[5:0]). */
    uint8_t v = (uint8_t)(db & 0x3F);
    (void)codec_write(1, 16, v);
    (void)codec_write(1, 17, v);
}

aic3204_status_t aic3204_set_varispeed_percent(int8_t percent)
{
    if (percent < -16) {
        percent = -16;
    } else if (percent > 16) {
        percent = 16;
    }

    if (!g_running) {
        return AIC3204_OK;
    }

    /* BCLK = HFRC96 / divider; percent > 0 raises BCLK (faster + higher). */
    const double factor = 1.0 + (double)percent / 100.0;
    const double divider =
        (double)AIC3204_HFRC96_HZ / ((double)AIC3204_BCLK_NOMINAL_HZ * factor);
    i2s_set_nco_divider(divider);
    return AIC3204_OK;
}

aic3204_status_t aic3204_dac_set_digital_volume_half_db(int8_t half_db)
{
    if (half_db < -127 || half_db > 48) {
        return AIC3204_ERR_ARG;
    }

    const uint8_t v = (uint8_t)half_db;
    aic3204_status_t st = codec_write(0, 65, v);
    if (st != AIC3204_OK) {
        return st;
    }
    return codec_write(0, 66, v);
}

aic3204_status_t aic3204_dac_set_volume_half_db(int8_t half_db)
{
    return aic3204_dac_set_digital_volume_half_db(half_db);
}

aic3204_status_t aic3204_dac_set_muted(bool muted)
{
    return codec_write(0, 64, muted ? 0x0Cu : 0x00u);
}

aic3204_status_t aic3204_set_analog_passthrough(bool enable)
{
    if (enable) {
        /* 0 dB IN1→HP bypass attenuation (P1 R22/R23), then swap the HP
         * routing from the DAC reconstruction filter (D3) to the IN1 analog
         * bypass (D2). */
        aic3204_status_t st = codec_write(1, 22, 0x00);
        if (st != AIC3204_OK) {
            return st;
        }
        st = codec_write(1, 23, 0x00);
        if (st != AIC3204_OK) {
            return st;
        }
        st = codec_write(1, 12, 0x04);   /* IN1L → HPL (DAC_L unrouted) */
        if (st != AIC3204_OK) {
            return st;
        }
        return codec_write(1, 13, 0x04); /* IN1R → HPR (DAC_R unrouted) */
    }

    /* Restore the normal DAC → HP routing programmed at init. */
    aic3204_status_t st = codec_write(1, 12, 0x08);   /* DAC_L → HPL */
    if (st != AIC3204_OK) {
        return st;
    }
    return codec_write(1, 13, 0x08);                  /* DAC_R → HPR */
}

void aic3204_fifo_debug(uint32_t *head, uint32_t *tail)
{
    if (head != NULL) *head = g_fifo_head;
    if (tail != NULL) *tail = g_fifo_tail;
}

uint32_t aic3204_fifo_capacity_frames(void)
{
    return FIFO_SIZE;
}

uint32_t aic3204_underflow_count(void)
{
    return g_fifo_underflows;
}

void aic3204_shutdown(void)
{
    if (g_running) {
        /* Quiet the analog path while the clocks are still running so the
         * DAC soft-step mute can ramp and the HP amp powers down. */
        (void)codec_write(0, 64, 0x0C);   /* mute L+R DAC */
        am_util_delay_ms(10);
        (void)codec_write(1, 9, 0x00);    /* power down HPL + HPR drivers */
        am_util_delay_ms(10);

        /* Stop the I2S DMA and clocks. */
        if (g_i2s_handle != NULL) {
            NVIC_DisableIRQ(I2S0_IRQn);
            (void)am_hal_i2s_dma_transfer_complete(g_i2s_handle);
            (void)am_hal_i2s_disable(g_i2s_handle);
            (void)am_hal_i2s_power_control(g_i2s_handle,
                                           AM_HAL_SYSCTRL_NORMALSLEEP, false);
            (void)am_hal_i2s_deinitialize(g_i2s_handle);
            g_i2s_handle = NULL;
        }

        /* Release the IOM so a later aic3204_init() can re-claim it. */
        i2c_teardown();

        g_running = false;
    }

    /* Hold the codec in hardware reset = fully off. Also the safe boot-time
     * "park off" state before aic3204_init() has ever run. */
    codec_nreset_low();

    g_dac_prb_valid = false;
    g_dac_active_coeff_buffer = AIC3204_DAC_COEFF_BUFFER_A;
    g_dac_active_coeff_buffer_valid = false;
    g_dac_adaptive_filtering_enabled = false;
    g_dac_adaptive_filtering_valid = false;
}
