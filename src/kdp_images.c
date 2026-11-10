/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_images.h"

/*
 * On-device image store. Fixed slots, no malloc. Registration keeps the
 * caller's payload pointer, so a payload must outlive its slot.
 */
static kdp_image_t g_image_store[KDP_IMAGE_STORE_MAX];

bool kdp_image_store_register(const kdp_image_t *image) {
    size_t i;
    size_t free_slot = KDP_IMAGE_STORE_MAX;

    if (image == NULL || image->data == NULL || image->width == 0U || image->height == 0U) {
        return false;
    }

    for (i = 0U; i < KDP_IMAGE_STORE_MAX; ++i) {
        if (g_image_store[i].in_use && g_image_store[i].resource_id == image->resource_id) {
            /* Replace in place so the id stays at a stable slot. */
            g_image_store[i] = *image;
            g_image_store[i].in_use = true; /* internal flag, not caller-owned */
            return true;
        }
        if (!g_image_store[i].in_use && free_slot == KDP_IMAGE_STORE_MAX) {
            free_slot = i;
        }
    }
    if (free_slot == KDP_IMAGE_STORE_MAX) {
        return false;
    }

    g_image_store[free_slot] = *image;
    g_image_store[free_slot].in_use = true;
    return true;
}

const kdp_image_t *kdp_image_store_lookup(uint16_t resource_id) {
    size_t i;

    for (i = 0U; i < KDP_IMAGE_STORE_MAX; ++i) {
        if (g_image_store[i].in_use && g_image_store[i].resource_id == resource_id) {
            return &g_image_store[i];
        }
    }
    return NULL;
}

bool kdp_image_store_evict(uint16_t resource_id) {
    size_t i;

    for (i = 0U; i < KDP_IMAGE_STORE_MAX; ++i) {
        if (g_image_store[i].in_use && g_image_store[i].resource_id == resource_id) {
            g_image_store[i].in_use = false;
            return true;
        }
    }
    return false;
}

bool kdp_image_format_supported(uint8_t format) {
    return format == (uint8_t)KDP_RES_FMT_RGB565 || format == (uint8_t)KDP_RES_FMT_RGB565A;
}

/*
 * Channel-wise source-aligned blend in RGB565 space, matching the desktop
 * mirror: dst = (src * a + dst * (255 - a)) / 255 per channel, with the
 * 5/6/5 channel widths of the wire format. 255 replaces; 0 leaves the target
 * untouched (callers skip the blend entirely for a == 0).
 */
static uint16_t blend_rgb565(uint16_t src, uint16_t dst, unsigned int alpha) {
    const unsigned int inv = 255U - alpha;
    const unsigned int sr = (src >> 11) & 0x1FU;
    const unsigned int sg = (src >> 5) & 0x3FU;
    const unsigned int sb = src & 0x1FU;
    const unsigned int dr = (dst >> 11) & 0x1FU;
    const unsigned int dg = (dst >> 5) & 0x3FU;
    const unsigned int db = dst & 0x1FU;
    const unsigned int r = (sr * alpha + dr * inv) / 255U;
    const unsigned int g = (sg * alpha + dg * inv) / 255U;
    const unsigned int b = (sb * alpha + db * inv) / 255U;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

bool kdp_images_blit(uint16_t *pixels, uint16_t stride, uint16_t width, uint16_t height, int32_t x,
                     int32_t y, uint16_t dest_width, uint16_t dest_height, const kdp_image_t *image,
                     uint8_t alpha) {
    const uint8_t *src;
    uint32_t source_pixels;
    uint32_t required;
    uint16_t src_w;
    uint16_t src_h;
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
    int32_t py;

    if (pixels == NULL || image == NULL || dest_width == 0U || dest_height == 0U) {
        return false;
    }
    if (!kdp_image_format_supported(image->format)) {
        return false;
    }

    src_w = image->width;
    src_h = image->height;
    source_pixels = (uint32_t)src_w * (uint32_t)src_h;
    required = source_pixels * 2U;
    if (image->format == (uint8_t)KDP_RES_FMT_RGB565A) {
        required += source_pixels; /* alpha plane follows the RGB565 plane */
    }
    if (image->byte_length < required) {
        return false;
    }
    src = image->data;

    /* Clip the destination rect to the target. */
    x0 = x < 0 ? 0 : x;
    y0 = y < 0 ? 0 : y;
    x1 = (x + (int32_t)dest_width) > (int32_t)width ? (int32_t)width : x + (int32_t)dest_width;
    y1 = (y + (int32_t)dest_height) > (int32_t)height ? (int32_t)height : y + (int32_t)dest_height;
    if (x0 >= x1 || y0 >= y1) {
        return true; /* fully offscreen: valid, draws nothing */
    }

    for (py = y0; py < y1; ++py) {
        int32_t px;

        /* Nearest-neighbour source row for this destination row. */
        const uint32_t sy = ((uint32_t)(py - y) * (uint32_t)src_h) / (uint32_t)dest_height;
        if (sy >= src_h) {
            continue;
        }
        for (px = x0; px < x1; ++px) {
            const uint32_t sx = ((uint32_t)(px - x) * (uint32_t)src_w) / (uint32_t)dest_width;
            uint32_t index;
            uint16_t src_pixel;
            uint16_t *dst_pixel;

            if (sx >= src_w) {
                continue;
            }
            index = sy * (uint32_t)src_w + sx;
            src_pixel =
                (uint16_t)((uint16_t)src[index * 2U] | ((uint16_t)src[index * 2U + 1U] << 8));

            dst_pixel = &pixels[(size_t)py * stride + (size_t)px];
            if (image->format == (uint8_t)KDP_RES_FMT_RGB565A) {
                const unsigned int plane_alpha = src[source_pixels * 2U + index];
                const unsigned int effective = (plane_alpha * (unsigned int)alpha) / 255U;

                if (effective == 0U) {
                    continue;
                }
                if (effective == 255U) {
                    *dst_pixel = src_pixel;
                    continue;
                }
                *dst_pixel = blend_rgb565(src_pixel, *dst_pixel, effective);
                continue;
            }

            if (alpha == 0U) {
                continue;
            }
            if (alpha == 255U) {
                *dst_pixel = src_pixel;
                continue;
            }
            *dst_pixel = blend_rgb565(src_pixel, *dst_pixel, alpha);
        }
    }
    return true;
}
