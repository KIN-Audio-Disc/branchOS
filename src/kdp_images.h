/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN on-device image decode.
 *
 * Turns a committed image resource payload into RGB565 pixels on the panel.
 * Deterministic formats first: RGB565 and RGB565A (RGB565 followed by an 8-bit
 * alpha plane) are decoded here with nearest-neighbour scaling and source-aligned
 * alpha blending, matching the desktop mirror's arithmetic so the panel and the
 * mirror paint the same pixels. JPEG/PNG are a documented TODO (see
 * docs/KDP.md §4); a BLIT of one draws nothing, exactly as the wire contract
 * requires for a resource with no decodable committed LOD.
 *
 * The on-device store is a tiny fixed table, not a cache: firmware registers a
 * committed LOD payload (a baked-in asset, a decoded thumbnail, ...) under a
 * resource id and BLIT ops look it up. No malloc, no copying - registration
 * keeps the caller's pointer. The store is deliberately separate from the
 * client-facing resource sender (src/kdp_resource_sender.c): this is what the
 * PANEL draws, that is what the WIRE streams.
 *
 * Freestanding C11, host-testable.
 */
#ifndef AP510_KDP_IMAGES_H
#define AP510_KDP_IMAGES_H

#include <stdbool.h>
#include <stdint.h>

#include "kdp_protocol.h"

/* Fixed on-device image slots (no malloc). */
#define KDP_IMAGE_STORE_MAX 8U

/* A committed, on-device image payload. */
typedef struct {
    uint16_t resource_id;
    uint16_t width;      /* source pixel width of this LOD */
    uint16_t height;     /* source pixel height of this LOD */
    uint8_t format;      /* KDP_RES_FMT_RGB565 / KDP_RES_FMT_RGB565A */
    const uint8_t *data; /* payload, caller-owned, kept by pointer */
    uint32_t byte_length;
    bool in_use;
} kdp_image_t;

/*
 * Register (or replace) a committed LOD payload for a resource.
 *
 * The store keeps the pointer, never copies. Returns false when the table is
 * full (all slots in use with a different resource id).
 */
bool kdp_image_store_register(const kdp_image_t *image);

/* Look up a committed payload, or NULL when the id is unknown. */
const kdp_image_t *kdp_image_store_lookup(uint16_t resource_id);

/* Free a slot. Returns false when the id was not present. */
bool kdp_image_store_evict(uint16_t resource_id);

/* True when `format` has an on-device decoder (RGB565/RGB565A). */
bool kdp_image_format_supported(uint8_t format);

/*
 * Blit a committed image into an RGB565 target.
 *
 * The image is scaled to `dest_width` x `dest_height` at (x, y) with
 * nearest-neighbour sampling, then blended over the existing target pixels
 * with `alpha` (0..255; 255 replaces). For RGB565A each source pixel's alpha
 * plane multiplies `alpha`. Clipped to the target rectangle; pixels outside
 * the target are ignored, exactly as the desktop mirror clips.
 *
 * Returns false (and draws nothing) when the image is missing, its format has
 * no decoder, or the payload is shorter than the format requires - the §4 rule
 * that a bad BLIT must not blank or corrupt the frame.
 *
 * `pixels` is row-major RGB565; `stride` is the distance in pixels between
 * rows. `width`/`height` bound the writable area.
 */
bool kdp_images_blit(uint16_t *pixels, uint16_t stride, uint16_t width, uint16_t height, int32_t x,
                     int32_t y, uint16_t dest_width, uint16_t dest_height, const kdp_image_t *image,
                     uint8_t alpha);

#endif
