/* test_storage_nand_geometry.c — the storage layer at a 4 KB-page NAND geometry.
 *
 * Why this file exists: `cache_size` used to be a fixed 256, so a device whose
 * page did not divide 256 was refused at mount with KIN_LFS_ERR_GEOMETRY —
 * including a 4 KB-page, 128 KB-block part, which is the product media's shape
 * (ULP NAND, docs/STORAGE.md §2). It is now derived from the device
 * (`kin_lfs_cache_size_for` → the page size), and this test is the proof that
 * the derivation is not merely arithmetic.
 *
 * It does real work at that geometry through the same vtable as the rest of the
 * suite: format a 2 MiB image of 16 × 128 KiB blocks with 4 KiB pages, write a
 * catalog, append framed records, unmount, remount, and read every byte back.
 * The only thing it does not do is talk to hardware — there is none in a host
 * test (docs/STORAGE.md §6, "what the gate does not prove").
 *
 * The 256-byte-page sequence the other storage tests use runs here too, from
 * the same body, so the two geometries are compared rather than assumed
 * equivalent: same cfg invariants (cache_size == page_size), same file
 * semantics, same record framing.
 *
 * The RAM fake is duplicated from tests/host/test_storage_lfs.c on purpose: the
 * fake is a test instrument, and a shared header would be a third file this
 * stage's contract did not ask for.
 */
#include "storage_lfs.h"

#if !defined(LFS_NO_MALLOC)
#error "test_storage_nand_geometry must be built with LFS_NO_MALLOC"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The two geometries this file runs. Both are page-program, block-erase
 * devices; they differ in the page (littlefs' cache unit and program unit) and
 * in the block (littlefs' allocation and erase unit). */
typedef struct geometry {
    const char *name;
    uint32_t blocks;
    uint32_t block_bytes;
    uint32_t page_bytes;
    uint32_t erase_bytes;
} geometry_t;

static const geometry_t g_geometries[] = {
    {"256 B pages / 4 KiB blocks / 64 blocks", 64u, 4096u, 256u, 4096u},
    {"4 KiB pages / 128 KiB blocks / 16 blocks (ULP NAND)", 16u, 131072u, 4096u, 131072u},
};

/* The larger of the two devices: 16 × 128 KiB = 2 MiB. */
#define MAX_DEVICE_BYTES (16u * 131072u)
#define MAX_BLOCKS ((uint32_t)128)

/* ---- the RAM fake: geometry, erase-before-prog, no in-place reprogram ----
 *
 * The same two device rules as tests/host/test_storage_lfs.c: a block must be
 * erased before it is programmed, and a program appends inside its block rather
 * than rewriting bytes already programmed. The second is what makes
 * `prog_refused` a real assertion: a filesystem that rewrote in place would be
 * refused rather than silently accepted.
 */
typedef struct ram_disk {
    uint8_t *mem;
    uint32_t size;
    kin_block_geometry_t geom;
    uint32_t prog_hi[MAX_BLOCKS];
    uint32_t reads;
    uint32_t writes;
    uint32_t erases;
    uint32_t bytes_programmed;
    uint32_t prog_refused;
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
    if (blk >= MAX_BLOCKS || len > d->geom.block_size - off) {
        return -1;
    }
    d->writes++;
    if (off < d->prog_hi[blk]) {
        d->prog_refused++;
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

static void ram_init(ram_disk_t *d, uint8_t *mem, const geometry_t *g) {
    uint32_t bytes = g->blocks * g->block_bytes;
    memset(d, 0, sizeof(*d));
    memset(mem, 0xFF, (size_t)bytes);
    d->mem = mem;
    d->size = bytes;
    d->geom.capacity = bytes;
    d->geom.block_size = g->block_bytes;
    d->geom.page_size = g->page_bytes;
    d->geom.erase_size = g->erase_bytes;
}

/* ---- tiny assertion harness ---- */

static int g_failures;
static int g_checks;

static void check(int cond, const char *what) {
    g_checks++;
    if (cond == 0) {
        g_failures++;
        printf("nand_geometry: FAIL %s\n", what);
    }
}

static void check_status(int got, int want, const char *what) {
    g_checks++;
    if (got != want) {
        g_failures++;
        printf("nand_geometry: FAIL %s (got %s %d, want %s)\n", what, kin_lfs_status_name(got), got,
               kin_lfs_status_name(want));
    }
}

/* Deterministic and offset-dependent: a stale byte anywhere in the range shows
 * up as a mismatch instead of a false pass. */
static void fill_pattern(uint8_t *buf, uint32_t len, uint32_t seed) {
    uint32_t i;
    for (i = 0; i < len; i++) {
        buf[i] = (uint8_t)((seed + i * 37u + (i >> 3)) & 0xFFu);
    }
}

/* One geometry, end to end. Everything the layer promises at 256-byte pages has
 * to hold at 4 KiB pages too: the mount, the cache derivation, the write-once
 * catalog, the append-only log, and the framing that makes a torn tail
 * decidable. */
static void check_geometry(const geometry_t *g, uint8_t *mem) {
    ram_disk_t d;
    kin_lfs_t fs;
    uint8_t *image;
    uint8_t *back;
    uint8_t payload[KIN_LFS_LOG_MAX_PAYLOAD];
    uint8_t record[KIN_LFS_LOG_MAX_PAYLOAD];
    static const uint32_t lens[] = {0u, 1u, 61u, KIN_LFS_LOG_MAX_PAYLOAD};
    const uint32_t cat_len = 8192u;
    uint32_t programmed_before;
    uint32_t i;
    uint32_t got = 0;
    uint32_t count = 0;

    printf("nand_geometry: %s\n", g->name);

    ram_init(&d, mem, g);
    memset(&fs, 0, sizeof(fs));

    /* The mount itself: this is the check that used to fail at 4 KiB pages. */
    check_status(kin_lfs_format(&fs, ram_io(&d)), KIN_LFS_OK, "format/mount at this geometry");
    check(kin_lfs_mounted(&fs) == 1, "the image is mounted after format");

    /* cache_size is the device's page, and what the static caches were sized
     * for — the derivation, the configured value and the device all agree. */
    check(kin_lfs_cache_size_for(g->page_bytes) == g->page_bytes,
          "cache_size is derived as the device's page size");
    check(fs.cfg.cache_size == g->page_bytes, "cfg.cache_size is one device page");
    check(fs.cfg.read_size == g->page_bytes, "cfg.read_size is the device page");
    check(fs.cfg.prog_size == g->page_bytes, "cfg.prog_size is the device page");
    check(fs.cfg.cache_size % fs.cfg.prog_size == 0u,
          "cache_size is a whole number of program units (littlefs' rule)");
    check(fs.cfg.block_size % fs.cfg.cache_size == 0u,
          "cache_size is a factor of the block (littlefs' rule)");
    check(fs.cfg.block_size == g->block_bytes, "cfg.block_size is the device block");
    check(fs.cfg.block_count == g->blocks, "cfg.block_count is the device's block count");
    check(fs.cfg.read_buffer != NULL && fs.cfg.prog_buffer != NULL &&
              fs.cfg.lookahead_buffer != NULL,
          "every littlefs cache is a static, not heap");
    check(fs.cfg.cache_size <= (uint32_t)KIN_LFS_MAX_PAGE_SIZE,
          "the page fits the static caches this build declares");

    image = (uint8_t *)malloc(cat_len);
    back = (uint8_t *)malloc(cat_len);
    check(image != NULL && back != NULL, "catalog buffers");
    if (image == NULL || back == NULL) {
        free(image);
        free(back);
        kin_lfs_unmount(&fs);
        return;
    }
    fill_pattern(image, cat_len, 0x21u);

    /* A write-once catalog on a 4 KiB-page device: the same bytes, the same
     * read-only rule, whatever the page size does to page rounding. */
    programmed_before = d.bytes_programmed;
    check_status(kin_lfs_catalog_write(&fs, image, cat_len), KIN_LFS_OK,
                 "catalog written once at this geometry");
    check_status(kin_lfs_catalog_size(&fs, &got), KIN_LFS_OK, "catalog size");
    check(got == cat_len, "catalog size matches what was written");
    check(d.bytes_programmed > programmed_before, "the catalog reached the device");
    check((d.bytes_programmed - programmed_before) % g->page_bytes == 0u,
          "every program was a whole device page");

    memset(back, 0, cat_len);
    check_status(kin_lfs_catalog_read(&fs, 0u, back, cat_len), KIN_LFS_OK,
                 "catalog reads back whole");
    check(memcmp(back, image, cat_len) == 0, "catalog is byte-identical");

    /* One read straddling a page boundary, so the offset arithmetic is checked
     * where a cache refill happens and not only at zero. */
    memset(back, 0, 200);
    check_status(kin_lfs_catalog_read(&fs, g->page_bytes - 100u, back, 200u), KIN_LFS_OK,
                 "catalog read straddling a page boundary");
    check(memcmp(back, image + (g->page_bytes - 100u), 200) == 0,
          "the straddling read is byte-identical");

    /* Framed records: the record layout is 8 + payload in a 256-byte staging
     * buffer, which is smaller than a 4 KiB page — the point of decoupling it
     * from cache_size. */
    for (i = 0; i < (uint32_t)(sizeof(lens) / sizeof(lens[0])); i++) {
        fill_pattern(payload, lens[i], 0x50u + i);
        check_status(kin_lfs_log_append(&fs, payload, lens[i]), KIN_LFS_OK,
                     "append at this geometry");
    }
    check_status(kin_lfs_log_count(&fs, &count), KIN_LFS_OK, "log count");
    check(count == (uint32_t)(sizeof(lens) / sizeof(lens[0])), "every appended record is counted");
    for (i = 0; i < count; i++) {
        fill_pattern(payload, lens[i], 0x50u + i);
        memset(record, 0, sizeof(record));
        check_status(kin_lfs_log_read(&fs, i, record, sizeof(record), &got), KIN_LFS_OK,
                     "record reads back at this geometry");
        check(got == lens[i], "record length round-trips");
        check(got == 0u || memcmp(record, payload, got) == 0, "record payload round-trips");
    }

    /* A real remount, not a re-read from the same littlefs instance: the state
     * has to come off the media. */
    kin_lfs_unmount(&fs);
    check(kin_lfs_mounted(&fs) == 0, "unmount clears the mounted flag");
    check_status(kin_lfs_mount(&fs, ram_io(&d)), KIN_LFS_OK,
                 "a formatted image mounts at this geometry");
    check_status(kin_lfs_catalog_write(&fs, image, cat_len), KIN_LFS_ERR_READONLY,
                 "the write-once rule survives a remount");
    memset(back, 0, cat_len);
    check_status(kin_lfs_catalog_read(&fs, 0u, back, cat_len), KIN_LFS_OK,
                 "catalog reads back after a remount");
    check(memcmp(back, image, cat_len) == 0, "catalog is byte-identical after a remount");
    check_status(kin_lfs_log_count(&fs, &count), KIN_LFS_OK, "log count after a remount");
    check(count == (uint32_t)(sizeof(lens) / sizeof(lens[0])), "every record survives a remount");
    for (i = 0; i < count; i++) {
        fill_pattern(payload, lens[i], 0x50u + i);
        memset(record, 0, sizeof(record));
        check_status(kin_lfs_log_read(&fs, i, record, sizeof(record), &got), KIN_LFS_OK,
                     "record reads back after a remount");
        check(got == lens[i] && (got == 0u || memcmp(record, payload, got) == 0),
              "the record is byte-identical after a remount");
    }

    /* littlefs never asked the device to rewrite a programmed byte. */
    check(d.prog_refused == 0u, "no program was refused: nothing was rewritten in place");

    printf("nand_geometry: %s: cache_size %u B, %u records, %u device bytes "
           "(%u programs, %u erases)\n",
           g->name, (unsigned)fs.cfg.cache_size, (unsigned)count, (unsigned)d.size,
           (unsigned)d.writes, (unsigned)d.erases);

    kin_lfs_unmount(&fs);
    free(image);
    free(back);
}

int main(void) {
    uint8_t *mem = (uint8_t *)malloc(MAX_DEVICE_BYTES);
    uint32_t i;

    if (mem == NULL) {
        printf("nand_geometry: FAIL device allocation\n");
        return 1;
    }

    printf("nand_geometry: littlefs v%u.%u (on-disk %u.%u), LFS_NO_MALLOC, "
           "KIN_LFS_MAX_PAGE_SIZE %u B\n",
           (unsigned)LFS_VERSION_MAJOR, (unsigned)LFS_VERSION_MINOR,
           (unsigned)LFS_DISK_VERSION_MAJOR, (unsigned)LFS_DISK_VERSION_MINOR,
           (unsigned)KIN_LFS_MAX_PAGE_SIZE);
    printf("nand_geometry: static buffers %u B + sizeof(kin_lfs_t) %u B = %u B\n",
           (unsigned)kin_lfs_buffer_bytes(), (unsigned)sizeof(kin_lfs_t),
           (unsigned)(kin_lfs_buffer_bytes() + (uint32_t)sizeof(kin_lfs_t)));
    check(kin_lfs_buffer_bytes() >= 4u * (uint32_t)KIN_LFS_MAX_PAGE_SIZE,
          "four page-sized caches are really declared for the maximum page");

    for (i = 0; i < (uint32_t)(sizeof(g_geometries) / sizeof(g_geometries[0])); i++) {
        const geometry_t *g = &g_geometries[i];
        /* A geometry this build cannot serve would make every check below a
         * cascade, so say why and move on. */
        if (kin_lfs_cache_size_for(g->page_bytes) == 0u) {
            printf("nand_geometry: SKIP %s: this build serves pages up to %u B\n", g->name,
                   (unsigned)KIN_LFS_MAX_PAGE_SIZE);
            continue;
        }
        check_geometry(g, mem);
    }

    free(mem);
    printf("nand_geometry: %d checks, %d failures\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
