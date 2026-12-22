/* storage_lfs.h — a littlefs instance on a block device, with no heap.
 *
 * This is the template's write side of persistence: one littlefs image mounted
 * over a block-device vtable that states its own geometry, holding a read-only
 * `/catalog.pica` and an append-only `/user.log`.
 *
 * Why littlefs and not a raw log: power-loss resilience is the feature being
 * bought. littlefs never writes in place — a metadata update is committed as a
 * new entry with a CRC and a sequence number, so a write that dies halfway is
 * discarded on the next mount instead of being reinterpreted. That is the
 * property `src/storage_lfs.c` is tested against in
 * `tests/host/test_storage_powercut.c`, which fails the Nth write of a burst
 * for every N and remounts. Vendored provenance and version: see
 * `third_party/littlefs/README.md`.
 *
 * Heap: off. The vendored copy is compiled with `LFS_NO_MALLOC` and every
 * buffer littlefs would have allocated is declared statically in
 * `src/storage_lfs.c` — the read, program and lookahead caches on the
 * `lfs_config`, and one cache per open file handed to `lfs_file_opencfg`.
 * `lfs_file_open` therefore fails with `LFS_ERR_NOMEM`, which the host test
 * asserts rather than assumes. The static cost is the buffers plus
 * `sizeof(kin_lfs_t)`; `kin_lfs_buffer_bytes()` reports the buffer half at run
 * time and `docs/STORAGE.md` §4 records the measured total.
 *
 * cache_size: derived from the device, not fixed — see the cache section below.
 * The record framing does not depend on it: a framed record is 256 bytes in its
 * own staging buffer, whether the device pages are 256 B or 4 KB.
 *
 * Device model: `kin_blockdev_io_t` is the same shape as the read-only
 * `kin_catalog_io_t` in `catalog_mount.h`, widened with write, erase and a
 * geometry. Nothing here assumes NOR byte-write semantics — a prog is a
 * page-granular write, an erase is `block_size` wide, and the media is free to
 * be eMMC (any-value prog, block erase) or NAND (page prog, block erase).
 * `tests/host/test_storage_lfs.c` supplies the RAM fake; `docs/STORAGE.md`
 * records which media this is for.
 *
 * Not here: the medium. This module is mounted over whatever vtable it is
 * given. `src/storage_emmc.h` binds that vtable to the board's eMMC through the
 * NSX `nsx-emmc` module, discovers the geometry from the medium, and runs the
 * boot-time mount of the catalog (docs/BOOT.md). The production partition
 * layout is still a flashing-tool and linker decision (docs/STORAGE.md §7).
 *
 * Purity: no heap, no float, no RNG, no clock, no stdio. Every output is
 * written into a caller-owned buffer or a caller-owned struct.
 *
 * Instance count: one. The buffers are static because the contract for this
 * stage is "no heap", and a filesystem is a singleton on a device with one
 * flash. Two `kin_lfs_t` values may exist, but only one may be mounted at a
 * time: they share the caches. `kin_lfs_mount` refuses while another instance
 * is mounted (`KIN_LFS_ERR_BUSY`) instead of letting them corrupt each other.
 */
#ifndef AP510_STORAGE_LFS_H
#define AP510_STORAGE_LFS_H

#include <stddef.h>
#include <stdint.h>

#include "lfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- status codes ----
 *
 * Littlefs' own negative codes are translated at the boundary by
 * `kin_lfs_status_from_lfs`; nothing above this module sees an LFS_ERR_*. */
#define KIN_LFS_OK (0)
#define KIN_LFS_ERR_ARG (-1)      /* NULL pointer, NULL callback, bad geometry */
#define KIN_LFS_ERR_GEOMETRY (-2) /* geometry the static caches cannot serve */
#define KIN_LFS_ERR_IO (-3)       /* the device refused a read/write/erase */
#define KIN_LFS_ERR_NOFS (-4)     /* not mounted */
#define KIN_LFS_ERR_BUSY (-5)     /* another kin_lfs_t holds the static caches */
#define KIN_LFS_ERR_READONLY (-6) /* /catalog.pica exists: it is written once */
#define KIN_LFS_ERR_NOENT (-7)    /* no such file */
#define KIN_LFS_ERR_SMALL (-8)    /* caller buffer too small; not one byte written */
#define KIN_LFS_ERR_RANGE (-9)    /* offset/index past the file or committed log */
#define KIN_LFS_ERR_TORN (-10)    /* a record failed its check: absent, not half-valid */
#define KIN_LFS_ERR_FULL (-11)    /* no space left on the device */
#define KIN_LFS_ERR_NOMEM (-12)   /* littlefs asked for a heap buffer; none exists */
#define KIN_LFS_ERR_CORRUPT (-13) /* littlefs refused the image on mount */
#define KIN_LFS_ERR_TYPE (-14)    /* the path exists but is a directory, not a file */

/* Stable name for a status code ("KIN_LFS_ERR_TORN"), for logs and test
 * output. Never NULL. */
const char *kin_lfs_status_name(int status);

/* Translate a littlefs return code into the KIN_LFS_* space. 0 stays 0. */
int kin_lfs_status_from_lfs(int lfs_status);

/* ---- the two files this stage owns ----
 *
 * `/catalog.pica` is written once and never updated: `kin_lfs_catalog_write`
 * refuses a second write with KIN_LFS_ERR_READONLY, and there is no replace or
 * truncate entry point. A new catalog is a new provisioning pass over a
 * formatted device, not an edit — and no such pass ships in this tree yet
 * (docs/BOOT.md §4.1): the write path below is tested by the host suite and
 * called by nothing in the firmware.
 *
 * `/user.log` is append-only: `kin_lfs_log_append` adds one framed record and
 * returns KIN_LFS_OK only after the record is committed. There is no seek, no
 * overwrite and no delete in this API. Records are read back by index from the
 * start. */
#define KIN_LFS_CATALOG_PATH "/catalog.pica"
#define KIN_LFS_LOG_PATH "/user.log"

/* ---- the audio side: one manifest plus a directory of content-addressed files ----
 *
 * `/audio.index` is the device-side half of pica's
 * `fixtures/catalog.assets.json` (kin-engines/pica/docs/AUDIO.md §4): the same
 * ten assets, the same 32-bit ids, the same digests, in 40 bytes per entry so
 * the store can resolve an id without holding a table in RAM and without
 * re-hashing anything on the device. Its layout is pinned in `src/asset_store.h`
 * and written by `tools/kin_provision.py`; nothing else in this tree writes it.
 *
 * `audio/` holds the bytes, named by the FULL digest plus the codec's
 * extension (`audio/<64 lowercase hex>.<ext>`, ADR 0007 §2: mp3, wav, flac,
 * aac, opus, ogg, m4a). The key is the same string on the board's eMMC and on
 * R2 (one key, two media — docs/ASSETS.md §2), so neither side needs a mapping
 * table. The longest name is 6 + 64 + 1 + 4 = 75 bytes, and
 * `KIN_LFS_PATH_MAX` bounds every path this module will build or open.
 *
 * Both are read-only on the device: there is no writer for either, exactly as
 * there is no writer for `/catalog.pica`. Provisioning is a host pass
 * (`tools/kin_provision.py`), not a firmware feature (docs/BOOT.md §4.1). */
#define KIN_LFS_ASSET_INDEX_PATH "/audio.index"
#define KIN_LFS_ASSET_DIR "audio"
#define KIN_LFS_PATH_MAX ((uint32_t)96)

/* ---- /user.log record framing ----
 *
 *   0   u16  magic  KIN_LFS_LOG_MAGIC ('K','L' little-endian)
 *   2   u16  payload length, <= KIN_LFS_LOG_MAX_PAYLOAD
 *   4   u32  CRC-32/IEEE of the payload bytes only
 *   8   ...  payload
 *
 * The header is validated before the length is believed, so a torn tail cannot
 * make the scanner read past the end of the file. A record that fails magic,
 * length or CRC is not exposed at all: `kin_lfs_log_count` stops in front of it
 * and `kin_lfs_log_read` reports KIN_LFS_ERR_RANGE (the file simply ends there)
 * or KIN_LFS_ERR_TORN (bytes are present but they are not a frame) — because
 * the honest answer for "is that record there" is no, not "here is half of
 * it".
 *
 * A framed record is at most 8 + 248 = 256 bytes, and that is the size of the
 * module's own STAGING buffer (KIN_LFS_RECORD_STAGING_SIZE) — deliberately
 * independent of the device's page size and of cache_size. The record is
 * assembled in that buffer and handed to littlefs with one `lfs_file_write`,
 * so the framing above does not move when the geometry does; only how many
 * bytes littlefs gathers before it programs a page does. On any device whose
 * page is 256 B or larger (every device this template targets) a staged record
 * still lands inside one page. */
#define KIN_LFS_LOG_MAGIC ((uint16_t)0x4C4B)
#define KIN_LFS_LOG_HEADER_SIZE ((uint32_t)8)
#define KIN_LFS_LOG_MAX_PAYLOAD ((uint32_t)248)

/* ---- cache_size is derived from the device's page, not fixed ----
 *
 * littlefs' cache_size is the unit it reads, programs and buffers through: it
 * must be a multiple of the page (`read_size` = `prog_size` = `geom.page_size`)
 * and a factor of the block — `lfs.c`, `lfs_init`, three `LFS_ASSERT`s. A fixed
 * 256 satisfied that only for a device whose page divides 256, so a 4 KB-page
 * NAND part — the product media, `docs/STORAGE.md` §2 — was refused at mount
 * for a reason that had nothing to do with the device being unusable.
 *
 * So cache_size = the device's page size, exactly (`kin_lfs_cache_size_for`).
 * Not a whole multiple: a multiple buys nothing the page does not already buy
 * (littlefs still gathers a page's worth before it programs), and it would cost
 * a static buffer per multiple. The record layout no longer depends on
 * cache_size at all — the record has its own staging buffer above — and the
 * file head and commit machinery are page-granular either way.
 *
 * The static caches are sized by KIN_LFS_MAX_PAGE_SIZE, the largest page this
 * build can serve. A device that states a bigger page is KIN_LFS_ERR_GEOMETRY
 * at mount — that is the "cache smaller than a page" refusal littlefs cannot
 * drive — not an LFS_ASSERT halfway through a write. The default is 4096 (the
 * ULP NAND page); the build knob is AP510_LFS_MAX_PAGE_SIZE in `CMakeLists.txt`
 * and `tests/host/CMakeLists.txt`, and a 256-only build pays 1,312 B of statics
 * instead of 16,672 B.
 *
 * A page below the 256-byte staging buffer is legal but not what anything here
 * targets: a record would then span two programs, which costs a little
 * performance and tears nothing (a file's size only moves in a commit). */
#ifndef KIN_LFS_MAX_PAGE_SIZE
#define KIN_LFS_MAX_PAGE_SIZE ((uint32_t)4096)
#endif

/* lookahead_size is a compact bitmap: one bit per block, so 32 B covers 256
 * blocks of allocation search. */
#define KIN_LFS_LOOKAHEAD_SIZE ((uint32_t)32)

/* The staging buffer one framed record is built in, and the size of the static
 * buffer `src/storage_lfs.c` declares for it. Pinned to the framing rule: the
 * wire layout is these 256 bytes and nothing else. */
#define KIN_LFS_RECORD_STAGING_SIZE ((uint32_t)(KIN_LFS_LOG_HEADER_SIZE + KIN_LFS_LOG_MAX_PAYLOAD))

/* cache_size for a device whose page is `page_size` bytes, or 0 when this build
 * cannot serve that page (zero, or larger than KIN_LFS_MAX_PAGE_SIZE). Both the
 * geometry guard and `configure()` call this, so the number that is checked and
 * the number littlefs is given cannot disagree. */
uint32_t kin_lfs_cache_size_for(uint32_t page_size);

/* Total bytes of static buffer `src/storage_lfs.c` reserves for this build's
 * KIN_LFS_MAX_PAGE_SIZE: the four page-sized caches (read, program, and one per
 * open file), the lookahead bitmap, and the record staging buffer. The struct
 * itself is separate: add sizeof(kin_lfs_t). This is the whole static cost, and
 * it grows with the page the build serves, not with the device attached. */
uint32_t kin_lfs_buffer_bytes(void);

/* ---- block device vtable ----
 *
 * read(ctx, addr, out, len): copy `len` bytes at absolute device address
 *   `addr` into `out`. Return 0 on success, nonzero on failure. `addr` and
 *   `len` are always page-aligned; `out` is a cache or a caller buffer.
 * write(ctx, addr, in, len): program `len` bytes at absolute address `addr`.
 *   Page-aligned in both address and length, and the range was erased since
 *   the last erase of that block. Any value may be programmed (this is not a
 *   NOR-only "clear bits" interface). Return 0 on success.
 * erase(ctx, addr, len): erase the range `[addr, addr+len)`. `len` is a whole
 *   number of erase units and the range is block-aligned. A medium whose
 *   controller owns erasure — a managed eMMC — is allowed to report success
 *   without touching the medium; what makes that safe is littlefs' metadata-pair
 *   revision counter, not the erased pattern, and `src/storage_emmc.c` says so
 *   where it implements it (docs/STORAGE.md §7).
 * geom: the four numbers every block device must state, so nothing above this
 *   vtable has to know which media it is talking to.
 * ctx: the device's own handle; this module never inspects it.
 *
 * There is deliberately no `sync` in the vtable: littlefs' own sync hook is a
 * no-op here (`bd_sync` in src/storage_lfs.c), because this is a byte-addressed
 * durable device — a successful write is already on the media. A backend with a
 * write cache must flush it inside `write` before returning, and
 * docs/STORAGE.md §3 says so. */
typedef struct kin_block_geometry {
    uint32_t capacity;   /* bytes addressable through this vtable */
    uint32_t erase_size; /* physical erase granularity, bytes */
    uint32_t block_size; /* logical littlefs block: the unit a file head costs */
    uint32_t page_size;  /* minimum program/read unit, bytes */
} kin_block_geometry_t;

typedef struct kin_blockdev_io {
    int (*read)(void *ctx, uint32_t addr, uint8_t *out, uint32_t len);
    int (*write)(void *ctx, uint32_t addr, const uint8_t *in, uint32_t len);
    int (*erase)(void *ctx, uint32_t addr, uint32_t len);
    kin_block_geometry_t geom;
    void *ctx;
} kin_blockdev_io_t;

/* ---- a mounted filesystem ----
 *
 * `lfs` and `cfg` are public because a caller that needs a littlefs call this
 * API does not wrap (an attribute, a stat, a directory walk) should not have to
 * copy the image out first. The test uses that to prove `lfs_file_open` fails
 * with LFS_ERR_NOMEM under LFS_NO_MALLOC. Everything else goes through the
 * functions below, which is where the frame check and the read-only rule live.
 *
 * Treat `lfs`/`cfg` as borrowed-from-this-module: do not reassign `cfg`, and
 * unmount before releasing the vtable. `io` is a copy of what the caller
 * passed in, so the caller's struct may go out of scope. */
typedef struct kin_lfs {
    lfs_t lfs;
    struct lfs_config cfg;
    kin_blockdev_io_t io;
    int mounted;
    uint32_t mount_count; /* successful mounts, including the one after format */
} kin_lfs_t;

/* ---- lifecycle ---- */

/* Format the device and mount it.
 *
 * littlefs' format erases every block through the vtable, so this is a full
 * provisioning pass and not a cheap operation. On success `fs` is mounted and
 * both files are absent.
 *
 * Geometry is validated first: every field nonzero, capacity a whole number of
 * blocks, page_size a whole divisor of block_size, at least four blocks
 * (littlefs needs room for two metadata pairs and a file), erase_size
 * consistent with block_size, and a page this build's static caches can serve —
 * cache_size is derived from it by `kin_lfs_cache_size_for`, and a page larger
 * than KIN_LFS_MAX_PAGE_SIZE would leave the cache smaller than a page. A
 * device that fails any of that is KIN_LFS_ERR_GEOMETRY, never a crash inside
 * littlefs. */
int kin_lfs_format(kin_lfs_t *fs, kin_blockdev_io_t io);

/* Mount an already-formatted device. Does not format, does not repair: a
 * corrupt image is KIN_LFS_ERR_CORRUPT and the caller decides. This is the
 * call the power-cut test makes after every failed write. */
int kin_lfs_mount(kin_lfs_t *fs, kin_blockdev_io_t io);

/* Unmount. Idempotent, and safe on a never-mounted struct. */
void kin_lfs_unmount(kin_lfs_t *fs);

/* 1 when a filesystem is mounted through `fs`, 0 otherwise. */
int kin_lfs_mounted(const kin_lfs_t *fs);

/* ---- /catalog.pica: written once, then read-only ---- */

/* Write the whole catalog image in one pass.
 *
 * Refuses with KIN_LFS_ERR_READONLY when `/catalog.pica` already exists — that
 * is the read-only rule, enforced against the device's own directory rather
 * than against a flag in RAM, so it survives a remount. A failed write removes
 * the partial file before returning, so a refusal never leaves a short catalog
 * that a later mount would happily open. */
int kin_lfs_catalog_write(kin_lfs_t *fs, const uint8_t *image, uint32_t len);

/* Size of the stored catalog in bytes. KIN_LFS_ERR_NOENT when it was never
 * written. */
int kin_lfs_catalog_size(kin_lfs_t *fs, uint32_t *out_len);

/* Read `len` bytes at catalog offset `off` into `out`. Bounded by the stored
 * size: an offset past the end is KIN_LFS_ERR_RANGE, not a short read. */
int kin_lfs_catalog_read(kin_lfs_t *fs, uint32_t off, uint8_t *out, uint32_t len);

/* ---- /user.log: append-only ---- */

/* Append one record and commit it.
 *
 * Returns only after littlefs has committed the record: KIN_LFS_OK means the
 * record is on the media and will still be there after a power cut, which is
 * what tests/host/test_storage_powercut.c sweeps across every write of a burst.
 *
 * Any failure means the record's presence is UNKNOWN, not that it is absent.
 * The commit can land and the error arrive after it: the power-cut gate measures
 * that at 94 of 918 cut points, where the append returned an error and the
 * record is nevertheless present and whole. A caller that needs exactly-once
 * must therefore key on the record payload, not on the return code.
 *
 * What a failure does guarantee is that the record is never HALF-present: the
 * reader verifies magic, length and CRC on every access, so an incomplete tail
 * is absent rather than partly valid, and `kin_lfs_log_count` stops in front of
 * it (docs/STORAGE.md §6).
 *
 * `len` must be <= KIN_LFS_LOG_MAX_PAYLOAD. */
int kin_lfs_log_append(kin_lfs_t *fs, const uint8_t *payload, uint32_t len);

/* Number of records that verify, from the start of the file. A torn or
 * truncated tail is not counted. */
int kin_lfs_log_count(kin_lfs_t *fs, uint32_t *out_count);

/* Physical size of `/user.log` in bytes, valid records plus any torn tail. May
 * exceed count * framing: that difference is the tail a power cut left behind,
 * which is visible here and refused by `kin_lfs_log_read`. */
int kin_lfs_log_bytes(kin_lfs_t *fs, uint32_t *out_bytes);

/* Read record `index` into `out` (capacity `cap`, length in `out_len`).
 *
 * index >= the verified count is KIN_LFS_ERR_RANGE. `cap` too small is
 * KIN_LFS_ERR_SMALL and writes not one byte, so a caller can size and retry. */
int kin_lfs_log_read(kin_lfs_t *fs, uint32_t index, uint8_t *out, uint32_t cap, uint32_t *out_len);

/* ---- read-only files of arbitrary length, streamed through a caller buffer ----
 *
 * The two files above are fixed by this module's own policy. The audio side
 * needs something different: a file whose name is chosen by the caller, whose
 * length is measured in megabytes, and which is never written on the device.
 * That is what this primitive is for, and it is the only way `src/asset_store.c`
 * touches the media — the store contains no `lfs_*` call at all.
 *
 * No heap: littlefs takes a file's cache from `lfs_file_config.buffer`, and
 * under `LFS_NO_MALLOC` it zips the cache with `memset(cache_size)` on open, so
 * the caller's buffer must be at least one device page — `cache_size`, which is
 * the page (`kin_lfs_cache_size_for`). A smaller buffer is `KIN_LFS_ERR_SMALL`,
 * refused before littlefs can write past it. The size the caller has to supply
 * is `kin_lfs_stream_buffer_bytes`, so no caller has to know the geometry.
 *
 * One stream per caller buffer, by construction: the buffer is the open file's
 * cache. Two concurrent streams need two buffers, and that is the whole RAM
 * cost of reading a megabyte file — there is no read-ahead beyond the page.
 * `pos` is tracked here so a read past the end is a refusal rather than a short
 * read that a decoder would have to interpret. */
typedef struct kin_lfs_stream {
    lfs_file_t file;
    uint32_t size; /* whole file, from the directory entry at open */
    uint32_t pos;  /* next byte to read */
    int open;
} kin_lfs_stream_t;

/* Bytes of caller buffer a stream needs for this mounted image: its
 * `cache_size`, i.e. one device page. 0 when nothing is mounted. */
uint32_t kin_lfs_stream_buffer_bytes(const kin_lfs_t *fs);

/* Size of the file at `path` in bytes, or a refusal: KIN_LFS_ERR_NOENT when
 * there is no such name, KIN_LFS_ERR_TYPE when the name is a directory. Reads
 * the directory entry only — no file data, and no buffer. */
int kin_lfs_file_size(kin_lfs_t *fs, const char *path, uint32_t *out_size);

/* Open `path` read-only, using `buffer` (capacity `cap`) as littlefs' file
 * cache. `cap < cache_size` is KIN_LFS_ERR_SMALL and opens nothing. On success
 * `s` is open, `s->size`/`s->pos` are set and `*out_size` is the file's size.
 * KIN_LFS_ERR_NOENT and KIN_LFS_ERR_TYPE are the same refusals as
 * `kin_lfs_file_size`; a path longer than KIN_LFS_PATH_MAX is
 * KIN_LFS_ERR_ARG. */
int kin_lfs_stream_open(kin_lfs_t *fs, const char *path, kin_lfs_stream_t *s, uint8_t *buffer,
                        uint32_t cap, uint32_t *out_size);

/* Position the next read at `off`. `off > size` is KIN_LFS_ERR_RANGE, so a
 * seek can land on the end but never past it. */
int kin_lfs_stream_seek(kin_lfs_t *fs, kin_lfs_stream_t *s, uint32_t off);

/* Read exactly `len` bytes at the current position into `out`, advanced by
 * `len`. Short of the end is KIN_LFS_ERR_RANGE and writes NOT ONE byte, so a
 * caller that asked for a whole record never gets half of one. */
int kin_lfs_stream_read(kin_lfs_t *fs, kin_lfs_stream_t *s, uint8_t *out, uint32_t len);

/* Close the stream. Idempotent, and safe on a stream that never opened. */
void kin_lfs_stream_close(kin_lfs_t *fs, kin_lfs_stream_t *s);

#ifdef __cplusplus
}
#endif

#endif /* AP510_STORAGE_LFS_H */
