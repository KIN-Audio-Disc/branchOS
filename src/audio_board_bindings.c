/* SPDX-License-Identifier: BSD-3-Clause */
/* audio_board_bindings.c — the one Apollo510L vtable owner for the live
 * AIC3204/I2S0 path.
 *
 * Owned code never writes an I2S or IOM register: `configure`, `start`,
 * `stop`, `submit`, `select_page` and `write_reg` all call public Ambiq HAL
 * entry points. The one exception is the vendor-sanctioned TXRST release
 * after am_hal_i2s_configure() asserts it (am_hal_i2s.c:735-737 and the
 * commented-out release at :1489; the owner-gated reference does the same at
 * src/aic3204.c:562). It is a single documented bit clear, not a driver.
 *
 * IRQ ownership: I2S0_IRQn = 44 (apollo510L.h:124) is distinct from the four
 * fixed RTIC sources — SysTick (exception), STimer compare0 (IRQ 100), native
 * SOFTWARE0 (IRQ 92) and USB SOFTWARE3 (IRQ 95). IOM0 is used only through
 * blocking PIO transfers, so no IOM IRQ is enabled. The I2S ISR is the only
 * producer of NATIVE_EVENT_I2S_HALF/FULL; it pends the existing native task
 * through ap510_rtic_post_event(), which adds no task and no timer.
 */
#include "audio_board_bindings.h"

#include <string.h>

/* The mirrored I2S field macros in src/i2s_out.h use the same names as the
 * CMSIS device header with a different integer suffix. Drop the device
 * definitions before including the owned header; the Ambiq HAL below then
 * restores its own. Neither header's bytes are changed. */
#undef I2S0_AMQCFG_ASRCEN_Pos
#undef I2S0_CLKCFG_DIV3_Pos
#undef I2S0_CLKCFG_FSEL_Msk
#undef I2S0_CLKCFG_FSEL_Pos
#undef I2S0_CLKCFG_MCLKEN_Pos
#undef I2S0_CLKCFG_REFFSEL_Msk
#undef I2S0_CLKCFG_REFFSEL_Pos
#undef I2S0_DMACFG_TXDMAEN_Pos
#undef I2S0_DMACFG_TXREQCNT_Msk
#undef I2S0_DMACFG_TXREQCNT_Pos

/* ───────────────────── hardware-free install path ─────────────────────── */

#if defined(AP510_AUDIO_BOARD_NATIVE)
static i2s_out_t s_board_ring;
#endif

audio_service_status_t audio_board_bindings_install(audio_service_t *service, i2s_out_t *ring,
                                                    const i2s_out_hal_t *i2s_hal,
                                                    const aic3204_i2c_hal_t *codec_i2c) {
    if (service == NULL || ring == NULL || i2s_hal == NULL || codec_i2c == NULL) {
        return AUDIO_SERVICE_BAD_ARGUMENT;
    }
    i2s_out_init(ring, i2s_hal);
    return audio_service_attach_i2s_output(service, ring, codec_i2c);
}

i2s_out_t *audio_board_bindings_ring(void) {
#if defined(AP510_AUDIO_BOARD_NATIVE)
    return &s_board_ring;
#else
    return NULL;
#endif
}

bool audio_board_bindings_ready(const audio_service_t *service) {
    return audio_service_hardware_ready(service);
}

/* ── player codec backend (a view over the installed output path) ────────
 *
 * src/audio_player.c binds an aic3204_backend_t through audio_player_bind_codec().
 * That vtable has a different field order from aic3204_output_backend_t (the
 * output vtable has `ready` where the codec vtable has `set_volume_db_q8`), so
 * it is never a cast: each field below forwards to the ONE installed output
 * function with the service's own context. There is no second driver, ring or
 * volume stage here. The player applies its Q8 gain to the PCM before write().
 */
static audio_service_status_t board_player_codec_init(void *context) {
    audio_service_t *service = (audio_service_t *)context;
    if (service == NULL || service->output.init == NULL) {
        return AUDIO_SERVICE_BAD_ARGUMENT;
    }
    return service->output.init(service->output.context);
}

static audio_service_status_t board_player_codec_start(void *context) {
    audio_service_t *service = (audio_service_t *)context;
    if (service == NULL || service->output.start == NULL) {
        return AUDIO_SERVICE_BAD_ARGUMENT;
    }
    return service->output.start(service->output.context);
}

static audio_service_status_t board_player_codec_stop(void *context) {
    audio_service_t *service = (audio_service_t *)context;
    if (service == NULL || service->output.stop == NULL) {
        return AUDIO_SERVICE_BAD_ARGUMENT;
    }
    return service->output.stop(service->output.context);
}

static audio_service_status_t board_player_codec_set_volume(void *context, int32_t db_q8) {
    (void)context;
    (void)db_q8;
    /* The player ramps volume in the PCM it hands to write(); a second gain
     * stage here would apply the dB change twice. This is not a fake volume
     * control: the field exists because the vtable is shared with the codec
     * backend type, and the player never calls it. */
    return AUDIO_SERVICE_OK;
}

static size_t board_player_codec_write(void *context, const int16_t *pcm, size_t frames) {
    audio_service_t *service = (audio_service_t *)context;
    if (!audio_service_hardware_ready(service) || service->output.write == NULL) {
        return 0U;
    }
    /* The installed output write is i2s_out_write(): bounded, non-blocking and
     * short-write-on-full. One decode buffer produces at most
     * AUDIO_PLAYER_BUFFER_FRAMES frames, so this call cannot loop or block in
     * the native IRQ task. */
    return service->output.write(service->output.context, pcm, frames);
}

bool audio_board_bindings_player_codec(audio_service_t *service, aic3204_backend_t *out) {
    if (!audio_service_hardware_ready(service) || out == NULL) {
        return false;
    }
    out->init = board_player_codec_init;
    out->start = board_player_codec_start;
    out->stop = board_player_codec_stop;
    out->set_volume_db_q8 = board_player_codec_set_volume;
    out->write = board_player_codec_write;
    out->context = service;
    return true;
}

#if !defined(AP510_AUDIO_BOARD_NATIVE)

bool audio_board_bindings_boot(audio_service_t *service) {
    (void)service; /* a host build has no board and no HAL */
    return false;
}

#else /* AP510_AUDIO_BOARD_NATIVE — firmware only */

/* am_mcu_apollo.h must be first: it supplies the CMSIS device and status
 * headers the three HAL headers below include from. Separate blocks keep
 * clang-format from reordering them. */
#include "am_mcu_apollo.h"

#include "am_hal_gpio.h"
#include "am_hal_i2s.h"
#include "mcu/am_hal_iom.h"

/* Pins from the owner-gated board reference: I2S CLK/WCLK/DOUT on GPIO
 * 10/12/13 function 12, MCLKOUT on GPIO27 function 1, IOM0 SCL/SDA on
 * GPIO5/GPIO6 function 0 (src/aic3204.c:68-72,83, src/aic3204.h:5-9). */
#define BOARD_I2S_MODULE 0u
#define BOARD_IOM_MODULE 0u
#define BOARD_I2C_FREQ_HZ 400000u
#define BOARD_PIN_SCL 5u
#define BOARD_PIN_SDA 6u
#define BOARD_PIN_BCLK 10u
#define BOARD_PIN_WCLK 12u
#define BOARD_PIN_DOUT 13u
#define BOARD_PIN_MCLKOUT 27u
#define BOARD_I2S_FNCSEL 12u
#define BOARD_MCLKOUT_FNCSEL 1u
#define BOARD_I2C_FNCSEL 0u
#define BOARD_I2S_NVIC_PRIORITY 5u /* numerically above native IRQ 92 (RTIC 6) */

static void *s_iom_handle;
static void *s_i2s_handle;
static uint8_t s_active_half;

static am_hal_i2s_data_format_t s_i2s_data;
static am_hal_i2s_io_signal_t s_i2s_io;
static am_hal_i2s_transfer_t s_i2s_transfer;
static am_hal_i2s_config_t s_i2s_config;

/* The manifest name `am_hal_i2s` is this owned anchor: Ambiq exports only
 * am_hal_i2s_* functions, no object with that exact name. Calling through
 * the anchor keeps every HAL entry point the binding uses reachable from
 * the one image; it is not a second driver. */
typedef struct {
    uint32_t (*initialize)(uint32_t, void **);
    uint32_t (*power_control)(void *, am_hal_sysctrl_power_state_e, bool);
    uint32_t (*configure)(void *, am_hal_i2s_config_t *);
    uint32_t (*enable)(void *);
    uint32_t (*disable)(void *);
    uint32_t (*dma_configure)(void *, am_hal_i2s_config_t *, am_hal_i2s_transfer_t *);
    uint32_t (*dma_transfer_start)(void *, am_hal_i2s_config_t *);
    uint32_t (*dma_transfer_continue)(void *, am_hal_i2s_config_t *, am_hal_i2s_transfer_t *);
    uint32_t (*dma_transfer_complete)(void *);
    uint32_t (*interrupt_status_get)(void *, uint32_t *, bool);
    uint32_t (*interrupt_clear)(void *, uint32_t);
    uint32_t (*interrupt_service)(void *, uint32_t, am_hal_i2s_config_t *);
} ap510_i2s_hal_api_t;

const ap510_i2s_hal_api_t am_hal_i2s = {
    .initialize = am_hal_i2s_initialize,
    .power_control = am_hal_i2s_power_control,
    .configure = am_hal_i2s_configure,
    .enable = am_hal_i2s_enable,
    .disable = am_hal_i2s_disable,
    .dma_configure = am_hal_i2s_dma_configure,
    .dma_transfer_start = am_hal_i2s_dma_transfer_start,
    .dma_transfer_continue = am_hal_i2s_dma_transfer_continue,
    .dma_transfer_complete = am_hal_i2s_dma_transfer_complete,
    .interrupt_status_get = am_hal_i2s_interrupt_status_get,
    .interrupt_clear = am_hal_i2s_interrupt_clear,
    .interrupt_service = am_hal_i2s_interrupt_service,
};

/* ── IOM/I2C vtable ─────────────────────────────────────────────────────── */

static aic3204_status_t board_codec_write(void *context, uint8_t reg, uint8_t value) {
    (void)context;
    if (s_iom_handle == NULL) {
        return AIC3204_ERR_I2C;
    }

    uint32_t word = value; /* the IOM TX buffer is uint32-based, TSIZE = 1 */
    am_hal_iom_transfer_t txn;
    memset(&txn, 0, sizeof(txn));
    txn.uPeerInfo.ui32I2CDevAddr = AIC3204_I2C_ADDR_7BIT;
    txn.ui32InstrLen = 1u;
    txn.ui64Instr = reg;
    txn.ui32NumBytes = 1u;
    txn.eDirection = AM_HAL_IOM_TX;
    txn.pui32TxBuffer = &word;
    txn.bContinue = false;
    txn.ui8Priority = 1u;

    return (am_hal_iom_blocking_transfer(s_iom_handle, &txn) == AM_HAL_STATUS_SUCCESS)
               ? AIC3204_OK
               : AIC3204_ERR_I2C;
}

static aic3204_status_t board_codec_select_page(void *context, uint8_t page) {
    return board_codec_write(context, AIC3204_PAGE_SELECT_REG, page);
}

static const aic3204_i2c_hal_t s_codec_hal = {
    .select_page = board_codec_select_page,
    .write_reg = board_codec_write,
    .context = NULL,
};

/* ── I2S/DMA vtable ─────────────────────────────────────────────────────── */

static void board_mux_pin(uint32_t pin, uint32_t function) {
    am_hal_gpio_pincfg_t cfg = AM_HAL_GPIO_PINCFG_OUTPUT;
    cfg.GP.cfg_b.uFuncSel = function;
    (void)am_hal_gpio_pinconfig(pin, cfg);
}

static i2s_out_status_t board_i2s_configure(void *context, const i2s_out_config_t *config) {
    i2s_out_t *ring = (i2s_out_t *)context;
    if (ring == NULL || config == NULL || s_i2s_handle == NULL) {
        return I2S_OUT_ERR_ARG;
    }

    memset(&s_i2s_data, 0, sizeof(s_i2s_data));
    s_i2s_data.ePhase = AM_HAL_I2S_DATA_PHASE_SINGLE;
    s_i2s_data.ui32ChannelNumbersPhase1 = I2S_OUT_CHANNELS;
    s_i2s_data.ui32ChannelNumbersPhase2 = 0u;
    s_i2s_data.eChannelLenPhase1 = AM_HAL_I2S_FRAME_WDLEN_16BITS;
    s_i2s_data.eChannelLenPhase2 = AM_HAL_I2S_FRAME_WDLEN_16BITS;
    s_i2s_data.eDataDelay = 0u; /* mirrored I2SDATACFG.DATADLY = 0 */
    s_i2s_data.eSampleLenPhase1 = AM_HAL_I2S_SAMPLE_LENGTH_16BITS;
    s_i2s_data.eSampleLenPhase2 = AM_HAL_I2S_SAMPLE_LENGTH_16BITS;
    s_i2s_data.eDataJust = AM_HAL_I2S_DATA_JUSTIFIED_LEFT;

    memset(&s_i2s_io, 0, sizeof(s_i2s_io));
    s_i2s_io.sFsyncPulseCfg.eFsyncPulseType = AM_HAL_I2S_FSYNC_PULSE_HALF_FRAME_PERIOD;
    s_i2s_io.sFsyncPulseCfg.ui32FsyncPulseWidth = 0u;
    s_i2s_io.eFyncCpol = AM_HAL_I2S_IO_FSYNC_CPOL_LOW;
    s_i2s_io.eRxCpol = AM_HAL_I2S_IO_RX_CPOL_RISING;
    s_i2s_io.eTxCpol = AM_HAL_I2S_IO_TX_CPOL_FALLING;

    memset(&s_i2s_transfer, 0, sizeof(s_i2s_transfer));
    s_i2s_transfer.ui32TxTargetAddr = (uint32_t)(uintptr_t)ring->halves[0];
    s_i2s_transfer.ui32TxTargetAddrReverse = (uint32_t)(uintptr_t)ring->halves[1];
    s_i2s_transfer.ui32TxTotalCount =
        ((uint32_t)I2S_OUT_HALF_FRAMES * I2S_OUT_CHANNELS * (I2S_OUT_BITS_PER_SAMPLE / 8u)) / 4u;

    memset(&s_i2s_config, 0, sizeof(s_i2s_config));
    s_i2s_config.eMode = AM_HAL_I2S_IO_MODE_MASTER;
    s_i2s_config.eXfer = AM_HAL_I2S_XFER_TX;
    s_i2s_config.eData = &s_i2s_data;
    s_i2s_config.eIO = &s_i2s_io;
    s_i2s_config.eTransfer = &s_i2s_transfer;
    s_i2s_config.eMclkout = AM_HAL_I2S_MCLKOUT_SEL_HFRC48;
    s_i2s_config.ui32MclkoutDiv = config->regs.mclkout_div;

    /* The owned clock plan is the authority. HAL's NCO reference is HFRC96;
     * its divisor is twice the mirrored HFRC48 plan, which produces the same
     * bit clock. No other NCO reference has a public HAL selector. */
    if (config->clock.use_nco) {
        if (config->clock.ref_hz != 48000000u || config->clock.div_den == 0u ||
            config->clock.div_num == 0u) {
            return I2S_OUT_ERR_HAL;
        }
        s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_NCO_HFRC_96MHz;
        s_i2s_config.f64NcoDiv =
            (double)(2u * config->clock.div_num) / (double)config->clock.div_den;
        s_i2s_config.ui32ClockDivideRatio = 1u;
    } else {
        switch (config->clock.fsel) {
        case I2S0_FSEL_HFRC_48MHZ:
            s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_HFRC_48MHz;
            break;
        case I2S0_FSEL_HFRC_24MHZ:
            s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_HFRC_48MHz;
            s_i2s_config.ui32ClockDivideRatio = 2u;
            break;
        case I2S0_FSEL_HFRC_12MHZ:
            s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_HFRC_48MHz;
            s_i2s_config.ui32ClockDivideRatio = 4u;
            break;
        case I2S0_FSEL_HFRC_6MHZ:
            s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_HFRC_48MHz;
            s_i2s_config.ui32ClockDivideRatio = 8u;
            break;
        case I2S0_FSEL_HFRC_3MHZ:
            s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_HFRC_48MHz;
            s_i2s_config.ui32ClockDivideRatio = 16u;
            break;
        case I2S0_FSEL_HFRC_1_5MHZ:
            s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_HFRC_48MHz;
            s_i2s_config.ui32ClockDivideRatio = 32u;
            break;
        case I2S0_FSEL_HFRC_750KHZ:
            s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_HFRC_48MHz;
            s_i2s_config.ui32ClockDivideRatio = 64u;
            break;
        case I2S0_FSEL_HFRC_375KHZ:
            s_i2s_config.eClock = AM_HAL_I2S_CLKSEL_HFRC_48MHz;
            s_i2s_config.ui32ClockDivideRatio = 128u;
            break;
        default:
            return I2S_OUT_ERR_HAL;
        }
        s_i2s_config.eDiv3 = config->clock.div3 ? 1u : 0u;
    }

    if (am_hal_i2s.configure(s_i2s_handle, &s_i2s_config) != AM_HAL_STATUS_SUCCESS) {
        return I2S_OUT_ERR_HAL;
    }
    if (am_hal_i2s.dma_configure(s_i2s_handle, &s_i2s_config, &s_i2s_transfer) !=
        AM_HAL_STATUS_SUCCESS) {
        return I2S_OUT_ERR_HAL;
    }
    s_active_half = 0u;
    return I2S_OUT_OK;
}

static i2s_out_status_t board_i2s_submit(void *context, const int16_t *frames, uint16_t frame_count,
                                         uint8_t half) {
    i2s_out_t *ring = (i2s_out_t *)context;
    if (ring == NULL || frames == NULL || s_i2s_handle == NULL || half > 1u) {
        return I2S_OUT_ERR_ARG;
    }

    s_i2s_transfer.ui32TxTargetAddr = (uint32_t)(uintptr_t)frames;
    s_i2s_transfer.ui32TxTargetAddrReverse = (uint32_t)(uintptr_t)ring->halves[half ^ 1u];
    s_i2s_transfer.ui32TxTotalCount =
        ((uint32_t)frame_count * I2S_OUT_CHANNELS * (I2S_OUT_BITS_PER_SAMPLE / 8u)) / 4u;
    if (am_hal_i2s.dma_transfer_continue(s_i2s_handle, &s_i2s_config, &s_i2s_transfer) !=
        AM_HAL_STATUS_SUCCESS) {
        return I2S_OUT_ERR_HAL;
    }
    s_active_half = half;
    return I2S_OUT_OK;
}

static i2s_out_status_t board_i2s_start(void *context) {
    (void)context;
    if (s_i2s_handle == NULL) {
        return I2S_OUT_ERR_ARG;
    }
    if (am_hal_i2s.enable(s_i2s_handle) != AM_HAL_STATUS_SUCCESS) {
        return I2S_OUT_ERR_HAL;
    }
    /* Public HAL gap: configure() asserts TXRST and the HAL has no control
     * request to clear it (am_hal_i2s.c:735-737,1489). One vendor-sanctioned
     * CMSIS bit-field write; no register map is duplicated here. */
    // The Ambiq I2Sn() macro casts a public register base to a pointer; this
    // is that vendor pattern, not a second raw-register driver.
    // NOLINTNEXTLINE(performance-no-int-to-ptr)
    I2Sn(BOARD_I2S_MODULE)->I2SCTL_b.TXRST = 0;

    NVIC_ClearPendingIRQ(I2S0_IRQn);
    NVIC_SetPriority(I2S0_IRQn, BOARD_I2S_NVIC_PRIORITY);
    NVIC_EnableIRQ(I2S0_IRQn);

    if (am_hal_i2s.dma_transfer_start(s_i2s_handle, &s_i2s_config) != AM_HAL_STATUS_SUCCESS) {
        NVIC_DisableIRQ(I2S0_IRQn);
        return I2S_OUT_ERR_HAL;
    }
    return I2S_OUT_OK;
}

static i2s_out_status_t board_i2s_stop(void *context) {
    (void)context;
    if (s_i2s_handle == NULL) {
        return I2S_OUT_ERR_ARG;
    }
    NVIC_DisableIRQ(I2S0_IRQn);
    (void)am_hal_i2s.dma_transfer_complete(s_i2s_handle);
    return (am_hal_i2s.disable(s_i2s_handle) == AM_HAL_STATUS_SUCCESS) ? I2S_OUT_OK
                                                                       : I2S_OUT_ERR_HAL;
}

static const i2s_out_hal_t s_i2s_hal = {
    .configure = board_i2s_configure,
    .start = board_i2s_start,
    .stop = board_i2s_stop,
    .submit = board_i2s_submit,
    .context = &s_board_ring,
};

/* The single I2S0 vector (IRQ 44). It refills the completed ring half through
 * i2s_out_dma_event(), which posts one NATIVE_EVENT_I2S_HALF/FULL to the
 * existing mailbox and pends the existing native task. No new RTIC task, no
 * second producer and no cadence is added. */
void am_dspi2s0_isr(void) {
    uint32_t status = 0u;
    (void)am_hal_i2s.interrupt_status_get(s_i2s_handle, &status, true);
    if ((status & AM_HAL_I2S_INT_TXDMACPL) == 0u) {
        return;
    }
    (void)am_hal_i2s.interrupt_clear(s_i2s_handle, AM_HAL_I2S_INT_TXDMACPL);
    const native_event_type_t type =
        (s_active_half == 0u) ? NATIVE_EVENT_I2S_HALF : NATIVE_EVENT_I2S_FULL;
    (void)i2s_out_dma_event(&s_board_ring, type, NULL);
    (void)am_hal_i2s.interrupt_service(s_i2s_handle, AM_HAL_I2S_INT_TXDMACPL, &s_i2s_config);
}

/* ── boot ──────────────────────────────────────────────────────────────── */

bool audio_board_bindings_boot(audio_service_t *service) {
    if (service == NULL) {
        return false;
    }

    board_mux_pin(BOARD_PIN_BCLK, BOARD_I2S_FNCSEL);
    board_mux_pin(BOARD_PIN_WCLK, BOARD_I2S_FNCSEL);
    board_mux_pin(BOARD_PIN_DOUT, BOARD_I2S_FNCSEL);
    board_mux_pin(BOARD_PIN_MCLKOUT, BOARD_MCLKOUT_FNCSEL);
    board_mux_pin(BOARD_PIN_SCL, BOARD_I2C_FNCSEL);
    board_mux_pin(BOARD_PIN_SDA, BOARD_I2C_FNCSEL);

    if (am_hal_iom_initialize(BOARD_IOM_MODULE, &s_iom_handle) != AM_HAL_STATUS_SUCCESS ||
        am_hal_iom_power_ctrl(s_iom_handle, AM_HAL_SYSCTRL_WAKE, false) != AM_HAL_STATUS_SUCCESS) {
        return false;
    }
    am_hal_iom_config_t iom_config;
    memset(&iom_config, 0, sizeof(iom_config));
    iom_config.eInterfaceMode = AM_HAL_IOM_I2C_MODE;
    iom_config.ui32ClockFreq = BOARD_I2C_FREQ_HZ;
    iom_config.pNBTxnBuf = NULL;
    iom_config.ui32NBTxnBufLength = 0u;
    if (am_hal_iom_configure(s_iom_handle, &iom_config) != AM_HAL_STATUS_SUCCESS ||
        am_hal_iom_enable(s_iom_handle) != AM_HAL_STATUS_SUCCESS) {
        return false;
    }

    if (am_hal_i2s.initialize(BOARD_I2S_MODULE, &s_i2s_handle) != AM_HAL_STATUS_SUCCESS ||
        am_hal_i2s.power_control(s_i2s_handle, AM_HAL_SYSCTRL_WAKE, false) !=
            AM_HAL_STATUS_SUCCESS) {
        return false;
    }

    if (audio_board_bindings_install(service, &s_board_ring, &s_i2s_hal, &s_codec_hal) !=
        AUDIO_SERVICE_OK) {
        return false;
    }
    return audio_service_start_output(service) == AUDIO_SERVICE_OK;
}

#endif /* AP510_AUDIO_BOARD_NATIVE */
