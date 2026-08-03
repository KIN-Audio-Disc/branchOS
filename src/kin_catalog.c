#include "kin_catalog.h"

#include <stdio.h>
#include <string.h>

#include "ff.h"
#include "fs_storage.h"
#include "id3.h"
#include "kin_catalog_format.h"

/*
 * The catalog is a flat file of fixed-size records (.kin/catalog.bin).
 * Records are managed by the desktop app over CDC — no on-device ID3 scanning.
 * The format (kin_catalog_format.h) is unchanged: 32-byte header, 320-byte
 * records, O(1) seek by index, art referenced by offset into the MP3.
 */

static uint32_t s_record_count;
static uint32_t s_generation;
static kin_catalog_status_t s_last_status = KIN_CATALOG_OK;

static FIL s_catalog_file;
static bool s_catalog_open;

kin_catalog_status_t kin_catalog_open(void) {
    if (!fs_storage_ready()) {
        s_last_status = KIN_CATALOG_ERR_NO_VOLUME;
        return s_last_status;
    }

    FRESULT fr = f_open(&s_catalog_file, KIN_CATALOG_PATH, FA_READ | FA_WRITE | FA_OPEN_EXISTING);
    if (fr != FR_OK) {
        s_catalog_open = false;
        s_record_count = 0;
        s_last_status = KIN_CATALOG_ERR_IO;
        return s_last_status;
    }

    uint8_t header_bytes[KIN_CATALOG_HEADER_BYTES];
    UINT read;
    fr = f_read(&s_catalog_file, header_bytes, KIN_CATALOG_HEADER_BYTES, &read);
    if (fr != FR_OK || read != KIN_CATALOG_HEADER_BYTES) {
        f_close(&s_catalog_file);
        s_catalog_open = false;
        s_record_count = 0;
        s_last_status = KIN_CATALOG_ERR_IO;
        return s_last_status;
    }

    kin_catalog_header_t header;
    if (!kin_catalog_decode_header(header_bytes, &header)) {
        f_close(&s_catalog_file);
        s_catalog_open = false;
        s_record_count = 0;
        s_last_status = KIN_CATALOG_ERR_IO;
        return s_last_status;
    }

    s_record_count = header.record_count;
    s_generation = header.generation;
    s_catalog_open = true;
    s_last_status = KIN_CATALOG_OK;
    return s_last_status;
}

kin_catalog_status_t kin_catalog_create(void) {
    if (!fs_storage_ready()) {
        s_last_status = KIN_CATALOG_ERR_NO_VOLUME;
        return s_last_status;
    }

    f_mkdir(KIN_CATALOG_DIR);

    kin_catalog_header_t header;
    header.version = KIN_CATALOG_VERSION;
    header.record_bytes = KIN_CATALOG_RECORD_BYTES;
    header.record_count = 0;
    header.generation = 1;

    uint8_t header_bytes[KIN_CATALOG_HEADER_BYTES];
    kin_catalog_encode_header(&header, header_bytes);

    FRESULT fr = f_open(&s_catalog_file, KIN_CATALOG_PATH, FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) {
        s_last_status = KIN_CATALOG_ERR_IO;
        return s_last_status;
    }

    UINT written;
    fr = f_write(&s_catalog_file, header_bytes, KIN_CATALOG_HEADER_BYTES, &written);
    if (fr != FR_OK || written != KIN_CATALOG_HEADER_BYTES) {
        f_close(&s_catalog_file);
        s_last_status = KIN_CATALOG_ERR_IO;
        return s_last_status;
    }

    f_close(&s_catalog_file);

    s_record_count = 0;
    s_generation = 1;
    s_catalog_open = false;
    s_last_status = KIN_CATALOG_OK;
    return s_last_status;
}

uint32_t kin_catalog_count(void) {
    return s_record_count;
}

bool kin_catalog_get(uint32_t index, kin_catalog_record_t *out) {
    if (out == NULL || index >= s_record_count) {
        return false;
    }

    if (!s_catalog_open) {
        if (kin_catalog_open() != KIN_CATALOG_OK) {
            return false;
        }
    }

    uint32_t offset = KIN_CATALOG_HEADER_BYTES + index * KIN_CATALOG_RECORD_BYTES;
    if (f_lseek(&s_catalog_file, offset) != FR_OK) {
        return false;
    }

    uint8_t record_bytes[KIN_CATALOG_RECORD_BYTES];
    UINT read;
    if (f_read(&s_catalog_file, record_bytes, KIN_CATALOG_RECORD_BYTES, &read) != FR_OK ||
        read != KIN_CATALOG_RECORD_BYTES) {
        return false;
    }

    return kin_catalog_decode_record(record_bytes, out);
}

kin_catalog_status_t kin_catalog_put(const kin_catalog_record_t *record) {
    if (record == NULL) {
        return KIN_CATALOG_ERR_IO;
    }

    if (!s_catalog_open) {
        kin_catalog_status_t st = kin_catalog_open();
        if (st != KIN_CATALOG_OK) {
            return st;
        }
    }

    uint8_t record_bytes[KIN_CATALOG_RECORD_BYTES];
    kin_catalog_encode_record(record, record_bytes);

    uint32_t offset = KIN_CATALOG_HEADER_BYTES + s_record_count * KIN_CATALOG_RECORD_BYTES;
    if (f_lseek(&s_catalog_file, offset) != FR_OK) {
        return KIN_CATALOG_ERR_IO;
    }

    UINT written;
    if (f_write(&s_catalog_file, record_bytes, KIN_CATALOG_RECORD_BYTES, &written) != FR_OK ||
        written != KIN_CATALOG_RECORD_BYTES) {
        return KIN_CATALOG_ERR_IO;
    }

    s_record_count++;
    s_generation++;

    kin_catalog_header_t header;
    header.version = KIN_CATALOG_VERSION;
    header.record_bytes = KIN_CATALOG_RECORD_BYTES;
    header.record_count = s_record_count;
    header.generation = s_generation;

    uint8_t header_bytes[KIN_CATALOG_HEADER_BYTES];
    kin_catalog_encode_header(&header, header_bytes);

    if (f_lseek(&s_catalog_file, 0) != FR_OK) {
        return KIN_CATALOG_ERR_IO;
    }
    if (f_write(&s_catalog_file, header_bytes, KIN_CATALOG_HEADER_BYTES, &written) != FR_OK ||
        written != KIN_CATALOG_HEADER_BYTES) {
        return KIN_CATALOG_ERR_IO;
    }

    if (f_sync(&s_catalog_file) != FR_OK) {
        return KIN_CATALOG_ERR_IO;
    }

    s_last_status = KIN_CATALOG_OK;
    return s_last_status;
}

void kin_catalog_close(void) {
    if (s_catalog_open) {
        f_close(&s_catalog_file);
        s_catalog_open = false;
        s_record_count = 0;
    }
}

kin_catalog_status_t kin_catalog_remove(uint32_t id) {
    if (!s_catalog_open) {
        kin_catalog_status_t st = kin_catalog_open();
        if (st != KIN_CATALOG_OK) {
            return st;
        }
    }

    int32_t found_index = -1;
    uint32_t read_count = s_record_count;

    for (uint32_t i = 0; i < read_count; i++) {
        uint32_t offset = KIN_CATALOG_HEADER_BYTES + i * KIN_CATALOG_RECORD_BYTES;
        if (f_lseek(&s_catalog_file, offset) != FR_OK) {
            return KIN_CATALOG_ERR_IO;
        }
        uint8_t record_bytes[KIN_CATALOG_RECORD_BYTES];
        UINT read;
        if (f_read(&s_catalog_file, record_bytes, KIN_CATALOG_RECORD_BYTES, &read) != FR_OK ||
            read != KIN_CATALOG_RECORD_BYTES) {
            return KIN_CATALOG_ERR_IO;
        }
        kin_catalog_record_t rec;
        if (kin_catalog_decode_record(record_bytes, &rec) && rec.id == id) {
            found_index = (int32_t)i;
            break;
        }
    }

    if (found_index < 0) {
        return KIN_CATALOG_OK;
    }

    for (uint32_t i = (uint32_t)found_index; i < read_count - 1; i++) {
        uint32_t src_offset = KIN_CATALOG_HEADER_BYTES + (i + 1) * KIN_CATALOG_RECORD_BYTES;
        uint32_t dst_offset = KIN_CATALOG_HEADER_BYTES + i * KIN_CATALOG_RECORD_BYTES;

        uint8_t record_bytes[KIN_CATALOG_RECORD_BYTES];
        UINT read;
        if (f_lseek(&s_catalog_file, src_offset) != FR_OK) {
            return KIN_CATALOG_ERR_IO;
        }
        if (f_read(&s_catalog_file, record_bytes, KIN_CATALOG_RECORD_BYTES, &read) != FR_OK ||
            read != KIN_CATALOG_RECORD_BYTES) {
            return KIN_CATALOG_ERR_IO;
        }

        UINT written;
        if (f_lseek(&s_catalog_file, dst_offset) != FR_OK) {
            return KIN_CATALOG_ERR_IO;
        }
        if (f_write(&s_catalog_file, record_bytes, KIN_CATALOG_RECORD_BYTES, &written) != FR_OK ||
            written != KIN_CATALOG_RECORD_BYTES) {
            return KIN_CATALOG_ERR_IO;
        }
    }

    s_record_count--;
    s_generation++;

    if (f_truncate(&s_catalog_file) != FR_OK) {
        return KIN_CATALOG_ERR_IO;
    }

    kin_catalog_header_t header;
    header.version = KIN_CATALOG_VERSION;
    header.record_bytes = KIN_CATALOG_RECORD_BYTES;
    header.record_count = s_record_count;
    header.generation = s_generation;

    uint8_t header_bytes[KIN_CATALOG_HEADER_BYTES];
    kin_catalog_encode_header(&header, header_bytes);

    if (f_lseek(&s_catalog_file, 0) != FR_OK) {
        return KIN_CATALOG_ERR_IO;
    }
    UINT written;
    if (f_write(&s_catalog_file, header_bytes, KIN_CATALOG_HEADER_BYTES, &written) != FR_OK ||
        written != KIN_CATALOG_HEADER_BYTES) {
        return KIN_CATALOG_ERR_IO;
    }

    if (f_sync(&s_catalog_file) != FR_OK) {
        return KIN_CATALOG_ERR_IO;
    }

    s_last_status = KIN_CATALOG_OK;
    return s_last_status;
}

kin_catalog_status_t kin_catalog_last_status(void) {
    return s_last_status;
}

uint32_t kin_catalog_generation(void) {
    return s_generation;
}

/* ---- on-device ID3 scan ------------------------------------------------- */

static size_t id3_read_file(void *context, uint32_t offset, void *buffer, size_t length) {
    FIL *fp = (FIL *)context;
    UINT read;
    if (f_lseek(fp, offset) != FR_OK)
        return 0;
    if (f_read(fp, buffer, (UINT)length, &read) != FR_OK)
        return 0;
    return read;
}

/*
 * Returns true if the filename ends in ".mp3" (case-insensitive).
 * FatFs stores short filenames in uppercase, so this is enough.
 */
static bool is_mp3(const char *name) {
    const size_t len = strlen(name);
    return (len > 4U) && (name[len - 4U] == '.') &&
           (name[len - 3U] == 'M' || name[len - 3U] == 'm') &&
           (name[len - 2U] == 'P' || name[len - 2U] == 'p') && (name[len - 1U] == '3');
}

uint32_t kin_catalog_scan(void) {
    if (!fs_storage_ready()) {
        printf("[ERROR] catalog-scan: no volume\r\n");
        return 0;
    }

    DIR dir;
    if (f_opendir(&dir, KIN_CATALOG_MUSIC_DIR) != FR_OK) {
        printf("[INFO] catalog-scan: %s does not exist\r\n", KIN_CATALOG_MUSIC_DIR);
        return 0;
    }

    /* Reset the catalog — delete the old file and create a fresh one. */
    kin_catalog_close();
    kin_catalog_create();

    uint32_t scanned = 0;
    FILINFO fno;
    FIL fp;
    id3_reader_t reader;
    reader.read = id3_read_file;

    while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0') {
        if ((fno.fattrib & AM_DIR) != 0U) {
            continue;
        }
        if (!is_mp3(fno.fname)) {
            continue;
        }

        /* fno.fname already holds the long filename (FF_USE_LFN=1). */
        const char *name = fno.fname;
        char path[KIN_CATALOG_PATH_BYTES];
        const int path_len = snprintf(path, sizeof(path), "%s/%s", KIN_CATALOG_MUSIC_DIR, name);
        if ((size_t)path_len >= sizeof(path)) {
            printf("[WARN] catalog-scan: path too long, skipping\r\n");
            continue;
        }

        if (f_open(&fp, path, FA_READ) != FR_OK) {
            printf("[WARN] catalog-scan: cannot open %s\r\n", path);
            continue;
        }

        reader.context = &fp;
        id3_tags_t tags;
        /* f_size returns the total file size in bytes. */
        const bool has_id3 = id3_parse(&reader, (uint32_t)f_size(&fp), &tags);

        kin_catalog_record_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.id = kin_catalog_id_for_path(path);
        rec.duration_ms = has_id3 ? tags.duration_ms : 0;
        rec.audio_offset = has_id3 ? tags.audio_offset : 0;
        rec.art_offset = has_id3 ? tags.art_offset : 0;
        rec.art_length = has_id3 ? tags.art_length : 0;
        rec.art_format = has_id3 ? tags.art_format : ID3_ART_NONE;
        rec.year = has_id3 ? tags.year : 0;
        rec.track_number = has_id3 ? tags.track_number : 0;
        memcpy(rec.path, path, sizeof(rec.path));
        rec.path[sizeof(rec.path) - 1U] = '\0';
        if (has_id3) {
            memcpy(rec.title, tags.title, ID3_TEXT_BYTES);
            memcpy(rec.artist, tags.artist, ID3_TEXT_BYTES);
            memcpy(rec.album, tags.album, ID3_TEXT_BYTES);
        } else {
            /* No ID3 tag — use the filename (without extension) as the title. */
            const char *title_src = fno.fname;
            size_t dot = strlen(title_src);
            while (dot > 0U && title_src[dot] != '.')
                dot--;
            size_t copy = dot;
            if (copy > ID3_TEXT_BYTES - 1U)
                copy = ID3_TEXT_BYTES - 1U;
            memcpy(rec.title, title_src, copy);
            rec.title[copy] = '\0';
        }

        f_close(&fp);

        if (kin_catalog_put(&rec) != KIN_CATALOG_OK) {
            printf("[WARN] catalog-scan: failed to store %s\r\n", path);
            continue;
        }
        scanned++;
    }

    f_closedir(&dir);
    printf("[INFO] catalog-scan: %u track(s) found\r\n", (unsigned int)scanned);
    return scanned;
}
