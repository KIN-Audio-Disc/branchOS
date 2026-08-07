/* SPDX-License-Identifier: BSD-3-Clause */
#include "app_runtime.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#if defined(AP510_ENABLE_AIC3204)
#include "aic3204.h"
#include "audio_dsp.h"
#endif
#include "audio_service.h"
#include "ble_peripheral.h"
#include "cdc_protocol.h"
#include "default_sketch.h"
#include "display_service.h"
#include "emmc_store.h"
#include "fs_storage.h"
#include "kdp_stream.h"
#include "kin_catalog.h"
#if defined(AP510_ENABLE_USB_MSC)
#include "usb_cdc.h"
#include "usb_msc.h"
#endif
#include "kin_input.h"
#include "library_manager.h"
#include "nsx_mem.h"
#include "task.h"
#include "wasm_engine.h"

/* Cordio headers are not self-contained; wsf_types.h must come first. */
/* clang-format off */
#include "wsf_types.h"
#include "wsf_os.h"
#include "wsf_timer.h"
/* clang-format on */

#define NATIVE_TASK_STACK_WORDS 1024U
#define BLE_TASK_STACK_WORDS 2048U
/* FatFs needs real stack: f_mkfs walks a FAT32 allocation table, and a FIL
   carries a 512-byte sector buffer. 768 words was sized for an idle loop. */
#define LIBRARY_TASK_STACK_WORDS 4096U
#define USB_TASK_STACK_WORDS 1024U
#define UI_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)

/* WSF event id for the frame tick. Distinct from ble_peripheral's heartbeat. */
#define APP_FRAME_EVENT 0x51U

/* Start at the minimum ATT MTU; growing later is safe, assuming large is not. */
#define APP_INITIAL_ATT_MTU 23U

NSX_MEM_SRAM_BSS uint8_t ucHeap[configTOTAL_HEAP_SIZE];

/*
 * AIC3204 board-level wiring.
 *
 * Define AP510_ENABLE_AIC3204 in the build to wire the codec backend.
 * Without it, the firmware boots without the codec — display, BLE, WASM,
 * and storage all run normally.
 *
 * TODO(kin-hw): replace these with the actual EVB net-list values once the
 * board revision is pinned.
 */
#if defined(AP510_ENABLE_AIC3204)
#define BOARD_CODEC_I2C_MODULE 0u
#define BOARD_CODEC_NRESET_PIN 3u
#define BOARD_I2S_MODULE 0u
#define BOARD_MCLKOUT_PIN 27u
#endif

static native_mailbox_t g_native_mailbox;
static NSX_MEM_SRAM_BSS library_manager_t g_library;
static audio_service_t g_audio;
#if defined(AP510_ENABLE_AIC3204)
static audio_dsp_t g_dsp;
#endif
static wsfTimer_t g_frame_timer;
static uint32_t g_frame_count;
static bool g_have_sketch;
static bool g_ble_ok;

/* ── AIC3204 backend vtable ────────────────────────────────────────────── */

#if defined(AP510_ENABLE_AIC3204)
static audio_service_status_t codec_backend_init(void *context) {
    (void)context;
    aic3204_config_t config = {
        .i2c_module = BOARD_CODEC_I2C_MODULE,
        .i2c_addr_7bit = 0x18u,
        .i2c_freq_hz = 400000u,
        .codec_nreset_pin = BOARD_CODEC_NRESET_PIN,
        .i2s_module = BOARD_I2S_MODULE,
        .mclk_out_pin = BOARD_MCLKOUT_PIN,
    };
    aic3204_status_t st = aic3204_init(&config);
    if (st != AIC3204_OK) {
        return AUDIO_SERVICE_BACKEND_ERROR;
    }
    audio_dsp_init(&g_dsp);
    audio_dsp_build(&g_dsp, (float)AUDIO_SAMPLE_RATE_HZ);
    const aic3204_peq_plan_t *plan = audio_dsp_get_plan(&g_dsp);
    if (plan != NULL) {
        aic3204_dac_processing_config_t proc = {
            .prb = AIC3204_DAC_PRB_P11,
            .channels = AIC3204_DAC_CHANNEL_STEREO,
            .first_biquad = 0u,
            .left_biquads = plan->biquads,
            .right_biquads = plan->biquads,
            .biquad_count = AIC3204_DAC_MAX_BIQUADS,
            .switch_live = false,
        };
        (void)aic3204_dac_apply_processing(&proc);
    }
    return AUDIO_SERVICE_OK;
}

static audio_service_status_t codec_backend_start(void *context) {
    (void)context;
    return AUDIO_SERVICE_OK;
}

static audio_service_status_t codec_backend_stop(void *context) {
    (void)context;
    return AUDIO_SERVICE_OK;
}

static audio_service_status_t codec_backend_set_volume(void *context, int32_t db_q8) {
    (void)context;
    int8_t half_db = (int8_t)((db_q8 * 2) >> 8);
    aic3204_status_t st = aic3204_dac_set_digital_volume_half_db(half_db);
    return (st == AIC3204_OK) ? AUDIO_SERVICE_OK : AUDIO_SERVICE_BACKEND_ERROR;
}

static size_t codec_backend_write(void *context, const int16_t *pcm, size_t frames) {
    (void)context;
    return aic3204_write(pcm, frames);
}

static const aic3204_backend_t g_codec_backend = {
    .init = codec_backend_init,
    .start = codec_backend_start,
    .stop = codec_backend_stop,
    .set_volume_db_q8 = codec_backend_set_volume,
    .write = codec_backend_write,
    .context = NULL,
};
#endif /* AP510_ENABLE_AIC3204 */

static void native_service_task(void *context) {
    native_mailbox_t *mailbox = context;
    native_event_t event;

    for (;;) {
        bool handled_event = false;
        while (native_mailbox_pop(mailbox, &event)) {
            handled_event = true;
            /*
             * Native hand-off point for I2S DMA (AIC3204), PDM DMA, and USB
             * completions.  IRQ handlers only enqueue fixed-size records;
             * codec/DSP work runs here at high task priority.
             */
            audio_service_process_native_event(&g_audio, &event);
        }
        if (!handled_event) {
            vTaskDelay(pdMS_TO_TICKS(1U));
        }
    }
}

/* Positive modulo, so the strip wraps exactly the way kin_input's selection does. */
static int32_t wrap_index(int32_t value, uint16_t count) {
    const int32_t span = (count == 0U) ? 1 : (int32_t)count;
    int32_t wrapped = value % span;
    if (wrapped < 0) {
        wrapped += span;
    }
    return wrapped;
}

/*
 * Stable colour for an item, dimmed by how far it sits from the selection.
 *
 * Six entries is enough that no visible tile matches its neighbour, which is
 * all it takes to read the strip as moving. Dimming is integer sixteenths to
 * keep this off the FPU.
 */
static uint32_t tile_colour(int32_t item, int32_t distance) {
    static const uint32_t kPalette[6] = {0xF5F7FAFFU, 0x36D6FFFFU, 0xFF6B8AFFU,
                                         0xFFD166FFU, 0x7CE8B0FFU, 0xB79BFFFFU};
    static const uint32_t kDim[4] = {16U, 10U, 6U, 3U};
    const uint32_t rgba = kPalette[(uint32_t)item % 6U];
    const uint32_t scale = kDim[distance];
    const uint32_t r = (((rgba >> 24) & 0xFFU) * scale) / 16U;
    const uint32_t g = (((rgba >> 16) & 0xFFU) * scale) / 16U;
    const uint32_t b = (((rgba >> 8) & 0xFFU) * scale) / 16U;
    return (r << 24) | (g << 16) | (b << 8) | (rgba & 0xFFU);
}

/*
 * The KIN scene: a cover-flow strip and a ring position indicator, driven by
 * the encoder the client sends over kin_input.
 *
 * This is drawn by the device, not the client. The client only receives KDP
 * primitives and renders them, so what you see on the phone is genuinely the
 * device's UI - which is the whole point of the mirror, and makes the round
 * trip obvious: turn the ring, and the strip you see moved because the device
 * moved it.
 *
 * Deliberately built from rects and circles only. Those are the primitives that
 * rasterise both on the panel and on a client, so the two always agree.
 */
static void draw_kin_scene(void) {
    const uint16_t count = kin_input_item_count();
    const uint16_t selection = kin_input_selection();
    const bool pressed = kin_input_pressed();

    const int32_t centre_x = (int32_t)DISPLAY_WIDTH / 2;
    const int32_t strip_y = 96;
    const int32_t tile = 44;
    const int32_t gap = 12;

    /* Cover-flow strip: the selected tile is centred and larger, neighbours
     * fall away either side. Three each way is all that fits at 240 px. */
    for (int32_t offset = -3; offset <= 3; ++offset) {
        const int32_t distance = (offset < 0) ? -offset : offset;
        const int32_t size = tile - (distance * 8);
        if (size <= 0) {
            continue;
        }

        const int32_t x = centre_x + offset * (tile + gap) - size / 2;
        const int32_t y = strip_y - size / 2;

        /*
         * Colour comes from the item this slot is showing, not from the slot.
         * Keying it to the slot drew an identical strip at every selection: the
         * geometry was already right, but nothing about the picture depended on
         * the selection, so the cover flow sat frozen while the ring and the
         * progress bar moved. Now turning the ring slides colours through it.
         */
        const int32_t item = wrap_index((int32_t)selection + offset, count);
        display_service_fill_rect(x, y, size, size, tile_colour(item, distance));
    }

    /* Selection underline, fixed at the centre because the strip moves, not it. */
    display_service_fill_rect(centre_x - tile / 2, strip_y + tile, tile, 3, 0x36D6FFFFU);

    /*
     * Ring position. The dot orbits with the raw encoder position rather than
     * the selection, so it keeps turning smoothly through a wrap instead of
     * snapping back to the start.
     */
    const int32_t ring_y = 176;
    const int32_t ring_radius = 34;
    display_service_circle(centre_x, ring_y, ring_radius, 0x1B2027FFU);
    display_service_circle(centre_x, ring_y, ring_radius - 6, 0x10141CFFU);

    /*
     * Integer sine/cosine by quadrant lookup. A float sinf() here would pull in
     * libm and cost more than this whole scene; 16 positions round the ring is
     * finer than the display can show at r=28.
     */
    static const int32_t kSin16[16] = {0, 98,  181,  236,  256,  236,  181,  98,
                                       0, -98, -181, -236, -256, -236, -181, -98};
    const int32_t steps = 16;
    const int32_t position = kin_input_encoder_position();
    int32_t index = position % steps;
    if (index < 0) {
        index += steps;
    }
    const int32_t sin_q8 = kSin16[index];
    const int32_t cos_q8 = kSin16[(index + 4) % steps];
    const int32_t orbit = ring_radius - 3;
    const int32_t dot_x = centre_x + (cos_q8 * orbit) / 256;
    const int32_t dot_y = ring_y + (sin_q8 * orbit) / 256;

    display_service_circle(dot_x, dot_y, pressed ? 8 : 5, pressed ? 0xFFFFFFFFU : 0x36D6FFFFU);

    /* Progress bar: how far through the list the selection sits. */
    const int32_t bar_width = 160;
    const int32_t bar_x = centre_x - bar_width / 2;
    display_service_fill_rect(bar_x, 220, bar_width, 2, 0x2A313AFFU);
    if (count > 1U) {
        const int32_t filled = (bar_width * (int32_t)selection) / (int32_t)(count - 1U);
        display_service_fill_rect(bar_x, 220, filled, 2, 0x36D6FFFFU);
    }
}

/*
 * Render one frame.
 *
 * Runs on the BLE task from a WSF timer, so display_service's KDP recording
 * and the notify callback that drains it are on the same task and the stream
 * stays single-threaded.
 */
static void render_frame(void) {
    wasm_engine_poll_debug_mailbox();
    display_service_begin_frame(0x10141CFFU);

    if (g_have_sketch) {
        const wasm_engine_status_t status = wasm_engine_tick(UI_FRAME_PERIOD_MS);
        if (status != WASM_ENGINE_OK) {
            /*
             * Stop calling a module that traps, rather than repeating the same
             * failure 30 times a second. The fallback keeps the panel and the
             * mirror alive, which keeps "is the link up?" separable from "is my
             * sketch broken?".
             */
            printf("[ERROR] WASM draw failed: %s; using fallback\r\n", wasm_engine_last_error());
            g_have_sketch = false;
        }
    } else {
        draw_kin_scene();
    }

    display_service_present();
    ++g_frame_count;
}

static void frame_timer_handler(wsfEventMask_t event, wsfMsgHdr_t *message) {
    (void)event;
    if ((message == NULL) || (message->event != APP_FRAME_EVENT)) {
        return;
    }
    /*
     * Re-arm before rendering, not after. WsfTimerStartMs is relative to now,
     * so restarting afterwards made the real period 33 ms *plus* render time -
     * about 24 fps measured - and let render cost leak straight into the
     * cadence as jitter. Arming first makes the period max(33 ms, render), so
     * the schedule holds unless a frame genuinely overruns it.
     */
    WsfTimerStartMs(&g_frame_timer, UI_FRAME_PERIOD_MS);
    render_frame();
}

/*
 * Cordio dispatch plus the frame tick.
 *
 * BLE is initialised here rather than before vTaskStartScheduler() because
 * WsfTimerInit() anchors to the FreeRTOS tick, and the radio bring-up sleeps;
 * both want a running kernel. A BLE failure is reported and the task then
 * keeps ticking frames, so the display and sketch still work on a device whose
 * radio did not come up.
 */
static void ble_task(void *context) {
    (void)context;

    kdp_stream_init(APP_INITIAL_ATT_MTU);

    g_ble_ok = (ap510_ble_init() == AP510_BLE_OK);
    if (g_ble_ok) {
        printf("[INFO] BLE up; KDP mirror advertising\r\n");
    } else {
        printf("[ERROR] BLE init failed; continuing without the mirror\r\n");
    }

    memset(&g_frame_timer, 0, sizeof(g_frame_timer));
    g_frame_timer.handlerId = WsfOsSetNextHandler(frame_timer_handler);
    g_frame_timer.msg.event = APP_FRAME_EVENT;
    WsfTimerStartMs(&g_frame_timer, UI_FRAME_PERIOD_MS);

    for (;;) {
        if (g_ble_ok)
            ap510_ble_poll();
        /*
         * One tick of slack. WSF timers have millisecond resolution and the
         * frame period is 33 ms, so this paces the loop without adding
         * meaningful latency, and yields to the higher-priority native task.
         */
        vTaskDelay(1U);
    }
}

/*
 * Storage bring-up and, later, tag scanning.
 *
 * This runs here rather than in app_runtime_start() for two reasons. The first
 * is stack: f_mkfs() walks a FAT32 allocation table and needs far more than the
 * 4 KB main stack available before the scheduler starts - overflowing it
 * corrupted memory that only faulted much later, once tasks were running, which
 * is about the least debuggable failure available.
 *
 * The second is behaviour. Formatting a blank 7.8 GB card is not instant, and
 * doing it before vTaskStartScheduler() would hold the display and the radio
 * down for the duration. Here the UI and BLE come up immediately and storage
 * arrives when it is ready.
 */
static void library_task(void *context) {
    (void)context;

    /*
     * Not fatal. A device whose card did not enumerate still runs its UI and
     * its link, which keeps "the card is not talking" separable from "the
     * firmware is broken" - the same reasoning the BLE failure path uses.
     */
    if (emmc_store_init() != EMMC_STORE_OK) {
        printf("[ERROR] eMMC unavailable; continuing without storage\r\n");
    } else if (emmc_store_selftest() != EMMC_STORE_OK) {
        printf("[ERROR] eMMC enumerated but failed its data-path selftest\r\n");
    } else if (fs_storage_mount() != FS_STORAGE_OK) {
        printf("[ERROR] eMMC is healthy but the filesystem did not mount\r\n");
    } else if (fs_storage_selftest() != FS_STORAGE_OK) {
        printf("[ERROR] filesystem mounted but failed its file round trip\r\n");
    } else if (kin_catalog_open() != KIN_CATALOG_OK) {
        (void)kin_catalog_create();
    }

#if defined(AP510_ENABLE_USB_MSC)
    /*
     * USB comes up after the filesystem so the drive is never offered to a host
     * before the medium behind it is known good.
     */
    (void)usb_msc_init();
    usb_cdc_init();
    cdc_protocol_init();
#endif

    for (;;) {
#if defined(AP510_ENABLE_USB_MSC)
        if (usb_msc_medium_dirty() && !usb_msc_host_owns_medium()) {
            usb_msc_clear_dirty();
            if (fs_storage_mount() == FS_STORAGE_OK) {
                printf("[INFO] fs: remounted after host writes; scanning\r\n");
                /* On-device ID3 scan: reads every MP3 in /MUSIC/ and rebuilds
                 * the catalog. The desktop sync tool is no longer required —
                 * dragging MP3s onto the MSC volume and unplugging is the
                 * complete workflow. Libraries up to several hundred tracks
                 * complete within a few seconds on the library task stack. */
                const uint32_t found = kin_catalog_scan();
                printf("[INFO] catalog: %u track(s)\r\n", (unsigned int)found);
                cdc_protocol_notify_library_changed();
            }
        }
#endif
        vTaskDelay(pdMS_TO_TICKS(250U));
    }
}

#if defined(AP510_ENABLE_USB_MSC)
/*
 * TinyUSB is built with CFG_TUSB_OS = OPT_OS_NONE, so nothing services the
 * stack unless someone calls tud_task(). It gets its own task because mass
 * storage transfers should not wait behind the 33 ms UI frame tick, and because
 * a host enumerating is latency-sensitive in a way rendering is not.
 */
static void usb_task(void *context) {
    (void)context;
    for (;;) {
        usb_msc_task();
        usb_cdc_task();
        vTaskDelay(1U);
    }
}
#endif

bool app_runtime_start(void) {
    kin_input_init();
    native_mailbox_init(&g_native_mailbox);
    library_manager_init(&g_library);
    audio_service_init(&g_audio);
#if defined(AP510_ENABLE_AIC3204)
    audio_service_bind_aic3204(&g_audio, &g_codec_backend);
#endif

    /* Storage is brought up on the library task; see the comment there. */

    if (!display_service_init()) {
        printf("[ERROR] display/GPU initialization failed\r\n");
        return false;
    }

    /*
     * A missing or broken sketch is not fatal: the fallback frame still drives
     * the panel and the KDP mirror, so the device is debuggable either way.
     */
    /*
     * The KIN scene is the product UI and is drawn natively. WAMR still comes
     * up so a sketch can be hot-reloaded over the debug mailbox and take over
     * rendering, but nothing is auto-loaded - otherwise the demo sketch would
     * mask the real interface on every boot.
     *
     * Native or WASM makes no difference to the mirror: both go through
     * display_service, so both are recorded into KDP identically.
     */
    if (!wasm_engine_init()) {
        printf("[WARN] WAMR init failed: %s; sketches unavailable\r\n", wasm_engine_last_error());
    }
    g_have_sketch = false;

    printf("[INFO] graphics: %s, %ux%u @ %u Hz\r\n",
           display_service_gpu_enabled() ? "NemaGFX" : "software", (unsigned int)DISPLAY_WIDTH,
           (unsigned int)DISPLAY_HEIGHT, (unsigned int)DISPLAY_TARGET_FPS);
    printf("[INFO] WASM hot reload ready (two %u KiB module slots)\r\n",
           (unsigned int)(WASM_MODULE_MAX_BYTES / 1024U));

    if (xTaskCreate(native_service_task, "native", NATIVE_TASK_STACK_WORDS, &g_native_mailbox, 6U,
                    NULL) != pdPASS ||
        xTaskCreate(ble_task, "ble", BLE_TASK_STACK_WORDS, NULL, 4U, NULL) != pdPASS ||
        xTaskCreate(library_task, "library", LIBRARY_TASK_STACK_WORDS, NULL, 1U, NULL) != pdPASS
#if defined(AP510_ENABLE_USB_MSC)
        || xTaskCreate(usb_task, "usb", USB_TASK_STACK_WORDS, NULL, 5U, NULL) != pdPASS
#endif
    ) {
        printf("[ERROR] RTOS task creation failed\r\n");
        return false;
    }

    printf("[INFO] application runtime starting\r\n");
    vTaskStartScheduler();
    return false;
}

native_mailbox_t *app_runtime_native_mailbox(void) {
    return &g_native_mailbox;
}

uint32_t app_runtime_frame_count(void) {
    return g_frame_count;
}

void vApplicationMallocFailedHook(void) {
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name) {
    (void)task;
    printf("[FATAL] stack overflow: %s\r\n", name == NULL ? "<unknown>" : name);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}
