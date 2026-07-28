#include "kin_catalog.h"

#include <stdio.h>
#include <string.h>

#include "ff.h"
#include "fs_storage.h"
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
