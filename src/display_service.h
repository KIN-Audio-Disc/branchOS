/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_DISPLAY_SERVICE_H
#define AP510_DISPLAY_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kdp_protocol.h"
#include "kdp_resource_sender.h"
#include "kin_canvas.h"

#define DISPLAY_WIDTH KIN_CANVAS_WIDTH
#define DISPLAY_HEIGHT KIN_CANVAS_HEIGHT
#define DISPLAY_TARGET_FPS 30U
#define DISPLAY_BYTES_PER_PIXEL 2U

typedef void (*display_mirror_sink_t)(const uint8_t *rgb565, size_t size, uint32_t frame_number,
                                      void *context);

extern volatile uintptr_t g_display_framebuffer_address;
extern volatile uint32_t g_display_frame_number;

bool display_service_init(void);
void display_service_begin_frame(uint32_t rgba);
void display_service_fill_rect(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t rgba);

/*
 * Filled circle. Rasterised on the GPU when NemaGFX is enabled, otherwise by a
 * scanline span fallback, and recorded to the KDP stream either way.
 *
 * `rgba` is 0xRRGGBBAA, matching NemaGFX and the rest of this API.
 */
void display_service_circle(int32_t centre_x, int32_t centre_y, int32_t radius, uint32_t rgba);

/*
 * Rasterise a UTF-8 text run on the panel AND record it to the KDP stream.
 *
 * The on-device glyph store (src/kin_font.c) paints the same baked 5x7 face
 * the clients render, so the panel and the mirror show the same pixels.
 * `rgba` is 0xRRGGBBAA; `font_id` is accepted for wire symmetry but the
 * device has one baked face.
 */
void display_service_text(int32_t x, int32_t y, uint8_t font_id, uint8_t size_px, uint32_t rgba,
                          const char *utf8, size_t bytes);

/*
 * Draw a committed on-device image resource on the panel AND record the BLIT
 * to the KDP stream.
 *
 * The resource must have been registered in the on-device store
 * (kdp_image_store_register) with a decodable format (RGB565/RGB565A);
 * otherwise the op draws nothing, matching the client rule that a BLIT of an
 * unavailable resource must not blank or corrupt the frame.
 */
void display_service_blit(int32_t x, int32_t y, int32_t width, int32_t height, uint16_t resource_id,
                          uint8_t alpha);

/*
 * Register a multi-LOD resource chain for streaming to connected clients.
 *
 * `lods` is an array of `lod_count` kdp_resource_job_t (LOD 0 first); the
 * pointers are kept, so they must outlive the call. Once a client connects,
 * the resource sender streams LOD 0 and escalates as the link allows (see
 * src/kdp_resource_sender.h). Returns false on a NULL/empty chain.
 */
bool display_service_resource_register(const kdp_resource_job_t *lods, uint8_t lod_count);

/* Drop the registered streaming resource. */
void display_service_resource_clear(void);

/*
 * Gyrfalcon v2 ops (docs/GYRFALCON.md section 3, mirroring the KDP wire
 * ops 1:1 - src/kdp_protocol.h). Each op is recorded to the KDP stream on
 * EVERY renderer so the mirror always receives it; the local rasterisation
 * happens only when the Gyrfalcon path is active (AP510_RENDERER_GYRFALCON).
 * On the NemaGFX/software path the new ops are recorded for the mirror and
 * skipped locally - they never fail the sketch.
 */

/* RECT_ROUND: x, y, w, h, rgba, corner radius r. */
void display_service_round_rect(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t rgba,
                                int32_t radius);

/* LINE: x0,y0 -> x1,y1 with thickness `width` (>= 1). */
void display_service_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t width,
                          uint32_t rgba);

/* TRIANGLE: filled triangle, CCW edge rule. */
void display_service_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2,
                              int32_t y2, uint32_t rgba);

/*
 * GRADIENT_LINEAR / GRADIENT_RADIAL: `stops` is an array of `count`
 * kdp_gradient_stop_t (the wire stop layout: u8 pos, u16 colour LE). The
 * raster path clamps `count` to GFX_PRIM_MAX_STOPS (16); the wire op is
 * recorded with the full count either way.
 */
void display_service_gradient_linear(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                     const kdp_gradient_stop_t *stops, size_t count);
void display_service_gradient_radial(int32_t cx, int32_t cy, int32_t radius,
                                     const kdp_gradient_stop_t *stops, size_t count);

/* CLIP (cumulative) / CLIP_RESET. */
void display_service_clip(int32_t x, int32_t y, int32_t w, int32_t h);
void display_service_clip_reset(void);

/* BLEND_MODE: 0 SRC, 1 SRC_OVER, 2 SRC_IN. */
void display_service_blend_mode(int32_t mode);

/* TRANSFORM: 3x3 16.16 matrix, row-major (9 x s32, the wire layout) / reset. */
void display_service_transform(const int32_t matrix[9]);
void display_service_transform_reset(void);

void display_service_present(void);
const uint16_t *display_service_framebuffer(void);

/*
 * The panel's own frame, writable, for a UI source that rasterises its pixels
 * itself (AP510_UI_SOURCE=as: gyrfalcon's c_quantize_to packs the core wasm's
 * work plane straight into it). The caller writes a full 240x240 RGB565 frame
 * and then calls display_service_present().
 *
 * WHY A WRITABLE ACCESSOR AND NOT A COPY: Shared SRAM is already committed to
 * the WAMR instances and the panel's RGB565 frame, so a second frame buffer
 * does not exist to be spent — the source writes the panel's. Present is
 * unchanged either way: the KDP tap, the mirror sink and the round mask run
 * exactly as they do for a frame rasterised here.
 *
 * NULL before display_service_init().
 */
uint16_t *display_service_frame_target(void);
void display_service_set_mirror_sink(display_mirror_sink_t sink, void *context);
bool display_service_gpu_enabled(void);

/*
 * Human-readable name of the active rasteriser for boot logs:
 * "NemaGFX" (GPU path), "Gyrfalcon-software" (AP510_RENDERER_GYRFALCON), or
 * "software" (pure-software fallback build).
 */
const char *display_service_renderer_name(void);

#endif
