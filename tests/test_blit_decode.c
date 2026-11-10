/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * On-device image decode tests.
 *
 * Covers the RGB565 and RGB565A decode + alpha blend paths the panel uses for
 * BLIT, matching the desktop mirror's arithmetic: nearest-neighbour scaling,
 * source-aligned per-channel blend in RGB565 space, RGB565A per-pixel alpha
 * multiplying the op alpha, and the §4 rule that a BLIT of an unavailable or
 * undecodable resource draws nothing.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kdp_images.h"

#define TEST_W 16U
#define TEST_H 16U

static void clear_target(uint16_t *pixels, uint16_t width, uint16_t height, uint16_t colour) {
    for (uint16_t y = 0U; y < height; ++y) {
        for (uint16_t x = 0U; x < width; ++x) {
            pixels[(size_t)y * width + (size_t)x] = colour;
        }
    }
}

static uint16_t pixel_at(const uint16_t *pixels, uint16_t stride, int32_t x, int32_t y) {
    return pixels[(size_t)y * stride + (size_t)x];
}

/* Build a 2x2 RGB565 image where each pixel is a distinct known colour. */
static void build_2x2_rgb565(uint8_t payload[8]) {
    const uint16_t pixels[4] = {0xFFFFU, 0xF800U, 0x07E0U, 0x001FU};
    for (size_t i = 0U; i < 4U; ++i) {
        payload[i * 2U] = (uint8_t)(pixels[i] & 0xFFU);
        payload[i * 2U + 1U] = (uint8_t)(pixels[i] >> 8);
    }
}

static void test_rgb565_opaque_replaces_target(void) {
    uint16_t target[TEST_W * TEST_H];
    uint8_t payload[8];
    kdp_image_t image;

    build_2x2_rgb565(payload);
    memset(&image, 0, sizeof(image));
    image.resource_id = 1U;
    image.width = 2U;
    image.height = 2U;
    image.format = (uint8_t)KDP_RES_FMT_RGB565;
    image.data = payload;
    image.byte_length = sizeof(payload);

    clear_target(target, TEST_W, TEST_H, 0x0000U);
    /* 1:1 blit at (2,3), opaque. */
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 2, 3, 2U, 2U, &image, 255U));
    assert(pixel_at(target, TEST_W, 2, 3) == 0xFFFFU);
    assert(pixel_at(target, TEST_W, 3, 3) == 0xF800U);
    assert(pixel_at(target, TEST_W, 2, 4) == 0x07E0U);
    assert(pixel_at(target, TEST_W, 3, 4) == 0x001FU);
    /* Neighbours untouched. */
    assert(pixel_at(target, TEST_W, 1, 3) == 0x0000U);
    assert(pixel_at(target, TEST_W, 2, 2) == 0x0000U);
}

static void test_rgb565_scales_nearest_neighbour(void) {
    uint16_t target[TEST_W * TEST_H];
    uint8_t payload[8];
    kdp_image_t image;

    build_2x2_rgb565(payload);
    memset(&image, 0, sizeof(image));
    image.resource_id = 2U;
    image.width = 2U;
    image.height = 2U;
    image.format = (uint8_t)KDP_RES_FMT_RGB565;
    image.data = payload;
    image.byte_length = sizeof(payload);

    clear_target(target, TEST_W, TEST_H, 0x0000U);
    /* Scale 2x2 source up to 4x4 at (0,0). Nearest neighbour: each source
     * pixel covers a 2x2 destination block. */
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 4U, 4U, &image, 255U));
    assert(pixel_at(target, TEST_W, 0, 0) == 0xFFFFU);
    assert(pixel_at(target, TEST_W, 1, 1) == 0xFFFFU);
    assert(pixel_at(target, TEST_W, 2, 0) == 0xF800U);
    assert(pixel_at(target, TEST_W, 0, 2) == 0x07E0U);
    assert(pixel_at(target, TEST_W, 2, 2) == 0x001FU);
    assert(pixel_at(target, TEST_W, 3, 3) == 0x001FU);
}

static void test_rgb565_alpha_blends_in_channel_space(void) {
    uint16_t target[TEST_W * TEST_H];
    uint8_t payload[8];
    kdp_image_t image;

    build_2x2_rgb565(payload);
    memset(&image, 0, sizeof(image));
    image.resource_id = 3U;
    image.width = 2U;
    image.height = 2U;
    image.format = (uint8_t)KDP_RES_FMT_RGB565;
    image.data = payload;
    image.byte_length = sizeof(payload);

    /* Destination white (0xFFFF), source pixel (1,0) red (0xF800), alpha 128.
     * Per channel: r = (31*128 + 31*127)/255 = 31; g = (0*128 + 63*127)/255 =
     * 31; b = (0*128 + 31*127)/255 = 15. So blended = 0xFBEF. */
    clear_target(target, TEST_W, TEST_H, 0xFFFFU);
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 2U, 2U, &image, 128U));
    assert(pixel_at(target, TEST_W, 1, 0) == 0xFBEFU);
}

static void test_rgb565_alpha_0_and_255(void) {
    uint16_t target[TEST_W * TEST_H];
    uint8_t payload[8];
    kdp_image_t image;

    build_2x2_rgb565(payload);
    memset(&image, 0, sizeof(image));
    image.resource_id = 4U;
    image.width = 2U;
    image.height = 2U;
    image.format = (uint8_t)KDP_RES_FMT_RGB565;
    image.data = payload;
    image.byte_length = sizeof(payload);

    clear_target(target, TEST_W, TEST_H, 0x0000U);
    /* alpha 0 draws nothing. */
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 1U, 1U, &image, 0U));
    assert(pixel_at(target, TEST_W, 0, 0) == 0x0000U);
    /* alpha 255 replaces exactly. */
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 1U, 1U, &image, 255U));
    assert(pixel_at(target, TEST_W, 0, 0) == 0xFFFFU);
}

static void test_rgb565a_per_pixel_alpha(void) {
    uint16_t target[TEST_W * TEST_H];
    uint8_t payload[8 + 4];
    kdp_image_t image;

    /* 2x2 RGB565A: colours all white, alpha plane {255, 128, 0, 255}. */
    for (size_t i = 0U; i < 4U; ++i) {
        payload[i * 2U] = 0xFFU;
        payload[i * 2U + 1U] = 0xFFU;
    }
    payload[8] = 255U;
    payload[9] = 128U;
    payload[10] = 0U;
    payload[11] = 255U;

    memset(&image, 0, sizeof(image));
    image.resource_id = 5U;
    image.width = 2U;
    image.height = 2U;
    image.format = (uint8_t)KDP_RES_FMT_RGB565A;
    image.data = payload;
    image.byte_length = sizeof(payload);

    /* Destination black. Op alpha 255, so per-pixel alpha is the plane value:
     * {255 -> white, 128 -> half white, 0 -> stays black}. */
    clear_target(target, TEST_W, TEST_H, 0x0000U);
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 2U, 2U, &image, 255U));
    assert(pixel_at(target, TEST_W, 0, 0) == 0xFFFFU); /* plane 255 */
    /* plane 128 over black: r=(31*128)/255=15, g=(63*128)/255=31, b=(31*128)/255=15
     * -> 0x7BEF. */
    assert(pixel_at(target, TEST_W, 1, 0) == 0x7BEFU);
    assert(pixel_at(target, TEST_W, 0, 1) == 0x0000U); /* plane 0 */
    assert(pixel_at(target, TEST_W, 1, 1) == 0xFFFFU); /* plane 255 */

    /* Op alpha 128 multiplies: plane 255 * 128 / 255 = 128 -> half white over
     * black = 0x7BEF. */
    clear_target(target, TEST_W, TEST_H, 0x0000U);
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 2U, 2U, &image, 128U));
    assert(pixel_at(target, TEST_W, 0, 0) == 0x7BEFU);
}

static void test_clipping_and_offscreen(void) {
    uint16_t target[TEST_W * TEST_H];
    uint8_t payload[8];
    kdp_image_t image;

    build_2x2_rgb565(payload);
    memset(&image, 0, sizeof(image));
    image.resource_id = 6U;
    image.width = 2U;
    image.height = 2U;
    image.format = (uint8_t)KDP_RES_FMT_RGB565;
    image.data = payload;
    image.byte_length = sizeof(payload);

    clear_target(target, TEST_W, TEST_H, 0x0000U);
    /* Partially offscreen: (15, 15) with 2x2 -> only (15,15) lands. */
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 15, 15, 2U, 2U, &image, 255U));
    assert(pixel_at(target, TEST_W, 15, 15) == 0xFFFFU);

    /* Fully offscreen: valid no-op, returns true. */
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 100, 100, 2U, 2U, &image, 255U));

    /* Completely outside the panel, negative coords. */
    assert(kdp_images_blit(target, TEST_W, TEST_W, TEST_H, -4, -4, 2U, 2U, &image, 255U));
    assert(pixel_at(target, TEST_W, 0, 0) == 0x0000U);
}

static void test_undecodable_draws_nothing(void) {
    uint16_t target[TEST_W * TEST_H];
    uint8_t payload[8];
    kdp_image_t image;
    kdp_image_t jpeg;

    build_2x2_rgb565(payload);
    clear_target(target, TEST_W, TEST_H, 0x0000U);

    /* Missing resource: NULL image -> false. */
    assert(!kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 2U, 2U, NULL, 255U));

    /* JPEG has no on-device decoder yet -> false, draws nothing. */
    memset(&jpeg, 0, sizeof(jpeg));
    jpeg.resource_id = 7U;
    jpeg.width = 2U;
    jpeg.height = 2U;
    jpeg.format = (uint8_t)KDP_RES_FMT_JPEG;
    jpeg.data = payload;
    jpeg.byte_length = sizeof(payload);
    assert(!kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 2U, 2U, &jpeg, 255U));
    assert(pixel_at(target, TEST_W, 0, 0) == 0x0000U);

    /* Truncated RGB565A payload (missing the alpha plane) -> false. */
    memset(&image, 0, sizeof(image));
    image.resource_id = 8U;
    image.width = 2U;
    image.height = 2U;
    image.format = (uint8_t)KDP_RES_FMT_RGB565A;
    image.data = payload;
    image.byte_length = 8U; /* needs 12 */
    assert(!kdp_images_blit(target, TEST_W, TEST_W, TEST_H, 0, 0, 2U, 2U, &image, 255U));
    assert(pixel_at(target, TEST_W, 0, 0) == 0x0000U);
}

static void test_store_register_lookup_evict(void) {
    uint8_t payload[8];
    kdp_image_t image;

    build_2x2_rgb565(payload);
    memset(&image, 0, sizeof(image));
    image.resource_id = 9U;
    image.width = 2U;
    image.height = 2U;
    image.format = (uint8_t)KDP_RES_FMT_RGB565;
    image.data = payload;
    image.byte_length = sizeof(payload);

    assert(kdp_image_store_lookup(9U) == NULL);
    assert(kdp_image_store_register(&image));
    assert(kdp_image_store_lookup(9U) != NULL);
    assert(kdp_image_store_lookup(9U)->width == 2U);

    /* Registering again replaces in place. */
    assert(kdp_image_store_register(&image));
    assert(kdp_image_store_lookup(9U) != NULL);

    assert(kdp_image_store_evict(9U));
    assert(kdp_image_store_lookup(9U) == NULL);
    assert(!kdp_image_store_evict(9U)); /* already gone */

    /* Invalid registrations are rejected. */
    image.data = NULL;
    assert(!kdp_image_store_register(&image));
}

int main(void) {
    test_rgb565_opaque_replaces_target();
    test_rgb565_scales_nearest_neighbour();
    test_rgb565_alpha_blends_in_channel_space();
    test_rgb565_alpha_0_and_255();
    test_rgb565a_per_pixel_alpha();
    test_clipping_and_offscreen();
    test_undecodable_draws_nothing();
    test_store_register_lookup_evict();
    printf("blit_decode: all tests passed\n");
    return 0;
}
