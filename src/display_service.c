/* SPDX-License-Identifier: BSD-3-Clause */
#include "display_service.h"

#include <string.h>

#if defined(AP510_ENABLE_NEMAGFX)
#include "am_mcu_apollo.h"
#include "nema_cmdlist.h"
#include "nema_graphics.h"
#include "nema_hal.h"
#endif
#include "kdp_stream.h"
#include "nsx_mem.h"

/*
 * KDP tap.
 *
 * Every primitive is recorded to the wire stream as well as rasterised, so the
 * panel and any wireless mirror are driven by the same draw calls. Recording is
 * best-effort by design: if the stream is not connected, or the frame overflows
 * its arena, the local render is unaffected. Mirroring must never be able to
 * break the device's own display.
 *
 * Colours are converted with rgba_to_rgb565() rather than the protocol header's
 * helper so there is exactly one conversion in the system and the mirror cannot
 * disagree with the panel.
 */

typedef struct {
    uint16_t *pixels;
    display_mirror_sink_t mirror_sink;
    void *mirror_context;
    uint32_t frame_number;
    bool gpu_enabled;
#if defined(AP510_ENABLE_NEMAGFX)
    nema_buffer_t buffer;
    nema_cmdlist_t command_list;
#endif
} display_state_t;

static display_state_t g_display;
volatile uintptr_t g_display_framebuffer_address;
volatile uint32_t g_display_frame_number;
#if !defined(AP510_ENABLE_NEMAGFX)
static NSX_MEM_SRAM_BSS uint16_t g_software_framebuffer[DISPLAY_WIDTH * DISPLAY_HEIGHT];
#endif

static uint16_t rgba_to_rgb565(uint32_t rgba) {
    const uint16_t red = (uint16_t)((rgba >> 27U) & 0x1FU);
    const uint16_t green = (uint16_t)((rgba >> 18U) & 0x3FU);
    const uint16_t blue = (uint16_t)((rgba >> 11U) & 0x1FU);
    return (uint16_t)((red << 11U) | (green << 5U) | blue);
}

bool display_service_init(void) {
    memset(&g_display, 0, sizeof(g_display));

#if defined(AP510_ENABLE_NEMAGFX)
    if (am_hal_pwrctrl_periph_enable(AM_HAL_PWRCTRL_PERIPH_GFX) != AM_HAL_STATUS_SUCCESS) {
        return false;
    }
    am_hal_interrupt_master_enable();
    if (nema_init() != 0) {
        return false;
    }

    const int framebuffer_size = (int)(DISPLAY_WIDTH * DISPLAY_HEIGHT * DISPLAY_BYTES_PER_PIXEL);
    g_display.buffer = nema_buffer_create_pool(NEMA_MEM_POOL_FB, framebuffer_size);
    if (g_display.buffer.base_virt == NULL) {
        return false;
    }
    g_display.pixels = (uint16_t *)nema_buffer_map(&g_display.buffer);
    g_display.command_list = nema_cl_create();
    nema_cl_bind(&g_display.command_list);
    g_display.gpu_enabled = true;
#else
    g_display.pixels = g_software_framebuffer;
#endif
    g_display_framebuffer_address = (uintptr_t)g_display.pixels;
    return true;
}

void display_service_begin_frame(uint32_t rgba) {
    (void)kdp_stream_begin_frame(rgba_to_rgb565(rgba));

#if defined(AP510_ENABLE_NEMAGFX)
    if (g_display.gpu_enabled) {
        nema_cl_rewind(&g_display.command_list);
        nema_cl_bind(&g_display.command_list);
        nema_bind_dst_tex(g_display.buffer.base_phys, (int)DISPLAY_WIDTH, (int)DISPLAY_HEIGHT,
                          NEMA_RGB565, (int)(DISPLAY_WIDTH * DISPLAY_BYTES_PER_PIXEL));
        nema_set_clip(0, 0, (int)DISPLAY_WIDTH, (int)DISPLAY_HEIGHT);
        nema_clear(rgba);
        return;
    }
#endif

    const uint16_t pixel = rgba_to_rgb565(rgba);
    for (size_t i = 0; i < DISPLAY_WIDTH * DISPLAY_HEIGHT; ++i) {
        g_display.pixels[i] = pixel;
    }
}

void display_service_fill_rect(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t rgba) {
    if (width <= 0 || height <= 0) {
        return;
    }

    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_rect(stream, (int16_t)x, (int16_t)y, (uint16_t)width, (uint16_t)height,
                              rgba_to_rgb565(rgba));
    }

#if defined(AP510_ENABLE_NEMAGFX)
    if (g_display.gpu_enabled) {
        nema_fill_rect(x, y, width, height, rgba);
        return;
    }
#endif

    const int32_t left = x < 0 ? 0 : x;
    const int32_t top = y < 0 ? 0 : y;
    /* 64-bit sums: x + width can overflow int32_t for guest values, which
     * would wrap negative and drop the rect locally while the KDP mirror
     * already emitted it. Saturate at the panel instead. */
    const int64_t x_end = (int64_t)x + (int64_t)width;
    const int64_t y_end = (int64_t)y + (int64_t)height;
    const int32_t right =
        x_end > (int64_t)DISPLAY_WIDTH ? (int32_t)DISPLAY_WIDTH : (int32_t)x_end;
    const int32_t bottom =
        y_end > (int64_t)DISPLAY_HEIGHT ? (int32_t)DISPLAY_HEIGHT : (int32_t)y_end;
    if (left >= right || top >= bottom) {
        return;
    }

    const uint16_t pixel = rgba_to_rgb565(rgba);
    for (int32_t row = top; row < bottom; ++row) {
        for (int32_t column = left; column < right; ++column) {
            g_display.pixels[(size_t)row * DISPLAY_WIDTH + (size_t)column] = pixel;
        }
    }
}

void display_service_circle(int32_t centre_x, int32_t centre_y, int32_t radius, uint32_t rgba) {
    if (radius <= 0) {
        return;
    }

    /* Guest radius: clamp before any use. Past ~46340 radius * radius is
     * signed-overflow UB, and the fallback loop is O(radius^2), so an
     * unclamped guest value starves everything below the UI task. The panel
     * diagonal is ~340px, so anything this large covers every on-panel
     * centre identically; clamping first also keeps the KDP mirror and the
     * panel in agreement. */
    if (radius > (int32_t)(DISPLAY_WIDTH + DISPLAY_HEIGHT)) {
        radius = (int32_t)(DISPLAY_WIDTH + DISPLAY_HEIGHT);
    }

    const uint16_t pixel = rgba_to_rgb565(rgba);

    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_circle(stream, (int16_t)centre_x, (int16_t)centre_y, (uint16_t)radius,
                                pixel);
    }

#if defined(AP510_ENABLE_NEMAGFX)
    if (g_display.gpu_enabled) {
        nema_fill_circle(centre_x, centre_y, radius, rgba);
        return;
    }
#endif

    /* Software fallback: scanline span per row, using the circle equation so no
     * per-pixel sqrt is needed. Clipped against the panel, matching the GPU. */
    const int64_t radius_squared = (int64_t)radius * (int64_t)radius;
    for (int32_t dy = -radius; dy <= radius; ++dy) {
        const int32_t row = centre_y + dy;
        if (row < 0 || row >= (int32_t)DISPLAY_HEIGHT) {
            continue;
        }

        int32_t half_span = 0;
        while ((int64_t)(half_span + 1) * (int64_t)(half_span + 1) + (int64_t)dy * (int64_t)dy <=
               radius_squared) {
            ++half_span;
        }

        int32_t left = centre_x - half_span;
        int32_t right = centre_x + half_span;
        left = left < 0 ? 0 : left;
        right = right >= (int32_t)DISPLAY_WIDTH ? (int32_t)DISPLAY_WIDTH - 1 : right;

        for (int32_t column = left; column <= right; ++column) {
            g_display.pixels[(size_t)row * DISPLAY_WIDTH + (size_t)column] = pixel;
        }
    }
}

void display_service_present(void) {
    /* Close the wire frame before the local present, so the mirror is handed to
     * the radio at the same instant the panel is updated. */
    (void)kdp_stream_end_frame();

#if defined(AP510_ENABLE_NEMAGFX)
    if (g_display.gpu_enabled) {
        nema_cl_submit(&g_display.command_list);
        nema_cl_wait(&g_display.command_list);
        nema_buffer_flush(&g_display.buffer);
    }
#endif

    ++g_display.frame_number;
    g_display_frame_number = g_display.frame_number;
    if (g_display.mirror_sink != NULL) {
        g_display.mirror_sink((const uint8_t *)g_display.pixels,
                              DISPLAY_WIDTH * DISPLAY_HEIGHT * DISPLAY_BYTES_PER_PIXEL,
                              g_display.frame_number, g_display.mirror_context);
    }
}

const uint16_t *display_service_framebuffer(void) {
    return g_display.pixels;
}

void display_service_set_mirror_sink(display_mirror_sink_t sink, void *context) {
    g_display.mirror_sink = sink;
    g_display.mirror_context = context;
}

bool display_service_gpu_enabled(void) {
    return g_display.gpu_enabled;
}
