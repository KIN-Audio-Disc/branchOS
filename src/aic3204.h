/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * AIC3204 codec driver — Apollo510D Lite (Apollo510L, Cortex-M55).
 *
 * Board wiring:
 *   BCLK  = GPIO10  (FNCSEL 12 → I2S0_CLK)
 *   WCLK  = GPIO12  (FNCSEL 12 → I2S0_WS)
 *   DOUT  = GPIO13  (FNCSEL 12 → I2S0_SDOUT)
 *   MCLK  = GPIO27  (FNCSEL 1  → I2S0_MCLK)
 *   nRESET, I2C module/addr, I2S module  → aic3204_config_t (runtime)
 *   I2C   = IOM module 0 (SCL=GPIO5, SDA=GPIO6) by default, 7-bit addr 0x18
 *
 * Apollo510L generates BCLK/WCLK/DOUT/MCLK; the codec is configured as an I2S
 * slave. The I2S bit clock comes from the HFRC96 NCO (HFRC96 / NCO-divider =
 * BCLK); nominal divider 64.0 → BCLK = 1.5 MHz → Fs = 1.5 MHz / 32 BCLK per
 * frame = 46.875 kHz. MCLKOUT = HFRC48 / 4 = 12 MHz feeds the codec's clock
 * tree (CODEC_CLKIN), which runs NDAC=1, MDAC=4, DOSR=64 → 46.875 kHz, so the
 * I2S WCLK and the codec DAC_FS agree.
 *
 * 16-bit stereo PCM, standard I2S framing, 32 BCLK per WCLK cycle
 * (16-bit slots, 2 channels per frame).
 *
 * The register sequence is the TLV320AIC3204 low-power playback setup ported
 * from FIRMWARE_0 (same chip); only the I2C/I2S transport layer changed —
 * am_hal_iom_blocking_transfer() for I2C and the am_hal_i2s_* DMA path
 * instead of CTimer bit-banging.
 */

#ifndef AIC3204_H
#define AIC3204_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if !defined(AP510_AIC3204_STATUS_T)
#define AP510_AIC3204_STATUS_T
typedef enum {
    AIC3204_OK = 0,
    AIC3204_ERR_I2C,
    AIC3204_ERR_ARG,
} aic3204_status_t;
#endif /* AP510_AIC3204_STATUS_T */

#define AIC3204_DAC_CHANNEL_LEFT 0x01u
#define AIC3204_DAC_CHANNEL_RIGHT 0x02u
#define AIC3204_DAC_CHANNEL_STEREO (AIC3204_DAC_CHANNEL_LEFT | AIC3204_DAC_CHANNEL_RIGHT)
#define AIC3204_DAC_MAX_BIQUADS 6u

typedef enum {
    AIC3204_DAC_PRB_P1 = 1,
    AIC3204_DAC_PRB_P2 = 2,
    AIC3204_DAC_PRB_P3 = 3,
    AIC3204_DAC_PRB_P4 = 4,
    AIC3204_DAC_PRB_P5 = 5,
    AIC3204_DAC_PRB_P6 = 6,
    AIC3204_DAC_PRB_P7 = 7,
    AIC3204_DAC_PRB_P8 = 8,
    AIC3204_DAC_PRB_P9 = 9,
    AIC3204_DAC_PRB_P10 = 10,
    AIC3204_DAC_PRB_P11 = 11,
    AIC3204_DAC_PRB_P12 = 12,
    AIC3204_DAC_PRB_P13 = 13,
    AIC3204_DAC_PRB_P14 = 14,
    AIC3204_DAC_PRB_P15 = 15,
    AIC3204_DAC_PRB_P16 = 16,
    AIC3204_DAC_PRB_P17 = 17,
    AIC3204_DAC_PRB_P18 = 18,
    AIC3204_DAC_PRB_P19 = 19,
    AIC3204_DAC_PRB_P20 = 20,
    AIC3204_DAC_PRB_P21 = 21,
    AIC3204_DAC_PRB_P22 = 22,
    AIC3204_DAC_PRB_P23 = 23,
    AIC3204_DAC_PRB_P24 = 24,
    AIC3204_DAC_PRB_P25 = 25,
} aic3204_dac_prb_t;

typedef enum {
    AIC3204_DAC_COEFF_BUFFER_A = 0,
    AIC3204_DAC_COEFF_BUFFER_B = 1,
} aic3204_dac_coeff_buffer_t;

typedef struct {
    char interpolation_filter; /* 'A', 'B', or 'C' */
    uint8_t channels;          /* AIC3204_DAC_CHANNEL_* mask */
    uint8_t biquad_count;
    uint8_t resource_class;
    bool has_first_order_iir;
    bool has_drc;
    bool has_3d;
    bool has_beep;
} aic3204_dac_prb_info_t;

/* Raw codec coefficient format: signed 24-bit two's-complement Q23 value.
 * Coefficients are the exact N0/N1/N2/D1/D2 terms from SLAA557; the codec's
 * biquad equation applies its documented factors/signs internally. */
typedef struct {
    int32_t n0;
    int32_t n1;
    int32_t n2;
    int32_t d1;
    int32_t d2;
} aic3204_dac_biquad_t;

typedef struct {
    int32_t n0;
    int32_t n1;
    int32_t d1;
} aic3204_dac_iir_t;

typedef struct {
    aic3204_dac_prb_t prb;
    uint8_t channels;
    uint8_t first_biquad;
    const aic3204_dac_biquad_t *left_biquads;
    const aic3204_dac_biquad_t *right_biquads;
    uint8_t biquad_count;
    const aic3204_dac_iir_t *left_iir;
    const aic3204_dac_iir_t *right_iir;
    bool switch_live;
} aic3204_dac_processing_config_t;

/*
 * Apollo510D board-level wiring for the AIC3204. Filled in by the caller
 * (app_runtime) with the EVB net-list values; the pin numbers are used to
 * program GPIO pinmux (nRESET output, I2S/MCLKOUT alternate functions).
 */
typedef struct {
    uint32_t i2c_module;       /* IOM module index for codec I2C */
    uint32_t i2c_addr_7bit;    /* codec 7-bit I2C address (0x18) */
    uint32_t i2c_freq_hz;      /* I2C clock frequency in Hz (e.g. 400000) */
    uint32_t codec_nreset_pin; /* GPIO driving codec nRESET (active low) */
    uint32_t i2s_module;       /* I2S module index (0) */
    uint32_t mclk_out_pin;     /* GPIO carrying MCLKOUT (GPIO27, FNCSEL 1) */
} aic3204_config_t;

/*
 * Returns the last codec I2C or IOM setup step that failed. `hw_status` is the
 * raw Ambiq HAL/IOM status value, so RTT can distinguish timeout, NAK,
 * arbitration, etc. Values are only meaningful after AIC3204_ERR_I2C.
 */
void aic3204_last_i2c_error(uint8_t *page, uint8_t *reg, uint32_t *hw_status);

bool aic3204_dac_prb_info(aic3204_dac_prb_t prb, aic3204_dac_prb_info_t *info);

/*
 * Brings the codec from cold to "playing silence":
 *   1. Pulses nRESET, configures the IOM @ `i2c_freq_hz`, MCLKOUT on
 *      `mclk_out_pin` (HFRC48/4 = 12 MHz).
 *   2. Programs PLL, dividers, audio interface (slave), DAC, headphone driver.
 *   3. Brings up the I2S module (master, NCO-clocked BCLK), starts the
 *      ping-pong DMA with silent buffers, and enables the I2S ISR. After this
 *      call the codec is clocked, the FIFO is empty, and the DMA plays
 *      digital silence.
 *
 * Idempotent in the sense that calling it twice will just re-run the sequence;
 * callers are not expected to do that.
 */
aic3204_status_t aic3204_init(const aic3204_config_t *config);

/*
 * Push `frames` interleaved (L,R,L,R,…) int16 samples into the playback FIFO.
 * Returns the number of frames actually queued (may be < `frames` if the FIFO
 * is full; non-blocking). Each frame is consumed by the I2S DMA as one
 * 32-BCLK WCLK cycle.
 */
size_t aic3204_write(const int16_t *interleaved_stereo, size_t frames);

/* Headphone driver gain in dB, clamped to the codec's [-6, +29] dB range
 * (P1R16/R17). Applied to both HPL and HPR. */
void aic3204_set_hp_volume_db(int8_t db);

/* Tape/DJ-style varispeed: changes the I2S NCO divider, so BCLK/WCLK (and
 * therefore playback speed and pitch) move together. `percent` is clamped to
 * [-16, +16]; 0 restores nominal (divider 64.0 → 46.875 kHz). */
aic3204_status_t aic3204_set_varispeed_percent(int8_t percent);

/* DAC digital volume in 0.5 dB steps, applied before the analog HP driver.
 * Valid codec range is [-63.5, +24.0] dB, encoded as half-dB steps
 * [-127, +48]. This is separate from aic3204_set_hp_volume_db(). */
aic3204_status_t aic3204_dac_set_digital_volume_half_db(int8_t half_db);
aic3204_status_t aic3204_dac_set_volume_half_db(int8_t half_db);

/* Live DAC soft mute via Page 0 Register 64. This mutes/unmutes both channels
 * without changing the HP driver power state. */
aic3204_status_t aic3204_dac_set_muted(bool muted);

/* Analog line-input passthrough. When enabled, routes IN1L→HPL and IN1R→HPR
 * directly at 0 dB (P1 R12/R13 = 0x04, R22/R23 = 0x00), fully bypassing the
 * DAC; when disabled, restores the DAC→HP routing (P1 R12/R13 = 0x08). The
 * board's input mux already feeds the external line pins to IN1. Codec must
 * already be initialised. */
aic3204_status_t aic3204_set_analog_passthrough(bool enable);

/* Selects PRB_P1..PRB_P25 via Page 0 Register 60. */
aic3204_status_t aic3204_dac_set_processing_block(aic3204_dac_prb_t prb);

/* Enables/disables DAC adaptive filtering via Page 44 Register 1 bit 2. */
aic3204_status_t aic3204_dac_set_adaptive_filtering(bool enabled);

/* Reads Page 44 Register 1 bit 1: which coefficient buffer the DAC engine is
 * currently using. In adaptive mode, write the opposite buffer and switch. */
aic3204_status_t aic3204_dac_get_active_coeff_buffer(aic3204_dac_coeff_buffer_t *buffer);

/* Requests a DAC coefficient buffer switch at the next sample frame
 * (Page 44 Register 1 bit 0). Adaptive filtering must already be enabled. */
aic3204_status_t aic3204_dac_request_coeff_switch(void);

/* Low-level raw coefficient loaders. These write the requested coefficient
 * buffer directly and do not switch buffers. `first_biquad` is 0..5. */
aic3204_status_t aic3204_dac_load_biquads(aic3204_dac_coeff_buffer_t buffer, uint8_t channels,
                                          uint8_t first_biquad, const aic3204_dac_biquad_t *biquads,
                                          uint8_t count);
aic3204_status_t aic3204_dac_load_iir(aic3204_dac_coeff_buffer_t buffer, uint8_t channels,
                                      const aic3204_dac_iir_t *left,
                                      const aic3204_dac_iir_t *right);

/* High-level helper for headphone-output EQ updates. For live updates, this
 * enables adaptive filtering, writes the inactive buffer, and switches at the
 * next sample frame. For startup/offline updates, set switch_live=false to
 * write Buffer A without switching. */
aic3204_status_t aic3204_dac_apply_processing(const aic3204_dac_processing_config_t *config);

/* Snapshot the playback FIFO counters (monotonic frame counts). `tail` is
 * advanced only by the I2S ISR, so a caller can watch it to confirm the ISR
 * (and therefore the I2S clocks) are actually running. Either pointer may be
 * NULL. */
void aic3204_fifo_debug(uint32_t *head, uint32_t *tail);
uint32_t aic3204_fifo_capacity_frames(void);

/* Count of times the I2S ISR needed a DMA buffer of frames but the playback
 * FIFO was empty. A rising value during playback means audible underrun. */
uint32_t aic3204_underflow_count(void);

/*
 * Turns the codec back off. If it is currently running this mutes the DAC,
 * powers down the HP drivers, stops the I2S DMA (and its IRQ), then holds the
 * codec in hardware reset (nRESET low) = lowest power.
 *
 * Safe to call before aic3204_init(): with the codec not yet running it just
 * drives nRESET low, which is the intended boot-time "park the codec off"
 * call. After a shutdown, aic3204_init() brings everything back up from cold.
 */
void aic3204_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* AIC3204_H */
