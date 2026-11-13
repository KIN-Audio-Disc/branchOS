/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * USB mass storage: the littlefs partition as a drive the host can address.
 *
 * THE VOLUME IS THE PARTITION, NOT THE CARD. `tud_msc_capacity_cb`
 * (src/usb_msc.c) reports exactly the blocks the filesystem is mounted over,
 * read from the one geometry derivation in src/storage_emmc.c through
 * `usb_medium_geometry()` (src/usb_medium.h). LUN block 0 is the partition's
 * first block; a request past the end of the partition is refused instead of
 * reaching the card's tail or the preserved leading area. Both directions go
 * through the same bound `kin_storage_emmc_t` the filesystem uses, so the host
 * and the device cannot be talking to two different drivers over one card.
 *
 * That is what lets a single host command write a littlefs image into the drive
 * (`tools/provision_emmc.py`), which is the delivery path for the catalogue:
 * macOS cannot mount littlefs, so the image crosses as raw blocks and the
 * firmware mounts what was written.
 *
 * Ownership is the part that needs care. While a host has the volume open it
 * believes it owns every block, and it caches directory data. If the device
 * also wrote to the filesystem in that window, the host's cache and the medium
 * would silently disagree and the result would be a corrupt volume. So the two
 * never mount at once: usb_msc_host_owns_medium() is true from the moment a
 * host starts talking to the LUN, and the filesystem is unmounted for that
 * whole window by `usb_medium_service()` (src/usb_medium.c), which the `library`
 * task of src/system_tasks.c runs every tick. When the host lets go, a volume it
 * wrote to is mounted again once, from the boot state.
 */
#ifndef AP510_USB_MSC_H
#define AP510_USB_MSC_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Bring up the USB device stack. Safe to call when the eMMC never enumerated:
 * the drive then reports no medium rather than refusing to appear, which is
 * what lets a host tell "no card" apart from "no device".
 */
bool usb_msc_init(void);

/* Pump the TinyUSB device task. Call from a task, not an interrupt. */
void usb_msc_task(void);

/* True while a host is attached and configured. */
bool usb_msc_connected(void);

/*
 * True when there is a partition to export at all: a medium is bound and its
 * geometry is usable (src/usb_medium.h). This is the firmware's own answer to
 * "is there a drive", not a second driver's probe, and it is what TEST UNIT
 * READY and the writable flag report.
 */
bool usb_msc_medium_ready(void);

/*
 * True while the host should be assumed to own the medium.
 *
 * The device must not write the filesystem while this holds. It latches on the
 * first host access rather than on cable insert, because a cable carrying only
 * power is common and should not lock the device out of its own storage.
 */
bool usb_msc_host_owns_medium(void);

/*
 * True once the host has written at least one sector since the last remount.
 *
 * The device's mounted littlefs state is stale after that, so the volume has to
 * be remounted rather than trusted. Read by usb_medium_service(), cleared by
 * the remount that answers it (src/usb_medium.c).
 */
bool usb_msc_medium_dirty(void);

/* Clear the dirty flag after the device has remounted and rescanned. */
void usb_msc_clear_dirty(void);

/* Monotonic count of host accesses to the LUN, for reporting. */
uint32_t usb_msc_access_counter(void);

/* Counters, for HIL assertions and reporting. */
uint32_t usb_msc_read_blocks(void);
uint32_t usb_msc_write_blocks(void);

#endif
