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
 * `audio/<sha256>.<ext>` (ADR 0007 §2 extension set; the shipped fixture is
 * `.mp3`). Nothing here is a pica pack and nothing here is real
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
 *
 * PART B starts from the catalogue that actually ships:
 * tests/host/fixtures/catalog.seed.pack (676,908 B, pica wire v3, sha256
 * a3b960ea...d70b) is mounted through src/catalog_mount.c, a record's 12-byte
 * AUDIO frame is read out of the pack, and the 32-bit id that record declares
 * is the id the store is then asked to resolve. Nothing in part B invents an
 * id: the ten ids, sizes and digests are transcribed from pica's
 * fixtures/catalog.assets.json,
 * and every one of them is re-checked here — against the pack (core vs frame)
 * and against the id rule, id == int(sha256[0:8],16) — before it is used.
 * Three states are then proved on that real id: nothing provisioned
 * (KIN_ASSET_ERR_NO_INDEX), declared but no bytes (KIN_ASSET_ERR_NOENT), and
 * present at the declared size (OK, with 2,109,902 bytes read back byte for
 * byte). The wrong-size refusal is exercised on the same real entry. The
 * manifest the test writes is the 416-byte ten-entry one tools/kin_provision.py
 * writes from the same data (crc 0xC1402DF8).
 */
#include "asset_store.h"
#include "catalog_mount.h"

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
#define MAX_BLOCKS ((uint32_t)1024)

/* Part B's card. The shipped catalogue's assets are 2.1–13.5 MB each, so the
 * audio-carrying test needs a bigger fake than the 256 KiB one above; 4 MiB
 * holds the 416-byte manifest and one 2,109,902-byte asset at the size the
 * manifest declares, which is what "the file is the size it claims" costs. */
#define AUDIO_DEV_BLOCKS ((uint32_t)1024)
#define AUDIO_DEV_BYTES (AUDIO_DEV_BLOCKS * DEV_BLOCK_BYTES)

/* The audio-carrying seed fixture, pinned. sha256 of the committed file:
 * a3b960ea...d70b, a verbatim copy of pica 3.0.0's fixtures/catalog.seed.pack
 * (pica wire v3, single 12-byte AUDIO frame). The size is the pin: a swapped
 * fixture fails here. */
#define AUDIO_PACK_BYTES ((uint32_t)676908)
#define AUDIO_PACK_RECORDS ((uint32_t)10)
#define AUDIO_MANIFEST_ENTRIES ((uint32_t)10)
#define AUDIO_MANIFEST_BYTES                                                                       \
    (KIN_ASSET_INDEX_HEADER_SIZE + KIN_ASSET_INDEX_ENTRY_SIZE * AUDIO_MANIFEST_ENTRIES)
/* The cheapest of the ten records to provision: record 149 / album 16 / "Never
 * Going Back Again", whose asset is 2,109,902 B. Chosen by taking the smallest
 * declared size in the pack, so the test does not depend on which record a
 * re-authoring happens to put first. */
#define AUDIO_TEST_ASSET_ID ((uint32_t)3001496330u)
#define AUDIO_TEST_ASSET_SIZE ((uint32_t)2109902)
#define AUDIO_TEST_ASSET_PATH                                                                      \
    "audio/b2e7330a1d44c60b8192af1b584675b0e734e798670b35f9e765ee30cb7115ba.mp3"
/* The lowest id in the shipped manifest: what a boot verify reports first, and
 * the entry the wrong-size refusal is proved on, because `first_bad_*` names
 * the first entry in ascending id order. */
#define AUDIO_LOWEST_ID ((uint32_t)712310944u)
#define AUDIO_LOWEST_ASSET_PATH                                                                   \
    "audio/2a7500a0cb95bed4a45604662e5c45e483195703cea9856ce68bde8834d3dbc8.mp3"
#define AUDIO_PATTERN_SEED ((uint32_t)0x33u)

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
    uint32_t bytes = blocks * DEV_BLOCK_BYTES;
    memset(d, 0, sizeof(*d));
    memset(mem, 0xFF, (size_t)bytes);
    memset(d->prog_hi, 0, sizeof(d->prog_hi));
    d->mem = mem;
    d->size = bytes;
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
 * mismatch instead of a false pass. `base` lets a page be regenerated at its
 * file offset, so a 2 MB read-back is compared without a second 2 MB buffer. */
static void fill_pattern_at(uint8_t *buf, uint32_t len, uint32_t seed, uint32_t base) {
    uint32_t i;
    for (i = 0; i < len; i++) {
        buf[i] = (uint8_t)((seed + (base + i) * 31u) & 0xFFu);
    }
}

static void fill_pattern(uint8_t *buf, uint32_t len, uint32_t seed) {
    fill_pattern_at(buf, len, seed, 0u);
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

/* ---- part B: the audio-carrying fixture, read the way a device reads it ----
 *
 * The pack is delivered to this test as a read-only device behind
 * kin_catalog_io_t, exactly like the flash it lives on; the container that
 * carries the audio bytes is a separate littlefs image, because the store
 * never reads the pack. The ten entries below are a transcription of
 * kin-engines/pica/fixtures/catalog.assets.json, in ascending id order — the
 * order the format requires and tools/kin_provision.py sorts into. They are
 * checked, not trusted: see the loop in main. */

typedef struct audio_fixture_asset {
    uint32_t id;    /* int(sha256[0:8], 16) */
    uint32_t size;  /* the file's exact byte length */
    const char *sha256;
} audio_fixture_asset_t;

static const audio_fixture_asset_t AUDIO_FIXTURE_ASSETS[AUDIO_MANIFEST_ENTRIES] = {
    {712310944u, 5584814u,
     "2a7500a0cb95bed4a45604662e5c45e483195703cea9856ce68bde8834d3dbc8"},
    {1259070689u, 4115688u,
     "4b0be4e1cfd195d5d1814d815b49f085043bcb853e97d373a1edf0eb8aaf8935"},
    {1453161748u, 4864253u,
     "569d7d14cae19d3aecf5776cdb02167e44a1c38bf85b41b01e8a64d1f5a55dc3"},
    {1493233383u, 4946272u,
     "5900eee7e227883fb72abb3747bd1a58c5c2fa9aaf9837cd5c64eb926e3c6171"},
    {2210869314u, 13461255u,
     "83c730427c604769178f341a9a6ae3d00956d52d46e908769c5a7a3e661f8391"},
    {3001496330u, 2109902u,
     "b2e7330a1d44c60b8192af1b584675b0e734e798670b35f9e765ee30cb7115ba"},
    {3033238804u, 7407116u,
     "b4cb8d142a11cd0530d97de0102f9ea485bad0ee40200076b50d982e1456ee94"},
    {3271561377u, 4558724u,
     "c30010a162356292b66a7d3e52815d2fa883d5da565ab99986c15a044e5eeab9"},
    {3388860100u, 6282388u,
     "c9fde6c404232bcc2eb6d9db1172a88a4611dbe5c75683c7f2b227db9988d927"},
    {4105027732u, 3353330u,
     "f4adc0942f9dd65360518a74d764e78d9a6cec8ef83118b32de3b0a2f3962dd6"},
};

static uint16_t le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* crc32/IEEE, bitwise, the same polynomial tools/kin_provision.py's zlib call
 * uses. Written out here so the golden crc in main is this test's own answer
 * and not a constant copied from the tool. */
static uint32_t crc32_ieee_host(const uint8_t *data, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    uint32_t i;
    uint32_t k;
    for (i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (k = 0; k < 8u; k++) {
            crc = ((crc & 1u) != 0u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

/* A 64-character digest -> its 32 bytes. Returns 0 on anything else. */
static int digest_bytes(const char *hex, uint8_t out[KIN_ASSET_SHA256_BYTES]) {
    uint32_t i;
    for (i = 0; i < KIN_ASSET_SHA256_BYTES; i++) {
        int hi = hex_nibble(hex[i * 2u]);
        int lo = hex_nibble(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            return 0;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (hex[KIN_ASSET_SHA256_BYTES * 2u] == '\0') ? 1 : 0;
}

/* AUDIO.md §4's rule, applied to a digest: int(sha256[0:8], 16). */
static uint32_t digest_id(const uint8_t digest[KIN_ASSET_SHA256_BYTES]) {
    return ((uint32_t)digest[0] << 24) | ((uint32_t)digest[1] << 16) |
           ((uint32_t)digest[2] << 8) | (uint32_t)digest[3];
}

/* The /audio.index bytes for the ten shipped entries, in the pinned layout,
 * byte for byte what tools/kin_provision.py's build_index writes. Returns the
 * crc it stamped into the header. */
static uint32_t build_audio_manifest(uint8_t *out) {
    uint8_t digest[KIN_ASSET_SHA256_BYTES];
    uint32_t crc;
    uint32_t i;
    uint32_t at = KIN_ASSET_INDEX_HEADER_SIZE;

    for (i = 0; i < AUDIO_MANIFEST_ENTRIES; i++) {
        (void)digest_bytes(AUDIO_FIXTURE_ASSETS[i].sha256, digest);
        put32(out + at, AUDIO_FIXTURE_ASSETS[i].id);
        put32(out + at + 4u, AUDIO_FIXTURE_ASSETS[i].size);
        memcpy(out + at + 8u, digest, (size_t)KIN_ASSET_SHA256_BYTES);
        at += KIN_ASSET_INDEX_ENTRY_SIZE;
    }
    crc = crc32_ieee_host(out + KIN_ASSET_INDEX_HEADER_SIZE,
                          KIN_ASSET_INDEX_ENTRY_SIZE * AUDIO_MANIFEST_ENTRIES);
    out[0] = KIN_ASSET_INDEX_MAGIC0;
    out[1] = KIN_ASSET_INDEX_MAGIC1;
    out[2] = KIN_ASSET_INDEX_MAGIC2;
    out[3] = KIN_ASSET_INDEX_MAGIC3;
    put16(out + 4u, KIN_ASSET_INDEX_VERSION);
    put16(out + 6u, (uint16_t)KIN_ASSET_INDEX_ENTRY_SIZE);
    put32(out + 8u, AUDIO_MANIFEST_ENTRIES);
    put32(out + 12u, crc);
    return crc;
}

/* ---- the read-only device the pack is mounted from (host-only) ---- */

typedef struct pack_dev {
    const uint8_t *base;
    uint32_t size;
} pack_dev_t;

static int pack_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
    pack_dev_t *dev = (pack_dev_t *)ctx;
    if (dev == NULL || (out == NULL && len != 0u) || addr > dev->size ||
        len > dev->size - addr) {
        return -1;
    }
    if (len != 0u) {
        memcpy(out, dev->base + addr, (size_t)len);
    }
    return 0;
}

static uint32_t pack_capacity(void *ctx) {
    const pack_dev_t *dev = (const pack_dev_t *)ctx;
    return (dev == NULL) ? 0u : dev->size;
}

static kin_catalog_io_t pack_io(pack_dev_t *dev) {
    kin_catalog_io_t io;
    io.read = pack_read;
    io.capacity = pack_capacity;
    io.ctx = dev;
    return io;
}

static int load_pack(const char *path, uint8_t *dst, uint32_t cap, uint32_t *size_out) {
    FILE *f = fopen(path, "rb");
    long n;
    if (f == NULL) {
        return 0;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        (void)fclose(f);
        return 0;
    }
    n = ftell(f);
    if (n <= 0 || (unsigned long)n > (unsigned long)cap) {
        (void)fclose(f);
        return 0;
    }
    rewind(f);
    if (fread(dst, 1, (size_t)n, f) != (size_t)n) {
        (void)fclose(f);
        return 0;
    }
    (void)fclose(f);
    *size_out = (uint32_t)n;
    return 1;
}

/* What one record says about its audio, read out of the pack: the core's
 * audio_asset (CATALOG.md §6, +30) and the single 12-byte v3 AUDIO frame's
 * parameters (§7.6): codec u16 LE, channels u8, bits_per_sample u8,
 * sample_rate u32 LE, asset u32 LE. `has_frame == 0` with everything else 0 is
 * a record without an AUDIO frame (v3 reads that as MISSING/codec NONE). */
typedef struct rec_audio {
    uint32_t core_asset;
    uint32_t frame_asset;
    uint32_t sample_rate;
    uint16_t frames;
    uint16_t codec;
    uint8_t channels;
    uint8_t bits_per_sample;
    int has_frame;
} rec_audio_t;

static void record_audio(const uint8_t *img, const kin_catalog_t *cat, rec_audio_t *out) {
    uint32_t at;
    uint16_t i;
    memset(out, 0, sizeof(*out));
    if (cat->window_end <= cat->window || cat->window_end - cat->window < 36u) {
        return;
    }
    out->core_asset = le32(img + cat->window + 30u);
    out->frames = le16(img + cat->window + 34u);
    at = cat->window + 36u;
    for (i = 0u; i < out->frames; i++) {
        uint16_t id;
        uint16_t size;
        if (at + 4u > cat->window_end) {
            return;
        }
        id = le16(img + at);
        size = le16(img + at + 2u);
        if (at + 4u + (uint32_t)size > cat->window_end) {
            return;
        }
        if (id == 0x000Au && size == 12u) {
            out->has_frame = 1;
            out->codec = le16(img + at + 4u);
            out->channels = img[at + 6u];
            out->bits_per_sample = img[at + 7u];
            out->sample_rate = le32(img + at + 8u);
            out->frame_asset = le32(img + at + 12u);
        }
        at += 4u + (uint32_t)size;
    }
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

    /* ==== part B: the audio-carrying seed fixture, end to end ====
     *
     * Everything below reads its ids from tests/host/fixtures/catalog.seed.pack
     * — the 676,908 B pica wire v3 pack pica 3.0.0 ships. Part A proved the
     * format against two synthetic digests; this half proves the SAME code
     * resolves a real one, and that the two ways a device can fail to have the
     * bytes are named rather than silent. */
    {
        static uint8_t audio_mem[AUDIO_DEV_BYTES];
        static uint8_t asset_bytes[AUDIO_TEST_ASSET_SIZE];
        static uint8_t pack_bytes[AUDIO_PACK_BYTES];
        static uint8_t manifest[AUDIO_MANIFEST_BYTES];
        static uint8_t expected_page[DEV_PAGE_BYTES];
        ram_disk_t adisk;
        kin_lfs_t afs;
        kin_asset_store_t astore;
        kin_asset_check_t areport;
        kin_asset_t aasset;
        kin_asset_reader_t areader;
        kin_catalog_t cat;
        pack_dev_t adev;
        kin_catalog_row_t row;
        uint8_t title[64];
        uint8_t line[64];
        uint8_t digest[KIN_ASSET_SHA256_BYTES];
        uint32_t pack_size = 0u;
        uint32_t chosen_id = 0u;
        uint32_t chosen_size = 0u;
        uint32_t with_frame = 0u;
        uint32_t non_zero = 0u;
        uint32_t agree = 0u;
        uint32_t mp3_stereo = 0u;
        uint32_t named = 0u;
        uint32_t manifest_crc;
        uint32_t declared = 0u;
        uint32_t off;
        uint32_t i;
        uint32_t k;
        int same = 1;

        /* 1. the fixture is the pinned pack, and the mount accepts it. */
        check(load_pack(CATALOG_SEED_PACK_PATH, pack_bytes, (uint32_t)sizeof(pack_bytes),
                        &pack_size) != 0,
              "the audio fixture is readable");
        printf("asset_store: audio fixture %s, %u bytes (pinned: %u B, sha256 "
               "a3b960ea810391a3520a70cfe535839f783cab0448122f60eb827ded7f62d70b)\n",
               CATALOG_SEED_PACK_PATH, (unsigned)pack_size, (unsigned)AUDIO_PACK_BYTES);
        check(pack_size == AUDIO_PACK_BYTES, "the audio fixture is the pinned 676,908 B pack");
        adev.base = pack_bytes;
        adev.size = pack_size;
        check_status(kin_catalog_mount(pack_io(&adev), 0u, &cat), KIN_CATALOG_OK,
                     "mount the audio fixture through the catalog reader");
        check(cat.record_count == AUDIO_PACK_RECORDS, "the audio fixture carries ten records");
        check(cat.total_size == AUDIO_PACK_BYTES, "its header states its own size");
        printf("asset_store: audio pack mounted: %u records, %u strings, %u art entries\n",
               (unsigned)cat.record_count, (unsigned)cat.string_count,
               (unsigned)cat.art_count);

        /* 2. the ids come out of the pack's AUDIO frames, and they obey the rule
         *    the store will apply: id == int(sha256[0:8],16), non-zero. */
        for (i = 0u; i < cat.record_count; i++) {
            rec_audio_t ra;
            memset(&row, 0, sizeof(row));
            row.title = title;
            row.title_cap = (uint32_t)sizeof(title);
            row.line = line;
            row.line_cap = (uint32_t)sizeof(line);
            check_status(kin_catalog_row_at(&cat, i, &row), KIN_CATALOG_OK,
                         "resolve a record of the audio pack");
            record_audio(pack_bytes, &cat, &ra);
            if (ra.has_frame != 0) {
                with_frame++;
            }
            if (ra.core_asset != 0u) {
                non_zero++;
            }
            if (ra.frame_asset == ra.core_asset) {
                agree++;
            }
            if (ra.codec == 1u && ra.channels == 2u && ra.bits_per_sample == 16u &&
                ra.sample_rate == 44100u) {
                mp3_stereo++;
            }
            /* the transcribed digest must name the id the pack declares */
            {
                uint32_t entry_size = 0u;
                for (k = 0u; k < AUDIO_MANIFEST_ENTRIES; k++) {
                    if (AUDIO_FIXTURE_ASSETS[k].id == ra.core_asset &&
                        digest_bytes(AUDIO_FIXTURE_ASSETS[k].sha256, digest) != 0 &&
                        digest_id(digest) == ra.core_asset) {
                        named++;
                        entry_size = AUDIO_FIXTURE_ASSETS[k].size;
                    }
                }
                /* The record under test is the one whose declared asset is the
                 * smallest of the ten, so the fixture stays affordable (2.1 MB,
                 * not 13.5 MB) without hard-coding which record comes first. */
                if (entry_size != 0u && (chosen_size == 0u || entry_size < chosen_size)) {
                    chosen_id = ra.core_asset;
                    chosen_size = entry_size;
                }
            }
            printf("asset_store: audio rec[%u] record id=%u track=%u codec=%u channels=%u "
                   "rate=%u asset=%u\n",
                   (unsigned)i, (unsigned)row.id, (unsigned)row.track_no,
                   (unsigned)ra.codec, (unsigned)ra.channels, (unsigned)ra.sample_rate,
                   (unsigned)ra.core_asset);
        }
        check(with_frame == AUDIO_PACK_RECORDS, "every record carries an AUDIO frame");
        check(non_zero == AUDIO_PACK_RECORDS, "every record declares a non-zero audio id");
        check(agree == AUDIO_PACK_RECORDS, "the frame's asset equals the core's on all ten");
        check(mp3_stereo == AUDIO_PACK_RECORDS,
              "all ten are MP3 16-bit 44.1 kHz stereo");
        check(named == AUDIO_PACK_RECORDS,
              "every declared id is int(sha256[0:8],16) for the manifest's digest");

        /* Pinned: the smallest of the ten is id 3001496330, 2,109,902 B. */
        printf("asset_store: record under test declares asset %u, %u B, and the manifest "
               "names %s\n",
               (unsigned)chosen_id, (unsigned)chosen_size, AUDIO_TEST_ASSET_PATH);
        check(chosen_id == AUDIO_TEST_ASSET_ID,
              "the smallest declared asset is id 3001496330");
        check(chosen_size == AUDIO_TEST_ASSET_SIZE,
              "the shipped manifest declares 2,109,902 B for that id");

        /* 3. the state before kin_provision.py runs: the pack declares audio,
         *    the card has nothing, and the refusal is a NAME. */
        memset(&afs, 0, sizeof(afs));
        disk_init(&adisk, audio_mem, AUDIO_DEV_BLOCKS);
        mount_disk(&afs, &adisk, 1);
        check_status(kin_asset_store_bind(&astore, &afs, store_buffer, sizeof(store_buffer)),
                     KIN_ASSET_ERR_NO_INDEX,
                     "a pack that declares audio on an unprovisioned card is NO_INDEX");
        printf("asset_store: declared but not provisioned -> %s\n",
               kin_asset_status_name(KIN_ASSET_ERR_NO_INDEX));
        check_status(kin_asset_verify(&astore, &areport), KIN_ASSET_ERR_ARG,
                     "the unbound store still refuses verify with ARG");

        /* 4. the manifest is on the card and none of the bytes are: the pack's
         *    own ten entries, refusing one by one. */
        manifest_crc = build_audio_manifest(manifest);
        check(AUDIO_MANIFEST_BYTES == 416u, "the ten-entry manifest is 416 bytes");
        check(manifest_crc == 0xC1402DF8u,
              "its crc is the one tools/kin_provision.py computes for this manifest");
        check_status(write_file(&afs, "/audio.index", manifest, AUDIO_MANIFEST_BYTES, 1),
                     KIN_LFS_OK, "write the shipped ten-entry /audio.index");
        check_status(kin_asset_store_bind(&astore, &afs, store_buffer, sizeof(store_buffer)),
                     KIN_ASSET_OK, "bind the shipped manifest");
        check_status(kin_asset_manifest_count(&astore, &declared), KIN_ASSET_OK,
                     "manifest count query");
        check(declared == AUDIO_MANIFEST_ENTRIES, "it declares the ten shipped assets");
        check_status(kin_asset_verify(&astore, &areport), KIN_ASSET_OK,
                     "verify completes with nothing provisioned");
        check(areport.checked == AUDIO_MANIFEST_ENTRIES && areport.resolved == 0u,
              "ten declared, none resolved");
        check(areport.first_id == AUDIO_LOWEST_ID, "the lowest declared id is 712310944");
        check(areport.first_bad_id == AUDIO_LOWEST_ID,
              "the first failure is that lowest id");
        check(areport.first_bad_status == KIN_ASSET_ERR_NOENT,
              "declared but absent is NOENT, not a silent zero");
        check_status(kin_asset_lookup(&astore, chosen_id, &aasset), KIN_ASSET_ERR_NOENT,
                     "the record's id refuses with NOENT before provisioning");

        /* 5. provision that one asset at the size the manifest declares. */
        check_status(lfs_mkdir(&afs.lfs, KIN_LFS_ASSET_DIR), 0,
                     "create the audio directory on the second card");
        fill_pattern(asset_bytes, AUDIO_TEST_ASSET_SIZE, AUDIO_PATTERN_SEED);
        check_status(write_file(&afs, AUDIO_TEST_ASSET_PATH, asset_bytes, AUDIO_TEST_ASSET_SIZE, 1),
                     KIN_LFS_OK, "provision the record's asset at its declared size");
        check_status(kin_asset_lookup(&astore, chosen_id, &aasset), KIN_ASSET_OK,
                     "the pack's own id resolves once the bytes are present");
        check(aasset.id == chosen_id, "the resolved id is the one the record declared");
        check(aasset.size == AUDIO_TEST_ASSET_SIZE, "the resolved size is the manifest's");
        check(strcmp(aasset.path, AUDIO_TEST_ASSET_PATH) == 0,
              "the resolved path is audio/<sha256>.mp3 for the record's digest");
        printf("asset_store: %u -> %s (%u B)\n", (unsigned)aasset.id, aasset.path,
               (unsigned)aasset.size);
        check_status(kin_asset_verify(&astore, &areport), KIN_ASSET_OK,
                     "verify after provisioning");
        check(areport.checked == AUDIO_MANIFEST_ENTRIES && areport.resolved == 1u,
              "one of the ten declared assets is provisioned");
        check_status(kin_asset_read_begin(&astore, &aasset, &areader), KIN_ASSET_OK,
                     "open the provisioned asset");
        check(areader.size == AUDIO_TEST_ASSET_SIZE, "the reader reports its declared length");
        off = 0u;
        while (off < AUDIO_TEST_ASSET_SIZE) {
            uint32_t want = AUDIO_TEST_ASSET_SIZE - off;
            if (want > DEV_PAGE_BYTES) {
                want = DEV_PAGE_BYTES;
            }
            rc = kin_asset_read(&astore, &areader, read_buffer, want);
            if (rc != KIN_ASSET_OK) {
                same = 0;
                break;
            }
            fill_pattern_at(expected_page, want, AUDIO_PATTERN_SEED, off);
            if (memcmp(read_buffer, expected_page, (size_t)want) != 0) {
                same = 0;
                break;
            }
            off += want;
        }
        check(same != 0, "2,109,902 bytes read back in page-sized pieces match what was written");
        check(off == AUDIO_TEST_ASSET_SIZE, "the read covered the whole asset");
        kin_asset_read_end(&astore, &areader);

        /* 6. the wrong-size refusal, on real entries of the shipped manifest. */
        check_status(lfs_remove(&afs.lfs, AUDIO_TEST_ASSET_PATH), 0, "remove the provisioned asset");
        check_status(write_file(&afs, AUDIO_TEST_ASSET_PATH, asset_bytes, 0u, 1), KIN_LFS_OK,
                     "provision it as an empty file");
        check_status(kin_asset_lookup(&astore, chosen_id, &aasset), KIN_ASSET_ERR_SIZE,
                     "a zero-byte file where the manifest declares 2.1 MB is SIZE");
        check_status(lfs_remove(&afs.lfs, AUDIO_TEST_ASSET_PATH), 0, "remove the empty file");
        /* The lowest id gets a file, at 1,000 bytes instead of 5,584,814: verify
         * walks in ascending id order, so this is the entry `first_bad_*` names. */
        check_status(write_file(&afs, AUDIO_LOWEST_ASSET_PATH, asset_bytes, 1000u, 1), KIN_LFS_OK,
                     "provision the lowest id as a 1,000-byte file");
        check_status(kin_asset_lookup(&astore, AUDIO_LOWEST_ID, &aasset), KIN_ASSET_ERR_SIZE,
                     "any length but the declared one is SIZE");
        check_status(kin_asset_verify(&astore, &areport), KIN_ASSET_OK, "verify still completes");
        check(areport.resolved == 0u, "no entry resolved at the declared size");
        check(areport.first_bad_id == AUDIO_LOWEST_ID,
              "verify names the lowest id as the first failure");
        check(areport.first_bad_status == KIN_ASSET_ERR_SIZE,
              "and names SIZE for it, not NOENT or silence");
        printf("asset_store: verify on a short file -> id %u %s\n",
               (unsigned)areport.first_bad_id,
               kin_asset_status_name(areport.first_bad_status));

        /* 7. and id 0 against the catalogue that ships: no audio, not asset 0. */
        check_status(kin_asset_lookup(&astore, 0u, &aasset), KIN_ASSET_ERR_ID_ZERO,
                     "id 0 against the shipped manifest is ID_ZERO");

        kin_lfs_unmount(&afs);
        check(adisk.prog_refused == 0u,
              "littlefs never programmed over a programmed block on the second card");
    }

    /* ==== part C: the ADR 0007 §2 extension set on the media ====
     *
     * `/audio.index` carries no extension (the 40-byte entry is frozen), so the
     * store probes the seven allowed extensions in order. Each one resolves to
     * the manifest entry's digest and returns that exact path. */
    {
        static uint8_t ext_mem[DEV_BYTES];
        static uint8_t ext_payload[ASSET_A_SIZE];
        static const char *const exts[] = {"mp3", "wav", "flac", "aac", "opus", "ogg", "m4a"};
        ram_disk_t edisk;
        kin_lfs_t efs;
        kin_asset_store_t estore;
        kin_asset_t easset;
        kin_asset_check_t ereport;
        char path[KIN_ASSET_PATH_MAX + 8];
        uint32_t i;

        check(KIN_ASSET_PATH_MAX == 76u, "the path bound stays 76 bytes");
        check(
            strlen("audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7274a63.flac") +
                    1u ==
                KIN_ASSET_PATH_MAX,
            "the longest allowed key fits KIN_ASSET_PATH_MAX with its NUL");
        memset(&efs, 0, sizeof(efs));
        disk_init(&edisk, ext_mem, DEV_BLOCKS);
        mount_disk(&efs, &edisk, 1);
        check_status(lfs_mkdir(&efs.lfs, KIN_LFS_ASSET_DIR), 0, "create audio dir for ext set");
        check_status(
            write_file(&efs, "/audio.index", GOLDEN_INDEX, (uint32_t)sizeof(GOLDEN_INDEX), 1),
            KIN_LFS_OK, "write the golden manifest for ext set");
        check_status(kin_asset_store_bind(&estore, &efs, store_buffer, sizeof(store_buffer)),
                     KIN_ASSET_OK, "bind the ext-set manifest");
        fill_pattern(ext_payload, ASSET_A_SIZE, 0x33u);

        for (i = 0u; i < sizeof(exts) / sizeof(exts[0]); i++) {
            snprintf(path, sizeof(path),
                     "audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7274a63.%s",
                     exts[i]);
            check_status(write_file(&efs, path, ext_payload, ASSET_A_SIZE, 1), KIN_LFS_OK,
                         "provision asset A under an allowed extension");
            check_status(kin_asset_lookup(&estore, ASSET_A_ID, &easset), KIN_ASSET_OK,
                         "resolve asset A under an allowed extension");
            check(strcmp(easset.path, path) == 0, "the resolved path carries the key's extension");
            check_status(kin_asset_verify(&estore, &ereport), KIN_ASSET_OK,
                         "verify under an allowed extension");
            check(ereport.resolved == 1u && ereport.first_bad_status == KIN_ASSET_ERR_NOENT,
                  "verify resolves the ext-set asset and names the missing one");
            check_status(lfs_remove(&efs.lfs, path), 0, "remove the ext-set asset");
        }

        /* Probe order: with both present, mp3 (codec 1) wins deterministically. */
        check_status(
            write_file(&efs,
                       "audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7274a63.wav",
                       ext_payload, ASSET_A_SIZE, 1),
            KIN_LFS_OK, "write asset A as wav");
        check_status(
            write_file(&efs,
                       "audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7274a63.mp3",
                       ext_payload, ASSET_A_SIZE, 1),
            KIN_LFS_OK, "write asset A as mp3 too");
        check_status(kin_asset_lookup(&estore, ASSET_A_ID, &easset), KIN_ASSET_OK,
                     "resolve with two extensions present");
        check(strstr(easset.path, ".mp3") != NULL, "mp3 is first in the fixed probe order");

        /* A present file of the wrong length is SIZE, exactly as before. */
        check_status(
            lfs_remove(
                &efs.lfs,
                "audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7274a63.mp3"),
            0, "remove the mp3 copy");
        check_status(
            lfs_remove(
                &efs.lfs,
                "audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7274a63.wav"),
            0, "remove the wav copy");
        check_status(
            write_file(&efs,
                       "audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7274a63.wav",
                       ext_payload, 100u, 1),
            KIN_LFS_OK, "write a short wav asset");
        check_status(kin_asset_lookup(&estore, ASSET_A_ID, &easset), KIN_ASSET_ERR_SIZE,
                     "a non-mp3 asset at the wrong length is SIZE");
        check_status(
            lfs_remove(
                &efs.lfs,
                "audio/769b206a3f59eae2ed7455e4a9269121ce20f26534c06e32f9fa6085c7274a63.wav"),
            0, "remove the short wav asset");
        check_status(kin_asset_lookup(&estore, ASSET_A_ID, &easset), KIN_ASSET_ERR_NOENT,
                     "no file under any allowed extension is NOENT");
        kin_lfs_unmount(&efs);
        check(edisk.prog_refused == 0u, "littlefs never programmed over a programmed block");
    }

    printf("asset_store: %d checks, %d failures\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
