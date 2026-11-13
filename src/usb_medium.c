/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * usb_medium.c — the geometry the LUN and the provisioner share, and the
 * ownership handshake that keeps a host and the filesystem off the medium at
 * the same time. src/usb_medium.h states the rule and the reason; this file is
 * the implementation of it and nothing else.
 *
 * What is deliberately NOT here:
 *
 *   - a geometry derivation. There is exactly one, `derive_geometry` in
 *     src/storage_emmc.c, and this module reads its result instead of
 *     recomputing it. A second derivation is how the filesystem and the LUN
 *     came to disagree in the first place.
 *   - a block driver. Reads and writes go through the bound
 *     `kin_storage_emmc_t` — the same instance littlefs is mounted over — so a
 *     host and the device cannot be talking to two different SDIO states.
 *   - a second boot state. main.c's `kin_storage_boot_t` is registered here by
 *     `kin_storage_boot()`; the module holds a pointer, never a copy.
 *
 * No heap, no float, no RNG, no clock. The only libc call is printf, for the
 * transition lines, which is what the rest of the boot path uses too.
 */
#include "usb_medium.h"

#include <stddef.h>
#include <stdio.h>

#if defined(AP510_ENABLE_USB_MSC)
#include "usb_msc.h"
#endif

/* The live boot state. One, because the medium is a singleton and littlefs'
 * static caches allow exactly one mounted image (src/storage_lfs.h,
 * KIN_LFS_ERR_BUSY). Registration is by pointer: the struct belongs to main.c
 * and outlives every call here. */
static kin_storage_boot_t *s_boot;
static int s_state = USB_MEDIUM_STATE_IDLE;
static uint32_t s_handoffs;

/* ---- the live boot state ---- */

void usb_medium_live_set(kin_storage_boot_t *boot) {
    s_boot = boot;
    if (boot != NULL) {
        s_state = (boot->fs_mounted != 0) ? USB_MEDIUM_STATE_MOUNTED : USB_MEDIUM_STATE_UNMOUNTED;
    } else {
        s_state = USB_MEDIUM_STATE_IDLE;
    }
}

void usb_medium_live_clear(const kin_storage_boot_t *boot) {
    if (boot == NULL || s_boot != boot) {
        return; /* not ours to clear: a different boot state owns the medium */
    }
    s_boot = NULL;
    s_state = USB_MEDIUM_STATE_IDLE;
}

/* ---- geometry ---- */

static void geometry_zero(usb_medium_geometry_t *out) {
    out->first_block = 0u;
    out->block_count = 0u;
    out->block_bytes = 0u;
    out->capacity_bytes = 0u;
    out->measured_blocks = 0u;
    out->bound = 0;
}

int usb_medium_geometry(usb_medium_geometry_t *out) {
    const kin_storage_boot_t *boot = s_boot;

    if (out == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    geometry_zero(out);
    if (boot == NULL || boot->dev.bound == 0 || boot->dev.api == NULL) {
        return KIN_EMMC_ERR_UNBOUND;
    }

    out->first_block = boot->dev.first_block;
    out->block_count = boot->dev.block_count;
    out->block_bytes = boot->dev.geom.page_size;
    out->capacity_bytes = boot->dev.geom.capacity;
    out->measured_blocks = boot->dev.medium.block_count;
    out->bound = 1;
    return KIN_EMMC_OK;
}

/* ---- raw blocks, in LUN addressing ---- */

/* Both calls share this. `count` blocks starting at LUN `lba` are translated to
 * absolute medium blocks by adding the partition's first block, exactly as the
 * littlefs vtable does (src/storage_emmc.c, emmc_read/emmc_write), so the two
 * paths cannot disagree about where the partition starts. */
static int medium_transfer(uint32_t lba, uint32_t count, uint8_t *buf, int is_write) {
    kin_storage_boot_t *boot = s_boot;
    kin_storage_emmc_t *dev;

    if (boot == NULL || boot->dev.bound == 0 || boot->dev.api == NULL) {
        return KIN_EMMC_ERR_UNBOUND;
    }
    if (count == 0u) {
        return KIN_EMMC_OK; /* nothing asked for, nothing to translate */
    }
    if (buf == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    dev = &boot->dev;
    /* Expressed as a subtraction so `lba + count` cannot wrap. A host that asks
     * for a block past the partition gets KIN_EMMC_ERR_RANGE and the transfer
     * never reaches the card. */
    if (lba >= dev->block_count || count > dev->block_count - lba) {
        return KIN_EMMC_ERR_RANGE;
    }
    if (is_write) {
        if (dev->api->write == NULL) {
            return KIN_EMMC_ERR_ARG;
        }
        return dev->api->write(dev->first_block + lba, count, buf);
    }
    if (dev->api->read == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    return dev->api->read(dev->first_block + lba, count, buf);
}

int usb_medium_read_blocks(uint32_t lba, uint32_t count, uint8_t *out) {
    return medium_transfer(lba, count, out, 0);
}

int usb_medium_write_blocks(uint32_t lba, uint32_t count, uint8_t *in) {
    return medium_transfer(lba, count, in, 1);
}

/* ---- the ownership handshake ---- */

const char *usb_medium_state_name(int state) {
    switch (state) {
    case USB_MEDIUM_STATE_IDLE:
        return "idle";
    case USB_MEDIUM_STATE_MOUNTED:
        return "mounted";
    case USB_MEDIUM_STATE_HOST_OWNED:
        return "host-owned";
    case USB_MEDIUM_STATE_UNMOUNTED:
        return "unmounted";
    default:
        return "unknown";
    }
}

int usb_medium_state(void) {
    const kin_storage_boot_t *boot = s_boot;

    /* HOST_OWNED is a decision, the others are facts about the boot state.
     * Deriving them rather than caching them is what keeps the answer true when
     * `kin_storage_boot` registers its struct before it has mounted anything:
     * a cached "unmounted" would still be reported after the mount succeeded. */
    if (s_state == USB_MEDIUM_STATE_HOST_OWNED) {
        return USB_MEDIUM_STATE_HOST_OWNED;
    }
    if (boot == NULL) {
        return USB_MEDIUM_STATE_IDLE;
    }
    return (boot->fs_mounted != 0) ? USB_MEDIUM_STATE_MOUNTED : USB_MEDIUM_STATE_UNMOUNTED;
}

uint32_t usb_medium_handoffs(void) {
    return s_handoffs;
}

int usb_medium_start(void) {
    usb_medium_geometry_t geom;
    const int bound = (usb_medium_geometry(&geom) == KIN_EMMC_OK) ? 1 : 0;

    /* THE CAPACITY, SAID HONESTLY — in every image, not only the one that
     * exports a drive. Two different claims live in this line and it keeps them
     * apart: the partition (a build option, 64 MiB by default) and what the
     * medium reported (nsx-emmc reports nothing — it does not parse the card's
     * CSD/EXT-CSD). Printing the option as though it were a measurement of the
     * fitted card would be a guess dressed as a fact, so when the medium states
     * no capacity this says exactly that instead. */
    if (bound) {
        printf("[INFO] storage: partition %lu B = %lu x %lu B littlefs blocks at medium block %lu "
               "(%lu B per block); capacity %s\r\n",
               (unsigned long)geom.capacity_bytes,
               (unsigned long)(geom.capacity_bytes / KIN_EMMC_LFS_BLOCK_BYTES),
               (unsigned long)KIN_EMMC_LFS_BLOCK_BYTES, (unsigned long)geom.first_block,
               (unsigned long)geom.block_bytes,
               (geom.measured_blocks == 0u) ? "from the build option (the medium reports none)"
                                            : "as the medium reported it");
    }

#if defined(AP510_ENABLE_USB_MSC)
    if (!usb_msc_init()) {
        printf("[ERROR] usb: mass storage refused to initialise; the medium is not exported\r\n");
        return 0;
    }
    if (bound) {
        printf("[INFO] usb: the LUN is that partition: %lu blocks of %lu B at medium block %lu\r\n",
               (unsigned long)geom.block_count, (unsigned long)geom.block_bytes,
               (unsigned long)geom.first_block);
    } else {
        printf("[WARN] usb: mass storage up but no medium bound; the host sees no drive\r\n");
    }
    return 1;
#else
    /* No mass storage in this image: nothing to hand the medium to. The
     * ownership policy in usb_medium_service() is inert too. */
    (void)bound;
    return 1;
#endif
}

void usb_medium_service(void) {
#if defined(AP510_ENABLE_USB_MSC)
    kin_storage_boot_t *boot = s_boot;

    if (boot == NULL) {
        return; /* nothing to hand over */
    }

    if (usb_msc_host_owns_medium()) {
        /* A host is mounted: it believes it owns every block and caches
         * directory data. The filesystem must be OFF the medium — not merely
         * idle — before the first of the host's writes lands, so it is
         * unmounted here, once, on the transition into host ownership. */
        if (s_state != USB_MEDIUM_STATE_HOST_OWNED) {
            if (boot->fs_mounted != 0) {
                (void)kin_storage_boot_unmount(boot);
            }
            s_state = USB_MEDIUM_STATE_HOST_OWNED;
            s_handoffs++;
            printf("[INFO] medium: host owns the volume; filesystem unmounted\r\n");
        }
        return;
    }

    if (s_state == USB_MEDIUM_STATE_HOST_OWNED) {
        /* THE RULE, in one step: after the host releases the medium the volume
         * is mounted again — once, from the boot state, through the same
         * sequence boot used. A volume the host only read needs this as much as
         * one it wrote: the filesystem was unmounted for the whole window, so
         * "remount if dirty" would leave a device that was merely inspected
         * with no library until it was power-cycled.
         *
         * The dirty flag is consumed here rather than consulted as a
         * condition. It is what makes the difference between the two lines this
         * prints, and it is cleared in the same step so a later tick cannot
         * remount a second time. littlefs' single-image caches are why that
         * matters: `kin_storage_boot_mount` unmounts anything it finds first,
         * so a re-entry costs a full remount rather than failing BUSY. */
        const int dirty = usb_msc_medium_dirty() ? 1 : 0;
        if (dirty) {
            usb_msc_clear_dirty();
        }
        (void)kin_storage_boot_mount(boot);
        s_state = (boot->fs_mounted != 0) ? USB_MEDIUM_STATE_MOUNTED : USB_MEDIUM_STATE_UNMOUNTED;
        printf("[INFO] medium: host released a volume it %s; filesystem %s (fs=%s catalog=%s)\r\n",
               (dirty != 0) ? "wrote" : "only read",
               (boot->fs_mounted != 0) ? "remounted" : "REFUSED to remount",
               kin_lfs_status_name(boot->fs_status), kin_catalog_status_name(boot->catalog_status));
        return;
    }
#else
    /* No mass storage in this image: the filesystem keeps the medium for the
     * whole run and this policy has nobody to hand it to. */
#endif
}
