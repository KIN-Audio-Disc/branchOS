/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * usb_medium.h — the ONE place that answers "which blocks may a USB host see,
 * and who owns them right now".
 *
 * Three parties need the same answer and used to get it from three different
 * places:
 *
 *   the firmware      derives the littlefs geometry in src/storage_emmc.c
 *                     (`derive_geometry`, the only derivation in the tree);
 *   the host image     `tools/provision_emmc.py` writes a littlefs image whose
 *                     page/block/erase/capacity must be exactly that geometry,
 *                     and it reads the numbers out of the build tree CMake
 *                     emits from the same options (`emmc_geometry.json`);
 *   the MSC LUN        `tud_msc_capacity_cb` in src/usb_msc.c reports the
 *                     volume a host may address.
 *
 * Before this module the third one reported the WHOLE CARD minus one block
 * (`emmc_store_block_count() - 1`) while the first one mounted a 4 MiB
 * partition starting at medium block 0, through a different driver
 * (`nsx-emmc` versus `am_hal_card_*`). A host writing at LUN block 0 was
 * therefore writing into the littlefs superblock without knowing it, and a
 * host provisioning an image could not address the partition the firmware
 * actually mounts. This module makes the LUN BE the partition: same start,
 * same length, same block size, same driver instance.
 *
 * THE OWNERSHIP RULE, stated once here and enforced by `usb_medium_service`:
 *
 *   while a host owns the medium (`usb_msc_host_owns_medium()`), the filesystem
 *   is NOT mounted and nothing writes to it; when the host releases the medium
 *   (eject, detach, suspend) the volume is mounted again once, from the boot
 *   state. littlefs' static caches allow exactly ONE mounted image per process
 *   (KIN_LFS_ERR_BUSY), so that transition is a single guarded step rather than
 *   a blind re-entry: `kin_storage_boot_unmount` / `kin_storage_boot_mount`
 *   (src/storage_emmc.h) are the only two calls made, and the medium binding
 *   itself is never released while the device is running — re-init of the card
 *   is a boot action, not a policy action.
 *
 *   The remount happens whether or not the host wrote. "Remount if dirty"
 *   sounds cheaper and is wrong: a device whose drive was only opened in Finder
 *   would come back with no library until it was power-cycled. The dirty flag
 *   still earns its place — it is what decides whether the media may have
 *   changed under us, which is what the boot re-read of the pack answers — but
 *   it is not a precondition for putting the filesystem back.
 *
 * The policy used to live in src/app_runtime.c (the remount loop around
 * `usb_msc_medium_dirty()`), which no target compiles: it was correct and
 * unreachable. It now runs in the `library` task of src/system_tasks.c, which
 * every non-BLE image starts.
 */
#ifndef AP510_USB_MEDIUM_H
#define AP510_USB_MEDIUM_H

#include <stdint.h>

#include "storage_emmc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the medium currently offers, in the units a host and a provisioner both
 * speak. `block_count * block_bytes == capacity_bytes` always holds.
 *
 * `measured_blocks` is what the MEDIUM reported at bind time, or 0 when it
 * reports nothing. It is kept separate from `block_count` because the two are
 * different claims: `block_count` is the partition this firmware mounts (the
 * build option, clipped to the medium), `measured_blocks` is the card's own
 * answer. nsx-emmc v0.0.1 leaves `block_count` at 0 — it does not parse the
 * CSD/EXT-CSD — so on this board `measured_blocks` is 0 and the capacity is
 * the build option, not a measurement. Saying that out loud is the point of
 * the field: a firmware that printed the option as if it were a measurement
 * would be guessing (docs/ASSETS.md §4, docs/STORAGE.md §7). */
typedef struct usb_medium_geometry {
    uint32_t first_block;     /* absolute medium block the LUN's block 0 is */
    uint32_t block_count;     /* medium blocks in the partition == the LUN */
    uint32_t block_bytes;     /* bytes per medium block (512 on this board) */
    uint32_t capacity_bytes;  /* block_count * block_bytes */
    uint32_t measured_blocks; /* the medium's own block count, 0 when none */
    int bound;                /* 1 when a medium is bound, 0 when not */
} usb_medium_geometry_t;

/* ---- the live boot state ----
 *
 * The boot state is main.c's static `kin_storage_boot_t`; this module does not
 * own a second one, because a second mount is exactly what littlefs' static
 * caches refuse. `kin_storage_boot` registers its struct here and
 * `kin_storage_boot_release` unregisters it, so the registration cannot drift
 * from the mount it describes. One live boot state at a time; the last
 * `kin_storage_boot` call wins, which matches the medium being a singleton.
 */
void usb_medium_live_set(kin_storage_boot_t *boot);

/* Unregister `boot`. A no-op when a different boot state is registered. */
void usb_medium_live_clear(const kin_storage_boot_t *boot);

/* ---- the geometry the LUN and the provisioner must agree on ---- */

/* Fill `out` from the live binding. Returns KIN_EMMC_OK and sets `out->bound`
 * to 1 when a medium is bound; returns KIN_EMMC_ERR_UNBOUND and leaves a
 * zeroed struct (bound 0, block_count 0) when nothing is bound yet. Never
 * guesses a geometry into an unbound struct: a host that asks before the
 * medium is up must be told "no medium", not shown the build option. */
int usb_medium_geometry(usb_medium_geometry_t *out);

/* ---- raw block access, for the MSC LUN ----
 *
 * `lba` is in the LUN's own addressing: LUN block 0 is the partition's block 0,
 * i.e. absolute medium block `first_block` from usb_medium_geometry. Both calls
 * refuse a range outside the partition (KIN_EMMC_ERR_RANGE) and an unbound
 * medium (KIN_EMMC_ERR_UNBOUND), so a host cannot reach the card's tail, the
 * reserved leading area, or a block past the end of the filesystem's region.
 *
 * They go through the SAME `kin_storage_emmc_t` the filesystem is mounted over,
 * deliberately: one driver instance, one card, one set of counters. The caller
 * is responsible for the ownership rule above — `usb_medium_service` is what
 * guarantees the filesystem is unmounted before a host writes.
 */
int usb_medium_read_blocks(uint32_t lba, uint32_t count, uint8_t *out);
int usb_medium_write_blocks(uint32_t lba, uint32_t count, uint8_t *in);

/* ---- the ownership handshake, in the live path ---- */

/* States reported by usb_medium_state(). */
#define USB_MEDIUM_STATE_IDLE (0)       /* no boot state registered */
#define USB_MEDIUM_STATE_MOUNTED (1)    /* filesystem mounted, host absent */
#define USB_MEDIUM_STATE_HOST_OWNED (2) /* host owns the medium, fs unmounted */
#define USB_MEDIUM_STATE_UNMOUNTED (3)  /* medium bound, nothing mounted */

/* Bring mass storage up, once, after the boot storage sequence has run.
 *
 * Called from the service layer (src/system_tasks.c) rather than from main.c:
 * the USB stack must not be offered to a host before the filesystem behind it
 * is known good, and system_tasks_start() runs exactly after
 * storage_boot()/assets_boot(). Returns 1 when the service is up or mass
 * storage is not built in, 0 when the USB stack refused to initialise (the
 * device keeps running; the medium is simply not exported). */
int usb_medium_start(void);

/* Run one pass of the ownership policy. Cheap and idempotent: safe to call from
 * a task tick. Does nothing when mass storage is not built in (the policy has
 * no host to hand the medium to) and nothing when no boot state is registered.
 *
 * Prints a line only on a transition, so a 250 ms tick does not flood RTT. */
void usb_medium_service(void);

/* The current state, and its name ("mounted", "host-owned", ...). Never NULL. */
int usb_medium_state(void);
const char *usb_medium_state_name(int state);

/* Times the medium was handed to a host and back, for a boot/HIL report. */
uint32_t usb_medium_handoffs(void);

#ifdef __cplusplus
}
#endif

#endif /* AP510_USB_MEDIUM_H */
