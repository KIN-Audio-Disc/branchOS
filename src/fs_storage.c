/* SPDX-License-Identifier: BSD-3-Clause */
#include "fs_storage.h"

#include <stdio.h>
#include <string.h>

#include "diskio.h"
#include "emmc_store.h"
#include "ff.h"

/*
 * The last block is reserved for the eMMC bring-up signature, and the 66
 * blocks below it for the panic-dump crash record (docs/PANIC_DUMP_SPEC.md
 * §1.1/§1.2): the slot is [maxBlks-67, maxBlks-1), the signature block is
 * maxBlks-1. The volume stops 67 blocks short of the card so neither the
 * selftest nor the panic flusher can ever land on user data. Images built
 * with any AP510_ENABLE_PANIC_DUMP value agree on this layout — the
 * reservation is unconditional (spec §5).
 */
#define FS_RESERVED_TAIL_BLOCKS 67U

/*
 * mkfs scratch. FatFs wants at least one sector and does better with more;
 * 4 KB keeps cluster-table construction off the task stack, which is 2048 words
 * and already carries the BLE stack.
 */
#define FS_WORK_BYTES 4096U

/*
 * Volume name. FAT32 labels are 11 characters of OEM charset, upper case by
 * convention - anything longer or lower case is silently mangled by some
 * hosts, so keep it short and shouty.
 */
#define FS_VOLUME_LABEL "KIN MEDIA"

static FATFS s_fatfs;
static bool s_ready;
static bool s_formatted;
static fs_storage_status_t s_last_status = FS_STORAGE_OK;
static uint8_t s_work[FS_WORK_BYTES] __attribute__((aligned(16)));

/* ---- FatFs diskio glue ------------------------------------------------- */

DSTATUS disk_initialize(BYTE pdrv) {
    (void)pdrv;
    /*
     * emmc_store_init() already ran at boot. Re-running it here would reset the
     * card underneath a mounted volume, so this only reports what is true.
     */
    return emmc_store_ready() ? 0 : STA_NOINIT;
}

DSTATUS disk_status(BYTE pdrv) {
    (void)pdrv;
    return emmc_store_ready() ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
    (void)pdrv;
    if (!emmc_store_ready()) {
        return RES_NOTRDY;
    }
    if (emmc_store_read((uint32_t)sector, (uint32_t)count, buff) != EMMC_STORE_OK) {
        return RES_ERROR;
    }
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count) {
    (void)pdrv;
    if (!emmc_store_ready()) {
        return RES_NOTRDY;
    }
    if (emmc_store_write((uint32_t)sector, (uint32_t)count, buff) != EMMC_STORE_OK) {
        return RES_ERROR;
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff) {
    (void)pdrv;
    if (!emmc_store_ready()) {
        return RES_NOTRDY;
    }

    switch (cmd) {
    case CTRL_SYNC:
        /* Writes are synchronous, so there is nothing buffered to flush. */
        return RES_OK;

    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = (LBA_t)(emmc_store_block_count() - FS_RESERVED_TAIL_BLOCKS);
        return RES_OK;

    case GET_SECTOR_SIZE:
        *(WORD *)buff = (WORD)emmc_store_block_size();
        return RES_OK;

    case GET_BLOCK_SIZE:
        /*
         * Erase-block size in sectors. eMMC manages erase internally behind its
         * FTL, so there is no value here that helps FatFs align anything; 1
         * means "no preference" rather than a real geometry claim.
         */
        *(DWORD *)buff = 1U;
        return RES_OK;

    default:
        return RES_PARERR;
    }
}

/* ---- Volume management -------------------------------------------------- */

static fs_storage_status_t fail(fs_storage_status_t status, const char *what, FRESULT result) {
    s_last_status = status;
    printf("[ERROR] fs: %s failed (fr=%d)\r\n", what, (int)result);
    return status;
}

/*
 * Name the volume, but only if it does not have a name already.
 *
 * A freshly formatted FAT volume has an empty label, which every host renders
 * as some flavour of "NO NAME". Naming it here means the drive introduces
 * itself the moment it appears in Finder.
 *
 * Deliberately not unconditional: renaming a volume is the user's call, and
 * silently reverting their choice on every boot would be obnoxious. This only
 * fills in a blank, so it also repairs a volume formatted before labels were
 * enabled without ever fighting a deliberate rename.
 */
static void apply_volume_label(void) {
    char label[FF_MAX_LFN + 1];

    label[0] = '\0';
    if (f_getlabel("", label, NULL) != FR_OK) {
        return;
    }
    if (label[0] != '\0') {
        return;
    }
    if (f_setlabel(FS_VOLUME_LABEL) != FR_OK) {
        printf("[WARN] fs: could not set the volume label\r\n");
        return;
    }
    printf("[INFO] fs: volume labelled %s\r\n", FS_VOLUME_LABEL);
}

fs_storage_status_t fs_storage_mount(void) {
    s_ready = false;
    s_formatted = false;

    if (!emmc_store_ready()) {
        s_last_status = FS_STORAGE_ERR_NO_MEDIUM;
        return FS_STORAGE_ERR_NO_MEDIUM;
    }

    /* opt = 1: mount now rather than lazily, so failures surface here. */
    FRESULT result = f_mount(&s_fatfs, "", 1);

    if (result == FR_NO_FILESYSTEM) {
        /*
         * First boot on a blank card. Format once, and only for this specific
         * result - reformatting on any other error would turn a transient read
         * failure into permanent data loss.
         *
         * FM_FAT32 rather than FM_ANY: at 7.8 GB, FAT16 cannot address the
         * volume, and letting FatFs choose risks exFAT, which needs a licence
         * flag and is not what every host mounts blindly.
         */
        printf("[INFO] fs: no filesystem, formatting FAT32\r\n");
        const MKFS_PARM parm = {
            .fmt = FM_FAT32,
            .n_fat = 1U,
            .align = 0U,
            .n_root = 0U,
            .au_size = 0U,
        };
        result = f_mkfs("", &parm, s_work, sizeof(s_work));
        if (result != FR_OK) {
            return fail(FS_STORAGE_ERR_FORMAT, "mkfs", result);
        }
        s_formatted = true;
        result = f_mount(&s_fatfs, "", 1);
    }

    if (result != FR_OK) {
        return fail(FS_STORAGE_ERR_MOUNT, "mount", result);
    }

    s_ready = true;
    s_last_status = FS_STORAGE_OK;
    apply_volume_label();
    printf("[INFO] fs: mounted%s, %lu MB free of %lu MB\r\n",
           s_formatted ? " (newly formatted)" : "",
           (unsigned long)(fs_storage_free_bytes() / ((uint64_t)1024U * 1024U)),
           (unsigned long)(fs_storage_total_bytes() / ((uint64_t)1024U * 1024U)));
    return FS_STORAGE_OK;
}

bool fs_storage_ready(void) {
    return s_ready;
}

bool fs_storage_was_formatted(void) {
    return s_formatted;
}

uint64_t fs_storage_total_bytes(void) {
    if (!s_ready) {
        return 0U;
    }
    /* n_fatent counts allocated entries including two reserved, so -2. */
    const uint64_t clusters = (uint64_t)(s_fatfs.n_fatent - 2U);
    return clusters * s_fatfs.csize * emmc_store_block_size();
}

uint64_t fs_storage_free_bytes(void) {
    if (!s_ready) {
        return 0U;
    }
    DWORD free_clusters = 0U;
    FATFS *fs = NULL;
    if (f_getfree("", &free_clusters, &fs) != FR_OK) {
        return 0U;
    }
    return (uint64_t)free_clusters * s_fatfs.csize * emmc_store_block_size();
}

int32_t fs_storage_root_entries(void) {
    if (!s_ready) {
        return -1;
    }

    DIR dir;
    if (f_opendir(&dir, "/") != FR_OK) {
        return -1;
    }

    int32_t entries = 0;
    for (;;) {
        FILINFO info;
        if ((f_readdir(&dir, &info) != FR_OK) || (info.fname[0] == '\0')) {
            break;
        }
        entries++;
    }
    (void)f_closedir(&dir);
    return entries;
}

fs_storage_status_t fs_storage_last_status(void) {
    return s_last_status;
}

fs_storage_status_t fs_storage_selftest(void) {
    static const char kPath[] = "/.kin_selftest";
    static const char kPayload[] = "KIN storage selftest";

    if (!s_ready) {
        return FS_STORAGE_ERR_NO_MEDIUM;
    }

    FIL file;
    FRESULT result = f_open(&file, kPath, FA_CREATE_ALWAYS | FA_WRITE);
    if (result != FR_OK) {
        return fail(FS_STORAGE_ERR_IO, "selftest open write", result);
    }

    UINT written = 0U;
    result = f_write(&file, kPayload, sizeof(kPayload), &written);
    const FRESULT close_result = f_close(&file);
    if ((result != FR_OK) || (written != sizeof(kPayload)) || (close_result != FR_OK)) {
        return fail(FS_STORAGE_ERR_IO, "selftest write", result);
    }

    char readback[sizeof(kPayload)];
    memset(readback, 0, sizeof(readback));

    result = f_open(&file, kPath, FA_READ);
    if (result != FR_OK) {
        return fail(FS_STORAGE_ERR_IO, "selftest open read", result);
    }
    UINT read = 0U;
    result = f_read(&file, readback, sizeof(readback), &read);
    (void)f_close(&file);
    if ((result != FR_OK) || (read != sizeof(kPayload)) ||
        (memcmp(readback, kPayload, sizeof(kPayload)) != 0)) {
        return fail(FS_STORAGE_ERR_IO, "selftest readback", result);
    }

    /*
     * Remove it again. A stray dotfile in the root of a volume the user is
     * about to see in Finder is untidy, and leaving it would also mean the
     * selftest stops exercising the create path after the first boot.
     */
    (void)f_unlink(kPath);

    printf("[INFO] fs: selftest PASS (file round trip)\r\n");
    s_last_status = FS_STORAGE_OK;
    return FS_STORAGE_OK;
}
