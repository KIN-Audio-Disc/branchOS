/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The music filesystem: FAT on the eMMC.
 *
 * FAT is not chosen for elegance. It is chosen because the same bytes have to
 * be readable by a host over USB mass storage, and FAT is what every host
 * mounts without a driver. That single constraint decides the format, and it is
 * what lets music be managed with Finder rather than a bespoke tool.
 *
 * Layered strictly on emmc_store, which stays the only owner of the card. The
 * mass-storage class will hand the host those same blocks, so device and host
 * see one medium rather than two views that can drift apart.
 */
#ifndef AP510_FS_STORAGE_H
#define AP510_FS_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    FS_STORAGE_OK = 0,
    FS_STORAGE_ERR_NO_MEDIUM, /* eMMC never came up */
    FS_STORAGE_ERR_MOUNT,     /* medium is there, FAT is not readable */
    FS_STORAGE_ERR_FORMAT,    /* mkfs refused */
    FS_STORAGE_ERR_IO,
} fs_storage_status_t;

/*
 * Mount the volume, formatting it once if there is no filesystem yet.
 *
 * A blank card is the expected state of a new board, so "no filesystem" is not
 * an error worth stopping for - it is the first-boot path. Anything else is
 * left alone: a volume that mounts is never reformatted, because doing so on a
 * transient read error would silently destroy the user's music.
 */
fs_storage_status_t fs_storage_mount(void);

/* True once a volume is mounted and usable. */
bool fs_storage_ready(void);

/* True if the last mount had to create the filesystem. */
bool fs_storage_was_formatted(void);

/* Free and total space in bytes; both zero when not mounted. */
uint64_t fs_storage_total_bytes(void);
uint64_t fs_storage_free_bytes(void);

/* Number of entries in the root directory, or -1 when not mounted. */
int32_t fs_storage_root_entries(void);

fs_storage_status_t fs_storage_last_status(void);

/*
 * Prove the filesystem end to end: create a file, write, read back, remove.
 *
 * Same reasoning as the eMMC selftest. Mounting only shows the boot sector
 * parses; until something round-trips a file, the read/write/allocate paths are
 * unexercised, and with --gc-sections most of them are not even linked.
 */
fs_storage_status_t fs_storage_selftest(void);

#endif
