/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Cover-art loader tests.
 *
 * The loader is a placeholder today (no JPEG decode), but the cache and
 * registration contract is real: fixed resource-id -> slot mapping, no-op
 * reloads, eviction, reset, and the on-device store entries.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cover_art.h"
#include "kdp_images.h"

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

int main(void) {
    test_load_registers_everywhere();
    test_reload_is_a_noop_and_reload_new_track_changes_pixels();
    test_evict_removes_from_both_sides();
    test_out_of_range_ids_are_rejected();
    test_all_slots_load_independently();
    printf("cover_art: all tests passed\n");
    return 0;
}
