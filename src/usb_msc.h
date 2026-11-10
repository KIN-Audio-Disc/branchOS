/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * USB mass storage: the eMMC as a drive the host can mount.
 *
 * This is the whole music-loading story. The host writes FAT sectors, the
 * device reads the same FAT sectors, and neither needs a bespoke protocol or a
 * manager application - which is why FAT was chosen in fs_storage.h.
 *
 * Ownership is the part that needs care. While a host has the volume mounted it
 * believes it owns every block, and it caches directory data. If the device
 * also wrote to the filesystem in that window, the host's cache and the medium
 * would silently disagree and the result would be a corrupt volume. So the two
 * never write at once: usb_msc_host_owns_medium() is true from the moment a
 * host starts talking to the LUN, and the device remounts once it detaches.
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
 * The device's mounted FatFs state is stale after that, so the catalog has to
 * be rebuilt rather than trusted.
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
