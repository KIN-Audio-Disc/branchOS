/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * On-disk layout of the KIN mixtape store.
 *
 * Split from the store for the same reason bond_store_format is split from
 * bond_store and kin_catalog_format from the catalog reader: a byte layout
 * with no I/O in it can be tested exhaustively on the host, and a format bug
 * then cannot hide behind a filesystem.
 *
 * Three files, each a 32-byte self-describing header followed by fixed-size
 * records (HEAVEN.md §5):
 *
 *   mixtape_headers.bin   file header + N x mixtape_header_t (128 B each)
 *   mixtape_entries.bin   file header + M x mixtape_entry_t (16 B each)
 *   mixtape_notes.bin     file header + AP510_MIXTAPE_MAX fixed note slots
 *
 * Every field is little-endian and explicitly serialised rather than a struct
 * written raw, so the format does not depend on this compiler's padding.
 * Encode zero-pads; decode rejects nonzero reserved bytes so a future reader
 * can assign meaning to reserved space without breaking old encoders.
 *
 * Note offsets in the header are relative to the notes DATA region (i.e. past
 * the notes file's 32-byte file header), so decode never needs to know where
 * the file header sits.
 */
#ifndef AP510_MIXTAPE_FORMAT_H
#define AP510_MIXTAPE_FORMAT_H

#include <stdbool.h>
#include <stdint.h>

#include "mixtape.h"

#define MIXTAPE_MAGIC "KINMIX"
#define MIXTAPE_MAGIC_BYTES 6U
#define MIXTAPE_FORMAT_VERSION 1U

#define MIXTAPE_FILE_HEADER_BYTES 32U
#define MIXTAPE_HEADER_BYTES 128U
#define MIXTAPE_ENTRY_BYTES 16U
#define MIXTAPE_NOTE_SLOT_BYTES AP510_MIXTAPE_NOTE_MAX

/* Zero value is never a valid mixtape id (ids are monotonic from 1). */
#define MIXTAPE_ID_NONE 0U

typedef struct {
    uint16_t version;
    uint16_t record_bytes;
    uint32_t record_count;  /* number of fixed-size records (notes: slots) */
    uint32_t generation;    /* bumped on every commit */
    uint32_t next_id;       /* monotonic mixtape id counter (headers file) */
} mixtape_file_header_t;

/* Encode / decode the 32-byte file header. Decode validates magic+version. */
void mixtape_encode_file_header(const mixtape_file_header_t *header,
                                uint8_t out[MIXTAPE_FILE_HEADER_BYTES]);
bool mixtape_decode_file_header(const uint8_t in[MIXTAPE_FILE_HEADER_BYTES],
                                mixtape_file_header_t *out);

/* Encode / decode one mixtape header record (128 bytes). */
void mixtape_encode_header(const mixtape_header_t *header,
                           uint8_t out[MIXTAPE_HEADER_BYTES]);
bool mixtape_decode_header(const uint8_t in[MIXTAPE_HEADER_BYTES],
                           mixtape_header_t *out);

/* Encode / decode one mixtape entry record (16 bytes). */
void mixtape_encode_entry(const mixtape_entry_t *entry,
                          uint8_t out[MIXTAPE_ENTRY_BYTES]);
bool mixtape_decode_entry(const uint8_t in[MIXTAPE_ENTRY_BYTES],
                          mixtape_entry_t *out);

#endif
