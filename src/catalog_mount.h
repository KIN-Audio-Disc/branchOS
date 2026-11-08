/* catalog_mount.h — mount a pica v2 catalog pack behind a storage vtable.
 *
 * This is the template's read side of the catalog: a bounded, windowed loader
 * that opens a pack already sitting in storage and exposes the fields a row
 * draw needs. It holds no pack bytes: `kin_catalog_t` is a handful of offsets
 * plus the caller's vtable, so a 1 MiB image costs ~100 bytes of state, not
 * 1 MiB of RAM.
 *
 * Storage is touched only through `kin_catalog_io_t` — the V1
 * `kin_flash_io_t` shape reduced to the two calls a reader actually makes,
 * `read` and `capacity`. The same mount therefore runs over internal flash,
 * external QSPI and a RAM fake in a host test with no code change and no
 * #ifdef.
 *
 * Purity: no heap, no float, no RNG, no clock, no stdio, no libc call of any
 * kind. Every output is written into a caller-owned struct or a
 * caller-supplied buffer (src/catalog_mount.c).
 *
 * Wire authority: pica's frozen v2 contract (kin-engines/pica/docs/
 * FORMAT_V2.md). This repo never generates a pack — it is produced by pica's
 * packer (docs/CATALOG.md).
 *
 * The constants below mirror pica's header. When the pica submodule is present
 * on the include path the compiler cross-checks every mirrored value, so a
 * change on pica's side is a build failure here and never a silent misparse.
 */
#ifndef AP510_CATALOG_MOUNT_H
#define AP510_CATALOG_MOUNT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- mirrored wire constants (authority: FORMAT_V2.md §2, §6, §7.5) ---- */

#define KIN_CATALOG_MAGIC0 ((uint8_t)'P')
#define KIN_CATALOG_MAGIC1 ((uint8_t)'I')
#define KIN_CATALOG_MAGIC2 ((uint8_t)'C')
#define KIN_CATALOG_MAGIC3 ((uint8_t)'A')

#define KIN_CATALOG_VERSION ((uint16_t)2)
#define KIN_CATALOG_HEADER_SIZE ((uint32_t)48)
#define KIN_CATALOG_CORE_SIZE ((uint32_t)36)
#define KIN_CATALOG_ART_ENTRY_SIZE ((uint32_t)36)
#define KIN_CATALOG_ART_DESC_SIZE ((uint32_t)16)
#define KIN_CATALOG_ART_KIND_COUNT ((uint32_t)2)

/* The string table's own string-id kinds (§5: canonical UTF-8 plus an ASCII
 * fold; fold bytes are all in 0x20..0x7E). */
#define KIN_CATALOG_STRING_CANON ((uint8_t)0)
#define KIN_CATALOG_STRING_FOLD ((uint8_t)1)

#if defined(__has_include)
#if __has_include(<pica/pica.h>)
#include <pica/pica.h>
#define KIN_CATALOG_HAVE_PICA_HEADER 1
/* Cross-check, not a dependency: the mount keeps working without pica's
 * header, and it keeps working against ANY pica revision, because every assert
 * below is guarded by the macro it compares against. It refuses to disagree
 * with whatever pica declares, and stays silent about what pica does not. */
#if defined(PICA_MAGIC0)
_Static_assert(KIN_CATALOG_MAGIC0 == PICA_MAGIC0, "magic byte 0 drifted from pica");
#endif
#if defined(PICA_MAGIC1)
_Static_assert(KIN_CATALOG_MAGIC1 == PICA_MAGIC1, "magic byte 1 drifted from pica");
#endif
#if defined(PICA_MAGIC2)
_Static_assert(KIN_CATALOG_MAGIC2 == PICA_MAGIC2, "magic byte 2 drifted from pica");
#endif
#if defined(PICA_MAGIC3)
_Static_assert(KIN_CATALOG_MAGIC3 == PICA_MAGIC3, "magic byte 3 drifted from pica");
#endif
#if defined(PICA_VERSION)
_Static_assert(KIN_CATALOG_VERSION == PICA_VERSION, "format version drifted from pica");
#endif
#if defined(PICA_HEADER_SIZE)
_Static_assert(KIN_CATALOG_HEADER_SIZE == PICA_HEADER_SIZE, "header size drifted from pica");
#endif
#if defined(PICA_CORE_SIZE)
_Static_assert(KIN_CATALOG_CORE_SIZE == PICA_CORE_SIZE, "record core size drifted from pica");
#endif
/* The release art geometry (FORMAT_V2.md §7.5) is pica's art amendment: it is
 * in pica's working tree, NOT in pica's committed header, which stops at the
 * THUMB frame. Guarded, so a clean pica checkout still cross-checks everything
 * above instead of failing to compile on a macro pica has not committed. */
#if defined(PICA_ART_ENTRY_SIZE)
_Static_assert(KIN_CATALOG_ART_ENTRY_SIZE == PICA_ART_ENTRY_SIZE,
               "art entry size drifted from pica");
#endif
#if defined(PICA_ART_DESC_SIZE)
_Static_assert(KIN_CATALOG_ART_DESC_SIZE == PICA_ART_DESC_SIZE,
               "art descriptor size drifted from pica");
#endif
#if defined(PICA_ART_KIND_COUNT)
_Static_assert(KIN_CATALOG_ART_KIND_COUNT == PICA_ART_KIND_COUNT,
               "art kind count drifted from pica");
#endif
#endif
#endif

/* ---- status codes ---- */

#define KIN_CATALOG_OK (0)
#define KIN_CATALOG_ERR_IO (-1)         /* the device's read returned nonzero */
#define KIN_CATALOG_ERR_ARG (-2)        /* NULL vtable, NULL out, cap != 0 */
#define KIN_CATALOG_ERR_MAGIC (-3)      /* not a pack: magic bytes wrong */
#define KIN_CATALOG_ERR_VERSION (-4)    /* a pack, but not v2 */
#define KIN_CATALOG_ERR_HEADER (-5)     /* header_size/flags/reserved/count lie */
#define KIN_CATALOG_ERR_TRUNCATED (-6)  /* the device is shorter than the image */
#define KIN_CATALOG_ERR_BOUNDS (-7)     /* section offsets out of order or range */
#define KIN_CATALOG_ERR_CRC (-8)        /* header CRC mismatch */
#define KIN_CATALOG_ERR_EMPTY (-9)      /* well-formed, but zero records */
#define KIN_CATALOG_ERR_UNMOUNTED (-10) /* nothing mounted: no record reachable */
#define KIN_CATALOG_ERR_SMALL (-11)     /* caller buffer too small; no partial write */
#define KIN_CATALOG_ERR_MISSING (-12)   /* no such record / string id */

/* Stable name for a status code ("KIN_CATALOG_ERR_MAGIC"), for logs and
 * test output. Never NULL. */
const char *kin_catalog_status_name(int status);

/* ---- storage vtable (the V1 kin_flash_io_t shape, reader subset) ----
 *
 * read(ctx, addr, out, len): copy `len` bytes at absolute device address
 *   `addr` into `out`; return 0 on success, nonzero on failure. `out` is
 *   always a mount-owned stack scratch buffer or a caller buffer.
 * capacity(ctx): total bytes addressable through this device.
 * ctx: the device's own handle; the mount never inspects it.
 *
 * write/erase/erase_size are deliberately absent: the mount is read-only, and
 * a vtable that cannot write is a vtable that cannot corrupt the pack. */
typedef struct kin_catalog_io {
    int (*read)(void *ctx, uint32_t addr, uint8_t *out, uint32_t len);
    uint32_t (*capacity)(void *ctx);
    void *ctx;
} kin_catalog_io_t;

/* ---- a mounted catalog: offsets, not bytes ---- */

typedef struct kin_catalog {
    kin_catalog_io_t io;    /* borrowed; must outlive the mount */
    uint32_t base;          /* image start on the device */
    uint32_t total_size;    /* whole image, from the validated header */
    uint32_t records_off;   /* record section start */
    uint32_t records_bytes; /* record section length */
    uint32_t strings_off;   /* string table start */
    uint32_t strings_bytes; /* string table length (walked, not trusted) */
    uint32_t art_off;       /* release art table start; 0 when the image has none */
    uint32_t art_count;     /* releases carrying art (0 = none) */
    uint32_t record_count;
    uint32_t string_count;
    uint16_t vocab_count;
    uint16_t role_count;
    uint32_t window;     /* record cursor: byte offset of the last resolved record */
    uint32_t window_end; /* ... and the offset just past it (core + frames) */
} kin_catalog_t;

/* Open and validate the pack at device offset `base`.
 *
 * Validated before anything is exposed: magic, version, header size, flags and
 * reserved, header CRC, section ordering, section bounds inside the image, the
 * device's capacity against the declared image size, the string table's own
 * count prefix and entry walk, and the release art table's count against the
 * gap it lives in.
 *
 * On ANY refusal `cat` is left zeroed, so no record is reachable through it —
 * every reader below reports KIN_CATALOG_ERR_UNMOUNTED rather than reading
 * whatever the device happens to hold. On success `*cat` is the mount and the
 * caller owns it (a plain struct; free nothing). */
int kin_catalog_mount(kin_catalog_io_t io, uint32_t base, kin_catalog_t *cat);

/* Zero a mount. Idempotent; safe on a refused mount and on a NULL pointer. */
void kin_catalog_unmount(kin_catalog_t *cat);

/* ---- record rows (FORMAT_V2.md §6) ---- */

/* A row's fixed core plus where to put its text. `title`/`line` are
 * caller-owned buffers: the mount never allocates and never returns a pointer
 * into the pack. Set `title_cap`/`line_cap` to 0 with a NULL buffer to query
 * the lengths (returns KIN_CATALOG_ERR_SMALL and writes both lengths, matching
 * every other accessor in this family).
 *
 * title is the canonical UTF-8 bytes; line is the ASCII FOLD, because the line
 * is what a narrow font blits and folding belongs on the write side. */
typedef struct kin_catalog_row {
    uint32_t id;
    uint32_t album_id;
    uint16_t track_no;
    uint32_t duration_s;
    uint8_t *title;
    uint32_t title_cap;
    uint32_t title_len; /* out */
    uint8_t *line;
    uint32_t line_cap;
    uint32_t line_len; /* out */
} kin_catalog_row_t;

/* Resolve record `index` (0-based, pack order) and fill `row`.
 *
 * Records are variable length, so this walks from the section start: O(index)
 * frame headers, each read individually. Nothing is buffered beyond one 36-byte
 * core, so the cost is bounded by the record section, never by the image.
 * Updates the mount's window to the resolved record's byte extent.
 *
 * KIN_CATALOG_ERR_MISSING for index >= record_count,
 * KIN_CATALOG_ERR_UNMOUNTED when nothing is mounted. */
int kin_catalog_row_at(kin_catalog_t *cat, uint32_t index, kin_catalog_row_t *row);

/* Record 0 — the "what is on this card" row. Same contract as row_at. */
int kin_catalog_first_row(kin_catalog_t *cat, kin_catalog_row_t *row);

/* ---- string table (FORMAT_V2.md §5) ----
 *
 * Bytes of string `sid`, canonical or folded, into `out` (cap `cap`, length in
 * `out_len`). `cap == 0` with a NULL `out` is the length query and returns
 * KIN_CATALOG_ERR_SMALL. A too-small cap writes NOT ONE byte and still reports
 * the needed length, so a caller can size and retry. */
int kin_catalog_string_at(const kin_catalog_t *cat, uint32_t sid, uint8_t kind, uint8_t *out,
                          uint32_t cap, uint32_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* AP510_CATALOG_MOUNT_H */
