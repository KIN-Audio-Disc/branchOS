/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ID3v2 tag reader.
 *
 * Deliberately knows nothing about files, FatFs, or this device. It reads
 * through a caller-supplied reader, which makes it portable, trivially
 * host-testable against an in-memory buffer, and reusable for any source that
 * can produce bytes at an offset.
 *
 *
 * Two decisions shape everything here
 * -----------------------------------
 *
 * It streams. An ID3 tag is often the largest part of an MP3's header - an
 * embedded cover can be megabytes - and this device has no room to hold one.
 * Frames are walked with a small fixed buffer and only the fields we want are
 * copied out, so peak memory is a few hundred bytes regardless of tag size.
 *
 * It does not extract cover art. `art_offset` and `art_length` say where the
 * picture lives inside the file, and nothing copies it. Art is large, needed
 * rarely, and needed in pieces - the KDP resource sender wants to ship it in
 * chunks anyway, so it can read those chunks straight out of the MP3 when
 * asked. Copying it into a catalog would duplicate the bulk of a music library
 * onto the same card it already lives on.
 *
 *
 * Coverage
 * --------
 *
 * ID3v2.2, v2.3 and v2.4, which between them cover essentially every MP3 in
 * circulation. Text is normalised to UTF-8 whatever the frame declares, so
 * callers never deal with encodings. A tag that is malformed, truncated, or
 * absent yields empty fields rather than an error: a library should show a file
 * with a bad tag under its filename, not refuse to list it.
 */
#ifndef AP510_ID3_H
#define AP510_ID3_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Text field size, in bytes of UTF-8 including the terminator.
 *
 * 64 holds any title that will fit on a 240 px panel with room to spare, and
 * three of them per track is the dominant cost of an in-memory catalog entry.
 * Longer values are truncated on a UTF-8 boundary rather than mid-sequence.
 */
#define ID3_TEXT_BYTES 64U

typedef enum {
    ID3_ART_NONE = 0,
    ID3_ART_JPEG,
    ID3_ART_PNG,
    ID3_ART_OTHER,
} id3_art_format_t;

/*
 * Random-access byte source.
 *
 * Returns the number of bytes actually read, which may be short at end of
 * input. Anything that can do that can feed this parser.
 */
typedef struct {
    size_t (*read)(void *context, uint32_t offset, void *buffer, size_t length);
    void *context;
} id3_reader_t;

typedef struct {
    char title[ID3_TEXT_BYTES];
    char artist[ID3_TEXT_BYTES];
    char album[ID3_TEXT_BYTES];

    uint16_t year;         /* 0 when absent or unparseable */
    uint16_t track_number; /* 0 when absent; "3/12" yields 3 */
    uint32_t duration_ms;  /* from TLEN when present, else 0 */

    /* Where the cover art is in the file. Never the art itself. */
    uint32_t art_offset;
    uint32_t art_length;
    id3_art_format_t art_format;

    /* Byte offset of the first audio frame, i.e. just past the tag. */
    uint32_t audio_offset;
} id3_tags_t;

/*
 * Read whatever is there.
 *
 * Always initialises `out`. Returns true if a well-formed ID3v2 tag was found
 * and walked, false if there was no tag or its header was unusable - in which
 * case `out` is still safe to use, with empty text and audio_offset 0.
 */
bool id3_parse(const id3_reader_t *reader, uint32_t size, id3_tags_t *out);

#endif
