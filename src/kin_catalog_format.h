/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * On-disk layout of the KIN catalog.
 *
 * Split from the code that reads and writes it for the same reason
 * bond_store_format is split from bond_store: a byte layout with no I/O in it
 * can be tested exhaustively on the host, and a format bug then cannot hide
 * behind a filesystem.
 *
 *
 * Why a catalog exists at all
 * ---------------------------
 *
 * Parsing ID3 out of every MP3 takes a seek and several reads per file. Doing
 * that at boot would make start-up scale with library size, and doing it to
 * draw a frame is out of the question. The catalog is the answer to "what is on
 * this device" in a form the UI can use directly.
 *
 *
 * Shape
 * -----
 *
 * A 32-byte header followed by fixed-size records. Fixed size is the whole
 * point: record N lives at HEADER + N * RECORD, so the device seeks straight to
 * the track it needs and reads 320 bytes. Nothing is parsed, nothing is
 * scanned, and the catalog never has to be held in memory - which matters when
 * the card is 7.8 GB and the RAM is not.
 *
 * Every field is little-endian and explicitly serialised rather than being a
 * struct written raw. That costs a few lines and buys a format that does not
 * depend on this compiler's padding, which is what makes the host tests
 * meaningful.
 *
 * Cover art is referenced, never stored: art_offset and art_length point into
 * the MP3 itself. See src/id3.h for why.
 */
#ifndef AP510_KIN_CATALOG_FORMAT_H
#define AP510_KIN_CATALOG_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "id3.h"

/* >>> GENERATED from tools/catalog_format.py — do not edit by hand. */
/*
 * The KIN catalog layout constants (magic, header/record sizes, field
 * offsets) are generated from tools/catalog_format.py - the single
 * source shared by this header, src/kin_catalog_format.c, the desktop
 * tooling and tools/kin_sync.py. Regenerate with:
 *
 *     python3 tools/gen_kdp_tables.py
 *
 * KINCAT magic + 32-byte header / 320-byte record layout, frozen
 * (live on-wire/on-disk protocol; nothing here may change without a
 * format bump).
 */
#define KIN_CATALOG_MAGIC "KINCAT"
#define KIN_CATALOG_MAGIC_BYTES 6U
#define KIN_CATALOG_VERSION 1U
#define KIN_CATALOG_HEADER_BYTES 32U
#define KIN_CATALOG_RECORD_BYTES 320U
#define KIN_CATALOG_PATH_BYTES 100U
#define KIN_CATALOG_TEXT_BYTES 64U

/* Header field offsets (little-endian, zero-based). */
#define KIN_CATALOG_HDR_VERSION_OFFSET 6U
#define KIN_CATALOG_HDR_RECORD_BYTES_OFFSET 8U
#define KIN_CATALOG_HDR_RECORD_COUNT_OFFSET 12U
#define KIN_CATALOG_HDR_GENERATION_OFFSET 16U

/* Record field offsets (little-endian, zero-based). */
#define KIN_CATALOG_REC_ID_OFFSET 0U
#define KIN_CATALOG_REC_DURATION_MS_OFFSET 4U
#define KIN_CATALOG_REC_AUDIO_OFFSET_OFFSET 8U
#define KIN_CATALOG_REC_ART_OFFSET_OFFSET 12U
#define KIN_CATALOG_REC_ART_LENGTH_OFFSET 16U
#define KIN_CATALOG_REC_YEAR_OFFSET 20U
#define KIN_CATALOG_REC_TRACK_NUMBER_OFFSET 22U
#define KIN_CATALOG_REC_ART_FORMAT_OFFSET 24U
#define KIN_CATALOG_REC_FLAGS_OFFSET 25U
#define KIN_CATALOG_REC_PATH_OFFSET 28U
#define KIN_CATALOG_REC_TITLE_OFFSET 128U
#define KIN_CATALOG_REC_ARTIST_OFFSET 192U
#define KIN_CATALOG_REC_ALBUM_OFFSET 256U
/* <<< END GENERATED (tools/catalog_format.py) */

typedef struct {
    uint32_t id; /* stable hash of the path; survives reordering */
    uint32_t duration_ms;
    uint32_t audio_offset; /* first MPEG frame, past the tag */
    uint32_t art_offset;   /* into the MP3; 0 when there is no art */
    uint32_t art_length;
    uint16_t year;
    uint16_t track_number;
    uint8_t art_format; /* id3_art_format_t */
    uint8_t flags;      /* reserved; zero today */

    char path[KIN_CATALOG_PATH_BYTES];
    char title[ID3_TEXT_BYTES];
    char artist[ID3_TEXT_BYTES];
    char album[ID3_TEXT_BYTES];
} kin_catalog_record_t;

typedef struct {
    uint16_t version;
    uint16_t record_bytes;
    uint32_t record_count;
    uint32_t generation; /* bumped on every rebuild */
} kin_catalog_header_t;

/*
 * Encode and decode. Both directions validate, because a catalog is read back
 * after a power cycle and after a host has had write access to the card - so
 * "the bytes are what we wrote" is an assumption, not a fact.
 */
void kin_catalog_encode_header(const kin_catalog_header_t *header,
                               uint8_t out[KIN_CATALOG_HEADER_BYTES]);
bool kin_catalog_decode_header(const uint8_t in[KIN_CATALOG_HEADER_BYTES],
                               kin_catalog_header_t *out);

void kin_catalog_encode_record(const kin_catalog_record_t *record,
                               uint8_t out[KIN_CATALOG_RECORD_BYTES]);
bool kin_catalog_decode_record(const uint8_t in[KIN_CATALOG_RECORD_BYTES],
                               kin_catalog_record_t *out);

/*
 * Stable identifier for a track, derived from its path.
 *
 * Deriving it rather than assigning a counter means the id survives a rebuild:
 * add one file and every other track keeps the id the client already knows,
 * so a selection or a queue does not silently point somewhere else.
 */
uint32_t kin_catalog_id_for_path(const char *path);

#endif
