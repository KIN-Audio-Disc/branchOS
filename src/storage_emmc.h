/* storage_emmc.h — the storage block vtable bound to the board's eMMC.
 *
 * `src/storage_lfs.h` defines the seam: a filesystem mounted over
 * `kin_blockdev_io_t`, four geometry numbers and three callbacks. This module
 * is the other side of that seam for the board's actual medium — it discovers
 * what the medium is, states the geometry to littlefs, and translates the
 * block-and-offset calls littlefs makes into the block transfers the medium
 * moves.
 *
 * The medium is reached through `kin_emmc_block_api_t`, a four-function
 * description of a block device, for one reason: the translation, the geometry
 * derivation and the boot-time mount policy are all host-testable only if the
 * medium itself can be replaced. On the device build the API is the NSX
 * `nsx-emmc` module (`kin_storage_emmc_default_api()` returns it); on a host
 * build there is no medium compiled in at all and a test installs a stub with
 * `kin_storage_emmc_use_api()`. Nothing else differs between the two: the same
 * `src/storage_emmc.c` runs the same checks in both.
 *
 * Geometry is READ, not assumed. `bind` asks the medium (`api->init`) what it
 * is and derives the littlefs geometry from the answer; a medium that cannot
 * state a usable one is refused here with `KIN_EMMC_ERR_GEOMETRY`, and a
 * geometry this build's static littlefs caches cannot serve is refused by the
 * existing guard inside `kin_lfs_mount` with `KIN_LFS_ERR_GEOMETRY`. What the
 * eMMC actually reports today, and what is still a build knob because the
 * module does not report it, is in docs/STORAGE.md §7 and docs/BOOT.md §3.
 *
 * Purity: no heap, no float, no RNG, no clock, no stdio. Every output goes
 * into a caller-owned struct or buffer; the one medium-facing buffer is the
 * caller's, so this module has no static buffer of its own.
 *
 * Instances: `kin_storage_emmc_t` is plain state and may be copied by value
 * before binding, but only one instance may be bound to the medium at a time —
 * the medium is a singleton (one SDIO host, one card) and `nsx_emmc_init`
 * powers it on. `kin_storage_emmc_bind` is idempotent for the same instance
 * and re-runs discovery, so a failed bind can be retried.
 */
#ifndef AP510_STORAGE_EMMC_H
#define AP510_STORAGE_EMMC_H

#include <stdint.h>

#include "catalog_mount.h"
#include "storage_lfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- status codes ----
 *
 * These describe the MEDIUM side. A filesystem mounted over this vtable still
 * reports KIN_LFS_* (src/storage_lfs.h); the boot report carries one of each,
 * so "the card is dead" and "the image on the card is corrupt" are never the
 * same status. */
#define KIN_EMMC_OK (0)
#define KIN_EMMC_ERR_ARG (-1)      /* NULL struct, NULL callback, NULL buffer */
#define KIN_EMMC_ERR_UNBOUND (-2)  /* no medium bound: bind() was not run */
#define KIN_EMMC_ERR_MEDIUM (-3)   /* the medium refused init/read/write/erase */
#define KIN_EMMC_ERR_GEOMETRY (-4) /* the medium's geometry is unusable here */
#define KIN_EMMC_ERR_RANGE (-5)    /* access outside the partition */
#define KIN_EMMC_ERR_ALIGN (-6)    /* not a whole number of medium blocks */

/* Stable name for a status code ("KIN_EMMC_ERR_GEOMETRY"), for logs and test
 * output. Never NULL. */
const char *kin_emmc_status_name(int status);

/* ---- what the medium moves ----
 *
 * `nsx-emmc` transfers whole 512-byte blocks and nothing smaller: its public
 * API is `nsx_emmc_block_read/write(start_block, num_blocks, buf)`. That 512 is
 * a property of the module's API, not a value it reports, so it is the
 * fallback for a medium that states no block size. It is also the littlefs
 * `page_size` this binding produces, which is why a `cache_size` derived from
 * it (src/storage_lfs.h, kin_lfs_cache_size_for) is 512 B. */
#define KIN_EMMC_MEDIUM_BLOCK_BYTES ((uint32_t)512)

/* ---- the partition this binding owns: THE ONE GEOMETRY SOURCE ----
 *
 * Four numbers describe the storage this firmware owns, and every consumer
 * reads them from here or from the single derivation below — the filesystem,
 * the USB mass-storage LUN (src/usb_medium.c) and the host provisioner
 * (tools/provision_emmc.py) that writes the image. Nothing else in the tree is
 * allowed to have an opinion about them:
 *
 *   KIN_EMMC_PARTITION_FIRST_BLOCK  the medium block offset 0 maps to. Non-zero
 *                                   reserves a leading area (a table, a
 *                                   preserved region) that this binding must
 *                                   not touch.
 *   KIN_EMMC_PARTITION_BYTES        how much of the medium belongs to the
 *                                   filesystem. Rounded DOWN to a whole number
 *                                   of littlefs blocks; the tail is not ours.
 *   KIN_EMMC_LFS_BLOCK_BYTES        littlefs' logical block. One erase call is
 *                                   exactly this wide.
 *   KIN_EMMC_MEDIUM_BLOCK_BYTES     the medium's transfer unit, above.
 *
 * THE BUILD OPTION. The first two are CMake cache options, so the layout is a
 * configure decision rather than an edit:
 *
 *   -DAP510_EMMC_PARTITION_BYTES=<n>        -> KIN_EMMC_PARTITION_BYTES
 *   -DAP510_EMMC_PARTITION_FIRST_BLOCK=<n>  -> KIN_EMMC_PARTITION_FIRST_BLOCK
 *
 * CMakeLists.txt passes them as the compile definitions below and REFUSES to
 * configure a partition that is not a whole number of littlefs blocks. It also
 * writes the resolved numbers to <build>/emmc_geometry.json, which is the file
 * tools/provision_emmc.py reads: the image it builds, the geometry the
 * firmware mounts and the LUN a host sees are the same four numbers by
 * construction, not by proofreading.
 *
 * The `#ifndef` defaults below are what a build that never saw those options
 * gets — the host test targets, which set KIN_EMMC_PARTITION_FIRST_BLOCK
 * themselves — and CMakeLists.txt fails the configure if the option defaults
 * stop matching them, so the two cannot drift apart silently.
 *
 * WHY 64 MiB AND NOT 4 MiB. 4 MiB held the seeded pack and the log and nothing
 * else; the pinned ten-asset catalogue is 56,683,742 B of audio and its littlefs
 * image is 58,413,056 B (docs/ASSETS.md §4). A 4 MiB partition answered every
 * asset lookup with KIN_ASSET_ERR_NOENT on a card that looked provisioned. 64
 * MiB = 16,384 littlefs blocks is the smallest round shape that holds the
 * shipped catalogue (10 assets) with room for the log and a second pack, and it
 * is a tenth of the fitted 8 Gbit card (docs/HARDWARE.md).
 *
 * WHAT IS NOT A MEASUREMENT. The fitted part reports no capacity through the
 * module this binding uses: nsx-emmc v0.0.1 does not parse the CSD/EXT-CSD and
 * leaves `block_count` at 0 (modules/nsx-ambiq-sdk/modules/nsx-emmc/src/
 * nsx_emmc.c:26, includes-api/nsx_emmc.h:65). So on this board the partition is
 * the build option, NOT what the card says, and the boot report says so in as
 * many words. `kin_emmc_geometry_t.block_count` is honoured the moment the
 * medium reports one (the derivation takes the smaller of the two), which is
 * the whole point of routing capacity through it. */
#ifndef KIN_EMMC_PARTITION_FIRST_BLOCK
#define KIN_EMMC_PARTITION_FIRST_BLOCK ((uint32_t)0)
#endif
#ifndef KIN_EMMC_PARTITION_BYTES
#define KIN_EMMC_PARTITION_BYTES ((uint32_t)67108864)
#endif
#ifndef KIN_EMMC_LFS_BLOCK_BYTES
#define KIN_EMMC_LFS_BLOCK_BYTES ((uint32_t)4096)
#endif

/* ---- the medium's own description of itself ----
 *
 * `block_size`: bytes the medium transfers per block, or 0 when it does not
 *   say (KIN_EMMC_MEDIUM_BLOCK_BYTES is then used).
 * `block_count`: blocks the medium reports, or 0 when it does not report a
 *   capacity (KIN_EMMC_PARTITION_BYTES is then used). A non-zero value is
 *   treated as an upper bound: the partition is the smaller of the two, so a
 *   card smaller than the build expected shrinks the filesystem instead of
 *   reading past the end of the card. */
typedef struct kin_emmc_geometry {
    uint32_t block_size;
    uint32_t block_count;
} kin_emmc_geometry_t;

/* ---- the medium, as four calls ----
 *
 * init(out_geometry): power the medium on, bring it up, and fill in what it
 *   reports about itself. Return KIN_EMMC_OK on success. Called once per bind.
 * read(block, count, out): copy `count` whole blocks starting at absolute
 *   medium block `block` into `out`. Return KIN_EMMC_OK on success.
 * write(block, count, in): program `count` whole blocks at `block`. Return
 *   KIN_EMMC_OK only once the bytes are durable on the medium — there is no
 *   sync hook above this (src/storage_lfs.h), so a medium with a write cache
 *   must flush it here.
 * erase(block, count): return the range to a state the medium can program
 *   again. A managed medium whose controller owns erasure reports KIN_EMMC_OK
 *   without touching the card; docs/STORAGE.md §7 says what that costs and
 *   what makes it safe.
 * name: a stable label for logs. May be NULL.
 *
 * All four pointers are required except `init`; a NULL `init` means the medium
 * states nothing and the partition knobs above are used as-is.
 *
 * There is no `ctx` argument, deliberately: `nsx_emmc.h` is itself
 * context-free (`nsx_emmc_block_read(start_block, num_blocks, buf)`), because a
 * board has one eMMC and the module keeps its card handle static. Adding a
 * context here would mean inventing a handle the device side does not have.
 * The consequence is that the medium is a singleton: exactly one API may be
 * installed at a time, which `kin_storage_emmc_use_api` states rather than
 * checks. */
typedef struct kin_emmc_block_api {
    int (*init)(kin_emmc_geometry_t *out_geometry);
    int (*read)(uint32_t block, uint32_t count, uint8_t *out);
    int (*write)(uint32_t block, uint32_t count, const uint8_t *in);
    int (*erase)(uint32_t block, uint32_t count);
    const char *name;
} kin_emmc_block_api_t;

/* The medium compiled into this build: the NSX `nsx-emmc` binding when the
 * build defines AP510_STORAGE_EMMC_DEVICE (the firmware target does), and NULL
 * on a host build, where a test must install a stub. Never crashes; returns
 * NULL rather than a half-bound API. */
const kin_emmc_block_api_t *kin_storage_emmc_default_api(void);

/* Install the API `kin_storage_emmc_bind` uses when it is not given one
 * explicitly. `api` may be NULL to uninstall. Does not touch the medium: the
 * next bind is what calls `init`. Returns KIN_EMMC_OK.
 *
 * The pointer is BORROWED, not copied: it must outlive every bind that uses it,
 * so it belongs in static or file-scope storage, not on a stack frame that
 * ends before the boot sequence runs. `kin_storage_emmc_bind_api` is the
 * alternative for a caller whose API struct lives exactly as long as its own
 * `kin_storage_emmc_t` — the two are the same pointer, stored in two places. */
int kin_storage_emmc_use_api(const kin_emmc_block_api_t *api);

/* The API that a bind would use: the installed one if there is one, else
 * `kin_storage_emmc_default_api()`. NULL when neither exists. */
const kin_emmc_block_api_t *kin_storage_emmc_api(void);

/* ---- a bound medium ---- */
typedef struct kin_storage_emmc {
    const kin_emmc_block_api_t *api; /* NULL until bound */
    kin_emmc_geometry_t medium;      /* what the medium reported at init */
    kin_block_geometry_t geom;       /* what littlefs is told (derive_geometry) */
    uint32_t first_block;            /* absolute medium block of vtable address 0 */
    uint32_t block_count;            /* medium blocks in the partition */
    int bound;
} kin_storage_emmc_t;

/* Bring the medium up and derive the geometry. Refuses a medium that cannot
 * state a usable geometry with KIN_EMMC_ERR_GEOMETRY, and a medium that fails
 * to come up with KIN_EMMC_ERR_MEDIUM. The refusal this function cannot make —
 * whether the page fits this build's static caches — is `kin_lfs_mount`'s, and
 * it is deliberate that the two are separate calls: the binding reports, the
 * filesystem refuses.
 *
 * `dev` must not be shared between two live mounts; the medium is a singleton.
 * On failure `dev` is left unbound, so a retry is a plain second call. */
int kin_storage_emmc_bind(kin_storage_emmc_t *dev);

/* Same, with an explicit API. `api == NULL` is KIN_EMMC_ERR_ARG. As with
 * `kin_storage_emmc_use_api`, the pointer is borrowed: `dev->api` is that
 * pointer, so the struct must outlive the binding. */
int kin_storage_emmc_bind_api(kin_storage_emmc_t *dev, const kin_emmc_block_api_t *api);

/* Fill `out` with the vtable for a bound medium. The returned vtable borrows
 * `dev`: it must outlive the mount, and the mount must be unmounted before
 * `dev` goes away. KIN_EMMC_ERR_UNBOUND when bind did not succeed. */
int kin_storage_emmc_blockdev(kin_storage_emmc_t *dev, kin_blockdev_io_t *out);

/* Drop the binding. Does not power the medium off (the module owns that) and
 * does not unmount a filesystem that is using it. Idempotent. */
void kin_storage_emmc_release(kin_storage_emmc_t *dev);

/* ---- boot: medium -> filesystem -> catalog ----
 *
 * The whole boot-time storage sequence in one call, so the device and the host
 * test run the same code and the failure policy is a property of the firmware
 * rather than of main.c:
 *
 *   1. bind the medium (discovery + geometry);
 *   2. mount the littlefs image — no format, no repair;
 *   3. stat /catalog.pica and mount the pica pack if it is there.
 *
 * A missing catalog, a corrupt catalog, a corrupt image or an absent medium all
 * leave the device bootable: every one of them is a named status in this
 * struct, `catalog_mounted` stays 0, and `kin_catalog_mount` leaves `catalog`
 * zeroed on refusal so no reader can reach a record through it. The only thing
 * this function does not do is guess: it never formats, never repairs and never
 * mounts a partial pack.
 *
 * `fs` and `catalog` are embedded so the caller owns the whole boot state; make
 * the struct static, not automatic — `kin_lfs_t` is ~336 B of the littlefs
 * handle plus a copy of the vtable. */
typedef struct kin_storage_boot {
    kin_storage_emmc_t dev;
    kin_lfs_t fs;
    kin_catalog_t catalog;
    uint32_t catalog_bytes; /* size of /catalog.pica as stored */
    int bind_status;        /* KIN_EMMC_* */
    int fs_status;          /* KIN_LFS_*  — mount, then catalog stat */
    int catalog_status;     /* KIN_CATALOG_* */
    int fs_mounted;
    int catalog_mounted;
} kin_storage_boot_t;

/* Run the sequence above. Returns KIN_EMMC_OK whenever the device may keep
 * booting — including "no medium", "no image" and "no catalog" — and a
 * KIN_EMMC_* error only for a NULL struct. Read the three status fields to
 * learn what was actually found; they are always set, including on success.
 *
 * The first successful call registers `boot` as the live boot state with
 * src/usb_medium.h, which is what the USB ownership policy hands the medium
 * back to; `kin_storage_boot_release` unregisters it. One live boot state at a
 * time — the medium is a singleton. */
int kin_storage_boot(kin_storage_boot_t *boot);

/* Steps 2 and 3 of the sequence above, over a medium that is ALREADY bound:
 * mount the littlefs image and open `/catalog.pica`. No bind, no format, no
 * repair.
 *
 * This pair exists for one caller: the USB ownership policy in
 * src/usb_medium.c has to take the filesystem off the medium while a host owns
 * it and put it back afterwards, WITHOUT re-initialising the card — re-init is
 * a boot action and the module's `init` is the one call that powers the medium
 * on. Splitting mount from bind is what makes that possible while keeping a
 * single derivation of the geometry and a single set of status fields.
 *
 * `kin_storage_boot_mount` is safe to call on a boot state that is already
 * mounted (it unmounts first, as `kin_storage_boot` does) and on one whose
 * medium never bound (it sets bind_status to the error and mounts nothing).
 * Returns the KIN_EMMC_* code from the bind step, or KIN_EMMC_OK when it got
 * as far as trying; the three status fields say what was found. */
int kin_storage_boot_mount(kin_storage_boot_t *boot);

/* Steps 2 and 3 in reverse: unmount the pack, then the filesystem. The medium
 * stays bound and powered, so a later kin_storage_boot_mount() is a mount and
 * not a second init. Idempotent; safe on a boot that never got past step 1. */
void kin_storage_boot_unmount(kin_storage_boot_t *boot);

/* Tear down: unmount the catalog, unmount the filesystem, release the medium.
 * Idempotent and safe on a boot that never got past step 1. */
void kin_storage_boot_release(kin_storage_boot_t *boot);

#ifdef __cplusplus
}
#endif

#endif /* AP510_STORAGE_EMMC_H */
