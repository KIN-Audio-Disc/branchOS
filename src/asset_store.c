/* asset_store.c — id -> file, over the littlefs stream primitive.
 *
 * Implements `src/asset_store.h`: the `/audio.index` manifest format, the
 * binary search that resolves a 32-bit id to `audio/<sha256>.<ext>`, the size
 * check against the manifest, and a streaming read through the caller's buffer.
 *
 * The manifest entry carries no extension, so resolution probes the frozen
 * ADR 0007 §2 extension set in codec order (mp3, wav, flac, aac, opus, ogg,
 * m4a) and takes the first file present; the manifest key's extension is
 * where the provisioner put the bytes.
 *
 * No littlefs call appears in this file. Every byte of media comes through
 * `kin_lfs_stream_*` / `kin_lfs_file_size` (src/storage_lfs.c), which is where
 * the block vtable, the geometry and the caches live. That is the reason the
 * same code path is the one the host test drives over a RAM fake and the one the
 * board would drive over eMMC (docs/ASSETS.md §5).
 *
 * Purity, stated so a reviewer can grep for it: no malloc, no float or double,
 * no RNG, no clock read, no stdio, no libc call. Every multi-byte field is
 * assembled byte by byte; no struct is cast over media.
 */
#include "asset_store.h"

/* ---- little-endian assembly (byte by byte; no struct casts) ---- */

static uint16_t rd16(const uint8_t *b) {
    return (uint16_t)((uint16_t)b[0] | (uint16_t)((uint16_t)b[1] << 8));
}

static uint32_t rd32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

/* ---- CRC-32/IEEE, the check the manifest header carries ----
 *
 * Same polynomial, init and xor-out as the catalog image and `/user.log`
 * (docs/STORAGE.md §5): poly 0xEDB88320 reflected, init/xor-out 0xFFFFFFFF, so
 * one host tool can verify every file this tree writes. Bitwise, because a 1 KiB
 * table is flash this device does not spend on a check that runs once per bind. */
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint32_t len) {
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
    return crc;
}

/* ---- the id rule, and the name it produces ----
 *
 * AUDIO.md §4: `asset = int(sha256[0:8], 16)`, i.e. the first four digest bytes
 * read big-endian, with 0 reserved. The path is the FULL digest in lowercase
 * hex plus the codec's extension, because that is the key both media use (one
 * key, two media). The extension set is ADR 0007 §2; order matches the codec
 * enum so a digest has one deterministic probe order. */
static uint32_t id_from_digest(const uint8_t *digest) {
    return ((uint32_t)digest[0] << 24) | ((uint32_t)digest[1] << 16) | ((uint32_t)digest[2] << 8) |
           (uint32_t)digest[3];
}

static const char *const s_asset_exts[] = {"mp3", "wav", "flac", "aac", "opus", "ogg", "m4a"};
#define KIN_ASSET_EXT_COUNT ((uint32_t)(sizeof(s_asset_exts) / sizeof(s_asset_exts[0])))

static int from_lfs(int status);

static void hex_digest(const uint8_t *digest, char *out) {
    static const char digits[16] = {'0', '1', '2', '3', '4', '5', '6', '7',
                                    '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    uint32_t i;
    for (i = 0; i < KIN_ASSET_SHA256_BYTES; i++) {
        out[2u * i] = digits[(digest[i] >> 4) & 0x0Fu];
        out[2u * i + 1u] = digits[digest[i] & 0x0Fu];
    }
    out[2u * KIN_ASSET_SHA256_BYTES] = '\0';
}

/* "audio/" + 64 hex + "." + ext -> KIN_ASSET_PATH_MAX bytes, NUL included. */
static void build_path_ext(const uint8_t *digest, const char *ext, char *out) {
    uint32_t i;
    uint32_t at;
    static const char prefix[] = KIN_ASSET_DIR_PREFIX;
    for (at = 0u; prefix[at] != '\0'; at++) {
        out[at] = prefix[at];
    }
    hex_digest(digest, out + at);
    at += 2u * KIN_ASSET_SHA256_BYTES;
    out[at++] = '.';
    for (i = 0u; ext[i] != '\0'; i++) {
        out[at++] = ext[i];
    }
    out[at] = '\0';
}

/* Resolve a digest to its file by probing the frozen extension set in order.
 *
 * The manifest entry names {id, size, digest} only, so the extension comes
 * from the key on the media. The first file present is this digest's asset;
 * its length must be the manifest's, else SIZE (same rule the MP3-only path
 * had). Returns KIN_ASSET_ERR_NOENT when none of the seven names exists. */
static int resolve_asset_path(const kin_asset_store_t *store, const uint8_t *digest,
                              uint32_t declared_size, char *out_path) {
    char path[KIN_ASSET_PATH_MAX];
    uint32_t i;
    uint32_t j;
    uint32_t stored;
    int rc;

    for (i = 0u; i < KIN_ASSET_EXT_COUNT; i++) {
        build_path_ext(digest, s_asset_exts[i], path);
        rc = kin_lfs_file_size(store->fs, path, &stored);
        if (rc == KIN_LFS_ERR_NOENT || rc == KIN_LFS_ERR_TYPE) {
            continue;
        }
        if (rc != KIN_LFS_OK) {
            return from_lfs(rc);
        }
        if (stored != declared_size) {
            return KIN_ASSET_ERR_SIZE;
        }
        if (out_path != NULL) {
            for (j = 0u; j < KIN_ASSET_PATH_MAX; j++) {
                out_path[j] = path[j];
                if (path[j] == '\0') {
                    break;
                }
            }
        }
        return KIN_ASSET_OK;
    }
    return KIN_ASSET_ERR_NOENT;
}

/* ---- status translation ----
 *
 * One place, so "the card is gone" and "the manifest lies" never collapse into
 * the same number. A directory where a file must be is a manifest problem here:
 * the index named a path, and the image does not hold a file at it. */
static int from_lfs(int status) {
    switch (status) {
    case KIN_LFS_OK:
        return KIN_ASSET_OK;
    case KIN_LFS_ERR_ARG:
        return KIN_ASSET_ERR_ARG;
    case KIN_LFS_ERR_NOFS:
        return KIN_ASSET_ERR_NOFS;
    case KIN_LFS_ERR_SMALL:
        return KIN_ASSET_ERR_BUFFER;
    /* Two LFS failures collapse to one asset failure on purpose: a TYPE mismatch
     * means "this is not the asset you asked for", which is the same answer a
     * caller gets for a missing one. Written as adjacent labels rather than two
     * identical branches, which reads as the single decision it is (and is what
     * clang-tidy's bugprone-branch-clone asks for). */
    case KIN_LFS_ERR_NOENT:
    case KIN_LFS_ERR_TYPE:
        return KIN_ASSET_ERR_NOENT;
    case KIN_LFS_ERR_RANGE:
        return KIN_ASSET_ERR_RANGE;
    default:
        return KIN_ASSET_ERR_IO;
    }
}

const char *kin_asset_status_name(int status) {
    switch (status) {
    case KIN_ASSET_OK:
        return "KIN_ASSET_OK";
    case KIN_ASSET_ERR_ARG:
        return "KIN_ASSET_ERR_ARG";
    case KIN_ASSET_ERR_NOFS:
        return "KIN_ASSET_ERR_NOFS";
    case KIN_ASSET_ERR_NO_INDEX:
        return "KIN_ASSET_ERR_NO_INDEX";
    case KIN_ASSET_ERR_INDEX:
        return "KIN_ASSET_ERR_INDEX";
    case KIN_ASSET_ERR_ID_ZERO:
        return "KIN_ASSET_ERR_ID_ZERO";
    case KIN_ASSET_ERR_UNKNOWN:
        return "KIN_ASSET_ERR_UNKNOWN";
    case KIN_ASSET_ERR_NOENT:
        return "KIN_ASSET_ERR_NOENT";
    case KIN_ASSET_ERR_SIZE:
        return "KIN_ASSET_ERR_SIZE";
    case KIN_ASSET_ERR_BUFFER:
        return "KIN_ASSET_ERR_BUFFER";
    case KIN_ASSET_ERR_RANGE:
        return "KIN_ASSET_ERR_RANGE";
    case KIN_ASSET_ERR_IO:
        return "KIN_ASSET_ERR_IO";
    default:
        return "KIN_ASSET_ERR_UNKNOWN_CODE";
    }
}

uint32_t kin_asset_stream_buffer_bytes(const kin_lfs_t *fs) {
    return kin_lfs_stream_buffer_bytes(fs);
}

/* ---- one manifest entry, read by position ----
 *
 * Opens the index, seeks to the entry and closes again: a lookup reads 40 bytes
 * of a 400-byte file, so the open/close cost dominates and there is nothing
 * worth caching in RAM. The alternative — holding the table — is what this
 * module exists to avoid (the manifest lives on the media, not in .bss). */
static int entry_read(const kin_asset_store_t *store, uint32_t position, uint8_t *entry) {
    kin_lfs_stream_t stream;
    uint32_t size;
    uint32_t at;
    int rc;

    if (position >= store->count) {
        return KIN_ASSET_ERR_RANGE;
    }
    at = KIN_ASSET_INDEX_HEADER_SIZE + KIN_ASSET_INDEX_ENTRY_SIZE * position;
    rc = kin_lfs_stream_open(store->fs, KIN_LFS_ASSET_INDEX_PATH, &stream, store->buffer,
                             store->buffer_bytes, &size);
    if (rc != KIN_LFS_OK) {
        return (rc == KIN_LFS_ERR_NOENT) ? KIN_ASSET_ERR_NO_INDEX : from_lfs(rc);
    }
    rc = kin_lfs_stream_seek(store->fs, &stream, at);
    if (rc == KIN_LFS_OK) {
        rc = kin_lfs_stream_read(store->fs, &stream, entry, KIN_ASSET_INDEX_ENTRY_SIZE);
    }
    kin_lfs_stream_close(store->fs, &stream);
    return from_lfs(rc);
}

int kin_asset_manifest_count(const kin_asset_store_t *store, uint32_t *out_count) {
    if (store == NULL || out_count == NULL || store->bound == 0) {
        return KIN_ASSET_ERR_ARG;
    }
    *out_count = store->count;
    return KIN_ASSET_OK;
}

/* ---- bind: validate the manifest, whole ---- */

/* The boot store claim. First successful bind wins: main.c binds the one
 * mounted image before any reader exists, and a later independent store must
 * not take the decoder's manifest away from it. */
static const kin_asset_store_t *s_boot_store;

const kin_asset_store_t *kin_asset_store_boot(void) {
    return s_boot_store;
}

int kin_asset_store_bind(kin_asset_store_t *store, kin_lfs_t *fs, uint8_t *buffer,
                         uint32_t buffer_bytes) {
    uint8_t header[KIN_ASSET_INDEX_HEADER_SIZE];
    uint8_t entry[KIN_ASSET_INDEX_ENTRY_SIZE];
    kin_lfs_stream_t stream;
    uint32_t size;
    uint32_t count;
    uint32_t i;
    uint32_t crc = 0xFFFFFFFFu;
    uint32_t prev = 0u;
    int rc;

    if (store == NULL || fs == NULL || buffer == NULL) {
        return KIN_ASSET_ERR_ARG;
    }
    store->fs = fs;
    store->buffer = buffer;
    store->buffer_bytes = buffer_bytes;
    store->count = 0u;
    store->bound = 0;

    if (!kin_lfs_mounted(fs)) {
        return KIN_ASSET_ERR_NOFS;
    }
    if (buffer_bytes < kin_lfs_stream_buffer_bytes(fs)) {
        return KIN_ASSET_ERR_BUFFER;
    }

    rc = kin_lfs_stream_open(fs, KIN_LFS_ASSET_INDEX_PATH, &stream, buffer, buffer_bytes, &size);
    if (rc == KIN_LFS_ERR_NOENT) {
        return KIN_ASSET_ERR_NO_INDEX;
    }
    if (rc == KIN_LFS_ERR_TYPE) {
        return KIN_ASSET_ERR_INDEX; /* a directory named /audio.index is not one */
    }
    if (rc != KIN_LFS_OK) {
        return from_lfs(rc);
    }

    rc = kin_lfs_stream_read(fs, &stream, header, KIN_ASSET_INDEX_HEADER_SIZE);
    if (rc != KIN_LFS_OK) {
        kin_lfs_stream_close(fs, &stream);
        return KIN_ASSET_ERR_INDEX;
    }
    count = rd32(&header[8]);
    if (header[0] != KIN_ASSET_INDEX_MAGIC0 || header[1] != KIN_ASSET_INDEX_MAGIC1 ||
        header[2] != KIN_ASSET_INDEX_MAGIC2 || header[3] != KIN_ASSET_INDEX_MAGIC3 ||
        rd16(&header[4]) != KIN_ASSET_INDEX_VERSION ||
        rd16(&header[6]) != KIN_ASSET_INDEX_ENTRY_SIZE || count == 0u ||
        count > KIN_ASSET_INDEX_MAX_ENTRIES) {
        kin_lfs_stream_close(fs, &stream);
        return KIN_ASSET_ERR_INDEX;
    }
    /* The file is exactly its header plus its entries: a tail is as wrong as a
     * short file, because both mean the writer and the reader disagree about
     * the format. */
    if (size != KIN_ASSET_INDEX_HEADER_SIZE + KIN_ASSET_INDEX_ENTRY_SIZE * count) {
        kin_lfs_stream_close(fs, &stream);
        return KIN_ASSET_ERR_INDEX;
    }

    for (i = 0; i < count; i++) {
        uint32_t id;
        rc = kin_lfs_stream_read(fs, &stream, entry, KIN_ASSET_INDEX_ENTRY_SIZE);
        if (rc != KIN_LFS_OK) {
            kin_lfs_stream_close(fs, &stream);
            return KIN_ASSET_ERR_INDEX;
        }
        crc = crc32_update(crc, entry, KIN_ASSET_INDEX_ENTRY_SIZE);
        id = rd32(entry);
        if (id == 0u) {
            kin_lfs_stream_close(fs, &stream);
            return KIN_ASSET_ERR_INDEX; /* "no audio" is not an entry */
        }
        if (i != 0u && id <= prev) {
            kin_lfs_stream_close(fs, &stream);
            return KIN_ASSET_ERR_INDEX; /* strictly ascending: lookup is a search */
        }
        if (id != id_from_digest(&entry[8])) {
            kin_lfs_stream_close(fs, &stream);
            return KIN_ASSET_ERR_INDEX; /* the id is not this digest's first four */
        }
        prev = id;
    }
    kin_lfs_stream_close(fs, &stream);

    if ((crc ^ 0xFFFFFFFFu) != rd32(&header[12])) {
        return KIN_ASSET_ERR_INDEX;
    }

    store->count = count;
    store->bound = 1;
    if (s_boot_store == NULL) {
        s_boot_store = store;
    }
    return KIN_ASSET_OK;
}

/* ---- lookup: sorted manifest, then the media's own answer ---- */

int kin_asset_lookup(const kin_asset_store_t *store, uint32_t id, kin_asset_t *out) {
    uint8_t entry[KIN_ASSET_INDEX_ENTRY_SIZE];
    char path[KIN_ASSET_PATH_MAX];
    uint32_t lo;
    uint32_t hi;
    uint32_t size;
    uint32_t i;
    int rc;

    if (store == NULL || out == NULL || store->bound == 0) {
        return KIN_ASSET_ERR_ARG;
    }
    /* AUDIO.md §4: 0 is "no audio", never an asset. Asking for it is a caller
     * bug with a name, not a file-not-found. */
    if (id == 0u) {
        return KIN_ASSET_ERR_ID_ZERO;
    }

    lo = 0u;
    hi = store->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        uint32_t found;
        rc = entry_read(store, mid, entry);
        if (rc != KIN_ASSET_OK) {
            return rc;
        }
        found = rd32(entry);
        if (found == id) {
            /* Named by the manifest. Whether the bytes are there — and whether
             * they are the length the manifest declared — is the media's
             * answer, asked before anything is promised to a caller. */
            size = rd32(&entry[4]);
            rc = resolve_asset_path(store, &entry[8], size, path);
            if (rc != KIN_ASSET_OK) {
                return rc;
            }
            out->id = id;
            out->size = size;
            for (i = 0u; i < KIN_ASSET_PATH_MAX; i++) {
                out->path[i] = path[i];
                if (path[i] == '\0') {
                    break;
                }
            }
            return KIN_ASSET_OK;
        }
        if (found < id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return KIN_ASSET_ERR_UNKNOWN;
}

/* ---- verify: every entry, in id order ---- */

int kin_asset_verify(const kin_asset_store_t *store, kin_asset_check_t *out) {
    uint8_t entry[KIN_ASSET_INDEX_ENTRY_SIZE];
    kin_lfs_stream_t stream;
    uint32_t size;
    uint32_t i;
    int rc;

    if (store == NULL || out == NULL || store->bound == 0) {
        return KIN_ASSET_ERR_ARG;
    }
    out->checked = 0u;
    out->resolved = 0u;
    out->first_id = 0u;
    out->first_bad_id = 0u;
    out->first_bad_status = KIN_ASSET_OK;

    /* The store's buffer is the open file's cache, so exactly one file is open
     * here. `kin_lfs_file_size` inside the probe is a directory lookup, which
     * uses littlefs' own read cache and not this buffer, so statting inside the
     * walk needs no second buffer and no second pass. */
    rc = kin_lfs_stream_open(store->fs, KIN_LFS_ASSET_INDEX_PATH, &stream, store->buffer,
                             store->buffer_bytes, &size);
    if (rc == KIN_LFS_ERR_NOENT) {
        return KIN_ASSET_ERR_NO_INDEX;
    }
    if (rc != KIN_LFS_OK) {
        return from_lfs(rc);
    }
    rc = kin_lfs_stream_seek(store->fs, &stream, KIN_ASSET_INDEX_HEADER_SIZE);
    if (rc != KIN_LFS_OK) {
        kin_lfs_stream_close(store->fs, &stream);
        return from_lfs(rc);
    }

    for (i = 0; i < store->count; i++) {
        uint32_t id;
        int status;

        rc = kin_lfs_stream_read(store->fs, &stream, entry, KIN_ASSET_INDEX_ENTRY_SIZE);
        if (rc != KIN_LFS_OK) {
            kin_lfs_stream_close(store->fs, &stream);
            return from_lfs(rc);
        }
        id = rd32(entry);
        if (i == 0u) {
            out->first_id = id;
        }
        status = resolve_asset_path(store, &entry[8], rd32(&entry[4]), NULL);

        out->checked++;
        if (status == KIN_ASSET_OK) {
            out->resolved++;
        } else if (out->first_bad_status == KIN_ASSET_OK) {
            out->first_bad_id = id;
            out->first_bad_status = status;
        }
    }
    kin_lfs_stream_close(store->fs, &stream);
    return KIN_ASSET_OK;
}

/* ---- streaming read ---- */

int kin_asset_read_begin(const kin_asset_store_t *store, const kin_asset_t *asset,
                         kin_asset_reader_t *reader) {
    uint32_t size;
    int rc;

    if (store == NULL || asset == NULL || reader == NULL || store->bound == 0) {
        return KIN_ASSET_ERR_ARG;
    }
    reader->open = 0;
    reader->id = asset->id;
    reader->size = 0u;

    rc = kin_lfs_stream_open(store->fs, asset->path, &reader->stream, store->buffer,
                             store->buffer_bytes, &size);
    if (rc == KIN_LFS_ERR_SMALL) {
        return KIN_ASSET_ERR_BUFFER;
    }
    if (rc == KIN_LFS_ERR_NOENT || rc == KIN_LFS_ERR_TYPE) {
        return KIN_ASSET_ERR_NOENT;
    }
    if (rc != KIN_LFS_OK) {
        return from_lfs(rc);
    }
    /* The length the lookup promised is the length the reader gets, or nothing:
     * a decoder that planned around `asset->size` must not be handed a different
     * file. */
    if (size != asset->size) {
        kin_lfs_stream_close(store->fs, &reader->stream);
        return KIN_ASSET_ERR_SIZE;
    }
    reader->size = size;
    reader->open = 1;
    return KIN_ASSET_OK;
}

int kin_asset_read(const kin_asset_store_t *store, kin_asset_reader_t *reader, uint8_t *out,
                   uint32_t len) {
    int rc;

    if (store == NULL || reader == NULL || reader->open == 0 || (out == NULL && len != 0u)) {
        return KIN_ASSET_ERR_ARG;
    }
    if (len > reader->size - reader->stream.pos) {
        return KIN_ASSET_ERR_RANGE; /* not one byte written */
    }
    rc = kin_lfs_stream_read(store->fs, &reader->stream, out, len);
    if (rc == KIN_LFS_ERR_RANGE) {
        return KIN_ASSET_ERR_RANGE;
    }
    if (rc != KIN_LFS_OK) {
        return from_lfs(rc);
    }
    return KIN_ASSET_OK;
}

void kin_asset_read_end(const kin_asset_store_t *store, kin_asset_reader_t *reader) {
    if (store == NULL || reader == NULL || reader->open == 0) {
        return;
    }
    kin_lfs_stream_close(store->fs, &reader->stream);
    reader->open = 0;
}
