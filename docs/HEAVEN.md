# Heaven — Mixtape Maker

**Status:** draft v0.1
**Codename:** Heaven
**Last updated:** 2026-08-08

---

## 1. What Heaven is

Heaven is KIN's mixtape system — the way you curate, create, and play music.
A mixtape is a fixed-order sequence of tracks (full songs or trimmed sections)
with a name, a handwritten-style note, and selectable side length. Think
cassette tapes: you pick the songs, you set the order, you write the label,
and when it's done, it's done. No shuffle, no auto-advance, no smart
playlists. When the last track ends, silence.

Heaven runs on three surfaces:

| Surface | Role | Platform |
|---|---|---|
| **On-device** | Playback + recording + basic editing | Firmware (WASM UI playground) |
| **Desktop** | Full mixtape editor | raylib (KIN Sync) |
| **Mobile** | Full mixtape editor | KIN-CONNECT (the Swift mirror terminal was deleted in E6) |

The device is the source of truth. Desktop and mobile are editors that talk
to the device over CDC. There is no cloud.

---

## 2. Vocabulary

| Term | Definition |
|---|---|
| **Track** | An MP3 file on the device. Base unit of storage. Has ID3 metadata. |
| **Trim** | A non-destructive time selection within a track: `start_ms` + `end_ms`. The original file is untouched. The player seeks to `start_ms` and stops at `end_ms`. Frame-accurate. |
| **Mixtape** | An ordered sequence of entries (tracks or trims). Has a name, an optional note, selectable side length, and optional cover art. Base unit of curation. |
| **Side** | A contiguous playback segment of the mixtape. All sides have the same duration limit (selectable at creation time). The WASM UI playground surfaces sides through the sketch SDK — e.g. a side-boundary screen ("End of Side A"). |
| **Entry** | One item in a mixtape: a reference to a track, with optional trim bounds. Entries are the atomic unit of curation. |
| **Note** | A short text message attached to a mixtape. Rendered with the bitmap font pipeline in a handwritten-style face. The soul of the thing. |
| **Cover** | Optional JPEG embedded in the mixtape. The cassette J-card. |
| **Dub** | Adding an existing library track (or trim) to a mixtape. |
| **Record** | Capturing audio from the mic → new MP3 track → append to mixtape. |

---

## 3. Side lengths

Selectable at mixtape creation. All sides are identical length.

| Preset | Duration | Typical use |
|---|---|---|
| **Pocket** | 15 min | Quick mix, EP-length |
| **Commute** | 30 min | One-way trip |
| **Standard** | 45 min | Classic cassette side |
| **Long** | 60 min | Extended mix |
| **Double** | 90 min | Max — like a C-90 |

Side length is stored in the mixtape header. The firmware computes side
boundaries at play time by accumulating entry durations. A side boundary
is drawn when the cumulative duration crosses the side limit.

**Rounding:** the last entry on a side is never split. If adding the next
entry would exceed the side limit, it starts the next side instead. This
means sides may be slightly shorter than the limit — that's fine. Cassette
tapes were the same way.

---

## 4. Data model

### 4.1 Entry (16 bytes)

```c
struct mixtape_entry {
    uint32_t track_id;    /* fnv1a(path), references catalog record */
    uint32_t start_ms;    /* 0 = beginning of track */
    uint32_t end_ms;      /* 0 = end of track (full song) */
    uint32_t flags;       /* bit 0: is_recording (mic-captured) */
};
```

- **track_id** references the catalog by `fnv1a(path)`. Same ID used
  everywhere. The catalog record gives us the file path and metadata.
- **start_ms / end_ms** are frame-accurate (sample-level via the player's
  PCM frame counter). `end_ms == 0` means "play to end of file."
- **is_recording** flags mic-captured tracks so the UI can badge them.
- The same track can appear multiple times in a mixtape (intro trim + full
  song, or the same hook used twice).

### 4.2 Mixtape header (128 bytes)

```c
struct mixtape_header {
    uint32_t id;              /* fnv1a(name), stable across edits */
    uint32_t entry_count;     /* number of entries in this mixtape */
    uint32_t total_duration_ms; /* sum of all entry durations */
    uint32_t side_duration_ms;  /* selectable: 15/30/45/60/90 min */
    uint32_t side_count;        /* computed: ceil(total / side_duration) */
    uint32_t note_offset;       /* byte offset into note data block */
    uint16_t note_length;       /* bytes of note text, NUL-terminated */
    uint16_t flags;             /* bit 0: has_cover, bit 1: has_note */
    char     name[64];          /* NUL-terminated mixtape name */
    uint8_t  pad[32];           /* reserved, zero */
};
```

### 4.3 Note

UTF-8 text, stored in a separate data block (`.kin/mixtape_notes.bin`).
Referenced by `note_offset` + `note_length` in the header. Max 256 bytes.
Rendered on-device with the bitmap font pipeline in a handwritten-style
face (e.g. a monoline or slightly slanted glyph set).

### 4.4 Cover art

JPEG, stored inline after the note data block or in a separate file
`.kin/mixtape_covers/<id>.jpg`. The device locates it by mixtape id.

---

## 5. Storage layout

```
/.kin/
├── catalog.bin              Track catalog (unchanged, 536-byte records)
├── mixtape_headers.bin      All mixtape headers (128 bytes each)
├── mixtape_entries.bin      All entries across all mixtapes (16 bytes each)
├── mixtape_notes.bin        Note text blob
├── mixtape_covers/          Cover JPEGs keyed by mixtape id
├── usage.bin                Per-track play count / rating / last played
└── sync_tmp                 Temporary during PUSH (renamed on commit)
```

All files use the dual-slot commit pattern (staging slot + atomic rename)
with a generation counter in each header. Same crash-safety model as the
catalog and the existing bond_store.

**Entry ordering:** entries for a mixtape are stored contiguously in
`mixtape_entries.bin`, ordered by their position in the mixtape. The header's
`entry_count` tells the reader how many consecutive entries belong to this
mixtape. Entries for different mixtapes are interleaved (not per-mixtape
files) so that adding a new mixtape only requires appending to the entries
file and writing a new header — no rewriting of other mixtapes' data.

**Lookup:** to find entries for mixtape `M`, the reader scans
`mixtape_headers.bin` for the header with `id == M`, reads
`entry_count`, then needs to know the starting offset in
`mixtape_entries.bin`. Two approaches:

- **Option A (scanning):** scan entries sequentially, counting entries per
  mixtape until you reach `M`. O(n) in total entries, but entries are 16
  bytes and the total is bounded.
- **Option B (index):** store a 4-byte `entry_offset` in each header
  pointing into `mixtape_entries.bin`. Adds 4 bytes to the header but
  makes lookup O(1).

**Chosen: Option B.** Add `uint32_t entry_offset` to the header. This
shifts `pad` to 28 bytes. The header is now:

```c
struct mixtape_header {
    uint32_t id;
    uint32_t entry_count;
    uint32_t entry_offset;      /* index into mixtape_entries.bin */
    uint32_t total_duration_ms;
    uint32_t side_duration_ms;
    uint32_t side_count;
    uint32_t note_offset;
    uint16_t note_length;
    uint16_t flags;
    char     name[64];
    uint8_t  pad[28];
};
```

---

## 6. Playback engine

### 6.1 Current player architecture

The existing player (`src/audio_player.c`) is a single-track decoder:
load path → play → seek → stop. It decodes MP3 via dr_mp3, normalizes
to stereo, applies volume ramp, and pushes PCM to the codec backend.

The state machine (`src/player_state.c`) manages BROWSE → LOADING →
PLAYING → BACK transitions. On EOF, it advances to the next track in
the flat `track_list`.

### 6.2 What changes for mixtape playback

The player state machine gains a **mixtape sequencer** that sits between
the state machine and the track list:

```
player_state (BROWSE/LOADING/PLAYING/BACK)
        │
        ▼
mixtape_sequencer  ←→  mixtape_entries.bin + mixtape_headers.bin
        │
        ▼
audio_player (load / play / seek / stop)
```

The sequencer:

1. **Loads the active mixtape** — reads header + entries from disk into
   a small in-RAM buffer (bounded: max ~60 entries at 90 min / 1.5 min
   avg track = 60 tracks × 16 bytes = 960 bytes).

2. **Manages current position** — tracks which entry index and which
   sample frame within that entry. On EOF or trim boundary, advances
   to the next entry.

3. **Handles trims** — before playing an entry, the sequencer tells the
   player to seek to `start_ms`. During playback, the sequencer monitors
   `position_ms` and stops the track when it reaches `end_ms` (or end
   of file if `end_ms == 0`).

4. **Handles side boundaries** — when the cumulative duration crosses a
   side boundary, the sequencer stops playback and returns to BROWSE.
   The UI shows "End of Side A" or similar. The user clicks to start
   the next side (or long-presses to go back to browse).

5. **Stops at the end** — when the last entry on the last side finishes,
   playback stops. No auto-advance to the next mixtape. The user is
   done listening.

### 6.3 Cross-track transitions

See `docs/TRACK_TRANSITIONS.md` for the full specification. Summary:

- **Gap mode (default):** configurable silence between entries (0-3000 ms,
  default 1500 ms). Simulates the gap between cassette tracks.
- **Seamless mode:** no gap. Track B's first sample follows Track A's
  last sample immediately. For gapless albums and DJ mixes.
- **Crossfade mode:** configurable overlap (100-5000 ms). Track A fades
  out while Track B fades in. Requires decoding two tracks simultaneously
  — budgeted at 2× dr_mp3 decode in the DSP task.

Transition mode is stored per-mixtape in the flags field (bits 2-3: none /
gap / seamless / crossfade). Gap duration and crossfade duration are stored
as two `uint16_t` values in the reserved header space.

### 6.4 Trim engine

Frame-accurate trims are the core of Heaven's creative power. The trim
engine is a thin layer on top of dr_mp3's seek:

1. **On entry load:** the sequencer calls `audio_player_load(path)`, then
   `audio_player_seek(start_ms)` to position at the trim start.

2. **During playback:** the `audio_player_task()` loop checks
   `s_position_ms >= end_ms` (when `end_ms != 0`). If exceeded, it
   stops the track and signals EOF to the sequencer.

3. **Frame accuracy:** `drmp3_seek_to_pcm_frame()` is frame-accurate.
   At 48 kHz, one frame = ~20.8 µs. Trim boundaries land on exact
   frame boundaries, so transitions are clean — no clicks, no pops.

4. **Seek within trim:** if the user seeks (e.g. via the ring encoder
   during playback), the seek is clamped to `[start_ms, end_ms]`.

See `docs/TRACK_TRANSITIONS.md` §3 for the trim engine contract.

---

## 7. On-device creation

### 7.1 Creating a mixtape

The WASM UI playground adds a "New Mixtape" flow. User flow:

1. Select "New Mixtape" → prompted for a name (text input via ring + click,
   or a default name like "Mixtape 2026-08-08").
2. Select side length from the five presets.
3. Enter "dub mode" — browse the library, click a track to append it.
4. Optionally trim any track (set start/end points via a waveform scrub
   on the 240×240 display).
5. Write a note (text input — cramped on 240×240 but possible for a
   short message).
6. Done — the mixtape appears in the playground's mixtape browser.

### 7.2 Recording

On-device mic capture → MP3 encode → new track on device → append to
mixtape as an entry with `is_recording` flag set.

This is Phase 2 work (requires mic hardware + MP3 encoder). The storage
format supports it from day one.

### 7.3 Editing

- **Reorder entries:** long-press an entry in the mixtape view, spin to
  move, click to drop.
- **Remove entries:** long-press → "Remove" (from mixtape only, not from
  device).
- **Add entries:** enter dub mode from the mixtape view, browse library,
  click to append.

---

## 8. Desktop / mobile editing (Heaven app)

The desktop (raylib) and mobile (Swift) apps provide the full editing
surface. The device is the source of truth — edits happen by talking
to the device over CDC.

### 8.1 CDC commands (extend existing protocol)

| Command | Direction | Description |
|---|---|---|
| `MIXTAPE-LIST` | Host → Device | List all mixtape headers (id, name, entry_count, side_count, total_duration) |
| `MIXTAPE-GET <id>` | Host → Device | Get full mixtape header + entries + note |
| `MIXTAPE-CREATE <name> <side_ms>` | Host → Device | Create new mixtape, return id |
| `MIXTAPE-DELETE <id>` | Host → Device | Remove mixtape (entries stay if referenced by other mixtapes) |
| `MIXTAPE-RENAME <id> <name>` | Host → Device | Update mixtape name |
| `MIXTAPE-NOTE <id> <text>` | Host → Device | Set note text |
| `MIXTAPE-ENTRY-ADD <id> <track_id> <start_ms> <end_ms>` | Host → Device | Append entry |
| `MIXTAPE-ENTRY-REMOVE <id> <index>` | Host → Device | Remove entry at index |
| `MIXTAPE-ENTRY-MOVE <id> <from> <to>` | Host → Device | Reorder entry |
| `MIXTAPE-ENTRY-TRIM <id> <index> <start_ms> <end_ms>` | Host → Device | Update trim bounds |
| `MIXTAPE-SET-COVER <id> <size> <crc32>` | Host → Device | Push cover JPEG (chunked) |

All commands operate on the device's storage. The desktop app reads the
mixtape state, presents it in a UI, and writes changes back. No local
cache of mixtape state — the device is always authoritative.

### 8.2 Desktop UI

| View | Description |
|---|---|
| **Mixtape list** | All mixtapes on the device. Create, delete, reorder. |
| **Mixtape editor** | Name, note, side length, cover art. Entry list with drag-to-reorder. |
| **Track browser** | Library tracks. Click to add to the current mixtape. |
| **Trim editor** | Waveform view of a track. Set start/end points with frame-accurate scrubbing. |
| **Preview** | Play the mixtape from the desktop, hearing the trims and transitions. |

### 8.3 Mobile UI

Same features as desktop, adapted for touch. The trim editor uses a
scrollable waveform with pinch-to-zoom. The note editor uses the system
keyboard.

---

## 9. WASM UI playground surface

The native fallback (`src/coverflow_ui.c`) shows a flat track list. The
mixtape surface lives in the WASM UI playground: sketches drive it through
the sketch SDK, which exposes the current mixtape state (mixtape id, side,
entry) and playback controls.

- Each side of each mixtape is a playback segment the sketch can present
  as its own screen — e.g. a side list, or a "End of Side A" boundary
  screen when the sequencer stops at a side boundary.
- The sketch renders the mixtape name + side letter ("Summer Mix — A")
  with its own canvas primitives.
- The thumb-ring + pointer-click inputs (already part of the sketch SDK)
  scroll through sides/entries and start playback; seeking within the
  current entry is clamped to trim bounds; long-press returns to the
  side view.

The `player_context_t` struct gains mixtape state that the sketch SDK
exposes to sketches:

```c
typedef struct {
    player_state_t state;
    uint32_t current_mixtape_id;   /* 0 = no mixtape (flat browse) */
    uint32_t current_side;         /* 0-indexed */
    uint32_t current_entry;        /* index within the side */
    uint32_t selected_entry;       /* entry selection within the side */
    uint32_t browse_offset;        /* scroll position */
    bool long_press_detected;
} player_context_t;
```

---

## 10. Flat browse (no mixtape)

When no mixtape is selected, the device falls back to the current flat
track list (all tracks in the catalog, ordered by title or path). This
is the "just play everything" mode; the native fallback draws the flat
list, and a playground sketch can render it too.

A mixtape is entered from the playground's mixtape surface (side list or
side-boundary screen).

---

## 11. Constraints

- **No malloc.** All buffers are statically sized. Mixtape header + entries
  fit in a few KB of stack or static RAM.
- **1.07 MiB app partition.** The sequencer adds ~500 bytes of state and
  a few hundred lines of code.
- **Frame-accurate.** Trim boundaries land on exact PCM frame boundaries.
  No audible clicks or pops at transitions.
- **Crash-safe.** Dual-slot commit on all mixtape storage files. Power
  loss mid-edit leaves the previous version intact.
- **Backward-compatible.** If no mixtapes exist, the device behaves exactly
  as it does today (flat track list). Mixtapes are additive.

---

## 12. File inventory

| File | Purpose | Phase |
|---|---|---|
| `docs/HEAVEN.md` | This spec | now |
| `docs/TRACK_TRANSITIONS.md` | Cross-track transition engine spec | now |
| `src/mixtape.h` | Mixtape data structures + sequencer API | M1 |
| `src/mixtape.c` | Mixtape storage read/write + sequencer logic | M1 |
| Playground surface (sketch SDK) | Mixtape sides + side-boundary screens ("End of Side A") drawn by WASM sketches | M1 |
| `src/trim_engine.c` | Frame-accurate trim + seek clamping | M1 |
| `desktop/heaven.c` | Desktop mixtape editor (raylib) | M2 |
| `desktop/heaven.h` | Desktop editor API | M2 |

---

## 13. Milestones

**M1 — Mixtapes on device.** Storage format (headers + entries + notes),
trim support in the player, mixtape sides surfaced through the WASM UI
playground (side-boundary screens), fixed-order playback with stop-at-end,
side boundaries. Flat browse still works.

**M2 — Heaven desktop.** raylib mixtape editor: create, name, note, add/
reorder/trim tracks, deploy to device. CDC command extensions.

**M3 — Heaven mobile.** Swift mixtape editor. Same features as desktop.

**M4 — Recording.** On-device mic capture → new track → append to mixtape.
The cassette recorder experience.

---

## 14. Design principles

1. **The device is the source of truth.** Desktop and mobile are editors.
   No local caches, no sync conflicts.
2. **Fixed order, no shuffle.** A mixtape is a deliberate sequence. The
   creator's intent is preserved.
3. **When it ends, it ends.** No auto-advance, no "up next." Silence is
   a feature — it means you chose what you wanted to hear.
4. **Frame-accurate trims.** Creative control at the sample level. Clean
   transitions, no clicks.
5. **The note is the soul.** A mixtape without a note is a playlist. A
   mixtape with "For Sarah, Summer 2026" is a gift.
6. **No malloc, no cloud, no DRM.** Wired, deterministic, local.
