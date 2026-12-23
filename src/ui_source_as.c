/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ui_source_as.c — 60 Hz CORE-WASM ticks, 30 Hz guest presentation: the
 * pure-WAMR host's UI source.
 *
 * src/creative_runtime.c calls ui_source_tick() once per DISPLAY panel frame
 * (30 Hz). This source spends TWO core wasm lk_wasm_tick calls in each of
 * those invocations, so the core's logical clock runs at the 60 Hz the
 * creative guest expects, and then hands the frame to the pinned creative
 * guest (src/creative_guest.c). The core and the guest are both WAMR instances
 * (creative_guest.c); there is no native C leafOS core linked into the image
 * and no native lk_core arena any more.
 *
 * THE ORDERING IS THE CONTRACT:
 *
 *     collect_events()
 *     creative_guest_event(...)          one lk_wasm_event per event
 *     creative_guest_core_tick()         lk_wasm_tick: state lane built here
 *     creative_guest_core_tick()         the second of the two 60 Hz ticks
 *     creative_guest_tick(guest, tick)   append state_host, guest present(),
 *                                        close the frame bracket natively
 *     creative_guest_panel_rgb565()      gyrfalcon c_quantize_to(RGB565)
 *     display_service_present()          KDP tap, mirror, round mask
 *
 * The guest runs AFTER the core tick and NEVER inside or before it, and the
 * shell's state_host lane is appended BEFORE the guest's present() so the
 * guest reads the same tick's facts. The panel quantise stays where it always
 * was: gyrfalcon's own RGB565 writer over the core's RGB888 work plane (the
 * guest's flushed frame), then display_service_present().
 */
#include "ui_source.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <leafos/leafos_core_events.h>

#include "as_timing.h"
#include "audio_player.h"
#include "creative_guest.h"
#include "device_seek_sink.h"
#include "display_service.h"
#include "kin_input.h"
#include "power_probe.h"
#include "ui_source_as.h"

#if defined(AP510_AS_UI_FIRMWARE)
#include "nsx_mem.h"
#define UI_SOURCE_AS_SRAM NSX_MEM_SRAM_BSS _Alignas(8)
#else
#define UI_SOURCE_AS_SRAM _Alignas(8)
#endif

/* The one host instance (core wasm + guest wasm + WAMR exec envs). */
static UI_SOURCE_AS_SRAM creative_guest_t g_as_guest;

static int32_t g_detents_drained;
static bool g_first_frame_reported;
/* The one device-host sink for leafOS's authored seek generation/target pair.
 * Observed on EVERY presentation (even a non-presented or hidden one) so a
 * hidden IND gate, a crossfade or a paused transport cannot swallow a jump. */
static device_seek_sink_t g_seek_sink;
static uint8_t g_motion_record[CREATIVE_STATE_ARENA_BYTES];

/* One host-tick observation of the core's motion lane. The guest's own nav
 * dispatch inside creative_guest_tick() may have issued lk_wasm_seek_set on
 * this presentation; the pinned core rebuilds its motion lane on that frame,
 * so reading it here sees the generation immediately. */
static void host_seek_presentation(void) {
    int32_t len;
    audio_player_info_t info;
    uint32_t duration_ms = 0U;

    len = creative_guest_motion_record(&g_as_guest, g_motion_record, sizeof(g_motion_record));
    if (len > 0 && device_seek_sink_observe(&g_seek_sink, g_motion_record, (size_t)len)) {
        if (audio_player_info(&info)) {
            duration_ms = info.duration_ms;
        }
        (void)device_seek_sink_dispatch(&g_seek_sink, duration_ms);
    }
}

static int16_t clamp_i16(int32_t value) {
    if (value > (int32_t)INT16_MAX) {
        return INT16_MAX;
    }
    if (value < (int32_t)INT16_MIN) {
        return INT16_MIN;
    }
    return (int16_t)value;
}

typedef struct {
    int32_t type;
    int32_t a;
    int32_t b;
    int32_t c;
} ui_event_t;

/* The same two native inputs the native source used, and no invented
 * power/cover facts: kin_input exposes a free-running detent position and a
 * press latch, nothing else. At most 16 events per tick (the core's LK_EV_MAX);
 * this device can produce at most two. */
static int collect_events(ui_event_t *events) {
    int count = 0;
    const int32_t position = kin_input_encoder_position();
    const int32_t delta = position - g_detents_drained;

    if (delta != 0) {
        g_detents_drained = position;
        if (count < 16) {
            events[count].type = LK_EV_ROTATE;
            events[count].a = clamp_i16(delta);
            events[count].b = 0;
            events[count].c = 0;
            ++count;
        }
    }
    if (kin_input_take_press_event() && count < 16) {
        events[count].type = LK_EV_TAP;
        events[count].a = 0;
        events[count].b = 0;
        events[count].c = 0;
        ++count;
    }
    return count;
}

bool ui_source_init(void) {
    kin_input_init();

    /* The doors answer for the instance this call owns: the core wasm and the
     * guest wasm are instantiated together, so the order is core -> guest. */
    if (!creative_guest_init(&g_as_guest)) {
        printf("[ERROR] AS: pure-WAMR host refused: %s\r\n", creative_guest_refusal(&g_as_guest));
        return false;
    }
    g_detents_drained = kin_input_encoder_position();
    printf("[INFO] AS: core-wasm %u B, guest-wasm %u B, guest %s present at 30 Hz, abi %u\r\n",
           (unsigned int)LEAFOS_CORE_WASM_BYTES, (unsigned int)LEAFOS_ADOPT_WASM_BYTES,
           creative_guest_status_name(creative_guest_status(&g_as_guest)),
           (unsigned int)creative_guest_abi(&g_as_guest));
    return true;
}

void ui_source_tick(uint32_t frame_number) {
    ui_event_t events[16];
    int event_count;
    int i;
    int32_t tick;
    creative_guest_status_t status;
    uint32_t tick_start;
    uint32_t tick_end;
    uint32_t guest_start;
    uint32_t guest_end;
    uint32_t panel_start;
    uint32_t panel_end;

    (void)frame_number;
    event_count = collect_events(events);

    /* Two logical 60 Hz core ticks per 30 Hz panel frame. Input is delivered
     * once: replaying the same press in the second tick would toggle twice. */
    tick_start = ap510_as_timing_now_cycles();
    for (i = 0; i < event_count; ++i) {
        if (creative_guest_event(&g_as_guest, events[i].type, events[i].a, events[i].b,
                                 events[i].c) != CREATIVE_GUEST_OK) {
            printf("[ERROR] AS: core refused event %d\r\n", i);
        }
    }
    for (i = 0; i < 2; ++i) {
        if (creative_guest_core_tick(&g_as_guest) != CREATIVE_GUEST_OK) {
            printf("[ERROR] AS: core tick refused\r\n");
            break;
        }
    }
    tick_end = ap510_as_timing_now_cycles();

    tick = creative_guest_tick_index(&g_as_guest);
    /* AFTER the tick, deliberately: the state_host lane is appended before the
     * guest's present(), and creative_guest_tick closes the frame bracket so
     * the hash and cost readbacks describe the frame the guest just drew. */
    guest_start = ap510_as_timing_now_cycles();
    status = creative_guest_tick(&g_as_guest, (uint32_t)tick);
    guest_end = ap510_as_timing_now_cycles();
    if (status != CREATIVE_GUEST_OK && status != CREATIVE_GUEST_NOT_PRESENT) {
        printf("[ERROR] AS: guest refused tick %d (%s)\r\n", (int)tick,
               creative_guest_status_name(status));
    }
    host_seek_presentation();
    /* Panel begin: the frame window starts here, before the quantise and the
     * present. It is an exclusive marker, not a second state machine. */
    POWER_PROBE_MARK(AP510_PWR_PANEL_FRAME, 0U, 0U, AP510_POWER_UNIT_NONE);

    /* The one panel frame: gyrfalcon's own RGB565 writer takes the core's work
     * plane, which the guest just drew into, and the existing display service
     * does the present (KDP tap, mirror, round mask). */
    panel_start = ap510_as_timing_now_cycles();
    uint16_t *panel = display_service_frame_target();
    if (panel != NULL) {
        if (!creative_guest_panel_rgb565(&g_as_guest, (uint8_t *)panel,
                                         (size_t)DISPLAY_WIDTH * DISPLAY_BYTES_PER_PIXEL) &&
            !g_first_frame_reported) {
            printf("[ERROR] AS: panel quantise refused\r\n");
        }
    }
    display_service_present();
    panel_end = ap510_as_timing_now_cycles();
    /* A slot where the guest did not present still swept and presented the
     * panel: that is PANEL_STATIC, not a frame-theft or a DAC state. */
    POWER_PROBE_MARK(status == CREATIVE_GUEST_NOT_PRESENT ? AP510_PWR_PANEL_STATIC
                                                          : AP510_PWR_PANEL_FRAME,
                     POWER_PROBE_DELTA(panel_start), 1U, AP510_POWER_UNIT_FRAMES);

    if (!g_first_frame_reported && status == CREATIVE_GUEST_OK) {
        const uint32_t panel_us = ap510_as_timing_elapsed_us(panel_start, panel_end);
        const uint32_t guest_us = ap510_as_timing_elapsed_us(guest_start, guest_end);
        const uint32_t tick_us = ap510_as_timing_elapsed_us(tick_start, tick_end);
        const uint32_t total_us = guest_us + panel_us + tick_us;
        const uint32_t frame_cycles = ap510_as_timing_elapsed_cycles(tick_start, tick_end) +
                                      ap510_as_timing_elapsed_cycles(guest_start, guest_end) +
                                      ap510_as_timing_elapsed_cycles(panel_start, panel_end);
        creative_guest_cost_t cost;

        g_first_frame_reported = true;
        (void)creative_guest_cost(&g_as_guest, &cost);
        printf("[INFO] AS: frame %d hash %016llx presented %u "
               "guest_us=%u quant_us=%u tick_us=%u total_us=%u "
               "budget_us=33300 clock_hz=%u cycles=%u "
               "dirty_lines=%d gfx_ops=%d touched_pixels=%d cycles_est=%d\r\n",
               (int)tick, (unsigned long long)creative_guest_frame_hash(&g_as_guest),
               (unsigned int)creative_guest_presented(&g_as_guest), (unsigned int)guest_us,
               (unsigned int)panel_us, (unsigned int)tick_us, (unsigned int)total_us,
               (unsigned int)ap510_as_timing_freq_hz(), (unsigned int)frame_cycles,
               (int)cost.dirty_lines, (int)cost.gfx_ops, (int)cost.touched_pixels,
               (int)cost.cycles_est);
    }
}

creative_guest_t *ui_source_as_guest(void) {
    return &g_as_guest;
}
