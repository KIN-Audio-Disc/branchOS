/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The KIN catalog: what is on this device, in a form the UI can use.
 *
 * Workflow this exists to serve:
 *
 *   1. plug in USB, the drive mounts
 *   2. drop .mp3 files into /MUSIC in Finder
 *   3. unplug or eject - the device rebuilds the catalog
 *
 * Step 3 is why the rebuild is triggered rather than continuous. While a host
 * holds the volume it owns every block and caches directory data, so the device
 * must not read the filesystem then, let alone write to it. usb_msc's ownership
 * handoff already decides when that window closes; this is what happens next.
 *
 * The scan walks /MUSIC, reads each file's ID3 tag, and writes fixed-size
 * records to /.kin/catalog.bin. Both halves are cheap: id3 streams with a few
 * hundred bytes of scratch, and a record is 320 bytes written once. A library
 * is scanned at the speed of the card, not the speed of its cover art, because
 * art is referenced rather than copied.
 *
 * The catalog lives under a dot directory so Finder does not show it. It is
 * derived data - deleting it costs nothing but a rescan.
 */
#ifndef AP510_KIN_CATALOG_H
#define AP510_KIN_CATALOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kin_catalog_format.h"

/* Where music is dropped, and where the catalog is kept. */
#define KIN_CATALOG_MUSIC_DIR "/MUSIC"
#define KIN_CATALOG_DIR "/.kin"
#define KIN_CATALOG_PATH KIN_CATALOG_DIR "/catalog.bin"

typedef enum {
    KIN_CATALOG_OK = 0,
    KIN_CATALOG_ERR_NO_VOLUME,
    KIN_CATALOG_ERR_NO_MUSIC_DIR,
    KIN_CATALOG_ERR_IO,
} kin_catalog_status_t;

/*
 * Rebuild from /MUSIC, replacing whatever was there.
 *
 * Creates /MUSIC on first run so the drive shows somewhere obvious to put
 * music rather than an empty root. Returns the number of tracks in `count`.
 */
kin_catalog_status_t kin_catalog_rebuild(uint32_t *count);

/* Tracks in the catalog as last built or opened. */
uint32_t kin_catalog_count(void);

/*
 * Read one record by index.
 *
 * O(1): records are fixed size, so this seeks straight to the one asked for
 * and reads 320 bytes. Nothing holds the catalog in memory.
 */
bool kin_catalog_get(uint32_t index, kin_catalog_record_t *out);

/* Open an existing catalog without rescanning, for use at boot. */
kin_catalog_status_t kin_catalog_open(void);

/* Generation counter, bumped on every rebuild. */
uint32_t kin_catalog_generation(void);

kin_catalog_status_t kin_catalog_last_status(void);

#endif
