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
#include "audio_player.h"
#include "audio_service.h"
#include "ble_host.h"
#include "cdc_protocol.h"
#include "cover_art.h"
#include "coverflow_ui.h"
#include "default_sketch.h"
#include "display_service.h"
#include "emmc_store.h"
#include "fs_storage.h"
#include "kdp_stream.h"
#include "kdp_uplink.h"
#include "kin_catalog.h"
#include "mixtape_sequencer.h"
#include "mixtape_store.h"
#include "player_state.h"
#include "segger_rtt.h"
#include "track_list.h"
#include "transition_engine.h"
#if defined(AP510_ENABLE_USB_MSC)
#include "usb_cdc.h"
#include "usb_msc.h"
#endif
#include "kin_input.h"
#include "library_manager.h"
#include "nsx_mem.h"
#include "panic_dump.h"
#include "task.h"
#include "timers.h"
#include "wasm_engine.h"

/* miniBLE host: standalone LE host — no Cordio/WSF/ns-ble headers or symbols
 * in this image (the legacy Cordio host is removed, P3). */
#include "ble_mini_host.h"
#include "miniBLE.h"

/*
 * Task topology (priority high → low):
 *
 *   6  audio_task       I2S DMA events → MP3 decode → codec write
 *   5  display_task     30 Hz frame tick, WASM/native rendering, KDP encode
 *   4  ble_task         Cordio dispatch + KDP BLE notify (decoupled from render)
 *   3  Tmr Svc          FreeRTOS timer service (kernel)
 *   2  usb_task         TinyUSB MSC + CDC polling
 *   1  library_task     storage bring-up + dirty medium scan
 *   0  IDLE
 */
#define AUDIO_TASK_STACK_WORDS 1024U
#define DISPLAY_TASK_STACK_WORDS 2048U
#define BLE_TASK_STACK_WORDS 2048U
#define USB_TASK_STACK_WORDS 1024U
/* FatFs needs real stack: f_mkfs walks a FAT32 allocation table, and a FIL
   carries a 512-byte sector buffer. 768 words was sized for an idle loop. */
#define LIBRARY_TASK_STACK_WORDS 4096U

#define UI_FRAME_PERIOD_MS (1000U / DISPLAY_TARGET_FPS)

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
static uint32_t g_frame_count;
static bool g_have_sketch;
static bool g_ble_ok;

/* Display task handle — used by the frame timer callback to wake it. */
static TaskHandle_t g_display_task_handle;

/* FreeRTOS software timer for 30 Hz frame tick.  Replaces the WSF timer
 * that previously lived on the ble_task, decoupling rendering from BLE. */
static TimerHandle_t g_frame_timer;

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

/* ── audio_task (priority 6) ────────────────────────────────────────────── */

/*
 * Drains I2S/PDM DMA events from the native mailbox and feeds the audio
 * player decode→write pipeline.  This is the only task that touches the
 * codec — single-writer by construction.
 *
 * Budget: 2.67 ms per I2S event (128 frames @ 48 kHz).  Decoding an MP3
 * frame takes < 1 ms on the M55; the F32→S16 conversion and volume ramp
 * are vectorised via CMSIS-DSP.
 */
static void audio_task(void *context) {
    native_mailbox_t *mailbox = context;
    native_event_t event;

    printf("[INFO] audio: task started (priority 6)\r\n");

    for (;;) {
        bool handled_event = false;
        while (native_mailbox_pop(mailbox, &event)) {
            handled_event = true;
            audio_service_process_native_event(&g_audio, &event);
        }

        /* Decode one buffer and push to the codec FIFO when the player is
         * active.  Called every loop iteration; audio_player_task() returns
         * immediately when stopped or paused. */
        audio_player_task();

        if (!handled_event) {
            vTaskDelay(pdMS_TO_TICKS(1U));
        }
    }
}

/* ── display_task (priority 5) ──────────────────────────────────────────── */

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
 * The demo scene is the no-sketch, no-track fallback: a cover-flow strip of
 * KIN_SCENE_DEMO_ITEMS tiles. It needs a real item count so the encoder
 * wraps through it (the KDP v2 uplink carries no count — the device owns the
 * list size, docs/KDP_V2.md §3.4). 9 tiles matches the kin_input test corpus
 * and gives a visible wrap-through instead of a frozen selection-0.
 */
#define KIN_SCENE_DEMO_ITEMS 9U

/*
 * Keep kin_input's item count in step with what the panel is actually
 * showing. Runs on the display task (the only writer of item_count); the BLE
 * task writes position/pressed and the display task derives selection, the
 * single-scalar cross-task pattern kin_input already uses. Idempotent — the
 * wrap of the current selection against the same count changes nothing, so
 * calling it every frame is free.
 */
static void sync_input_item_count(void) {
    const uint32_t count = track_list_count();
    if (count > 0U) {
        kin_input_set_item_count((count > KIN_INPUT_MAX_ITEM_COUNT) ? KIN_INPUT_MAX_ITEM_COUNT
                                                                    : (uint16_t)count);
    } else {
        kin_input_set_item_count(KIN_SCENE_DEMO_ITEMS);
    }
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
 * Render one frame.  Runs on the display_task, driven by g_frame_timer.
 */

#if defined(AP510_ENABLE_KDP)
/*
 * KDP v2 input channel (docs/KDP_V2.md §3.4/§3.5), emitted into the wire
 * frame being recorded.
 *
 * INPUT_DESC rides the first frame after connect - the client's virtual
 * controls are configured by this descriptor, not by a firmware constant.
 * INPUT_STATE rides every frame: it reports the device's true input state
 * (encoder position, pressed mask, last applied button seq) so the mirror
 * renders exactly what the panel shows and can ACK buttons it saw echoed.
 *
 * Both are extension ops: older decoders skip them via the u8 length byte,
 * and the frame CRC covers them like any other op. When no frame is being
 * recorded (no free arena, no stream) this is a no-op - the local render is
 * unaffected, exactly like the resource-streaming tick.
 */
static void emit_input_channel_ops(void) {
    kdp_encoder_t *stream = kdp_stream_encoder();
    uint8_t payload[5];

    if (stream == NULL) {
        return;
    }
    if (kdp_uplink_should_emit_desc()) {
        if (kdp_uplink_write_desc(payload, sizeof(payload)) == sizeof(payload)) {
            (void)kdp_encode_extension(stream, KDP_OP_INPUT_DESC, payload, sizeof(payload));
        }
    }
    if (kdp_uplink_write_state(payload, sizeof(payload)) == sizeof(payload)) {
        (void)kdp_encode_extension(stream, KDP_OP_INPUT_STATE, payload, sizeof(payload));
    }
}
#endif

/* RTT console clock hook (weak in segger_rtt.c): FreeRTOS tick is monotonic
 * milliseconds, so `status` reports real uptime. Overridden here for both
 * images (app_runtime.c compiles in the creative and BLE trees). */
uint32_t rtt_console_uptime_ms(void) {
    return (uint32_t)xTaskGetTickCount();
}

static void render_frame(void) {
#if defined(AP510_ENABLE_KDP)
    /* Frame-time heartbeat: prove the 30 Hz loop is alive + show KDP health.
     * Uses the FreeRTOS tick (monotonic, ms) — the ARM SysTick counts down
     * and wraps, so raw am_hal_systick_count() subtraction underflows. */
    static uint32_t s_last_render_log;
#endif
    wasm_engine_poll_debug_mailbox();
    display_service_begin_frame(0x10141CFFU);

    /*
     * The item count is device-owned (the KDP v2 uplink has no count field):
     * sync it to what this frame actually draws before any consumer reads
     * selection, so the encoder wraps against the real list instead of the
     * init default of 1 (the "encoder stops at 0" bug).
     */
    sync_input_item_count();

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
    } else if (track_list_count() > 0U) {
        /* The music-player UI: coverflow browse, now-playing, and the state
         * machine behind them. Drawn natively so the mirror shows the device's
         * own UI. */
        coverflow_ui_render(g_frame_count);
    } else {
        draw_kin_scene();
    }

#if defined(AP510_ENABLE_KDP)
    /* Input echo into the wire frame before it closes (INPUT_DESC on connect,
     * INPUT_STATE every frame). */
    emit_input_channel_ops();
#endif

    display_service_present();
    ++g_frame_count;

#if defined(AP510_ENABLE_KDP)
    /* Frame-time heartbeat, once per second: proves the 30 Hz loop is alive
     * and shows render cost. A render that eats the whole 33 ms budget shows
     * up here before it shows up as a stuck panel. Uses the FreeRTOS tick
     * (monotonic, ms) — the ARM SysTick counts down and wraps, so raw
     * am_hal_systick_count() subtraction underflows. */
    if (g_frame_count - s_last_render_log >= 30U) {
        /* RTT console: drain down-channel commands once per second alongside
         * the heartbeat (debug-only; see docs/DEBUG_TOOLING.md). */
        rtt_console_poll();
        const kdp_transport_t *kdp_transport = kdp_stream_transport();
        unsigned int ble_conn;
        unsigned int ble_drops;
        unsigned int ble_streak;
        unsigned int ble_resets;
        unsigned int ble_stale;
        s_last_render_log = g_frame_count;
        /* Both hosts implement the same ap510_ble_* recovery API now: the
         * (former Cordio statics) and src/ble_recovery.c via
         * ble_mini_host.c for miniBLE. The miniBLE image used to report
         * hardcoded zeros here. */
        ble_conn = (unsigned int)ap510_ble_connection_count();
        ble_drops = (unsigned int)ap510_ble_conn_drops();
        ble_streak = (unsigned int)ap510_ble_conn_drop_streak();
        ble_resets = (unsigned int)ap510_ble_controller_resets();
        ble_stale = (unsigned int)ap510_ble_conn_stale_resets();
        printf("[INFO] frame %u: tick %u ms, kdp drop %u / complete %u / overflow %u / cp-drop %u, "
               "ble conn %u / drop %u / streak %u / reset %u (stale %u)\r\n",
               (unsigned int)g_frame_count, (unsigned int)xTaskGetTickCount(),
               (unsigned int)(kdp_transport == NULL ? 0U : kdp_transport->frames_dropped),
               (unsigned int)(kdp_transport == NULL ? 0U : kdp_transport->frames_completed),
               (unsigned int)kdp_stream_frames_overflowed(),
               (unsigned int)kdp_stream_frames_dropped_for_checkpoint(), ble_conn, ble_drops,
               ble_streak, ble_resets, ble_stale);
    }
#endif
}

/*
 * FreeRTOS timer callback — fires at 30 Hz from the timer service task.
 * Wakes the display_task via task notification.
 */
static void frame_timer_callback(TimerHandle_t timer) {
    (void)timer;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    vTaskNotifyGiveFromISR(g_display_task_handle, &xHigherPriorityTaskWoken);
    portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
}

/*
 * Display task — owns the 30 Hz frame tick.  Decoupled from BLE so
 * rendering stalls cannot block KDP notifications or Cordio dispatch.
 *
 * The KDP stream is shared with ble_task: this task encodes frames
 * (kdp_stream_begin_frame → kdp_stream_end_frame) and ble_task drains
 * them from the notify path (kdp_stream_next_chunk).  Every shared-state
 * transition on both sides is serialised by the stream lock — a FreeRTOS
 * critical section on the target (see src/kdp_lock.c) — so the arena
 * double-buffer alone is NOT what makes the stream safe: the lock is what
 * keeps the transport fields (frame, offset, chunk_index, active,
 * frame_seq) and the arena in_flight flags consistent across the two
 * tasks.  Lock granularity is per operation; the encoder writes between
 * begin_frame and end_frame run unlocked because only this task touches
 * the recording arena.
 */
static void display_task(void *context) {
    (void)context;

    printf("[INFO] display: task started (priority 5, %u Hz)\r\n", (unsigned)DISPLAY_TARGET_FPS);

    for (;;) {
        /* Block until the frame timer wakes us (≤33 ms) or a DMA event arrives. */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(UI_FRAME_PERIOD_MS));
        render_frame();
    }
}

/* ── ble_task (priority 4) ──────────────────────────────────────────────── */

/*
 * BLE host dispatch + KDP drain.
 *
 * Rendering has moved to display_task.  This task only runs the BLE host
 * dispatcher (Cordio/WSF for AP510_BLE_HOST=cordio, miniBLE for
 * AP510_BLE_HOST=miniBLE) and services BLE events.  KDP notify callbacks
 * that drain the encoded frame run on this task; every transition into the
 * shared stream state is serialised with display_task by the KDP stream
 * lock (FreeRTOS critical section, src/kdp_lock.c), so the transport
 * never sees a half-updated frame or an arena reused while it is
 * mid-chunk.
 */
static void ble_task(void *context) {
    (void)context;

    kdp_stream_init(APP_INITIAL_ATT_MTU);

    /* miniBLE host: init + start advertising; the ADV_STARTED callback
     * prints the HIL marker. (The legacy Cordio host is removed, P3.) */
    g_ble_ok = (ble_mini_host_init() == 0);
    if (g_ble_ok) {
        printf("[INFO] BLE up; advertising as %s\r\n", BLE_MINI_HOST_NAME);
    } else {
        printf("[ERROR] BLE init failed; continuing without BLE\r\n");
    }

    for (;;) {
        if (g_ble_ok) {
            mini_ble_poll();
            /* P1 KDP drain: batched notify + back-pressure (ble_mini_kdp.c).
             * Runs after the radio poll so a CCCD subscribe or MTU exchange
             * processed above takes effect this same iteration. */
            ble_mini_host_poll();
            mini_ble_idle();
        }
        /*
         * One tick of slack. Timers have millisecond resolution and the
         * loop paces the dispatcher without adding meaningful latency.
         */
        vTaskDelay(1U);
    }
}

/* ── library_task (priority 1) ──────────────────────────────────────────── */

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
    } else {
        /* Panic-dump boot flush (docs/PANIC_DUMP_SPEC.md §3): a crash record
         * captured before a reset is parked in the Shared-SRAM page; drain it
         * to the reserved eMMC slot now that the card is up, then replay the
         * [PANIC] banner over RTT. Runs before the selftest — the flush is
         * itself a data-path round trip, and a failure here is retried by the
         * loop below. */
        panic_dump_flush();
        if (emmc_store_selftest() != EMMC_STORE_OK) {
            printf("[ERROR] eMMC enumerated but failed its data-path selftest\r\n");
        } else if (fs_storage_mount() != FS_STORAGE_OK) {
            printf("[ERROR] eMMC is healthy but the filesystem did not mount\r\n");
        } else if (fs_storage_selftest() != FS_STORAGE_OK) {
            printf("[ERROR] filesystem mounted but failed its file round trip\r\n");
        } else if (kin_catalog_open() != KIN_CATALOG_OK) {
            (void)kin_catalog_create();
        }
    }

    /* Load persisted mixtapes once the catalog is up (the sequencer resolves
     * entry track_ids through the catalog). A missing or corrupt mixtape
     * store is not fatal: playback just has no mixtapes to offer. */
    if (!mixtape_store_load()) {
        printf("[INFO] mixtape: no store yet (fresh device)\r\n");
    }

    /* Build the in-RAM track list the display task draws. Single-writer by
     * construction: this task is the only one that calls the builder. */
    (void)track_list_build_from_catalog();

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
        /* Panic-dump flush (spec §3 option (c)): soft-panic records (BLE
         * recovery re-arms) are parked with the pending flag and drain on
         * the next loop iteration; a failed boot flush retries here too
         * (rate-limited inside panic_dump_flush). No-op when nothing is
         * pending. */
        panic_dump_flush();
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
                /* Republish the track list so the coverflow reflects the new
                 * library; the display task notices the generation bump and
                 * re-syncs. */
                (void)track_list_build_from_catalog();
                cdc_protocol_notify_library_changed();
            }
        }
#endif
        vTaskDelay(pdMS_TO_TICKS(250U));
    }
}

/* ── usb_task (priority 2) ──────────────────────────────────────────────── */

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

/* ── Player audio ops ───────────────────────────────────────────────────── */

/*
 * The player state machine (src/player_state.c) talks to audio through a
 * vtable so it is host-testable without an audio stack. This is the firmware
 * wiring: the real audio_player control surface, the same one cdc_protocol
 * already drives. Decoding still runs exclusively on audio_task via
 * audio_player_task().
 */
static bool player_audio_load(const char *path) {
    return audio_player_load(path);
}

static bool player_audio_play(void) {
    return audio_player_play();
}

static void player_audio_stop(void) {
    audio_player_stop();
}

static void player_audio_pause(void) {
    audio_player_pause();
}

static void player_audio_resume(void) {
    audio_player_resume();
}

static uint32_t player_audio_position_ms(void) {
    return audio_player_position_ms();
}

static int32_t player_audio_state(void) {
    return (int32_t)audio_player_state();
}

/* ── Mixtape sequencer wiring ───────────────────────────────────────────── */

/*
 * Resolve a mixtape entry's track_id (fnv1a(path), the catalog record id)
 * to its catalog path. Scans the in-RAM track list, matching the catalog
 * record id; returns NULL when the track is not on the device (the sequencer
 * then treats the entry as an error / skips it).
 */
static const char *mixtape_resolve_path(uint32_t track_id) {
    for (uint32_t i = 0U; i < track_list_count(); i++) {
        const track_entry_t *entry = track_list_get(i);
        kin_catalog_record_t rec;
        if (entry == NULL) {
            continue;
        }
        if (!kin_catalog_get(entry->catalog_index, &rec)) {
            continue;
        }
        if (rec.id == track_id) {
            return entry->path;
        }
    }
    return NULL;
}

/* Effective duration for a track_id (used for side computation). */
static uint32_t mixtape_resolve_duration(uint32_t track_id) {
    for (uint32_t i = 0U; i < track_list_count(); i++) {
        const track_entry_t *entry = track_list_get(i);
        kin_catalog_record_t rec;
        if (entry == NULL) {
            continue;
        }
        if (!kin_catalog_get(entry->catalog_index, &rec)) {
            continue;
        }
        if (rec.id == track_id) {
            return entry->duration_ms;
        }
    }
    return 0U;
}

/*
 * The transition engine's audio ops for the device: load/seek/play/stop on
 * audio_player, plus a decode_pair hook. The player's decode path currently
 * supports one track at a time; a real crossfade double-decode is a Phase-3
 * audio_player extension. For now the ops drive single-track decode and the
 * transition engine falls back to seamless when decode_pair is absent.
 */
static bool mixtape_audio_load(const char *path) {
    return audio_player_load(path);
}

static bool mixtape_audio_seek(uint32_t position_ms) {
    return audio_player_seek(position_ms);
}

static bool mixtape_audio_play(void) {
    return audio_player_play();
}

static void mixtape_audio_stop(void) {
    audio_player_stop();
}

static bool mixtape_audio_playing(void) {
    return audio_player_state() == AUDIO_PLAYER_PLAYING;
}

static const transition_audio_ops_t g_mixtape_audio_ops = {
    .load = mixtape_audio_load,
    .seek = mixtape_audio_seek,
    .play = mixtape_audio_play,
    .stop = mixtape_audio_stop,
    .playing = mixtape_audio_playing,
    .write_silence = NULL, /* handled by audio_player_task during gap */
    .decode_pair = NULL,   /* single-track decode; crossfade is Phase 3 */
    .on_fade = NULL,
};

/*
 * player_state mixtape hooks: drive the sequencer one entry at a time.
 * The first call starts the mixtape (the player_state_play_mixtape entry
 * point); each later call (on EOF) advances to the next entry. Returns
 * false when playback cannot continue (mixtape finished / side boundary).
 */
static uint32_t s_mixtape_target_id;

static bool player_mixtape_next(void) {
    if (s_mixtape_target_id == 0U) {
        return false;
    }
    if (mixtape_sequencer_state() == MIXTAPE_SEQ_IDLE) {
        /* First call: start the mixtape. */
        if (mixtape_sequencer_start(s_mixtape_target_id) != 0) {
            return false;
        }
        return mixtape_sequencer_state() == MIXTAPE_SEQ_PLAYING;
    }
    /* Subsequent calls: the previous entry hit EOF. Pump once — the pump
     * observes the EOF and advances; it returns false only when halted. */
    const bool producing = mixtape_sequencer_pump(0U);
    if (producing) {
        return true;
    }
    return mixtape_sequencer_state() == MIXTAPE_SEQ_PLAYING;
}

static void player_mixtape_stop(void) {
    mixtape_sequencer_stop();
    s_mixtape_target_id = 0U;
}

/* Public entry: begin mixtape playback (called by the UI when a mixtape is
 * selected). Starts the sequencer on the next player_state tick. */
void app_runtime_play_mixtape(uint32_t mixtape_id) {
    s_mixtape_target_id = mixtape_id;
    (void)player_state_play_mixtape();
}

/* Public entry: stop mixtape playback. */
void app_runtime_stop_mixtape(void) {
    player_mixtape_stop();
}

static const player_audio_ops_t g_player_audio_ops = {
    .load = player_audio_load,
    .play = player_audio_play,
    .stop = player_audio_stop,
    .pause = player_audio_pause,
    .resume = player_audio_resume,
    .position_ms = player_audio_position_ms,
    .state = player_audio_state,
    .mixtape_next = player_mixtape_next,
    .mixtape_stop = player_mixtape_stop,
};

/* ── Startup ────────────────────────────────────────────────────────────── */

bool app_runtime_start(void) {
    kin_input_init();
    native_mailbox_init(&g_native_mailbox);
    library_manager_init(&g_library);
    audio_service_init(&g_audio);
    audio_player_init();
    track_list_init();
    player_state_init();
    player_state_set_audio_ops(&g_player_audio_ops);
    coverflow_ui_init();
    coverflow_ui_set_track_list(&g_track_list);
#if defined(AP510_ENABLE_AIC3204)
    audio_service_bind_aic3204(&g_audio, &g_codec_backend);
    audio_player_bind_codec(&g_codec_backend);
#endif

    /* Mixtape playback: the sequencer drives audio_player through the
     * transition engine's ops vtable; the store is bound to FatFs via the
     * device io backend (mixtape_store_load happens with the library scan).
     */
    mixtape_store_init(mixtape_store_fatfs_io(), mixtape_resolve_duration);
    {
        static const mixtape_seq_config_t seq_config = {
            .audio_ops = &g_mixtape_audio_ops,
            .config =
                {
                    .mode = TRANSITION_MODE_GAP,
                    .curve = TRANSITION_CURVE_EQUAL_POWER,
                    .gap_ms = 1500U,
                    .crossfade_ms = 3000U,
                },
            .path_fn = mixtape_resolve_path,
        };
        mixtape_sequencer_init(&seq_config);
    }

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

    printf("[INFO] graphics: %s, %ux%u @ %u Hz\r\n", display_service_renderer_name(),
           (unsigned int)DISPLAY_WIDTH, (unsigned int)DISPLAY_HEIGHT,
           (unsigned int)DISPLAY_TARGET_FPS);
    printf("[INFO] WASM hot reload ready (two %u KiB module slots)\r\n",
           (unsigned int)(WASM_MODULE_MAX_BYTES / 1024U));

    /* 30 Hz frame timer — FreeRTOS software timer, wakes display_task. */
    g_frame_timer =
        xTimerCreate("frame", pdMS_TO_TICKS(UI_FRAME_PERIOD_MS), pdTRUE, /* auto-reload */
                     NULL, frame_timer_callback);
    if (g_frame_timer == NULL) {
        printf("[ERROR] frame timer creation failed\r\n");
        return false;
    }

    if (xTaskCreate(audio_task, "audio", AUDIO_TASK_STACK_WORDS, &g_native_mailbox, 6U, NULL) !=
            pdPASS ||
        xTaskCreate(display_task, "display", DISPLAY_TASK_STACK_WORDS, NULL, 5U,
                    &g_display_task_handle) != pdPASS ||
        xTaskCreate(ble_task, "ble", BLE_TASK_STACK_WORDS, NULL, 4U, NULL) != pdPASS ||
        xTaskCreate(library_task, "library", LIBRARY_TASK_STACK_WORDS, NULL, 1U, NULL) != pdPASS
#if defined(AP510_ENABLE_USB_MSC)
        || xTaskCreate(usb_task, "usb", USB_TASK_STACK_WORDS, NULL, 2U, NULL) != pdPASS
#endif
    ) {
        printf("[ERROR] RTOS task creation failed\r\n");
        return false;
    }

    /* Start the frame timer after tasks exist (display_task must be handleable). */
    if (xTimerStart(g_frame_timer, 0) != pdPASS) {
        printf("[ERROR] frame timer start failed\r\n");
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
