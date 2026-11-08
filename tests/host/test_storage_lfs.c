/* test_storage_lfs.c — host test for src/storage_lfs.c.
 *
 * A RAM fake bound through `kin_blockdev_io_t`, with the fake counting what it
 * was asked to do, so "no heap" and "bounded work" are measurements rather than
 * claims:
 *
 *   - buffer bytes: `kin_lfs_buffer_bytes()` plus sizeof(kin_lfs_t) is the
 *     whole RAM bill this module adds, printed so a budget check can use it.
 *     The statics are sized by KIN_LFS_MAX_PAGE_SIZE because cache_size is
 *     derived from the device's page (docs/STORAGE.md §4), so the printed
 *     number is the cost of the build, not of this 256-byte-page fake.
 *   - no heap: compiled with LFS_NO_MALLOC, and `lfs_file_open` on the live
 *     handle is asserted to fail with LFS_ERR_NOMEM. That is the property, not
 *     the macro.
 *   - mount cost: a synthetic 8 KiB catalog written once and re-read, with the
 *     bytes the device programmed reported, and a host mount/remount timing
 *     printed as a reference (host RAM fake, not eMMC — docs/STORAGE.md says
 *     so).
 *
 * The catalog bytes here are deliberately NOT a pica pack. This layer is
 * format-agnostic: it stores and returns bytes. Producing a pack is pica's job
 * (kin-engines/pica) and reading one is tests/host/test_catalog_mount.c's;
 * `docs/CATALOG.md` is explicit that this repository never generates a pack,
 * and a hand-rolled "valid" one here would be exactly that.
 *
 * Power-cut behaviour lives in tests/host/test_storage_powercut.c, which runs
 * its own fake because the fault injector is a test instrument and does not
 * belong in src/. The two fakes are duplicated on purpose: a shared header
 * would be a third file this stage did not ask for.
 */
#include "storage_lfs.h"

/* This file is the no-heap proof. Built without LFS_NO_MALLOC it would be
 * testing a different library than the one the firmware gets, so refuse. */
#if !defined(LFS_NO_MALLOC)
#error "test_storage_lfs must be built with LFS_NO_MALLOC"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Geometry used by every check here: 256 KiB of 4 KiB blocks with 256-byte
 * pages. block_size is littlefs' unit, page_size its program/read unit, and
 * erase_size is what the media erases — equal to block_size for a block-erase
 * device (docs/STORAGE.md §3). */
#define DEV_BLOCKS ((uint32_t)64)
#define DEV_BLOCK_BYTES ((uint32_t)4096)
#define DEV_PAGE_BYTES ((uint32_t)256)
#define DEV_ERASE_BYTES ((uint32_t)4096)
#define DEV_BYTES (DEV_BLOCKS * DEV_BLOCK_BYTES)
#define MAX_BLOCKS ((uint32_t)128)

/* ---- the RAM fake: geometry, erase-before-prog, no in-place reprogram ----
 *
 * Two device rules are modelled, because a filesystem that assumes NOR
 * byte-write semantics would violate both:
 *
 *   1. a block must be erased before it is programmed;
 *   2. a program appends inside its block — it never lands on bytes this block
 *      already programmed, because real flash cannot rewrite a programmed byte
 *      without erasing the block first.
 *
 * Rule 2 is also the assertion that littlefs never rewrites in place: if it
 * ever does, the fake refuses the program (`prog_refused`) instead of silently
 * accepting it, and the test fails on the filesystem's own error.
 */
typedef struct ram_disk {
    uint8_t *mem;
    uint32_t size;
    kin_block_geometry_t geom;
    uint32_t prog_hi[MAX_BLOCKS]; /* highest programmed offset per block */
    uint32_t reads;
    uint32_t writes;
    uint32_t erases;
    uint32_t bytes_programmed;
    uint32_t prog_refused;
    uint32_t refused_addr;
} ram_disk_t;

static int ram_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
    ram_disk_t *d = (ram_disk_t *)ctx;
    if (d == NULL || (out == NULL && len != 0u)) {
        return -1;
    }
    if (addr > d->size || len > d->size - addr) {
        return -1;
    }
    if (len != 0u) {
        memcpy(out, d->mem + addr, (size_t)len);
    }
    d->reads++;
    return 0;
}

static int ram_write(void *ctx, uint32_t addr, const uint8_t *in, uint32_t len) {
    ram_disk_t *d = (ram_disk_t *)ctx;
    uint32_t blk;
    uint32_t off;
    if (d == NULL || (in == NULL && len != 0u)) {
        return -1;
    }
    if (addr > d->size || len > d->size - addr) {
        return -1;
    }
    if ((addr % d->geom.page_size) != 0u || (len % d->geom.page_size) != 0u) {
        return -1; /* a program is page-granular */
    }
    blk = addr / d->geom.block_size;
    off = addr % d->geom.block_size;
    if (blk >= MAX_BLOCKS) {
        return -1;
    }
    if (len > d->geom.block_size - off) {
        return -1; /* a program never spans a block boundary */
    }
    d->writes++;
    if (off < d->prog_hi[blk]) {
        d->prog_refused++;
        d->refused_addr = addr;
        return -1; /* already-programmed bytes: erase the block first */
    }
    if (len != 0u) {
        memcpy(d->mem + addr, in, (size_t)len);
    }
    d->prog_hi[blk] = off + len;
    d->bytes_programmed += len;
    return 0;
}

static int ram_erase(void *ctx, uint32_t addr, uint32_t len) {
    ram_disk_t *d = (ram_disk_t *)ctx;
    uint32_t blk;
    if (d == NULL) {
        return -1;
    }
    if (addr > d->size || len > d->size - addr) {
        return -1;
    }
    if ((addr % d->geom.erase_size) != 0u || (len % d->geom.erase_size) != 0u) {
        return -1;
    }
    for (blk = addr / d->geom.block_size;
         blk < (addr + len) / d->geom.block_size && blk < MAX_BLOCKS; blk++) {
        d->prog_hi[blk] = 0;
    }
    memset(d->mem + addr, 0xFF, (size_t)len);
    d->erases++;
    return 0;
}

static kin_blockdev_io_t ram_io(ram_disk_t *d) {
    kin_blockdev_io_t io;
    io.read = ram_read;
    io.write = ram_write;
    io.erase = ram_erase;
    io.geom = d->geom;
    io.ctx = d;
    return io;
}

static void ram_init(ram_disk_t *d, uint8_t *mem, uint32_t bytes, uint32_t block_bytes,
                     uint32_t page_bytes, uint32_t erase_bytes) {
    memset(d, 0, sizeof(*d));
    memset(mem, 0xFF, (size_t)bytes);
    d->mem = mem;
    d->size = bytes;
    d->geom.capacity = bytes;
    d->geom.block_size = block_bytes;
    d->geom.page_size = page_bytes;
    d->geom.erase_size = erase_bytes;
}

/* ---- tiny assertion harness ---- */

static int g_failures;
static int g_checks;

static void check(int cond, const char *what) {
    g_checks++;
    if (cond == 0) {
        g_failures++;
        printf("storage_lfs: FAIL %s\n", what);
    }
}

static void check_status(int got, int want, const char *what) {
    g_checks++;
    if (got != want) {
        g_failures++;
        printf("storage_lfs: FAIL %s (got %s %d, want %s)\n", what, kin_lfs_status_name(got), got,
               kin_lfs_status_name(want));
    }
}

/* Deterministic, and different for every offset, so a stale byte anywhere in
 * the range shows up as a mismatch rather than as a false pass. */
static void fill_pattern(uint8_t *buf, uint32_t len, uint32_t seed) {
    uint32_t i;
    for (i = 0; i < len; i++) {
        buf[i] = (uint8_t)((seed + i * 37u + (i >> 3)) & 0xFFu);
    }
}

static double now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

/* ---- checks ---- */

/* The templated number of blocks must fit the fake's own table. */
static void check_geometry_refusals(void) {
    uint8_t *mem = (uint8_t *)malloc(DEV_BYTES);
    ram_disk_t d;
    kin_lfs_t fs;
    kin_blockdev_io_t io;
    check(mem != NULL, "device allocation");
    memset(&fs, 0, sizeof(fs));

    /* The derivation itself, before any device is involved: cache_size is the
     * device's page, and a page this build's statics cannot hold has no cache at
     * all rather than a clamped one. Stated in terms of KIN_LFS_MAX_PAGE_SIZE so
     * it holds for a build that lowered it, not only for the default. */
    check(kin_lfs_cache_size_for(DEV_PAGE_BYTES) ==
              ((DEV_PAGE_BYTES <= (uint32_t)KIN_LFS_MAX_PAGE_SIZE) ? DEV_PAGE_BYTES : 0u),
          "cache_size derives as the page: 256 B page -> 256 B cache");
    check(kin_lfs_cache_size_for(4096u) ==
              ((4096u <= (uint32_t)KIN_LFS_MAX_PAGE_SIZE) ? 4096u : 0u),
          "cache_size derives as the page: 4 KiB page -> 4 KiB cache when the "
          "build serves it, 0 when it does not");
    check(kin_lfs_cache_size_for((uint32_t)KIN_LFS_MAX_PAGE_SIZE) ==
              (uint32_t)KIN_LFS_MAX_PAGE_SIZE,
          "the largest servable page derives a cache exactly its own size");
    check(kin_lfs_cache_size_for((uint32_t)KIN_LFS_MAX_PAGE_SIZE * 2u) == 0u,
          "a page bigger than the statics has no cache: refused, not clamped");
    check(kin_lfs_cache_size_for(0u) == 0u, "a zero page has no cache");

    /* A capacity that is not a whole number of blocks. */
    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    d.geom.capacity = DEV_BYTES - 1u;
    io = ram_io(&d);
    check_status(kin_lfs_mount(&fs, io), KIN_LFS_ERR_GEOMETRY, "mount refuses a partial block");

    /* Too few blocks for two metadata pairs and a file. */
    ram_init(&d, mem, 3u * DEV_BLOCK_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    io = ram_io(&d);
    check_status(kin_lfs_mount(&fs, io), KIN_LFS_ERR_GEOMETRY, "mount refuses a 3-block device");

    /* A page that does not divide the block. */
    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    d.geom.page_size = 300u;
    io = ram_io(&d);
    check_status(kin_lfs_mount(&fs, io), KIN_LFS_ERR_GEOMETRY,
                 "mount refuses a page that does not divide the block");

    /* An erase unit inconsistent with the block. */
    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    d.geom.erase_size = 300u;
    io = ram_io(&d);
    check_status(kin_lfs_mount(&fs, io), KIN_LFS_ERR_GEOMETRY,
                 "mount refuses an inconsistent erase unit");

    /* A page larger than the static caches: the derived cache would be smaller
     * than one page, which littlefs cannot be driven with. This is a refusal, not
     * a clamp to the page this build can afford — and it is the check that used
     * to fire for a perfectly good 4 KiB-page NAND part, which is why
     * test_storage_nand_geometry.c exists. */
    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    d.geom.page_size = (uint32_t)KIN_LFS_MAX_PAGE_SIZE * 2u;
    d.geom.block_size = d.geom.page_size * 4u;
    d.geom.erase_size = d.geom.block_size;
    d.geom.capacity = d.geom.block_size * 8u;
    io = ram_io(&d);
    check_status(kin_lfs_mount(&fs, io), KIN_LFS_ERR_GEOMETRY,
                 "mount refuses a page larger than the static cache (the cache "
                 "would be smaller than a page)");

    /* Missing callbacks. */
    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    io = ram_io(&d);
    io.write = NULL;
    check_status(kin_lfs_mount(&fs, io), KIN_LFS_ERR_ARG, "mount refuses a vtable with no write");

    check_status(kin_lfs_mount(NULL, ram_io(&d)), KIN_LFS_ERR_ARG, "mount refuses a NULL instance");
    free(mem);
}

static void check_empty_filesystem(uint8_t *mem) {
    ram_disk_t d;
    kin_lfs_t fs;
    uint32_t n = 12345u;
    uint32_t bytes = 0;
    uint8_t byte = 0;
    int rc;

    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    memset(&fs, 0, sizeof(fs));
    check(kin_lfs_mounted(&fs) == 0, "a zeroed instance is not mounted");
    check_status(kin_lfs_catalog_size(&fs, &n), KIN_LFS_ERR_ARG,
                 "catalog_size on an unmounted instance is refused");
    check_status(kin_lfs_log_count(&fs, &n), KIN_LFS_ERR_ARG,
                 "log_count on an unmounted instance is refused");

    check_status(kin_lfs_format(&fs, ram_io(&d)), KIN_LFS_OK, "format");
    check(kin_lfs_mounted(&fs) == 1, "format leaves the filesystem mounted");
    check(fs.mount_count == 1u, "format counts as the first mount");

    check_status(kin_lfs_catalog_size(&fs, &n), KIN_LFS_ERR_NOENT,
                 "no catalog before it is written");
    check_status(kin_lfs_log_count(&fs, &n), KIN_LFS_OK, "log count on a fresh fs");
    check(n == 0u, "a fresh fs has zero log records");
    check_status(kin_lfs_log_bytes(&fs, &bytes), KIN_LFS_ERR_NOENT,
                 "no log file before the first append");
    check_status(kin_lfs_log_read(&fs, 0u, &byte, 1u, &n), KIN_LFS_ERR_RANGE,
                 "record 0 of an empty log is out of range");

    /* The busy refusal: one set of static caches, one mount. */
    {
        kin_lfs_t other;
        memset(&other, 0, sizeof(other));
        check_status(kin_lfs_mount(&other, ram_io(&d)), KIN_LFS_ERR_BUSY,
                     "a second instance cannot mount over the shared caches");
    }

    /* The no-heap property, proven rather than assumed.
     *
     * The contract for this stage says "never lfs_file_open". Under LFS_NO_MALLOC
     * it does not exist at all — lfs.h hides the declaration and lfs.c compiles
     * the definition out — so the honest check is the mechanism behind it: a
     * file opened without a caller-supplied buffer reaches lfs_malloc(), which
     * returns NULL in this configuration (lfs_util.h), and the open fails with
     * LFS_ERR_NOMEM instead of quietly taking bytes from the heap. `nm` on the
     * built library shows no lfs_file_open symbol; docs/STORAGE.md §4 records
     * that transcript. */
    {
        lfs_file_t file;
        struct lfs_file_config no_buffer;
        memset(&no_buffer, 0, sizeof(no_buffer));
        no_buffer.buffer = NULL;
        rc = lfs_file_opencfg(&fs.lfs, &file, "/nocache.bin", LFS_O_WRONLY | LFS_O_CREAT,
                              &no_buffer);
        check(rc == LFS_ERR_NOMEM, "a file with no caller buffer fails with LFS_ERR_NOMEM under "
                                   "LFS_NO_MALLOC");
        check_status(kin_lfs_status_from_lfs(rc), KIN_LFS_ERR_NOMEM,
                     "LFS_ERR_NOMEM maps to KIN_LFS_ERR_NOMEM");
    }

    /* The configured caches are the statics, not heap. */
    check(fs.cfg.read_buffer != NULL, "cfg.read_buffer is supplied");
    check(fs.cfg.prog_buffer != NULL, "cfg.prog_buffer is supplied");
    check(fs.cfg.lookahead_buffer != NULL, "cfg.lookahead_buffer is supplied");
    check(fs.cfg.cache_size == kin_lfs_cache_size_for(DEV_PAGE_BYTES),
          "cfg.cache_size is the derived cache, not a fixed constant");
    check(fs.cfg.cache_size == DEV_PAGE_BYTES, "cfg.cache_size is one device page");
    check(fs.cfg.lookahead_size == KIN_LFS_LOOKAHEAD_SIZE,
          "cfg.lookahead_size is the static lookahead");
    check(fs.cfg.read_size == DEV_PAGE_BYTES, "cfg.read_size comes from the geometry");
    check(fs.cfg.prog_size == DEV_PAGE_BYTES, "cfg.prog_size comes from the geometry");
    check(fs.cfg.block_size == DEV_BLOCK_BYTES, "cfg.block_size comes from the geometry");
    check(fs.cfg.block_count == DEV_BLOCKS, "cfg.block_count comes from the geometry");
    check(fs.cfg.sync != NULL, "cfg.sync is installed: littlefs calls it unconditionally");
    check(fs.cfg.sync(&fs.cfg) == 0, "the sync hook is a no-op on a durable vtable");

    /* A remount of an empty, formatted device. */
    kin_lfs_unmount(&fs);
    check(kin_lfs_mounted(&fs) == 0, "unmount clears the mounted flag");
    check_status(kin_lfs_mount(&fs, ram_io(&d)), KIN_LFS_OK, "remount of a fresh fs");
    check(fs.mount_count == 2u, "remount counts");
    kin_lfs_unmount(&fs);
}

static void check_catalog(uint8_t *mem) {
    ram_disk_t d;
    kin_lfs_t fs;
    uint8_t *image;
    uint8_t *back;
    uint32_t len = 8192u;
    uint32_t got = 0;
    uint32_t wrote_before;
    uint32_t wrote_catalog;
    double t0;
    double t1;
    int rc;

    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    memset(&fs, 0, sizeof(fs));
    check_status(kin_lfs_format(&fs, ram_io(&d)), KIN_LFS_OK, "format before catalog");

    image = (uint8_t *)malloc(len);
    back = (uint8_t *)malloc(len);
    check(image != NULL && back != NULL, "catalog buffers");

    /* A small catalog: 8 KiB, the shape of a seeded pack's record section rather
     * than its art (docs/CATALOG.md §1 shows the 1.1 MB image is mostly covers). */
    fill_pattern(image, len, 0x11u);

    wrote_before = d.bytes_programmed;
    t0 = now_us();
    check_status(kin_lfs_catalog_write(&fs, image, len), KIN_LFS_OK, "catalog written once");
    t1 = now_us();
    wrote_catalog = d.bytes_programmed - wrote_before;
    printf("storage_lfs: catalog %u B wrote %u B to the device, %.1f us\n", len, wrote_catalog,
           t1 - t0);

    check_status(kin_lfs_catalog_size(&fs, &got), KIN_LFS_OK, "catalog size");
    check(got == len, "catalog size matches what was written");

    /* Read it back in three uneven pieces, so the offset arithmetic is checked
     * at a block boundary and mid-block rather than only at zero. */
    memset(back, 0, len);
    check_status(kin_lfs_catalog_read(&fs, 0u, back, 3000u), KIN_LFS_OK, "catalog read 0..3000");
    check_status(kin_lfs_catalog_read(&fs, 3000u, back + 3000u, 1096u), KIN_LFS_OK,
                 "catalog read 3000..4096 (block boundary)");
    check_status(kin_lfs_catalog_read(&fs, 4096u, back + 4096u, len - 4096u), KIN_LFS_OK,
                 "catalog read 4096..end");
    check(memcmp(back, image, len) == 0, "catalog reads back byte-identical");

    /* Read-only: a second write is refused, and the refusal names the reason. */
    check_status(kin_lfs_catalog_write(&fs, image, len), KIN_LFS_ERR_READONLY,
                 "a second catalog write is refused");

    /* Reads are bounded by the stored size. */
    check_status(kin_lfs_catalog_read(&fs, len, back, 1u), KIN_LFS_ERR_RANGE,
                 "a read past the catalog end is out of range");
    check_status(kin_lfs_catalog_read(&fs, len - 1u, back, 2u), KIN_LFS_ERR_RANGE,
                 "a read straddling the catalog end is out of range");
    check_status(kin_lfs_catalog_read(&fs, 0u, NULL, 1u), KIN_LFS_ERR_ARG,
                 "a NULL read buffer is refused");

    /* Remount: the read-only rule and the bytes are properties of the device. */
    kin_lfs_unmount(&fs);
    check_status(kin_lfs_mount(&fs, ram_io(&d)), KIN_LFS_OK, "remount with a catalog");
    check_status(kin_lfs_catalog_write(&fs, image, len), KIN_LFS_ERR_READONLY,
                 "the read-only rule survives a remount");
    memset(back, 0, len);
    check_status(kin_lfs_catalog_read(&fs, 0u, back, len), KIN_LFS_OK,
                 "catalog reads back after a remount");
    check(memcmp(back, image, len) == 0, "catalog is byte-identical after a remount");

    /* A host reference for mount cost. This is a RAM fake on a workstation, not
     * eMMC: it measures littlefs' own mount work, nothing about the media. */
    {
        double best = 1e9;
        double total = 0.0;
        int i;
        for (i = 0; i < 20; i++) {
            double t;
            kin_lfs_unmount(&fs);
            t = now_us();
            rc = kin_lfs_mount(&fs, ram_io(&d));
            t = now_us() - t;
            check_status(rc, KIN_LFS_OK, "timed remount");
            total += t;
            if (t < best) {
                best = t;
            }
        }
        printf("storage_lfs: mount of a 256 KiB image on the RAM fake: best %.1f us, "
               "mean %.1f us (20 mounts, host)\n",
               best, total / 20.0);
    }

    free(image);
    free(back);
    kin_lfs_unmount(&fs);
}

static void check_log(uint8_t *mem) {
    ram_disk_t d;
    kin_lfs_t fs;
    uint8_t payload[KIN_LFS_LOG_MAX_PAYLOAD + 1u];
    uint8_t back[KIN_LFS_LOG_MAX_PAYLOAD];
    static const uint32_t lens[] = {0u, 1u, 8u, 61u, KIN_LFS_LOG_MAX_PAYLOAD};
    uint32_t count = 99u;
    uint32_t bytes = 0;
    uint32_t got = 0;
    uint32_t i;
    uint32_t before;

    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    memset(&fs, 0, sizeof(fs));
    check_status(kin_lfs_format(&fs, ram_io(&d)), KIN_LFS_OK, "format before log");

    for (i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        fill_pattern(payload, lens[i], 0x40u + i);
        check_status(kin_lfs_log_append(&fs, payload, lens[i]), KIN_LFS_OK, "append a record");
    }
    check_status(kin_lfs_log_count(&fs, &count), KIN_LFS_OK, "log count");
    check(count == (uint32_t)(sizeof(lens) / sizeof(lens[0])), "every appended record is counted");
    check_status(kin_lfs_log_bytes(&fs, &bytes), KIN_LFS_OK, "log physical size");
    check(bytes > count * KIN_LFS_LOG_HEADER_SIZE, "the log is framed, not bare payload");

    /* Every record reads back byte-identical, in order. */
    for (i = 0; i < count; i++) {
        fill_pattern(payload, lens[i], 0x40u + i);
        memset(back, 0, sizeof(back));
        check_status(kin_lfs_log_read(&fs, i, back, sizeof(back), &got), KIN_LFS_OK,
                     "read back a record");
        check(got == lens[i], "record length round-trips");
        check(got == 0u || memcmp(back, payload, got) == 0, "record payload round-trips");
    }

    /* A record is absent, not half-valid, once the index passes the count. */
    check_status(kin_lfs_log_read(&fs, count, back, sizeof(back), &got), KIN_LFS_ERR_RANGE,
                 "a record past the count is out of range");
    check_status(kin_lfs_log_read(&fs, count + 100u, back, sizeof(back), &got), KIN_LFS_ERR_RANGE,
                 "a far index is out of range");

    /* A caller buffer that is one byte short is told the size and given no
     * bytes: the last record is a 248-byte payload. */
    memset(back, 0xAA, sizeof(back));
    check_status(kin_lfs_log_read(&fs, count - 1u, back, KIN_LFS_LOG_MAX_PAYLOAD - 1u, &got),
                 KIN_LFS_ERR_SMALL, "a short buffer is refused");
    check(got == KIN_LFS_LOG_MAX_PAYLOAD, "the refusal reports the needed length");
    check(back[0] == 0xAAu, "a refused read writes not one byte");

    /* Oversized payloads are refused before the device sees them. */
    check_status(kin_lfs_log_append(&fs, payload, KIN_LFS_LOG_MAX_PAYLOAD + 1u), KIN_LFS_ERR_ARG,
                 "an oversized record is refused");

    /* An append writes exactly one framed record's worth of new bytes. */
    before = d.bytes_programmed;
    fill_pattern(payload, 40u, 0x77u);
    check_status(kin_lfs_log_append(&fs, payload, 40u), KIN_LFS_OK,
                 "append after the count was measured");
    check(d.bytes_programmed > before, "an append programs bytes");
    check_status(kin_lfs_log_count(&fs, &count), KIN_LFS_OK, "count after append");
    check(count == 6u, "the log grew by one record");

    /* Remount: an append-only log is append-only across a power cycle. */
    kin_lfs_unmount(&fs);
    check_status(kin_lfs_mount(&fs, ram_io(&d)), KIN_LFS_OK, "remount with a log");
    check_status(kin_lfs_log_count(&fs, &count), KIN_LFS_OK, "count after remount");
    check(count == 6u, "every record survives a remount");
    fill_pattern(payload, 40u, 0x77u);
    check_status(kin_lfs_log_read(&fs, 5u, back, sizeof(back), &got), KIN_LFS_OK,
                 "the last record reads back after a remount");
    check(got == 40u && memcmp(back, payload, 40u) == 0,
          "the last record is byte-identical after a remount");

    kin_lfs_unmount(&fs);
}

/* A frame that fails its check is absent, not half-valid. Written through the
 * littlefs handle the header exposes, because this module has no "corrupt the
 * log" entry point — and it should not have one. */
static void check_torn_frames(uint8_t *mem) {
    ram_disk_t d;
    kin_lfs_t fs;
    struct lfs_file_config fcfg;
    lfs_file_t file;
    uint8_t good[8];
    uint8_t header[KIN_LFS_LOG_HEADER_SIZE];
    uint8_t payload[60];
    uint32_t count = 99u;
    uint32_t got = 0;
    uint8_t back[64];

    ram_init(&d, mem, DEV_BYTES, DEV_BLOCK_BYTES, DEV_PAGE_BYTES, DEV_ERASE_BYTES);
    memset(&fs, 0, sizeof(fs));
    check_status(kin_lfs_format(&fs, ram_io(&d)), KIN_LFS_OK, "format before frames");

    /* Two records this module would have written... */
    fill_pattern(good, sizeof(good), 0x02u);
    check_status(kin_lfs_log_append(&fs, good, sizeof(good)), KIN_LFS_OK, "first good record");
    check_status(kin_lfs_log_append(&fs, good, sizeof(good)), KIN_LFS_OK, "second good record");

    /* ...and a third whose CRC does not match its payload, written directly. */
    fill_pattern(payload, sizeof(payload), 0x33u);
    header[0] = (uint8_t)(KIN_LFS_LOG_MAGIC & 0xFFu);
    header[1] = (uint8_t)(KIN_LFS_LOG_MAGIC >> 8);
    header[2] = (uint8_t)(sizeof(payload) & 0xFFu);
    header[3] = (uint8_t)(sizeof(payload) >> 8);
    header[4] = 0xDEu; /* wrong CRC on purpose */
    header[5] = 0xADu;
    header[6] = 0xBEu;
    header[7] = 0xEFu;

    fcfg.buffer = malloc(fs.cfg.cache_size);
    fcfg.attrs = NULL;
    fcfg.attr_count = 0;
    check(fcfg.buffer != NULL, "file buffer for the direct write");
    check(lfs_file_opencfg(&fs.lfs, &file, KIN_LFS_LOG_PATH, LFS_O_WRONLY | LFS_O_APPEND, &fcfg) ==
              0,
          "open the log directly to append a bad frame");
    check(lfs_file_write(&fs.lfs, &file, header, sizeof(header)) == (lfs_ssize_t)sizeof(header),
          "write the bad header");
    check(lfs_file_write(&fs.lfs, &file, payload, sizeof(payload)) == (lfs_ssize_t)sizeof(payload),
          "write the bad payload");
    check(lfs_file_close(&fs.lfs, &file) == 0, "close the log");
    free(fcfg.buffer);

    check_status(kin_lfs_log_count(&fs, &count), KIN_LFS_OK, "count with a bad frame");
    check(count == 2u, "a frame that fails its CRC is not counted");
    check_status(kin_lfs_log_read(&fs, 2u, back, sizeof(back), &got), KIN_LFS_ERR_TORN,
                 "a frame that fails its CRC is reported torn");
    check_status(kin_lfs_log_read(&fs, 3u, back, sizeof(back), &got), KIN_LFS_ERR_TORN,
                 "nothing behind a bad frame is exposed");

    /* A truncated frame — header present, body short — is absent too. */
    kin_lfs_unmount(&fs);
    check_status(kin_lfs_format(&fs, ram_io(&d)), KIN_LFS_OK, "reformat for truncation");
    /* A file's cache is cache_size bytes, which is the device's page now, not a
     * constant: the buffer has to be sized from the mounted config or littlefs
     * would write past it. */
    fcfg.buffer = malloc(fs.cfg.cache_size);
    check(fcfg.buffer != NULL, "file buffer for the truncated write");
    check(lfs_file_opencfg(&fs.lfs, &file, KIN_LFS_LOG_PATH, LFS_O_WRONLY | LFS_O_CREAT, &fcfg) ==
              0,
          "create the log directly");
    fill_pattern(payload, sizeof(payload), 0x44u);
    header[0] = (uint8_t)(KIN_LFS_LOG_MAGIC & 0xFFu);
    header[1] = (uint8_t)(KIN_LFS_LOG_MAGIC >> 8);
    header[2] = (uint8_t)(sizeof(payload) & 0xFFu); /* claims 60 bytes */
    header[3] = (uint8_t)(sizeof(payload) >> 8);
    header[4] = 0u;
    header[5] = 0u;
    header[6] = 0u;
    header[7] = 0u;
    check(lfs_file_write(&fs.lfs, &file, header, sizeof(header)) == (lfs_ssize_t)sizeof(header),
          "write a header that promises more than the file holds");
    check(lfs_file_write(&fs.lfs, &file, payload, 10u) == (lfs_ssize_t)10, "write a short body");
    check(lfs_file_close(&fs.lfs, &file) == 0, "close the truncated log");
    free(fcfg.buffer);

    check_status(kin_lfs_log_count(&fs, &count), KIN_LFS_OK, "count with a short frame");
    check(count == 0u, "a frame shorter than its own header claims is not counted");
    check_status(kin_lfs_log_read(&fs, 0u, back, sizeof(back), &got), KIN_LFS_ERR_TORN,
                 "a short frame is reported torn");

    kin_lfs_unmount(&fs);
}

int main(void) {
    uint8_t *mem = (uint8_t *)malloc(DEV_BYTES);
    if (mem == NULL) {
        printf("storage_lfs: FAIL device allocation\n");
        return 1;
    }

    printf("storage_lfs: littlefs v%u.%u (on-disk %u.%u), LFS_NO_MALLOC\n",
           (unsigned)LFS_VERSION_MAJOR, (unsigned)LFS_VERSION_MINOR,
           (unsigned)LFS_DISK_VERSION_MAJOR, (unsigned)LFS_DISK_VERSION_MINOR);
    printf("storage_lfs: static buffers %u B + sizeof(kin_lfs_t) %u B = %u B\n",
           (unsigned)kin_lfs_buffer_bytes(), (unsigned)sizeof(kin_lfs_t),
           (unsigned)(kin_lfs_buffer_bytes() + (uint32_t)sizeof(kin_lfs_t)));
    printf("storage_lfs: geometry %u B / %u-byte blocks / %u-byte pages / "
           "%u-byte erase\n",
           (unsigned)DEV_BYTES, (unsigned)DEV_BLOCK_BYTES, (unsigned)DEV_PAGE_BYTES,
           (unsigned)DEV_ERASE_BYTES);

    check_geometry_refusals();
    check_empty_filesystem(mem);
    check_catalog(mem);
    check_log(mem);
    check_torn_frames(mem);

    free(mem);
    printf("storage_lfs: %d checks, %d failures\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
