# KIN Sync — Desktop Companion App Specification

**Status:** draft v0.1 — the wire protocol and sync engine are underspecified
today; this document is the contract for turning "a raylib app with three tabs"
into an iTunes-class wired companion.

**Role.** KIN Sync is the **wired** companion to the Apollo510D Lite: it
manages the device's music library over the Composite USB port (MSC for bulk
transfer, CDC for control/sync), mirrors the device UI over KDP (BLE or
replay), and provides the desktop-side library that outlives any one sync
session. iTunes for a 240×240 round player — without the bloat.

---

## 1. Current state (honest baseline)

| Area | Today | Weakness |
|---|---|---|
| CDC protocol | Line-based ASCII: `PING INFO STORAGE STATUS PAUSE STOP NEXT PREV PLAY SEEK VOLUME PUT DEL LIST GET TRACKS COUNT SCAN/RESCAN` (`src/cdc_protocol.c`) | No sessions, no error taxonomy beyond `ERR <msg>`, no checksums, no resume, no progress, no binary-safe bulk transfer |
| Catalog | Host builds it: mutagen reads ID3 on the mounted FAT32 volume, pushes records, device stores `.kin/catalog.bin` (32-byte header + 320-byte records, `kin_catalog_format.h`) | Fields: id/path/title/artist/album/duration/year/track/art offsets only. No genre, disc, rating, play count, playlist membership |
| Desktop app | raylib, Devices/Library/Catalog tabs (`desktop/main.c`, `kin_sync.c`) | No search/sort/multi-select, no sync state machine, no capacity planning, no safe eject, no metadata editing |
| Playback control | `PLAY/PAUSE/STOP/NEXT/PREV/SEEK/VOLUME` exist | No now-playing query, no position polling, no EQ/gapless hooks |
| KDP mirror | Desktop Mirror tab + replay tool, byte-exact conformance | Bonus surface; must not gate sync work |

**What is genuinely solid and must not be thrown away:** the catalog record
`id = fnv1a(path)` stability, the "count header before records" response
convention, the dual-validation catalog encode/decode (host may have rewritten
the card), and the KDP conformance corpus.

---

## 2. Design principles

1. **Wired and deterministic.** No cloud, no streaming, no DRM. Sync is a
   local, resumable, auditable operation.
2. **The desktop library is the source of truth for metadata; the device is
   the source of truth for usage** (play counts, ratings, last-played). Every
   other conflict resolves by rule, never by dialog.
3. **Sync is a plan, then a transfer, then a commit.** The device catalog
   already has a `generation` counter; the desktop keeps a mirror of it.
   Everything is staged; nothing is applied piecemeal.
4. **Idempotent transfers.** Every bulk operation is resumable by offset and
   verified by CRC32. Power loss mid-sync leaves a consistent state.
5. **Backward compatibility at the wire level.** v1 line commands keep
   working; v2 adds a negotiated session mode. A v2 client must still talk to
   a v1-era device (feature-detect via `INFO`).
6. **No malloc on device, 1.07 MiB app partition.** Protocol design assumes a
   few KB of device RAM for buffers and bounded flash for new stores.

---

## 3. Feature surface (iTunes parity + community requests)

Legend: **P0** = core sync (next milestone), **P1** = parity, **P2** =
community stretch.

| Feature | iTunes equivalent | KIN Sync | Phase |
|---|---|---|---|
| Import library (drag-drop, folder) | Add to Library | Import into desktop library + copy to device | P0 |
| Browse by artist/album/title | Library grid | Library tab with grouping + sort | P0 |
| Search | Search bar | Instant filter across title/artist/album | P0 |
| Multi-select + batch ops | Cmd-click, right-click | Multi-select, batch add-to-device/playlist | P0 |
| Device capacity view | iPhone capacity bar | Device tab: free/total, per-album sizes, "will fit" check | P0 |
| Sync (two-way) | Auto-sync | Explicit or auto-on-connect; plan → transfer → commit | P0 |
| Safe eject | Eject | Flush, finalize catalog, then unmount | P0 |
| Metadata edit (title/artist/album/year/track) | Get Info | Edit → write ID3 on volume + update catalog | P1 |
| Playlists | Playlists sidebar | Create/edit/reorder on desktop; stored on device | P1 |
| Smart playlists | Smart Playlists | Rule-based (rating, year, recently added, play count) | P1 |
| Ratings + play counts | ★ rating, plays column | Device records, syncs back, desktop displays/sorts | P1 |
| Now playing + progress | Player controls | Now Playing pane: control + position + cover | P1 |
| Cover art grid | Cover Flow / grid | Grid from embedded art; thumbnails via KDP LOD | P1 |
| Genre/disc/composer fields | Get Info extended | Catalog v2 fields | P1 |
| Duplicate detection | Duplicates | Same title+artist+duration across paths | P2 |
| Gapless metadata | Gapless albums | Album start/end offsets in catalog v2 | P2 |
| Lyrics | Lyrics pane | ID3 USLT pass-through + display | P2 |
| Audiobook position | Audiobooks | Bookmark per track (device persists, syncs back) | P2 |
| EQ presets | Equalizer | Preset enum sent to device DSP chain | P2 |
| Sleep timer | — | Timer on device, set from desktop | P2 |
| Scrobble export | Last.fm | CSV/Last.fm submit from play history | P2 |
| Backup/restore library | iTunes Library.xml | Single-file export/import | P2 |
| Crossfade | Crossfade | Device DSP setting (blocked on audio pipeline) | P2 |

**Explicit non-goals:** DRM, cloud sync, wireless sync of the library,
transcoding (device plays MP3 via dr_mp3 only), video, podcast feeds,
AppleScript/automation bridges.

---

## 4. Data model

### 4.1 Desktop library (host-side)

A single-file database (SQLite or a JSON document store; desktop app is C —
JSON via a vendored parser is preferred to keep the raylib build simple):

```
Library
├── tracks[]        path, title, artist, album, album_artist, genre, year,
│                   track_no, disc_no, duration_ms, bitrate, format, rating,
│                   play_count, last_played, date_added, file_size,
│                   art_embedded (bool), art_hash (sha1 of embedded art),
│                   bookmark_ms, lyrics_present
├── playlists[]     id, name, smart (rules JSON), entries[] (track ids, ordered)
├── device_snapshot catalog_generation, device_free_bytes, last_sync, per-path state
└── history[]       play events (for scrobbles + smart playlists)
```

The device identity is `INFO`-derived (name + serial); the library keyed on
track id (`fnv1a(path)`) so it survives volume reordering.

### 4.2 Device catalog v2 (`.kin/catalog.bin`)

v1 record (320 bytes, `kin_catalog_format.h`) is frozen. v2 extends it via the
existing `version` header field and a new `record_bytes`; **the file format
must remain self-describing** (the current encode/decode already validates
both directions — keep that discipline). v2 additions:

```
u32 id, duration_ms, audio_offset, art_offset, art_length   (unchanged)
u16 year, track_number, disc_number, rating (0-5), play_count
u32 last_played_epoch, bookmark_ms
u8  art_format, flags
u8  genre[32], composer[64]
char path[100], title[64], artist[64], album[64]             (unchanged)
```

Device-side storage: a new `.kin/playlists.bin` (fixed-size records, same
pattern as the catalog: header + records + generation + dual-slot commit
like `bond_store`) and `.kin/usage.bin` for per-track play counts/ratings so
metadata re-syncs never destroy usage data.

### 4.3 Cover art

Art stays **embedded in the MP3** (device already locates it via
`art_offset/art_length`). The desktop extracts it for its grid; KDP mirrors it
to clients as a resource with LOD escalation (thumbnail → full). The device
never stores a separate art database.

---

## 5. Sync engine

### 5.1 State

```
sync_state = IDLE | PLANNING | TRANSFERRING | COMMITTING | CONFLICT | ERROR
```

### 5.2 Reconcile (two-way, rule-based)

Keys are track ids (`fnv1a(path)`). For each side, compare `(id, catalog
generation)`:

| Desktop | Device | Action |
|---|---|---|
| missing | present | keep (device-only track, e.g. added via MSC drag-drop) → import into desktop library |
| present | missing | candidate add → include in transfer plan (respecting capacity) |
| both, metadata differs | — | desktop metadata wins (device catalog is a mirror) |
| both, usage differs | — | device usage wins (play count/rating/last-played merge into desktop) |
| both, both differ | — | both apply: metadata from desktop, usage from device |
| path moved | stale path | re-key by id; update path |

### 5.3 Plan → Transfer → Commit

1. **Plan.** Desktop computes the diff, estimates device delta
   (`SUM(duration × 128 kbit/s + art)`), calls `STORAGE`; if the delta exceeds
   free space, the plan fails with a per-album report ("Kill Bill Vol. 1
   would need 42 MB; device has 9 MB free") — never a silent partial sync.
2. **Transfer.** File push = `PUSH <path> <size> <crc32>` then chunked data
   with per-chunk ACK (below); catalog record updates = `PUT` (v2 payload).
   Every step is idempotent and resumable.
3. **Commit.** Device rebuilds `.kin/catalog.bin` (generation += 1) in a
   staging slot and swaps atomically (dual-slot, as the bond store does).
   Only then does the desktop mark the sync complete and persist its snapshot.

### 5.4 Conflict surface

Conflicts are structural only (device full, path invalid, file unreadable).
Metadata conflicts never ask — the rules above decide. The sync log records
every decision for audit.

---

## 6. CDC transport v2

### 6.1 Modes

- **v1 line mode** (default, unchanged): existing commands keep working;
  needed for tooling (`tools/kin_sync.py`) and humans.
- **v2 session mode** (negotiated): `HELLO <proto> <features>` from the host,
  device replies `HELLO-OK <version> <features>`; after that the host may use
  binary commands. `BYE` ends the session. A v1-only device replies
  `ERR unknown` to `HELLO` and everything proceeds in v1 mode.

### 6.2 Response envelope

Every response is one of:

```
OK                                  — no payload
OK <u32 len>\n<binary len bytes>    — typed payload (catalog record, file chunk)
ERR <u16 code> <text>\n             — machine code + human text
PROGRESS <u32 done> <u32 total>\n   — async, only during transfers
```

Error codes (frozen, v1's free-text `ERR` remains valid for v1 commands):

| Code | Meaning |
|---|---|
| 0x01 | no such track/file |
| 0x02 | catalog busy or locked (device is scanning) |
| 0x03 | checksum mismatch |
| 0x04 | out of space |
| 0x05 | bad offset (resume outside file) |
| 0x06 | unsupported feature |
| 0x07 | malformed command |
| 0x08 | device busy (playback head) |

### 6.3 Bulk transfer (idempotent, resumable)

```
PUSH <path> <u64 size> <u32 crc32>
  -> OK READY <u32 chunk_size>
  host: <chunk bytes>  (chunk_size, fixed; last chunk may be short)
  -> ACK <u32 offset>
  host: <chunk bytes>...  (re-send from ACK offset on CRC failure)
  ...
  host: PUSH-FIN <path>
  -> OK COMMITTED <u32 bytes>
PUSH-RESUME <path> <u64 size> <u32 crc32>
  -> OK <u32 offset>     (device reports how much it already holds)
```

Rules: the device ACKs every chunk (CDC is flow-controlled; the host paces to
the ACK — no buffering assumptions), the host never sends more than one chunk
in flight, CRC32 covers the whole file and is verified at FIN, chunk size is
device-negotiated (512 B..8 KB), and `PUSH-RESUME` makes power loss mid-sync
cost only the in-flight chunk. `PULL <path>` mirrors this for device→desktop
(backup, art extraction when MSC is unavailable).

### 6.4 Session rules

- Timeout: device drops a session after 5 s without traffic; host must
  heartbeat (`PING`) at 2 s during long transfers (transfers are paced by
  ACKs anyway, so this only affects idle phases).
- Concurrency: one session, one transfer at a time. `SCAN`/playback commands
  still work between transfers; the device defers them if a transfer is in
  flight (`ERR busy` 0x08) rather than corrupting state.
- The device RX path must never block forever on a partial line: v2 adds
  a hard line-length cap and the session parser treats a timed-out partial
  command as `ERR malformed`.

---

## 7. UI spec

Window: single 1280×800 window, left sidebar, content pane, bottom status
bar. Tabs (sidebar):

| Tab | Content | Phase |
|---|---|---|
| **Library** | Grouped/sortable grid (cover art when available), search field, multi-select, import button, context menu (edit, add to playlist, send to device) | P0 |
| **Device** | Capacity bar + per-album size list, selective-sync checkboxes, playlists on device, sync now / eject buttons, last-sync time | P0 |
| **Sync** | Plan preview (N add / M update / K remove, delta bytes), transfer progress, decision log, conflict panel (structural only) | P0 |
| **Now Playing** | Cover (KDP-rendered), title/artist/album, position scrubber (SEEK), PLAY/PAUSE/NEXT/PREV, VOLUME | P1 |
| **Playlists** | Playlist tree (incl. smart), drag-reorder, rule editor | P1 |
| **Catalog** | Raw device catalog browser (id, path, generation) — the debugging/audit view | P1 |
| **Mirror** | KDP canvas (live over BLE or fixture replay) | done (replay), live later |

Interaction rules: destructive ops confirm once; all operations are
background-threaded (the raylib UI must never block on CDC I/O — same lesson
as the earlier connect crash fixes); every long operation shows a progress
line in the status bar.

---

## 8. Firmware contract (device-side work this spec requires)

1. **Catalog v2** (`src/kin_catalog_format.c`): extend record, keep
   self-describing encode/decode, bump `version`, keep generation semantics.
2. **CDC v2 parser** (`src/cdc_protocol.c`): session mode, binary responses,
   chunked `PUSH/PULL` with ACK pacing + CRC + resume, line-length caps.
3. **`.kin/playlists.bin` + `.kin/usage.bin`**: fixed-record stores, dual-slot
   commit, generation counters (pattern: `bond_store`).
4. **Playback integration**: persist play-count/rating/last-played on
   track end; expose `NOWPLAYING` query; honour `BOOKMARK` for audiobook
   tracks (P2).
5. **Safe eject**: `EJECT` flushes FAT32 (f_sync), closes the catalog file,
   then the host unmounts MSC; device resumes normal catalog access on the
   next `SCAN`/session.
6. **Device-side scan parity**: device can rebuild the catalog itself
   (`SCAN` exists); v2 keeps both paths consistent via generation checks.

Constraints honoured throughout: no malloc (all stores static), record sizes
bounded (320 B catalog v2 target ≤ 512 B), CDC RX buffered in a single 1-4 KB
ring, flash budget 1.07 MiB.

---

## 9. Milestones

**M0 — Transport v2 (foundation).** CDC session mode + envelope + error codes
+ chunked PUSH/PULL with ACK/CRC/resume. Tests: host-side protocol tests
(mirror the KDP fixture discipline: golden byte streams for PUSH/ACK/resume).
_Unblocks everything else._

**M1 — Sync engine + Library tab (P0 features).** Catalog v2 (genre/disc/
rating/play_count), reconcile rules, plan→transfer→commit, capacity planning,
Library search/sort/multi-select/import, Device capacity view, safe eject.

**M2 — Metadata & playlists (P1).** Metadata editing → ID3 write on volume +
catalog update, playlists + smart playlists, ratings/play-count sync-back,
Now Playing pane, cover grid.

**M3 — Community surface (P2).** Gapless, lyrics, audiobook bookmarks, EQ
presets, duplicates, sleep timer, scrobble export, library backup.

Each milestone keeps `make test`/CI green and lands behind a feature toggle
where the device side isn't ready.

---

## 10. Acceptance criteria (how we know the spec is real)

- A v2 session can push 10,000 MP3s to an empty device, survive power loss at
  a random point, resume, and finish with a CRC-verified catalog and zero
  duplicate transfers.
- Two-way sync converges: metadata edits on desktop and play-count growth on
  device both land, and a second sync is a no-op (generation unchanged).
- A device that is 90% full shows a per-album capacity report instead of a
  partial copy.
- `tools/kin_sync.py` still works (v1 mode) against the same device.
- The KDP mirror keeps passing its conformance corpus — sync and mirror are
  independent surfaces.
