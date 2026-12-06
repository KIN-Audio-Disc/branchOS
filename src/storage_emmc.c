/* storage_emmc.c — the block-device vtable bound to the board's eMMC, and the
 * boot-time mount of the catalog from it.
 *
 * Three things live here, in this order:
 *
 *   1. the medium seam: `kin_emmc_block_api_t` (src/storage_emmc.h) is four
 *      calls — init, read, write, erase. On the firmware target the API is the
 *      NSX `nsx-emmc` module; on a host build it is a stub the test installs.
 *      That split is the only #if in the file.
 *   2. the geometry: ONE derivation (`derive_geometry` below), from what the
 *      medium reported at bind time and the layout options in
 *      src/storage_emmc.h. A medium that cannot state a usable geometry is
 *      refused here; a geometry this build's static caches cannot serve is
 *      refused by `kin_lfs_mount`, and both refusals are named statuses rather
 *      than a clamp. The result is read — never recomputed — by
 *      src/usb_medium.c, which is what the USB LUN and the host provisioner
 *      see, so the filesystem, the LUN and the image on the card are the same
 *      four numbers.
 *   3. the boot sequence: bind, mount, open `/catalog.pica`, mount the pack.
 *      Every failure in it leaves the device bootable with the catalog absent.
 *      `kin_storage_boot_mount`/`kin_storage_boot_unmount` are steps 2-3 on
 *      their own, for the USB ownership handshake (src/usb_medium.h).
 *
 * Why the translation is exact, and why it can be this thin: littlefs only ever
 * calls `read`/`prog` with an offset and a length that are whole multiples of
 * `read_size`/`prog_size` (lfs.c, `lfs_bd_read`'s bypass condition and
 * `lfs_bd_flush`'s `pcache->size`), and this binding sets both of those to the
 * medium's own block size. So a littlefs request is already a whole number of
 * medium blocks, and the vtable's job is bounds, alignment and the partition
 * offset — not a bounce buffer. The alignment check is kept and tested anyway,
 * because "littlefs never asks for that" is a property of a vendored library,
 * not of this file.
 *
 * No heap, no float, no RNG, no clock, no stdio, and no libc call of any kind.
 * The boot report is three integers and three named statuses; printing them is
 * main.c's business.
 */
#include "storage_emmc.h"

#include <stddef.h>

#include "power_probe.h"
#include "usb_medium.h"

/* ---- status ---- */

const char *kin_emmc_status_name(int status) {
    switch (status) {
    case KIN_EMMC_OK:
        return "KIN_EMMC_OK";
    case KIN_EMMC_ERR_ARG:
        return "KIN_EMMC_ERR_ARG";
    case KIN_EMMC_ERR_UNBOUND:
        return "KIN_EMMC_ERR_UNBOUND";
    case KIN_EMMC_ERR_MEDIUM:
        return "KIN_EMMC_ERR_MEDIUM";
    case KIN_EMMC_ERR_GEOMETRY:
        return "KIN_EMMC_ERR_GEOMETRY";
    case KIN_EMMC_ERR_RANGE:
        return "KIN_EMMC_ERR_RANGE";
    case KIN_EMMC_ERR_ALIGN:
        return "KIN_EMMC_ERR_ALIGN";
    default:
        return "KIN_EMMC_ERR_UNKNOWN";
    }
}

/* ---- the medium compiled into this build ----
 *
 * The firmware target defines AP510_STORAGE_EMMC_DEVICE and links the
 * `nsx-emmc` module's sources (CMakeLists.txt explains why they are compiled
 * as an app library instead of through the module's own CMakeLists). A host
 * build defines nothing, so `kin_storage_emmc_default_api()` is NULL and a test
 * must install a stub: the host test suite has no SDIO host and no card.
 */
#if defined(AP510_STORAGE_EMMC_DEVICE)

#include "nsx_emmc.h"

/* The module's own defaults are kept verbatim — SDIO instance 0, 4-bit bus,
 * 48 MHz, `enable = true`. They are NOT second-guessed here: the card is
 * populated on an 8-bit bus on the EVB boards the module documents, but that is
 * a hardware fact this tree cannot verify without a probe, and guessing a wider
 * bus would be a claim the build cannot back (docs/BOOT.md §5).
 *
 * `s_cfg` is static because the module's header says the config must remain
 * valid for the life of the device. `nsx_emmc_init` only reads it, but the
 * contract is the contract and 16 bytes of .bss buys the difference. */
static nsx_emmc_config_t s_cfg;

static int nsx_medium_init(kin_emmc_geometry_t *out_geometry) {
    uint32_t status;

    if (out_geometry == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    status = nsx_emmc_default_config(&s_cfg);
    if (status != NSX_STATUS_SUCCESS) {
        return KIN_EMMC_ERR_MEDIUM;
    }
    status = nsx_emmc_init(&s_cfg);
    if (status != NSX_STATUS_SUCCESS) {
        return KIN_EMMC_ERR_MEDIUM;
    }

    /* What the medium can report, and nothing more. `block_size` is the
     * module's own transfer unit (nsx_emmc.h moves 512-byte blocks), and
     * `block_count` is what the module leaves in the config: nsx-emmc v0.0.1
     * does not parse the card's CSD/EXT-CSD, so it is 0 and the partition size
     * falls back to KIN_EMMC_PARTITION_BYTES (docs/STORAGE.md §7). */
    out_geometry->block_size = KIN_EMMC_MEDIUM_BLOCK_BYTES;
    out_geometry->block_count = s_cfg.block_count;
    return KIN_EMMC_OK;
}

static int nsx_medium_read(uint32_t block, uint32_t count, uint8_t *out) {
    if (nsx_emmc_block_read(block, count, out) != NSX_STATUS_SUCCESS) {
        return KIN_EMMC_ERR_MEDIUM;
    }
    return KIN_EMMC_OK;
}

static int nsx_medium_write(uint32_t block, uint32_t count, const uint8_t *in) {
    if (nsx_emmc_block_write(block, count, in) != NSX_STATUS_SUCCESS) {
        return KIN_EMMC_ERR_MEDIUM;
    }
    /* am_hal_card_block_write_sync has returned, so the bytes are in the card's
     * controller. There is no cache above this and no sync hook above the
     * vtable (src/storage_lfs.h), so this is the durability point. */
    return KIN_EMMC_OK;
}

/* eMMC erase is a no-op here, and that is a deliberate, documented semantic
 * difference rather than an omission:
 *
 *   - the module exposes no erase command at all (nsx_emmc.h has block_read and
 *     block_write and nothing else), so there is nothing to call;
 *   - an eMMC is a managed device: its controller owns the erase blocks and
 *     wear levelling, so a host-side "erase" would not free anything on the
 *     medium, while writing a block of 0xFF through the FTL would cost a full
 *     block program on every littlefs erase;
 *   - what makes a stale block lose is the metadata pair's revision counter,
 *     not the erased pattern: `lfs_dir_fetchmatch` reads the revision from
 *     offset 0 of both blocks and keeps the greater one (third_party/littlefs/
 *     lfs.c:1110-1131), and a commit is only believed if its tag chain and CRC
 *     verify (lfs.c:1173-1215).
 *
 * tests/host/test_storage_emmc.c mounts, writes and remounts over a medium
 * whose erase is exactly this no-op, and sweeps a power cut across every
 * program of a burst on it. What is still unproven — real erase-group
 * aliasing, real program timings, real endurance — is listed in
 * docs/STORAGE.md §7 and docs/BOOT.md §5. */
static int nsx_medium_erase(uint32_t block, uint32_t count) {
    (void)block;
    (void)count;
    return KIN_EMMC_OK;
}

static const kin_emmc_block_api_t s_nsx_api = {
    .init = nsx_medium_init,
    .read = nsx_medium_read,
    .write = nsx_medium_write,
    .erase = nsx_medium_erase,
    .name = "nsx-emmc",
};

const kin_emmc_block_api_t *kin_storage_emmc_default_api(void) {
    return &s_nsx_api;
}

#else /* !AP510_STORAGE_EMMC_DEVICE */

/* Host build: there is no SDIO host and no card, so there is no default medium.
 * Returning NULL is the honest answer and it is what makes "no medium bound"
 * a named status instead of a link error. */
const kin_emmc_block_api_t *kin_storage_emmc_default_api(void) {
    return NULL;
}

#endif /* AP510_STORAGE_EMMC_DEVICE */

/* ---- API selection ---- */

static const kin_emmc_block_api_t *s_api;

int kin_storage_emmc_use_api(const kin_emmc_block_api_t *api) {
    s_api = api;
    return KIN_EMMC_OK;
}

const kin_emmc_block_api_t *kin_storage_emmc_api(void) {
    if (s_api != NULL) {
        return s_api;
    }
    return kin_storage_emmc_default_api();
}

/* ---- geometry: what the medium said, turned into what littlefs needs ----
 *
 * The derivation is one-directional and refuses rather than clamps:
 *
 *   page_size   the medium's block size, or KIN_EMMC_MEDIUM_BLOCK_BYTES when it
 *               states none. This is also littlefs' read_size, prog_size and
 *               (via kin_lfs_cache_size_for) cache_size.
 *   block_size  KIN_EMMC_LFS_BLOCK_BYTES. littlefs' logical block, and the width
 *               of one erase call.
 *   erase_size  == block_size: this binding hands the medium one erase per
 *               littlefs block, so the media's granularity as far as littlefs
 *               is concerned IS the littlefs block.
 *   capacity    the smaller of KIN_EMMC_PARTITION_BYTES and what the medium
 *               reports, rounded DOWN to a whole number of littlefs blocks. A
 *               card smaller than the build expected shrinks the filesystem
 *               instead of reading past its end; the remainder is not ours.
 *               On this board the medium reports no capacity at all
 *               (nsx-emmc leaves `block_count` at 0), so the option IS the
 *               capacity — which the boot report and src/usb_medium.h say out
 *               loud rather than presenting as a measurement.
 *
 * The checks here are the ones only the binding can make: a logical block too
 * small for littlefs' ctz arithmetic, a medium capacity that overflows the
 * arithmetic, a partition too small to hold two metadata pairs and a file
 * (4 blocks), and a page wider than the whole partition. Everything else —
 * page divides block, cache fits the page, block/erase consistency — is
 * `geometry_ok` in src/storage_lfs.c, checked once, on the values littlefs is
 * actually given. Two guards that disagree is the failure mode this split
 * avoids.
 *
 * A capacity that is NOT a whole number of littlefs blocks is deliberately not
 * on that list: it is rounded down (the two lines above), because the tail of
 * the partition is not the filesystem's to describe. The rounding is recorded
 * as the rule in docs/STORAGE.md §7, and the host test's "the smaller of the
 * medium and the partition knob" check is what holds it.
 */
static int derive_geometry(kin_storage_emmc_t *dev) {
    uint32_t page = dev->medium.block_size;
    uint32_t block_bytes = (uint32_t)KIN_EMMC_LFS_BLOCK_BYTES;
    uint32_t capacity = (uint32_t)KIN_EMMC_PARTITION_BYTES;
    uint32_t blocks;

    if (page == 0u) {
        page = KIN_EMMC_MEDIUM_BLOCK_BYTES;
    }
    if (block_bytes < 128u) {
        return KIN_EMMC_ERR_GEOMETRY; /* littlefs' ctz arithmetic needs the room */
    }
    if (dev->medium.block_count != 0u) {
        uint32_t reported;
        if (dev->medium.block_count > (0xFFFFFFFFu / page)) {
            return KIN_EMMC_ERR_GEOMETRY; /* the medium's own capacity overflows */
        }
        reported = dev->medium.block_count * page;
        if (reported < capacity) {
            capacity = reported;
        }
    }
    blocks = capacity / block_bytes;
    if (blocks < 4u) {
        return KIN_EMMC_ERR_GEOMETRY; /* two metadata pairs and a file, at least */
    }
    capacity = blocks * block_bytes;
    if ((capacity / page) == 0u) {
        return KIN_EMMC_ERR_GEOMETRY; /* a page bigger than the whole partition */
    }

    dev->first_block = (uint32_t)KIN_EMMC_PARTITION_FIRST_BLOCK;
    dev->block_count = capacity / page;
    dev->geom.capacity = capacity;
    dev->geom.block_size = block_bytes;
    dev->geom.page_size = page;
    dev->geom.erase_size = block_bytes;
    return KIN_EMMC_OK;
}

/* ---- the vtable ----
 *
 * Every callback returns 0 or nonzero, because that is what littlefs' block
 * device contract is: the caller above translates to KIN_LFS_ERR_IO. The
 * KIN_EMMC_ERR_* codes below are internal and are exercised by the host test
 * through the status the filesystem reports, not through these returns.
 */

static int vtable_aligned(const kin_storage_emmc_t *dev, uint32_t addr, uint32_t len) {
    uint32_t page = dev->geom.page_size;
    if (page == 0u) {
        return 0;
    }
    return ((addr % page) == 0u && (len % page) == 0u) ? 1 : 0;
}

/* A request is in range when it starts inside the partition and does not run
 * past the end of it. Expressed as a subtraction so no `addr + len` can wrap. */
static int vtable_in_range(const kin_storage_emmc_t *dev, uint32_t addr, uint32_t len) {
    uint32_t first;
    uint32_t count;
    if (dev->geom.page_size == 0u || !vtable_aligned(dev, addr, len)) {
        return 0;
    }
    first = addr / dev->geom.page_size;
    count = len / dev->geom.page_size;
    if (first >= dev->block_count) {
        return 0;
    }
    if (count > dev->block_count - first) {
        return 0;
    }
    return 1;
}

static int emmc_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
    kin_storage_emmc_t *dev = (kin_storage_emmc_t *)ctx;
    if (dev == NULL || dev->api == NULL || dev->api->read == NULL) {
        return KIN_EMMC_ERR_UNBOUND;
    }
    if (len == 0u) {
        return KIN_EMMC_OK; /* nothing asked for, nothing to translate */
    }
    if (out == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    if (!vtable_in_range(dev, addr, len)) {
        return vtable_aligned(dev, addr, len) ? KIN_EMMC_ERR_RANGE : KIN_EMMC_ERR_ALIGN;
    }
    const uint32_t pwr_start = POWER_PROBE_NOW();
    const int rc = dev->api->read(dev->first_block + (addr / dev->geom.page_size),
                                  len / dev->geom.page_size, out);
    POWER_PROBE_MARK(AP510_PWR_EMMC_BURST, POWER_PROBE_DELTA(pwr_start), len,
                     AP510_POWER_UNIT_BYTES);
    return rc;
}

static int emmc_write(void *ctx, uint32_t addr, const uint8_t *in, uint32_t len) {
    kin_storage_emmc_t *dev = (kin_storage_emmc_t *)ctx;
    if (dev == NULL || dev->api == NULL || dev->api->write == NULL) {
        return KIN_EMMC_ERR_UNBOUND;
    }
    if (len == 0u) {
        return KIN_EMMC_OK;
    }
    if (in == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    if (!vtable_in_range(dev, addr, len)) {
        return vtable_aligned(dev, addr, len) ? KIN_EMMC_ERR_RANGE : KIN_EMMC_ERR_ALIGN;
    }
    const uint32_t pwr_start = POWER_PROBE_NOW();
    const int rc = dev->api->write(dev->first_block + (addr / dev->geom.page_size),
                                   len / dev->geom.page_size, in);
    POWER_PROBE_MARK(AP510_PWR_EMMC_BURST, POWER_PROBE_DELTA(pwr_start), len,
                     AP510_POWER_UNIT_BYTES);
    return rc;
}

static int emmc_erase(void *ctx, uint32_t addr, uint32_t len) {
    kin_storage_emmc_t *dev = (kin_storage_emmc_t *)ctx;
    if (dev == NULL || dev->api == NULL || dev->api->erase == NULL) {
        return KIN_EMMC_ERR_UNBOUND;
    }
    if (len == 0u) {
        return KIN_EMMC_OK;
    }
    if (!vtable_in_range(dev, addr, len)) {
        return vtable_aligned(dev, addr, len) ? KIN_EMMC_ERR_RANGE : KIN_EMMC_ERR_ALIGN;
    }
    const uint32_t pwr_start = POWER_PROBE_NOW();
    const int rc = dev->api->erase(dev->first_block + (addr / dev->geom.page_size),
                                   len / dev->geom.page_size);
    /* This medium's erase is a documented no-op; the marker records the call
     * level, not an erase current. The report keeps eMMC evidence conditional
     * on real bench capture. */
    POWER_PROBE_MARK(AP510_PWR_EMMC_BURST, POWER_PROBE_DELTA(pwr_start), len,
                     AP510_POWER_UNIT_BYTES);
    return rc;
}

/* ---- lifecycle ---- */

int kin_storage_emmc_bind_api(kin_storage_emmc_t *dev, const kin_emmc_block_api_t *api) {
    int rc;

    if (dev == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    /* Leave the struct unbound on every failure path, so a retry is a plain
     * second call and a caller cannot mount through a half-bound device. */
    dev->api = NULL;
    dev->bound = 0;
    dev->first_block = 0u;
    dev->block_count = 0u;
    dev->medium.block_size = 0u;
    dev->medium.block_count = 0u;
    dev->geom.capacity = 0u;
    dev->geom.block_size = 0u;
    dev->geom.page_size = 0u;
    dev->geom.erase_size = 0u;

    if (api == NULL || api->read == NULL || api->write == NULL || api->erase == NULL) {
        return KIN_EMMC_ERR_ARG;
    }

    /* Discovery. A medium with no `init` states nothing, which is legal: the
     * partition knobs then describe the medium entirely. */
    if (api->init != NULL) {
        rc = api->init(&dev->medium);
        if (rc != KIN_EMMC_OK) {
            dev->medium.block_size = 0u;
            dev->medium.block_count = 0u;
            return KIN_EMMC_ERR_MEDIUM;
        }
    }

    rc = derive_geometry(dev);
    if (rc != KIN_EMMC_OK) {
        dev->first_block = 0u;
        dev->block_count = 0u;
        dev->geom.capacity = 0u;
        dev->geom.block_size = 0u;
        dev->geom.page_size = 0u;
        dev->geom.erase_size = 0u;
        return rc;
    }

    dev->api = api;
    dev->bound = 1;
    return KIN_EMMC_OK;
}

int kin_storage_emmc_bind(kin_storage_emmc_t *dev) {
    return kin_storage_emmc_bind_api(dev, kin_storage_emmc_api());
}

int kin_storage_emmc_blockdev(kin_storage_emmc_t *dev, kin_blockdev_io_t *out) {
    if (dev == NULL || out == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    if (dev->bound == 0 || dev->api == NULL) {
        return KIN_EMMC_ERR_UNBOUND;
    }
    out->read = emmc_read;
    out->write = emmc_write;
    out->erase = emmc_erase;
    out->geom = dev->geom;
    out->ctx = dev;
    return KIN_EMMC_OK;
}

void kin_storage_emmc_release(kin_storage_emmc_t *dev) {
    if (dev == NULL) {
        return;
    }
    dev->api = NULL;
    dev->bound = 0;
}

/* ---- boot: medium -> filesystem -> catalog ----
 *
 * The catalog is read through the filesystem, not through the medium: the
 * `kin_catalog_io_t` below has two calls, and both of them are littlefs file
 * reads of `/catalog.pica`. That is what makes the pack a file with a
 * write-once discipline (src/storage_lfs.h) instead of a raw device region,
 * and it is why `kin_catalog_mount` can be given a capacity and a bounded
 * reader without knowing anything about eMMC.
 */

static int boot_catalog_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
    kin_storage_boot_t *boot = (kin_storage_boot_t *)ctx;
    if (boot == NULL) {
        return -1;
    }
    return (kin_lfs_catalog_read(&boot->fs, addr, out, len) == KIN_LFS_OK) ? 0 : -1;
}

static uint32_t boot_catalog_capacity(void *ctx) {
    kin_storage_boot_t *boot = (kin_storage_boot_t *)ctx;
    if (boot == NULL) {
        return 0u;
    }
    return boot->catalog_bytes;
}

int kin_storage_boot(kin_storage_boot_t *boot) {
    int rc;

    if (boot == NULL) {
        return KIN_EMMC_ERR_ARG;
    }

    /* A second call re-runs the sequence instead of stacking a mount: the
     * static littlefs caches allow exactly one mounted image
     * (KIN_LFS_ERR_BUSY), and that refusal is not something boot should hit. */
    if (boot->fs_mounted != 0) {
        kin_lfs_unmount(&boot->fs);
    }
    boot->fs_mounted = 0;
    boot->catalog_mounted = 0;
    boot->catalog_bytes = 0u;
    boot->bind_status = KIN_EMMC_ERR_UNBOUND;
    boot->fs_status = KIN_LFS_ERR_NOFS;
    boot->catalog_status = KIN_CATALOG_ERR_UNMOUNTED;

    /* 1. the medium. A card that does not come up is not a boot failure: there
     * is no catalog, and the runtime has other things to do (docs/BOOT.md §4). */
    boot->bind_status = kin_storage_emmc_bind(&boot->dev);
    if (boot->bind_status != KIN_EMMC_OK) {
        /* Nothing is registered as the live boot state: a medium that did not
         * bind must not be handed to a host either. */
        return KIN_EMMC_OK;
    }

    /* The medium is up, so this boot state IS the live medium from here on:
     * src/usb_medium.c answers the geometry questions and runs the ownership
     * policy against exactly this struct (src/usb_medium.h). */
    usb_medium_live_set(boot);

    /* 2 and 3. */
    rc = kin_storage_boot_mount(boot);
    return rc;
}

int kin_storage_boot_mount(kin_storage_boot_t *boot) {
    kin_blockdev_io_t blockdev;
    kin_catalog_io_t io;
    int rc;

    if (boot == NULL) {
        return KIN_EMMC_ERR_ARG;
    }

    /* Mount, never stack: the caches hold one image, so a second mount over a
     * live one would fail KIN_LFS_ERR_BUSY. This is also the path the USB
     * ownership policy takes when it puts the filesystem back after a host let
     * go of the medium (src/usb_medium.c), which is why the guard is here and
     * not only in kin_storage_boot. */
    if (boot->catalog_mounted != 0) {
        kin_catalog_unmount(&boot->catalog);
    }
    boot->catalog_mounted = 0;
    if (boot->fs_mounted != 0) {
        kin_lfs_unmount(&boot->fs);
    }
    boot->fs_mounted = 0;
    boot->catalog_bytes = 0u;
    boot->fs_status = KIN_LFS_ERR_NOFS;
    boot->catalog_status = KIN_CATALOG_ERR_UNMOUNTED;

    if (boot->dev.bound == 0 || boot->dev.api == NULL) {
        boot->bind_status = KIN_EMMC_ERR_UNBOUND;
        return KIN_EMMC_ERR_UNBOUND;
    }

    rc = kin_storage_emmc_blockdev(&boot->dev, &blockdev);
    if (rc != KIN_EMMC_OK) {
        boot->bind_status = rc;
        return rc;
    }
    boot->bind_status = KIN_EMMC_OK;

    /* 2. the image. Mount only: no format, no repair. A corrupt image is
     * KIN_LFS_ERR_CORRUPT and the device boots with no catalog rather than
     * reformatting the user's storage behind their back. */
    boot->fs_status = kin_lfs_mount(&boot->fs, blockdev);
    if (boot->fs_status != KIN_LFS_OK) {
        boot->catalog_status = KIN_CATALOG_ERR_UNMOUNTED;
        return KIN_EMMC_OK;
    }
    boot->fs_mounted = 1;

    /* 3. the pack. `KIN_LFS_ERR_NOENT` means the image mounted but no catalog
     * was ever written into it — the state a blank card is in until
     * tools/provision_emmc.py has written one (docs/ASSETS.md §4). */
    boot->fs_status = kin_lfs_catalog_size(&boot->fs, &boot->catalog_bytes);
    if (boot->fs_status != KIN_LFS_OK) {
        boot->catalog_bytes = 0u;
        boot->catalog_status =
            (boot->fs_status == KIN_LFS_ERR_NOENT) ? KIN_CATALOG_ERR_MISSING : KIN_CATALOG_ERR_IO;
        return KIN_EMMC_OK;
    }

    io.read = boot_catalog_read;
    io.capacity = boot_catalog_capacity;
    io.ctx = boot;
    boot->catalog_status = kin_catalog_mount(io, 0u, &boot->catalog);
    boot->catalog_mounted = (boot->catalog_status == KIN_CATALOG_OK) ? 1 : 0;
    if (boot->catalog_mounted == 0) {
        /* kin_catalog_mount zeroes the mount on refusal, so nothing can reach a
         * record through it. The status names why (magic, CRC, bounds, ...). */
        boot->catalog_bytes = 0u;
    }
    return KIN_EMMC_OK;
}

void kin_storage_boot_unmount(kin_storage_boot_t *boot) {
    if (boot == NULL) {
        return;
    }
    if (boot->catalog_mounted != 0) {
        kin_catalog_unmount(&boot->catalog);
        boot->catalog_mounted = 0;
    }
    if (boot->fs_mounted != 0) {
        kin_lfs_unmount(&boot->fs);
        boot->fs_mounted = 0;
    }
    boot->catalog_bytes = 0u;
}

void kin_storage_boot_release(kin_storage_boot_t *boot) {
    if (boot == NULL) {
        return;
    }
    kin_storage_boot_unmount(boot);
    kin_storage_emmc_release(&boot->dev);
    usb_medium_live_clear(boot);
}
