/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN cover art loader.
 *
 * The bridge between a track's embedded art (catalog art_offset/art_length
 * pointing into the MP3) and the panel + the KDP mirror. A call to
 * cover_art_load() produces an RGB565 image under a KDP resource id and
 * registers it twice:
 *
 *   - kdp_image_store       the on-device store the panel BLITs from
 *   - kdp_resource_manager  the wire streamer that mirrors it over BLE
 *
 * Cache: four fixed slots, no malloc. resource ids COVER_ART_RESOURCE_BASE ..
 * + COVER_ART_CACHE_SLOTS map one-to-one onto the slots, so a caller that
 * wants "the tile at strip position P" simply uses base + P and the loader
 * never has to evict anyone else's art.
 *
 * TODAY this module is a stub: instead of a JPEG decoder it paints a
 * deterministic coloured placeholder derived from the catalog index, so every
 * track is distinguishable and the whole pipeline (store, mirror stream,
 * BLIT) is exercised end to end. The API is the real one, and the file-I/O
 * contract for the future decoder is fixed here:
 *
 *   The real decode path must run on the library task, because extracting
 *   art means f_lseek/f_read on the MP3 and FatFs is single-task. The
 *   placeholder path below touches no filesystem, so it is safe from the
 *   display task today; when JPEG decode lands, the coverflow must hand the
 *   catalog index to the library task instead of calling cover_art_load()
 *   itself.
 *
 * Freestanding C11, host-testable.
 */
#ifndef AP510_COVER_ART_H
#define AP510_COVER_ART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Fixed cache slots; each holds one decoded image. */
#define COVER_ART_CACHE_SLOTS 4U

/* Resource ids COVER_ART_RESOURCE_BASE .. +SLOTS-1 belong to cover art. */
#define COVER_ART_RESOURCE_BASE 100U

/* Source dimension of cover art, in pixels. The panel BLITs it up to
 * 120x120 with nearest-neighbour scaling; 64x64 keeps the four static
 * buffers at 32 KiB total. */
#define COVER_ART_DIM 64U

/* LODs offered to the wire streamer. One (the full image) is enough for
 * the stub; a real decoder would add a thumbnail LOD 0. */
#define COVER_ART_LOD_COUNT 1U

/* What a caller needs to know about a loaded cover. */
typedef struct {
    uint16_t resource_id;
    uint16_t width;
    uint16_t height;
    uint8_t lod_count;
    bool in_use;
} cover_art_slot_t;

/*
 * Load (or refresh) the art for `catalog_index` under `resource_id`.
 *
 * `resource_id` must be in [COVER_ART_RESOURCE_BASE,
 * COVER_ART_RESOURCE_BASE + COVER_ART_CACHE_SLOTS); the slot is derived from
 * it, so the same id always maps to the same buffer. Loading a track into an
 * id that already holds that track is a no-op. Returns false only for an
 * out-of-range id.
 *
 * Display-task safe today (no filesystem); see the header note.
 */
bool cover_art_load(uint32_t catalog_index, uint16_t resource_id);

/*
 * Decode a JPEG image into a cover art slot.
 *
 * `jpeg_data`/`jpeg_size` is raw JPEG bytes (e.g. from an APIC tag read from
 * the MP3 by the library task). The JPEG is decoded to RGB565, scaled to
 * COVER_ART_DIM × COVER_ART_DIM, and registered with the image store and
 * resource manager.
 *
 * Must run on the library task (filesystem I/O context) or on the host
 * test. If the slot already holds this catalog_index, the decode is skipped.
 *
 * Returns false on decode failure or out-of-range resource_id.
 */
bool cover_art_decode_jpeg(uint32_t catalog_index, uint16_t resource_id, const uint8_t *jpeg_data,
                           size_t jpeg_size);

/* Drop a slot: unregister from the store and stop streaming it. */
void cover_art_evict(uint16_t resource_id);

/* The slot for a resource id, or NULL when not loaded. */
const cover_art_slot_t *cover_art_lookup(uint16_t resource_id);

/* Drop every slot and the registered wire resource. Call on the display task
 * when the track list is rebuilt, so stale art cannot linger. */
void cover_art_reset(void);

#endif
