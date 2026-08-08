# KIN Sync — Desktop Companion App Specification

**Status:** draft v0.4 — filesystem layout, playlist format, ID3 write-back,
device enumeration, first-run flow, concurrency model, session timeout
parameterized. P2 features moved to roadmap. Acceptance criteria fixed.
Playlist entry track_id, record padding, art_hash definition,
per_path_state schema, sync_queue in schema, CRC timing clarified,
library directory specified, v1→v2 upgrade path.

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
| Genre/disc/composer fields | Get Info extended | Catalog fields (§4.2) | P1 |

**P2 features** (defined in `docs/ROADMAP.md`, not this spec): gapless,
lyrics, audiobook bookmarks, EQ presets, duplicate detection, sleep timer,
scrobble export, library backup, crossfade.

**Explicit non-goals:** DRM, cloud sync, wireless sync of the library,
transcoding (device plays MP3 via dr_mp3 only), video, podcast feeds,
AppleScript/automation bridges.

---

## 4. Data model

### 4.1 Desktop library (host-side)

SQLite via the public-domain amalgamation (`sqlite3.c` + `sqlite3.h`, dropped
into `desktop/`). No build system changes required — it compiles as C.

**Library directory:** `~/Music/KIN/` (macOS) or `~/Music/KIN/` (Linux).
MP3 files are copied here on import. The directory is created on first launch.
The SQLite database lives alongside it at `~/.kin/sync.db`. User can
relocate the library directory in preferences; the database stores the
current path.

Schema (source of truth for metadata; device catalog is a mirror):

```
tracks         path TEXT PK, title, artist, album, album_artist, genre,
               year, track_no, disc_no, duration_ms, bitrate, format,
               rating, play_count, last_played, date_added, file_size,
               art_embedded BOOL, art_hash TEXT, bookmark_ms,
               lyrics_present BOOL

playlists      id INTEGER PK, name, smart BOOL, rules_json TEXT

playlist_entries  playlist_id, track_id (fnv1a(path)), position

device_snapshot   device_id TEXT PK, catalog_generation, device_free_bytes,
                  last_sync TIMESTAMP, per_path_state JSON

`per_path_state` stores per-track sync state as a JSON object keyed by
track path. Each value is `{"status":"synced","device_generation":N}` or
`{"status":"pending","reason":"add"|"update"|"remove"|"re-key"}`. This lets
the desktop detect which tracks are stale (generation mismatch) without
re-parsing the full catalog. Populated during commit, read during plan.

history        timestamp, track_path, event (play/skip/complete)

sync_queue     track_path TEXT PK, added_at TIMESTAMP,
               source TEXT ('track'/'album'/'playlist'), source_name TEXT
```

Field notes:
- `art_hash`: SHA-256 prefix (first 8 bytes, as hex string) of the embedded
  cover art bytes. Used to detect art changes without re-reading the full
  image — the desktop compares `art_hash` against the device catalog's
  `art_offset/art_length` to decide if re-syncing art is needed.
- `per_path_state`: see `device_snapshot` definition below.

SQLite gives us: search/sort/group by any field (P0), smart playlists as
SQL WHERE clauses (P1), ACID transactions for sync sessions, and crash
safety without manual atomic-rename discipline. The `sqlite3` CLI is the
debugging interface.

The device identity is `INFO`-derived (name + serial); the library is keyed on
track id (`fnv1a(path)`) so it survives volume reordering.

### 4.2 Device catalog (`.kin/catalog.bin`)

Single-version format. Header (32 bytes) + fixed-size records (536 bytes).
The format is self-describing: encode/decode validates both directions, and
`record_bytes` in the header tells the decoder the exact record width.

**Header (32 bytes):**

```
Offset  Size  Type     Field
──────  ────  ───────  ─────
 0       6    char[6]  magic       "KINCAT"
 6       2    u16      record_bytes  536
 8       4    u32      record_count
12       4    u32      generation   bumped on every rebuild
16      16    char[16] reserved     zero
```

**Record (536 bytes):**

Fields sum to 430 bytes. Bytes 430–535 (106 bytes) are reserved padding,
zero-filled. Encode writes zero; decode rejects nonzero padding (forward-
compatible: a future reader can assign meaning to reserved bytes without
breaking old encoders).

```
Offset  Size  Type     Field
──────  ────  ───────  ─────
 0       4    u32      id                  fnv1a(path), survives reorder
 4       4    u32      duration_ms
 8       4    u32      audio_offset        first MPEG frame past ID3 tag
12       4    u32      art_offset          byte offset into MP3, 0 = none
16       4    u32      art_length          bytes of art in MP3
20       2    u16      year
22       2    u16      track_number
24       1    u8       disc_number         0 = unknown
25       1    u8       art_format          id3_art_format_t
26       2    u16      play_count          saturates at 0xFFFF
28       1    u8       rating              0 = unrated, 1–5 stars
29       1    u8       [pad]
30       4    u32      last_played_epoch   Unix seconds, 0 = never
34       4    u32      bookmark_ms         0 = none
38       4    u32      flags               bit field (see below)
42      32    char[32] genre               NUL-terminated
74      64    char[64] composer            NUL-terminated
138    100    char[100] path                relative to volume root, leading /
238     64    char[64] title
302     64    char[64] artist
 366     64    char[64] album
 430    106    uint8[106] [pad]         reserved, zero-filled
```

**Flags (u32, little-endian):**

```
Bit  Name            Meaning
───  ────            ───────
 0   has_lyrics      ID3 USLT frame present
 1   is_audiobook    bookmark_ms is meaningful
 2   gapless_start   first MPEG frame is a gap (album gapless)
 3   gapless_end     last MPEG frame is silence
 4   explicit        content rating flag
 5   compilation     various-artists compilation
 6   device_only     MSC drag-drop only, don't sync from desktop
 7   kdp_mirror      cover art available for KDP LOD
 8–31 reserved       zero; allocate from here as features land
```

Encode/decode validates `record_bytes == 536` and rejects nonzero reserved
flag bits (forward-compatible: a reader rejects records using bits it
doesn't understand).

**Device-side storage:** `.kin/playlists.bin` (fixed-size records, same
pattern: header + records + generation + dual-slot commit like `bond_store`)
and `.kin/usage.bin` for per-track play counts/ratings so metadata re-syncs
never destroy usage data.

### 4.3 Cover art

Art stays **embedded in the MP3** (device already locates it via
`art_offset/art_length`). The desktop extracts it for its grid; KDP mirrors it
to clients as a resource with LOD escalation (thumbnail → full). The device
never stores a separate art database.

### 4.4 Device filesystem layout

```
/MUSIC/                  MP3 files (synced or drag-dropped via MSC)
/.kin/                   Device state directory
/.kin/catalog.bin        Track catalog (§4.2)
/.kin/playlists.bin      Playlist store (§4.5)
/.kin/usage.bin          Per-track usage (play count, rating, last played)
/.kin/sync_tmp           Temporary file during PUSH (renamed to /MUSIC/ on commit)
```

- `/.kin/` is created by the firmware on first boot or first `SCAN`.
- `/.kin/sync_tmp` holds the in-progress file during a PUSH transfer.
  On `PUSH-FIN`, the device renames `sync_tmp` → `/MUSIC/<path>`. This
  ensures a power loss mid-transfer leaves either the old file or nothing —
  never a half-written MP3.
- The desktop creates `/.kin/` if absent when it first connects (via a
  `MKDIR .kin` command or by the device auto-creating on `HELLO`).

### 4.5 Playlist storage (`.kin/playlists.bin`)

Fixed-record format, same pattern as the catalog: header + records +
generation + dual-slot commit.

**Header (32 bytes):** identical structure to catalog header (magic, record_bytes, count, generation).

**Playlist record (256 bytes):**

```
Offset  Size  Type     Field
──────  ────  ───────  ─────
 0       4    u32      id             stable id (fnv1a(name))
 4       4    u32      track_count    number of tracks in playlist
 8       4    u32      total_duration_ms
12       1    u8       flags          bit 0: smart, bit 1–7: reserved
13     127    char[127] name          NUL-terminated playlist name
140    116    char[116] [pad]         reserved, zero
```

**Playlist entry records (8 bytes each, stored in a separate file
`.kin/playlist_entries.bin`):**

```
Offset  Size  Type     Field
──────  ────  ───────  ─────
 0       4    u32      playlist_id    matches playlist record id
 4       4    u32      track_id       matches catalog record id (fnv1a(path))
```

Track references: entries store a track id (`fnv1a(path)`) — NOT a path.
Position/order is determined by the entry's file offset (entry 0 = first
track, entry 1 = second, etc.). If the track is removed from the device,
the entry becomes dangling and is cleaned up on the next sync or `SCAN`.

Smart playlists (P1) store their rules in the desktop SQLite database
(`playlists.rules_json`). The device only stores the resolved track list —
it does not evaluate smart playlist rules.

### 4.6 ID3 write-back (P1)

Metadata edits flow through the CDC protocol, not MSC:

1. Desktop updates its SQLite database.
2. Desktop sends `PUT <path> <record_bytes>` with the updated catalog record.
3. Device writes the catalog record to `.kin/catalog.bin`.
4. Device opens the MP3 file, locates the ID3v2 tag (via `audio_offset`),
   and updates the relevant frames (TIT2, TPE1, TALB, TDRC, TRCK, TCON).
5. Device closes the file. FAT32 cluster chain is unchanged (metadata is
   within the existing tag, not extending the file).

**Constraints:**
- ID3v2.3 or ID3v2.4 frames are updated in place when the new tag fits the
  existing frame size. If the new tag is larger, the device rewrites the
  entire ID3v2 block (shift + update cluster chain). This is rare (most
  edits are within existing bounds).
- ID3v1.1 tag is also updated for backward compatibility with older players.
- The device does NOT read or parse ID3 on the desktop's behalf — the
  desktop already has the tags via mutagen. The device only writes.
- Files without an existing ID3v2 tag get a minimal one created (TIT2 + TPE1
  + TALB + TDRC + TRCK + TCON). This is a rare edge case (most MP3s have
  tags).

### 4.7 First-run and empty state

**Fresh device (no `/.kin/`):**
- Firmware creates `/.kin/` on first boot or first CDC `HELLO`.
- Catalog is empty (0 records). `SCAN` triggers an ID3 scan of `/MUSIC/`.
- If `/MUSIC/` is also empty, the device reports `STORAGE 0/0` and the
  desktop shows an empty Library with an import prompt.

**Fresh desktop (no SQLite database):**
- App creates `~/.kin/sync.db` on first launch.
- Empty library. Import prompt shown.
- When a device is first connected, the desktop offers to import the
  device's catalog into the library (pulling metadata from the device's
  existing `.kin/catalog.bin`). This bootstraps the desktop from the device
  if the user already has music on it.

**Device has MP3s but no catalog:**
- Desktop triggers `SCAN` on connect. Device scans `/MUSIC/`, builds catalog.
- Desktop pulls the catalog via `LIST` + `GET` and populates its SQLite.

### 4.8 SQLite schema (refined)

```sql
-- indexes for common queries
CREATE INDEX idx_tracks_artist ON tracks(artist);
CREATE INDEX idx_tracks_album ON tracks(album);
CREATE INDEX idx_tracks_title ON tracks(title);
CREATE INDEX idx_tracks_rating ON tracks(rating);
CREATE INDEX idx_tracks_last_played ON tracks(last_played);
CREATE INDEX idx_pe_playlist ON playlist_entries(playlist_id);
CREATE INDEX idx_pe_track ON playlist_entries(track_id);
CREATE INDEX idx_history_path ON history(track_path);
```

Schema tables unchanged from §4.1. Indexes cover the P0/P1 query patterns:
search (LIKE on title/artist/album), sort (rating, last_played, date_added),
smart playlist filters, and playlist membership joins.

---

## 5. Sync engine

### 5.1 State

```
sync_state = IDLE | PLANNING | TRANSFERRING | COMMITTING | CONFLICT | ERROR
```

### 5.2 Reconcile (two-way, rule-based)

Keys are track ids (`fnv1a(path)`). The sync queue (§7.4) defines the
**desired state** — the set of tracks the user wants on the device. The
device catalog defines the **current state**. Reconcile computes the diff:

| In queue | On device | Action |
|---|---|---|
| yes | no | **add** → file push + catalog record |
| no | yes, not device_only | **remove** → delete file, drop catalog record |
| no | yes, device_only | **keep** → MSC-only track, don't touch |
| yes | yes, metadata differs | **update** → desktop metadata wins |
| yes | yes, usage differs | **merge** → device usage (play count/rating/last-played) wins |
| yes | yes, both differ | **update + merge** → metadata from desktop, usage from device |
| yes | yes, path changed | **re-key** → device has the file at old path, desktop knows new path. Desktop sends `PUSH` to new path + `DEL` to old path. Track id stays the same (id is derived from the *original* path, not the current one — this is why `id = fnv1a(path)` at import time, not at sync time). |
### 5.3 Plan → Transfer → Commit

1. **Plan.** Desktop computes the diff between the sync queue and the device
   catalog, estimates device delta (`SUM(file_size)` for adds, art included).
   If the delta exceeds free space, the plan halts and reports which items
   overflow ("Album X: 42 MB, Playlist Y: 18 MB — device has 9 MB free").
   The user resolves by removing items from the queue (never a silent partial
   sync). The plan also reports items that will be removed (tracks on device
   but not in queue, excluding device_only tracks).
2. **Transfer.** File push = `PUSH <path> <size> <crc32>` then chunked data
   with per-chunk ACK (§6.3); catalog record updates = `PUT` (§4.2 payload).
   Every step is idempotent and resumable. File deletions for removed tracks
   are issued by the desktop via `DEL <path>` after all pushes complete.
   The device does not self-delete — deletion is always host-initiated so
   the desktop can audit and log every removal.
3. **Commit.** Device rebuilds `.kin/catalog.bin` (generation += 1) in a
   staging slot and swaps atomically (dual-slot, as the bond store does).
   Only then does the desktop mark the sync complete and persist its
   snapshot.

### 5.4 Conflict surface

Conflicts are structural only (device full, path invalid, file unreadable).
Metadata conflicts never ask — the rules above decide. The sync log records
every decision for audit.

### 5.5 Error recovery

| Failure | Behaviour |
|---|---|
| **Device disconnects mid-transfer** | Host detects lost CDC, saves transfer offset. On reconnection, `PUSH-RESUME` restarts from last ACKed offset. No data loss beyond in-flight chunk. |
| **MSC write conflicts with CDC session** | Device rejects MSC write attempts while a CDC session is active (`ERR busy`). User must end session before manual file operations. |
| **Catalog file corrupted on device** | Device detects invalid magic or `record_bytes` mismatch at open → triggers rebuild from `/MUSIC/` scan. Generation resets. Desktop detects generation change on next sync and re-syncs. |
| **CDC RX buffer overflow** | Device enforces hard line-length cap (1 KB). Partial lines exceeding the cap are rejected with `ERR malformed`. Session remains alive. |
| **Power loss during commit** | Dual-slot swap is atomic (one `f_rename`). If power drops mid-rebuild, the staging slot is discarded and the previous catalog remains intact. Generation unchanged. |
| **File push CRC mismatch** | Device replies `ERR checksum` (0x03). Host may retry from start or use `PUSH-RESUME`. In-flight chunk is discarded. |
| **Downgraded firmware** | Newer catalog record may not fit older `record_bytes`. Device opens catalog, sees mismatch, triggers rebuild. Desktop detects generation change. No data loss — MP3 files on volume are untouched. |
| **v1→v2 device upgrade** | User updates firmware from v1 (320-byte records) to v2 (536-byte). Device detects `record_bytes` mismatch on first boot, triggers catalog rebuild from `/MUSIC/`. Desktop detects new firmware version via `INFO` and new generation via catalog header. On next sync, desktop pushes full catalog with v2 records. No data loss — usage data (play counts, ratings) is lost because v1 didn't track it; metadata is rebuilt from ID3 tags. |
| **App crash mid-sync** | Desktop SQLite is ACID — partial sync state is rolled back. On restart, the app reads the last-synced generation from `device_snapshot` and resumes from a clean state. Device may hold a partially pushed file (in `sync_tmp`) which is cleaned up on next `HELLO` or `SCAN`. |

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

**Normal transfer:**

```
Host -> Device:  PUSH <path> <u64 size> <u32 crc32>
Device -> Host:  OK READY <u32 chunk_size>
Host -> Device:  <chunk_0 bytes>              (exactly chunk_size, or ≤ for last)
Device -> Host:  ACK <u32 offset>             (offset = bytes received so far)
Host -> Device:  <chunk_1 bytes>              (next chunk_size bytes from offset)
Device -> Host:  ACK <u32 offset>
  ...repeat until all bytes sent...
Host -> Device:  PUSH-FIN <path>
Device -> Host:  OK COMMITTED <u32 bytes>     (CRC verified, file written)
```

**Resume after power loss or disconnect:**

```
Host -> Device:  PUSH-RESUME <path> <u64 size> <u32 crc32>
Device -> Host:  OK <u32 offset>              (device already holds this many bytes)
Host -> Device:  <chunk bytes from offset>    (skip the first `offset` bytes)
Device -> Host:  ACK <u32 offset>
  ...continue as normal...
Host -> Device:  PUSH-FIN <path>
Device -> Host:  OK COMMITTED <u32 bytes>
```

**Rules:**
- The device ACKs every chunk. The host paces to ACKs — no more than one
  chunk in flight at a time (CDC is flow-controlled; no buffering assumptions).
- CRC32 covers the entire file (all chunks concatenated) and is verified at
  `PUSH-FIN`. The device computes CRC32 incrementally (updating on each
  received chunk) so that verification at `PUSH-FIN` is a single comparison,
  not a re-read. On CRC mismatch the device replies `ERR checksum` (0x03)
  and the host must re-push from the start (or use `PUSH-RESUME`).
- Chunk size is device-negotiated (512 B – 8 KB) and returned in `OK READY`.
- `PUSH-RESUME` makes power loss mid-transfer cost only the in-flight chunk.
- `PULL <path>` mirrors this for device→desktop (backup, art extraction when
  MSC is unavailable).
- `DEL <path>` removes a file from the device. Used during sync for tracks
  removed from the queue. Device replies `OK` or `ERR 0x01` (not found).
  `DEL` is a v2 binary command — not available in v1 line mode.

### 6.4 Session rules

- Timeout: device drops a session after `session_timeout_ms` (default 10 s)
  without traffic; host must heartbeat (`PING`) at `session_timeout_ms / 2`.
  The timeout value is reported in `INFO` so the desktop can adapt. Transfers
  are paced by ACKs, so this only affects idle phases.
- Concurrency: one session, one transfer at a time. `SCAN`/playback commands
  still work between transfers; the device defers them if a transfer is in
  flight (`ERR busy` 0x08) rather than corrupting state.
- The device RX path must never block forever on a partial line: the parser
  enforces a hard line-length cap (1 KB) and treats a timed-out partial
  command as `ERR malformed`. Session remains alive.

### 6.5 Device enumeration

The desktop discovers devices by scanning serial ports for a valid CDC ACM
interface. On macOS this means `/dev/cu.usbmodem*`; on Linux,
`/dev/ttyACM*`. The scan is non-destructive — it opens each port, sends
`PING`, and waits for `PONG` within 500 ms.

**Multi-device handling:**
- If one device is found: auto-connect.
- If multiple devices are found: the user selects from a list (device name
  from `INFO`). The desktop stores the last-connected device's serial in
  the SQLite `device_snapshot` table and auto-selects it next time.
- If the device changes mid-session (user unplugs A, plugs B): the desktop
  ends the current session, clears the sync queue, and prompts the user to
  confirm device B before proceeding. Device A's state is preserved in
  `device_snapshot`.

**Device identity:**
- `INFO` returns: device name, serial number, firmware version, free bytes,
  total bytes, catalog generation, session timeout.
- The serial number is the stable device key. The `device_snapshot` table
  is keyed on serial, not name (names can be changed by the user).

---

## 7. UX spec

### 7.1 Window structure

Single window. Left sidebar for navigation, content pane, bottom status bar.
All operations are background-threaded — the UI never blocks on CDC I/O.
Every long operation shows progress in the status bar. Destructive ops
confirm once.

### 7.2 Tabs

| Tab | Phase | Purpose |
|---|---|---|
| **Library** | P0 | Browse and curate the desktop music collection |
| **Device** | P0 | Review sync queue, capacity, and trigger sync/eject |
| **Sync** | P0 | Plan preview, transfer progress, decision log |
| **Now Playing** | P1 | Playback control and cover display |
| **Playlists** | P1 | Create, edit, and manage playlists (incl. smart) |
| **Catalog** | P1 | Raw device catalog browser (debugging/audit) |
| **Mirror** | done | KDP canvas (live over BLE or fixture replay) |

### 7.3 Library tab

Grouped/sortable grid of the desktop collection. Cover art when available.
Search field filters across title/artist/album. Multi-select supported.
Context menu: edit metadata, add to playlist, **Add to Device**.

Import via drag-drop or folder picker — files are copied into the library
directory and ID3 tags are read into the SQLite database.

### 7.4 Device tab — the unified sync queue

The Device tab is the single view where the user decides what goes on the
device. It shows a **unified sync queue** — a list of tracks destined for
the device, sourced from three levels of granularity:

- **Track-level:** individual songs added from the Library context menu
- **Album-level:** all tracks in an album, added as a group
- **Playlist-level:** all tracks in a playlist, added as a group

Items in the queue are always tracks (the atomic unit). Albums and playlists
appear as visually grouped sections with a header. A small indicator on each
item shows whether it was added as a standalone track, part of an album, or
part of a playlist. The user can switch between flat (all tracks) and
grouped (by source) views.

**Adding to the queue:**
- Library context menu → "Add to Device" (track, album, or playlist)
- Drag from Library to Device tab
- Smart playlists (P1) populate the queue by rule

**Removing from the queue:**
- Remove a track → removed from queue only, not from library
- Remove an album group → all its tracks leave the queue
- Remove a playlist group → all its tracks leave the queue
- Duplicates are merged: if a track appears in both an album and a playlist,
  it is queued once

**Capacity display:**
- Queue summary: total tracks, total estimated size
- Device capacity bar: free / total, colour shifts as device fills
- Per-item estimate shown on hover or in detail view
- When adding exceeds free space: the item is still queued (no refusal),
  but the plan stage (§5.3) flags the overflow with a per-album or
  per-playlist breakdown ("Album X needs 42 MB; device has 9 MB free")

**Sync / Eject:**
- "Sync" button triggers plan → transfer → commit (§5.3)
- "Eject" flushes FAT32, closes catalog, then the host unmounts MSC
- Last sync time displayed in the status bar

**Persistence:** the sync queue is stored in SQLite as a `sync_queue` table
(track_path TEXT PK, added_at TIMESTAMP, source TEXT — 'track', 'album',
or 'playlist', source_name TEXT). The queue survives app restarts. On
launch, the app validates that all queued paths still exist in the library;
stale entries are silently removed.

### 7.5 Sync tab

Plan preview before transfer: N tracks to add, M to update, K to remove,
delta in bytes. Transfer progress with per-chunk status. Decision log
showing every reconcile choice. Conflict panel for structural errors only
(device full, file unreadable).

### 7.6 Now Playing (P1)

Cover art, title/artist/album, position scrubber, playback controls
(PLAY/PAUSE/NEXT/PREV), volume. Cover is the embedded JPEG extracted from
the MP3 — no KDP round-trip needed for display.

### 7.7 Playlists (P1)

Playlist tree including smart playlists. Drag to reorder. Smart playlist
rule editor: conditions on rating, genre, year, play count, date added,
last played. Rules query the SQLite library directly.

### 7.8 Catalog (P1)

Raw device catalog browser: id, path, generation, per-track fields.
Debugging and audit view — not a user-facing feature.

### 7.9 Design principles

- **No broken states:** the sync queue displays only tracks that are in the
  queue. No placeholder rows, no disabled items, no "content unavailable"
  messages for tracks not queued.
- **Curation is communication:** the sync queue is the primary interaction
  surface. Adding a track, album, or playlist to the queue is an intentional
  act of curation, not a mechanical step before listening.
- **Metadata flows one direction; usage flows the other.** Desktop writes
  metadata to the device. Device writes usage (play count, rating, last
  played) to the desktop. Neither side overwrites the other's domain.

### 7.10 Concurrency model

**Desktop side:**
- raylib render loop: single-threaded, never blocks on I/O.
- Worker thread: all CDC I/O, file operations, and sync transfers.
- Communication: lock-free ring buffer of tagged union messages (render →
  worker for commands, worker → render for state updates and progress).
- **Concurrent operations:** Library browsing and search are always
  available. Metadata editing is available during sync (writes go to SQLite,
  which handles concurrency). Sync transfer blocks only the Device tab's
  sync button.
- **Queue mutation during transfer:** if the user modifies the sync queue
  during an active transfer, the transfer completes with the original queue.
  The user must re-sync to apply queue changes. This avoids mid-transfer
  state inconsistency.

**Device side:**
- One session, one transfer at a time (§6.4). Playback and `SCAN` run
  concurrently with transfers but are deferred if a transfer is in flight.
- Catalog writes are serialized via the dual-slot commit mechanism.

---

## 8. Firmware contract (device-side work this spec requires)

1. **Catalog** (`src/kin_catalog_format.c`): new 536-byte record layout
   (§4.2), self-describing encode/decode, generation semantics.
2. **CDC v2 parser** (`src/cdc_protocol.c`): session mode, binary responses,
   chunked `PUSH/PULL` with ACK pacing + CRC + resume, line-length caps,
   `HELLO`/`BYE` session lifecycle, `INFO` with device identity and timeout.
3. **Playlist store** (`.kin/playlists.bin` + `.kin/playlist_entries.bin`):
   fixed-record stores, dual-slot commit, generation counters (pattern:
   `bond_store`). §4.5 defines the record layout.
4. **Usage store** (`.kin/usage.bin`): per-track play count, rating, last
   played epoch. Dual-slot commit. Metadata re-syncs never overwrite usage.
5. **Filesystem auto-init**: create `/.kin/` on first boot or first CDC
   `HELLO` if absent. Create `/.kin/sync_tmp` during PUSH, rename to
   target path on `PUSH-FIN`. §4.4 defines the layout.
6. **ID3 write-back** (P1): update ID3v2 frames in place when size fits;
   rewrite tag block when size grows. Also update ID3v1.1 for compatibility.
   §4.6 defines the contract.
7. **Playback integration**: persist play-count/rating/last-played on
   track end; expose `NOWPLAYING` query; honour `BOOKMARK` for audiobook
   tracks (P2).
8. **Safe eject**: `EJECT` flushes FAT32 (f_sync), closes the catalog file,
   then the host unmounts MSC; device resumes normal catalog access on the
   next `SCAN`/session.
9. **Device-side scan parity**: device can rebuild the catalog itself
   (`SCAN` exists); both host and device paths stay consistent via
   generation checks.

Constraints honoured throughout: no malloc (all stores static), record sizes
bounded (536 B catalog, 256 B playlist), CDC RX buffered in a single 1-4 KB
ring, flash budget 1.07 MiB.

---

## 9. Milestones

Each milestone depends on the previous one. No parallel workstreams until
M1 is complete.

**M0 — Transport (foundation).** CDC v2 session mode + envelope + error
codes + chunked PUSH/PULL with ACK/CRC/resume + device enumeration (§6.5)
+ `/.kin/` auto-creation + first-run flow (§4.7). Tests: host-side
protocol tests (golden byte streams for PUSH/ACK/resume, session timeout,
multi-device detection). _Unblocks everything._

**M1 — Sync engine + Library tab (P0).** Catalog (§4.2, 536-byte records),
reconcile rules (§5.2), plan→transfer→commit (§5.3), capacity planning,
unified sync queue (§7.4), Library search/sort/multi-select/import,
Device tab with capacity bar, safe eject. Tests: two-way sync convergence,
power-loss resume, queue add/remove/dedup, overflow report.

**M2 — Metadata & playlists (P1).** ID3 write-back (§4.6), playlists +
smart playlists (§4.5 + §7.7), ratings/play-count sync-back, Now Playing
pane, cover grid. Tests: ID3 round-trip (write → read back → compare),
playlist sync, smart playlist rule evaluation, Now Playing state queries.

**M3 — Community surface (P2).** Defined in `docs/ROADMAP.md`, not this
spec. Landing behind feature toggles after M2 is stable.

Each milestone keeps `make test`/CI green and lands behind a feature toggle
where the device side isn't ready.

---

## 10. Acceptance criteria (how we know the spec is real)

- A session can push 2,000 MP3s (~6 GB, realistic for a 8 GB device) to an
  empty device, survive power loss at a random point, resume, and finish with
  a CRC-verified catalog and zero duplicate transfers.
- Two-way sync converges: metadata edits on desktop and play-count growth on
  device both land, and a second sync is a no-op (generation unchanged).
- A device that is 90% full shows a per-album capacity report instead of a
  partial copy.
- `tools/kin_sync.py` still works (v1 mode) against the same device.
- A fresh device (no `/.kin/`) is discovered, initialized, and syncable
  without manual setup.
- The KDP mirror keeps passing its conformance corpus — sync and mirror are
  independent surfaces.
