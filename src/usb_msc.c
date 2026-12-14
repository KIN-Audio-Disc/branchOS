/* SPDX-License-Identifier: BSD-3-Clause */
#include "usb_msc.h"

#include <stdio.h>
#include <string.h>

#include "rtic_bridge.h"
#include "tusb.h"
#include "usb_medium.h"

/*
 * The LUN IS THE LITTLEFS PARTITION, not the whole card.
 *
 * It used to be `emmc_store_block_count() - 1` blocks of the entire medium,
 * through the `am_hal_card_*` driver, while the filesystem mounted a 4 MiB
 * partition at medium block 0 through `nsx-emmc`. Two drivers, two sizes, and a
 * host whose block 0 was the littlefs superblock without anyone saying so.
 *
 * Now every number here comes from `usb_medium_geometry()` — one derivation,
 * one binding, one card (src/usb_medium.h states the rule): a host addressing
 * LUN block 0 lands on medium block `first_block`, and a host that asks for a
 * block past the partition gets an I/O error instead of the card's tail, the
 * preserved leading area, or blocks that belong to nobody.
 *
 * That is what makes tools/provision_emmc.py possible: it writes a littlefs
 * image built for this exact geometry into the raw LUN, and the firmware mounts
 * what it wrote. macOS cannot mount littlefs, so raw blocks are the delivery
 * path, and the LUN being exactly the partition is what keeps a stray sector
 * from landing outside it.
 */
static bool s_host_owns_medium;
static bool s_medium_dirty;
static bool s_media_ejected;
static uint32_t s_access_counter;
static uint32_t s_read_blocks;
static uint32_t s_write_blocks;

/* One endpoint buffer's worth of bytes, borrowed statically: TinyUSB hands us a
 * buffer for both directions, but the capacity callback must answer before any
 * transfer has happened, so the geometry is queried rather than remembered. */
static uint32_t lun_block_bytes(void) {
    usb_medium_geometry_t geom;

    if (usb_medium_geometry(&geom) != KIN_EMMC_OK || geom.block_bytes == 0u) {
        return 0u;
    }
    return geom.block_bytes;
}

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

/* Step 5b: the vendored Apollo5 DCD ISR is not edited. CMake renames its
 * `am_usb_isr` symbol to `am_usb_isr_dcd` in the BUILT TinyUSB archive and
 * wraps `am_usb_isr` at link time, so vector 43 (external IRQ 27) enters here.
 * The original handler runs first; then exactly one am_software3_isr pend
 * reaches the RTIC usb task, which calls usb_msc_task() and nothing else. */
extern void am_usb_isr_dcd(void);

// NOLINTNEXTLINE(bugprone-reserved-identifier) -- GNU ld --wrap ABI
void __real_am_usb_isr(void) {
    am_usb_isr_dcd();
}

// NOLINTNEXTLINE(bugprone-reserved-identifier) -- GNU ld --wrap ABI
void __wrap_am_usb_isr(void) {
    __real_am_usb_isr();
    ap510_rtic_usb_event();
}

bool usb_msc_connected(void) {
    return tud_mounted();
}

bool usb_msc_medium_ready(void) {
    usb_medium_geometry_t geom;

    if (usb_medium_geometry(&geom) != KIN_EMMC_OK) {
        return false;
    }
    return (geom.block_count != 0u && geom.block_bytes != 0u);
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

    /* No bound medium means no drive: the medium is what says whether there is
     * a partition at all, and this is the firmware's own answer rather than a
     * second driver's opinion (src/usb_medium.h). */
    if (!usb_msc_medium_ready()) {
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
    usb_medium_geometry_t geom;
    (void)lun;

    if (usb_medium_geometry(&geom) != KIN_EMMC_OK || geom.block_count == 0u) {
        *block_count = 0U;
        *block_size = (uint16_t)KIN_EMMC_MEDIUM_BLOCK_BYTES;
        return;
    }

    /* The partition, exactly: LUN block 0 is medium block `first_block` and the
     * last LUN block is the partition's last block. Nothing is reserved off the
     * end here because the bytes after the partition are not this LUN's to
     * hide — they never belonged to it. */
    *block_count = geom.block_count;
    *block_size = (uint16_t)geom.block_bytes;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer,
                          uint32_t bufsize) {
    (void)lun;

    const uint32_t block_bytes = lun_block_bytes();
    if (block_bytes == 0u) {
        return -1;
    }
    /*
     * A non-zero offset would mean a transfer starting mid-block. The endpoint
     * buffer is exactly one block (CFG_TUD_MSC_EP_BUFSIZE, src/usb/tusb_config.h,
     * equals KIN_EMMC_MEDIUM_BLOCK_BYTES), so the class never generates that
     * here; rejecting it is cheaper than a partial-block read path that is
     * never hit.
     */
    if ((offset != 0U) || ((bufsize % block_bytes) != 0U)) {
        return -1;
    }

    const uint32_t blocks = bufsize / block_bytes;
    if (usb_medium_read_blocks(lba, blocks, buffer) != KIN_EMMC_OK) {
        return -1;
    }

    s_read_blocks += blocks;
    return (int32_t)bufsize;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer,
                           uint32_t bufsize) {
    (void)lun;

    const uint32_t block_bytes = lun_block_bytes();
    if (block_bytes == 0u) {
        return -1;
    }
    if ((offset != 0U) || ((bufsize % block_bytes) != 0U)) {
        return -1;
    }

    const uint32_t blocks = bufsize / block_bytes;
    if (usb_medium_write_blocks(lba, blocks, buffer) != KIN_EMMC_OK) {
        return -1;
    }

    s_write_blocks += blocks;
    /*
     * Anything the device had cached about the filesystem is now suspect, and
     * stays suspect until it remounts - which it cannot do while the host still
     * holds the volume. usb_medium_service() is what reads this flag, once,
     * after the host lets go (src/usb_medium.c).
     */
    s_medium_dirty = true;
    return (int32_t)bufsize;
}

bool tud_msc_is_writable_cb(uint8_t lun) {
    (void)lun;
    return usb_msc_medium_ready();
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
