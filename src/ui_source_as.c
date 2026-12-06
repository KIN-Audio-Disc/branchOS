/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ui_source_as.c — 60 Hz native leafOS ticks, 30 Hz guest presentation.
 *
 * src/creative_runtime.c calls ui_source_tick() once per DISPLAY panel frame
 * (30 Hz). This source spends TWO native lk_tick() calls in each of those
 * invocations, so the core's logical clock runs at the 60 Hz the adopted guest
 * expects, and then hands the frame to the v4 creative guest
 * (src/creative_guest.c), which draws through 23 DOORS into that SAME core —
 * one core, one arena, one canvas, one renderer. Nothing here starts a second
 * renderer, a second frame buffer or a second copy of the core.
 *
 * THE ORDERING IS THE CONTRACT, and it is the reason this file spells it out
 * (E6, the cutover):
 *
 *     collect_events()
 *     lk_tick(core, events, n)          the core's own state lane is built here
 *     lk_tick(core, NULL, 0)            the second of the two 60 Hz ticks
 *     creative_guest_tick(guest, tick)  the guest draws; the bracket lives there
 *     c_quantize_to(LK_PACK_RGB565)     the one panel frame
 *     display_service_present()
 *
 * The guest runs AFTER lk_tick and NEVER inside or before it. lk_draw (the tail
 * of lk_tick) resets the dirty set and the text seams, and lk_tick closes the
 * frame with c_quantize_frame + lk_cost_fill; a guest that drew before or inside
 * the tick would have every dirty line and every recorded seam WIPED by that
 * reset, with no error raised anywhere — the pixels would be right and
 * lk_frame_hash / lk_frame_stats would report an empty tick. That is also why
 * the guest opens its own bracket with c_dirty_reset() and closes it with
 * c_quantize_frame() + lk_cost_fill() (src/creative_guest.c:471,489-490): a
 * guest's marks are not the tick's marks.
 *
 * The panel quantise at the end stays where it always was: the guest writes
 * cc.work, gyrfalcon's own RGB565 writer takes the canvas, and
 * display_service_present() does the present (KDP tap, mirror, round mask).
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
#include "creative_guest.h"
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

/* One arena, one core, one guest. All three are caller-owned buffers; the
 * guest's WAMR pool is defined beside its implementation, not here. */
static UI_SOURCE_AS_SRAM uint8_t g_as_leafos_arena[LK_CORE_ARENA_BYTES];
static UI_SOURCE_AS_SRAM creative_guest_t g_as_guest;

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
    /* The doors bind to THIS core: the guest has no canvas of its own and draws
     * by calling into g_core, which is why the init order is arena -> core ->
     * guest and never the other way round. */
    if (!creative_guest_init(&g_as_guest, g_core)) {
        printf("[ERROR] AS: pinned guest refused: %s\r\n", creative_guest_refusal(&g_as_guest));
        return false;
    }
    printf("[INFO] AS: arena %u B, core 60 Hz, guest %s present at 30 Hz, abi %u\r\n",
           (unsigned int)sizeof(g_as_leafos_arena),
           creative_guest_status_name(creative_guest_status(&g_as_guest)),
           (unsigned int)creative_guest_abi(&g_as_guest));
    return true;
}

void ui_source_tick(uint32_t frame_number) {
    lk_event events[LK_EV_MAX];
    int event_count;
    uint32_t tick;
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
    lk_tick(g_core, event_count > 0 ? events : NULL, event_count);
    lk_tick(g_core, NULL, 0);
    tick_end = ap510_as_timing_now_cycles();

    tick = lk_tick_index(g_core);
    /* AFTER the tick, deliberately: lk_draw resets the dirty set and the text
     * seams, so a guest that ran inside or before it would have its work wiped
     * with no error. creative_guest_tick() opens the bracket with
     * c_dirty_reset(), appends the shell's state_host lane, calls the guest's
     * present(), then closes the bracket with c_quantize_frame + lk_cost_fill. */
    guest_start = ap510_as_timing_now_cycles();
    status = creative_guest_tick(&g_as_guest, tick);
    guest_end = ap510_as_timing_now_cycles();
    if (status != CREATIVE_GUEST_OK && status != CREATIVE_GUEST_NOT_PRESENT) {
        printf("[ERROR] AS: guest refused tick %u (%s)\r\n", (unsigned int)tick,
               creative_guest_status_name(status));
    }
    /* Panel begin: the frame window starts here, before the quantise and the
     * present. It is an exclusive marker, not a second state machine. */
    POWER_PROBE_MARK(AP510_PWR_PANEL_FRAME, 0U, 0U, AP510_POWER_UNIT_NONE);

    /* The one panel frame: gyrfalcon's own RGB565 writer takes the core's
     * canvas, which the guest just drew into, and the existing display service
     * does the present (KDP tap, mirror, round mask). */
    panel_start = ap510_as_timing_now_cycles();
    uint16_t *panel = display_service_frame_target();
    if (panel != NULL) {
        c_quantize_to(&g_core->cc, LK_PACK_RGB565, (uint8_t *)panel,
                      (size_t)DISPLAY_WIDTH * DISPLAY_BYTES_PER_PIXEL, 0);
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

        g_first_frame_reported = true;
        printf("[INFO] AS: frame %u hash %016llx presented %u "
               "guest_us=%u quant_us=%u tick_us=%u total_us=%u "
               "budget_us=33300 clock_hz=%u cycles=%u\r\n",
               (unsigned int)tick, (unsigned long long)lk_frame_hash(g_core),
               (unsigned int)creative_guest_presented(&g_as_guest), (unsigned int)guest_us,
               (unsigned int)panel_us, (unsigned int)tick_us, (unsigned int)total_us,
               (unsigned int)ap510_as_timing_freq_hz(), (unsigned int)frame_cycles);
    }
}

struct lk_core *ui_source_as_core(void) {
    return g_core;
}
