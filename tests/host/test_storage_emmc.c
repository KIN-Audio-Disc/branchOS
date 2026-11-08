/* test_storage_emmc.c — host test for src/storage_emmc.c.
 *
 * The question this file answers: does the block-device vtable that the
 * firmware builds for its eMMC actually work, and does the boot sequence that
 * hangs off it survive a medium that is absent, an image that is absent, and a
 * catalog that is corrupt?
 *
 * There is no SDIO host and no card on a workstation, so the medium is a stub
 * that models what an eMMC is rather than what a NOR part is:
 *
 *   - the transfer unit is 512 B, because that is what `nsx_emmc_block_read/
 *     write` moves and therefore what the binding reports as the littlefs page;
 *   - a program may land over bytes that were programmed before, because a
 *     managed device's controller owns that (this is not a bit-clear-only
 *     interface, and src/storage_lfs.h says so);
 *   - erase is a NO-OP, exactly like the binding's device-side erase, because
 *     the module exposes no erase command at all. This is the semantic
 *     difference that matters most in this file: every check below runs on a
 *     medium where erase returns 0 and leaves the old bytes in place, so a
 *     filesystem that quietly depended on "erased reads 0xFF" would fail here
 *     instead of on hardware.
 *
 * What is exercised:
 *
 *   1. geometry discovery — the numbers the binding derives from what the
 *      medium reports, and the two refusals (a partition too small, and a page
 *      this build's static caches cannot serve -> KIN_LFS_ERR_GEOMETRY from the
 *      existing guard, not a clamp);
 *   2. the vtable translation — alignment, range, the partition offset (this
 *      target is built with KIN_EMMC_PARTITION_FIRST_BLOCK=8, so the first 8
 *      medium blocks must be untouched) and a medium error surfacing as
 *      KIN_LFS_ERR_IO;
 *   3. a full round trip on the no-op-erase medium: format, write the catalog,
 *      append records, remount, read everything back;
 *   4. the three boot outcomes — no medium, no catalog, corrupt catalog, and a
 *      real pica pack (tests/host/fixtures/catalog.seed.pack) mounted through
 *      the same kin_storage_boot() the firmware calls;
 *   5. a power-cut sweep across every program of a burst, on the no-op-erase
 *      medium. This is not a replacement for tests/host/test_storage_powercut.c
 *      (which sweeps both erase-modelling geometries and is untouched); it is
 *      the same property asked of THIS medium, because erase being a no-op
 *      means the media state after a cut is not the state the other gate
 *      models.
 *
 * The catalog bytes in checks 3 and 5 are deliberately not a pack: the storage
 * layer is format-agnostic and producing a pack is pica's job (docs/CATALOG.md
 * §1). Check 4 is where a real pack is used, and it is read-only.
 */
#include "storage_emmc.h"

/* This file is the no-heap proof for the storage stack, so it is built with the
 * same configuration the firmware gets. */
#if !defined(LFS_NO_MALLOC)
#error "test_storage_emmc must be built with LFS_NO_MALLOC"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef CATALOG_SEED_PACK_PATH
#error "CATALOG_SEED_PACK_PATH must be defined by tests/host/CMakeLists.txt"
#endif

/* The stub reports this many 512-byte medium blocks. 512 blocks is 256 KiB, a
 * quarter of KIN_EMMC_PARTITION_BYTES, so the "smaller of the two" rule is
 * exercised on every check: the derived capacity must be 256 KiB and not 4 MiB.
 * The extra blocks are headroom for the partition offset below. */
#define STUB_BLOCKS ((uint32_t)512)
#define STUB_HEADROOM_BLOCKS ((uint32_t)8)
#define STUB_BYTES ((STUB_BLOCKS + STUB_HEADROOM_BLOCKS) * (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES)

/* The pack used by the boot check is 1.05 MiB, so that one stub reports 2 MiB. */
#define PACK_STUB_BLOCKS ((uint32_t)4096)

/* A burst for the power-cut sweep. 40 records is ~200 programs at 512-byte
 * pages, which is enough to fill and compact a metadata block (the operation a
 * cut must survive) and small enough that sweeping every program is a host
 * test, not a batch job. */
#define CUT_BURST_RECORDS ((uint32_t)40)
#define CUT_MAX_OPS ((uint32_t)4096)
#define CUT_PAYLOAD_BYTES ((uint32_t)24)

/* ---- the stub medium: a managed device with no erase ----
 *
 * One static instance, because `kin_emmc_block_api_t` has no context argument:
 * a board has one eMMC and the module keeps its card handle static
 * (src/storage_emmc.h).
 */
typedef struct emmc_stub {
    uint8_t *mem;
    uint32_t bytes;  /* bytes of `mem` */
    uint32_t page;   /* block size reported by init; 0 = state nothing */
    uint32_t blocks; /* block count reported by init; 0 = state nothing */
    int init_fails;  /* init returns an error */
    int io_fails;    /* every read/write returns an error */
    uint32_t reads;
    uint32_t programs;
    uint32_t erases;
    uint32_t prog_bytes;
    uint32_t refused; /* accesses the stub itself rejected */
    uint32_t ops;     /* programs attempted since the counter was zeroed */
    int fail_at;      /* 0 = never; N = the Nth program and every one after */
    int torn;         /* a failing program lands half its bytes first */
    int powered_off;
} emmc_stub_t;

static emmc_stub_t g_stub;

static int stub_bounds(const emmc_stub_t *s, uint32_t block, uint32_t count) {
    uint32_t page = s->page != 0u ? s->page : (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES;
    if (count == 0u || page == 0u) {
        return 0;
    }
    if (block >= s->bytes / page) {
        return 0;
    }
    if (count > (s->bytes / page) - block) {
        return 0;
    }
    return 1;
}

static int stub_init(kin_emmc_geometry_t *out_geometry) {
    if (out_geometry == NULL) {
        return KIN_EMMC_ERR_ARG;
    }
    if (g_stub.init_fails != 0) {
        return KIN_EMMC_ERR_MEDIUM;
    }
    out_geometry->block_size = g_stub.page;
    out_geometry->block_count = g_stub.blocks;
    return KIN_EMMC_OK;
}

static int stub_read(uint32_t block, uint32_t count, uint8_t *out) {
    uint32_t page = g_stub.page != 0u ? g_stub.page : (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES;
    if (out == NULL || stub_bounds(&g_stub, block, count) == 0) {
        g_stub.refused++;
        return KIN_EMMC_ERR_ARG;
    }
    if (g_stub.io_fails != 0 || g_stub.powered_off != 0) {
        return KIN_EMMC_ERR_MEDIUM;
    }
    g_stub.reads++;
    memcpy(out, g_stub.mem + (size_t)block * page, (size_t)count * page);
    return KIN_EMMC_OK;
}

static int stub_write(uint32_t block, uint32_t count, const uint8_t *in) {
    uint32_t page = g_stub.page != 0u ? g_stub.page : (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES;
    uint32_t bytes;
    if (in == NULL || stub_bounds(&g_stub, block, count) == 0) {
        g_stub.refused++;
        return KIN_EMMC_ERR_ARG;
    }
    bytes = count * page;
    g_stub.ops++;
    if (g_stub.powered_off != 0 || (g_stub.fail_at > 0 && g_stub.ops >= (uint32_t)g_stub.fail_at)) {
        g_stub.powered_off = 1;
        if (g_stub.torn != 0) {
            /* A program that dies part way: some of the bytes land. A managed
             * device does not promise anything better, and this is the case
             * that actually happens when a rail drops. */
            uint32_t keep = bytes / 2u;
            if (keep == 0u) {
                keep = 1u;
            }
            memcpy(g_stub.mem + (size_t)block * page, in, (size_t)keep);
        }
        return KIN_EMMC_ERR_MEDIUM;
    }
    /* No "already programmed" refusal: a managed device accepts a program over
     * programmed bytes, which is exactly why the erase callback can be a no-op
     * and why the fake in test_storage_lfs.c (which does refuse) is not a
     * model of this medium. */
    memcpy(g_stub.mem + (size_t)block * page, in, (size_t)bytes);
    g_stub.programs++;
    g_stub.prog_bytes += bytes;
    return KIN_EMMC_OK;
}

static int stub_erase(uint32_t block, uint32_t count) {
    if (stub_bounds(&g_stub, block, count) == 0) {
        g_stub.refused++;
        return KIN_EMMC_ERR_ARG;
    }
    g_stub.erases++;
    /* The no-op. Not a convenience: nsx_emmc.h has block_read and block_write
     * and no erase at all, so the device-side binding cannot do anything else
     * (src/storage_emmc.c). */
    return KIN_EMMC_OK;
}

static kin_emmc_block_api_t stub_api(void) {
    kin_emmc_block_api_t api;
    api.init = stub_init;
    api.read = stub_read;
    api.write = stub_write;
    api.erase = stub_erase;
    api.name = "emmc-stub";
    return api;
}

/* Fresh medium. 0xFF is what a factory-fresh card reads as; the no-op erase
 * never restores it, which is the point. */
static void stub_reset(uint32_t page, uint32_t blocks, uint32_t bytes) {
    memset(&g_stub, 0, sizeof(g_stub));
    g_stub.mem = (uint8_t *)malloc((size_t)bytes);
    if (g_stub.mem == NULL) {
        printf("storage_emmc: out of memory for %u bytes of stub medium\n", (unsigned)bytes);
        exit(1);
    }
    memset(g_stub.mem, 0xFF, (size_t)bytes);
    g_stub.bytes = bytes;
    g_stub.page = page;
    g_stub.blocks = blocks;
}

static void stub_free(void) {
    free(g_stub.mem);
    g_stub.mem = NULL;
}

/* ---- tiny assertion harness ---- */

static int g_checks;
static int g_failures;

static void check(int condition, const char *what) {
    g_checks++;
    if (!condition) {
        g_failures++;
        printf("storage_emmc: FAIL: %s\n", what);
    }
}

static void check_status(int actual, int expected, const char *what) {
    g_checks++;
    if (actual != expected) {
        g_failures++;
        printf("storage_emmc: FAIL: %s: expected %d, got %d\n", what, expected, actual);
    }
}

/* ---- 1. geometry discovery ---- */

static void check_discovery(void) {
    kin_storage_emmc_t dev;
    kin_blockdev_io_t io;
    kin_lfs_t fs;
    kin_emmc_block_api_t api = stub_api();

    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    memset(&fs, 0, sizeof(fs));
    check_status(kin_storage_emmc_bind_api(&dev, &api), KIN_EMMC_OK, "bind the stub medium");

    printf("storage_emmc: medium reports %u-byte blocks, %u blocks; binding derives "
           "capacity=%u page=%u block=%u erase=%u first_block=%u blocks=%u\n",
           (unsigned)dev.medium.block_size, (unsigned)dev.medium.block_count,
           (unsigned)dev.geom.capacity, (unsigned)dev.geom.page_size, (unsigned)dev.geom.block_size,
           (unsigned)dev.geom.erase_size, (unsigned)dev.first_block, (unsigned)dev.block_count);

    check(dev.medium.block_size == KIN_EMMC_MEDIUM_BLOCK_BYTES, "medium stated its 512 B block");
    check(dev.medium.block_count == STUB_BLOCKS, "medium stated its block count");
    /* The reported capacity (256 KiB) is smaller than KIN_EMMC_PARTITION_BYTES
     * (4 MiB), so the partition must shrink to the medium. */
    check(dev.geom.capacity == STUB_BLOCKS * (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES,
          "capacity is the smaller of the medium and the partition knob");
    check(dev.geom.page_size == (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES,
          "page is the medium's block");
    check(dev.geom.block_size == (uint32_t)KIN_EMMC_LFS_BLOCK_BYTES, "block is the littlefs block");
    check(dev.geom.erase_size == dev.geom.block_size, "erase unit is one littlefs block");
    check(dev.block_count == dev.geom.capacity / dev.geom.page_size,
          "medium blocks in the partition");
    check(dev.first_block == (uint32_t)KIN_EMMC_PARTITION_FIRST_BLOCK,
          "partition offset is honoured");

    /* The vtable states the same numbers the mount validates. */
    check_status(kin_storage_emmc_blockdev(&dev, &io), KIN_EMMC_OK, "build the vtable");
    check(io.geom.capacity == dev.geom.capacity && io.geom.page_size == dev.geom.page_size &&
              io.geom.block_size == dev.geom.block_size &&
              io.geom.erase_size == dev.geom.erase_size,
          "vtable carries the derived geometry");
    check(io.read != NULL && io.write != NULL && io.erase != NULL,
          "vtable has all three callbacks");
    check(io.ctx == &dev, "vtable borrows the binding");

    /* And littlefs is configured from it, with cache_size derived from the
     * 512-byte page rather than from a constant. */
    check_status(kin_lfs_format(&fs, io), KIN_LFS_OK, "format on the stub medium");
    check(fs.cfg.read_size == (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, "cfg.read_size is the page");
    check(fs.cfg.prog_size == (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, "cfg.prog_size is the page");
    check(fs.cfg.cache_size == (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, "cache_size is derived");
    check(fs.cfg.block_size == (uint32_t)KIN_EMMC_LFS_BLOCK_BYTES, "cfg.block_size is the block");
    check(fs.cfg.block_count == dev.geom.capacity / dev.geom.block_size,
          "cfg.block_count is derived");
    printf("storage_emmc: littlefs cache_size=%u block_count=%u from a %u-byte page\n",
           (unsigned)fs.cfg.cache_size, (unsigned)fs.cfg.block_count, (unsigned)fs.cfg.read_size);
    kin_lfs_unmount(&fs);

    /* The partition offset is not a decoration: the blocks in front of it are
     * not ours, so a format must not have touched them. This target is built
     * with KIN_EMMC_PARTITION_FIRST_BLOCK=8 for exactly this check. */
    {
        uint32_t i;
        int untouched = 1;
        for (i = 0;
             i < (uint32_t)KIN_EMMC_PARTITION_FIRST_BLOCK * (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES;
             i++) {
            if (g_stub.mem[i] != 0xFFu) {
                untouched = 0;
                break;
            }
        }
        check(untouched, "the medium blocks before the partition are untouched");
        check(g_stub.programs > 0u, "the format did program inside the partition");
    }

    kin_storage_emmc_release(&dev);
    check(dev.bound == 0 && dev.api == NULL, "release unbinds");
    check_status(kin_storage_emmc_blockdev(&dev, &io), KIN_EMMC_ERR_UNBOUND,
                 "a released binding has no vtable");
    stub_free();
}

/* ---- 1b. a capacity that is not a whole number of blocks is ROUNDED DOWN ----
 *
 * docs/STORAGE.md §7 states this as a rule, so it is pinned here: a medium
 * whose reported capacity leaves a remainder smaller than one littlefs block
 * must shrink the filesystem to the blocks it can describe and leave the tail
 * unaddressable. It is NOT a refusal — that distinction is the whole point of
 * the check, because a guard that rejected a mis-sized partition would be a
 * different (and worse) contract than one that truncates it. */
static void check_capacity_rounding(void) {
    kin_storage_emmc_t dev;
    kin_blockdev_io_t io;
    kin_emmc_block_api_t api = stub_api();
    uint8_t page[KIN_EMMC_MEDIUM_BLOCK_BYTES];
    /* 512 whole blocks (256 KiB) plus three 512-byte blocks of tail: 263,680
     * bytes, which is 64.375 littlefs blocks of 4 KiB. */
    uint32_t reported_blocks = STUB_BLOCKS + 3u;
    uint32_t reported_bytes = reported_blocks * (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES;
    uint32_t whole_blocks = reported_bytes / (uint32_t)KIN_EMMC_LFS_BLOCK_BYTES;

    check(reported_bytes % (uint32_t)KIN_EMMC_LFS_BLOCK_BYTES != 0u,
          "the fixture capacity really is not a whole number of blocks");
    check(whole_blocks == STUB_BLOCKS / ((uint32_t)KIN_EMMC_LFS_BLOCK_BYTES /
                                         (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES),
          "the fixture rounds down to 64 littlefs blocks");

    /* The stub must hold the partition offset's headroom as well as what the
     * medium reports: the partition starts at medium block 8, so the last
     * addressable block is 8 + 515 - 1, not 515 - 1. */
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, reported_blocks,
               (reported_blocks + STUB_HEADROOM_BLOCKS) * (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES);
    check_status(kin_storage_emmc_bind_api(&dev, &api), KIN_EMMC_OK,
                 "a non-multiple capacity binds rather than being refused");
    check(dev.geom.capacity == whole_blocks * (uint32_t)KIN_EMMC_LFS_BLOCK_BYTES,
          "the partition is rounded down to whole littlefs blocks");
    check(dev.geom.capacity < reported_bytes, "the tail is not part of the filesystem");
    check(dev.block_count == dev.geom.capacity / dev.geom.page_size,
          "only the whole blocks are addressable through the vtable");
    printf("storage_emmc: %u B reported -> %u B partition (rounded down, %u B of tail dropped)\n",
           (unsigned)reported_bytes, (unsigned)dev.geom.capacity,
           (unsigned)(reported_bytes - dev.geom.capacity));

    check_status(kin_storage_emmc_blockdev(&dev, &io), KIN_EMMC_OK,
                 "vtable for the rounded medium");
    check(io.read(io.ctx, dev.geom.capacity - dev.geom.page_size, page, dev.geom.page_size) == 0,
          "the last whole block reads");
    check(io.read(io.ctx, dev.geom.capacity, page, dev.geom.page_size) != 0,
          "the rounded-off tail is not addressable");

    kin_storage_emmc_release(&dev);
    stub_free();
}

/* ---- 2. the two refusals ---- */

static void check_refusals(void) {
    kin_storage_emmc_t dev;
    kin_blockdev_io_t io;
    kin_lfs_t fs;
    kin_emmc_block_api_t api = stub_api();

    /* (a) The binding's own refusal: a partition too small for two metadata
     * pairs and a file. 16 medium blocks of 512 B is 8 KiB = 2 littlefs
     * blocks. */
    memset(&fs, 0, sizeof(fs));
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, 16u,
               16u * (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES);
    check_status(kin_storage_emmc_bind_api(&dev, &api), KIN_EMMC_ERR_GEOMETRY,
                 "a partition below four littlefs blocks is refused");
    check(dev.bound == 0, "a refused bind leaves the medium unbound");
    stub_free();

    /* (b) The littlefs guard's refusal, which is the one that matters: the
     * medium states an 8 KiB page. The binding can state that geometry — it is
     * arithmetically consistent — but this build's static caches are sized for
     * KIN_LFS_MAX_PAGE_SIZE, so the derived cache would be smaller than a page.
     * That is KIN_LFS_ERR_GEOMETRY from kin_lfs_mount, not a clamp to 4 KiB
     * behind the medium's back. */
    stub_reset(8192u, 64u, 64u * 8192u);
    check_status(kin_storage_emmc_bind_api(&dev, &api), KIN_EMMC_OK,
                 "an 8 KiB-page medium binds (the binding reports, it does not judge)");
    check(dev.geom.page_size == 8192u, "the stated page is carried through, not clamped");
    check_status(kin_storage_emmc_blockdev(&dev, &io), KIN_EMMC_OK, "vtable for the 8 KiB medium");
    check_status(kin_lfs_mount(&fs, io), KIN_LFS_ERR_GEOMETRY,
                 "a page the static caches cannot serve is refused by the guard");
    printf("storage_emmc: 8 KiB page -> %s (%s)\n", kin_lfs_status_name(KIN_LFS_ERR_GEOMETRY),
           "kin_lfs_mount, not a clamp");
    kin_storage_emmc_release(&dev);
    stub_free();

    /* (c) A medium that does not come up is a named medium error, not a
     * geometry one: the two are different failures and boot reports both. */
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    g_stub.init_fails = 1;
    check_status(kin_storage_emmc_bind_api(&dev, &api), KIN_EMMC_ERR_MEDIUM,
                 "a medium that fails to initialise is KIN_EMMC_ERR_MEDIUM");
    g_stub.init_fails = 0;
    stub_free();

    /* (d) Argument checks. */
    check_status(kin_storage_emmc_bind_api(NULL, &api), KIN_EMMC_ERR_ARG, "NULL binding");
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    check_status(kin_storage_emmc_bind_api(&dev, NULL), KIN_EMMC_ERR_ARG, "NULL api");
    {
        kin_emmc_block_api_t broken = stub_api();
        broken.write = NULL;
        check_status(kin_storage_emmc_bind_api(&dev, &broken), KIN_EMMC_ERR_ARG,
                     "an api without write is refused");
    }
    stub_free();
}

/* ---- 3. the vtable translation ---- */

static void check_translation(void) {
    kin_storage_emmc_t dev;
    kin_blockdev_io_t io;
    kin_emmc_block_api_t api = stub_api();
    uint8_t page[KIN_EMMC_MEDIUM_BLOCK_BYTES];
    uint8_t out[KIN_EMMC_MEDIUM_BLOCK_BYTES];
    uint8_t multi[4u * KIN_EMMC_MEDIUM_BLOCK_BYTES];
    uint32_t first = (uint32_t)KIN_EMMC_PARTITION_FIRST_BLOCK;

    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    check_status(kin_storage_emmc_bind_api(&dev, &api), KIN_EMMC_OK, "bind for translation");
    check_status(kin_storage_emmc_blockdev(&dev, &io), KIN_EMMC_OK, "vtable for translation");

    memset(page, 0xA5, sizeof(page));
    memset(out, 0, sizeof(out));
    memset(multi, 0x5A, sizeof(multi));

    /* Address 0 of the vtable is medium block `first`, not block 0. */
    check(io.write(io.ctx, 0u, page, sizeof(page)) == 0, "write the first partition block");
    check(g_stub.mem[(size_t)first * KIN_EMMC_MEDIUM_BLOCK_BYTES] == 0xA5u,
          "vtable address 0 lands on the partition's first medium block");
    check(io.read(io.ctx, 0u, out, sizeof(out)) == 0, "read the first partition block");
    check(memcmp(page, out, sizeof(page)) == 0, "read back what was written");

    /* A multi-block transfer is one medium call, not a loop of 512-byte ones:
     * littlefs asks in whole pages and the vtable passes the count through. */
    {
        uint32_t programs_before = g_stub.programs;
        check(io.write(io.ctx, 4u * (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, multi,
                       (uint32_t)sizeof(multi)) == 0,
              "write four medium blocks in one call");
        check(g_stub.programs == programs_before + 1u, "one medium program for a four-block write");
        memset(out, 0, sizeof(out));
        check(io.read(io.ctx, 4u * (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, out, sizeof(out)) == 0,
              "read back the first of the four blocks");
        check(memcmp(out, multi, sizeof(out)) == 0, "the four-block write landed where it said");
    }

    /* Alignment: a half-page write is refused here rather than truncated. */
    check(io.write(io.ctx, 3u, page, 1u) != 0, "an unaligned write is refused");
    check(io.read(io.ctx, 3u, out, 1u) != 0, "an unaligned read is refused");

    /* Range: the last partition byte is addressable, one past it is not. */
    {
        uint32_t last = dev.geom.capacity - dev.geom.page_size;
        uint32_t last_block = dev.geom.capacity - dev.geom.block_size;
        check(io.read(io.ctx, last, out, dev.geom.page_size) == 0,
              "the last partition block reads");
        check(io.read(io.ctx, last + dev.geom.page_size, out, dev.geom.page_size) != 0,
              "one block past the partition is refused");
        check(io.read(io.ctx, 0u, out, dev.geom.capacity + dev.geom.page_size) != 0,
              "a length past the partition is refused");
        check(io.erase(io.ctx, last_block, dev.geom.block_size) == 0,
              "the last littlefs block erases");
    }

    /* NULL buffer, zero length. */
    check(io.read(io.ctx, 0u, NULL, dev.geom.page_size) != 0, "a NULL read buffer is refused");
    check(io.write(io.ctx, 0u, NULL, dev.geom.page_size) != 0, "a NULL write buffer is refused");
    check(io.read(io.ctx, 0u, out, 0u) == 0, "a zero-length read is a no-op");

    /* A medium error surfaces as a vtable failure, which littlefs turns into
     * KIN_LFS_ERR_IO. */
    g_stub.io_fails = 1;
    check(io.read(io.ctx, 0u, out, dev.geom.page_size) != 0, "a medium read error surfaces");
    g_stub.io_fails = 0;

    /* Erase reaches the medium (and the medium ignores it, by design). */
    {
        uint32_t erases_before = g_stub.erases;
        check(io.erase(io.ctx, 0u, dev.geom.block_size) == 0, "erase succeeds");
        check(g_stub.erases == erases_before + 1u, "erase reached the medium");
    }

    kin_storage_emmc_release(&dev);
    stub_free();
}

/* ---- 4. a round trip on a medium whose erase does nothing ---- */

static void fill_payload(uint8_t *buf, uint32_t len, uint32_t seed) {
    uint32_t i;
    for (i = 0; i < len; i++) {
        buf[i] = (uint8_t)((seed * 31u + i * 7u) & 0xFFu);
    }
}

static void check_noop_erase_roundtrip(void) {
    kin_storage_emmc_t dev;
    kin_blockdev_io_t io;
    kin_lfs_t fs;
    kin_emmc_block_api_t api = stub_api();
    uint8_t payload[KIN_LFS_LOG_MAX_PAYLOAD];
    uint8_t readback[KIN_LFS_LOG_MAX_PAYLOAD];
    uint8_t catalog[1024];
    uint8_t image[1024];
    uint32_t i;
    uint32_t len = 0u;

    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    memset(&fs, 0, sizeof(fs));
    check_status(kin_storage_emmc_bind_api(&dev, &api), KIN_EMMC_OK, "bind for the round trip");
    check_status(kin_storage_emmc_blockdev(&dev, &io), KIN_EMMC_OK, "vtable for the round trip");
    check_status(kin_lfs_format(&fs, io), KIN_LFS_OK, "format");

    fill_payload(catalog, sizeof(catalog), 3u);
    check_status(kin_lfs_catalog_write(&fs, catalog, (uint32_t)sizeof(catalog)), KIN_LFS_OK,
                 "write the catalog");
    for (i = 0; i < 5u; i++) {
        uint32_t n = (i == 0u) ? 0u : (i == 1u) ? 1u : (i == 2u) ? 8u : (i == 3u) ? 61u : 248u;
        fill_payload(payload, n, i + 1u);
        check_status(kin_lfs_log_append(&fs, payload, n), KIN_LFS_OK, "append a record");
    }
    kin_lfs_unmount(&fs);

    /* Remount over the same no-op-erase medium. Nothing was ever returned to
     * 0xFF, so this is the check that the filesystem does not need that. */
    check_status(kin_lfs_mount(&fs, io), KIN_LFS_OK, "remount over a no-op-erase medium");
    check_status(kin_lfs_catalog_read(&fs, 0u, image, (uint32_t)sizeof(image)), KIN_LFS_OK,
                 "read the catalog back");
    check(memcmp(catalog, image, sizeof(catalog)) == 0, "the catalog is byte-identical");
    check_status(kin_lfs_log_count(&fs, &len), KIN_LFS_OK, "count records");
    check(len == 5u, "all five records survived the remount");
    for (i = 0; i < 5u; i++) {
        uint32_t got = 0u;
        uint32_t n = (i == 0u) ? 0u : (i == 1u) ? 1u : (i == 2u) ? 8u : (i == 3u) ? 61u : 248u;
        fill_payload(payload, n, i + 1u);
        check_status(kin_lfs_log_read(&fs, i, readback, (uint32_t)sizeof(readback), &got),
                     KIN_LFS_OK, "read a record back");
        check(got == n && memcmp(payload, readback, n) == 0, "the record is byte-identical");
    }
    printf("storage_emmc: no-op-erase medium: catalog 1024 B + 5 records survived a remount; "
           "%u programs, %u erases, %u bytes programmed\n",
           (unsigned)g_stub.programs, (unsigned)g_stub.erases, (unsigned)g_stub.prog_bytes);
    kin_lfs_unmount(&fs);
    kin_storage_emmc_release(&dev);
    stub_free();
}

/* ---- 5. the boot sequence ---- */

static kin_storage_boot_t g_boot;

/* Provision the medium the way a factory pass would: format, then optionally
 * the catalog, then some log records. Uses its own kin_lfs_t, which must be
 * unmounted before the boot under test runs — the static caches allow exactly
 * one mounted image. */
static void provision(const uint8_t *image, uint32_t image_len, uint32_t records) {
    kin_storage_emmc_t dev;
    kin_blockdev_io_t io;
    kin_lfs_t fs;
    kin_emmc_block_api_t api = stub_api();
    uint8_t payload[CUT_PAYLOAD_BYTES];
    uint32_t i;

    memset(&fs, 0, sizeof(fs));
    check_status(kin_storage_emmc_bind_api(&dev, &api), KIN_EMMC_OK, "provision: bind");
    check_status(kin_storage_emmc_blockdev(&dev, &io), KIN_EMMC_OK, "provision: vtable");
    check_status(kin_lfs_format(&fs, io), KIN_LFS_OK, "provision: format");
    if (image != NULL) {
        check_status(kin_lfs_catalog_write(&fs, image, image_len), KIN_LFS_OK,
                     "provision: catalog");
    }
    for (i = 0; i < records; i++) {
        fill_payload(payload, CUT_PAYLOAD_BYTES, i + 1u);
        check_status(kin_lfs_log_append(&fs, payload, CUT_PAYLOAD_BYTES), KIN_LFS_OK,
                     "provision: append");
    }
    kin_lfs_unmount(&fs);
    kin_storage_emmc_release(&dev);
}

static uint8_t *load_pack(uint32_t *out_len) {
    FILE *f = fopen(CATALOG_SEED_PACK_PATH, "rb");
    uint8_t *buf;
    long size;
    if (f == NULL) {
        printf("storage_emmc: FAIL: cannot open %s\n", CATALOG_SEED_PACK_PATH);
        g_failures++;
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        printf("storage_emmc: FAIL: cannot size %s\n", CATALOG_SEED_PACK_PATH);
        fclose(f);
        g_failures++;
        return NULL;
    }
    buf = (uint8_t *)malloc((size_t)size);
    if (buf == NULL || fread(buf, 1u, (size_t)size, f) != (size_t)size) {
        printf("storage_emmc: FAIL: cannot read %s\n", CATALOG_SEED_PACK_PATH);
        free(buf);
        fclose(f);
        g_failures++;
        return NULL;
    }
    fclose(f);
    *out_len = (uint32_t)size;
    return buf;
}

static void check_boot_paths(void) {
    uint8_t small[512];
    uint32_t pack_len = 0u;
    uint8_t *pack;

    /* (a) No medium at all. Boot must continue and say why. */
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    g_stub.init_fails = 1;
    memset(&g_boot, 0, sizeof(g_boot));
    check_status(kin_storage_boot(&g_boot), KIN_EMMC_OK, "boot without a medium still boots");
    check(g_boot.bind_status == KIN_EMMC_ERR_MEDIUM, "boot names the medium failure");
    check(g_boot.fs_mounted == 0 && g_boot.catalog_mounted == 0, "no filesystem, no catalog");
    check(g_boot.catalog_status == KIN_CATALOG_ERR_UNMOUNTED, "catalog status names the absence");
    kin_storage_boot_release(&g_boot);
    stub_free();

    /* (b) A medium, an image, but no catalog: the ordinary first boot. */
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    provision(NULL, 0u, 2u);
    memset(&g_boot, 0, sizeof(g_boot));
    check_status(kin_storage_boot(&g_boot), KIN_EMMC_OK, "boot without a catalog still boots");
    check(g_boot.bind_status == KIN_EMMC_OK, "the medium came up");
    check(g_boot.fs_mounted == 1, "the filesystem mounted");
    check(g_boot.fs_status == KIN_LFS_ERR_NOENT, "the catalog stat says NOENT");
    check(g_boot.catalog_status == KIN_CATALOG_ERR_MISSING, "the catalog status names it missing");
    check(g_boot.catalog_mounted == 0, "no catalog is mounted");
    {
        uint8_t title[64];
        kin_catalog_row_t row;
        memset(&row, 0, sizeof(row));
        row.title = title;
        row.title_cap = (uint32_t)sizeof(title);
        check_status(kin_catalog_first_row(&g_boot.catalog, &row), KIN_CATALOG_ERR_UNMOUNTED,
                     "an absent catalog exposes no record");
    }
    printf("storage_emmc: boot with no catalog -> fs=%s catalog=%s\n",
           kin_lfs_status_name(g_boot.fs_status), kin_catalog_status_name(g_boot.catalog_status));
    kin_storage_boot_release(&g_boot);
    stub_free();

    /* (c) A catalog that is there but is not a pack. Boot continues, the mount
     * is refused by name, and nothing can read a record through it. */
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    fill_payload(small, sizeof(small), 9u); /* not a pica pack: wrong magic */
    provision(small, (uint32_t)sizeof(small), 0u);
    memset(&g_boot, 0, sizeof(g_boot));
    check_status(kin_storage_boot(&g_boot), KIN_EMMC_OK, "boot with a corrupt catalog still boots");
    check(g_boot.fs_mounted == 1, "the filesystem still mounted");
    check(g_boot.fs_status == KIN_LFS_OK, "the corrupt catalog is a present file");
    check(g_boot.catalog_status == KIN_CATALOG_ERR_MAGIC, "the corrupt catalog is refused by name");
    check(g_boot.catalog_mounted == 0, "no catalog is mounted");
    check(g_boot.catalog_bytes == 0u, "the reported catalog size is zero after a refusal");
    {
        uint8_t title[64];
        kin_catalog_row_t row;
        memset(&row, 0, sizeof(row));
        row.title = title;
        row.title_cap = (uint32_t)sizeof(title);
        check_status(kin_catalog_first_row(&g_boot.catalog, &row), KIN_CATALOG_ERR_UNMOUNTED,
                     "a corrupt catalog exposes no record");
    }
    printf("storage_emmc: boot with a corrupt catalog -> catalog=%s\n",
           kin_catalog_status_name(g_boot.catalog_status));
    kin_storage_boot_release(&g_boot);
    stub_free();

    /* (d) The real thing: pica's seeded pack, through the same boot call the
     * firmware makes. This is the end-to-end path — eMMC vtable, littlefs,
     * /catalog.pica, kin_catalog_mount — with the bytes pica actually ships. */
    pack = load_pack(&pack_len);
    if (pack != NULL) {
        stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, PACK_STUB_BLOCKS,
                   (PACK_STUB_BLOCKS + STUB_HEADROOM_BLOCKS) *
                       (uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES);
        provision(pack, pack_len, 1u);
        memset(&g_boot, 0, sizeof(g_boot));
        check_status(kin_storage_boot(&g_boot), KIN_EMMC_OK, "boot with the seeded pack");
        check(g_boot.fs_mounted == 1, "filesystem mounted");
        check(g_boot.catalog_status == KIN_CATALOG_OK, "the seeded pack mounted");
        check(g_boot.catalog_mounted == 1, "catalog_mounted is set");
        check(g_boot.catalog_bytes == pack_len, "the catalog size is the pack size");
        check(g_boot.catalog.record_count == 165u, "165 records, as pica ships them");
        check(g_boot.catalog.total_size == pack_len, "the header agrees with the file size");
        {
            uint8_t title[64];
            uint8_t line[64];
            kin_catalog_row_t row;
            memset(&row, 0, sizeof(row));
            row.title = title;
            row.title_cap = (uint32_t)sizeof(title);
            row.line = line;
            row.line_cap = (uint32_t)sizeof(line);
            check_status(kin_catalog_first_row(&g_boot.catalog, &row), KIN_CATALOG_OK,
                         "row 0 reads through the eMMC binding");
            check(row.title_len == (uint32_t)strlen("Part I - Acknowledgement") &&
                      memcmp(title, "Part I - Acknowledgement", row.title_len) == 0,
                  "row 0 title is the one pica ships");
        }
        printf("storage_emmc: boot from a %u-byte pack over a %u-byte partition: %u records, "
               "%u programs, %u bytes programmed\n",
               (unsigned)pack_len, (unsigned)g_boot.dev.geom.capacity,
               (unsigned)g_boot.catalog.record_count, (unsigned)g_stub.programs,
               (unsigned)g_stub.prog_bytes);
        kin_storage_boot_release(&g_boot);
        stub_free();
        free(pack);
    }

    /* (e) A corrupt image (not a corrupt catalog): the mount itself fails, and
     * boot still continues rather than reformatting the user's storage. */
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    memset(g_stub.mem, 0x00, g_stub.bytes); /* no littlefs superblock anywhere */
    memset(&g_boot, 0, sizeof(g_boot));
    check_status(kin_storage_boot(&g_boot), KIN_EMMC_OK, "boot over a blank medium still boots");
    check(g_boot.bind_status == KIN_EMMC_OK, "the medium came up");
    check(g_boot.fs_mounted == 0, "nothing mounted: no format, no repair");
    /* Not just "not OK": a blank card has no littlefs superblock, so the mount
     * refuses it as corrupt. This is the outcome every first boot of an
     * unprovisioned card reaches (docs/BOOT.md §4.1). */
    check_status(g_boot.fs_status, KIN_LFS_ERR_CORRUPT, "a blank medium is refused as corrupt");
    check(g_boot.catalog_mounted == 0, "no catalog");
    printf("storage_emmc: boot over a blank medium -> fs=%s (no format, no repair)\n",
           kin_lfs_status_name(g_boot.fs_status));
    kin_storage_boot_release(&g_boot);
    stub_free();
}

/* ---- 6. power cut, on the medium whose erase does nothing ----
 *
 * The method is the one tests/host/test_storage_powercut.c uses, narrowed to
 * this medium: one clean burst counts the programs it costs, then for every N
 * the device is re-provisioned and the same burst is replayed with the Nth
 * program failing (and landing half its bytes, which is what a real program
 * does when the rail drops). Erases are not cut points here — the medium's
 * erase does not touch it, so a cut during one is unobservable, and that
 * asymmetry is exactly what this medium has and the erase-modelling fake does
 * not.
 *
 * After each cut the `kin_lfs_t` is wiped with memset rather than unmounted: a
 * power cut does not give littlefs a chance to write anything on the way out.
 * Then the boot sequence runs, and it must find:
 *
 *   - the catalog byte-identical,
 *   - every record that verifies intact and in order (nothing torn, nothing
 *     duplicated, nothing reordered),
 *   - no record the burst never wrote,
 *   - a filesystem that accepts the next append.
 */
static void cut_sweep(void) {
    uint8_t payload[CUT_PAYLOAD_BYTES];
    uint8_t readback[CUT_PAYLOAD_BYTES];
    uint8_t catalog[512];
    uint8_t image[512];
    uint32_t clean_ops;
    uint32_t i;
    uint32_t n;
    uint32_t checks_before = (uint32_t)g_checks;
    uint32_t failures_before = (uint32_t)g_failures;
    uint32_t erases_seen;

    fill_payload(catalog, sizeof(catalog), 11u);

    /* The clean burst: how many programs, and how many records commit. The
     * provisioning pass is not part of the sweep — a cut while formatting is a
     * different question (test_storage_powercut.c asks it) — so the op counter
     * is zeroed immediately before the burst. */
    stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
    provision(catalog, (uint32_t)sizeof(catalog), 0u);
    {
        kin_storage_boot_t *boot = &g_boot;
        uint32_t appended = 0u;
        memset(boot, 0, sizeof(*boot));
        check_status(kin_storage_boot(boot), KIN_EMMC_OK, "clean burst: boot");
        check(boot->fs_mounted == 1, "clean burst: the filesystem mounted");
        /* The catalog bytes here are a stream, not a pack: what the sweep needs
         * is that the bytes survive, and the boot path's pack handling is
         * check_boot_paths's job (a 1.05 MiB pack is too slow to rewrite for
         * every cut point). */
        check(boot->fs_status == KIN_LFS_OK, "clean burst: the catalog file is there");
        g_stub.ops = 0u;
        for (i = 0; i < CUT_BURST_RECORDS; i++) {
            fill_payload(payload, CUT_PAYLOAD_BYTES, i + 1u);
            if (kin_lfs_log_append(&boot->fs, payload, CUT_PAYLOAD_BYTES) == KIN_LFS_OK) {
                appended++;
            }
        }
        check(appended == CUT_BURST_RECORDS, "clean burst: every append committed");
        clean_ops = g_stub.ops;
        erases_seen = g_stub.erases;
        kin_storage_boot_release(boot);
    }
    stub_free();

    printf("storage_emmc: power cut on a no-op-erase medium: a clean burst of %u records costs "
           "%u programs (%u erases, none of them observable)\n",
           (unsigned)CUT_BURST_RECORDS, (unsigned)clean_ops, (unsigned)erases_seen);
    check(clean_ops > 0u && clean_ops <= CUT_MAX_OPS, "the burst fits the sweep bound");

    for (n = 1u; n <= clean_ops; n++) {
        uint32_t committed_before_cut = 0u;
        uint32_t verified = 0u;

        stub_reset((uint32_t)KIN_EMMC_MEDIUM_BLOCK_BYTES, STUB_BLOCKS, STUB_BYTES);
        provision(catalog, (uint32_t)sizeof(catalog), 0u);

        memset(&g_boot, 0, sizeof(g_boot));
        if (kin_storage_boot(&g_boot) != KIN_EMMC_OK) {
            check(0, "cut sweep: boot returned an error");
            stub_free();
            continue;
        }
        /* The cut is armed only now, so it lands inside the burst. */
        g_stub.ops = 0u;
        g_stub.fail_at = (int)n;
        g_stub.torn = 1;
        for (i = 0; i < CUT_BURST_RECORDS; i++) {
            fill_payload(payload, CUT_PAYLOAD_BYTES, i + 1u);
            if (kin_lfs_log_append(&g_boot.fs, payload, CUT_PAYLOAD_BYTES) == KIN_LFS_OK) {
                committed_before_cut++;
            }
            if (g_stub.powered_off != 0) {
                break; /* every append after this one fails too */
            }
        }

        /* Power cut: no unmount, no chance for littlefs to tidy up. */
        memset(&g_boot.fs, 0, sizeof(g_boot.fs));
        g_boot.fs_mounted = 0;
        g_boot.catalog_mounted = 0;
        g_boot.dev.bound = 0;

        /* Restore power and boot again. The cut is permanent for the burst, so
         * clear the injector first. */
        g_stub.fail_at = 0;
        g_stub.torn = 0;
        g_stub.powered_off = 0;
        memset(&g_boot, 0, sizeof(g_boot));
        check_status(kin_storage_boot(&g_boot), KIN_EMMC_OK, "cut sweep: boot after the cut");
        if (g_boot.fs_mounted == 0) {
            g_failures++;
            g_checks++;
            printf("storage_emmc: FAIL: cut %u: the filesystem did not remount (%s)\n", (unsigned)n,
                   kin_lfs_status_name(g_boot.fs_status));
            stub_free();
            continue;
        }
        check_status(kin_lfs_catalog_read(&g_boot.fs, 0u, image, (uint32_t)sizeof(image)),
                     KIN_LFS_OK, "cut sweep: catalog still readable");
        check(memcmp(catalog, image, sizeof(catalog)) == 0, "cut sweep: catalog byte-identical");
        check_status(kin_lfs_log_count(&g_boot.fs, &verified), KIN_LFS_OK, "cut sweep: count");
        check(verified <= committed_before_cut + 1u,
              "cut sweep: no record the burst never wrote is exposed");
        for (i = 0; i < verified; i++) {
            uint32_t got = 0u;
            fill_payload(payload, CUT_PAYLOAD_BYTES, i + 1u);
            check_status(
                kin_lfs_log_read(&g_boot.fs, i, readback, (uint32_t)sizeof(readback), &got),
                KIN_LFS_OK, "cut sweep: verified record reads");
            check(got == CUT_PAYLOAD_BYTES && memcmp(payload, readback, CUT_PAYLOAD_BYTES) == 0,
                  "cut sweep: verified record is whole and in order");
        }
        /* Recovery: the filesystem works again, not merely reads. */
        fill_payload(payload, CUT_PAYLOAD_BYTES, 0xEEu);
        check_status(kin_lfs_log_append(&g_boot.fs, payload, CUT_PAYLOAD_BYTES), KIN_LFS_OK,
                     "cut sweep: the first append after recovery commits");
        kin_storage_boot_release(&g_boot);
        stub_free();
    }

    printf("storage_emmc: swept %u of %u cut points on the no-op-erase medium: %u checks, "
           "%u failures in this sweep\n",
           (unsigned)clean_ops, (unsigned)clean_ops, (unsigned)((uint32_t)g_checks - checks_before),
           (unsigned)((uint32_t)g_failures - failures_before));
}

/* ---- main ---- */

/* The installed medium. File scope, not a stack frame: kin_storage_emmc_use_api
 * borrows the pointer and every later bind dereferences it, so an API struct
 * that went out of scope would be a use-after-scope the compiler cannot see
 * (src/storage_emmc.h says so, and AddressSanitizer proved it here). */
static kin_emmc_block_api_t g_installed_api;

int main(void) {
    printf("storage_emmc: LFS_NO_MALLOC, KIN_LFS_MAX_PAGE_SIZE %u B, medium page %u B, "
           "littlefs block %u B, partition first block %u\n",
           (unsigned)KIN_LFS_MAX_PAGE_SIZE, (unsigned)KIN_EMMC_MEDIUM_BLOCK_BYTES,
           (unsigned)KIN_EMMC_LFS_BLOCK_BYTES, (unsigned)KIN_EMMC_PARTITION_FIRST_BLOCK);

    /* The host build has no medium compiled in; a test must install one. */
    check(kin_storage_emmc_default_api() == NULL, "a host build compiles in no medium");
    g_installed_api = stub_api();
    check_status(kin_storage_emmc_use_api(&g_installed_api), KIN_EMMC_OK,
                 "install the stub medium");
    check(kin_storage_emmc_api() == &g_installed_api,
          "the installed medium is the one a bind uses");

    check_discovery();
    check_capacity_rounding();
    check_refusals();
    check_translation();
    check_noop_erase_roundtrip();
    check_boot_paths();
    cut_sweep();

    printf("storage_emmc: %d checks, %d failures\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
