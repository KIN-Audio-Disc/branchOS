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

/* ---- the partition this binding owns ----
 *
 * Where the image lives is still a flashing-tool and linker decision
 * (docs/HARDWARE.md); these two knobs are the whole of the layout policy this
 * stage commits to, and both are build overrides so a real partition map can
 * be applied without touching code:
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
 *
 * 4 MiB / 4 KiB is the smallest shape that is honest about the medium: 1024
 * littlefs blocks, 8192 medium blocks, and a file head costs one block. The
 * seeded catalog is ~1.1 MB (docs/CATALOG.md §1), so 4 MiB holds it with room
 * for the log; a build that wants the whole card raises the knob. */
#ifndef KIN_EMMC_PARTITION_FIRST_BLOCK
#define KIN_EMMC_PARTITION_FIRST_BLOCK ((uint32_t)0)
#endif
#ifndef KIN_EMMC_PARTITION_BYTES
#define KIN_EMMC_PARTITION_BYTES ((uint32_t)(4u * 1024u * 1024u))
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
 * learn what was actually found; they are always set, including on success. */
int kin_storage_boot(kin_storage_boot_t *boot);

/* Tear down: unmount the catalog, unmount the filesystem, release the medium.
 * Idempotent and safe on a boot that never got past step 1. */
void kin_storage_boot_release(kin_storage_boot_t *boot);

#ifdef __cplusplus
}
#endif

#endif /* AP510_STORAGE_EMMC_H */
