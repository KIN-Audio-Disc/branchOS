/* SPDX-License-Identifier: BSD-3-Clause */
#include "id3.h"

#include <string.h>

/*
 * Largest text payload copied out of a frame.
 *
 * A frame may declare far more; the excess is skipped without ever being read.
 * This is the only sizeable buffer in the parser, and it lives on the caller's
 * stack for the duration of one frame.
 */
#define ID3_FRAME_SCRATCH 256U

/* Tag header flags (v2.3/v2.4 share these bit positions). */
#define ID3_FLAG_UNSYNC 0x80U
#define ID3_FLAG_EXTENDED 0x40U

/* Text encodings, as declared in the first byte of a text frame. */
#define ID3_ENC_LATIN1 0x00U
#define ID3_ENC_UTF16_BOM 0x01U
#define ID3_ENC_UTF16_BE 0x02U
#define ID3_ENC_UTF8 0x03U

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/*
 * Syncsafe integers: seven bits per byte, top bit always clear.
 *
 * ID3 uses these so a size can never contain 0xFF, which would look like an MPEG
 * frame sync to a decoder skipping the tag. The tag header always uses them; v2.4
 * frame sizes do too, while v2.3 frame sizes are plain big-endian - a difference
 * that silently mis-parses every frame after the first if got wrong.
 */
static uint32_t read_syncsafe(const uint8_t *p) {
    return (((uint32_t)p[0] & 0x7FU) << 21) | (((uint32_t)p[1] & 0x7FU) << 14) |
           (((uint32_t)p[2] & 0x7FU) << 7) | ((uint32_t)p[3] & 0x7FU);
}

static size_t reader_read(const id3_reader_t *reader, uint32_t offset, void *buffer,
                          size_t length) {
    return reader->read(reader->context, offset, buffer, length);
}

/* ---- UTF-8 output ------------------------------------------------------- */

/*
 * Append one code point, but only if the whole encoding fits.
 *
 * Truncating mid-sequence would leave an invalid UTF-8 tail that a client has to
 * defend against, so a value that does not fit ends the string instead.
 */
static bool utf8_append(char *out, size_t capacity, size_t *used, uint32_t code_point) {
    size_t needed;

    if (code_point < 0x80U) {
        needed = 1U;
    } else if (code_point < 0x800U) {
        needed = 2U;
    } else if (code_point < 0x10000U) {
        needed = 3U;
    } else {
        needed = 4U;
    }

    /* Leave room for the terminator. */
    if ((*used + needed) >= capacity) {
        return false;
    }

    if (needed == 1U) {
        out[(*used)++] = (char)code_point;
    } else if (needed == 2U) {
        out[(*used)++] = (char)(0xC0U | (code_point >> 6));
        out[(*used)++] = (char)(0x80U | (code_point & 0x3FU));
    } else if (needed == 3U) {
        out[(*used)++] = (char)(0xE0U | (code_point >> 12));
        out[(*used)++] = (char)(0x80U | ((code_point >> 6) & 0x3FU));
        out[(*used)++] = (char)(0x80U | (code_point & 0x3FU));
    } else {
        out[(*used)++] = (char)(0xF0U | (code_point >> 18));
        out[(*used)++] = (char)(0x80U | ((code_point >> 12) & 0x3FU));
        out[(*used)++] = (char)(0x80U | ((code_point >> 6) & 0x3FU));
        out[(*used)++] = (char)(0x80U | (code_point & 0x3FU));
    }
    return true;
}

/*
 * Drop a trailing multi-byte sequence that was cut short by the capacity limit.
 *
 * Only needed on the UTF-8 path, where bytes are copied through rather than
 * re-encoded. A partial sequence is invalid UTF-8, and leaving one would make
 * every consumer - the panel, the client, anything reading the catalog - handle
 * a case this parser is in the best position to prevent.
 */
static void trim_partial_utf8(char *out, size_t *used) {
    size_t start = *used;

    /* Walk back over continuation bytes to the sequence's lead byte. */
    while ((start > 0U) && (((uint8_t)out[start - 1U] & 0xC0U) == 0x80U)) {
        start--;
    }
    if (start == 0U) {
        return;
    }
    start--;

    const uint8_t lead = (uint8_t)out[start];
    size_t needed = 1U;
    if ((lead & 0xE0U) == 0xC0U) {
        needed = 2U;
    } else if ((lead & 0xF0U) == 0xE0U) {
        needed = 3U;
    } else if ((lead & 0xF8U) == 0xF0U) {
        needed = 4U;
    }

    if ((*used - start) < needed) {
        *used = start;
    }
}

/*
 * Decode one text frame payload into UTF-8.
 *
 * `payload` starts at the encoding byte. Everything after it is the string,
 * which may or may not be NUL-terminated - the spec allows either, so length is
 * the authority and a NUL simply ends it early.
 */
static void decode_text(const uint8_t *payload, size_t length, char *out, size_t capacity) {
    out[0] = '\0';
    if ((length == 0U) || (capacity == 0U)) {
        return;
    }

    const uint8_t encoding = payload[0];
    const uint8_t *data = payload + 1;
    size_t remaining = length - 1U;
    size_t used = 0U;

    if (encoding == ID3_ENC_UTF8) {
        /* Already encoded; copy through and repair the tail if it was cut. */
        for (size_t i = 0U; i < remaining; ++i) {
            if ((data[i] == 0U) || ((used + 1U) >= capacity)) {
                break;
            }
            out[used++] = (char)data[i];
        }
        trim_partial_utf8(out, &used);
    } else if (encoding == ID3_ENC_LATIN1) {
        /* Latin-1 is the first 256 code points, so each byte is one of them. */
        for (size_t i = 0U; i < remaining; ++i) {
            if (data[i] == 0U) {
                break;
            }
            if (!utf8_append(out, capacity, &used, (uint32_t)data[i])) {
                break;
            }
        }
    } else {
        /* UTF-16, either with a BOM or declared big-endian. */
        bool big_endian = (encoding == ID3_ENC_UTF16_BE);

        if ((encoding == ID3_ENC_UTF16_BOM) && (remaining >= 2U)) {
            if ((data[0] == 0xFEU) && (data[1] == 0xFFU)) {
                big_endian = true;
            }
            /* Either BOM is consumed; 0xFFFE means little-endian, the default. */
            if (((data[0] == 0xFFU) && (data[1] == 0xFEU)) ||
                ((data[0] == 0xFEU) && (data[1] == 0xFFU))) {
                data += 2;
                remaining -= 2U;
            }
        }

        for (size_t i = 0U; (i + 1U) < remaining; i += 2U) {
            uint32_t unit = big_endian ? (((uint32_t)data[i] << 8) | data[i + 1U])
                                       : (((uint32_t)data[i + 1U] << 8) | data[i]);
            if (unit == 0U) {
                break;
            }

            /*
             * Surrogate pair. Anything outside the BMP arrives as two units and
             * has to be recombined, or the result is two invalid code points.
             */
            if ((unit >= 0xD800U) && (unit <= 0xDBFFU) && ((i + 3U) < remaining)) {
                const uint32_t low = big_endian ? (((uint32_t)data[i + 2U] << 8) | data[i + 3U])
                                                : (((uint32_t)data[i + 3U] << 8) | data[i + 2U]);
                if ((low >= 0xDC00U) && (low <= 0xDFFFU)) {
                    unit = 0x10000U + ((unit - 0xD800U) << 10) + (low - 0xDC00U);
                    i += 2U;
                }
            }

            /* A surrogate that did not combine (lone low, or high without
             * its pair) is not a valid code point; substitute U+FFFD. */
            if ((unit >= 0xD800U) && (unit <= 0xDFFFU)) {
                unit = 0xFFFDU;
            }

            if (!utf8_append(out, capacity, &used, unit)) {
                break;
            }
        }
    }

    out[used] = '\0';
}

/* Leading digits only; "3/12" is a track number, not a fraction.
 * Values above `max_value` yield 0 (treated as "absent") rather than a
 * wrapped number. */
static uint32_t parse_number(const char *text, uint32_t max_value) {
    uint32_t value = 0U;

    for (size_t i = 0U; text[i] != '\0'; ++i) {
        if ((text[i] < '0') || (text[i] > '9')) {
            break;
        }
        value = (value * 10U) + (uint32_t)(text[i] - '0');
        if (value > max_value) {
            return 0U;
        }
    }
    return value;
}

/* ---- Cover art ---------------------------------------------------------- */

static id3_art_format_t art_format_from_mime(const char *mime) {
    /*
     * v2.2 uses a three-character format code ("JPG"/"PNG") where later
     * versions use a MIME type, so match on what distinguishes them rather than
     * on the whole string.
     */
    if ((strstr(mime, "jpeg") != NULL) || (strstr(mime, "jpg") != NULL) ||
        (strstr(mime, "JPG") != NULL) || (strstr(mime, "JPEG") != NULL)) {
        return ID3_ART_JPEG;
    }
    if ((strstr(mime, "png") != NULL) || (strstr(mime, "PNG") != NULL)) {
        return ID3_ART_PNG;
    }
    return ID3_ART_OTHER;
}

/*
 * Locate the picture bytes inside an APIC/PIC frame without reading them.
 *
 * Layout is: encoding byte, MIME (NUL-terminated string, or 3 raw chars in
 * v2.2), picture type byte, description (NUL-terminated in the frame's
 * encoding), then the image. Only the header is read; the image is left where
 * it is and described by offset and length.
 */
static void locate_art(const id3_reader_t *reader, uint32_t frame_offset, uint32_t frame_size,
                       bool version_2_2, id3_tags_t *out) {
    uint8_t header[ID3_FRAME_SCRATCH];
    const size_t want = (frame_size < sizeof(header)) ? frame_size : sizeof(header);
    const size_t got = reader_read(reader, frame_offset, header, want);

    if (got < 4U) {
        return;
    }

    const uint8_t encoding = header[0];
    size_t cursor = 1U;
    char mime[32];
    size_t mime_used = 0U;

    if (version_2_2) {
        /* Exactly three characters, no terminator. */
        for (size_t i = 0U; (i < 3U) && (mime_used + 1U < sizeof(mime)); ++i) {
            mime[mime_used++] = (char)header[cursor + i];
        }
        cursor += 3U;
    } else {
        while ((cursor < got) && (header[cursor] != 0U)) {
            if ((mime_used + 1U) < sizeof(mime)) {
                mime[mime_used] = (char)header[cursor];
                mime_used++;
            }
            cursor++;
        }
        cursor++; /* the MIME terminator */
    }
    mime[mime_used] = '\0';

    if (cursor >= got) {
        return;
    }
    cursor++; /* picture type */

    /*
     * Skip the description. Its terminator is one NUL for the byte encodings
     * and two for UTF-16, which is the kind of detail that, got wrong, offsets
     * the image by a byte and produces art that will not decode.
     */
    if ((encoding == ID3_ENC_UTF16_BOM) || (encoding == ID3_ENC_UTF16_BE)) {
        while (((cursor + 1U) < got) && !((header[cursor] == 0U) && (header[cursor + 1U] == 0U))) {
            cursor += 2U;
        }
        cursor += 2U;
    } else {
        while ((cursor < got) && (header[cursor] != 0U)) {
            cursor++;
        }
        cursor++;
    }

    if (cursor >= frame_size) {
        return;
    }

    out->art_offset = frame_offset + (uint32_t)cursor;
    out->art_length = frame_size - (uint32_t)cursor;
    out->art_format = art_format_from_mime(mime);
}

/* ---- Frame dispatch ----------------------------------------------------- */

static void store_text_frame(const id3_reader_t *reader, const char *id, uint32_t frame_offset,
                             uint32_t frame_size, id3_tags_t *out) {
    uint8_t payload[ID3_FRAME_SCRATCH];
    char text[ID3_TEXT_BYTES];

    const size_t want = (frame_size < sizeof(payload)) ? frame_size : sizeof(payload);
    const size_t got = reader_read(reader, frame_offset, payload, want);
    if (got == 0U) {
        return;
    }

    decode_text(payload, got, text, sizeof(text));
    if (text[0] == '\0') {
        return;
    }

    /*
     * v2.2 uses three-character ids, v2.3/v2.4 four. Most frames share the
     * same leading three (TAL/TALB, TRK/TRCK, TYE/TYER, TLE/TLEN) but
     * title (TT2 in v2.2 vs TIT2 in v2.3+) and artist (TP1 vs TPE1) do
     * not — check for both forms explicitly so older tags are not lost.
     */
    if ((memcmp(id, "TT2", 3) == 0) || (memcmp(id, "TIT", 3) == 0)) {
        memcpy(out->title, text, sizeof(text));
    } else if ((memcmp(id, "TP1", 3) == 0) || (memcmp(id, "TPE", 3) == 0)) {
        /* TPE1/TP1 is the performer; TPE2 is the album artist. Prefer TPE1. */
        if ((out->artist[0] == '\0') || (id[3] == '1')) {
            memcpy(out->artist, text, sizeof(text));
        }
    } else if ((memcmp(id, "TAL", 3) == 0) || (memcmp(id, "TALB", 4) == 0)) {
        memcpy(out->album, text, sizeof(text));
    } else if ((memcmp(id, "TRK", 3) == 0) || (memcmp(id, "TRCK", 4) == 0)) {
        out->track_number = (uint16_t)parse_number(text, 0xFFFFU);
    } else if ((memcmp(id, "TYE", 3) == 0) || (memcmp(id, "TDRC", 4) == 0) ||
               (memcmp(id, "TYER", 4) == 0)) {
        out->year = (uint16_t)parse_number(text, 0xFFFFU);
    } else if ((memcmp(id, "TLE", 3) == 0) || (memcmp(id, "TLEN", 4) == 0)) {
        /* Durations routinely exceed 16 bits (3:20 = 200000 ms); TLEN is
         * parsed at full 32-bit width, capped only by the wire limits. */
        out->duration_ms = parse_number(text, UINT32_MAX);
    }
}

bool id3_parse(const id3_reader_t *reader, uint32_t size, id3_tags_t *out) {
    uint8_t header[10];

    memset(out, 0, sizeof(*out));

    if ((reader == NULL) || (reader->read == NULL) || (size < sizeof(header))) {
        return false;
    }
    if (reader_read(reader, 0U, header, sizeof(header)) < sizeof(header)) {
        return false;
    }
    if (memcmp(header, "ID3", 3) != 0) {
        return false;
    }

    const uint8_t major = header[3];
    const uint8_t flags = header[5];
    const uint32_t tag_size = read_syncsafe(&header[6]);

    if ((major < 2U) || (major > 4U) || (tag_size == 0U)) {
        return false;
    }

    /* Audio starts after the header plus the declared tag body. */
    out->audio_offset = 10U + tag_size;

    /*
     * Unsynchronisation rewrites the byte stream so frame sizes no longer
     * describe what is on disk. Undoing it needs a full pass over the tag, which
     * costs more than it is worth: the flag is rare, and a track that lands here
     * still shows up under its filename with correct audio_offset.
     */
    if ((flags & ID3_FLAG_UNSYNC) != 0U) {
        return false;
    }

    uint32_t cursor = 10U;
    const uint32_t tag_end = 10U + tag_size;
    const bool version_2_2 = (major == 2U);
    const uint32_t id_bytes = version_2_2 ? 3U : 4U;
    const uint32_t frame_header_bytes = version_2_2 ? 6U : 10U;

    if ((flags & ID3_FLAG_EXTENDED) != 0U) {
        uint8_t extended[4];
        if (reader_read(reader, cursor, extended, sizeof(extended)) < sizeof(extended)) {
            return false;
        }
        /*
         * v2.4 states the extended header size as syncsafe and includes itself
         * in it; v2.3 states it excluding its own four size bytes.
         */
        const uint32_t extended_size =
            (major == 4U) ? read_syncsafe(extended) : (read_be32(extended) + 4U);
        cursor += extended_size;
    }

    while ((cursor + frame_header_bytes) <= tag_end) {
        uint8_t frame[10];
        if (reader_read(reader, cursor, frame, frame_header_bytes) < frame_header_bytes) {
            break;
        }

        /* Padding: the tag is over, the rest is zeros to the declared size. */
        if (frame[0] == 0U) {
            break;
        }

        char id[5];
        memcpy(id, frame, id_bytes);
        id[id_bytes] = '\0';

        uint32_t frame_size;
        if (version_2_2) {
            frame_size = ((uint32_t)frame[3] << 16) | ((uint32_t)frame[4] << 8) | frame[5];
        } else if (major == 4U) {
            frame_size = read_syncsafe(&frame[4]);
        } else {
            frame_size = read_be32(&frame[4]);
        }

        const uint32_t payload = cursor + frame_header_bytes;
        if ((frame_size == 0U) || ((payload + frame_size) > tag_end)) {
            break;
        }

        if (id[0] == 'T') {
            store_text_frame(reader, id, payload, frame_size, out);
        } else if ((memcmp(id, "APIC", 4) == 0) || (memcmp(id, "PIC", 3) == 0)) {
            if (out->art_length == 0U) {
                locate_art(reader, payload, frame_size, version_2_2, out);
            }
        }

        cursor = payload + frame_size;
    }

    return true;
}
