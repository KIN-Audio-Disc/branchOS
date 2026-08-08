/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_DISPLAY_SERVICE_H
#define AP510_DISPLAY_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kdp_resource_sender.h"

#define DISPLAY_WIDTH 240U
#define DISPLAY_HEIGHT 240U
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

void display_service_present(void);
const uint16_t *display_service_framebuffer(void);
void display_service_set_mirror_sink(display_mirror_sink_t sink, void *context);
bool display_service_gpu_enabled(void);

#endif
