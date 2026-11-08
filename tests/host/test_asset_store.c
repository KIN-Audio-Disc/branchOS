/* test_asset_store.c — host test for src/asset_store.c.
 *
 * The question: given the ten-asset world the pack describes, does a 32-bit id
 * resolve to the bytes that were provisioned, and does every way of not having
 * them produce a NAMED refusal rather than a short read or a silent zero?
 *
 * Method. A RAM fake bound through `kin_blockdev_io_t` (256 B pages, 4 KiB
 * blocks — the same shape `test_storage_lfs.c` uses) is formatted with the
 * shipped storage layer, then provisioned the way `tools/kin_provision.py`
 * provisions a card: `/audio.index` in the pinned format, and each asset at
 * `audio/<sha256>.mp3`. Nothing here is a pica pack and nothing here is real
 * audio: this layer is format-agnostic and stores bytes, and producing a pack is
 * pica's job (docs/CATALOG.md §1). The fixture digests are the sha256 of the
 * strings "asset-a" and "asset-b", so the ids in the test are honestly derived
 * by the rule under test rather than chosen.
 *
 * The first check is a GOLDEN: a 96-byte `/audio.index` written out byte for
 * byte from a literal below (two entries, crc 0x173FDF68), proving that this
 * reading of the format and `tools/kin_provision.py`'s writing of it agree on
 * the wire. If either side moves a field, this test fails before any of the
 * refusal checks can pass for the wrong reason.
 *
 * Every refusal in src/asset_store.h has a check here that names it, and the
 * two the contract calls out by name — id 0, absent file, wrong size — are
 * checked against a real image, not against a mock.
 */
#include "asset_store.h"

#if !defined(LFS_NO_MALLOC)
#error "test_asset_store must be built with LFS_NO_MALLOC"
#endif

#include <stdio.h>
#include <string.h>

/* Geometry: 256 KiB of 4 KiB blocks with 256-byte pages; erase is the block, as
 * on a block-erase device (docs/STORAGE.md §3). cache_size = the page = 256 B,
 * which is also the store's buffer size. */
#define DEV_BLOCKS ((uint32_t)64)
#define DEV_BLOCK_BYTES ((uint32_t)4096)
#define DEV_PAGE_BYTES ((uint32_t)256)
#define DEV_ERASE_BYTES ((uint32_t)4096)
#define DEV_BYTES (DEV_BLOCKS * DEV_BLOCK_BYTES)
#define MAX_BLOCKS ((uint32_t)64)

/* The two fixture assets: name -> sha256 -> id -> size. The sizes are what the
 * manifest declares; asset B crosses several pages so the streaming read has to
 * loop, not assume one program-sized read. */
#define ASSET_A_SIZE ((uint32_t)700)
#define ASSET_B_SIZE ((uint32_t)3000)
#define ASSET_A_ID ((uint32_t)1989877866u)
#define ASSET_B_ID ((uint32_t)2068346356u)
#define ASSET_A_PATH                                                                               \
    "audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7"                             \
    "274a63.mp3"
#define ASSET_B_PATH                                                                               \
    "audio/7b4875f447a821ed6920925775a6aa62791a87298e1637fd2ba8f4b9a0"                             \
    "d72637.mp3"

/* The golden manifest: /audio.index exactly as tools/kin_provision.py writes it
 * for those two assets — 16-byte header (magic "KAUD", version 1, entry size 40,
 * count 2, crc32 0x173FDF68) then 40 bytes per entry (id u32 LE, size u32 LE,
 * 32-byte digest). */
static const uint8_t GOLDEN_INDEX[] = {
    0x4B, 0x41, 0x55, 0x44, 0x01, 0x00, 0x28, 0x00, 0x02, 0x00, 0x00, 0x00, 0x68, 0xDF, 0x3F, 0x17,
    0x6A, 0x20, 0x9B, 0x76, 0xBC, 0x02, 0x00, 0x00, 0x76, 0x9B, 0x20, 0x6A, 0x3F, 0x59, 0xEA, 0xE2,
    0xED, 0x74, 0x55, 0xE4, 0xA9, 0x26, 0x91, 0x21, 0xCE, 0x20, 0xF2, 0x65, 0x34, 0xC0, 0x6E, 0x32,
    0xF9, 0xFA, 0x60, 0x85, 0xC7, 0x27, 0x4A, 0x63, 0xF4, 0x75, 0x48, 0x7B, 0xB8, 0x0B, 0x00, 0x00,
    0x7B, 0x48, 0x75, 0xF4, 0x47, 0xA8, 0x21, 0xED, 0x69, 0x20, 0x92, 0x57, 0x75, 0xA6, 0xAA, 0x62,
    0x79, 0x1A, 0x87, 0x29, 0x8E, 0x16, 0x37, 0xFD, 0x2B, 0xA8, 0xF4, 0xB9, 0xA0, 0xD7, 0x26, 0x37,
};

static int g_checks;
static int g_failures;

static void check(int cond, const char *what) {
    g_checks++;
    if (cond == 0) {
        g_failures++;
        printf("asset_store: FAIL %s\n", what);
    }
}

static void check_status(int got, int want, const char *what) {
    g_checks++;
    if (got != want) {
        g_failures++;
        printf("asset_store: FAIL %s (got %s, want %s)\n", what, kin_asset_status_name(got),
               kin_asset_status_name(want));
    }
}

/* ---- the RAM fake ---- */ typedef struct ram_disk {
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
    if (d == NULL || (out == NULL && len != 0u) || addr > d->size || len > d->size - addr) {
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
    if (d == NULL || (in == NULL && len != 0u) || addr > d->size || len > d->size - addr) {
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
        d->prog_refused++; /* littlefs never rewrites inside a programmed block */
        return -1;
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
    if (d == NULL || addr > d->size || len > d->size - addr) {
        return -1;
    }
    if ((addr % d->geom.erase_size) != 0u || (len % d->geom.erase_size) != 0u) {
        return -1;
    }
    for (blk = addr / d->geom.block_size; blk < (addr + len) / d->geom.block_size; blk++) {
        if (blk < MAX_BLOCKS) {
            d->prog_hi[blk] = 0u;
        }
    }
    if (len != 0u) {
        memset(d->mem + addr, 0xFF, (size_t)len);
    }
    d->erases++;
    return 0;
}

static void disk_init(ram_disk_t *d, uint8_t *mem, uint32_t blocks) {
    memset(d, 0, sizeof(*d));
    memset(mem, 0xFF, (size_t)DEV_BYTES);
    memset(d->prog_hi, 0, sizeof(d->prog_hi));
    d->mem = mem;
    d->size = blocks * DEV_BLOCK_BYTES;
    d->geom.capacity = d->size;
    d->geom.erase_size = DEV_ERASE_BYTES;
    d->geom.block_size = DEV_BLOCK_BYTES;
    d->geom.page_size = DEV_PAGE_BYTES;
}

static kin_blockdev_io_t disk_io(ram_disk_t *d) {
    kin_blockdev_io_t io;
    io.read = ram_read;
    io.write = ram_write;
    io.erase = ram_erase;
    io.geom = d->geom;
    io.ctx = d;
    return io;
}

/* ---- provisioning the fake, the way the host tool does ---- */

/* Deterministic, different at every offset, so a stale byte shows up as a
 * mismatch instead of a false pass. */
static void fill_pattern(uint8_t *buf, uint32_t len, uint32_t seed) {
    uint32_t i;
    for (i = 0; i < len; i++) {
        buf[i] = (uint8_t)((seed + i * 31u) & 0xFFu);
    }
}

static int write_file(kin_lfs_t *fs, const char *path, const uint8_t *data, uint32_t len,
                      int exclusive) {
    static struct lfs_file_config fcfg;
    static uint8_t file_cache[DEV_PAGE_BYTES];
    lfs_file_t file;
    uint32_t done = 0;
    int inline_rc;

    fcfg.buffer = file_cache;
    fcfg.attrs = NULL;
    fcfg.attr_count = 0;
    inline_rc = lfs_file_opencfg(&fs->lfs, &file, path,
                                 LFS_O_WRONLY | LFS_O_CREAT | (exclusive ? LFS_O_EXCL : 0), &fcfg);
    if (inline_rc != 0) {
        return inline_rc;
    }
    while (done < len) {
        lfs_ssize_t wrote = lfs_file_write(&fs->lfs, &file, data + done, (lfs_size_t)(len - done));
        if (wrote <= 0) {
            (void)lfs_file_close(&fs->lfs, &file);
            return (wrote < 0) ? (int)wrote : LFS_ERR_IO;
        }
        done += (uint32_t)wrote;
    }
    return lfs_file_close(&fs->lfs, &file);
}

/* Format (when asked) and mount the fake. */
static void mount_disk(kin_lfs_t *fs, ram_disk_t *d, int format) {
    kin_blockdev_io_t io = disk_io(d);
    int rc;

    if (format != 0) {
        rc = kin_lfs_format(fs, io);
        check_status(rc, KIN_LFS_OK, "format the fake");
    }
    rc = kin_lfs_mount(fs, io);
    check_status(rc, KIN_LFS_OK, "mount the fake");
}

int main(void) {
    static uint8_t mem[DEV_BYTES];
    static uint8_t store_buffer[DEV_PAGE_BYTES];
    static uint8_t read_buffer[DEV_PAGE_BYTES];
    ram_disk_t disk;
    kin_lfs_t fs;
    kin_asset_store_t store;
    kin_asset_check_t report;
    kin_asset_t asset;
    kin_asset_reader_t reader;
    uint8_t index[256];
    uint32_t count = 0;
    int rc;

    printf("asset_store: manifest %u B header + %u B per entry, id = first four sha256 "
           "bytes, path audio/<sha256>.mp3\n",
           (unsigned)KIN_ASSET_INDEX_HEADER_SIZE, (unsigned)KIN_ASSET_INDEX_ENTRY_SIZE);
    printf("asset_store: store %u B, asset %u B, reader %u B, stream buffer %u B (one device "
           "page)\n",
           (unsigned)sizeof(kin_asset_store_t), (unsigned)sizeof(kin_asset_t),
           (unsigned)sizeof(kin_asset_reader_t), (unsigned)DEV_PAGE_BYTES);

    memset(&fs, 0, sizeof(fs));
    disk_init(&disk, mem, DEV_BLOCKS);
    mount_disk(&fs, &disk, 1);
    /* `audio/` is a directory in the image, not a flat name prefix: the
     * provisioner creates it the same way (tools/kin_provision.py). */
    check_status(lfs_mkdir(&fs.lfs, KIN_LFS_ASSET_DIR), 0, "create the audio directory");

    check(kin_asset_stream_buffer_bytes(&fs) == DEV_PAGE_BYTES,
          "the size query reports one device page");

    /* ---- refusals that need no manifest at all ---- */

    check_status(kin_asset_store_bind(NULL, &fs, store_buffer, sizeof(store_buffer)),
                 KIN_ASSET_ERR_ARG, "bind refuses a NULL store");
    check_status(kin_asset_store_bind(&store, &fs, NULL, sizeof(store_buffer)), KIN_ASSET_ERR_ARG,
                 "bind refuses a NULL buffer");
    check_status(kin_asset_store_bind(&store, &fs, store_buffer, DEV_PAGE_BYTES - 1u),
                 KIN_ASSET_ERR_BUFFER, "bind refuses a buffer under one device page");
    check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                 KIN_ASSET_ERR_NO_INDEX, "bind refuses an image with no /audio.index");
    check_status(kin_asset_lookup(&store, ASSET_A_ID, &asset), KIN_ASSET_ERR_ARG,
                 "lookup on an unbound store refuses");
    check_status(kin_asset_verify(&store, &report), KIN_ASSET_ERR_ARG,
                 "verify on an unbound store refuses");

    /* ---- the golden manifest ---- */

    check_status(write_file(&fs, "/audio.index", GOLDEN_INDEX, (uint32_t)sizeof(GOLDEN_INDEX), 1),
                 KIN_LFS_OK, "write the golden /audio.index");
    check_status(kin_lfs_format(NULL, disk_io(&disk)), KIN_LFS_ERR_ARG,
                 "format with no filesystem handle refuses");

    {
        static uint8_t a[ASSET_A_SIZE];
        static uint8_t b[ASSET_B_SIZE];
        fill_pattern(a, ASSET_A_SIZE, 0x11u);
        fill_pattern(b, ASSET_B_SIZE, 0x22u);
        check_status(write_file(&fs, ASSET_A_PATH, a, ASSET_A_SIZE, 1), KIN_LFS_OK,
                     "provision asset A");
        check_status(write_file(&fs, ASSET_B_PATH, b, ASSET_B_SIZE, 1), KIN_LFS_OK,
                     "provision asset B");
    }

    check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                 KIN_ASSET_OK, "bind the golden manifest");
    check_status(kin_asset_manifest_count(&store, &count), KIN_ASSET_OK, "manifest count query");
    check(count == 2u, "the golden manifest declares two entries");

    /* ---- resolve: the id rule, the path, the size ---- */

    check_status(kin_asset_lookup(&store, ASSET_A_ID, &asset), KIN_ASSET_OK, "resolve asset A");
    check(asset.id == ASSET_A_ID, "the resolved id is the id asked for");
    check(asset.size == ASSET_A_SIZE, "the resolved size is the manifest's size");
    check(strcmp(asset.path, ASSET_A_PATH) == 0,
          "the resolved path is audio/<sha256>.mp3 with the full digest");
    check_status(kin_asset_lookup(&store, ASSET_B_ID, &asset), KIN_ASSET_OK, "resolve asset B");
    check(asset.size == ASSET_B_SIZE, "asset B's size is the manifest's");
    check(strcmp(asset.path, ASSET_B_PATH) == 0, "asset B's path carries its own digest");

    /* ---- verify: every entry, in id order ---- */

    check_status(kin_asset_verify(&store, &report), KIN_ASSET_OK,
                 "verify a fully provisioned "
                 "image");
    check(report.checked == 2u, "verify examined both entries");
    check(report.resolved == 2u, "verify resolved both entries");
    check(report.first_id == ASSET_A_ID, "verify reports the lowest id");
    check(report.first_bad_status == KIN_ASSET_OK, "no entry failed");
    check(report.first_bad_id == 0u, "no bad id is recorded");

    /* ---- streaming read: exact bytes, through one page of buffer ---- */

    check_status(kin_asset_lookup(&store, ASSET_B_ID, &asset), KIN_ASSET_OK, "re-resolve asset B");
    check_status(kin_asset_read_begin(&store, &asset, &reader), KIN_ASSET_OK, "open asset B");
    check(reader.size == ASSET_B_SIZE, "the reader reports the asset's length");
    {
        static uint8_t b_expected[ASSET_B_SIZE];
        uint32_t off = 0;
        int same = 1;
        fill_pattern(b_expected, ASSET_B_SIZE, 0x22u);
        while (off < ASSET_B_SIZE) {
            uint32_t want = ASSET_B_SIZE - off;
            if (want > DEV_PAGE_BYTES) {
                want = DEV_PAGE_BYTES;
            }
            rc = kin_asset_read(&store, &reader, read_buffer, want);
            if (rc != KIN_ASSET_OK) {
                same = 0;
                break;
            }
            if (memcmp(read_buffer, b_expected + off, (size_t)want) != 0) {
                same = 0;
                break;
            }
            off += want;
        }
        check(same != 0, "reading 3000 bytes in page-sized pieces returns the provisioned bytes");
    }
    check_status(kin_asset_read(&store, &reader, read_buffer, 1u), KIN_ASSET_ERR_RANGE,
                 "a read past the end is RANGE, not a short read");
    check_status(kin_asset_read(&store, &reader, NULL, 1u), KIN_ASSET_ERR_ARG,
                 "a NULL read buffer is ARG");
    kin_asset_read_end(&store, &reader);
    check_status(kin_asset_read(&store, &reader, read_buffer, 1u), KIN_ASSET_ERR_ARG,
                 "a read on a closed reader is ARG");
    kin_asset_read_end(&store, &reader); /* idempotent */
    check(1, "closing twice is harmless");

    /* ---- the three refusals the contract names ---- */

    check_status(kin_asset_lookup(&store, 0u, &asset), KIN_ASSET_ERR_ID_ZERO,
                 "id 0 is ID_ZERO: it means no audio, not asset zero");
    check_status(kin_asset_lookup(&store, 0xFFFFFFFFu, &asset), KIN_ASSET_ERR_UNKNOWN,
                 "an id the manifest does not name is UNKNOWN");

    check_status(lfs_remove(&fs.lfs, ASSET_A_PATH), 0, "remove asset A from the image");
    check_status(kin_asset_lookup(&store, ASSET_A_ID, &asset), KIN_ASSET_ERR_NOENT,
                 "an asset the manifest names but the image lacks is NOENT");
    check_status(kin_asset_verify(&store, &report), KIN_ASSET_OK, "verify still completes");
    check(report.checked == 2u && report.resolved == 1u, "verify resolves 1 of 2");
    check(report.first_bad_id == ASSET_A_ID, "verify names the entry that failed");
    check(report.first_bad_status == KIN_ASSET_ERR_NOENT, "verify names why it failed");

    {
        static uint8_t short_a[ASSET_A_SIZE - 1u];
        fill_pattern(short_a, sizeof(short_a), 0x11u);
        check_status(write_file(&fs, ASSET_A_PATH, short_a, (uint32_t)sizeof(short_a), 1),
                     KIN_LFS_OK, "re-provision asset A, one byte short");
    }
    check_status(kin_asset_lookup(&store, ASSET_A_ID, &asset), KIN_ASSET_ERR_SIZE,
                 "a file whose length is not the manifest's is SIZE");
    check_status(kin_asset_verify(&store, &report), KIN_ASSET_OK, "verify still completes");
    check(report.resolved == 1u && report.first_bad_status == KIN_ASSET_ERR_SIZE,
          "verify reports SIZE for the short file");

    /* The file moves between the lookup and the open: the reader re-checks. */
    check_status(lfs_remove(&fs.lfs, ASSET_B_PATH), 0, "remove asset B from the image");
    check_status(kin_asset_read_begin(&store, &asset, &reader), KIN_ASSET_ERR_NOENT,
                 "reading an asset that vanished is NOENT");

    /* ---- the manifest itself is refused when it is not the format ---- */

    check_status(write_file(&fs, "/audio.index", GOLDEN_INDEX, (uint32_t)sizeof(GOLDEN_INDEX), 0),
                 KIN_LFS_OK, "rewrite the index for the corruption checks");

    /* count says 3, the file is 96 bytes: the size rule is the tightest of the
     * three, so a manifest cannot claim entries it does not carry. */
    memcpy(index, GOLDEN_INDEX, sizeof(GOLDEN_INDEX));
    index[8] = 3u;
    (void)lfs_remove(&fs.lfs, "/audio.index");
    check_status(write_file(&fs, "/audio.index", index, (uint32_t)sizeof(GOLDEN_INDEX), 1),
                 KIN_LFS_OK, "write an index whose count overruns its own size");
    check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                 KIN_ASSET_ERR_INDEX, "an index shorter than its count is INDEX");

    /* a trailing byte: the file is no longer header + entries, so it is not the
     * format either */
    memcpy(index, GOLDEN_INDEX, sizeof(GOLDEN_INDEX));
    index[sizeof(GOLDEN_INDEX)] = 0u;
    (void)lfs_remove(&fs.lfs, "/audio.index");
    check_status(write_file(&fs, "/audio.index", index, (uint32_t)sizeof(GOLDEN_INDEX) + 1u, 1),
                 KIN_LFS_OK, "write an index with a trailing byte");
    check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                 KIN_ASSET_ERR_INDEX, "an index with a tail is INDEX");

    /* wrong magic */
    memcpy(index, GOLDEN_INDEX, sizeof(GOLDEN_INDEX));
    index[0] = 'X';
    (void)lfs_remove(&fs.lfs, "/audio.index");
    check_status(write_file(&fs, "/audio.index", index, (uint32_t)sizeof(GOLDEN_INDEX), 1),
                 KIN_LFS_OK, "write an index with bad magic");
    check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                 KIN_ASSET_ERR_INDEX, "bad magic is INDEX");

    /* wrong entry size */
    memcpy(index, GOLDEN_INDEX, sizeof(GOLDEN_INDEX));
    index[6] = 32u;
    (void)lfs_remove(&fs.lfs, "/audio.index");
    check_status(write_file(&fs, "/audio.index", index, (uint32_t)sizeof(GOLDEN_INDEX), 1),
                 KIN_LFS_OK, "write an index with the wrong entry size");
    check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                 KIN_ASSET_ERR_INDEX, "a wrong entry size is INDEX");

    /* a bit flipped in an entry: the crc32 no longer matches */
    memcpy(index, GOLDEN_INDEX, sizeof(GOLDEN_INDEX));
    index[16] ^= 0x01u;
    (void)lfs_remove(&fs.lfs, "/audio.index");
    check_status(write_file(&fs, "/audio.index", index, (uint32_t)sizeof(GOLDEN_INDEX), 1),
                 KIN_LFS_OK, "write an index with one bit flipped");
    check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                 KIN_ASSET_ERR_INDEX, "a crc mismatch is INDEX");

    /* entries out of order: ids are ascending in the golden, so swapping the two
     * entries keeps the crc valid (it is the same bytes, reordered... but the
     * crc covers the bytes, so reorder AND fix the crc) */
    {
        uint8_t swapped[sizeof(GOLDEN_INDEX)];
        uint32_t crc = 0xFFFFFFFFu;
        uint32_t i;
        uint32_t k;
        memcpy(swapped, GOLDEN_INDEX, sizeof(swapped));
        memcpy(swapped + 16, GOLDEN_INDEX + 16 + 40, 40);
        memcpy(swapped + 16 + 40, GOLDEN_INDEX + 16, 40);
        for (i = 16; i < sizeof(swapped); i++) {
            crc ^= (uint32_t)swapped[i];
            for (k = 0; k < 8u; k++) {
                crc = ((crc & 1u) != 0u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
            }
        }
        crc ^= 0xFFFFFFFFu;
        swapped[12] = (uint8_t)(crc & 0xFFu);
        swapped[13] = (uint8_t)((crc >> 8) & 0xFFu);
        swapped[14] = (uint8_t)((crc >> 16) & 0xFFu);
        swapped[15] = (uint8_t)((crc >> 24) & 0xFFu);
        (void)lfs_remove(&fs.lfs, "/audio.index");
        check_status(write_file(&fs, "/audio.index", swapped, (uint32_t)sizeof(swapped), 1),
                     KIN_LFS_OK, "write an index whose entries descend");
        check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                     KIN_ASSET_ERR_INDEX, "descending ids are INDEX");
    }

    /* two entries with the same id: not strictly ascending */
    {
        uint8_t dup[sizeof(GOLDEN_INDEX)];
        uint32_t crc = 0xFFFFFFFFu;
        uint32_t i;
        uint32_t k;
        memcpy(dup, GOLDEN_INDEX, sizeof(dup));
        memcpy(dup + 16, GOLDEN_INDEX + 16, 40);
        memcpy(dup + 16 + 40, GOLDEN_INDEX + 16, 40);
        for (i = 16; i < sizeof(dup); i++) {
            crc ^= (uint32_t)dup[i];
            for (k = 0; k < 8u; k++) {
                crc = ((crc & 1u) != 0u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
            }
        }
        crc ^= 0xFFFFFFFFu;
        dup[12] = (uint8_t)(crc & 0xFFu);
        dup[13] = (uint8_t)((crc >> 8) & 0xFFu);
        dup[14] = (uint8_t)((crc >> 16) & 0xFFu);
        dup[15] = (uint8_t)((crc >> 24) & 0xFFu);
        (void)lfs_remove(&fs.lfs, "/audio.index");
        check_status(write_file(&fs, "/audio.index", dup, (uint32_t)sizeof(dup), 1), KIN_LFS_OK,
                     "write an index with a duplicate id");
        check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                     KIN_ASSET_ERR_INDEX, "a duplicate id is INDEX");
    }

    /* an entry whose id is not its digest's first four bytes */
    {
        uint8_t lie[sizeof(GOLDEN_INDEX)];
        uint32_t crc = 0xFFFFFFFFu;
        uint32_t i;
        uint32_t k;
        memcpy(lie, GOLDEN_INDEX, sizeof(lie));
        lie[16] ^= 0x02u; /* the id no longer matches the digest after it */
        for (i = 16; i < sizeof(lie); i++) {
            crc ^= (uint32_t)lie[i];
            for (k = 0; k < 8u; k++) {
                crc = ((crc & 1u) != 0u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
            }
        }
        crc ^= 0xFFFFFFFFu;
        lie[12] = (uint8_t)(crc & 0xFFu);
        lie[13] = (uint8_t)((crc >> 8) & 0xFFu);
        lie[14] = (uint8_t)((crc >> 16) & 0xFFu);
        lie[15] = (uint8_t)((crc >> 24) & 0xFFu);
        (void)lfs_remove(&fs.lfs, "/audio.index");
        check_status(write_file(&fs, "/audio.index", lie, (uint32_t)sizeof(lie), 1), KIN_LFS_OK,
                     "write an index whose id is not its digest's prefix");
        check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                     KIN_ASSET_ERR_INDEX, "an id that is not the digest prefix is INDEX");
    }

    /* an entry with id 0 is not "no audio", it is a malformed manifest */
    {
        uint8_t zero[sizeof(GOLDEN_INDEX)];
        uint32_t crc = 0xFFFFFFFFu;
        uint32_t i;
        uint32_t k;
        memcpy(zero, GOLDEN_INDEX, sizeof(zero));
        zero[16] = 0u;
        zero[17] = 0u;
        zero[18] = 0u;
        zero[19] = 0u;
        for (i = 16; i < sizeof(zero); i++) {
            crc ^= (uint32_t)zero[i];
            for (k = 0; k < 8u; k++) {
                crc = ((crc & 1u) != 0u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
            }
        }
        crc ^= 0xFFFFFFFFu;
        zero[12] = (uint8_t)(crc & 0xFFu);
        zero[13] = (uint8_t)((crc >> 8) & 0xFFu);
        zero[14] = (uint8_t)((crc >> 16) & 0xFFu);
        zero[15] = (uint8_t)((crc >> 24) & 0xFFu);
        (void)lfs_remove(&fs.lfs, "/audio.index");
        check_status(write_file(&fs, "/audio.index", zero, (uint32_t)sizeof(zero), 1), KIN_LFS_OK,
                     "write an index with a zero id");
        check_status(kin_asset_store_bind(&store, &fs, store_buffer, sizeof(store_buffer)),
                     KIN_ASSET_ERR_INDEX, "a zero-id entry is INDEX, not an asset");
    }

    /* an image that is not mounted at all */
    {
        kin_lfs_t other;
        memset(&other, 0, sizeof(other));
        check_status(kin_asset_store_bind(&store, &other, store_buffer, sizeof(store_buffer)),
                     KIN_ASSET_ERR_NOFS, "bind refuses an image that is not mounted");
    }

    kin_lfs_unmount(&fs);
    check(disk.prog_refused == 0u, "littlefs never programmed over a programmed block");

    printf("asset_store: %d checks, %d failures\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
