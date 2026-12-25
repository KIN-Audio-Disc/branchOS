/* SPDX-License-Identifier: BSD-3-Clause */
#include "display_service.h"

#include <stdio.h>
#include <string.h>

/*
 * Renderer selection.
 *
 * AP510_RENDERER_GYRFALCON (compile define, default OFF) switches
 * display_service to the Gyrfalcon software rasteriser (docs/GYRFALCON.md
 * section 8, P2): layers 0-2 rasterise every op into a software framebuffer
 * and layer 3 (gyrfalcon_compositor) applies the 240x240 round mask at
 * present. With the flag OFF the build is byte-identical to today - the
 * NemaGFX GPU path (or the pure-software fallback) runs exactly as before.
 * When ON, the NemaGFX init/raster path is compiled out even if
 * AP510_ENABLE_NEMAGFX is also defined: the two rasterisers are A/B options,
 * never both live.
 *
 * The KDP tap is independent of which rasteriser runs: every primitive is
 * recorded to the wire stream exactly as today, so the mirror cannot drift
 * from the panel no matter which path renders it.
 */
#if defined(AP510_ENABLE_NEMAGFX) && !defined(AP510_RENDERER_GYRFALCON)
#define DISPLAY_USE_NEMAGFX 1
#endif

#if defined(AP510_RENDERER_GYRFALCON)
#include "gyrfalcon_compositor.h"
#include "gyrfalcon_prim.h"
#endif
#if defined(DISPLAY_USE_NEMAGFX)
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
#include "ble_host.h"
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
#if defined(DISPLAY_USE_NEMAGFX)
    nema_buffer_t buffer;
    nema_cmdlist_t command_list;
#endif
} display_state_t;

static display_state_t g_display;
volatile uintptr_t g_display_framebuffer_address;
volatile uint32_t g_display_frame_number;
/* Always present: the software framebuffer is the named fallback when the
 * NemaGFX GPU power/init path fails, so the runtime and KDP mirror still run. */
static NSX_MEM_SRAM_BSS uint16_t g_software_framebuffer[DISPLAY_WIDTH * DISPLAY_HEIGHT];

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
 * A no-op on the pure-software build and on the Gyrfalcon path (which is
 * software end to end, so there is never queued GPU work to flush).
 */
static void display_service_software_barrier(void) {
#if defined(DISPLAY_USE_NEMAGFX)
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
    /* Nothing to flush on the software-only / Gyrfalcon build. */
#endif
}

#if defined(AP510_RENDERER_GYRFALCON)
/* The gfx_prim framebuffer view over g_display.pixels (caller-owned storage).
 * Rebuilt on every bind so a future buffer swap is a one-line change. */
static void display_service_bind_gyrfalcon_framebuffer(void) {
    gfx_framebuffer_t fb;

    fb.pixels = g_display.pixels;
    fb.stride = (int32_t)DISPLAY_WIDTH;
    fb.width = (int32_t)DISPLAY_WIDTH;
    fb.height = (int32_t)DISPLAY_HEIGHT;
    gfx_prim_set_framebuffer(&fb);
}
#endif

bool display_service_init(void) {
    memset(&g_display, 0, sizeof(g_display));

#if defined(DISPLAY_USE_NEMAGFX)
    /* NemaGFX is an accelerator, not a prerequisite for the runtime: if the
     * GPU power/init/framebuffer step fails, keep the software framebuffer so
     * the UI/KDP tasks still start and report a named warning. The KDP tap is
     * independent of the rasteriser, so the mirror stays live either way. */
    bool gpu_ready = false;
    if (am_hal_pwrctrl_periph_enable(AM_HAL_PWRCTRL_PERIPH_GFX) == AM_HAL_STATUS_SUCCESS) {
        am_hal_interrupt_master_enable();
        if (nema_init() == 0) {
            const int framebuffer_size =
                (int)(DISPLAY_WIDTH * DISPLAY_HEIGHT * DISPLAY_BYTES_PER_PIXEL);
            g_display.buffer = nema_buffer_create_pool(NEMA_MEM_POOL_FB, framebuffer_size);
            if (g_display.buffer.base_virt != NULL) {
                g_display.pixels = (uint16_t *)nema_buffer_map(&g_display.buffer);
                g_display.command_list = nema_cl_create();
                nema_cl_bind(&g_display.command_list);
                g_display.gpu_enabled = true;
                gpu_ready = true;
            }
        }
    }
    if (!gpu_ready) {
        g_display.pixels = g_software_framebuffer;
        g_display.gpu_enabled = false;
        printf("[WARN] graphics: NemaGFX unavailable; using software fallback\r\n");
    }
#else
    g_display.pixels = g_software_framebuffer;
#endif
    g_display_framebuffer_address = (uintptr_t)g_display.pixels;

#if defined(AP510_RENDERER_GYRFALCON)
    /* Gyrfalcon layers 0-3: bind the software framebuffer to the prim layer
     * and bring up the compositor. State (clip/blend/transform) resets at
     * every gfx_prim_begin_frame. */
    gfx_compositor_init();
    display_service_bind_gyrfalcon_framebuffer();
#endif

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

#if defined(DISPLAY_USE_NEMAGFX)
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

#if defined(AP510_RENDERER_GYRFALCON)
    /* Reset frame state (clip to full canvas, blend SRC, identity transform)
     * and clear the whole canvas, matching the reference client. */
    gfx_prim_begin_frame();
    gfx_prim_clear(rgba_to_rgb565(rgba));
    gfx_compositor_begin_frame();
    return;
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

#if defined(DISPLAY_USE_NEMAGFX)
    if (g_display.gpu_enabled) {
        nema_fill_rect(x, y, width, height, rgba);
        return;
    }
#endif

#if defined(AP510_RENDERER_GYRFALCON)
    /* Gyrfalcon layer 2 applies the state matrix + clip before rasterising. */
    gfx_prim_rect((int16_t)x, (int16_t)y, (uint16_t)width, (uint16_t)height, rgba_to_rgb565(rgba));
    return;
#endif

    const int32_t left = x < 0 ? 0 : x;
    const int32_t top = y < 0 ? 0 : y;
    /* 64-bit sums: x + width can overflow int32_t for guest values, which
     * would wrap negative and drop the rect locally while the KDP mirror
     * already emitted it. Saturate at the panel instead. */
    const int64_t x_end = (int64_t)x + (int64_t)width;
    const int64_t y_end = (int64_t)y + (int64_t)height;
    const int32_t right = x_end > (int64_t)DISPLAY_WIDTH ? (int32_t)DISPLAY_WIDTH : (int32_t)x_end;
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

#if defined(DISPLAY_USE_NEMAGFX)
    if (g_display.gpu_enabled) {
        nema_fill_circle(centre_x, centre_y, radius, rgba);
        return;
    }
#endif

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_circle((int16_t)centre_x, (int16_t)centre_y, (uint16_t)radius, pixel);
    return;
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

/*
 * Gyrfalcon v2 ops (docs/GYRFALCON.md section 3). Every op is recorded to the
 * KDP stream on ALL renderers - the mirror always receives it - and
 * rasterised locally only on the Gyrfalcon path. On the NemaGFX/software path
 * these new ops are recorded for the mirror and skipped locally: they never
 * fail the sketch (GYRFALCON.md section 8 P2 A/B).
 */

void display_service_round_rect(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t rgba,
                                int32_t radius) {
    const uint16_t colour = rgba_to_rgb565(rgba);

    if (width <= 0 || height <= 0) {
        return;
    }

    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_rect_round(stream, (int16_t)x, (int16_t)y, (uint16_t)width,
                                    (uint16_t)height, colour, (uint8_t)radius);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_round_rect((int16_t)x, (int16_t)y, (uint16_t)width, (uint16_t)height, colour,
                        (uint8_t)radius);
#endif
}

void display_service_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t width,
                          uint32_t rgba) {
    const uint16_t colour = rgba_to_rgb565(rgba);

    if (width < 1) {
        return;
    }

    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_line(stream, (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1,
                              (uint8_t)width, colour);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_line((int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, (uint8_t)width, colour);
#endif
}

void display_service_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2,
                              int32_t y2, uint32_t rgba) {
    const uint16_t colour = rgba_to_rgb565(rgba);

    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_triangle(stream, (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1,
                                  (int16_t)x2, (int16_t)y2, colour);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_triangle((int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2,
                      colour);
#endif
}

#if defined(AP510_RENDERER_GYRFALCON)
/* Copy the wire stop array into a gfx_gradient_stop_t buffer for layer 2
 * (identical field layout: u8 pos, u16 colour; gfx_prim clamps n to
 * GFX_PRIM_MAX_STOPS, matching the reference rasteriser). */
static void display_service_gfx_stops(const kdp_gradient_stop_t *stops, size_t count,
                                      gfx_gradient_stop_t *out, size_t *out_count) {
    const size_t n = count < (size_t)GFX_PRIM_MAX_STOPS ? count : (size_t)GFX_PRIM_MAX_STOPS;
    size_t i;

    for (i = 0U; i < n; ++i) {
        out[i].pos = stops[i].pos;
        out[i].colour = stops[i].colour;
    }
    *out_count = n;
}
#endif

void display_service_gradient_linear(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                     const kdp_gradient_stop_t *stops, size_t count) {
    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_gradient_linear(stream, (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1,
                                         stops, count);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    if (count != 0U && stops != NULL) {
        gfx_gradient_stop_t local[GFX_PRIM_MAX_STOPS];
        size_t n;

        display_service_gfx_stops(stops, count, local, &n);
        gfx_prim_gradient_linear((int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, local,
                                 (uint8_t)n);
    }
#endif
}

void display_service_gradient_radial(int32_t cx, int32_t cy, int32_t radius,
                                     const kdp_gradient_stop_t *stops, size_t count) {
    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_gradient_radial(stream, (int16_t)cx, (int16_t)cy, (uint16_t)radius, stops,
                                         count);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    if (count != 0U && stops != NULL) {
        gfx_gradient_stop_t local[GFX_PRIM_MAX_STOPS];
        size_t n;

        display_service_gfx_stops(stops, count, local, &n);
        gfx_prim_gradient_radial((int16_t)cx, (int16_t)cy, (uint16_t)radius, local, (uint8_t)n);
    }
#endif
}

void display_service_clip(int32_t x, int32_t y, int32_t w, int32_t h) {
    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_clip(stream, (int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_clip((int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h);
#endif
}

void display_service_clip_reset(void) {
    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_clip_reset(stream);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_clip_reset();
#endif
}

void display_service_blend_mode(int32_t mode) {
    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_blend_mode(stream, (uint8_t)mode);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_blend_mode((uint8_t)mode);
#endif
}

void display_service_transform(const int32_t matrix[9]) {
    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_transform(stream, matrix);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_transform(matrix);
#endif
}

void display_service_transform_reset(void) {
    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        (void)kdp_encode_transform_reset(stream);
    }

#if defined(AP510_RENDERER_GYRFALCON)
    gfx_prim_transform_reset();
#endif
}

void display_service_text(int32_t x, int32_t y, uint8_t font_id, uint8_t size_px, uint32_t rgba,
                          const char *utf8, size_t bytes) {
    const uint16_t colour = rgba_to_rgb565(rgba);

    kdp_encoder_t *stream = kdp_stream_encoder();
    if (stream != NULL) {
        /* The wire carries the pin's ONE drawable text ordinal
         * (KDP_TEXT_SIZE_DRAWABLE), never a pixel size: `size_px` stays the
         * panel's local raster height below (decision D2). */
        (void)kdp_encode_text_run(stream, (int16_t)x, (int16_t)y, font_id,
                                  (uint8_t)KDP_TEXT_SIZE_DRAWABLE, colour, utf8, bytes);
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
        /*
         * A committed-resource draw is KDP_OP_IMAGE branch (2): angle 0, flags
         * 0, no dither, and the destination box equal to the committed LOD's
         * own w x h. A stretched box is the RGB444 scaler, and a non-RGB444
         * source there is a named refusal at a v8 peer - so a v8 peer matches
         * the local kdp_images_blit only when the caller passes the LOD's own
         * dimensions.
         */
        (void)kdp_encode_image(stream, resource_id, (int16_t)x, (int16_t)y, (uint16_t)width,
                               (uint16_t)height, 0U, 0U, 0U, alpha);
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

#if defined(DISPLAY_USE_NEMAGFX)
    if (g_display.gpu_enabled) {
        nema_cl_submit(&g_display.command_list);
        nema_cl_wait(&g_display.command_list);
        nema_buffer_flush(&g_display.buffer);
    }
#endif

#if defined(AP510_RENDERER_GYRFALCON)
    /*
     * Gyrfalcon layer 3 frame assembly: apply the inscribed-circle round mask
     * (docs/GYRFALCON.md section 1 principle 6) so the round LCD bezel shows
     * nothing in the corners. The KDP canvas stays a full 240x240 rectangle;
     * clients apply the same mask at compositor time. After the mask the
     * mirror sink below runs exactly as on every other path.
     */
    {
        gfx_framebuffer_t fb;

        fb.pixels = g_display.pixels;
        fb.stride = (int32_t)DISPLAY_WIDTH;
        fb.width = (int32_t)DISPLAY_WIDTH;
        fb.height = (int32_t)DISPLAY_HEIGHT;
        (void)gfx_compositor_present(&fb);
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

/*
 * The present seam for a UI source that renders its own pixels, and the only
 * new entry point in this file: it hands out the buffer present() already
 * reads, and changes nothing about what present() emits. A source that calls
 * this writes a complete frame and then calls display_service_present(), so the
 * KDP tap, the mirror sink and the round mask are the ones every frame takes —
 * there is no second present path to keep in step.
 *
 * The alternative (a foreign frame handed in and memcpy'd) would need the
 * caller to hold a second 240*240*2 = 115,200 B frame, which this image does
 * not have room for beside the leafOS arena; it is also the same bytes moved
 * twice.
 */
uint16_t *display_service_frame_target(void) {
    return g_display.pixels;
}

void display_service_set_mirror_sink(display_mirror_sink_t sink, void *context) {
    g_display.mirror_sink = sink;
    g_display.mirror_context = context;
}

bool display_service_gpu_enabled(void) {
    return g_display.gpu_enabled;
}

const char *display_service_renderer_name(void) {
#if defined(AP510_RENDERER_GYRFALCON)
    return "Gyrfalcon-software";
#else
    return g_display.gpu_enabled ? "NemaGFX" : "software";
#endif
}
