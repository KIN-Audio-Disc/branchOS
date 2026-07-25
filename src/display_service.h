/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_DISPLAY_SERVICE_H
#define AP510_DISPLAY_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
void display_service_present(void);
const uint16_t *display_service_framebuffer(void);
void display_service_set_mirror_sink(display_mirror_sink_t sink, void *context);
bool display_service_gpu_enabled(void);

#endif
