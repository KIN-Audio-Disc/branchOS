/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ui_source_as.c — 60 Hz native leafOS ticks, 30 Hz AS World/present frames.
 *
 * src/creative_runtime.c still calls ui_source_tick() once per DISPLAY panel
 * frame (30 Hz). This source spends TWO native lk_tick() calls in each of
 * those invocations, so the core's logical clock runs at the 60 Hz the AS
 * loop expects. The bridge is called once, on the even tick index reported by
 * the core, and the AS segment stream is replayed into that SAME core before
 * the panel is quantised. Nothing here starts a second renderer, a second
 * frame buffer or a second copy of the core.
 *
 * The arena and the WAMR pool are the ones already budgeted for the leafOS UI
 * source and the WAMR runtime; both live in Shared SRAM under the firmware
 * build. The legacy WASM sketch source and the native-leafos source remain
 * selectable by AP510_UI_SOURCE.
 */
#include "ui_source.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <leafos/leafos_core.h>

#include "as_timing.h"
#include "creative_as_bridge.h"
#include "display_service.h"
#include "kin_input.h"
#include "ui_source_as.h"

#if defined(AP510_AS_BRIDGE_FIRMWARE)
#include "nsx_mem.h"
#define CREATIVE_AS_SRAM NSX_MEM_SRAM_BSS _Alignas(8)
#else
#define CREATIVE_AS_SRAM _Alignas(8)
#endif

/* One arena, one core, one bridge. Both statics are caller-owned buffers; the
 * bridge's WAMR pool is defined beside its implementation, not here. */
static CREATIVE_AS_SRAM uint8_t g_as_leafos_arena[LK_CORE_ARENA_BYTES];
static CREATIVE_AS_SRAM creative_as_bridge_t g_as_bridge;

static lk_core *g_core;
static int32_t g_detents_drained;
static bool g_first_frame_reported;

static int16_t clamp_i16(int32_t value) {
    if (value > (int32_t)INT16_MAX) {
        return INT16_MAX;
    }
    if (value < (int32_t)INT16_MIN) {
        return INT16_MIN;
    }
    return (int16_t)value;
}

/* The same two native inputs the native-leafos source uses, and no invented
 * power/cover facts: kin_input exposes a free-running detent position and a
 * press latch, nothing else. */
static int collect_events(lk_event *events) {
    int count = 0;
    const int32_t position = kin_input_encoder_position();
    const int32_t delta = position - g_detents_drained;

    if (delta != 0) {
        g_detents_drained = position;
        if (count < LK_EV_MAX) {
            events[count].type = (uint16_t)LK_EV_ROTATE;
            events[count].a = clamp_i16(delta);
            events[count].b = 0;
            events[count].c = 0;
            ++count;
        }
    }
    if (kin_input_take_press_event() && count < LK_EV_MAX) {
        events[count].type = (uint16_t)LK_EV_TAP;
        events[count].a = 0;
        events[count].b = 0;
        events[count].c = 0;
        ++count;
    }
    return count;
}

bool ui_source_init(void) {
    kin_input_init();

    g_core = lk_init(g_as_leafos_arena, sizeof(g_as_leafos_arena), &LK_PROFILE_KIN_BASE);
    if (g_core == NULL) {
        printf("[ERROR] leafOS: lk_init refused a %u B arena\r\n",
               (unsigned int)sizeof(g_as_leafos_arena));
        return false;
    }
    g_detents_drained = kin_input_encoder_position();
    if (!creative_as_bridge_init(&g_as_bridge, g_core)) {
        printf("[ERROR] AS: pinned module could not be instantiated\r\n");
        return false;
    }
    printf("[INFO] AS: arena %u B, core 60 Hz, World/present 30 Hz\r\n",
           (unsigned int)sizeof(g_as_leafos_arena));
    return true;
}

void ui_source_tick(uint32_t frame_number) {
    lk_event events[LK_EV_MAX];
    int event_count;
    uint32_t tick;
    creative_as_status_t status;
    uint32_t draw_before;
    uint32_t op_before;
    uint32_t bridge_quant_before;
    uint32_t tick_start;
    uint32_t tick_end;
    uint32_t bridge_start;
    uint32_t bridge_end;
    uint32_t panel_start;
    uint32_t panel_end;

    (void)frame_number;
    event_count = collect_events(events);

    /* Two logical 60 Hz core ticks per 30 Hz panel frame. Input is delivered
     * once: replaying the same press in the second tick would toggle twice. */
    tick_start = ap510_as_timing_now_cycles();
    lk_tick(g_core, event_count > 0 ? events : NULL, event_count);
    lk_tick(g_core, NULL, 0);
    tick_end = ap510_as_timing_now_cycles();

    tick = lk_tick_index(g_core);
    /* The bridge counters are cumulative; snapshot them so this boot line
     * reports the presented panel frame, not the preceding odd logical tick. */
    draw_before = creative_as_bridge_draw_us(&g_as_bridge);
    op_before = creative_as_bridge_op_us(&g_as_bridge);
    bridge_quant_before = creative_as_bridge_quant_us(&g_as_bridge);
    bridge_start = ap510_as_timing_now_cycles();
    status = creative_as_bridge_tick(&g_as_bridge, g_core, tick);
    bridge_end = ap510_as_timing_now_cycles();
    if (status != CREATIVE_AS_OK && status != CREATIVE_AS_NOT_PRESENT) {
        printf("[ERROR] AS: bridge refused tick %u (%d)\r\n", (unsigned int)tick, (int)status);
    }

    /* The one panel frame: gyrfalcon's own RGB565 writer takes the core's
     * canvas, which the AS ops just replayed into, and the existing display
     * service does the present (KDP tap, mirror, round mask). */
    panel_start = ap510_as_timing_now_cycles();
    uint16_t *panel = display_service_frame_target();
    if (panel != NULL) {
        c_quantize_to(&g_core->cc, LK_PACK_RGB565, (uint8_t *)panel,
                      (size_t)DISPLAY_WIDTH * DISPLAY_BYTES_PER_PIXEL, 0);
    }
    display_service_present();
    panel_end = ap510_as_timing_now_cycles();

    if (!g_first_frame_reported && status == CREATIVE_AS_OK) {
        const uint32_t panel_us = ap510_as_timing_elapsed_us(panel_start, panel_end);
        const uint32_t bridge_quant_us =
            creative_as_bridge_quant_us(&g_as_bridge) - bridge_quant_before;
        const uint32_t draw_us = creative_as_bridge_draw_us(&g_as_bridge) - draw_before;
        const uint32_t op_us = creative_as_bridge_op_us(&g_as_bridge) - op_before;
        const uint32_t tick_us = ap510_as_timing_elapsed_us(tick_start, tick_end);
        const uint32_t quant_us = bridge_quant_us + panel_us;
        const uint32_t total_us = draw_us + op_us + quant_us + tick_us;
        const uint32_t frame_cycles = ap510_as_timing_elapsed_cycles(tick_start, tick_end) +
                                      ap510_as_timing_elapsed_cycles(bridge_start, bridge_end) +
                                      ap510_as_timing_elapsed_cycles(panel_start, panel_end);

        g_first_frame_reported = true;
        printf("[INFO] AS: frame %u hash %016llx ops %u presented %u "
               "draw_us=%u op_us=%u quant_us=%u tick_us=%u total_us=%u "
               "budget_us=33300 clock_hz=%u cycles=%u\r\n",
               (unsigned int)tick, (unsigned long long)lk_frame_hash(g_core),
               (unsigned int)creative_as_bridge_ops_len(&g_as_bridge),
               (unsigned int)creative_as_bridge_presented(&g_as_bridge), (unsigned int)draw_us,
               (unsigned int)op_us, (unsigned int)quant_us, (unsigned int)tick_us,
               (unsigned int)total_us, (unsigned int)ap510_as_timing_freq_hz(),
               (unsigned int)frame_cycles);
    }
}

struct lk_core *ui_source_as_core(void) {
    return g_core;
}
