/* storage_lfs.c — littlefs over a block-device vtable, no heap.
 *
 * Vendored engine: third_party/littlefs, upstream v2.9.3 (LFS_VERSION
 * 0x00020009, on-disk 0x00020001). Compiled with LFS_NO_MALLOC, so every
 * buffer littlefs would have taken from the heap is one of the statics below.
 *
 * What this file adds on top of littlefs is the part a filesystem does not
 * give you on its own:
 *
 *   - the device boundary: `kin_blockdev_io_t` states its geometry, and this
 *     file is the only place that turns a block/offset into a byte address.
 *     Nothing above it knows whether the media is eMMC or NAND.
 *   - the layout policy: `/catalog.pica` written once and then read-only,
 *     `/user.log` append-only. Both rules are enforced against the on-disk
 *     directory, not against a flag in RAM, so a remount does not forget them.
 *   - the record framing that makes "torn" a decidable question: magic, length
 *     and CRC-32 in front of each record, verified on every read. A tear is
 *     then *absent*, never half-valid — which is the property
 *     tests/host/test_storage_powercut.c sweeps across every write of a burst.
 *
 * No heap, no float, no RNG, no clock, no stdio in this file. Byte order is
 * assembled byte by byte; no struct is cast over device bytes.
 */
#include "storage_lfs.h"

/* ---- static caches: the whole RAM bill ----
 *
 * littlefs' own three (read, program, lookahead) plus one cache per file this
 * module opens. The catalog writer and the log appender get separate caches so
 * a burst cannot alias through a shared buffer; both files are opened and
 * closed inside a single API call, so the caches are never live across calls.
 *
 * All four of them are one device page wide, because cache_size is the device's
 * page size (kin_lfs_cache_size_for). They are therefore sized by the largest
 * page this build serves — KIN_LFS_MAX_PAGE_SIZE — and a device that states a
 * bigger page is refused by the geometry guard before littlefs sees it. The
 * cost is paid once, statically; nothing here grows with the size of the
 * device or of a file.
 *
 * s_record_buffer is the one buffer whose size is NOT the page: it is the
 * 256-byte staging buffer a framed record is built in (8-byte header + up to
 * 248 bytes of payload, KIN_LFS_RECORD_STAGING_SIZE). Staging the frame here
 * keeps the record layout independent of cache_size: the same 8-byte header
 * and the same CRC go to the media whatever the page size is, and the record is
 * handed to littlefs in one call instead of two. It doubles as the read path's
 * payload buffer, which is why the read cost does not grow with the file size.
 */
static uint8_t s_read_buffer[KIN_LFS_MAX_PAGE_SIZE];
static uint8_t s_prog_buffer[KIN_LFS_MAX_PAGE_SIZE];
static uint8_t s_lookahead_buffer[KIN_LFS_LOOKAHEAD_SIZE];
static uint8_t s_catalog_file_buffer[KIN_LFS_MAX_PAGE_SIZE];
static uint8_t s_log_file_buffer[KIN_LFS_MAX_PAGE_SIZE];
static uint8_t s_record_buffer[KIN_LFS_RECORD_STAGING_SIZE];

/* The wire layout, pinned at compile time: widening the payload or the header
 * would silently change what a staged record is, and a record has to keep
 * fitting the 256-byte staging buffer the reader and the writer share. */
_Static_assert(KIN_LFS_RECORD_STAGING_SIZE == 256u,
               "a framed record is 256 bytes: 8 header + 248 payload");

/* The buffers above are shared, so exactly one image may be mounted at a time.
 * This pointer is that claim, and KIN_LFS_ERR_BUSY is the refusal. */
static kin_lfs_t *s_owner;

/* Erase cycles before littlefs relocates a metadata pair. Littlefs' own
 * suggestion is 100-1000; 500 spreads wear without moving metadata often
 * enough to matter for a device this small. */
#define KIN_LFS_BLOCK_CYCLES ((int32_t)500)

uint32_t kin_lfs_cache_size_for(uint32_t page_size) {
    if (page_size == 0u || page_size > (uint32_t)KIN_LFS_MAX_PAGE_SIZE) {
        return 0u; /* no page-sized cache in this build: refuse, do not clamp */
    }
    return page_size;
}

uint32_t kin_lfs_buffer_bytes(void) {
    return (uint32_t)(sizeof(s_read_buffer) + sizeof(s_prog_buffer) + sizeof(s_lookahead_buffer) +
                      sizeof(s_catalog_file_buffer) + sizeof(s_log_file_buffer) +
                      sizeof(s_record_buffer));
}

/* ---- byte order, byte by byte ---- */

static void wr16(uint8_t *b, uint16_t v) {
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static uint16_t rd16(const uint8_t *b) {
    return (uint16_t)((uint16_t)b[0] | (uint16_t)((uint16_t)b[1] << 8));
}

static void wr32(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t rd32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

/* CRC-32/IEEE 802.3: poly 0xEDB88320 reflected, init/xor-out 0xFFFFFFFF. The
 * same check the catalog image uses, so one host tool can verify both. Bitwise,
 * because a 1 KiB table is flash this device does not have to spend on a check
 * that runs once per record. */
static uint32_t crc32_ieee(const uint8_t *data, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    uint32_t i;
    uint32_t k;
    for (i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (k = 0; k < 8u; k++) {
            if ((crc & 1u) != 0u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

/* ---- status ---- */

int kin_lfs_status_from_lfs(int lfs_status) {
    switch (lfs_status) {
    case 0:
        return KIN_LFS_OK;
    case LFS_ERR_IO:
        return KIN_LFS_ERR_IO;
    case LFS_ERR_CORRUPT:
        return KIN_LFS_ERR_CORRUPT;
    case LFS_ERR_NOENT:
        return KIN_LFS_ERR_NOENT;
    /* Both mean "no room": NOSPC is no space left, FBIG is a file too large for
     * the medium. One status for both, stated once so the mapping cannot drift
     * apart later. */
    case LFS_ERR_NOSPC:
    case LFS_ERR_FBIG:
        return KIN_LFS_ERR_FULL;
    case LFS_ERR_NOMEM:
        return KIN_LFS_ERR_NOMEM;
    case LFS_ERR_INVAL:
        return KIN_LFS_ERR_ARG;
    default:
        return KIN_LFS_ERR_IO;
    }
}

const char *kin_lfs_status_name(int status) {
    switch (status) {
    case KIN_LFS_OK:
        return "KIN_LFS_OK";
    case KIN_LFS_ERR_ARG:
        return "KIN_LFS_ERR_ARG";
    case KIN_LFS_ERR_GEOMETRY:
        return "KIN_LFS_ERR_GEOMETRY";
    case KIN_LFS_ERR_IO:
        return "KIN_LFS_ERR_IO";
    case KIN_LFS_ERR_NOFS:
        return "KIN_LFS_ERR_NOFS";
    case KIN_LFS_ERR_BUSY:
        return "KIN_LFS_ERR_BUSY";
    case KIN_LFS_ERR_READONLY:
        return "KIN_LFS_ERR_READONLY";
    case KIN_LFS_ERR_NOENT:
        return "KIN_LFS_ERR_NOENT";
    case KIN_LFS_ERR_SMALL:
        return "KIN_LFS_ERR_SMALL";
    case KIN_LFS_ERR_RANGE:
        return "KIN_LFS_ERR_RANGE";
    case KIN_LFS_ERR_TORN:
        return "KIN_LFS_ERR_TORN";
    case KIN_LFS_ERR_FULL:
        return "KIN_LFS_ERR_FULL";
    case KIN_LFS_ERR_NOMEM:
        return "KIN_LFS_ERR_NOMEM";
    case KIN_LFS_ERR_CORRUPT:
        return "KIN_LFS_ERR_CORRUPT";
    case KIN_LFS_ERR_TYPE:
        return "KIN_LFS_ERR_TYPE";
    default:
        return "KIN_LFS_ERR_UNKNOWN";
    }
}

/* ---- the device boundary ----
 *
 * Every read/program/erase littlefs issues arrives here as a block and an
 * offset. The bounds check is against the geometry the device stated, so a
 * byte address this module hands to the vtable is always inside the device and
 * always page-aligned for a program. */

static int bd_read(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buffer,
                   lfs_size_t size) {
    kin_lfs_t *fs = (kin_lfs_t *)c->context;
    uint32_t addr;
    if (fs == NULL || fs->io.read == NULL) {
        return LFS_ERR_IO;
    }
    if (block >= c->block_count || off > c->block_size || size > c->block_size - off) {
        return LFS_ERR_IO;
    }
    addr = (uint32_t)block * c->block_size + (uint32_t)off;
    if (size != 0u && fs->io.read(fs->io.ctx, addr, (uint8_t *)buffer, (uint32_t)size) != 0) {
        return LFS_ERR_IO;
    }
    return 0;
}

static int bd_prog(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buffer,
                   lfs_size_t size) {
    kin_lfs_t *fs = (kin_lfs_t *)c->context;
    uint32_t addr;
    if (fs == NULL || fs->io.write == NULL) {
        return LFS_ERR_IO;
    }
    if (block >= c->block_count || off > c->block_size || size > c->block_size - off) {
        return LFS_ERR_IO;
    }
    if ((off % c->prog_size) != 0u || (size % c->prog_size) != 0u) {
        return LFS_ERR_IO;
    }
    addr = (uint32_t)block * c->block_size + (uint32_t)off;
    if (size != 0u &&
        fs->io.write(fs->io.ctx, addr, (const uint8_t *)buffer, (uint32_t)size) != 0) {
        return LFS_ERR_IO;
    }
    return 0;
}

static int bd_erase(const struct lfs_config *c, lfs_block_t block) {
    kin_lfs_t *fs = (kin_lfs_t *)c->context;
    uint32_t addr;
    if (fs == NULL || fs->io.erase == NULL) {
        return LFS_ERR_IO;
    }
    if (block >= c->block_count) {
        return LFS_ERR_IO;
    }
    addr = (uint32_t)block * c->block_size;
    if (fs->io.erase(fs->io.ctx, addr, (uint32_t)c->block_size) != 0) {
        return LFS_ERR_IO;
    }
    return 0;
}

/* littlefs calls cfg->sync unconditionally from lfs_bd_sync, so a config with a
 * NULL sync is a null pointer call, not a skipped step. This vtable is a
 * durable byte-addressed device — nothing is buffered above write() — so the
 * hook has nothing to flush and reports success. A backend with a write cache
 * must flush it inside write() before returning; the vtable deliberately has
 * no sync of its own (storage_lfs.h). */
static int bd_sync(const struct lfs_config *c) {
    (void)c;
    return 0;
}

/* ---- geometry: refuse a device the static caches cannot serve ----
 *
 * Every one of these is a rule littlefs itself relies on. Checking them here
 * turns a geometry mistake into KIN_LFS_ERR_GEOMETRY at mount, rather than an
 * LFS_ASSERT in the middle of a write after the metadata has already moved.
 *
 * The cache rules are checked on the value `configure()` will actually install
 * (kin_lfs_cache_size_for(page_size)), not on a constant, so the guard cannot
 * pass a configuration littlefs then rejects. */
static int geometry_ok(const kin_blockdev_io_t *io) {
    const kin_block_geometry_t *g = &io->geom;
    uint32_t cache;
    if (io->read == NULL || io->write == NULL || io->erase == NULL) {
        return KIN_LFS_ERR_ARG;
    }
    if (g->capacity == 0u || g->block_size == 0u || g->page_size == 0u || g->erase_size == 0u) {
        return KIN_LFS_ERR_GEOMETRY;
    }
    cache = kin_lfs_cache_size_for(g->page_size);
    /* 0 means the page is bigger than this build's static caches, i.e. the
     * cache would be smaller than one page. littlefs cannot be driven that way
     * (its read and program are one page), so the answer is a refusal and not a
     * clamp to the page it can afford. */
    if (cache == 0u) {
        return KIN_LFS_ERR_GEOMETRY;
    }
    if ((g->capacity % g->block_size) != 0u) {
        return KIN_LFS_ERR_GEOMETRY;
    }
    /* Two metadata pairs plus room for at least one file block. */
    if ((g->capacity / g->block_size) < 4u) {
        return KIN_LFS_ERR_GEOMETRY;
    }
    if ((g->block_size % g->page_size) != 0u) {
        return KIN_LFS_ERR_GEOMETRY;
    }
    /* cache_size must be a whole number of pages and a factor of the block, and
     * the block must be big enough for littlefs' ctz pointers (lfs_init). Today
     * cache == page, so the first two coincide with the page check above; they
     * are checked anyway because the derivation is what littlefs is given, and
     * a future "whole multiple of a page" must not walk past them. */
    if ((cache % g->page_size) != 0u || (g->block_size % cache) != 0u) {
        return KIN_LFS_ERR_GEOMETRY;
    }
    if (g->block_size < 128u) {
        return KIN_LFS_ERR_GEOMETRY;
    }
    /* erase_size is the media's granularity, block_size is littlefs': one has to
     * be a whole multiple of the other, or a block erase is not expressible. */
    if ((g->block_size % g->erase_size) != 0u && (g->erase_size % g->block_size) != 0u) {
        return KIN_LFS_ERR_GEOMETRY;
    }
    /* The lookahead bitmap tracks blocks one bit each; a bitmap too small for
     * the device makes allocation search O(n) in passes, not wrong. Warn-free by
     * construction: littlefs accepts a partial bitmap. */
    return KIN_LFS_OK;
}

/* Fill `cfg` from the vtable's geometry. Field by field, deliberately: a
 * zeroed struct with function pointers would be relying on all-bits-zero being
 * a null pointer, and a missed field would be uninitialised, not zero.
 *
 * cache_size is derived, not chosen: one device page, which is what the static
 * buffers are sized for and what littlefs' own rules require to be a multiple
 * of the page and a factor of the block. geometry_ok has already rejected a
 * page this build cannot serve, so the derivation cannot return 0 here. */
static void configure(kin_lfs_t *fs, kin_blockdev_io_t io) {
    fs->io = io;
    fs->cfg.context = fs;
    fs->cfg.read = bd_read;
    fs->cfg.prog = bd_prog;
    fs->cfg.erase = bd_erase;
    fs->cfg.sync = bd_sync;
    fs->cfg.read_size = io.geom.page_size;
    fs->cfg.prog_size = io.geom.page_size;
    fs->cfg.block_size = io.geom.block_size;
    fs->cfg.block_count = io.geom.capacity / io.geom.block_size;
    fs->cfg.block_cycles = KIN_LFS_BLOCK_CYCLES;
    fs->cfg.cache_size = kin_lfs_cache_size_for(io.geom.page_size);
    fs->cfg.lookahead_size = KIN_LFS_LOOKAHEAD_SIZE;
    fs->cfg.compact_thresh = 0;
    fs->cfg.read_buffer = s_read_buffer;
    fs->cfg.prog_buffer = s_prog_buffer;
    fs->cfg.lookahead_buffer = s_lookahead_buffer;
    fs->cfg.name_max = 0;
    fs->cfg.file_max = 0;
    fs->cfg.attr_max = 0;
    fs->cfg.metadata_max = 0;
    fs->cfg.inline_max = 0;
#ifdef LFS_THREADSAFE
    fs->cfg.lock = NULL;
    fs->cfg.unlock = NULL;
#endif
#ifdef LFS_MULTIVERSION
    fs->cfg.disk_version = 0;
#endif
}

/* ---- lifecycle ---- */

int kin_lfs_format(kin_lfs_t *fs, kin_blockdev_io_t io) {
    int rc;
    if (fs == NULL) {
        return KIN_LFS_ERR_ARG;
    }
    rc = geometry_ok(&io);
    if (rc != KIN_LFS_OK) {
        return rc;
    }
    if (s_owner != NULL && s_owner != fs) {
        return KIN_LFS_ERR_BUSY;
    }
    if (fs->mounted != 0) {
        kin_lfs_unmount(fs);
    }
    configure(fs, io);
    fs->mount_count = 0;
    fs->mounted = 0;
    rc = lfs_format(&fs->lfs, &fs->cfg);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    rc = lfs_mount(&fs->lfs, &fs->cfg);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    fs->mounted = 1;
    fs->mount_count = 1;
    s_owner = fs;
    return KIN_LFS_OK;
}

int kin_lfs_mount(kin_lfs_t *fs, kin_blockdev_io_t io) {
    int rc;
    if (fs == NULL) {
        return KIN_LFS_ERR_ARG;
    }
    rc = geometry_ok(&io);
    if (rc != KIN_LFS_OK) {
        return rc;
    }
    if (s_owner != NULL && s_owner != fs) {
        return KIN_LFS_ERR_BUSY;
    }
    if (fs->mounted != 0) {
        /* Remount in place: release the old mount and the caches with it. */
        kin_lfs_unmount(fs);
    }
    configure(fs, io);
    fs->mounted = 0;
    rc = lfs_mount(&fs->lfs, &fs->cfg);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    fs->mounted = 1;
    fs->mount_count++;
    s_owner = fs;
    return KIN_LFS_OK;
}

void kin_lfs_unmount(kin_lfs_t *fs) {
    if (fs == NULL) {
        return;
    }
    if (fs->mounted != 0) {
        (void)lfs_unmount(&fs->lfs);
        fs->mounted = 0;
    }
    if (s_owner == fs) {
        s_owner = NULL;
    }
}

int kin_lfs_mounted(const kin_lfs_t *fs) {
    return (fs != NULL && fs->mounted != 0) ? 1 : 0;
}

/* ---- file helpers ---- */

static void file_cfg(struct lfs_file_config *fcfg, void *buffer) {
    fcfg->buffer = buffer;
    fcfg->attrs = NULL;
    fcfg->attr_count = 0;
}

/* lfs_file_read may return less than asked even mid-file; this is the loop that
 * makes "8 bytes or nothing" a real distinction. Returns the byte count read,
 * or the negative littlefs code. */
static int read_exact(lfs_t *lfs, lfs_file_t *file, uint8_t *out, uint32_t len) {
    uint32_t got = 0;
    while (got < len) {
        lfs_ssize_t n = lfs_file_read(lfs, file, out + got, (lfs_size_t)(len - got));
        if (n < 0) {
            return (int)n;
        }
        if (n == 0) {
            break;
        }
        got += (uint32_t)n;
    }
    return (int)got;
}

/* ---- /catalog.pica ---- */

int kin_lfs_catalog_write(kin_lfs_t *fs, const uint8_t *image, uint32_t len) {
    struct lfs_file_config fcfg;
    struct lfs_info info;
    lfs_file_t file;
    lfs_ssize_t wrote;
    int rc;

    if (fs == NULL || !kin_lfs_mounted(fs) || image == NULL || len == 0u) {
        return KIN_LFS_ERR_ARG;
    }
    /* Read-only rule, checked against the device's own directory. */
    if (lfs_stat(&fs->lfs, KIN_LFS_CATALOG_PATH, &info) == 0) {
        return KIN_LFS_ERR_READONLY;
    }
    file_cfg(&fcfg, s_catalog_file_buffer);
    rc = lfs_file_opencfg(&fs->lfs, &file, KIN_LFS_CATALOG_PATH,
                          LFS_O_WRONLY | LFS_O_CREAT | LFS_O_EXCL, &fcfg);
    if (rc == LFS_ERR_EXIST) {
        return KIN_LFS_ERR_READONLY;
    }
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    wrote = lfs_file_write(&fs->lfs, &file, image, (lfs_size_t)len);
    if (wrote != (lfs_ssize_t)len) {
        rc = (wrote < 0) ? (int)wrote : LFS_ERR_IO;
        (void)lfs_file_close(&fs->lfs, &file);
        /* A short catalog is worse than no catalog: a later mount would open it
         * and hand a row draw bytes that are not there. Best effort by design — if
         * the media is failing, the removal fails too, and the size check in
         * kin_lfs_catalog_read still bounds every read. */
        (void)lfs_remove(&fs->lfs, KIN_LFS_CATALOG_PATH);
        return kin_lfs_status_from_lfs(rc);
    }
    rc = lfs_file_close(&fs->lfs, &file);
    if (rc != 0) {
        (void)lfs_remove(&fs->lfs, KIN_LFS_CATALOG_PATH);
        return kin_lfs_status_from_lfs(rc);
    }
    return KIN_LFS_OK;
}

int kin_lfs_catalog_size(kin_lfs_t *fs, uint32_t *out_len) {
    struct lfs_info info;
    int rc;
    if (fs == NULL || out_len == NULL || !kin_lfs_mounted(fs)) {
        return KIN_LFS_ERR_ARG;
    }
    rc = lfs_stat(&fs->lfs, KIN_LFS_CATALOG_PATH, &info);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    *out_len = (uint32_t)info.size;
    return KIN_LFS_OK;
}

int kin_lfs_catalog_read(kin_lfs_t *fs, uint32_t off, uint8_t *out, uint32_t len) {
    struct lfs_file_config fcfg;
    struct lfs_info info;
    lfs_file_t file;
    lfs_soff_t pos;
    int rc;

    if (fs == NULL || !kin_lfs_mounted(fs) || (out == NULL && len != 0u)) {
        return KIN_LFS_ERR_ARG;
    }
    rc = lfs_stat(&fs->lfs, KIN_LFS_CATALOG_PATH, &info);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    if (off > (uint32_t)info.size || len > (uint32_t)info.size - off) {
        return KIN_LFS_ERR_RANGE;
    }
    file_cfg(&fcfg, s_catalog_file_buffer);
    rc = lfs_file_opencfg(&fs->lfs, &file, KIN_LFS_CATALOG_PATH, LFS_O_RDONLY, &fcfg);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    pos = lfs_file_seek(&fs->lfs, &file, (lfs_soff_t)off, LFS_SEEK_SET);
    if (pos < 0) {
        (void)lfs_file_close(&fs->lfs, &file);
        return kin_lfs_status_from_lfs((int)pos);
    }
    rc = read_exact(&fs->lfs, &file, out, len);
    (void)lfs_file_close(&fs->lfs, &file);
    if (rc < 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    if ((uint32_t)rc != len) {
        return KIN_LFS_ERR_RANGE;
    }
    return KIN_LFS_OK;
}

/* ---- /user.log ---- */

int kin_lfs_log_append(kin_lfs_t *fs, const uint8_t *payload, uint32_t len) {
    struct lfs_file_config fcfg;
    lfs_file_t file;
    lfs_soff_t start;
    lfs_ssize_t n;
    uint32_t frame_len;
    uint32_t i;
    int rc;

    if (fs == NULL || !kin_lfs_mounted(fs) || (payload == NULL && len != 0u) ||
        len > KIN_LFS_LOG_MAX_PAYLOAD) {
        return KIN_LFS_ERR_ARG;
    }

    /* Stage the whole frame — header and payload — in the record buffer, so the
     * record reaches littlefs as one write of one 256-byte unit whatever the
     * device's page size is. The framing is unchanged: same magic, same length
     * field, same CRC-32 over the payload only. */
    wr16(&s_record_buffer[0], KIN_LFS_LOG_MAGIC);
    wr16(&s_record_buffer[2], (uint16_t)len);
    wr32(&s_record_buffer[4], crc32_ieee(payload, len));
    for (i = 0; i < len; i++) {
        s_record_buffer[KIN_LFS_LOG_HEADER_SIZE + i] = payload[i];
    }
    frame_len = KIN_LFS_LOG_HEADER_SIZE + len;

    file_cfg(&fcfg, s_log_file_buffer);
    rc = lfs_file_opencfg(&fs->lfs, &file, KIN_LFS_LOG_PATH,
                          LFS_O_WRONLY | LFS_O_CREAT | LFS_O_APPEND, &fcfg);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    start = lfs_file_size(&fs->lfs, &file);
    if (start < 0) {
        (void)lfs_file_close(&fs->lfs, &file);
        return kin_lfs_status_from_lfs((int)start);
    }
    rc = 0; /* the open succeeded; from here rc carries a write/commit result */

    n = lfs_file_write(&fs->lfs, &file, s_record_buffer, (lfs_size_t)frame_len);
    if (n != (lfs_ssize_t)frame_len) {
        rc = (n < 0) ? (int)n : LFS_ERR_IO;
    }

    if (rc != 0) {
        /* Roll the record back so the file ends on a boundary. If the rollback
         * fails too, the reader still refuses the tail on framing, so this is an
         * optimisation for the next append, not the correctness argument. */
        (void)lfs_file_truncate(&fs->lfs, &file, (lfs_off_t)start);
        (void)lfs_file_close(&fs->lfs, &file);
        return kin_lfs_status_from_lfs(rc);
    }

    rc = lfs_file_close(&fs->lfs, &file); /* the commit point */
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    return KIN_LFS_OK;
}

/* Walk the record frames from the start. Yields the number of records that
 * verify and where the last verified record ended.
 *
 * Verification order matters: magic first (a torn tail is often erased 0xFF),
 * then length against the framing bound (so a garbage length cannot walk off
 * the file), then the CRC over exactly that many bytes. Anything short or
 * wrong ends the walk; nothing past the first bad frame is ever counted. */
static int log_scan(lfs_t *lfs, uint32_t *out_count, uint32_t *out_end) {
    struct lfs_file_config fcfg;
    lfs_file_t file;
    uint32_t count = 0;
    uint32_t off = 0;
    int rc;

    file_cfg(&fcfg, s_log_file_buffer);
    rc = lfs_file_opencfg(lfs, &file, KIN_LFS_LOG_PATH, LFS_O_RDONLY, &fcfg);
    if (rc == LFS_ERR_NOENT) {
        *out_count = 0;
        *out_end = 0;
        return KIN_LFS_OK;
    }
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }

    for (;;) {
        uint8_t header[KIN_LFS_LOG_HEADER_SIZE];
        uint32_t len;
        int got = read_exact(lfs, &file, header, KIN_LFS_LOG_HEADER_SIZE);
        if (got < 0) {
            (void)lfs_file_close(lfs, &file);
            return kin_lfs_status_from_lfs(got);
        }
        if (got == 0) {
            break; /* clean end of file */
        }
        if ((uint32_t)got != KIN_LFS_LOG_HEADER_SIZE) {
            break; /* short header: a tear, not a record */
        }
        if (rd16(&header[0]) != KIN_LFS_LOG_MAGIC) {
            break;
        }
        len = (uint32_t)rd16(&header[2]);
        if (len > KIN_LFS_LOG_MAX_PAYLOAD) {
            break;
        }
        if (len != 0u) {
            got = read_exact(lfs, &file, s_record_buffer, len);
            if (got < 0) {
                (void)lfs_file_close(lfs, &file);
                return kin_lfs_status_from_lfs(got);
            }
            if ((uint32_t)got != len) {
                break; /* body shorter than its own header claims: torn */
            }
            if (crc32_ieee(s_record_buffer, len) != rd32(&header[4])) {
                break;
            }
        } else if (rd32(&header[4]) != crc32_ieee(NULL, 0)) {
            break;
        }
        count++;
        off += KIN_LFS_LOG_HEADER_SIZE + len;
    }

    (void)lfs_file_close(lfs, &file);
    *out_count = count;
    *out_end = off;
    return KIN_LFS_OK;
}

int kin_lfs_log_count(kin_lfs_t *fs, uint32_t *out_count) {
    uint32_t count = 0;
    uint32_t end = 0;
    int rc;
    if (fs == NULL || out_count == NULL || !kin_lfs_mounted(fs)) {
        return KIN_LFS_ERR_ARG;
    }
    rc = log_scan(&fs->lfs, &count, &end);
    if (rc != KIN_LFS_OK) {
        return rc;
    }
    *out_count = count;
    return KIN_LFS_OK;
}

int kin_lfs_log_bytes(kin_lfs_t *fs, uint32_t *out_bytes) {
    struct lfs_info info;
    int rc;
    if (fs == NULL || out_bytes == NULL || !kin_lfs_mounted(fs)) {
        return KIN_LFS_ERR_ARG;
    }
    rc = lfs_stat(&fs->lfs, KIN_LFS_LOG_PATH, &info);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    *out_bytes = (uint32_t)info.size;
    return KIN_LFS_OK;
}

int kin_lfs_log_read(kin_lfs_t *fs, uint32_t index, uint8_t *out, uint32_t cap, uint32_t *out_len) {
    struct lfs_file_config fcfg;
    lfs_file_t file;
    uint32_t seen = 0;
    int tail_status = KIN_LFS_ERR_RANGE;
    int rc;

    if (fs == NULL || !kin_lfs_mounted(fs) || out_len == NULL || (out == NULL && cap != 0u)) {
        return KIN_LFS_ERR_ARG;
    }

    file_cfg(&fcfg, s_log_file_buffer);
    rc = lfs_file_opencfg(&fs->lfs, &file, KIN_LFS_LOG_PATH, LFS_O_RDONLY, &fcfg);
    if (rc == LFS_ERR_NOENT) {
        return KIN_LFS_ERR_RANGE;
    }
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }

    for (;;) {
        uint8_t header[KIN_LFS_LOG_HEADER_SIZE];
        uint32_t len;
        int got = read_exact(&fs->lfs, &file, header, KIN_LFS_LOG_HEADER_SIZE);
        if (got < 0) {
            (void)lfs_file_close(&fs->lfs, &file);
            return kin_lfs_status_from_lfs(got);
        }
        if (got == 0) {
            tail_status = KIN_LFS_ERR_RANGE; /* clean end: the record never landed */
            break;
        }
        if ((uint32_t)got != KIN_LFS_LOG_HEADER_SIZE || rd16(&header[0]) != KIN_LFS_LOG_MAGIC) {
            tail_status = KIN_LFS_ERR_TORN; /* bytes are there, a frame is not */
            break;
        }
        len = (uint32_t)rd16(&header[2]);
        if (len > KIN_LFS_LOG_MAX_PAYLOAD) {
            tail_status = KIN_LFS_ERR_TORN;
            break;
        }
        if (seen == index) {
            if (len > cap) {
                (void)lfs_file_close(&fs->lfs, &file);
                *out_len = len;
                return KIN_LFS_ERR_SMALL; /* not one byte written */
            }
            if (len != 0u) {
                got = read_exact(&fs->lfs, &file, s_record_buffer, len);
                if (got < 0) {
                    (void)lfs_file_close(&fs->lfs, &file);
                    return kin_lfs_status_from_lfs(got);
                }
                if ((uint32_t)got != len || crc32_ieee(s_record_buffer, len) != rd32(&header[4])) {
                    tail_status = KIN_LFS_ERR_TORN;
                    break;
                }
                for (uint32_t i = 0; i < len; i++) {
                    out[i] = s_record_buffer[i];
                }
            } else if (rd32(&header[4]) != crc32_ieee(NULL, 0)) {
                tail_status = KIN_LFS_ERR_TORN;
                break;
            }
            (void)lfs_file_close(&fs->lfs, &file);
            *out_len = len;
            return KIN_LFS_OK;
        }
        if (len != 0u) {
            got = read_exact(&fs->lfs, &file, s_record_buffer, len);
            if (got < 0) {
                (void)lfs_file_close(&fs->lfs, &file);
                return kin_lfs_status_from_lfs(got);
            }
            if ((uint32_t)got != len || crc32_ieee(s_record_buffer, len) != rd32(&header[4])) {
                tail_status = KIN_LFS_ERR_TORN;
                break;
            }
        }
        seen++;
    }

    (void)lfs_file_close(&fs->lfs, &file);
    return tail_status;
}

/* ---- read-only files of arbitrary length, streamed through a caller buffer ----
 *
 * The file's cache is the caller's buffer, not a static of this module: that is
 * what makes a megabyte asset cost one page of RAM. littlefs zeroes
 * `cache_size` bytes of it on open (`lfs_cache_zero`, third_party/littlefs/
 * lfs.c:38-41) and reads through it, so a buffer smaller than one device page
 * is a buffer littlefs would write past — `kin_lfs_stream_open` refuses it
 * before the open instead of trusting the caller.
 *
 * Reads are exact or refused. littlefs is free to return short reads
 * mid-file, so `kin_lfs_stream_read` loops (read_exact, above) and a length
 * that does not fit between `pos` and `size` is KIN_LFS_ERR_RANGE with nothing
 * copied: a caller that asked for 40 bytes of index entry never gets 30.
 */

uint32_t kin_lfs_stream_buffer_bytes(const kin_lfs_t *fs) {
    if (fs == NULL || fs->mounted == 0) {
        return 0u;
    }
    return (uint32_t)fs->cfg.cache_size;
}

int kin_lfs_file_size(kin_lfs_t *fs, const char *path, uint32_t *out_size) {
    struct lfs_info info;
    int rc;
    if (fs == NULL || !kin_lfs_mounted(fs) || path == NULL || out_size == NULL) {
        return KIN_LFS_ERR_ARG;
    }
    rc = lfs_stat(&fs->lfs, path, &info);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    if (info.type != LFS_TYPE_REG) {
        return KIN_LFS_ERR_TYPE;
    }
    *out_size = (uint32_t)info.size;
    return KIN_LFS_OK;
}

int kin_lfs_stream_open(kin_lfs_t *fs, const char *path, kin_lfs_stream_t *s, uint8_t *buffer,
                        uint32_t cap, uint32_t *out_size) {
    struct lfs_file_config fcfg;
    struct lfs_info info;
    uint32_t len;
    int rc;

    if (fs == NULL || !kin_lfs_mounted(fs) || path == NULL || s == NULL || buffer == NULL ||
        out_size == NULL) {
        return KIN_LFS_ERR_ARG;
    }
    s->open = 0;
    s->size = 0u;
    s->pos = 0u;
    /* Bounded name: this module builds every path it opens, and the longest is
     * audio/<64 hex>.<ext> (up to 75 bytes, under KIN_LFS_PATH_MAX). A longer
     * one is a caller bug, not a device condition. */
    for (len = 0u; path[len] != '\0'; len++) {
        if (len >= KIN_LFS_PATH_MAX) {
            return KIN_LFS_ERR_ARG;
        }
    }
    if (len == 0u) {
        return KIN_LFS_ERR_ARG;
    }
    rc = lfs_stat(&fs->lfs, path, &info);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    if (info.type != LFS_TYPE_REG) {
        return KIN_LFS_ERR_TYPE;
    }
    if ((uint32_t)fs->cfg.cache_size == 0u || cap < (uint32_t)fs->cfg.cache_size) {
        return KIN_LFS_ERR_SMALL;
    }
    file_cfg(&fcfg, buffer);
    rc = lfs_file_opencfg(&fs->lfs, &s->file, path, LFS_O_RDONLY, &fcfg);
    if (rc != 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    s->size = (uint32_t)info.size;
    s->pos = 0u;
    s->open = 1;
    *out_size = s->size;
    return KIN_LFS_OK;
}

int kin_lfs_stream_seek(kin_lfs_t *fs, kin_lfs_stream_t *s, uint32_t off) {
    lfs_soff_t pos;
    if (fs == NULL || s == NULL || s->open == 0) {
        return KIN_LFS_ERR_ARG;
    }
    if (off > s->size) {
        return KIN_LFS_ERR_RANGE;
    }
    pos = lfs_file_seek(&fs->lfs, &s->file, (lfs_soff_t)off, LFS_SEEK_SET);
    if (pos < 0) {
        return kin_lfs_status_from_lfs((int)pos);
    }
    s->pos = off;
    return KIN_LFS_OK;
}

int kin_lfs_stream_read(kin_lfs_t *fs, kin_lfs_stream_t *s, uint8_t *out, uint32_t len) {
    int rc;
    if (fs == NULL || s == NULL || s->open == 0 || (out == NULL && len != 0u)) {
        return KIN_LFS_ERR_ARG;
    }
    if (len > s->size - s->pos) {
        return KIN_LFS_ERR_RANGE; /* not one byte written */
    }
    if (len == 0u) {
        return KIN_LFS_OK;
    }
    rc = read_exact(&fs->lfs, &s->file, out, len);
    if (rc < 0) {
        return kin_lfs_status_from_lfs(rc);
    }
    if ((uint32_t)rc != len) {
        return KIN_LFS_ERR_RANGE;
    }
    s->pos += len;
    return KIN_LFS_OK;
}

void kin_lfs_stream_close(kin_lfs_t *fs, kin_lfs_stream_t *s) {
    if (fs == NULL || s == NULL || s->open == 0) {
        return;
    }
    (void)lfs_file_close(&fs->lfs, &s->file);
    s->open = 0;
}
