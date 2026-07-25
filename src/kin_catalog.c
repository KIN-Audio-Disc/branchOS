/* SPDX-License-Identifier: BSD-3-Clause */
#include "kin_catalog.h"

#include <stdio.h>
#include <string.h>

#include "ff.h"
#include "fs_storage.h"
#include "id3.h"

static uint32_t s_count;
static uint32_t s_generation;
static kin_catalog_status_t s_last_status = KIN_CATALOG_OK;

/* ---- id3 reader backed by an open file ---------------------------------- */

/*
 * Adapts FatFs to the id3 reader interface.
 *
 * This is the entire cost of id3 not knowing about filesystems: eight lines
 * here, in exchange for a parser that host tests can drive from memory.
 */
static size_t file_read(void *context, uint32_t offset, void *buffer, size_t length) {
    FIL *file = context;
    UINT read = 0U;

    if (f_lseek(file, offset) != FR_OK) {
        return 0U;
    }
    if (f_read(file, buffer, (UINT)length, &read) != FR_OK) {
        return 0U;
    }
    return read;
}

/* ---- scanning ------------------------------------------------------------ */

static bool has_mp3_extension(const char *name) {
    const size_t length = strlen(name);

    if (length < 5U) {
        return false;
    }
    const char *ext = name + (length - 4U);
    return (ext[0] == '.') && ((ext[1] == 'm') || (ext[1] == 'M')) &&
           ((ext[2] == 'p') || (ext[2] == 'P')) && (ext[3] == '3');
}

/*
 * Reject the sidecar files hosts leave next to real ones.
 *
 * macOS writes an AppleDouble "._name.mp3" beside every file copied to a FAT
 * volume, holding the resource fork and extended attributes. It ends in .mp3
 * and is not one, so an extension check alone doubles the track count - which
 * is exactly what the first run of this scanner did. Anything starting with a
 * dot is metadata by convention on every host that writes to this card.
 */
static bool is_hidden_or_sidecar(const char *name) {
    return name[0] == '.';
}

/*
 * Build one record from one file.
 *
 * A file that will not open, or whose tag is unreadable, still becomes a
 * record: it has a path, so it can be played, and the filename stands in for a
 * title. Refusing to list a track because its metadata is poor would be the
 * wrong trade for a device whose whole job is playing what you put on it.
 */
static bool build_record(const char *path, const char *filename, kin_catalog_record_t *record) {
    FIL file;

    memset(record, 0, sizeof(*record));

    const size_t path_length = strlen(path);
    if (path_length >= KIN_CATALOG_PATH_BYTES) {
        /* Truncating would produce a path that opens the wrong file, or none. */
        return false;
    }
    /* The record is already zeroed, so copying the bytes also terminates it. */
    memcpy(record->path, path, path_length);
    record->id = kin_catalog_id_for_path(path);

    /*
     * Fall back to the filename so a track is never nameless. Truncation is
     * fine here and forbidden above: this is a label, that was an address.
     */
    size_t title_length = strlen(filename);
    if (title_length > (ID3_TEXT_BYTES - 1U)) {
        title_length = ID3_TEXT_BYTES - 1U;
    }
    memcpy(record->title, filename, title_length);

    if (f_open(&file, path, FA_READ) != FR_OK) {
        return true;
    }

    id3_tags_t tags;
    const id3_reader_t reader = {.read = file_read, .context = &file};
    const bool parsed = id3_parse(&reader, (uint32_t)f_size(&file), &tags);
    (void)f_close(&file);

    if (!parsed) {
        return true;
    }

    if (tags.title[0] != '\0') {
        memcpy(record->title, tags.title, sizeof(tags.title));
    }
    memcpy(record->artist, tags.artist, sizeof(tags.artist));
    memcpy(record->album, tags.album, sizeof(tags.album));
    record->year = tags.year;
    record->track_number = tags.track_number;
    record->duration_ms = tags.duration_ms;
    record->audio_offset = tags.audio_offset;
    record->art_offset = tags.art_offset;
    record->art_length = tags.art_length;
    record->art_format = (uint8_t)tags.art_format;
    return true;
}

static kin_catalog_status_t fail(kin_catalog_status_t status, const char *what) {
    s_last_status = status;
    printf("[ERROR] catalog: %s\r\n", what);
    return status;
}

kin_catalog_status_t kin_catalog_rebuild(uint32_t *count) {
    if (count != NULL) {
        *count = 0U;
    }
    if (!fs_storage_ready()) {
        s_last_status = KIN_CATALOG_ERR_NO_VOLUME;
        return KIN_CATALOG_ERR_NO_VOLUME;
    }

    /*
     * Make the drop target exist. An empty root with nowhere obvious to put
     * music is a worse first impression than an empty MUSIC folder.
     */
    (void)f_mkdir(KIN_CATALOG_MUSIC_DIR);
    (void)f_mkdir(KIN_CATALOG_DIR);

    DIR dir;
    if (f_opendir(&dir, KIN_CATALOG_MUSIC_DIR) != FR_OK) {
        return fail(KIN_CATALOG_ERR_NO_MUSIC_DIR, "cannot open " KIN_CATALOG_MUSIC_DIR);
    }

    /*
     * Written to a temporary name and renamed at the end, so a catalog is only
     * ever replaced by a complete one. Losing power mid-scan then costs a
     * rescan rather than leaving a half-written catalog that decodes into
     * plausible nonsense.
     */
    static const char kTempPath[] = KIN_CATALOG_DIR "/catalog.tmp";
    FIL out;
    if (f_open(&out, kTempPath, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        (void)f_closedir(&dir);
        return fail(KIN_CATALOG_ERR_IO, "cannot create the catalog");
    }

    uint8_t block[KIN_CATALOG_RECORD_BYTES];
    UINT written = 0U;

    /* Header is written first with a placeholder count, patched at the end. */
    kin_catalog_header_t header = {
        .version = KIN_CATALOG_VERSION,
        .record_bytes = KIN_CATALOG_RECORD_BYTES,
        .record_count = 0U,
        .generation = s_generation + 1U,
    };
    uint8_t header_bytes[KIN_CATALOG_HEADER_BYTES];
    kin_catalog_encode_header(&header, header_bytes);
    if ((f_write(&out, header_bytes, sizeof(header_bytes), &written) != FR_OK) ||
        (written != sizeof(header_bytes))) {
        (void)f_close(&out);
        (void)f_closedir(&dir);
        return fail(KIN_CATALOG_ERR_IO, "cannot write the catalog header");
    }

    uint32_t records = 0U;
    for (;;) {
        FILINFO info;
        if ((f_readdir(&dir, &info) != FR_OK) || (info.fname[0] == '\0')) {
            break;
        }
        if (((info.fattrib & AM_DIR) != 0U) || is_hidden_or_sidecar(info.fname) ||
            !has_mp3_extension(info.fname)) {
            continue;
        }

        char path[KIN_CATALOG_PATH_BYTES];
        const int length = snprintf(path, sizeof(path), "%s/%s", KIN_CATALOG_MUSIC_DIR, info.fname);
        if ((length <= 0) || ((size_t)length >= sizeof(path))) {
            continue;
        }

        kin_catalog_record_t record;
        if (!build_record(path, info.fname, &record)) {
            continue;
        }

        kin_catalog_encode_record(&record, block);
        if ((f_write(&out, block, sizeof(block), &written) != FR_OK) ||
            (written != sizeof(block))) {
            (void)f_close(&out);
            (void)f_closedir(&dir);
            return fail(KIN_CATALOG_ERR_IO, "cannot write a catalog record");
        }
        records++;
    }
    (void)f_closedir(&dir);

    /* Patch the real count into the header now that it is known. */
    header.record_count = records;
    kin_catalog_encode_header(&header, header_bytes);
    if ((f_lseek(&out, 0U) != FR_OK) ||
        (f_write(&out, header_bytes, sizeof(header_bytes), &written) != FR_OK)) {
        (void)f_close(&out);
        return fail(KIN_CATALOG_ERR_IO, "cannot finalise the catalog header");
    }
    (void)f_close(&out);

    (void)f_unlink(KIN_CATALOG_PATH);
    if (f_rename(kTempPath, KIN_CATALOG_PATH) != FR_OK) {
        return fail(KIN_CATALOG_ERR_IO, "cannot publish the catalog");
    }

    s_count = records;
    s_generation = header.generation;
    s_last_status = KIN_CATALOG_OK;
    if (count != NULL) {
        *count = records;
    }
    printf("[INFO] catalog: %lu track%s (generation %lu)\r\n", (unsigned long)records,
           (records == 1U) ? "" : "s", (unsigned long)s_generation);
    return KIN_CATALOG_OK;
}

kin_catalog_status_t kin_catalog_open(void) {
    if (!fs_storage_ready()) {
        s_last_status = KIN_CATALOG_ERR_NO_VOLUME;
        return KIN_CATALOG_ERR_NO_VOLUME;
    }

    FIL file;
    if (f_open(&file, KIN_CATALOG_PATH, FA_READ) != FR_OK) {
        s_count = 0U;
        s_last_status = KIN_CATALOG_ERR_IO;
        return KIN_CATALOG_ERR_IO;
    }

    uint8_t header_bytes[KIN_CATALOG_HEADER_BYTES];
    UINT read = 0U;
    const bool ok = (f_read(&file, header_bytes, sizeof(header_bytes), &read) == FR_OK) &&
                    (read == sizeof(header_bytes));
    (void)f_close(&file);

    kin_catalog_header_t header;
    if (!ok || !kin_catalog_decode_header(header_bytes, &header)) {
        s_count = 0U;
        return fail(KIN_CATALOG_ERR_IO, "catalog header is unreadable");
    }

    s_count = header.record_count;
    s_generation = header.generation;
    s_last_status = KIN_CATALOG_OK;
    return KIN_CATALOG_OK;
}

bool kin_catalog_get(uint32_t index, kin_catalog_record_t *out) {
    if ((out == NULL) || (index >= s_count) || !fs_storage_ready()) {
        return false;
    }

    FIL file;
    if (f_open(&file, KIN_CATALOG_PATH, FA_READ) != FR_OK) {
        return false;
    }

    /* Fixed-size records are what makes this a seek rather than a scan. */
    const FSIZE_t offset = KIN_CATALOG_HEADER_BYTES + ((FSIZE_t)index * KIN_CATALOG_RECORD_BYTES);
    uint8_t block[KIN_CATALOG_RECORD_BYTES];
    UINT read = 0U;
    const bool ok = (f_lseek(&file, offset) == FR_OK) &&
                    (f_read(&file, block, sizeof(block), &read) == FR_OK) &&
                    (read == sizeof(block));
    (void)f_close(&file);

    return ok && kin_catalog_decode_record(block, out);
}

uint32_t kin_catalog_count(void) {
    return s_count;
}

uint32_t kin_catalog_generation(void) {
    return s_generation;
}

kin_catalog_status_t kin_catalog_last_status(void) {
    return s_last_status;
}
