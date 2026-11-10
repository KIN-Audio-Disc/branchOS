/* SPDX-License-Identifier: BSD-3-Clause */
#include "usb_msc.h"

#include <stdio.h>
#include <string.h>

#include "emmc_store.h"
#include "tusb.h"

/*
 * The volume handed to the host stops one block short of the card, matching
 * fs_storage's reserved tail. If the host saw the whole card it could allocate
 * the eMMC signature block, and the bring-up selftest and the filesystem would
 * quietly fight over it.
 */
#define USB_MSC_RESERVED_TAIL_BLOCKS 1U

static bool s_host_owns_medium;
static bool s_medium_dirty;
static bool s_media_ejected;
static uint32_t s_access_counter;
static uint32_t s_read_blocks;
static uint32_t s_write_blocks;

bool usb_msc_init(void) {
    if (!tusb_init()) {
        printf("[ERROR] usb: tusb_init failed\r\n");
        return false;
    }
    printf("[INFO] usb: mass storage device started\r\n");
    return true;
}

void usb_msc_task(void) {
    tud_task();
}

bool usb_msc_connected(void) {
    return tud_mounted();
}

bool usb_msc_host_owns_medium(void) {
    /*
     * A configured host owns the medium, full stop.
     *
     * This used to also release on an inactivity timeout, on the theory that a
     * mounted host polls TEST UNIT READY continuously. It does not: a host can
     * sit mounted and idle, and releasing then let the device rebuild the
     * catalog underneath a live FAT cache. The host's next read returned an I/O
     * error, which is the corruption this whole handoff exists to prevent.
     *
     * tud_mounted() is the honest signal - it is true from configuration until
     * the cable is pulled or the host suspends. An explicit SCSI eject still
     * hands the medium back early, because a host that ejects has flushed and
     * genuinely let go.
     */
    return s_host_owns_medium && tud_mounted();
}

bool usb_msc_medium_dirty(void) {
    return s_medium_dirty;
}

void usb_msc_clear_dirty(void) {
    s_medium_dirty = false;
}

uint32_t usb_msc_access_counter(void) {
    return s_access_counter;
}

uint32_t usb_msc_read_blocks(void) {
    return s_read_blocks;
}

uint32_t usb_msc_write_blocks(void) {
    return s_write_blocks;
}

/* ---- TinyUSB device callbacks ------------------------------------------- */

void tud_mount_cb(void) {
    printf("[INFO] usb: host attached\r\n");
}

void tud_umount_cb(void) {
    s_host_owns_medium = false;
    s_media_ejected = false;
    printf("[INFO] usb: host detached\r\n");
}

void tud_suspend_cb(bool remote_wakeup_en) {
    (void)remote_wakeup_en;
    s_host_owns_medium = false;
}

void tud_resume_cb(void) {
}

/* ---- MSC callbacks ------------------------------------------------------ */

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16],
                        uint8_t product_rev[4]) {
    (void)lun;
    /* SCSI pads these with spaces, not NULs, and they are not NUL-terminated. */
    memcpy(vendor_id, "KIN     ", 8);           // NOLINT: space-padded SCSI field
    memcpy(product_id, "Music Storage   ", 16); // NOLINT: space-padded SCSI field
    memcpy(product_rev, "1.0 ", 4);             // NOLINT: space-padded SCSI field
}

bool tud_msc_test_unit_ready_cb(uint8_t lun) {
    (void)lun;

    if (!emmc_store_ready()) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);
        return false;
    }

    /* After a software eject, report no medium until the cable is pulled. */
    if (s_media_ejected) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);
        return false;
    }

    s_host_owns_medium = true;
    s_access_counter++;
    return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size) {
    (void)lun;

    if (!emmc_store_ready()) {
        *block_count = 0U;
        *block_size = 512U;
        return;
    }

    *block_count = emmc_store_block_count() - USB_MSC_RESERVED_TAIL_BLOCKS;
    *block_size = (uint16_t)emmc_store_block_size();
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer,
                          uint32_t bufsize) {
    (void)lun;

    if (!emmc_store_ready()) {
        return -1;
    }
    /*
     * A non-zero offset would mean a transfer starting mid-block. The endpoint
     * buffer is exactly one block, so the class never generates that here;
     * rejecting it is cheaper than a partial-block read path that is never hit.
     */
    if ((offset != 0U) || ((bufsize % emmc_store_block_size()) != 0U)) {
        return -1;
    }

    const uint32_t blocks = bufsize / emmc_store_block_size();
    if (emmc_store_read(lba, blocks, buffer) != EMMC_STORE_OK) {
        return -1;
    }

    s_read_blocks += blocks;
    return (int32_t)bufsize;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer,
                           uint32_t bufsize) {
    (void)lun;

    if (!emmc_store_ready()) {
        return -1;
    }
    if ((offset != 0U) || ((bufsize % emmc_store_block_size()) != 0U)) {
        return -1;
    }

    const uint32_t blocks = bufsize / emmc_store_block_size();
    if (emmc_store_write(lba, blocks, buffer) != EMMC_STORE_OK) {
        return -1;
    }

    s_write_blocks += blocks;
    /*
     * Anything the device had cached about the filesystem is now suspect, and
     * stays suspect until it remounts - which it cannot do while the host still
     * holds the volume.
     */
    s_medium_dirty = true;
    return (int32_t)bufsize;
}

bool tud_msc_is_writable_cb(uint8_t lun) {
    (void)lun;
    return emmc_store_ready();
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void *buffer, uint16_t bufsize) {
    (void)lun;
    (void)buffer;
    (void)bufsize;

    /*
     * Everything the class handles itself has already been dealt with. The rest
     * are commands this device genuinely does not implement, and saying so is
     * correct - claiming success would leave the host waiting for data that
     * never arrives.
     */
    switch (scsi_cmd[0]) {
    default:
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
        return -1;
    }
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject) {
    (void)lun;
    (void)power_condition;

    if (load_eject && !start) {
        s_host_owns_medium = false;
        s_media_ejected = true;
        printf("[INFO] usb: host ejected the volume; medium disabled until replug\r\n");
    }
    if (load_eject && start) {
        /* Host is asking us to start the medium again. Honour it. */
        s_media_ejected = false;
        s_host_owns_medium = false;
        printf("[INFO] usb: host re-enabled the volume\r\n");
    }
    return true;
}
