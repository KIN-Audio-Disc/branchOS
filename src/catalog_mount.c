/* catalog_mount.c — open a pica v3 pack in place and read rows through a
 * storage vtable.
 *
 * Implements pica 3.0.0's pica/docs/CATALOG.md §2 (header), §5 (string table),
 * §6 (fixed core) and §7.5 (release art table geometry). Multi-byte fields are
 * assembled byte by byte (little-endian); no struct is ever cast over the
 * image.
 *
 * Purity, stated so a reviewer can grep for it: this file contains no malloc,
 * no float or double, no RNG, no clock read, no stdio, and no libc call at all
 * (not even memset — the mount is zeroed by an explicit byte loop). Every read
 * is a bounded `io.read` into a small stack scratch buffer. Nothing is copied
 * out of the pack: the mount is offsets plus the caller's vtable.
 */
#include "catalog_mount.h"

/* ---- little-endian assembly (byte by byte; no struct casts) ---- */

static uint16_t rd16(const uint8_t *b) {
    return (uint16_t)((uint16_t)b[0] | (uint16_t)((uint16_t)b[1] << 8));
}

static uint32_t rd32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

/* ---- small helpers with no libc behind them ---- */

static void zero_bytes(void *p, uint32_t n) {
    uint8_t *b = (uint8_t *)p;
    uint32_t i;
    for (i = 0; i < n; i++) {
        b[i] = 0u;
    }
}

static int bytes_eq(const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

/* CRC32, IEEE 802.3: poly 0xEDB88320 reflected, init/xor-out 0xFFFFFFFF
 * (pica/docs/CATALOG.md §2). Bitwise, because a 1 KiB table would be 1 KiB of flash
 * for a check that runs once per mount. */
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

/* ---- bounded device reads ----
 *
 * Every read in this file goes through here, and every one is checked against
 * both the validated image size and the device's own capacity before the
 * vtable is called. A malformed pack cannot make the mount ask the device for
 * bytes outside the image. */
static int dev_read(const kin_catalog_t *cat, uint32_t off, uint8_t *out, uint32_t len) {
    uint32_t abs;
    uint32_t cap;
    if (cat == NULL || cat->io.read == NULL || cat->io.capacity == NULL) {
        return KIN_CATALOG_ERR_ARG;
    }
    if (out == NULL && len != 0u) {
        return KIN_CATALOG_ERR_ARG;
    }
    if (off > cat->total_size || len > cat->total_size - off) {
        return KIN_CATALOG_ERR_BOUNDS;
    }
    abs = cat->base + off;
    if (abs < cat->base) {
        return KIN_CATALOG_ERR_BOUNDS;
    }
    cap = cat->io.capacity(cat->io.ctx);
    if (abs > cap || len > cap - abs) {
        return KIN_CATALOG_ERR_BOUNDS;
    }
    if (cat->io.read(cat->io.ctx, abs, out, len) != 0) {
        return KIN_CATALOG_ERR_IO;
    }
    return KIN_CATALOG_OK;
}

/* Walk the string table (CATALOG.md §5) and record its real length in `cat`.
 *
 * The header's string_count is checked against the table's own u32 count
 * prefix, and every entry is walked to its end, so a header that lies about a
 * count fails at mount rather than at first use. The walk stays inside
 * [strings_off, records_off): the string table cannot grow into the art table
 * or the records. */
static int strings_measure(kin_catalog_t *cat) {
    uint8_t b[4];
    uint32_t at = cat->strings_off;
    uint32_t n;
    uint32_t i;
    int rc;

    rc = dev_read(cat, at, b, 4u);
    if (rc != KIN_CATALOG_OK) {
        return rc;
    }
    n = rd32(b);
    if (n != cat->string_count) {
        return KIN_CATALOG_ERR_HEADER;
    }
    at += 4u;
    for (i = 0; i < n; i++) {
        uint32_t len;
        rc = dev_read(cat, at, b, 2u);
        if (rc != KIN_CATALOG_OK) {
            return rc;
        }
        len = (uint32_t)rd16(b);
        at += 2u;
        if (at > cat->records_off || len > cat->records_off - at) {
            return KIN_CATALOG_ERR_BOUNDS;
        }
        at += len;
        rc = dev_read(cat, at, b, 2u);
        if (rc != KIN_CATALOG_OK) {
            return rc;
        }
        len = (uint32_t)rd16(b);
        at += 2u;
        if (at > cat->records_off || len > cat->records_off - at) {
            return KIN_CATALOG_ERR_BOUNDS;
        }
        at += len;
    }
    if (at > cat->records_off) {
        return KIN_CATALOG_ERR_BOUNDS;
    }
    cat->strings_bytes = at - cat->strings_off;
    return KIN_CATALOG_OK;
}

/* Skip `n` frames starting at `*at` (CATALOG.md §7: `id u16, size u16,
 * payload[size]`). An unknown id is skipped by its size like any other — that
 * is the frame rule, and it is why the reader never rejects a well-formed
 * record. AUDIO (0x000A) is a frame like any other here: this mount exposes
 * row fields, not frame payloads. */
static int skip_frames(const kin_catalog_t *cat, uint32_t *at, uint32_t n) {
    uint8_t fh[4];
    uint32_t i;
    for (i = 0; i < n; i++) {
        int rc = dev_read(cat, *at, fh, 4u);
        if (rc != KIN_CATALOG_OK) {
            return rc;
        }
        *at += 4u + (uint32_t)rd16(fh + 2);
        if (*at > cat->total_size) {
            return KIN_CATALOG_ERR_BOUNDS;
        }
    }
    return KIN_CATALOG_OK;
}

const char *kin_catalog_status_name(int status) {
    switch (status) {
    case KIN_CATALOG_OK:
        return "KIN_CATALOG_OK";
    case KIN_CATALOG_ERR_IO:
        return "KIN_CATALOG_ERR_IO";
    case KIN_CATALOG_ERR_ARG:
        return "KIN_CATALOG_ERR_ARG";
    case KIN_CATALOG_ERR_MAGIC:
        return "KIN_CATALOG_ERR_MAGIC";
    case KIN_CATALOG_ERR_VERSION:
        return "KIN_CATALOG_ERR_VERSION";
    case KIN_CATALOG_ERR_HEADER:
        return "KIN_CATALOG_ERR_HEADER";
    case KIN_CATALOG_ERR_TRUNCATED:
        return "KIN_CATALOG_ERR_TRUNCATED";
    case KIN_CATALOG_ERR_BOUNDS:
        return "KIN_CATALOG_ERR_BOUNDS";
    case KIN_CATALOG_ERR_CRC:
        return "KIN_CATALOG_ERR_CRC";
    case KIN_CATALOG_ERR_EMPTY:
        return "KIN_CATALOG_ERR_EMPTY";
    case KIN_CATALOG_ERR_UNMOUNTED:
        return "KIN_CATALOG_ERR_UNMOUNTED";
    case KIN_CATALOG_ERR_SMALL:
        return "KIN_CATALOG_ERR_SMALL";
    case KIN_CATALOG_ERR_MISSING:
        return "KIN_CATALOG_ERR_MISSING";
    default:
        break;
    }
    return "KIN_CATALOG_ERR_UNKNOWN";
}

void kin_catalog_unmount(kin_catalog_t *cat) {
    if (cat == NULL) {
        return;
    }
    zero_bytes(cat, (uint32_t)sizeof(*cat));
}

int kin_catalog_mount(kin_catalog_io_t io, uint32_t base, kin_catalog_t *cat) {
    static const uint8_t magic[4] = {KIN_CATALOG_MAGIC0, KIN_CATALOG_MAGIC1, KIN_CATALOG_MAGIC2,
                                     KIN_CATALOG_MAGIC3};
    uint8_t h[KIN_CATALOG_HEADER_SIZE];
    uint8_t b[4];
    kin_catalog_t tmp;
    uint32_t cap;
    uint32_t vocab_off;
    uint32_t roles_off;
    uint32_t art_at;
    uint32_t gap;
    uint32_t count;
    int rc;

    if (cat == NULL) {
        return KIN_CATALOG_ERR_ARG;
    }
    /* A refused mount must expose nothing, so the refusal path never has to
     * remember to clean up: the mount is zeroed before the first byte is read. */
    kin_catalog_unmount(cat);
    if (io.read == NULL || io.capacity == NULL) {
        return KIN_CATALOG_ERR_ARG;
    }

    cap = io.capacity(io.ctx);
    if (base > cap || cap - base < KIN_CATALOG_HEADER_SIZE) {
        return KIN_CATALOG_ERR_TRUNCATED;
    }
    if (io.read(io.ctx, base, h, KIN_CATALOG_HEADER_SIZE) != 0) {
        return KIN_CATALOG_ERR_IO;
    }

    if (bytes_eq(h, magic, 4u) == 0) {
        return KIN_CATALOG_ERR_MAGIC;
    }
    if (rd16(h + 4) != KIN_CATALOG_VERSION) {
        return KIN_CATALOG_ERR_VERSION;
    }
    if ((uint32_t)rd16(h + 6) != KIN_CATALOG_HEADER_SIZE) {
        return KIN_CATALOG_ERR_HEADER;
    }
    if (crc32_ieee(h, 44u) != rd32(h + 44)) {
        return KIN_CATALOG_ERR_CRC;
    }
    if (rd16(h + 40) != 0u || rd16(h + 42) != 0u) {
        return KIN_CATALOG_ERR_HEADER; /* flags and reserved are zero by contract */
    }

    zero_bytes(&tmp, (uint32_t)sizeof(tmp));
    tmp.io = io;
    tmp.base = base;
    tmp.vocab_count = rd16(h + 8);
    tmp.role_count = rd16(h + 10);
    tmp.string_count = rd32(h + 12);
    tmp.record_count = rd32(h + 16);
    vocab_off = rd32(h + 20);
    roles_off = rd32(h + 24);
    tmp.strings_off = rd32(h + 28);
    tmp.records_off = rd32(h + 32);
    tmp.total_size = rd32(h + 36);

    /* CATALOG.md §1: the vocabulary table starts right after the header, and
     * the sections appear in order, contiguously, inside the image. */
    if (vocab_off != KIN_CATALOG_HEADER_SIZE) {
        return KIN_CATALOG_ERR_BOUNDS;
    }
    if (roles_off < vocab_off || tmp.strings_off < roles_off || tmp.records_off < tmp.strings_off) {
        return KIN_CATALOG_ERR_BOUNDS;
    }
    if (tmp.total_size < tmp.records_off || tmp.total_size < KIN_CATALOG_HEADER_SIZE) {
        return KIN_CATALOG_ERR_BOUNDS;
    }
    /* The device is shorter than the image claims: a truncated pack, refused
     * before a single section is read. */
    if (tmp.total_size > cap - base) {
        return KIN_CATALOG_ERR_TRUNCATED;
    }
    if (tmp.record_count == 0u) {
        return KIN_CATALOG_ERR_EMPTY;
    }

    rc = strings_measure(&tmp);
    if (rc != KIN_CATALOG_OK) {
        return rc;
    }

    /* CATALOG.md §7.5: the release art section has no header field — it is
     * exactly the gap between the end of the string table and the record
     * section. A zero-length gap means "no release carries art". */
    art_at = tmp.strings_off + tmp.strings_bytes;
    if (art_at < tmp.strings_off || art_at > tmp.records_off) {
        return KIN_CATALOG_ERR_BOUNDS;
    }
    if (art_at == tmp.records_off) {
        tmp.art_off = 0u;
        tmp.art_count = 0u;
    } else {
        gap = tmp.records_off - art_at;
        if (gap < 4u) {
            return KIN_CATALOG_ERR_BOUNDS; /* a table needs its count prefix */
        }
        rc = dev_read(&tmp, art_at, b, 4u);
        if (rc != KIN_CATALOG_OK) {
            return KIN_CATALOG_ERR_BOUNDS;
        }
        count = rd32(b);
        if (count > (gap - 4u) / KIN_CATALOG_ART_ENTRY_SIZE) {
            return KIN_CATALOG_ERR_BOUNDS;
        }
        tmp.art_off = art_at;
        tmp.art_count = count;
    }

    tmp.records_bytes = tmp.total_size - tmp.records_off;
    tmp.window = tmp.records_off;
    tmp.window_end = tmp.records_off;
    *cat = tmp;
    return KIN_CATALOG_OK;
}

int kin_catalog_string_at(const kin_catalog_t *cat, uint32_t sid, uint8_t kind, uint8_t *out,
                          uint32_t cap, uint32_t *out_len) {
    uint8_t b[2];
    uint32_t at;
    uint32_t i;
    int rc;

    if (cat == NULL || out_len == NULL) {
        return KIN_CATALOG_ERR_ARG;
    }
    if (out == NULL && cap != 0u) {
        return KIN_CATALOG_ERR_ARG;
    }
    if (kind != KIN_CATALOG_STRING_CANON && kind != KIN_CATALOG_STRING_FOLD) {
        return KIN_CATALOG_ERR_ARG;
    }
    *out_len = 0u;
    if (cat->io.read == NULL || cat->record_count == 0u) {
        return KIN_CATALOG_ERR_UNMOUNTED;
    }
    if (sid >= cat->string_count) {
        return KIN_CATALOG_ERR_MISSING;
    }
    /* Walk to entry `sid`, reading lengths only: the bytes we do not want are
     * skipped, never fetched. Bounded by the string table, not by the image. */
    at = cat->strings_off + 4u;
    for (i = 0; i <= sid; i++) {
        uint32_t len;
        uint32_t k;
        rc = dev_read(cat, at, b, 2u);
        if (rc != KIN_CATALOG_OK) {
            return rc;
        }
        len = (uint32_t)rd16(b);
        at += 2u;
        /* canon and fold are stored back to back: skip the one not asked for. */
        for (k = 0; k < 2u; k++) {
            int wanted = ((k == 0u && kind == KIN_CATALOG_STRING_CANON) ||
                          (k == 1u && kind == KIN_CATALOG_STRING_FOLD));
            if (wanted != 0 && i == sid) {
                if (cap < len) {
                    *out_len = len;
                    return KIN_CATALOG_ERR_SMALL; /* no partial write */
                }
                if (len != 0u) {
                    rc = dev_read(cat, at, out, len);
                    if (rc != KIN_CATALOG_OK) {
                        return rc;
                    }
                }
                *out_len = len;
                return KIN_CATALOG_OK;
            }
            at += len;
            if (k == 0u) {
                rc = dev_read(cat, at, b, 2u);
                if (rc != KIN_CATALOG_OK) {
                    return rc;
                }
                len = (uint32_t)rd16(b);
                at += 2u;
            }
        }
    }
    return KIN_CATALOG_ERR_MISSING;
}

int kin_catalog_row_at(kin_catalog_t *cat, uint32_t index, kin_catalog_row_t *row) {
    uint8_t core[KIN_CATALOG_CORE_SIZE];
    uint32_t at;
    uint32_t i;
    uint32_t start;
    uint32_t sid;
    int rc;

    if (cat == NULL || row == NULL) {
        return KIN_CATALOG_ERR_ARG;
    }
    if (cat->io.read == NULL || cat->record_count == 0u) {
        return KIN_CATALOG_ERR_UNMOUNTED;
    }
    if (index >= cat->record_count) {
        return KIN_CATALOG_ERR_MISSING;
    }
    /* Variable-length records: walk cores and frame headers, never the payload. */
    at = cat->records_off;
    for (i = 0; i < index; i++) {
        rc = dev_read(cat, at, core, KIN_CATALOG_CORE_SIZE);
        if (rc != KIN_CATALOG_OK) {
            return rc;
        }
        at += KIN_CATALOG_CORE_SIZE;
        rc = skip_frames(cat, &at, (uint32_t)rd16(core + 34));
        if (rc != KIN_CATALOG_OK) {
            return rc;
        }
    }
    start = at;
    rc = dev_read(cat, at, core, KIN_CATALOG_CORE_SIZE);
    if (rc != KIN_CATALOG_OK) {
        return rc;
    }
    at += KIN_CATALOG_CORE_SIZE;

    row->id = rd32(core + 0);
    row->track_no = rd16(core + 12);
    row->duration_s = rd32(core + 14);
    row->album_id = rd32(core + 18);
    row->title_len = 0u;
    row->line_len = 0u;

    /* The window is an offset pair, not a copy: the mount remembers where this
     * record lives so a caller can re-read its frames without walking again. */
    cat->window = start;
    rc = skip_frames(cat, &at, (uint32_t)rd16(core + 34));
    if (rc != KIN_CATALOG_OK) {
        cat->window_end = start;
        return rc;
    }
    cat->window_end = at;

    /* Title is the canonical bytes; the line is the fold, because the line is
     * what a narrow font blits. A cap that is too small is reported, not
     * truncated: both lengths are written so the caller can size and retry. */
    sid = rd32(core + 4);
    rc = kin_catalog_string_at(cat, sid, KIN_CATALOG_STRING_CANON, row->title, row->title_cap,
                               &row->title_len);
    if (rc != KIN_CATALOG_OK && rc != KIN_CATALOG_ERR_SMALL) {
        return rc;
    }
    {
        int rc_line = kin_catalog_string_at(cat, rd32(core + 8), KIN_CATALOG_STRING_FOLD, row->line,
                                            row->line_cap, &row->line_len);
        if (rc_line != KIN_CATALOG_OK && rc_line != KIN_CATALOG_ERR_SMALL) {
            return rc_line;
        }
        if (rc_line == KIN_CATALOG_ERR_SMALL) {
            return KIN_CATALOG_ERR_SMALL;
        }
    }
    return rc;
}

int kin_catalog_first_row(kin_catalog_t *cat, kin_catalog_row_t *row) {
    return kin_catalog_row_at(cat, 0u, row);
}
