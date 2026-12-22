/* asset_store.h — resolve a 32-bit audio asset id to bytes on the eMMC.
 *
 * The pack carries an id and nothing else. `audio_asset` in a record's fixed
 * core (and again in its single 12-byte AUDIO frame) is a `u32`, and pica's rule
 * for that number is a content address: the first four bytes of the audio's
 * sha256, big-endian, with 0 reserved for "no audio"
 * (kin-engines/pica/docs/AUDIO.md §4). The bytes live at
 * `audio/<sha256>.<ext>` — the manifest key, with the extension set by the
 * codec (ADR 0007 §2: mp3→`mp3`, wav→`wav`, flac→`flac`, aac→`aac`,
 * opus→`opus`, vorbis→`ogg`, alac→`m4a`) — the same key on the board's eMMC
 * and on R2, so neither side needs a mapping table (docs/ASSETS.md §2).
 *
 * `/audio.index` carries `{id, size, sha256}` and no extension (the 40-byte
 * entry format is frozen). The store therefore probes the seven allowed
 * extensions in their fixed codec order; the first file present is the asset
 * for that digest, and its length must be the manifest's. A non-MP3 key is
 * provisioned at the manifest's extension and resolved by that probe.
 *
 * An id is 4 bytes and a path is 64 hex characters, so something has to say
 * which path an id names. That something is `/audio.index`, a 40-byte-per-entry
 * manifest provisioned next to the audio (`tools/kin_provision.py`), derived
 * from pica's `fixtures/catalog.assets.json`. This module reads it; it never
 * writes it and never re-hashes a file — the device cannot afford sha256 over
 * 62 MB and does not need to, because the provisioner verified the bytes before
 * they were written (docs/ASSETS.md §3).
 *
 * Layering: nothing here calls littlefs. Storage access is
 * `kin_lfs_file_size` + `kin_lfs_stream_*` from `src/storage_lfs.h`, so the
 * whole module — every refusal, every byte — runs unchanged over the host RAM
 * fake and over the board's eMMC, and there is exactly one place that knows the
 * media's geometry.
 *
 * RAM: a `kin_asset_store_t` is 32 bytes and holds no table. The manifest is
 * read from the image on each lookup (a binary search over sorted entries), so
 * N assets cost N x 40 bytes of *media*, not of SRAM. The one buffer is the
 * caller's: it is littlefs' file cache while a file is open, and its required
 * size is `kin_asset_stream_buffer_bytes()` — one device page (512 B on the
 * eMMC binding). A megabyte-wide asset therefore costs a page to stream.
 *
 * Purity: no heap, no float, no RNG, no clock, no stdio, no libc call. Every
 * output goes into a caller-owned struct or buffer.
 *
 * Refusal is the normal path, not the exception. A record whose id is 0, whose
 * bytes were never provisioned, or whose file is not the size the manifest
 * declared, is a NAMED status here and a refused playback above — never a
 * silent silence and never a halt (docs/ASSETS.md §4).
 */
#ifndef AP510_ASSET_STORE_H
#define AP510_ASSET_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "storage_lfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- status codes ---- */

#define KIN_ASSET_OK (0)
#define KIN_ASSET_ERR_ARG (-1)      /* NULL struct/pointer, or an unbound store */
#define KIN_ASSET_ERR_NOFS (-2)     /* the image is not mounted */
#define KIN_ASSET_ERR_NO_INDEX (-3) /* /audio.index is absent: nothing provisioned */
#define KIN_ASSET_ERR_INDEX (-4)    /* the manifest is not the format below */
#define KIN_ASSET_ERR_ID_ZERO (-5)  /* id 0 means "no audio" (AUDIO.md §4) */
#define KIN_ASSET_ERR_UNKNOWN (-6)  /* the manifest does not name this id */
#define KIN_ASSET_ERR_NOENT (-7)    /* the manifest names bytes the image lacks */
#define KIN_ASSET_ERR_SIZE (-8)     /* stored size != the manifest's size */
#define KIN_ASSET_ERR_BUFFER (-9)   /* caller buffer below one device page */
#define KIN_ASSET_ERR_RANGE (-10)   /* read past the end of the asset */
#define KIN_ASSET_ERR_IO (-11)      /* the device refused a read */

/* Stable name for a status code ("KIN_ASSET_ERR_SIZE"), for logs and test
 * output. Never NULL. */
const char *kin_asset_status_name(int status);

/* ---- /audio.index, the manifest this module reads ----
 *
 * Pinned here because two implementations write and read it:
 * `tools/kin_provision.py` writes it, this module reads it, and
 * `tests/host/test_asset_store.c` holds a byte-exact golden. Little-endian,
 * byte-assembled on the device (no struct is cast over the media).
 *
 *   header, 16 bytes
 *     0  4  magic  'K','A','U','D'          (0x4B 0x41 0x55 0x44)
 *     4  2  version         u16 = 1
 *     6  2  entry_size      u16 = 40
 *     8  4  count           u32, 1..KIN_ASSET_INDEX_MAX_ENTRIES
 *    12  4  crc32           u32 over the entry bytes that follow this header
 *
 *   entry, 40 bytes, `count` of them
 *     0  4  id              u32 = first four sha256 bytes, big-endian
 *     4  4  size            u32, exact byte length of the file
 *     8 32  sha256          the full digest, raw
 *
 * Three rules make the format decidable, and all three are refusals rather
 * than repairs (KIN_ASSET_ERR_INDEX):
 *
 *   1. the file is EXACTLY 16 + 40 * count bytes — no slack, no tail;
 *   2. the crc32 over the entries matches the header's;
 *   3. entries ascend strictly by id, no id is 0, and each entry's id equals
 *      the first four bytes of its own digest, big-endian. Ascending order is
 *      what lets a lookup be a binary search; the id/digest agreement is
 *      AUDIO.md §4's rule, checked on the device instead of trusted from the
 *      host that wrote it.
 *
 * Both media are written by the same tool from the same manifest, so "same key"
 * is a property the provisioner proves before it writes (docs/ASSETS.md §3),
 * not something the device has to re-derive. */
#define KIN_ASSET_INDEX_MAGIC0 ((uint8_t)'K')
#define KIN_ASSET_INDEX_MAGIC1 ((uint8_t)'A')
#define KIN_ASSET_INDEX_MAGIC2 ((uint8_t)'U')
#define KIN_ASSET_INDEX_MAGIC3 ((uint8_t)'D')
#define KIN_ASSET_INDEX_VERSION ((uint16_t)1)
#define KIN_ASSET_INDEX_HEADER_SIZE ((uint32_t)16)
#define KIN_ASSET_INDEX_ENTRY_SIZE ((uint32_t)40)
#define KIN_ASSET_INDEX_MAX_ENTRIES ((uint32_t)512)
#define KIN_ASSET_SHA256_BYTES ((uint32_t)32)

/* "audio/" (6) + 64 hex digits + "." (1) + extension (up to 4: flac/opus)
 * + NUL = 76. Every path this module builds fits; `kin_lfs_stream_open`
 * refuses anything longer. The frozen extension set is the ADR 0007 §2 map. */
#define KIN_ASSET_PATH_MAX ((uint32_t)76)
#define KIN_ASSET_EXT_MAX ((uint32_t)4)
#define KIN_ASSET_DIR_PREFIX "audio/"

/* Compile-time pinning of the wire format: the header and the entry are
 * constants of the format, and a shifted field would be a silent misparse of
 * every image a provisioner wrote. */
_Static_assert(KIN_ASSET_INDEX_HEADER_SIZE == 16u, "audio index header is 16 bytes");
_Static_assert(KIN_ASSET_INDEX_ENTRY_SIZE == 40u, "audio index entry is 40 bytes");
_Static_assert(KIN_ASSET_PATH_MAX == 6u + 64u + 1u + KIN_ASSET_EXT_MAX + 1u,
               "audio path is audio/<64 hex>.<ext> plus NUL (longest ext 4)");

/* ---- the store ----
 *
 * `fs` and `buffer` are borrowed: the store owns nothing. `buffer` must outlive
 * every call and must be at least `kin_asset_stream_buffer_bytes(fs)` bytes; it
 * is littlefs' file cache for whichever file is open, so one buffer serves one
 * open file at a time (the module never holds two open at once).
 *
 * `count` is the manifest entry count validated by `kin_asset_store_bind`, not
 * a copy of the entries: N assets cost N x 40 bytes of media. `bound` is 1 only
 * after a completed bind, so an unbound store refuses rather than reading
 * whatever happens to be in the caller's struct. */
typedef struct kin_asset_store {
    kin_lfs_t *fs;
    uint8_t *buffer;
    uint32_t buffer_bytes;
    uint32_t count;
    int bound;
} kin_asset_store_t;

/* What a resolved id is: the manifest's size and the path to read. `path` is
 * NUL-terminated and is the same key R2 serves (docs/ASSETS.md §2). */
typedef struct kin_asset {
    uint32_t id;
    uint32_t size; /* bytes the manifest declares, and what the file must be */
    char path[KIN_ASSET_PATH_MAX];
} kin_asset_t;

/* The whole-manifest answer `kin_asset_verify` produces.
 *
 * `resolved` is how many entries are present at the declared size; a manifest
 * with 10 entries and 9 resolved is a card that was provisioned and then lost a
 * file, which is exactly the state a boot log has to name instead of hiding.
 * `first_bad_*` identify the first entry that did not resolve, in ascending id
 * order, and are 0/KIN_ASSET_OK when every entry resolved. `first_id` is the
 * lowest id in the manifest, so a caller can resolve one asset without a second
 * pass over the index. */
typedef struct kin_asset_check {
    uint32_t checked;      /* manifest entries examined */
    uint32_t resolved;     /* entries present at the declared size */
    uint32_t first_id;     /* lowest id in the manifest; 0 when count is 0 */
    uint32_t first_bad_id; /* first entry that did not resolve; 0 when all did */
    int first_bad_status;  /* KIN_ASSET_OK, or why that entry failed */
} kin_asset_check_t;

/* A streaming read of one asset. Holds no buffer of its own: it borrows the
 * store's. `size` is the file's size as `read_begin` measured it, `pos` the next
 * byte to hand back. */
typedef struct kin_asset_reader {
    kin_lfs_stream_t stream;
    uint32_t id;
    uint32_t size;
    int open;
} kin_asset_reader_t;

/* Bytes of caller buffer a streaming read needs: the mounted image's
 * `cache_size`, i.e. one device page (512 B on the eMMC binding). 0 when
 * nothing is mounted. This is the size query — an asset's own length is
 * `kin_asset_t.size`. */
uint32_t kin_asset_stream_buffer_bytes(const kin_lfs_t *fs);

/* Bind the store to a mounted image and validate `/audio.index` completely.
 *
 * Validation is the whole manifest, not a header: size against the count, the
 * crc32, ascending ids, no zero id, and every entry's id against its own
 * digest. A manifest that fails any of it is KIN_ASSET_ERR_INDEX and the store
 * stays unbound, so no later call can read a half-valid index. The cost is one
 * pass over 16 + 40N bytes through `buffer` at bind time (400 B for the ten
 * shipped assets) and nothing afterwards but the lookup itself.
 *
 * Refusals: KIN_ASSET_ERR_ARG (NULL, or `buffer` NULL), KIN_ASSET_ERR_NOFS (no
 * image mounted), KIN_ASSET_ERR_BUFFER (`buffer_bytes` below one device page),
 * KIN_ASSET_ERR_NO_INDEX (no `/audio.index`: nothing was provisioned) and
 * KIN_ASSET_ERR_INDEX. */
int kin_asset_store_bind(kin_asset_store_t *store, kin_lfs_t *fs, uint8_t *buffer,
                         uint32_t buffer_bytes);

/* The first store whose bind validated `/audio.index`, or NULL before one has.
 *
 * This is the read-side accessor the boot-bound manifest needs: callers in a
 * different translation unit (the image's decoder) cannot see main.c's static
 * store, and every read/seek below takes a store pointer. Claiming it on the
 * FIRST successful bind keeps the boot store stable when a test or a second
 * reader binds its own store and buffer later; the image binds once, at boot.
 * The pointer is borrowed exactly like `kin_asset_store_t.fs`/`.buffer`.
 */
const kin_asset_store_t *kin_asset_store_boot(void);

/* Manifest entry count, from the bind that validated it. */
int kin_asset_manifest_count(const kin_asset_store_t *store, uint32_t *out_count);

/* Resolve `id` to its file.
 *
 * The lookup is a binary search over the sorted manifest, then a `stat` of the
 * path it names: the media is asked whether the bytes are there, and whether
 * they are the length the manifest declared. Both answers are refusals when
 * they are wrong:
 *
 *   id == 0                          KIN_ASSET_ERR_ID_ZERO   (AUDIO.md §4)
 *   not named by the manifest        KIN_ASSET_ERR_UNKNOWN
 *   named, but no such file          KIN_ASSET_ERR_NOENT
 *   named and present, wrong length  KIN_ASSET_ERR_SIZE
 *
 * On any refusal `out` is written NOT ONE byte, so a caller cannot print a path
 * for an asset that does not exist. */
int kin_asset_lookup(const kin_asset_store_t *store, uint32_t id, kin_asset_t *out);

/* Walk the manifest and resolve every entry, in ascending id order.
 *
 * Boot calls this to state what the card actually holds (docs/BOOT.md §4.2).
 * It reads the index and stats each file; it does not read an asset's bytes and
 * does not hash them — this build has no sha256 and the provisioner already
 * proved the bytes (docs/ASSETS.md §3). The return value is about the walk, not
 * about the entries: KIN_ASSET_OK means the manifest was read to its end, and
 * per-entry verdicts are in `out`. */
int kin_asset_verify(const kin_asset_store_t *store, kin_asset_check_t *out);

/* Start streaming `asset`'s bytes through the store's buffer.
 *
 * Re-checks the size the lookup promised, because this is the call that decides
 * whether a decoder gets bytes at all: a file whose length moved since the
 * lookup is KIN_ASSET_ERR_SIZE here too, not a short read later. KIN_ASSET_ERR_
 * BUFFER means the store's buffer is below one device page; KIN_ASSET_ERR_NOENT
 * that the bytes are gone.
 *
 * Two concurrent readers need two stores (one buffer each) — the buffer IS the
 * open file's cache, and the module never opens two files at once. */
int kin_asset_read_begin(const kin_asset_store_t *store, const kin_asset_t *asset,
                         kin_asset_reader_t *reader);

/* Read exactly `len` bytes into `out`, advancing the reader.
 *
 * `len` past the end is KIN_ASSET_ERR_RANGE with not one byte written; a
 * caller-supplied buffer of `len` is therefore always safe to use afterwards,
 * which is what a decoder wants (a frame, not a short frame). Littlefs may
 * return short reads mid-file, so the loop that makes this exact is
 * `kin_lfs_stream_read`. */
int kin_asset_read(const kin_asset_store_t *store, kin_asset_reader_t *reader, uint8_t *out,
                   uint32_t len);

/* Close the reader. Idempotent, and safe on a reader that never opened. */
void kin_asset_read_end(const kin_asset_store_t *store, kin_asset_reader_t *reader);

#ifdef __cplusplus
}
#endif

#endif /* AP510_ASSET_STORE_H */
