/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The parser reads through a callback precisely so it can be tested like this:
 * against tags built byte by byte in memory, with no filesystem and no device.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "id3.h"

/* ---- in-memory reader --------------------------------------------------- */

typedef struct {
    const uint8_t *bytes;
    size_t size;
} memory_source_t;

static size_t memory_read(void *context, uint32_t offset, void *buffer, size_t length) {
    const memory_source_t *source = context;

    if (offset >= source->size) {
        return 0U;
    }
    size_t available = source->size - offset;
    if (length > available) {
        length = available;
    }
    memcpy(buffer, source->bytes + offset, length);
    return length;
}

/* ---- tag construction --------------------------------------------------- */

typedef struct {
    uint8_t bytes[4096];
    size_t size;
} builder_t;

static void put(builder_t *b, const void *data, size_t length) {
    memcpy(b->bytes + b->size, data, length);
    b->size += length;
}

static void put_syncsafe(builder_t *b, uint32_t value) {
    const uint8_t encoded[4] = {
        (uint8_t)((value >> 21) & 0x7FU),
        (uint8_t)((value >> 14) & 0x7FU),
        (uint8_t)((value >> 7) & 0x7FU),
        (uint8_t)(value & 0x7FU),
    };
    put(b, encoded, sizeof(encoded));
}

static void put_be32(builder_t *b, uint32_t value) {
    const uint8_t encoded[4] = {
        (uint8_t)(value >> 24),
        (uint8_t)(value >> 16),
        (uint8_t)(value >> 8),
        (uint8_t)value,
    };
    put(b, encoded, sizeof(encoded));
}

/* Begin a v2.3 or v2.4 tag; the size is patched in by finish_tag(). */
static void begin_tag(builder_t *b, uint8_t major, uint8_t flags) {
    b->size = 0U;
    put(b, "ID3", 3);
    const uint8_t version[3] = {major, 0U, flags};
    put(b, version, sizeof(version));
    put_syncsafe(b, 0U);
}

static void finish_tag(builder_t *b) {
    const uint32_t body = (uint32_t)(b->size - 10U);
    const uint8_t encoded[4] = {
        (uint8_t)((body >> 21) & 0x7FU),
        (uint8_t)((body >> 14) & 0x7FU),
        (uint8_t)((body >> 7) & 0x7FU),
        (uint8_t)(body & 0x7FU),
    };
    memcpy(b->bytes + 6, encoded, sizeof(encoded));
}

/* One text frame, payload = encoding byte followed by `text`. */
static void put_text_frame(builder_t *b, uint8_t major, const char *id, uint8_t encoding,
                           const void *text, size_t text_length) {
    put(b, id, 4);
    const uint32_t size = (uint32_t)(text_length + 1U);
    if (major == 4U) {
        put_syncsafe(b, size);
    } else {
        put_be32(b, size);
    }
    const uint8_t no_flags[2] = {0U, 0U};
    put(b, no_flags, sizeof(no_flags));
    put(b, &encoding, 1U);
    put(b, text, text_length);
}

static id3_reader_t reader_for(memory_source_t *source, const builder_t *b) {
    source->bytes = b->bytes;
    source->size = b->size;
    const id3_reader_t reader = {.read = memory_read, .context = source};
    return reader;
}

/* ---- tests -------------------------------------------------------------- */

static void test_no_tag_is_not_an_error(void) {
    const uint8_t raw[] = {0xFF, 0xFB, 0x90, 0x00, 0, 0, 0, 0, 0, 0, 0, 0};
    memory_source_t source = {raw, sizeof(raw)};
    const id3_reader_t reader = {.read = memory_read, .context = &source};
    id3_tags_t tags;

    /* An MP3 with no tag is ordinary, so the fields must still be usable. */
    assert(!id3_parse(&reader, sizeof(raw), &tags));
    assert(tags.title[0] == '\0');
    assert(tags.artist[0] == '\0');
    assert(tags.art_length == 0U);
}

static void test_v23_latin1_text(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, "Collision Data", 14U);
    put_text_frame(&b, 3U, "TPE1", 0x00U, "Iglooghost", 10U);
    put_text_frame(&b, 3U, "TALB", 0x00U, "Lei Line Eon", 12U);
    put_text_frame(&b, 3U, "TRCK", 0x00U, "3/12", 4U);
    put_text_frame(&b, 3U, "TYER", 0x00U, "2021", 4U);
    finish_tag(&b);

    memory_source_t source;
    const id3_reader_t reader = reader_for(&source, &b);
    id3_tags_t tags;

    assert(id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "Collision Data") == 0);
    assert(strcmp(tags.artist, "Iglooghost") == 0);
    assert(strcmp(tags.album, "Lei Line Eon") == 0);
    /* "3/12" is a track number and a total, not a fraction. */
    assert(tags.track_number == 3U);
    assert(tags.year == 2021U);
    assert(tags.audio_offset == b.size);
}

/*
 * v2.4 sizes frames syncsafe where v2.3 uses plain big-endian. Getting this
 * wrong parses the first frame correctly and every later one from the wrong
 * offset, so the second frame is the one that proves it.
 */
static void test_v24_syncsafe_frame_sizes(void) {
    builder_t b;
    begin_tag(&b, 4U, 0U);
    put_text_frame(&b, 4U, "TIT2", 0x03U, "Mean2U", 6U);
    put_text_frame(&b, 4U, "TPE1", 0x03U, "MAEHEM", 6U);
    finish_tag(&b);

    memory_source_t source;
    const id3_reader_t reader = reader_for(&source, &b);
    id3_tags_t tags;

    assert(id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "Mean2U") == 0);
    assert(strcmp(tags.artist, "MAEHEM") == 0);
}

static void test_utf16_with_bom_both_endians(void) {
    /* "AB" little-endian with BOM, then "CD" big-endian with BOM. */
    const uint8_t little[] = {0xFF, 0xFE, 'A', 0x00, 'B', 0x00};
    const uint8_t big[] = {0xFE, 0xFF, 0x00, 'C', 0x00, 'D'};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x01U, little, sizeof(little));
    put_text_frame(&b, 3U, "TPE1", 0x01U, big, sizeof(big));
    finish_tag(&b);

    memory_source_t source;
    const id3_reader_t reader = reader_for(&source, &b);
    id3_tags_t tags;

    assert(id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "AB") == 0);
    assert(strcmp(tags.artist, "CD") == 0);
}

/* Non-ASCII must survive as UTF-8, since that is what the panel and BLE want. */
static void test_utf16_non_ascii_becomes_utf8(void) {
    /* U+00C6 (AE ligature) then 'M', little-endian with BOM. */
    const uint8_t text[] = {0xFF, 0xFE, 0xC6, 0x00, 'M', 0x00};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x01U, text, sizeof(text));
    finish_tag(&b);

    memory_source_t source;
    const id3_reader_t reader = reader_for(&source, &b);
    id3_tags_t tags;

    assert(id3_parse(&reader, (uint32_t)b.size, &tags));
    /* U+00C6 encodes as C3 86 in UTF-8. */
    assert((uint8_t)tags.title[0] == 0xC3U);
    assert((uint8_t)tags.title[1] == 0x86U);
    assert(tags.title[2] == 'M');
    assert(tags.title[3] == '\0');
}

/*
 * The point of the whole design: art is located, never copied. The offset must
 * land exactly on the first image byte, past MIME, type and description.
 */
static void test_apic_is_located_not_copied(void) {
    const uint8_t image[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x11, 0x22, 0x33, 0x44};

    builder_t b;
    begin_tag(&b, 3U, 0U);

    const uint8_t encoding = 0x00U;
    const char mime[] = "image/jpeg"; /* includes its NUL */
    const uint8_t picture_type = 0x03U;
    const char description[] = "cover"; /* includes its NUL */
    const uint32_t frame_size =
        (uint32_t)(1U + sizeof(mime) + 1U + sizeof(description) + sizeof(image));

    put(&b, "APIC", 4);
    put_be32(&b, frame_size);
    const uint8_t no_flags[2] = {0U, 0U};
    put(&b, no_flags, sizeof(no_flags));

    const size_t payload_start = b.size;
    put(&b, &encoding, 1U);
    put(&b, mime, sizeof(mime));
    put(&b, &picture_type, 1U);
    put(&b, description, sizeof(description));
    const size_t image_start = b.size;
    put(&b, image, sizeof(image));
    finish_tag(&b);

    memory_source_t source;
    const id3_reader_t reader = reader_for(&source, &b);
    id3_tags_t tags;

    assert(id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.art_format == ID3_ART_JPEG);
    assert(tags.art_offset == image_start);
    assert(tags.art_length == sizeof(image));
    /* And the located bytes really are the image. */
    assert(b.bytes[tags.art_offset] == 0xFFU);
    assert(b.bytes[tags.art_offset + 1U] == 0xD8U);
    (void)payload_start;
}

/* A truncated or lying tag must not walk off the end or loop forever. */
static void test_malformed_tags_are_survivable(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, "Good", 4U);
    /* A frame claiming far more payload than the tag contains. */
    put(&b, "TPE1", 4);
    put_be32(&b, 0x00FFFFFFU);
    const uint8_t no_flags[2] = {0U, 0U};
    put(&b, no_flags, sizeof(no_flags));
    finish_tag(&b);

    memory_source_t source;
    const id3_reader_t reader = reader_for(&source, &b);
    id3_tags_t tags;

    assert(id3_parse(&reader, (uint32_t)b.size, &tags));
    /* Frames before the bad one survive; the walk stops rather than running on. */
    assert(strcmp(tags.title, "Good") == 0);
    assert(tags.artist[0] == '\0');
}

/* Long values are truncated on a boundary, never mid-UTF-8-sequence. */
static void test_long_text_is_truncated_safely(void) {
    char long_title[512];
    memset(long_title, 'x', sizeof(long_title));

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, long_title, sizeof(long_title));
    finish_tag(&b);

    memory_source_t source;
    const id3_reader_t reader = reader_for(&source, &b);
    id3_tags_t tags;

    assert(id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strlen(tags.title) == (ID3_TEXT_BYTES - 1U));
}

int main(void) {
    test_no_tag_is_not_an_error();
    test_v23_latin1_text();
    test_v24_syncsafe_frame_sizes();
    test_utf16_with_bom_both_endians();
    test_utf16_non_ascii_becomes_utf8();
    test_apic_is_located_not_copied();
    test_malformed_tags_are_survivable();
    test_long_text_is_truncated_safely();
    printf("id3: all tests passed\n");
    return 0;
}
