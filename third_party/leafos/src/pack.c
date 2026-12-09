/* pack.c — the mounted catalog: a pica v2 pack in caller-owned memory.
 *
 * THE ONE FILE THAT KNOWS pica. Everything a draw reads comes back through
 * pica's reader (pica_open, pica_record_at, pica_string_fold,
 * pica_release_art_at) over a READ-ONLY memory vtable, so there is exactly one
 * parser for the wire and it is the pin's. leafos_pack.h is the contract; this
 * file is the adapter and the two draw sites (tile, medallion).
 *
 * WINDOW, NOT A COPY. The shipped pack is 1.1 MB and this core's arena
 * headroom is under 9 KB after the mount, so nothing is copied in: the mount
 * reads the header and the folded-name tables (it has to — pica sizes every
 * section before it trusts an offset), the release list is 16 x 76 B, and a
 * draw reads the one artefact it is about to paint. io_read refuses any offset
 * outside [0, len), so a short window is a named refusal at mount, never a
 * read of a neighbour's bytes.
 *
 * ONE DECODE SCRATCH, ONE TILE. pica_release_art_at copies a whole artefact
 * into the buffer it is handed, so the TILE (52x52 RGB444 = 5,408 B) lands in
 * g_art, a module-static buffer that is NOT state: pica fills it immediately
 * before the code that reads it, every refusal path returns before a single
 * byte of it is looked at, and no entry point hands a pointer into it to
 * anyone. The MEDALLION (61,952 B — five times the arena's free headroom) is
 * NOT copied here: it is read straight into the arena's own medallion
 * snapshot, which is where the reader wants those bytes anyway, so the one
 * surface the art is painted from is also the surface pica fills. Two cores
 * in one process therefore cannot observe each other through either buffer —
 * the determinism rule (AGENTS.md §2) is about state, and both the mount and
 * the snapshot live per-core in the arena (leafos_core.h lk_med_small,
 * lk_pack_mem).
 *
 * DITHER AT BLIT, ONCE. The wire is RGB444, undithered, `(r << 8) | (g << 4) |
 * b` as u16 LE (pica/docs/FORMAT_V2.md §7.5, docs/ART.md). The tile is
 * quantised per pixel with the frame writer's own ordered dither
 * (lk_color_quant_px) at its PANEL coordinate, so the pattern is the frame's,
 * not the pack's. The medallion's wire bytes ARE the medallion snapshot at its
 * own 176x176 resolution, undithered and at the wire's own RGB444 — one
 * snapshot format, one sampler, and not one pixel re-encoded on the way in —
 * and the lk_radial_blit_medallion walk (formerly radial.c, now in
 * components/medallion.c) quantises it at the DESTINATION pixel after the
 * inverse rotation, so the
 * Bayer phase is the panel's there too (the host-bound cover takes the same
 * path: draw.c lk_cover_resample stores RGB444, the same walk dithers).
 * Neither path scales anything: pica's reader has no scaler and neither does
 * this file, so a size either exists on the wire or is not drawn (FORMAT_V2
 * §8).
 *
 * REFUSALS WRITE NOTHING. The mount stages pica's catalog, this core's
 * read-only window and its counters in THIS core's pack window, validates the
 * whole release list into that window, and only then fills P(c) — so a
 * refused mount leaves the previous one (or the unmounted core) exactly as it
 * was. A 96 B catalog copy is small enough to hold across the ledger pass; a
 * 3,048 B static state is not a stage and is gone. Every refusal has a code
 * and a word (lk_pack_status_name).
 *
 * Integer-only, no heap, no float, no RNG, no clock.
 */
#include "leafos_core.h"

#include "leafos_pack.h"

/* leafos_image.h: the wire art is an lk_image handle over g_art — the class
 * owns the RGB444 expansion (lk_image_at) and the single destination-pixel
 * quantise (lk_image_draw), so this file has no second copy of either. */
#include "leafos_image.h"

/* radial.h: the medallion rotation walk (lk_radial_blit_medallion) lives
 * there, and it is the same walk the host-bound cover takes. */
#include "radial.h"

#include "pica/pica.h"

/* weaver — the pin's playback queue. The transport's ORDER and the four repeat
 * modes are the pin's contract (weaver/docs/FORMAT.md), never a second
 * implementation here; this file adapts it to the mounted catalog and to
 * PLAYING's next/prev. weaver includes pica/pica.h itself, which is why this
 * stays the one TU that owns both engines (leafos_pack.h). */
#include "weaver/weaver.h"

/* The art kinds are pica's numbers, restated in the header so the public
 * contract needs no pica include. A pin that renumbers them fails here. */
_Static_assert((int)LK_PACK_ART_MEDALLION == (int)PICA_ART_MEDALLION,
               "pack: MEDALLION kind is pica's");
_Static_assert((int)LK_PACK_ART_TILE == (int)PICA_ART_TILE,
               "pack: TILE kind is pica's");

/* THE TRANSPORT IS THE PIN'S QUEUE, AT THE PIN'S SIZE. A weaver entry is 6
 * bytes and the whole queue 460 (weaver.h pins both), so a pin that grows one
 * fails here rather than silently eating the arena's tail. The alignment
 * matters for the same reason the mount's does: the region is 8-aligned.
 *
 * AND IT IS NOT IN THE SAVE BLOB. LK_SAVE_LEN is the payload's length (32 B,
 * 46 with head and crc); a queue is state a mount re-derives, not a setting a
 * resume replays, and the LK01 layout is frozen. This assert is the tripwire
 * for the next person who reaches for "just persist the track". */
_Static_assert(sizeof(weaver_queue_t) == 460u,
               "pack: the transport queue is weaver's 460 bytes");
_Static_assert(_Alignof(weaver_queue_t) <= 4u,
               "pack: the arena tail is 8-aligned, so the queue's 4 is met");
_Static_assert(sizeof(weaver_queue_t) <= 512u,
               "pack: the queue fits the room LK_PACK_ARENA_BYTES was raised by");
_Static_assert(LK_SAVE_LEN == 32u,
               "pack: the LK01 payload is still 32 B (46 with head + crc) — "
               "the queue must never add a byte to it");

/* The three repeat modes are weaver's numbers, restated in leafos_core.h so the
 * public header needs no weaver include. A pin that renumbers one fails here. */
_Static_assert((int)LK_QUEUE_REPEAT_OFF == (int)WEAVER_REPEAT_OFF,
               "pack: repeat OFF is weaver's");
_Static_assert((int)LK_QUEUE_REPEAT_ALL == (int)WEAVER_REPEAT_ALL,
               "pack: repeat ALL is weaver's");
_Static_assert((int)LK_QUEUE_REPEAT_ONE == (int)WEAVER_REPEAT_ONE,
               "pack: repeat ONE is weaver's");

/* The decode scratch: one TILE artefact, the largest thing the reader now
 * copies into a module buffer. The MEDALLION has no buffer here — it is read
 * into the arena snapshot it is painted from (snapshot_load). Not state (see
 * the header comment). */
#define LK_PACK_ART_SCRATCH                                                      \
  ((uint32_t)2u * PICA_ART_TILE_PX * PICA_ART_TILE_PX)
static uint8_t g_art[LK_PACK_ART_SCRATCH];

/* The cap is the scratch itself: one 52x52 RGB444 tile and not a byte more,
 * so a pack whose TILE is larger is refused by pica (PICA_ERR_SMALL) before a
 * byte is written rather than overrunning the buffer — the cell refuses it a
 * line later anyway (no scaler, FORMAT_V2 §8), and both answers are "the
 * placeholder draws". */
_Static_assert(LK_PACK_ART_SCRATCH == (uint32_t)(2u * LK_BROWSE_TILE_PX *
                                                 LK_BROWSE_TILE_PX),
               "g_art is exactly one grid cell's tile");

/* The mount's candidate: built here, validated, then copied into the core.
 * Static for the same reason as g_art, and it is never read on a refusal. */
typedef struct {
  uint32_t id;        /* pica release id (the art table's key)          */
  uint32_t title_sid; /* folded title of the release's lead track       */
  uint16_t title_len; /* bytes stored in title (0 = too long to caption) */
  uint16_t track_no;  /* lead-track selector: the lowest wins           */
  uint8_t title[LK_PACK_TITLE_MAX];
} lk_pack_release_row;

/* The window: a read-only block device over the host's bytes.
 *
 * pica's vtable calls read and capacity and nothing else (pica.h), so write
 * and erase are present for the shape and refused if ever called. `window_reads`
 * counts bytes, which is how the mount reports its BOUNDED window.
 *
 * It lives INSIDE the state (not on lk_pack_mount's stack) for one reason:
 * pica keeps io.ctx in the catalog it hands back, so the ctx has to outlive the
 * mount — and it has to be per-core, or two mounts would share one window. */
typedef struct {
  const uint8_t *base;
  uint32_t len;
  uint32_t *reads;
} lk_pack_io;

typedef struct {
  pica_cat_t cat; /* the pin's catalog, pointed at `win`                  */
  lk_pack_io win; /* the host's bytes, read-only, and the read counter    */
  /* THE TRANSPORT (leafos_pack.h "PLAYING'S TRANSPORT QUEUE"): the current
   * release's records in track_no order, loaded by weaver from `cat` above.
   * Not a pointer: a queue is 460 B of state, but it is 460 B that belong to
   * THIS mount — a second core cannot see it, and unmounting empties it. */
  weaver_queue_t queue;
  uint32_t window_reads; /* every byte this vtable has served           */
  uint32_t mount_reads;  /* the mount's own window (open + enumerate)   */
  uint32_t loader_reads; /* bytes the transport's queue loads have read  */
  int32_t n;            /* releases, ascending id                        */
  int32_t current;      /* release index the snapshot holds, -1 = none   */
  int32_t med_live;     /* 1 = the snapshot holds pack art               */
  uint16_t crate_prev;  /* the grid's row count before the mount         */
  uint8_t live;
  uint8_t _pad[3];
  lk_pack_release_row rel[LK_PACK_MAX_RELEASES];
} lk_pack_state;

_Static_assert(sizeof(lk_pack_state) <= (size_t)LK_PACK_ARENA_BYTES,
               "the mount's state must fit LK_PACK_ARENA_BYTES (leafos_pack.h)");
_Static_assert(_Alignof(lk_pack_state) <= 8u,
               "the arena tail is 8-aligned, so the state must not need more");
/* The WHOLE tail, in one place. state.c holds the exact end-to-end claim;
 * this is the pack half and the stage window it now needs. */
_Static_assert((((sizeof(lk_core) + 7u) & ~(size_t)7u)) +
                       (size_t)LK_COLOR_WORK_BYTES +
                       (size_t)LK_COLOR_FB_BYTES +
                       (size_t)LK_MEDALLION_SMALL_BYTES +
                       (size_t)LK_PACK_ARENA_BYTES +
                       (size_t)LK_USER_ARENA_BYTES +
                       (size_t)LK_SKETCH_ARENA_BYTES +
                       (size_t)LK_STATE_ARENA_BYTES +
                       (size_t)LK_MOTION_ARENA_BYTES +
                       (size_t)LK_STAGE_ARENA_BYTES <=
                   (size_t)LK_CORE_ARENA_BYTES,
               "lk_core + work + fb + snapshot + pack state + stage fit the "
               "arena");

/* PHASE 1 of this core's pack stage: the pinned catalog, the read-only window
 * over the host's bytes and the mount's two counters. pica's io.ctx points at
 * THIS core's window, never at a module static. */
typedef struct {
  pica_cat_t cat;
  lk_pack_io win;
  uint32_t window_reads;
} lk_pack_probe;
/* PHASE 2: after pica_open the same 352 B become the release ledger. Ten to
 * 32 rows, at the wire's own widths; the titles are validated here and folded
 * into P(c) on commit. No field of lk_pack_state is staged. */
typedef struct {
  uint32_t id[LK_PACK_MAX_RELEASES];
  uint32_t title_sid[LK_PACK_MAX_RELEASES];
  uint16_t track_no[LK_PACK_MAX_RELEASES];
  uint32_t n;
} lk_pack_rows;
/* Exact records are host-layout facts: wasm32's pointers and pica catalog are
 * smaller, so the host asserts the pinned sizes and both targets assert fit. */
#if UINTPTR_MAX > 0xffffffffu
_Static_assert(sizeof(lk_pack_state) == 3048u,
               "pack: the mount state is 3,048 B and its arena does not grow");
_Static_assert(sizeof(pica_cat_t) == 96u,
               "pack: the staged catalog is pica's 96-byte record");
#endif
_Static_assert(sizeof(lk_pack_probe) <= (size_t)LK_PACK_STAGE_BYTES,
               "pack: catalog + window + counters fit this core's stage");
_Static_assert(sizeof(lk_pack_rows) <= (size_t)LK_PACK_STAGE_BYTES,
               "pack: the release ledger fits this core's 352-byte stage");
_Static_assert(_Alignof(lk_pack_probe) <= 8u && _Alignof(lk_pack_rows) <= 8u,
               "pack: the stage window is 8-aligned on every ABI");

static lk_pack_probe *PROBE(lk_core *c) {
  uint8_t *p = lk_stage_mem(c);
  if (p == 0)
    return 0;
  return (lk_pack_probe *)(void *)(p + (size_t)LK_USER_STAGE_BYTES);
}

static lk_pack_rows *ROWS(lk_core *c) {
  uint8_t *p = lk_stage_mem(c);
  if (p == 0)
    return 0;
  return (lk_pack_rows *)(void *)(p + (size_t)LK_USER_STAGE_BYTES);
}

static lk_pack_state *P(lk_core *c) {
  if (c == 0)
    return 0;
  return (lk_pack_state *)(void *)lk_pack_mem(c);
}

static const lk_pack_state *PC(const lk_core *c) {
  if (c == 0)
    return 0;
  return (const lk_pack_state *)(const void *)lk_pack_mem((lk_core *)(void *)c);
}

static int lk_pack_io_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
  const lk_pack_io *w = (const lk_pack_io *)ctx;
  uint32_t i;
  if (w == 0 || out == 0)
    return -1;
  /* The whole refusal this vtable exists for: a section that claims to live
   * past the window is a truncated pack, not a licence to read further. */
  if (addr > w->len || len > w->len || addr + len > w->len)
    return -1;
  for (i = 0; i < len; i++)
    out[i] = w->base[addr + i];
  if (w->reads != 0)
    *w->reads += len;
  return 0;
}

static int lk_pack_io_write(void *ctx, uint32_t addr, const uint8_t *in,
                            uint32_t len) {
  (void)ctx;
  (void)addr;
  (void)in;
  (void)len;
  return -1; /* read-only: the reader never calls this, and neither do we */
}

static int lk_pack_io_erase(void *ctx, uint32_t addr, uint32_t len) {
  (void)ctx;
  (void)addr;
  (void)len;
  return -1;
}

static uint32_t lk_pack_io_capacity(void *ctx) {
  const lk_pack_io *w = (const lk_pack_io *)ctx;
  return w == 0 ? 0u : w->len;
}

static uint32_t lk_pack_io_erase_size(void *ctx) {
  (void)ctx;
  return 4096u; /* shape only: the reader never erases */
}

static void lk_pack_io_init(lk_pack_io *w, pica_io_t *io, const uint8_t *bytes,
                            uint32_t len, uint32_t *reads) {
  w->base = bytes;
  w->len = len;
  w->reads = reads;
  io->read = lk_pack_io_read;
  io->write = lk_pack_io_write;
  io->erase = lk_pack_io_erase;
  io->capacity = lk_pack_io_capacity;
  io->erase_size = lk_pack_io_erase_size;
  io->ctx = w;
}

/* ── Status names ─────────────────────────────────────────────────────── */

const char *lk_pack_status_name(int status) {
  switch (status) {
  case LK_PACK_OK:
    return "PACK OK";
  case LK_PACK_ERR_ARG:
    return "PACK ARG";
  case LK_PACK_ERR_MAGIC:
    return "PACK MAGIC";
  case LK_PACK_ERR_VERSION:
    return "PACK VERSION";
  case LK_PACK_ERR_CRC:
    return "PACK CHECKSUM";
  case LK_PACK_ERR_BOUNDS:
    return "PACK TRUNCATED";
  case LK_PACK_ERR_IO:
    return "PACK READ FAILED";
  case LK_PACK_ERR_NO_ART:
    return "PACK HAS NO ART";
  case LK_PACK_ERR_EMPTY:
    return "PACK IS EMPTY";
  case LK_PACK_ERR_TOO_MANY:
    return "PACK TOO BIG";
  case LK_PACK_ERR_SMALL:
    return "PACK BUFFER SHORT";
  case LK_PACK_ERR_MISSING:
    return "PACK NO ART HERE";
  default:
    return "UNKNOWN PACK STATUS";
  }
}

/* pica's codes, carried through with their meaning intact. One table, so a
 * reader can check the mapping against pica.h line by line. */
static int status_of(int pica_rc) {
  switch (pica_rc) {
  case PICA_OK:
    return LK_PACK_OK;
  case PICA_ERR_IO:
    return LK_PACK_ERR_IO;
  case PICA_ERR_MAGIC:
    return LK_PACK_ERR_MAGIC;
  case PICA_ERR_VERSION:
    return LK_PACK_ERR_VERSION;
  case PICA_ERR_CRC:
    return LK_PACK_ERR_CRC;
  case PICA_ERR_BOUNDS:
    return LK_PACK_ERR_BOUNDS;
  case PICA_ERR_ARG:
    return LK_PACK_ERR_ARG;
  case PICA_ERR_SMALL:
    return LK_PACK_ERR_SMALL;
  case PICA_ERR_MISSING:
    return LK_PACK_ERR_MISSING;
  default:
    return LK_PACK_ERR_IO; /* an unregistered refusal is still a refusal */
  }
}

/* ── Mount ─────────────────────────────────────────────────────────────── */

/* One release row per distinct album_id, ASCENDING — the art table's own
 * order (§7.5), so a grid index and an art lookup are one integer. The
 * caption is the lead track's folded title (see leafos_pack.h for why that is
 * the only title the frozen wire carries).
 *
 * THE SCAN IS LINEAR, AND THAT IS A MEASURED DECISION. `pica_record_at` is
 * O(index): it walks from records_off every time, so calling it for all 165
 * records reads ~1.5 MB of the image through the vtable (measured: 1,534,500
 * B, more than the pack itself) — the opposite of a bounded mount. So this
 * walks with a CATALOG CURSOR instead: after a record, pica_record_end()
 * (the pin's own offset arithmetic) gives the next record's offset, and a
 * one-record view of the catalog with `records_off` moved there lets
 * pica_record_at(…, 0, …) parse it. pica still reads and validates every byte
 * — the cursor only tells it where this step's record section starts — so
 * there is one parser and the scan costs one pass (~17 KB over 165 records). */
static int next_record(const pica_cat_t *cat, pica_cat_t *cursor,
                       pica_rec_t *rec, uint32_t *at) {
  int rc;
  cursor->records_off = *at;
  cursor->record_count = 1u;
  rc = pica_record_at(cursor, 0u, rec);
  if (rc != PICA_OK)
    return status_of(rc);
  (void)cat;
  *at = pica_record_end(rec, cursor);
  if (*at == 0u)
    return LK_PACK_ERR_BOUNDS;
  return LK_PACK_OK;
}

/* The ledger form of the same one-pass scan. Nothing here touches P(c):
 * every refusal returns before a byte of core state is written. The catalog
 * is a local copy because the stage is reused for the ledger; pica's reader
 * still parses every record, so there is one parser and one set of refusals. */
static int stage_releases(const pica_cat_t *cat, lk_pack_rows *rows) {
  pica_cat_t cursor;
  pica_rec_t rec;
  uint8_t title[LK_PACK_TITLE_MAX];
  uint32_t at;
  uint32_t i;
  int32_t k;
  int rc;

  rows->n = 0u;
  cursor = *cat;
  at = cat->records_off;
  for (i = 0; i < cat->record_count; i++) {
    rc = next_record(cat, &cursor, &rec, &at);
    if (rc != LK_PACK_OK)
      return rc;
    /* Find the release, then insert in ascending id order. */
    k = (int32_t)rows->n;
    {
      int32_t j;
      for (j = 0; j < (int32_t)rows->n; j++) {
        if (rows->id[j] == rec.album_id) {
          k = j;
          break;
        }
      }
    }
    if (k == (int32_t)rows->n) {
      int32_t ins;
      if (rows->n >= (uint32_t)LK_PACK_MAX_RELEASES)
        return LK_PACK_ERR_TOO_MANY;
      ins = (int32_t)rows->n;
      while (ins > 0 && rows->id[ins - 1u] > rec.album_id) {
        rows->id[ins] = rows->id[ins - 1u];
        rows->title_sid[ins] = rows->title_sid[ins - 1u];
        rows->track_no[ins] = rows->track_no[ins - 1u];
        ins--;
      }
      rows->id[ins] = rec.album_id;
      rows->title_sid[ins] = rec.title_sid;
      rows->track_no[ins] = rec.track_no;
      rows->n += 1u;
      k = ins;
    } else if (rec.track_no < rows->track_no[k]) {
      /* The lead track captions the release: the lowest track_no wins, and a
       * record with no position (0) counts as first. */
      rows->track_no[k] = rec.track_no;
      rows->title_sid[k] = rec.title_sid;
    }
    if (at >= cat->total_size)
      break; /* the last record ends the section */
  }
  if (rows->n == 0u)
    return LK_PACK_ERR_EMPTY;

  /* The size query refuses an unknown string; a fold longer than the cache is
   * a missing caption, not a truncated one (PICA_ERR_SMALL says the buffer was
   * short, and leafos never cuts a string apart). The second call proves the
   * 64 B fold before any core byte is written. */
  for (k = 0; k < (int32_t)rows->n; k++) {
    uint32_t need = 0u;
    rc = pica_string_fold(cat, rows->title_sid[k], 0, 0u, &need);
    if (rc != PICA_OK && rc != PICA_ERR_SMALL)
      return status_of(rc);
    if (need != 0u && need <= (uint32_t)LK_PACK_TITLE_MAX) {
      rc = pica_string_fold(cat, rows->title_sid[k], title,
                            (uint32_t)LK_PACK_TITLE_MAX, &need);
      if (rc != PICA_OK)
        return status_of(rc);
    }
  }
  return LK_PACK_OK;
}

/* Load the current release's MEDALLION into the medallion snapshot: the wire's
 * RGB444 texels, stored UNDITHERED. The wire is already RGB444 and undithered
 * (docs/ART.md, pica FORMAT_V2 §7.5) and the snapshot is that same format at
 * that same 176x176, so the artefact lands in the snapshot as a BYTE COPY —
 * pica_release_art_at writes the payload straight into the buffer it is handed
 * and this verb hands it the snapshot, so no pixel is expanded and re-quantised
 * on the way in. That is lossless because put(at(v)) == v for every RGB444
 * value (tests/test_image.c proves it over all 4,096), which is why no
 * conversion belongs on this path at all. The dither belongs to
 * lk_radial_blit_medallion (formerly radial.c, now components/medallion.c),
 * applied at the DESTINATION pixel after the
 * inverse rotation — the same rule lk_cover_resample's snapshot gets (draw.c),
 * because a rotation HAS destination coordinates and a Bayer phase fixed to
 * the art would turn with the disc. One snapshot format, one quantiser, moved.
 *
 * THE SIZE IS ASKED FOR BEFORE THE BYTES. pica answers a size query with the
 * geometry and not one pixel byte (pica/src/art.c), so an artefact that is not
 * 176x176 is refused before the read that would write it — and the refusals
 * that can still happen afterwards (cap, bounds, io) are all taken before the
 * payload is copied. med_live stays 0 whatever happens, so the centre falls
 * back to the host-bound cover and then to the placeholder disc, never to art
 * this verb half-wrote. */
static void snapshot_load(lk_core *c) {
  lk_pack_state *st = P(c);
  uint8_t *dst;
  uint16_t w = 0;
  uint16_t h = 0;
  uint16_t fmt = 0;
  int32_t cur;

  if (st == 0 || st->live == 0)
    return;
  st->med_live = 0;
  st->current = lk_pack_current(c);
  cur = st->current;
  if (cur < 0)
    return;
  dst = lk_med_small(c);
  if (dst == 0)
    return;
  if (lk_pack_art(c, cur, LK_PACK_ART_MEDALLION, 0, 0u, &w, &h, &fmt) !=
      LK_PACK_OK)
    return; /* no art for this release (or an unreadable one): the centre falls
             * back to the host-bound cover, then to the placeholder disc */
  if (w != (uint16_t)LK_MEDALLION_D || h != (uint16_t)LK_MEDALLION_D)
    return; /* no scaler in this tree: a size that is not 176x176 is not drawn */
  (void)fmt; /* the artefact is RGB444 by the pack's own contract (test_image
              * gate (a) reads the fmt it returns, and pica refuses any other),
              * and the bytes below are that format's */
  if (lk_pack_art(c, cur, LK_PACK_ART_MEDALLION, dst,
                  (uint32_t)LK_MEDALLION_SMALL_BYTES, &w, &h, &fmt) !=
      LK_PACK_OK)
    return; /* a refused read wrote nothing: med_live stays 0 (see above) */
  st->med_live = 1;
}

/* ── PLAYING's transport queue (leafos_core.h "PLAYING's transport queue") ──
 *
 * ONE loader, because there is ONE answer to "which release is the grid on":
 * lk_pack_current (the BROWSE cursor, clamped into the list). The mount calls
 * it, and lk_pack_tick calls it whenever that answer changes — so every
 * selection path (a cell tap, the absolute select, the wheel, a mount) reaches
 * the queue through the same door, and the queue cannot disagree with the
 * medallion about which release is showing.
 *
 * A REFUSAL EMPTIES THE QUEUE. weaver_load_release is failure-atomic — the
 * caller's queue is untouched on WEAVER_ERR_MISSING or WEAVER_ERR_FULL — which
 * is right for an owner that already holds a queue and wrong here: the
 * previous release's tracks under the new release's medallion would play the
 * wrong album. So the queue is CLEARED FIRST and filled only on success. An
 * empty queue makes NEXT/PREV refuse by name (LK_REASON_EMPTY_CRATE): a
 * release the pin cannot enumerate has no transport, and saying so beats
 * stepping into a neighbour album silently.
 *
 * REPEAT SURVIVES, deliberately: weaver keeps repeat/shuffle/seed across a load
 * and across a clear (weaver.h), so switching releases does not reset the
 * mode the user chose. */
static void queue_clear(lk_core *c) {
  lk_pack_state *st = P(c);
  if (st == 0)
    return;
  weaver_clear(&st->queue);
}

static void queue_load_current(lk_core *c) {
  lk_pack_state *st = P(c);
  int32_t idx;
  uint32_t before;
  if (st == 0)
    return;
  before = st->window_reads;
  weaver_clear(&st->queue);
  idx = st->live == 0 ? -1 : lk_pack_current(c);
  if (idx >= 0) {
    if (weaver_load_release(&st->cat, st->rel[idx].id, &st->queue) != WEAVER_OK)
      weaver_clear(&st->queue); /* nothing half-loaded, ever */
  }
  /* The loader's window cost, kept out of lk_pack_art_reads (see
   * leafos_pack.h): weaver walks the whole record section twice, so this is a
   * real number and it must not be misread as a draw's cost. */
  st->loader_reads += st->window_reads - before;
}

/* The transport reads and the two verbs. Both verbs report a value, not a
 * boolean: 0 moved, -1 did not — and "did not" is the cursor PARKED (weaver
 * writes nothing on WEAVER_END), which is how "stops at the last track and
 * keeps playing it" is expressed. */
/* The transport's queue, for the one caller that must HAND it somewhere: the
 * PLAYLIST screen's LOAD verb (leafos_core.h lk_playlist_load_row takes the
 * queue the caller owns). Every other reader goes through the verbs below, which
 * is why this stayed private until a screen needed to load into it — and why the
 * screen refused by name instead of inventing a second queue. */
weaver_queue_t *lk_transport_queue(lk_core *c) {
  lk_pack_state *st = (lk_pack_state *)PC(c);
  return (st == 0) ? 0 : &st->queue;
}

/* ── THE ONE WALK to "the record the transport is on" ────────────────────
 *
 * THREE public answers are about the SAME record: the one whose (album_id,
 * track_no) equals the transport's current weaver entry. lk_audio_current reads
 * that record's AUDIO frame, lk_record_ordinal_current reports its INDEX in the
 * catalog, and the wasm bridge exposes the second so a host can bind the PLAYING
 * like without guessing. So the SEARCH lives here, once, and both accessors call
 * it: a second walk would be a second definition of "current record", and the
 * two could disagree.
 *
 * COST, stated because this is a control path and not a render path: pica indexes
 * records from the start of the section (pica_record_at is O(index)), so one call
 * is ONE pass over record_count headers, each O(index). For the shipped ten-record
 * catalogue that is one window read; for a 200-record catalogue it is a scan of
 * 200 headers, ~1.5 MB through the window. It is paid ONCE per accessor call (the
 * walk does not repeat), and this is called when the transport entry CHANGES,
 * never per frame.
 *
 * OUT PARAMS ARE WRITTEN ONLY ON 1. `rec` (the parsed record) and `ordinal` (that
 * record's index in the catalog, i.e. the number pica_record_at takes) are both
 * optional. 0 means no mount, no current transport entry, or no record matching
 * the entry — and not one byte of either out param is touched, the same refusal
 * discipline as pica's own accessors. */
static int find_current_record(const lk_pack_state *st, pica_rec_t *rec,
                               uint32_t *ordinal) {
  weaver_entry_t entry;
  pica_rec_t found;
  uint32_t i;
  if (st == 0)
    return 0;
  if (weaver_current(&st->queue, &entry) != WEAVER_OK)
    return 0; /* no transport entry: nothing is playing */
  for (i = 0; i < st->cat.record_count; i++) {
    if (pica_record_at(&st->cat, i, &found) != PICA_OK)
      continue;
    if (found.album_id != entry.release_id || found.track_no != entry.track_no)
      continue;
    if (rec != 0)
      *rec = found;
    if (ordinal != 0)
      *ordinal = i;
    return 1;
  }
  return 0;
}

/* THE CURRENT RECORD'S AUDIO DESCRIPTOR, from pica's own AUDIO frame.
 *
 * Added for the browser: the site must turn "what is playing" into
 * `audio/<sha256>.mp3`, and the only place that fact lives is the record's AUDIO
 * frame (codec, channels, rate, asset id). Deriving it in TypeScript would mean a
 * second pack parser in a consumer, which the workspace forbids and which would
 * drift from the pin by construction.
 *
 * Returns 1 when the descriptor was read, 0 when there is no mount, no current
 * transport entry, no matching record, or the record carries no AUDIO frame. The
 * out params are written ONLY on 1, so a caller cannot read a half-filled struct.
 *
 * The RECORD is located by find_current_record (above): one walk, shared with
 * lk_record_ordinal_current. */
_Static_assert(LK_AUDIO_CODEC_NONE == PICA_AUDIO_CODEC_NONE,
               "leafos_pack.h restates pica's codec enum; they must agree");
_Static_assert(LK_AUDIO_CODEC_MP3 == PICA_AUDIO_CODEC_MP3,
               "leafos_pack.h restates pica's codec enum; they must agree");

int lk_audio_current(const lk_core *c, lk_audio_desc_t *out) {
  const lk_pack_state *st = PC(c);
  pica_rec_t rec;
  pica_audio_t audio;
  if (st == 0 || out == 0)
    return 0;
  if (find_current_record(st, &rec, 0) != 1)
    return 0;
  if (pica_audio_at(&st->cat, &rec, &audio) != PICA_OK)
    return 0; /* the frame is absent or refused: no descriptor, not a guess */
  out->codec = audio.codec;
  out->channels = audio.channels;
  out->sample_rate = audio.sample_rate;
  out->asset = audio.asset;
  return 1;
}

/* THE RECORD ORDINAL of the record the transport is on, or -1.
 *
 * THIS IS THE NUMBER lk_record_bind WANTS (leafos_user.h "WHICH record"), and it
 * is the one thing a host could not derive. lk_pack_current / lk_pack_release_id
 * report a RELEASE (an index into the release list, keyed by album_id); the user
 * image's LIKED bitset and the like bind are keyed by RECORD, i.e. the index
 * pica_record_at takes over the record section. Those are different numbering
 * spaces: the fixture happens to be ten records over ten releases, but a release
 * with a track list has more records than releases, so "release 3" is not
 * "record 3" and never was. The only map from a transport entry to a record
 * index is pica's reader, which lives behind this header — so the catalog owner
 * answers and nobody guesses.
 *
 * -1 means NO ORDINAL: no mount, no current transport entry, or an entry no
 * catalog record matches. -1 is never a valid bind (the bitmap cannot address
 * it), so a host that binds it anyway is refused rather than landing on record
 * 0. Same cost as lk_audio_current: one control-path walk, shared with it. */
int32_t lk_record_ordinal_current(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  uint32_t ordinal = 0u;
  if (st == 0)
    return -1;
  if (find_current_record(st, 0, &ordinal) != 1)
    return -1;
  return (int32_t)ordinal;
}

int lk_queue_count(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  if (st == 0)
    return 0;
  return (int)weaver_count(&st->queue);
}

int lk_queue_track(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  weaver_entry_t e;
  if (st == 0 || weaver_current(&st->queue, &e) != WEAVER_OK)
    return -1;
  return (int)e.track_no;
}

int32_t lk_queue_release(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  weaver_entry_t e;
  if (st == 0 || weaver_current(&st->queue, &e) != WEAVER_OK)
    return -1;
  return (int32_t)e.release_id;
}

int lk_queue_index(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  if (st == 0 || weaver_count(&st->queue) == 0u)
    return -1;
  /* The cursor is an index into the PLAYBACK permutation (weaver.h), which is
   * the load order unless shuffle is on — and nothing in this tree turns
   * shuffle on. Reporting the playback position is the honest noun: it is the
   * position next/prev walk. */
  return (int)st->queue.cursor;
}

static int queue_step(lk_core *c, int dir) {
  lk_pack_state *st = P(c);
  weaver_entry_t e;
  int rc;
  if (st == 0)
    return -1;
  rc = dir > 0 ? weaver_next(&st->queue, &e) : weaver_prev(&st->queue, &e);
  return rc == WEAVER_OK ? 0 : -1;
}

int lk_queue_next(lk_core *c) { return queue_step(c, 1); }
int lk_queue_prev(lk_core *c) { return queue_step(c, -1); }

int lk_queue_repeat(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  if (st == 0)
    return (int)WEAVER_REPEAT_OFF;
  return (int)weaver_repeat(&st->queue);
}

void lk_queue_set_repeat(lk_core *c, int mode) {
  lk_pack_state *st = P(c);
  if (st == 0)
    return;
  /* weaver validates the mode and refuses the rest with WEAVER_ERR_ARG,
   * changing nothing — so an out-of-range value is not "clamped to OFF", it
   * leaves the mode alone. */
  (void)weaver_set_repeat(&st->queue, (uint8_t)mode);
}

int lk_pack_mount(lk_core *c, const uint8_t *bytes, uint32_t len) {
  lk_pack_probe *stage;
  lk_pack_rows *rows;
  lk_pack_state *dst;
  pica_cat_t cat;
  lk_pack_io win;
  uint32_t reads;
  uint32_t i;
  int32_t k;
  uint8_t repeat0;
  uint16_t crate_prev0;
  int rc;

  if (c == 0 || bytes == 0 || len == 0)
    return LK_PACK_ERR_ARG;
  stage = PROBE(c);
  rows = ROWS(c);
  dst = P(c);
  if (stage == 0 || rows == 0 || dst == 0)
    return LK_PACK_ERR_ARG;

  /* PREFLIGHT PHASE 1: the catalog, window and read counter in THIS core's
   * stage. A pica refusal here writes no core byte. */
  for (i = 0; i < sizeof(*stage); i++)
    ((uint8_t *)(void *)stage)[i] = 0u;
  lk_pack_io_init(&stage->win, &stage->cat.io, bytes, len,
                  &stage->window_reads);
  rc = pica_open(&stage->cat.io, 0u, &stage->cat);
  if (rc != PICA_OK)
    return status_of(rc);
  /* A pack that opens but carries no art section cannot draw a tile, and
   * drawing a grid of placeholders from a music library would be a lie about
   * what arrived. Named, at mount. */
  if (stage->cat.art_count == 0u)
    return LK_PACK_ERR_NO_ART;

  /* PHASE 2: the 96 B catalog copy and its window live on the stack only for
   * this pass (the same cursor already does); the 352 B stage becomes the
   * release ledger. Every refusal still precedes the first P(c) write. */
  cat = stage->cat;
  win = stage->win;
  reads = stage->window_reads;
  win.reads = &reads;
  cat.io.ctx = &win;
  for (i = 0; i < sizeof(*rows); i++)
    ((uint8_t *)(void *)rows)[i] = 0u;
  rc = stage_releases(&cat, rows);
  if (rc != LK_PACK_OK)
    return rc;

  /* COMMIT. The TRANSPORT'S MODE and the UNMOUNT BASELINE are taken from a
   * live mount before the state is cleared: a mount is not a settings reset
   * (weaver.h keeps repeat/shuffle/seed), and a second mount must restore the
   * ARMED row count, not re-read the demo crate (leafos_pack.h's "NO PACK
   * MOUNTED IS THE OLD CORE"; gate pack-remount). */
  repeat0 = weaver_repeat(&dst->queue);
  crate_prev0 =
      dst->live != 0 ? dst->crate_prev : (uint16_t)c->reg.crate.count;
  for (i = 0; i < sizeof(*dst); i++)
    ((uint8_t *)(void *)dst)[i] = 0u;
  dst->cat = cat;
  dst->win = win;
  dst->window_reads = reads;
  dst->n = (int32_t)rows->n;
  dst->current = -1;
  dst->live = 1u;
  dst->crate_prev = crate_prev0;
  /* The catalog keeps io.ctx, so the committed state must point at ITS OWN
   * window and ITS OWN counter — not at the stage's or this call's stack,
   * which the next mount overwrites. */
  dst->win.base = bytes;
  dst->win.len = len;
  dst->win.reads = &dst->window_reads;
  dst->cat.io.ctx = &dst->win;
  for (k = 0; k < (int32_t)rows->n; k++) {
    uint32_t need = 0u;
    dst->rel[k].id = rows->id[k];
    dst->rel[k].title_sid = rows->title_sid[k];
    dst->rel[k].track_no = rows->track_no[k];
    /* Preflight proved both folds; the bytes land in the core row whose
     * caption they are. A fold past the cache stays length 0, never cut. */
    rc = pica_string_fold(&dst->cat, rows->title_sid[k], 0, 0u, &need);
    if ((rc != PICA_OK && rc != PICA_ERR_SMALL) || need == 0u ||
        need > (uint32_t)LK_PACK_TITLE_MAX)
      continue;
    rc = pica_string_fold(&dst->cat, rows->title_sid[k], dst->rel[k].title,
                          (uint32_t)LK_PACK_TITLE_MAX, &need);
    if (rc == PICA_OK)
      dst->rel[k].title_len = (uint16_t)need;
  }
  /* The BOUNDED MOUNT is the count AFTER open, ledger and titles and BEFORE
   * the snapshot: medallion bytes are a draw's cost, reported separately. */
  dst->mount_reads = dst->window_reads;
  dst->loader_reads = 0u;
  weaver_init(&dst->queue, 0u);
  (void)weaver_set_repeat(&dst->queue, repeat0);
  /* THE GRID'S ITEM SOURCE FOLLOWS THE CATALOG. lk_browse_draw enumerates the
   * release list (src/browse.c), and every INPUT path resolves against the
   * crate (src/input.c: the pointer tap's cell bound, the absolute select, the
   * wheel's selection clamp). Leaving the crate at the demo eight would draw
   * 20 tiles and make cells 8..19 untappable and unselectable — a grid
   * half of which cannot become the current release, and therefore half of
   * which can never reach PLAYING's medallion. So the mount arms the count and
   * the unmount restores it; the release list is the number, not a second one.
   *
   * THE COST, stated where it is paid: crate.count is one persisted byte
   * (save.c packs it at blob offset 37). A save taken WHILE a catalog is
   * mounted therefore records the catalog's row count, and a resume WITHOUT
   * the catalog would show that many placeholder cells. On the device the pack
   * is the catalog in flash and is remounted at boot, so the two agree; a host
   * that saves before mounting avoids the case entirely. Nothing else is
   * persisted — `PACKSTATE` in tests/test_core.c asserts the mounted blob
   * differs from the plain one in THAT byte and in no other. */
  dst->crate_prev = crate_prev0;
  c->reg.crate.count = (uint8_t)dst->n;
  snapshot_load(c);
  /* The same commit arms the TRANSPORT: the release the grid starts on is the
   * release PLAYING's queue holds, in track_no order. A mount that left the
   * queue empty would make the first NEXT refuse on a catalog that is right
   * there — the demos' "no records" would be a lie about the pack. */
  queue_load_current(c);
  return LK_PACK_OK;
}

void lk_pack_unmount(lk_core *c) {
  lk_pack_state *st = P(c);
  if (st == 0)
    return;
  if (st->live != 0) {
    /* Restore the grid's row count and the centre's content: a host cover that
     * was bound before the mount is re-snapshotted, or the placeholder disc
     * comes back. The cursor is clamped into the restored grid, because a
     * 16-cell cursor over an 8-cell crate would be a cursor on nothing. The
     * frame after an unmount is then the frame before the mount, which is what
     * the no-pack golden asserts. */
    c->reg.crate.count = (uint8_t)st->crate_prev;
    if (c->reg.crate.count > 0u &&
        lk_browse_cursor(&c->browse) >= (int32_t)c->reg.crate.count) {
      lk_browse_set(&c->browse, (int32_t)c->reg.crate.count - 1);
      c->reg.crate.selected = (uint8_t)(c->reg.crate.count - 1u);
    }
    st->live = 0u;
    st->med_live = 0;
    st->current = -1;
    /* The transport goes with the catalog: an unmounted core has no release,
     * so NEXT/PREV refuse (NO RECORDS) instead of stepping through the tracks
     * of a window that no longer exists. */
    queue_clear(c);
    lk_cover_resample(c);
  }
}

/* ── Readback ─────────────────────────────────────────────────────────── */

int lk_pack_mounted(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  return (st != 0 && st->live != 0) ? 1 : 0;
}

int32_t lk_pack_release_count(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  if (st == 0 || st->live == 0)
    return 0;
  return st->n;
}

int32_t lk_pack_release_id(const lk_core *c, int32_t idx) {
  const lk_pack_state *st = PC(c);
  if (st == 0 || st->live == 0 || idx < 0 || idx >= st->n)
    return 0;
  return (int32_t)st->rel[idx].id;
}

int32_t lk_pack_release_title(const lk_core *c, int32_t idx, uint8_t *out,
                              uint32_t cap, uint32_t *len) {
  const lk_pack_state *st = PC(c);
  uint32_t n;
  uint32_t i;
  if (len != 0)
    *len = 0u;
  if (st == 0 || st->live == 0 || idx < 0 || idx >= st->n)
    return LK_PACK_ERR_MISSING;
  n = st->rel[idx].title_len;
  if (n == 0u)
    return LK_PACK_OK; /* no caption for this release (see the header) */
  if (out == 0 || cap < n)
    return LK_PACK_ERR_SMALL;
  for (i = 0; i < n; i++)
    out[i] = st->rel[idx].title[i];
  if (len != 0)
    *len = n;
  return LK_PACK_OK;
}

int32_t lk_pack_current(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  int32_t cur;
  if (st == 0 || st->live == 0 || st->n <= 0)
    return -1;
  /* The BROWSE cursor IS the selection (leafos_browse.h: the grid's cell
   * index, virtual and unbounded), so the current release is that cell
   * clamped into the list. Same noun the screen accents and PLAYING's
   * medallion shows — one answer, not two. */
  cur = lk_browse_cursor(&c->browse);
  if (cur < 0)
    cur = 0;
  if (cur >= st->n)
    cur = st->n - 1;
  return cur;
}

int32_t lk_pack_art(const lk_core *c, int32_t idx, uint8_t kind, uint8_t *out,
                    uint32_t cap, uint16_t *w, uint16_t *h, uint16_t *fmt) {
  const lk_pack_state *st = PC(c);
  int rc;
  if (st == 0 || st->live == 0 || idx < 0 || idx >= st->n)
    return LK_PACK_ERR_MISSING;
  if (kind != LK_PACK_ART_MEDALLION && kind != LK_PACK_ART_TILE)
    return LK_PACK_ERR_ARG;
  /* pica's catalog is read-only to its reader (it only calls io.read and
   * io.capacity), so the const cast is the catalog's own contract, not a
   * licence to write through it. */
  {
    lk_pack_state *mut = P((lk_core *)(void *)c);
    rc = pica_release_art_at(&mut->cat, mut->rel[idx].id, kind, out, cap, w, h,
                             fmt);
  }
  return status_of(rc);
}

int32_t lk_pack_has_art(const lk_core *c, int32_t idx, uint8_t kind) {
  uint16_t w = 0;
  uint16_t h = 0;
  uint16_t fmt = 0;
  int32_t rc = lk_pack_art(c, idx, kind, 0, 0u, &w, &h, &fmt);
  return rc == LK_PACK_OK && w != 0u && h != 0u ? 1 : 0;
}

uint32_t lk_pack_mount_reads(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  return st == 0 ? 0u : st->mount_reads;
}

uint32_t lk_pack_art_reads(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  uint32_t seen;
  if (st == 0)
    return 0u;
  /* Everything the window has served past the mount's own reads, MINUS the
   * transport's loader: the queue's fill is neither the mount's bounded window
   * nor a draw's art, so it has its own counter (lk_pack_load_reads). A
   * subtraction, because the vtable counts one number. */
  if (st->window_reads <= st->mount_reads)
    return 0u;
  seen = st->window_reads - st->mount_reads;
  if (seen <= st->loader_reads)
    return 0u;
  return seen - st->loader_reads;
}

uint32_t lk_pack_load_reads(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  return st == 0 ? 0u : st->loader_reads;
}

int lk_pack_medallion_ready(const lk_core *c) {
  const lk_pack_state *st = PC(c);
  if (st == 0 || st->live == 0 || st->med_live == 0)
    return 0;
  return st->current == lk_pack_current(c) ? 1 : 0;
}

void lk_pack_tick(lk_core *c) {
  lk_pack_state *st = P(c);
  if (st == 0 || st->live == 0)
    return;
  if (st->current != lk_pack_current(c)) {
    snapshot_load(c);
    /* ONE TRIGGER, TWO CONSEQUENCES. The moment the medallion changes is the
     * moment the transport changes release — moving the BROWSE selection onto
     * another release loads THAT release's tracks. Next/prev do not come
     * through here: they move the queue's cursor and leave the release alone,
     * which is the whole point of the queue. */
    queue_load_current(c);
  }
}

/* ── The TILE blit: 52x52, one pixel per pixel, dithered at the blit ─────
 *
 * The sampler is lk_image_draw, not a loop here: it is this blit's own pass
 * (expand by lk_image_at, quantise once at the DESTINATION pixel, plot with
 * c_point) lifted into the class, and a 1:1 destination rect makes its
 * nearest-neighbour map the identity — so the class draws exactly these
 * bytes, and the committed tile pins say so. The one guard that stays is the
 * cell's: pica's art is unscaled, so art wider than the cell is refused, not
 * cropped (FORMAT_V2 §8). pica's art format 1 IS RGB444 (leafos_pack.h). */

int lk_pack_draw_tile(lk_core *c, int32_t idx, int x, int y) {
  uint16_t w = 0;
  uint16_t h = 0;
  uint16_t fmt = 0;
  lk_image img;
  int32_t rc;

  if (c == 0)
    return 0;
  rc = lk_pack_art(c, idx, LK_PACK_ART_TILE, g_art, LK_PACK_ART_SCRATCH, &w, &h,
                   &fmt);
  if (rc != LK_PACK_OK)
    return 0; /* no art (or unreadable): the caller draws its placeholder */
  if (w > (uint16_t)LK_BROWSE_TILE_PX || h > (uint16_t)LK_BROWSE_TILE_PX)
    return 0;
  img = lk_image_new(g_art, (int)w, (int)h, LK_FMT_RGB444, 0);
  if (lk_image_draw(c, img, x, y, (int)w, (int)h, 255) < 0)
    return 0;
  return 1;
}

/* ── The MEDALLION: the snapshot, rotated into the one centre circle ─────
 *
 * The rotation is ONE walk (lk_radial_blit_medallion, formerly radial.c,
 * now in components/medallion.c): the inverse map, the fused rounding and
 * the clamp are the host-bound cover's too
 * (draw.c lk_cover_blit_medallion), because both painters call the same
 * function. This verb owns only the pack's readiness — `medallion_ready` says
 * the snapshot holds this release's art — and hands over the snapshot.
 * `pack-medallion-rotates` in tests/test_pack_bind.c pins the 1 Hz step.
 *
 * The lk_image adoption on this path is the SNAPSHOT (snapshot_load reads the
 * wire art through a handle, so there is no second RGB444 expansion here) AND
 * the quantise (lk_radial_blit_medallion calls lk_color_quant_px at the
 * destination pixel, so there is no second dither here either); the PLOT cannot
 * be lk_image_draw's, because its map is a rectangle and a 176-px rect stops at
 * dx == r - 1 while this walk paints dx == +r — the rim column and row the
 * committed PLAYING frame holds, and a rotation it does not have at all.
 *
 * Integer-only, no allocation: every pixel goes through c_point so clip,
 * aperture, dirty-line and cost stay gyrfalcon's. */
int lk_pack_draw_medallion(lk_core *c, int cx, int cy, int r) {
  if (c == 0 || lk_pack_medallion_ready(c) == 0)
    return 0;
  if (r <= 0)
    return 0;
  return lk_radial_blit_medallion(c, lk_med_small(c), cx, cy, r);
}

/* Zero the mount's arena region. lk_init calls this: the arena tail past the
 * snapshot is not zeroed by the carve (the snapshot is a cache, guarded by the
 * cover binding), but the mount's state must read "no pack" before any host
 * touches it. */
void lk_pack_reset(lk_core *c) {
  lk_pack_state *st = P(c);
  size_t i;
  if (st == 0)
    return;
  for (i = 0; i < sizeof(*st); i++)
    ((uint8_t *)(void *)st)[i] = 0u;
  st->current = -1;
  /* A zeroed weaver_queue_t happens to BE an empty queue (count 0), but the
   * type is the library's, so the empty state is produced by the library and
   * not assumed: weaver_init also names the seed and the two modes.
   *
   * REPEAT DEFAULTS TO ALL. Before the transport was a queue the list wrapped
   * at its end unconditionally (the old modulo), so ALL keeps the behaviour a
   * user already had, now scoped to one release: the walk never leaves the
   * album. REPEAT_OFF (stop at the last track and say so) is a mode change,
   * not a surprise on the first press. */
  weaver_init(&st->queue, 0u);
  (void)weaver_set_repeat(&st->queue, WEAVER_REPEAT_ALL);
}
