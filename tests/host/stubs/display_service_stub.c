/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host stub for the display-service surface cover_art.c uses: the resource
 * manager registration entry points and the two public globals. The host has
 * no GPU and no KDP stream, so registration is a validating no-op.
 */
#include "display_service.h"

volatile uintptr_t g_display_framebuffer_address;
volatile uint32_t g_display_frame_number;

bool display_service_resource_register(const kdp_resource_job_t *lods, uint8_t lod_count) {
    (void)lods;
    (void)lod_count;
    return true;
}

void display_service_resource_clear(void) {
}
