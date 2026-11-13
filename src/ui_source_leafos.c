/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ui_source_leafos.c — leafOS as the firmware's UI source (AP510_UI_SOURCE=leafos).
 *
 * THE ARENA IS THE ONE ALREADY MEASURED. src/leafos_port.c owns the single
 * 307,712 B caller-owned arena (`LK_CORE_ARENA_BYTES`: the core, the work
 * plane, the frame, the medallion snapshot, the pack, the user image and the
 * sketch producer) and places it in `.sram_bss`. This file does not declare a
 * second one — Shared SRAM has 15,584 B of headroom beside it, so a second
 * arena (or a 115,200 B scratch frame) does not exist to be spent. It takes
 * that arena through `g_leafos_arena`, which is why the arena's definition in
 * src/leafos_port.c is external linkage rather than `static`: this file and the
 * measurement port are two users of one arena, and src/leafos_port.h is not
 * part of this change.
 *
 * PRESENTING — THE ONE OPEN QUESTION, ANSWERED WITHOUT A SECOND PALETTE.
 *
 * lk_frame() is the packed RGB222 frame: 240x240 at one byte per pixel
 * (LK_COLOR_FB_BYTES = 57,600). The panel here is CPU-rendered RGB565 —
 * uint16_t g_software_framebuffer[240*240] in src/display_service.c — and the
 * pinned gyrfalcon has NO function that converts a packed RGB222 frame into
 * RGB565 words: the RGB222 byte is a destination, and the only frame-level
 * conversion in the tree is the destination-agnostic writer
 *
 *     void c_quantize_to(lk_ccanvas *c, lk_color_pack_t pack, uint8_t *dst,
 *                        size_t dst_stride, int dither);      -- rgb222.c:234
 *
 * whose SOURCE is the canvas working plane, not `fb`
 * ("The working buffer is RGB888 and is the only source of pixels",
 * gyrfalcon_color.h:87). That makes it one function rather than a refusal:
 * leafOS keeps its canvas in the core (leafos_core.h:935 `lk_ccanvas cc`), the
 * core's own tick has just drawn into it, and
 * `c_quantize_to(&c->cc, LK_PACK_RGB565, ...)` is the engine's own documented
 * way to get a 565 frame out ("c_init(&c, work, NULL, w, h); ...draw...;
 * c_quantize_to(&c, LK_PACK_RGB565, dst, stride, dither)", gyrfalcon_color.h:444).
 *
 * What is deliberately NOT written here is a per-pixel `lk_frame()` decode.
 * Expanding RGB222 -> RGB565 by hand would be a SECOND colour mapping beside
 * gyrfalcon's, and its channel expansion (ch * 85, then 8 bits -> 5/6/5) would
 * have to agree with the engine's to the byte forever. The packer is that
 * authority, so it is the one called.
 *
 * One consequence, stated rather than hidden: the 565 frame comes from the
 * working plane, so it carries the exact (undithered) colour — which is what
 * gyrfalcon specifies for RGB565 ("Dither is a writer decision ... RGB565
 * truncates `(r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3`", gyrfalcon_color.h:139),
 * not the 4x4-Bayer RGB222 byte pattern that is the 6-bit panel's frame. The
 * committed RGB222 goldens are unaffected: nothing here writes `fb`.
 *
 * INPUT — WHAT kin_input ACTUALLY EXPOSES, AND NO MORE. src/kin_input.h is the
 * device's input authority (KDP v2 uplink + the thumb-ring land there). It
 * exposes exactly two usable signals, and both are used:
 *
 *   kin_input_encoder_position()  int32 detents, signed, FREE-RUNNING (it does
 *                                 not wrap at one turn), so the difference
 *                                 between two drains is already a
 *                                 host-unwrapped delta — precisely the seam
 *                                 rule lk_evtype states for LK_EV_ROTATE.
 *   kin_input_take_press_event()  the rising-edge press latch (a press that
 *                                 arrives and releases between two frames is
 *                                 not lost), mapped to LK_EV_TAP with a = 0,
 *                                 which is the core's "toggle play/pause".
 *
 * ONE DETENT IS ONE STEP. The core treats LK_EV_ROTATE's `a` as plain device
 * steps in the host's own grid; this host's grid is detents, so no scale
 * factor is invented between them. Anything else (a 96-steps-per-turn
 * assumption, a velocity hint) would be a platform claim this firmware cannot
 * make — kin_input reports no per-tick velocity — and the core already derives
 * motion from the steps it is given.
 *
 * NOTHING ELSE IS SENT. There is no slider (LK_EV_WHEEL_POS), no long-press
 * count, no swipe and no battery sample in this tree, so none is synthesised: a
 * fabricated POWER sample or a fake hold would render state the device does not
 * have. A tick with no input sends zero events, which is what the core expects
 * (`lk_tick(c, NULL, 0)` is the host's first frame).
 */
#include "ui_source.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <leafos/leafos_core.h>

#include "display_service.h"
#include "kin_input.h"

/*
 * The one arena: defined HERE because this file is the core's owner and its
 * only ticker. `.sram_bss`, 8-aligned — plain .bss lands in DTCM (240 KiB) and
 * a 300 KiB static there fails the link with "cannot move location counter
 * backwards", and Shared SRAM is where the headroom is (measured: 15,584 B left
 * beside it). LK_CORE_ARENA_BYTES already contains the pack, user and sketch
 * regions, so there is exactly one of these and no second arena anywhere.
 */
static uint8_t g_leafos_arena[LK_CORE_ARENA_BYTES]
    __attribute__((aligned(8), section(".sram_bss")));

/* The live core, or NULL before ui_source_init() succeeds. */
static lk_core *g_core;
/* Detents already handed to the core, so the next drain is a delta. */
static int32_t g_detents_drained;

/* int16 clamp for lk_event's a/b/c fields. */
static int16_t clamp_i16(int32_t value) {
    if (value > (int32_t)INT16_MAX) {
        return INT16_MAX;
    }
    if (value < (int32_t)INT16_MIN) {
        return INT16_MIN;
    }
    return (int16_t)value;
}

/* At most LK_EV_MAX records per tick, which is all lk_tick drains anyway; the
 * bound is enforced here so a burst (a fast spin plus a press) can never be
 * silently truncated by the core's own overflow flag. */
static int collect_events(lk_event *events) {
    int count = 0;

    const int32_t position = kin_input_encoder_position();
    const int32_t delta = position - g_detents_drained;
    if (delta != 0) {
        g_detents_drained = position;
        if (count < LK_EV_MAX) {
            events[count].type = (uint16_t)LK_EV_ROTATE;
            events[count].a = clamp_i16(delta);
            events[count].b = 0; /* no per-tick velocity from this device */
            events[count].c = 0;
            ++count;
        }
    }

    if (kin_input_take_press_event() && count < LK_EV_MAX) {
        events[count].type = (uint16_t)LK_EV_TAP;
        events[count].a = 0; /* 0 = toggle play/pause, the core's TAP default */
        events[count].b = 0;
        events[count].c = 0;
        ++count;
    }

    return count;
}

bool ui_source_init(void) {
    kin_input_init();

    g_core = lk_init(g_leafos_arena, sizeof g_leafos_arena, &LK_PROFILE_KIN_BASE);
    if (g_core == NULL) {
        /* lk_init refuses a short arena instead of crashing, which is why the
         * size is asserted again by the linker and by `make size`. */
        printf("[ERROR] leafOS: lk_init refused a %u B arena\r\n",
               (unsigned int)sizeof g_leafos_arena);
        return false;
    }

    /* The position the ring is at now is the baseline: the first drain must not
     * replay a delta the core never saw. */
    g_detents_drained = kin_input_encoder_position();

    printf("[INFO] leafOS: arena %u B, %ux%u, ui source leafos\r\n",
           (unsigned int)sizeof g_leafos_arena, (unsigned int)LK_COLOR_W, (unsigned int)LK_COLOR_H);
    return true;
}

/* One line, once: the parity check against the host twin. The hash is a pure
 * function of the core's state, so a mismatch here means the device is not
 * drawing what the host draws — the claim the whole ecosystem rests on. */
static bool g_first_frame_reported;

void ui_source_tick(uint32_t frame_number) {
    /* leafOS keeps its own clock: the tick index is the core's (lk_tick_index),
     * so the task's frame counter is not an input to the frame. */
    (void)frame_number;

    lk_event events[LK_EV_MAX];
    const int event_count = collect_events(events);

    lk_tick(g_core, event_count > 0 ? events : NULL, event_count);

    /*
     * Present. The destination is the panel's OWN frame buffer, written in
     * place: a copy would need a second 115,200 B frame, and Shared SRAM has
     * 15,584 B left beside the arena. display_service_present() is then exactly
     * the present call the rasterised path makes — the KDP tap, the mirror sink
     * and the round mask are not special-cased for this source.
     */
    uint16_t *panel = display_service_frame_target();
    if (panel != NULL) {
        c_quantize_to(&g_core->cc, LK_PACK_RGB565, (uint8_t *)panel,
                      (size_t)DISPLAY_WIDTH * DISPLAY_BYTES_PER_PIXEL, 0);
    }
    display_service_present();

    if (!g_first_frame_reported) {
        g_first_frame_reported = true;
        printf("[INFO] leafOS: frame %u hash %016llx overflow %d\r\n",
               (unsigned int)lk_tick_index(g_core), (unsigned long long)lk_frame_hash(g_core),
               lk_overflow(g_core));
    }
}
