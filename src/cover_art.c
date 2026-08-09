/* SPDX-License-Identifier: BSD-3-Clause */
#include "cover_art.h"

#include <string.h>

#include "display_service.h"
#include "kdp_images.h"
#include "kdp_jpeg_decode.h"
#include "kdp_protocol.h"

/*
 * One cache slot. The public cover_art_slot_t is the metadata head; the
 * pixel buffer and the registration records that reference it live next to it
 * so a slot owns everything it points at. The store and the resource manager
 * keep POINTERS to slot->pixels / slot->lods, never copies, which is safe
 * because the slot memory is static and outlives both.
 */
typedef struct {
    cover_art_slot_t meta;
    uint32_t catalog_index; /* which track this slot currently holds */
    uint16_t pixels[COVER_ART_DIM * COVER_ART_DIM];
    kdp_image_t image;
    kdp_resource_job_t lods[COVER_ART_LOD_COUNT];
} cover_art_slot_impl_t;

static cover_art_slot_impl_t s_slots[COVER_ART_CACHE_SLOTS];

/* Resource id whose chain is currently registered with the wire manager
 * (display_service's single resource slot). 0 = nothing registered. */
static uint16_t s_streamed_resource_id;

static cover_art_slot_impl_t *slot_for_resource(uint16_t resource_id) {
    if (resource_id < COVER_ART_RESOURCE_BASE ||
        resource_id >= COVER_ART_RESOURCE_BASE + COVER_ART_CACHE_SLOTS) {
        return NULL;
    }
    return &s_slots[resource_id - COVER_ART_RESOURCE_BASE];
}

/* Lighten or darken an RGB565 pixel by a small per-channel offset. */
static uint16_t mix_rgb565(uint16_t base, int32_t delta) {
    int32_t r = (int32_t)((base >> 11) & 0x1FU) + delta;
    int32_t g = (int32_t)((base >> 5) & 0x3FU) + delta;
    int32_t b = (int32_t)(base & 0x1FU) + delta;

    if (r < 0)
        r = 0;
    if (r > 31)
        r = 31;
    if (g < 0)
        g = 0;
    if (g > 63)
        g = 63;
    if (b < 0)
        b = 0;
    if (b > 31)
        b = 31;
    return (uint16_t)(((uint16_t)r << 11) | ((uint16_t)g << 5) | (uint16_t)b);
}

/*
 * Paint the stub cover: a base colour keyed by the catalog index, a diagonal
 * band whose offset also derives from the index (so no two tracks in a
 * neighbourly run look alike), and a darker border. Integer-only, fills the
 * whole buffer, deterministic.
 */
static void generate_placeholder(uint16_t *pixels, uint32_t seed) {
    /* Well-separated hues; two adjacent seeds always differ after the band
     * and border arithmetic. */
    static const uint32_t kPalette[8] = {0xF5F7FAFFU, 0x36D6FFFFU, 0xFF6B8AFFU, 0xFFD166FFU,
                                         0x7CE8B0FFU, 0xB79BFFFFU, 0xFF9F45FFU, 0x6C7DFFFFU};
    const uint16_t base = kdp_rgb565_from_rgba8888(kPalette[seed % 8U]);
    const int32_t band_offset = (int32_t)((seed / 8U) % 16U);
    const uint32_t last = COVER_ART_DIM - 1U;
    uint32_t y;

    for (y = 0; y < COVER_ART_DIM; ++y) {
        uint32_t x;
        for (x = 0; x < COVER_ART_DIM; ++x) {
            uint16_t colour = base;

            if ((((int32_t)x + (int32_t)y + band_offset) % 16) < 4) {
                colour = mix_rgb565(colour, 8);
            }
            if (x < 2U || y < 2U || x >= last - 1U || y >= last - 1U) {
                colour = mix_rgb565(colour, -12);
            }
            pixels[y * COVER_ART_DIM + x] = colour;
        }
    }
}

bool cover_art_load(uint32_t catalog_index, uint16_t resource_id) {
    cover_art_slot_impl_t *slot = slot_for_resource(resource_id);

    if (slot == NULL) {
        return false;
    }
    if (slot->meta.in_use && slot->meta.resource_id == resource_id &&
        slot->catalog_index == catalog_index) {
        /* Already holding this track's art: keep the store/manager pointers
         * stable and avoid churning the wire stream on every frame. */
        return true;
    }

    generate_placeholder(slot->pixels, catalog_index);

    slot->catalog_index = catalog_index;
    slot->meta.resource_id = resource_id;
    slot->meta.width = COVER_ART_DIM;
    slot->meta.height = COVER_ART_DIM;
    slot->meta.lod_count = COVER_ART_LOD_COUNT;
    slot->meta.in_use = true;

    slot->image.resource_id = resource_id;
    slot->image.width = COVER_ART_DIM;
    slot->image.height = COVER_ART_DIM;
    slot->image.format = (uint8_t)KDP_RES_FMT_RGB565;
    slot->image.data = (const uint8_t *)slot->pixels;
    slot->image.byte_length = (uint32_t)sizeof(slot->pixels);

    slot->lods[0].resource_id = resource_id;
    slot->lods[0].kind = (uint8_t)KDP_RES_KIND_IMAGE;
    slot->lods[0].lod = KDP_LOD_FULL;
    slot->lods[0].width = COVER_ART_DIM;
    slot->lods[0].height = COVER_ART_DIM;
    slot->lods[0].format = (uint8_t)KDP_RES_FMT_RGB565;
    slot->lods[0].data = (const uint8_t *)slot->pixels;
    slot->lods[0].byte_length = (uint32_t)sizeof(slot->pixels);
    slot->lods[0].crc32 = 0U; /* computed by the sender when a client connects */

    (void)kdp_image_store_register(&slot->image);
    (void)display_service_resource_register(slot->lods, COVER_ART_LOD_COUNT);
    s_streamed_resource_id = resource_id;
    return true;
}

void cover_art_evict(uint16_t resource_id) {
    cover_art_slot_impl_t *slot = slot_for_resource(resource_id);

    if (slot == NULL || !slot->meta.in_use) {
        return;
    }
    if (s_streamed_resource_id == resource_id) {
        display_service_resource_clear();
        s_streamed_resource_id = 0U;
    }
    (void)kdp_image_store_evict(resource_id);
    slot->meta.in_use = false;
    slot->catalog_index = 0U;
}

const cover_art_slot_t *cover_art_lookup(uint16_t resource_id) {
    const cover_art_slot_impl_t *slot = slot_for_resource(resource_id);

    if (slot == NULL || !slot->meta.in_use) {
        return NULL;
    }
    return &slot->meta;
}

void cover_art_reset(void) {
    size_t i;

    for (i = 0; i < COVER_ART_CACHE_SLOTS; ++i) {
        if (s_slots[i].meta.in_use) {
            (void)kdp_image_store_evict(s_slots[i].meta.resource_id);
        }
        s_slots[i].meta.in_use = false;
        s_slots[i].catalog_index = 0U;
    }
    display_service_resource_clear();
    s_streamed_resource_id = 0U;
}

bool cover_art_decode_jpeg(uint32_t catalog_index, uint16_t resource_id,
                           const uint8_t *jpeg_data, size_t jpeg_size) {
    cover_art_slot_impl_t *slot = slot_for_resource(resource_id);
    jpeg_info_t info;

    if (slot == NULL || jpeg_data == NULL || jpeg_size == 0U) {
        return false;
    }

    /* Already holding this track's art — no need to re-decode. */
    if (slot->meta.in_use && slot->catalog_index == catalog_index) {
        return true;
    }

    /* Decode the JPEG into the slot's pixel buffer at COVER_ART_DIM ×
     * COVER_ART_DIM. The decoder handles native-size and scaling; when
     * target_w/h are 0 it decodes at the JPEG's native size and we rely on
     * the decoder's nearest-neighbour downscale. */
    if (!kdp_jpeg_decode(jpeg_data, jpeg_size, slot->pixels,
                         (uint16_t)COVER_ART_DIM, (uint16_t)COVER_ART_DIM,
                         (uint16_t)COVER_ART_DIM, &info)) {
        /* JPEG decode failed — fall back to placeholder. */
        generate_placeholder(slot->pixels, catalog_index);
    }

    slot->catalog_index = catalog_index;
    slot->meta.resource_id = resource_id;
    slot->meta.width = COVER_ART_DIM;
    slot->meta.height = COVER_ART_DIM;
    slot->meta.lod_count = COVER_ART_LOD_COUNT;
    slot->meta.in_use = true;

    slot->image.resource_id = resource_id;
    slot->image.width = COVER_ART_DIM;
    slot->image.height = COVER_ART_DIM;
    slot->image.format = (uint8_t)KDP_RES_FMT_RGB565;
    slot->image.data = (const uint8_t *)slot->pixels;
    slot->image.byte_length = (uint32_t)sizeof(slot->pixels);

    slot->lods[0].resource_id = resource_id;
    slot->lods[0].kind = (uint8_t)KDP_RES_KIND_IMAGE;
    slot->lods[0].lod = KDP_LOD_FULL;
    slot->lods[0].width = COVER_ART_DIM;
    slot->lods[0].height = COVER_ART_DIM;
    slot->lods[0].format = (uint8_t)KDP_RES_FMT_RGB565;
    slot->lods[0].data = (const uint8_t *)slot->pixels;
    slot->lods[0].byte_length = (uint32_t)sizeof(slot->pixels);
    slot->lods[0].crc32 = 0U;

    (void)kdp_image_store_register(&slot->image);
    (void)display_service_resource_register(slot->lods, COVER_ART_LOD_COUNT);
    s_streamed_resource_id = resource_id;
    return true;
}
