/* leafos_pack.h — the mounted catalog: a pica pack in linear memory.
 *
 * WHAT THIS IS. A host writes a pica v2 image (docs: the pin's
 * `pica/docs/FORMAT_V2.md`) into linear memory above lk_wasm_heap_base() and
 * calls the bind entry; the core MOUNTS that byte range through pica's own
 * reader (pica_open / pica_record_at / pica_string_fold /
 * pica_release_art_at) and keeps only a pointer, a length and a fixed release
 * table. Nothing is copied in, nothing is parsed twice: this header names the
 * accessors, `src/pack.c` is the only file that includes pica, and every byte
 * a draw reads comes back through pica's vtable.
 *
 * THE WINDOW IS BOUNDED. The pack is 1.1 MB in the shipped catalog and the
 * arena is 12 KB of headroom, so the mount reads the image HEADER, the
 * footed-name tables and the art count — never the whole image — and reports
 * how many bytes that was (lk_pack_mount_reads). A draw reads the one
 * artefact it is about to paint. A read outside [0, len) is refused by the
 * vtable (PICA_ERR_BOUNDS), so a short window fails the mount instead of
 * reading a neighbour's memory.
 *
 * NO PACK MOUNTED IS THE OLD CORE, BYTE FOR BYTE. Every entry here no-ops or
 * answers "nothing" until a mount succeeds, and both draw sites fall back to
 * the pre-pack path (BROWSE's placeholder tiles, PLAYING's BASE disc + rim +
 * pip). The committed goldens are the proof: an unmounted core hashes to the
 * values pinned before this file existed.
 *
 * ART IS UNDITHERED ON THE WIRE AND DITHERED AT BLIT. pica stores RGB444,
 * `(r << 8) | (g << 4) | b` as u16 LE, and never dithers
 * (pica/include/pica/pica.h, "release art"); this core applies the frame
 * writer's ONE ordered dither (lk_color_quant_px, the same Bayer matrix and
 * exact-level snap c_quantize_frame uses) at the destination pixel. The tile
 * is quantised at panel coordinates as it is blitted; the medallion's wire
 * bytes ARE the medallion snapshot, written there unconverted, and the
 * medallion component's lk_radial_blit_medallion dithers them at the
 * destination pixel after the inverse rotation — the same rule the
 * host-bound cover's snapshot gets (components/medallion.c lk_cover_resample),
 * and the end-of-frame pass then snaps its exact levels through.
 *
 * REFUSALS ARE NAMED. Every mount failure returns one of the LK_PACK_ERR_*
 * codes below, whose text lk_pack_status_name() prints and the panel shows
 * through lk_refuse(LK_REASON_PACK); a refused mount writes NOTHING — the
 * previous mount (or the unmounted state) survives intact. A release that
 * carries no art is not an error: it draws the placeholder tile, never a
 * blank.
 *
 * DETERMINISM. The pack state is per-core, in the arena TAIL past the
 * medallion snapshot (leafos_core.h lk_pack_mem), never a file-scope static:
 * two cores in one process cannot share a mount (AGENTS.md §2). src/pack.c
 * owns one decode SCRATCH (a 52x52 RGB444 TILE = 5,408 B), which is a buffer,
 * not state: pica fills it immediately before the frame that reads it, it is
 * never read after a refusal, and no entry point returns a pointer into it. A
 * MEDALLION artefact is not buffered here at all — 61,952 B is five times the
 * arena's free headroom, so the reader writes it straight into the arena's own
 * medallion snapshot (leafos_core.h lk_med_small), the surface the rotation
 * paints from. The tile scratch is module bss, below lk_wasm_heap_base() where
 * the host writes packs.
 *
 * INTEGER ONLY, no heap, no float, no RNG, no clock (AGENTS.md §2).
 */
#ifndef LEAFOS_PACK_H
#define LEAFOS_PACK_H

#include <stddef.h>
#include <stdint.h>

struct lk_core;

/* Fixed capacities. LK_PACK_MAX_RELEASES matches the crate's row count
 * (LK_CRATE_MAX), because the grid's item source is the release list: a pack
 * with more releases than the grid can hold is refused at mount rather than
 * silently truncated (a missing album is a lie; a named refusal is not). */
#define LK_PACK_MAX_RELEASES 32

/* Longest folded title kept in the core, in bytes. A 52 px tile at the
 * label-small step draws about nine glyphs, so a title past 64 bytes is
 * already unreadable — it is a caption, not a string search key. The wire's
 * own rule is why this is a CACHE size and not a truncation: pica refuses a
 * buffer it cannot fill (PICA_ERR_SMALL, not one byte written), so leafos
 * never cuts a string apart. A fold longer than this is stored with length
 * 0: the tile keeps its art and its placeholder ink and draws no caption. */
#define LK_PACK_TITLE_MAX 64

/* Arena-tail budget for the mount (leafos_core.h: the tail after the
 * medallion snapshot). The state is pica's catalog struct, the window, the
 * counters, LK_PACK_MAX_RELEASES release rows AND the transport queue — about
 * 3.3 KB, taken from the slack LK_CORE_ARENA_BYTES has always carried.
 * src/pack.c static-asserts the real struct against this number AND the whole
 * arena sum against LK_CORE_ARENA_BYTES, so a field that outgrows it fails the
 * build rather than eating the frame buffers' tail. */
#define LK_PACK_ARENA_BYTES 3328

/* Art kinds — pica's numbers, restated so this header needs no pica include
 * (src/pack.c static-asserts the two against PICA_ART_*). */
#define LK_PACK_ART_MEDALLION 0 /* 176x176, the detail face */
#define LK_PACK_ART_TILE 1      /* 52x52, the grid tile   */

/* ── Mount status ────────────────────────────────────────────────────────
 *
 * LK_PACK_OK, then one code per refusal. The pica codes are carried through
 * unchanged in meaning (a bad magic is LK_PACK_ERR_MAGIC whether pica or this
 * mount noticed), and the three leafos-only refusals are the ones the pack
 * contract adds on top: no art section, no releases, more releases than the
 * grid holds. A caller that only logs the number and a caller that prints
 * lk_pack_status_name() read one source. */
#define LK_PACK_OK 0
#define LK_PACK_ERR_ARG (-1)      /* NULL core, NULL bytes, len == 0        */
#define LK_PACK_ERR_MAGIC (-2)    /* the 4-byte magic is not "PICA"         */
#define LK_PACK_ERR_VERSION (-3)  /* not a v2 image                         */
#define LK_PACK_ERR_CRC (-4)      /* header CRC, table count, bad descriptor */
#define LK_PACK_ERR_BOUNDS (-5)   /* truncated: a section outside the window */
#define LK_PACK_ERR_IO (-6)       /* the vtable read failed                 */
#define LK_PACK_ERR_NO_ART (-7)   /* opens, but carries no release art      */
#define LK_PACK_ERR_EMPTY (-8)    /* opens, but has no records/releases     */
#define LK_PACK_ERR_TOO_MANY (-9) /* more releases than LK_PACK_MAX_RELEASES */
#define LK_PACK_ERR_SMALL (-10)   /* the caller's buffer is too small       */
#define LK_PACK_ERR_MISSING (-11) /* that release carries no art of that kind */

/* The one source of the words: the panel line and a host's log both read it.
 * "" for LK_PACK_OK, "UNKNOWN PACK STATUS" for a code that is not one of
 * these. */
const char *lk_pack_status_name(int status);

/* ── Mount / unmount ─────────────────────────────────────────────────────
 *
 * lk_pack_mount() opens `len` bytes at `bytes` through pica's reader, refuses
 * unless every check passes (see the status codes), and only then takes
 * ownership of the WINDOW: the bytes stay the caller's and must not move
 * while the pack is mounted (they are linear memory in the module, exactly
 * like a bound cover). On any refusal the previous mount is untouched, and
 * an unmounted core stays unmounted.
 *
 * A successful mount also arms the BROWSE grid's item count to the number of
 * releases (the crate is the grid's item source, so the pointer path resolves
 * every release, not just the first eight) and refreshes the medallion
 * snapshot for the current release. Unmounting restores both, and clamps a
 * cursor that no longer has a cell under it.
 *
 * WHY THE ARMING IS NOT OPTIONAL: `lk_browse_draw` reads the release list, but
 * every INPUT path resolves against `crate.count` — the pointer tap's cell
 * bound (input.c), the absolute select's bound, the wheel's selection clamp.
 * A mount that left the demo eight would paint sixteen cells and make cells
 * 8..15 unselectable, so half the catalog could never become the current
 * release. `pack-reach` measures all sixteen.
 *
 * THE COST, one byte, named: `crate.count` is persisted (save.c, blob offset
 * 37), so a save taken while mounted records the catalog's row count and a
 * resume WITHOUT the catalog shows that many placeholder cells. The device
 * remounts the pack at boot, so the two agree; `PACKSTATE`
 * (tests/test_core.c) pins that this is the ONLY persisted byte a mount
 * moves.
 *
 * ── AND PLAYING'S TRANSPORT QUEUE (weaver) ───────────────────────────────
 * A mounted catalog is also what makes NEXT / PREV mean something. The
 * transport is a weaver queue: the mount loads the CURRENT release's records
 * in `track_no` order (weaver_load_release, the pin's loader), and moving the
 * BROWSE selection to another release reloads it — so the queue is always
 * "the tracks of the release the grid is on". next/prev move the queue's
 * cursor; the queue decides which track plays. `crate.count` is the GRID's
 * row count and is not consulted by the transport at all: it counts releases,
 * and a transport that stepped it was advancing albums, not tracks.
 *
 * The queue is state, and it is deliberately NOT in the LK01 save blob (32
 * bytes, save.c): the blob is settings-shaped and frozen, and a queue is a
 * projection of a catalog the blob cannot carry (a mount names memory, so a
 * resume cannot replay it). src/pack.c static-asserts LK_SAVE_LEN so a queue
 * byte cannot creep into the wire by accident. The queue lives in this
 * region, in the arena, re-derived on every mount and on every release
 * change. Repeat mode is the queue's (WEAVER_REPEAT_*), not a setting: the
 * mount keeps it, because a load does not reset the mode.
 *
 * INTEGER ONLY, no allocation: the release table is fixed at
 * LK_PACK_MAX_RELEASES entries and the enumeration walks the record section
 * once, in pack order. */
int lk_pack_mount(struct lk_core *c, const uint8_t *bytes, uint32_t len);
void lk_pack_unmount(struct lk_core *c);

/* 1 when a pack is mounted, 0 otherwise (and 0 for a NULL core). */
int lk_pack_mounted(const struct lk_core *c);

/* ── The release list (BROWSE's item source when a pack is mounted) ───────
 *
 * A pica image has no release table: a RELEASE is the set of records sharing
 * album_id, and art is addressed per release (§7.5). So the mount enumerates
 * releases by walking the record section once and deduplicating album_id in
 * ASCENDING id order — the same order as the art table, so the tile for
 * release i and its entry are one index, not a search.
 *
 * The caption is the FOLDED TITLE of the release's lead track (the lowest
 * track_no among its records) for one reason that is a property of the
 * frozen wire, not a preference: a pica v2 record has title_sid and no
 * release-title field exists anywhere in the format, and the shipped pack
 * carries no album names at all (verified: none of the 16 Discogs release
 * titles is in its string table). A tile therefore shows the one drawable
 * title the release owns. */
int32_t lk_pack_release_count(const struct lk_core *c);

/* The release id (the pack's album_id / art-table key) at `idx`, or 0 for an
 * index outside [0, count). */
int32_t lk_pack_release_id(const struct lk_core *c, int32_t idx);

/* Folded title bytes of release `idx` into `out` (cap `cap`, length in
 * `len`). PICA_OK-shaped: returns LK_PACK_OK, or LK_PACK_ERR_ARG /
 * LK_PACK_ERR_SMALL; LK_PACK_ERR_MISSING for an index with no release. The
 * bytes are the caller's; nothing points into core state. */
int32_t lk_pack_release_title(const struct lk_core *c, int32_t idx,
                              uint8_t *out, uint32_t cap, uint32_t *len);

/* The CURRENT release: the BROWSE cursor, clamped into the release list (the
 * cursor is a virtual cell index — leafos_browse.h — so it can run past the
 * last release). This is the release PLAYING's medallion shows and the one
 * BROWSE accents. -1 when no pack is mounted. */
int32_t lk_pack_current(const struct lk_core *c);

/* The AUDIO descriptor of the record the transport is ON, read from the pack's
 * AUDIO frame. leafos restates pica's four values rather than exposing pica's
 * struct: this header stays pica-free (the constants below are pica's numbers,
 * asserted equal in src/pack.c).
 *
 * `asset` is a content address — the first four bytes of the audio's sha256 — so
 * a host resolves it to `audio/<sha256>.mp3` through the pack's asset manifest.
 * `0` means the parameters are known while the bytes are not provisioned yet
 * (a legal pack state, and a playback refusal); it is NOT "no audio".
 *
 * Returns 1 when the descriptor was read, 0 when there is no mount, no current
 * transport entry, no matching record, or the record carries no AUDIO frame. The
 * out parameter is written ONLY on 1. Control path: call it when the transport
 * entry changes, not per frame. */
#define LK_AUDIO_CODEC_NONE 0u /* the record states no audio metadata at all */
#define LK_AUDIO_CODEC_MP3 1u  /* minimp3 is the device decoder */
typedef struct lk_audio_desc {
  uint8_t codec;        /* LK_AUDIO_CODEC_* */
  uint8_t channels;     /* 1 or 2; 0 only alongside codec NONE */
  uint32_t sample_rate; /* bare Hz, not kHz: 44100 */
  uint32_t asset;       /* content-addressed audio id; 0 = not provisioned */
} lk_audio_desc_t;

int lk_audio_current(const struct lk_core *c, lk_audio_desc_t *out);

/* THE RECORD ORDINAL of the record the transport is on: its index in the pack's
 * record section — the `i` in `pica_record_at(&cat, i, &rec)` — or -1 when there
 * is no mount, no current transport entry, or no record matching that entry.
 *
 * THIS IS THE NUMBER `lk_record_bind` WANTS (leafos_user.h "WHICH record"), and
 * the host cannot derive it. `lk_pack_current` / `lk_pack_release_id` report a
 * RELEASE (an index into the release list, keyed by `album_id`), while the user
 * image's LIKED bitset — and therefore the transport's like verb — is addressed by
 * RECORD. The two are different numbering spaces: the shipped fixture happens to
 * be ten records over ten releases, but a release with a track list has more
 * records than releases, so "release 3" is not "record 3" and never was. The
 * only map from a transport entry to a record index is pica's reader, which is
 * behind this header — so the catalog owner answers, and nobody guesses.
 *
 * -1 is NEVER a valid bind (an index the bitset cannot address), so a host that
 * binds it anyway is refused by `lk_record_bind` rather than landing on record 0.
 *
 * THE WALK IS SHARED, NOT REPEATED: this and `lk_audio_current` locate the
 * current record through ONE helper in `src/pack.c` (`find_current_record`), so
 * the ordinal is the index of the very record whose descriptor the other accessor
 * read. Cost is one pass over the record section per call — a control-path read
 * (call it when the transport entry changes), never a render-path one. Pure read:
 * no render, no tick, no allocation, no write. */
int32_t lk_record_ordinal_current(const struct lk_core *c);

/* 1 when release `idx` carries art of `kind` (LK_PACK_ART_*), 0 otherwise
 * (including an out-of-range index and an unmounted core). A size query
 * through pica_release_art_at: geometry only, not one pixel byte. */
int32_t lk_pack_has_art(const struct lk_core *c, int32_t idx, uint8_t kind);

/* Copy release `idx`'s `kind` artefact into `out` as the wire stores it:
 * `2*w*h` bytes of u16 LE RGB444, `(r << 8) | (g << 4) | b`. Geometry in
 * `*w`, `*h`, `*fmt` (1 = RGB444). LK_PACK_ERR_SMALL means `cap` was short
 * (geometry still written, not one byte written); LK_PACK_ERR_MISSING means
 * the release has no such artefact. Undithered, unscaled — the caller dithers
 * at blit, because that is the only place with destination coordinates. */
int32_t lk_pack_art(const struct lk_core *c, int32_t idx, uint8_t kind,
                    uint8_t *out, uint32_t cap, uint16_t *w, uint16_t *h,
                    uint16_t *fmt);

/* Bytes the last successful mount read through the window, and bytes every
 * art call since then read. The first is the "bounded window" measurement the
 * pack deliverable reports; the second is how much of the image a draw
 * actually touched. Integer counters, reset by each mount; 0 before one.
 *
 * lk_pack_load_reads is the THIRD window consumer and it is separate on
 * purpose: the transport's queue is filled by weaver's pica-backed loader, and
 * that loader walks the whole record section twice (weaver/src/load_pica.c:
 * "a full catalog scan is O(record_count^2)"). Those bytes are neither the
 * mount's bounded window nor a draw's art, so counting them as either would be
 * a lie: this counter is what the last release-changes cost, cumulative since
 * the mount. It is paid ONCE per selection, never per frame. */
uint32_t lk_pack_mount_reads(const struct lk_core *c);
uint32_t lk_pack_art_reads(const struct lk_core *c);
uint32_t lk_pack_load_reads(const struct lk_core *c);

/* ── The two draw sites ──────────────────────────────────────────────────
 *
 * lk_pack_draw_tile: release `idx`'s TILE art at (x, y), one pixel per pixel
 * (52x52, no scaler — pica/docs/FORMAT_V2.md §8: a size either exists on the
 * wire or does not), each pixel quantised with the frame writer's own dither
 * at its PANEL coordinate, so the dither is applied once, at the blit.
 * Returns 1 when art was painted and 0 when the release has none (the caller
 * draws its placeholder instead), so "no art" is a value, not a silent blank.
 *
 * lk_pack_draw_medallion: the snapshotted MEDALLION, rotated by the medallion
 * angle and clipped to the one centre circle — the same inverse map, the same
 * rounding and the same clamp the host-bound cover uses
 * (src/components/medallion.c lk_cover_blit_medallion), applied to the pack's
 * snapshot instead of the
 * cover's. Returns the destination rows painted (0 = nothing to draw).
 *
 * Both no-op on an unmounted core, and neither allocates. */
int lk_pack_draw_tile(struct lk_core *c, int32_t idx, int x, int y);
int lk_pack_draw_medallion(struct lk_core *c, int cx, int cy, int r);

/* 1 when the medallion snapshot holds pack art (so the centre composer draws
 * it instead of the host-bound cover), 0 otherwise. */
int lk_pack_medallion_ready(const struct lk_core *c);

/* One tick's worth of pack housekeeping: if the current release moved, reload
 * the medallion snapshot. Called once per tick from lk_tick (src/tick.c) — a
 * frame must stay a pure function of state (AGENTS.md §2 D5), so the snapshot
 * is loaded in the tick, never in a draw body. A no-op with no mount. */
void lk_pack_tick(struct lk_core *c);

/* Zero the mount's arena region and park it UNMOUNTED. Called once by lk_init
 * (src/tick.c): the arena tail is not zeroed by the carve, so "no pack" has to
 * be established rather than assumed. Not a public control — a host unmounts
 * with lk_pack_unmount. */
void lk_pack_reset(struct lk_core *c);

#endif /* LEAFOS_PACK_H */
