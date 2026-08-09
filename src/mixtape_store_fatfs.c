/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * FatFs-backed mixtape_io_t for the device (HEAVEN.md §5).
 *
 * The mixtape store is host-testable behind a small I/O vtable; this is the
 * firmware binding: open/read/write/seek/rename/close/delete on the .kin
 * volume via FatFs. The store writes to a ".tmp" staging path and renames
 * over the live file, so power loss mid-commit leaves the previous version
 * intact (dual-slot commit).
 *
 * Compiled only for the firmware build (AP510_FIRMWARE), mirroring the store
 * header's contract; host tests supply their own in-memory fake instead.
 */
#include "mixtape_store.h"

#include <stdint.h>
#include <string.h>

#include "ff.h"
#include "fs_storage.h"

static FIL s_mixtape_file;
static bool s_mixtape_file_open;

static bool mixtape_fatfs_open(const char *path, uint8_t mode) {
    if (s_mixtape_file_open) {
        f_close(&s_mixtape_file);
        s_mixtape_file_open = false;
    }
    FRESULT fr;
    if (mode == 1U) {
        /* Write mode: truncate/create. */
        fr = f_open(&s_mixtape_file, path, FA_WRITE | FA_CREATE_ALWAYS);
    } else {
        fr = f_open(&s_mixtape_file, path, FA_READ);
    }
    if (fr != FR_OK) {
        return false;
    }
    s_mixtape_file_open = true;
    return true;
}

static bool mixtape_fatfs_read(void *dst, uint32_t size) {
    if (!s_mixtape_file_open) {
        return false;
    }
    UINT read = 0U;
    if (f_read(&s_mixtape_file, dst, (UINT)size, &read) != FR_OK || read != (UINT)size) {
        return false;
    }
    return true;
}

static bool mixtape_fatfs_write(const void *src, uint32_t size) {
    if (!s_mixtape_file_open) {
        return false;
    }
    UINT written = 0U;
    if (f_write(&s_mixtape_file, src, (UINT)size, &written) != FR_OK ||
        written != (UINT)size) {
        return false;
    }
    return true;
}

static bool mixtape_fatfs_seek(uint32_t offset) {
    if (!s_mixtape_file_open) {
        return false;
    }
    return f_lseek(&s_mixtape_file, (FSIZE_t)offset) == FR_OK;
}

static bool mixtape_fatfs_rename(const char *from, const char *to) {
    return f_rename(from, to) == FR_OK;
}

static bool mixtape_fatfs_close(void) {
    if (!s_mixtape_file_open) {
        return true;
    }
    const bool ok = f_close(&s_mixtape_file) == FR_OK;
    s_mixtape_file_open = false;
    return ok;
}

static bool mixtape_fatfs_remove(const char *path) {
    return f_unlink(path) == FR_OK || f_stat(path, NULL) == FR_NO_FILE;
}

/* The device io binding. The store is initialized by the library task once
 * storage is ready; see app_runtime.c. */
const mixtape_io_t *mixtape_store_fatfs_io(void) {
    static const mixtape_io_t io = {
        .open = mixtape_fatfs_open,
        .read = mixtape_fatfs_read,
        .write = mixtape_fatfs_write,
        .seek = mixtape_fatfs_seek,
        .rename = mixtape_fatfs_rename,
        .close = mixtape_fatfs_close,
        .remove = mixtape_fatfs_remove,
    };
    return &io;
}
