/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Cover-art loader tests.
 *
 * The cache and registration contract: fixed resource-id -> slot mapping,
 * no-op reloads, eviction, reset, and the on-device store entries. The JPEG
 * decode path runs through the owned lib-jpeg C ABI (ADR 0005) against a real
 * baseline cover from the pinned kin-audio fixture tree, and a corrupt input
 * falls back to the deterministic placeholder instead of refusing the slot.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cover_art.h"
#include "kdp_images.h"
#include "lib_jpeg.h"

#ifndef COVER_ART_JPEG_FIXTURE
#error "COVER_ART_JPEG_FIXTURE must name the pinned baseline cover fixture"
#endif

static uint16_t pixel_at(const uint8_t *rgb565, uint32_t x, uint32_t y) {
    const uint32_t index = (y * COVER_ART_DIM + x) * 2U;
    return (uint16_t)((uint16_t)rgb565[index] | ((uint16_t)rgb565[index + 1U] << 8));
}

static void test_load_registers_everywhere(void) {
    const kdp_image_t *image;
    const cover_art_slot_t *slot;

    cover_art_reset();

    assert(cover_art_load(3U, COVER_ART_RESOURCE_BASE + 0U));
    slot = cover_art_lookup(COVER_ART_RESOURCE_BASE + 0U);
    assert(slot != NULL);
    assert(slot->in_use);
    assert(slot->resource_id == COVER_ART_RESOURCE_BASE + 0U);
    assert(slot->width == COVER_ART_DIM);
    assert(slot->height == COVER_ART_DIM);
    assert(slot->lod_count == COVER_ART_LOD_COUNT);

    /* The on-device store sees it too, with a valid RGB565 payload. */
    image = kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 0U);
    assert(image != NULL);
    assert(image->format == (uint8_t)KDP_RES_FMT_RGB565);
    assert(image->width == COVER_ART_DIM);
    assert(image->height == COVER_ART_DIM);
    assert(image->byte_length == COVER_ART_DIM * COVER_ART_DIM * 2U);
    assert(pixel_at(image->data, 32, 32) != 0U); /* non-black placeholder */
}

static void test_reload_is_a_noop_and_reload_new_track_changes_pixels(void) {
    const kdp_image_t *image;
    uint16_t before;

    cover_art_reset();
    assert(cover_art_load(1U, COVER_ART_RESOURCE_BASE + 1U));
    image = kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 1U);
    assert(image != NULL);
    before = pixel_at(image->data, 32, 32);

    /* Loading the same track into the same slot changes nothing (the store
     * and manager pointers stay stable, so the wire stream is not churned). */
    assert(cover_art_load(1U, COVER_ART_RESOURCE_BASE + 1U));
    image = kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 1U);
    assert(pixel_at(image->data, 32, 32) == before);

    /* A different track repaints the buffer, so the cover follows the track. */
    assert(cover_art_load(2U, COVER_ART_RESOURCE_BASE + 1U));
    image = kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 1U);
    assert(pixel_at(image->data, 32, 32) != before);
}

static void test_evict_removes_from_both_sides(void) {
    cover_art_reset();
    assert(cover_art_load(0U, COVER_ART_RESOURCE_BASE + 0U));
    assert(cover_art_lookup(COVER_ART_RESOURCE_BASE + 0U) != NULL);
    assert(kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 0U) != NULL);

    cover_art_evict(COVER_ART_RESOURCE_BASE + 0U);
    assert(cover_art_lookup(COVER_ART_RESOURCE_BASE + 0U) == NULL);
    assert(kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 0U) == NULL);

    /* Evicting an absent id is a no-op. */
    cover_art_evict(COVER_ART_RESOURCE_BASE + 0U);
}

static void test_out_of_range_ids_are_rejected(void) {
    cover_art_reset();

    assert(!cover_art_load(0U, COVER_ART_RESOURCE_BASE - 1U));
    assert(!cover_art_load(0U, COVER_ART_RESOURCE_BASE + COVER_ART_CACHE_SLOTS));
    assert(cover_art_lookup(COVER_ART_RESOURCE_BASE - 1U) == NULL);
}

static void test_all_slots_load_independently(void) {
    uint16_t rid;
    uint32_t i;

    cover_art_reset();
    for (i = 0; i < COVER_ART_CACHE_SLOTS; ++i) {
        rid = (uint16_t)(COVER_ART_RESOURCE_BASE + i);
        assert(cover_art_load(i + 10U, rid));
        assert(cover_art_lookup(rid) != NULL);
        assert(kdp_image_store_lookup(rid) != NULL);
    }

    cover_art_reset();
    for (i = 0; i < COVER_ART_CACHE_SLOTS; ++i) {
        rid = (uint16_t)(COVER_ART_RESOURCE_BASE + i);
        assert(cover_art_lookup(rid) == NULL);
        assert(kdp_image_store_lookup(rid) == NULL);
    }
}

static uint8_t *read_fixture(const char *path, size_t *size_out) {
    FILE *file = fopen(path, "rb");
    long length;
    uint8_t *bytes;

    assert(file != NULL);
    assert(fseek(file, 0L, SEEK_END) == 0);
    length = ftell(file);
    assert(length > 100L);
    assert(fseek(file, 0L, SEEK_SET) == 0);
    bytes = malloc((size_t)length);
    assert(bytes != NULL);
    assert(fread(bytes, 1U, (size_t)length, file) == (size_t)length);
    assert(fclose(file) == 0);
    *size_out = (size_t)length;
    return bytes;
}

static void test_decode_jpeg_through_owned_lib_jpeg(void) {
    const kdp_image_t *image;
    const cover_art_slot_t *slot;
    lib_jpeg_info_t info;
    size_t jpeg_size = 0U;
    uint8_t *jpeg = read_fixture(COVER_ART_JPEG_FIXTURE, &jpeg_size);
    uint32_t nonzero = 0U;
    uint16_t decoded_centre;
    uint8_t broken[64];

    /* The fixture is a real 400x400 baseline JPEG from the pinned tree. */
    assert(lib_jpeg_info(jpeg, jpeg_size, &info));
    assert(info.width == 400U);
    assert(info.height == 400U);
    assert(info.components == 3U);

    cover_art_reset();
    assert(cover_art_decode_jpeg(7U, COVER_ART_RESOURCE_BASE + 2U, jpeg, jpeg_size));
    slot = cover_art_lookup(COVER_ART_RESOURCE_BASE + 2U);
    assert(slot != NULL && slot->in_use);
    assert(slot->width == COVER_ART_DIM && slot->height == COVER_ART_DIM);

    image = kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 2U);
    assert(image != NULL);
    assert(image->format == (uint8_t)KDP_RES_FMT_RGB565);
    assert(image->byte_length == COVER_ART_DIM * COVER_ART_DIM * 2U);
    for (uint32_t i = 0U; i < COVER_ART_DIM * COVER_ART_DIM; i++) {
        if (pixel_at(image->data, i % COVER_ART_DIM, i / COVER_ART_DIM) != 0U) {
            nonzero++;
        }
    }
    assert(nonzero > (COVER_ART_DIM * COVER_ART_DIM * 3U) / 4U);
    decoded_centre = pixel_at(image->data, COVER_ART_DIM / 2U, COVER_ART_DIM / 2U);

    /* The same track in the same slot is a no-op (pixels stay put). */
    assert(cover_art_decode_jpeg(7U, COVER_ART_RESOURCE_BASE + 2U, jpeg, jpeg_size));
    image = kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 2U);
    assert(image != NULL);
    assert(pixel_at(image->data, COVER_ART_DIM / 2U, COVER_ART_DIM / 2U) == decoded_centre);

    /* Corrupt bytes take the named fallback: the slot still exists and holds
     * the deterministic placeholder rather than a partially decoded image. */
    memset(broken, 0xA5, sizeof(broken));
    assert(cover_art_decode_jpeg(8U, COVER_ART_RESOURCE_BASE + 2U, broken, sizeof(broken)));
    slot = cover_art_lookup(COVER_ART_RESOURCE_BASE + 2U);
    assert(slot != NULL && slot->in_use);
    image = kdp_image_store_lookup(COVER_ART_RESOURCE_BASE + 2U);
    assert(image != NULL);
    assert(pixel_at(image->data, 32U, 32U) != 0U);

    /* Out-of-range ids and empty input are still refused. */
    assert(!cover_art_decode_jpeg(8U, COVER_ART_RESOURCE_BASE - 1U, jpeg, jpeg_size));
    assert(!cover_art_decode_jpeg(8U, COVER_ART_RESOURCE_BASE + 2U, NULL, jpeg_size));
    assert(!cover_art_decode_jpeg(8U, COVER_ART_RESOURCE_BASE + 2U, jpeg, 0U));

    free(jpeg);
}

int main(void) {
    test_load_registers_everywhere();
    test_reload_is_a_noop_and_reload_new_track_changes_pixels();
    test_evict_removes_from_both_sides();
    test_out_of_range_ids_are_rejected();
    test_all_slots_load_independently();
    test_decode_jpeg_through_owned_lib_jpeg();
    printf("cover_art: all tests passed\n");
    return 0;
}
