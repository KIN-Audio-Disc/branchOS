/* SPDX-License-Identifier: BSD-3-Clause */
#include "display_service.h"

#include <string.h>

#if defined(AP510_ENABLE_NEMAGFX)
#include "am_mcu_apollo.h"
#include "nema_cmdlist.h"
#include "nema_graphics.h"
#include "nema_hal.h"
#endif
#include "kdp_images.h"
#include "kdp_resource_sender.h"
#include "kdp_stream.h"
#include "kin_font.h"
#include "nsx_mem.h"
#if defined(AP510_ENABLE_KDP) && defined(AP510_ENABLE_BLE)
#include "ble_peripheral.h"
#endif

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
    kdp_resource_manager_t resource_manager;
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

/*
 * Software rasterisers (text, blit) write directly into the framebuffer, so
 * when the GPU path is active they must first flush any queued GPU work - a
 * pending nema_clear/fill would otherwise execute at present() and overwrite
 * the CPU-written pixels. After flushing, the command list is re-armed exactly
 * as begin_frame does so later GPU ops queue on top of the software pixels.
 * A no-op on the pure software build.
 */
static void display_service_software_barrier(void) {
#if defined(AP510_ENABLE_NEMAGFX)
    if (g_display.gpu_enabled) {
        nema_cl_submit(&g_display.command_list);
        nema_cl_wait(&g_display.command_list);
        nema_buffer_flush(&g_display.buffer);
        nema_cl_rewind(&g_display.command_list);
        nema_cl_bind(&g_display.command_list);
        nema_bind_dst_tex(g_display.buffer.base_phys, (int)DISPLAY_WIDTH, (int)DISPLAY_HEIGHT,
                          NEMA_RGB565, (int)(DISPLAY_WIDTH * DISPLAY_BYTES_PER_PIXEL));
        nema_set_clip(0, 0, (int)DISPLAY_WIDTH, (int)DISPLAY_HEIGHT);
    }
#else
    /* Nothing to flush on the software-only build. */
#endif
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

    kdp_resource_manager_init(&g_display.resource_manager, 128U, 0U);
    return true;
}

void display_service_begin_frame(uint32_t rgba) {
    const uint16_t clear_colour = rgba_to_rgb565(rgba);

    /*
     * The runtime opens a frame, then a sketch's own clear() lands here a
     * second time. Starting a second wire frame would discard the first, so a
     * re-entrant call records a plain CLEAR into the frame already in progress.
     * The sketch's clear colour is then what reaches the mirror, matching the
     * panel.
     */
    if (!kdp_stream_begin_frame(clear_colour)) {
        kdp_encoder_t *stream = kdp_stream_encoder();
        if (stream != NULL) {
            (void)kdp_encode_clear(stream, clear_colour);
        }
    }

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
    /* Clamp width/height so x+width and y+height cannot overflow int32. */
    const int32_t clamped_w = (width > INT32_MAX - x) ? (INT32_MAX - x) : width;
    const int32_t clamped_h = (height > INT32_MAX - y) ? (INT32_MAX - y) : height;
    const int32_t right =
        (x + clamped_w) > (int32_t)DISPLAY_WIDTH ? (int32_t)DISPLAY_WIDTH : x + clamped_w;
    const int32_t bottom =
        (y + clamped_h) > (int32_t)DISPLAY_HEIGHT ? (int32_t)DISPLAY_HEIGHT : y + clamped_h;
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
    if (radius > 46340) {
        radius = 46340;
    }
    const int32_t radius_squared = radius * radius;
    for (int32_t dy = -radius; dy <= radius; ++dy) {
        const int32_t row = centre_y + dy;
        if (row < 0 || row >= (int32_t)DISPLAY_HEIGHT) {
            continue;
        }

        int32_t half_span = 0;
        while ((half_span + 1) * (half_span + 1) + dy * dy <= radius_squared) {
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

void display_service_text(int32_t x, int32_t y, uint8_t font_id, uint8_t size_px, uint32_t rgba,
                          const char *utf8, size_t bytes) {
    const uint16_t colour = rgba_to_rgb565(rgba);

    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_text(stream, (int16_t)x, (int16_t)y, font_id, size_px, colour, utf8,
                              bytes);
    }

    display_service_software_barrier();
    kin_font_rasterize(g_display.pixels, DISPLAY_WIDTH, DISPLAY_WIDTH, DISPLAY_HEIGHT, x, y,
                       font_id, size_px, colour, utf8, bytes);
}

void display_service_blit(int32_t x, int32_t y, int32_t width, int32_t height, uint16_t resource_id,
                          uint8_t alpha) {
    const kdp_image_t *image;

    if (width <= 0 || height <= 0) {
        return;
    }

    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_blit(stream, (int16_t)x, (int16_t)y, (uint16_t)width, (uint16_t)height,
                              resource_id, alpha);
    }

    /*
     * §4 rule 3: a BLIT of a resource with no committed, decodable LOD draws
     * nothing. The stream op is still recorded so the mirror applies the same
     * rule and stays in sync with the panel.
     */
    image = kdp_image_store_lookup(resource_id);
    if (image == NULL) {
        return;
    }

    display_service_software_barrier();
    (void)kdp_images_blit(g_display.pixels, DISPLAY_WIDTH, DISPLAY_WIDTH, DISPLAY_HEIGHT, x, y,
                          (uint16_t)width, (uint16_t)height, image, alpha);
}

bool display_service_resource_register(const kdp_resource_job_t *lods, uint8_t lod_count) {
    return kdp_resource_manager_register(&g_display.resource_manager, lods, lod_count);
}

void display_service_resource_clear(void) {
    kdp_resource_manager_clear(&g_display.resource_manager);
}

void display_service_present(void) {
    /*
     * Stream at most one resource op behind this frame before the wire frame
     * closes, so resource bytes ride live display frames (KDP.md §4). Pacing
     * is one op per frame by construction: the manager emits at most one
     * RES_* per tick and the encoder blocks (not overflows) when full.
     */
    {
        bool client_connected = false;
        const kdp_transport_t *transport = kdp_stream_transport();
        kdp_encoder_t *encoder = kdp_stream_encoder();

#if defined(AP510_ENABLE_KDP) && defined(AP510_ENABLE_BLE)
        client_connected = ap510_ble_connection_count() != 0U;
#else
        (void)client_connected;
#endif
        if (encoder != NULL) {
            (void)kdp_resource_manager_tick(&g_display.resource_manager, encoder, client_connected,
                                            transport == NULL ? 0U : transport->frames_dropped,
                                            transport == NULL ? 0U : transport->frames_completed);
        }
    }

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
