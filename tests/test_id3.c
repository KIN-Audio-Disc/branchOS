/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The parser reads through a callback precisely so it can be tested like this:
 * against tags built byte by byte in memory, with no filesystem and no device.
 *
 * This is the lib-id3 conformance suite through the owned C ABI
 * (include/lib_id3.h, ADR 0005): `lib_id3_parse` + `lib_lib_id3_tags_t` over a
 * reader callback. The vectors and refusals are the ones the deleted
 * src/id3.c carried; every case now proves the Rust engine honours the same
 * contract.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lib_id3.h"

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

/*
 * A reader that fails once a byte offset crosses `limit`. Lets tests prove the
 * parser stops cleanly on short reads instead of walking off the buffer.
 */
typedef struct {
    const uint8_t *bytes;
    size_t size;
    size_t limit;
} limited_source_t;

static size_t limited_read(void *context, uint32_t offset, void *buffer, size_t length) {
    const limited_source_t *source = context;

    if (offset >= source->limit) {
        return 0U;
    }
    size_t available = source->size - (size_t)offset;
    if (available > (source->limit - (size_t)offset)) {
        available = source->limit - (size_t)offset;
    }
    if (length > available) {
        length = available;
    }
    memcpy(buffer, source->bytes + (size_t)offset, length);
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

static lib_id3_reader_t reader_for(memory_source_t *source, const builder_t *b) {
    source->bytes = b->bytes;
    source->size = b->size;
    const lib_id3_reader_t reader = {.read = memory_read, .context = source};
    return reader;
}

/* One v2.2 text frame: 3-byte id, 3-byte big-endian size, no flags. */
static void put_text_frame_v22(builder_t *b, const char *id, uint8_t encoding, const void *text,
                               size_t text_length) {
    put(b, id, 3);
    const uint32_t size = (uint32_t)(text_length + 1U);
    const uint8_t size24[3] = {
        (uint8_t)(size >> 16),
        (uint8_t)(size >> 8),
        (uint8_t)size,
    };
    put(b, size24, sizeof(size24));
    put(b, &encoding, 1U);
    put(b, text, text_length);
}

/* One v2.3/v2.4 APIC frame: encoding, MIME + NUL, picture type, description, image. */
static void put_apic(builder_t *b, uint8_t major, uint8_t encoding, const uint8_t *mime,
                     size_t mime_len, uint8_t picture_type, const uint8_t *description,
                     size_t desc_len, const uint8_t *image, size_t image_len) {
    const size_t payload = 1U + mime_len + 1U + 1U + desc_len + image_len;

    put(b, "APIC", 4);
    if (major == 4U) {
        put_syncsafe(b, (uint32_t)payload);
    } else {
        put_be32(b, (uint32_t)payload);
    }
    const uint8_t no_flags[2] = {0U, 0U};
    put(b, no_flags, sizeof(no_flags));

    put(b, &encoding, 1U);
    put(b, mime, mime_len);
    const uint8_t nul = 0U;
    put(b, &nul, 1U);
    put(b, &picture_type, 1U);
    if (desc_len != 0U) {
        put(b, description, desc_len);
    }
    if (image_len != 0U) {
        put(b, image, image_len);
    }
}

/* ---- tests -------------------------------------------------------------- */

static void test_no_tag_is_not_an_error(void) {
    const uint8_t raw[] = {0xFF, 0xFB, 0x90, 0x00, 0, 0, 0, 0, 0, 0, 0, 0};
    memory_source_t source = {raw, sizeof(raw)};
    const lib_id3_reader_t reader = {.read = memory_read, .context = &source};
    lib_id3_tags_t tags;

    /* An MP3 with no tag is ordinary, so the fields must still be usable. */
    assert(!lib_id3_parse(&reader, sizeof(raw), &tags));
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
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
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
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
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
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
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
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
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
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.art_format == LIB_ID3_ART_JPEG);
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
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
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
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strlen(tags.title) == (LIB_ID3_TEXT_BYTES - 1U));
}

/* ---- encodings beyond the happy path ------------------------------------- */

/* Declared big-endian UTF-16 (0x02) and BOM-less little-endian (0x01). */
static void test_utf16_declared_be_and_no_bom(void) {
    const uint8_t be[] = {0x00, 'X', 0x00, 'Y'};
    const uint8_t le[] = {'a', 0x00, 'b', 0x00};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x02U, be, sizeof(be));
    put_text_frame(&b, 3U, "TPE1", 0x01U, le, sizeof(le));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "XY") == 0);
    assert(strcmp(tags.artist, "ab") == 0);
}

/* Code points that need three and four UTF-8 bytes, arriving as UTF-16. */
static void test_utf16_three_and_four_byte_codepoints(void) {
    const uint8_t euro[] = {0xFF, 0xFE, 0xAC, 0x20};              /* U+20AC */
    const uint8_t emoji[] = {0xFF, 0xFE, 0x3D, 0xD8, 0x00, 0xDE}; /* U+1F600 */

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x01U, euro, sizeof(euro));
    put_text_frame(&b, 3U, "TPE1", 0x01U, emoji, sizeof(emoji));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    /* U+20AC is E2 82 AC; U+1F600 is F0 9F 98 80. */
    assert((uint8_t)tags.title[0] == 0xE2U);
    assert((uint8_t)tags.title[1] == 0x82U);
    assert((uint8_t)tags.title[2] == 0xACU);
    assert(tags.title[3] == '\0');
    assert((uint8_t)tags.artist[0] == 0xF0U);
    assert((uint8_t)tags.artist[1] == 0x9FU);
    assert((uint8_t)tags.artist[2] == 0x98U);
    assert((uint8_t)tags.artist[3] == 0x80U);
    assert(tags.artist[4] == '\0');
}

/* A NUL code unit ends the string even when payload bytes follow. */
static void test_utf16_nul_terminated(void) {
    const uint8_t text[] = {0xFF, 0xFE, 'A', 0x00, 'B', 0x00, 0x00, 0x00, 'C', 0x00};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x01U, text, sizeof(text));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "AB") == 0);
}

/* A UTF-16 title longer than the output buffer stops at the boundary. */
static void test_utf16_overlong_truncated(void) {
    uint8_t text[2U + 2U * 200U];
    text[0] = 0xFFU;
    text[1] = 0xFEU;
    for (size_t i = 0U; i < 200U; ++i) {
        text[2U + 2U * i] = 'a';
        text[3U + 2U * i] = 0x00U;
    }

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x01U, text, sizeof(text));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strlen(tags.title) == (LIB_ID3_TEXT_BYTES - 1U));
}

/* Latin-1 0x80-0xFF maps to two-byte UTF-8, and an embedded NUL ends it. */
static void test_latin1_high_bytes_and_nul(void) {
    const uint8_t text[] = {0xE9U, 0xE9U, 0x00U, 'x'};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, text, sizeof(text));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    /* Two U+00E9, each C3 A9; the NUL and 'x' are dropped. */
    assert((uint8_t)tags.title[0] == 0xC3U);
    assert((uint8_t)tags.title[1] == 0xA9U);
    assert((uint8_t)tags.title[2] == 0xC3U);
    assert((uint8_t)tags.title[3] == 0xA9U);
    assert(tags.title[4] == '\0');
}

/*
 * UTF-8 passes through verbatim and is repaired only where the 63-byte
 * boundary cuts a multi-byte sequence. Each frame is cut at a different
 * point: after one lead byte, after lead plus continuation, and after a
 * 4-byte lead.
 */
static void test_utf8_truncation_boundaries(void) {
    uint8_t two[64];
    memset(two, 'x', 62);
    two[62] = 0xC3U; /* lead of a 2-byte sequence */
    two[63] = 0xA9U;

    uint8_t three[64];
    memset(three, 'x', 61);
    three[61] = 0xE2U; /* lead of a 3-byte sequence */
    three[62] = 0x82U; /* one continuation byte */
    three[63] = 0xACU;

    uint8_t four[64];
    memset(four, 'x', 62);
    four[62] = 0xF0U; /* lead of a 4-byte sequence */
    four[63] = 0x9FU;

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x03U, two, sizeof(two));
    put_text_frame(&b, 3U, "TPE1", 0x03U, three, sizeof(three));
    put_text_frame(&b, 3U, "TALB", 0x03U, four, sizeof(four));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strlen(tags.title) == 62U);
    assert(strlen(tags.artist) == 61U);
    assert(strlen(tags.album) == 62U);
}

/* A payload that starts mid-sequence leaves nothing to repair: walk back to 0. */
static void test_utf8_leading_continuation(void) {
    const uint8_t text[] = {0x80U, 0x80U};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x03U, text, sizeof(text));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert((uint8_t)tags.title[0] == 0x80U);
}

/* A frame whose text decodes to nothing is dropped without touching fields. */
static void test_empty_text_frame_dropped(void) {
    const uint8_t empty[] = {0x00U};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, empty, sizeof(empty));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.title[0] == '\0');
}

/* Track numbers above 16 bits come back as 0; TLEN becomes a duration. */
static void test_numeric_frame_edges(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TRCK", 0x00U, "99999999999999", 14U);
    put_text_frame(&b, 3U, "TLEN", 0x00U, "3000", 4U);
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.track_number == 0U);
    assert(tags.duration_ms == 3000U);
}

/* TLEN durations routinely exceed 16 bits (3:20 = 200000 ms); the parser
 * must keep the full 32-bit value instead of truncating to 0. */
static void test_tlen_duration_exceeds_16_bits(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TLEN", 0x00U, "200000", 6U);
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.duration_ms == 200000U);
}

/* An unpaired UTF-16 surrogate is not a valid code point; it must become
 * U+FFFD instead of leaking through as invalid UTF-8. */
static void test_utf16_unpaired_surrogate_becomes_replacement(void) {
    const uint8_t lone_high[] = {0xD8, 0x00, 0x00, 'A'}; /* U+D800 + 'A' */
    const uint8_t lone_low[] = {0x00, 'B', 0xDC, 0x00};  /* 'B' + U+DC00 */

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x02U, lone_high, sizeof(lone_high));
    put_text_frame(&b, 3U, "TPE1", 0x02U, lone_low, sizeof(lone_low));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    /* U+FFFD is 0xEF 0xBF 0xBD in UTF-8. */
    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "\xEF\xBF\xBD"
                              "A") == 0);
    assert(strcmp(tags.artist, "B\xEF\xBF\xBD") == 0);
}

/* ---- cover art variants -------------------------------------------------- */

static void test_art_mime_variants(void) {
    const uint8_t png_image[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A};
    const uint8_t jpg_image[] = {0xFF, 0xD8, 0xFF, 0xE0};
    const uint8_t gif_image[] = {0x47, 0x49, 0x46, 0x38};

    /* PNG */
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_apic(&b, 3U, 0x00U, (const uint8_t *)"image/png", 9U, 3U, (const uint8_t *)"cover", 6U,
             png_image, sizeof(png_image));
    finish_tag(&b);
    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;
    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.art_format == LIB_ID3_ART_PNG);
    assert(tags.art_length == sizeof(png_image));

    /* Uppercase JPEG, the form a v2.2-era writer might emit. */
    builder_t b2;
    begin_tag(&b2, 3U, 0U);
    put_apic(&b2, 3U, 0x00U, (const uint8_t *)"image/JPG", 9U, 3U, (const uint8_t *)"cover", 6U,
             jpg_image, sizeof(jpg_image));
    finish_tag(&b2);
    memory_source_t source2;
    const lib_id3_reader_t reader2 = reader_for(&source2, &b2);
    lib_id3_tags_t tags2;
    assert(lib_id3_parse(&reader2, (uint32_t)b2.size, &tags2));
    assert(tags2.art_format == LIB_ID3_ART_JPEG);

    /* Anything else is LIB_ID3_ART_OTHER. */
    builder_t b3;
    begin_tag(&b3, 3U, 0U);
    put_apic(&b3, 3U, 0x00U, (const uint8_t *)"image/gif", 9U, 3U, (const uint8_t *)"cover", 6U,
             gif_image, sizeof(gif_image));
    finish_tag(&b3);
    memory_source_t source3;
    const lib_id3_reader_t reader3 = reader_for(&source3, &b3);
    lib_id3_tags_t tags3;
    assert(lib_id3_parse(&reader3, (uint32_t)b3.size, &tags3));
    assert(tags3.art_format == LIB_ID3_ART_OTHER);
    assert(tags3.art_length == sizeof(gif_image));
}

/* A UTF-16 description is skipped two bytes at a time, including its terminator. */
static void test_art_utf16_description(void) {
    const uint8_t desc[] = {0xFF, 0xFE, 'c', 0x00, 'o', 0x00, 0x00, 0x00};
    const uint8_t image[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x11};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_apic(&b, 3U, 0x01U, (const uint8_t *)"image/jpeg", 10U, 3U, desc, sizeof(desc), image,
             sizeof(image));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.art_format == LIB_ID3_ART_JPEG);
    assert(tags.art_length == sizeof(image));
}

/* A MIME run that never hits its NUL inside the read window yields no art. */
static void test_art_mime_unterminated(void) {
    uint8_t long_mime[300];
    memset(long_mime, 'a', sizeof(long_mime));

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_apic(&b, 3U, 0x00U, long_mime, sizeof(long_mime), 3U, NULL, 0U, NULL, 0U);
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.art_length == 0U);
    assert(tags.art_format == LIB_ID3_ART_NONE);
}

/* A description that runs to the end of the frame (no terminator) yields no art. */
static void test_art_description_unterminated(void) {
    const uint8_t desc[] = {'c', 'o', 'v', 'e', 'r'};
    const uint8_t image[] = {0xAA, 0xBB};

    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_apic(&b, 3U, 0x00U, (const uint8_t *)"image/jpeg", 10U, 3U, desc, sizeof(desc), image,
             sizeof(image));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.art_length == 0U);
}

/* A frame too small to hold even the art header is skipped. */
static void test_art_payload_too_small(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put(&b, "APIC", 4);
    put_be32(&b, 2U);
    const uint8_t no_flags[2] = {0U, 0U};
    put(&b, no_flags, sizeof(no_flags));
    const uint8_t tiny[2] = {0x00U, 0x01U};
    put(&b, tiny, sizeof(tiny));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.art_length == 0U);
}

/* v2.2: 3-byte ids, 24-bit frame sizes, and a PIC frame with a 3-char format. */
static void test_v22_frames(void) {
    builder_t b;
    begin_tag(&b, 2U, 0U);

    put_text_frame_v22(&b, "TT2", 0x00U, "Old Title", 9U);
    put_text_frame_v22(&b, "TRK", 0x00U, "7", 1U);

    const uint8_t encoding = 0x00U;
    const uint8_t picture_type = 0x03U;
    const uint8_t image[] = {0xFF, 0xD8, 0xFF, 0xE0};
    const size_t pic_payload = 1U + 3U + 1U + sizeof("cover") + sizeof(image);
    put(&b, "PIC", 3);
    const uint8_t size24[3] = {
        (uint8_t)(pic_payload >> 16),
        (uint8_t)(pic_payload >> 8),
        (uint8_t)pic_payload,
    };
    put(&b, size24, sizeof(size24));
    put(&b, &encoding, 1U);
    put(&b, "JPG", 3);
    put(&b, &picture_type, 1U);
    put(&b, "cover", sizeof("cover"));
    const size_t image_start = b.size;
    put(&b, image, sizeof(image));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "Old Title") == 0);
    assert(tags.track_number == 7U);
    assert(tags.art_format == LIB_ID3_ART_JPEG);
    assert(tags.art_offset == image_start);
    assert(tags.art_length == sizeof(image));
}

/* ---- malformed input ----------------------------------------------------- */

static void test_null_reader_and_small_size(void) {
    lib_id3_tags_t tags;

    assert(!lib_id3_parse(NULL, 100U, &tags));
    const lib_id3_reader_t no_read = {.read = NULL, .context = NULL};
    assert(!lib_id3_parse(&no_read, 100U, &tags));
    const lib_id3_reader_t null_context = {.read = memory_read, .context = NULL};
    assert(!lib_id3_parse(&null_context, 5U, &tags));
    assert(tags.title[0] == '\0');
}

static void test_unsupported_versions_and_empty_tag(void) {
    /* v2.1 is below the supported range. */
    builder_t b1;
    begin_tag(&b1, 1U, 0U);
    finish_tag(&b1);
    memory_source_t s1;
    const lib_id3_reader_t r1 = reader_for(&s1, &b1);
    lib_id3_tags_t t1;
    assert(!lib_id3_parse(&r1, (uint32_t)b1.size, &t1));

    /* v2.5 is above it. */
    builder_t b2;
    begin_tag(&b2, 5U, 0U);
    finish_tag(&b2);
    memory_source_t s2;
    const lib_id3_reader_t r2 = reader_for(&s2, &b2);
    lib_id3_tags_t t2;
    assert(!lib_id3_parse(&r2, (uint32_t)b2.size, &t2));

    /* A header declaring a zero-length body is not a tag. */
    builder_t b3;
    begin_tag(&b3, 3U, 0U);
    finish_tag(&b3);
    memory_source_t s3;
    const lib_id3_reader_t r3 = reader_for(&s3, &b3);
    lib_id3_tags_t t3;
    assert(!lib_id3_parse(&r3, (uint32_t)b3.size, &t3));
}

/* Unsynchronisation makes frame sizes unreliable, so the tag is rejected. */
static void test_unsync_flag_rejected(void) {
    builder_t b;
    begin_tag(&b, 3U, 0x80U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, "Unsync", 6U);
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(!lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    /* audio_offset is still usable even though the body was not walked. */
    assert(tags.audio_offset == b.size);
}

static void test_extended_header_v23_and_v24(void) {
    /* v2.3: size excludes its own four bytes; then two flag bytes and a pad size. */
    builder_t b;
    begin_tag(&b, 3U, 0x40U);
    const uint8_t ext23[10] = {0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    put(&b, ext23, sizeof(ext23));
    put_text_frame(&b, 3U, "TIT2", 0x00U, "Ext", 3U);
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;
    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "Ext") == 0);

    /* v2.4: size is syncsafe and includes itself; then two flag bytes. */
    builder_t b2;
    begin_tag(&b2, 4U, 0x40U);
    const uint8_t ext24[6] = {0x00, 0x00, 0x00, 0x06, 0x00, 0x00};
    put(&b2, ext24, sizeof(ext24));
    put_text_frame(&b2, 4U, "TIT2", 0x03U, "Ext4", 4U);
    finish_tag(&b2);

    memory_source_t source2;
    const lib_id3_reader_t reader2 = reader_for(&source2, &b2);
    lib_id3_tags_t tags2;
    assert(lib_id3_parse(&reader2, (uint32_t)b2.size, &tags2));
    assert(strcmp(tags2.title, "Ext4") == 0);
}

/* The extended header itself can be cut short by a lying size. */
static void test_extended_header_truncated(void) {
    builder_t b;
    begin_tag(&b, 3U, 0x40U);
    const uint8_t ext[10] = {0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    put(&b, ext, sizeof(ext));
    put_text_frame(&b, 3U, "TIT2", 0x00U, "Ext", 3U);
    finish_tag(&b);

    limited_source_t source = {b.bytes, b.size, 13U};
    const lib_id3_reader_t reader = {.read = limited_read, .context = &source};
    lib_id3_tags_t tags;
    assert(!lib_id3_parse(&reader, (uint32_t)b.size, &tags));
}

/* A frame whose payload read comes back empty is skipped, not fatal. */
static void test_text_payload_unreadable(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, "Nowhere", 7U);
    finish_tag(&b);

    /* The payload starts at offset 20; cap the reader just short of it. */
    limited_source_t source = {b.bytes, b.size, 20U};
    const lib_id3_reader_t reader = {.read = limited_read, .context = &source};
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(tags.title[0] == '\0');
}

/* A short read on a later frame header stops the walk after earlier frames. */
static void test_frame_header_truncated(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, "First", 5U);
    put_text_frame(&b, 3U, "TPE1", 0x00U, "Second", 6U);
    finish_tag(&b);

    /* The second frame's header would land at 26; only 4 bytes remain. */
    limited_source_t source = {b.bytes, b.size, 30U};
    const lib_id3_reader_t reader = {.read = limited_read, .context = &source};
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "First") == 0);
    assert(tags.artist[0] == '\0');
}

/* A tag header cut short before all ten bytes are present is rejected. */
static void test_short_header_read(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, "Hi", 2U);
    finish_tag(&b);

    limited_source_t source = {b.bytes, b.size, 5U};
    const lib_id3_reader_t reader = {.read = limited_read, .context = &source};
    lib_id3_tags_t tags;
    assert(!lib_id3_parse(&reader, (uint32_t)b.size, &tags));
}

/* Padding zeros end the walk, keeping the frames before them. */
static void test_padding_stops_walk(void) {
    builder_t b;
    begin_tag(&b, 3U, 0U);
    put_text_frame(&b, 3U, "TIT2", 0x00U, "Kept", 4U);

    const uint8_t zeros[16] = {0U};
    put(&b, zeros, sizeof(zeros));
    finish_tag(&b);

    memory_source_t source;
    const lib_id3_reader_t reader = reader_for(&source, &b);
    lib_id3_tags_t tags;

    assert(lib_id3_parse(&reader, (uint32_t)b.size, &tags));
    assert(strcmp(tags.title, "Kept") == 0);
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

    test_utf16_declared_be_and_no_bom();
    test_utf16_three_and_four_byte_codepoints();
    test_utf16_unpaired_surrogate_becomes_replacement();
    test_utf16_nul_terminated();
    test_utf16_overlong_truncated();
    test_latin1_high_bytes_and_nul();
    test_utf8_truncation_boundaries();
    test_utf8_leading_continuation();
    test_empty_text_frame_dropped();
    test_numeric_frame_edges();
    test_tlen_duration_exceeds_16_bits();

    test_art_mime_variants();
    test_art_utf16_description();
    test_art_mime_unterminated();
    test_art_description_unterminated();
    test_art_payload_too_small();
    test_v22_frames();

    test_null_reader_and_small_size();
    test_unsupported_versions_and_empty_tag();
    test_unsync_flag_rejected();
    test_extended_header_v23_and_v24();
    test_extended_header_truncated();
    test_text_payload_unreadable();
    test_frame_header_truncated();
    test_short_header_read();
    test_padding_stops_walk();

    printf("id3: all tests passed (lib_id3 C ABI)\n");
    return 0;
}
