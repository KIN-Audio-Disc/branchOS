# KIN firmware roadmap — Apollo510D Lite

Last updated: 2026-08-09
Platform: Cortex-M55 @ 96 MHz, MVE/Helium, 1.07 MiB app partition (BLE build)
Display: 240x240 round 1.2" LCD, thumb-ring + pointer-click input
Connectivity: USB-C (native peripheral), BLE (KDP mirroring)

---

## Phase 1 — Music player MVP

**Composite USB** (MSC + CDC ACM on the native USB-C port)  ✅ DONE
- MSC: drag-and-drop file transfer
- CDC: data/sync endpoint for the desktop companion app

**CDC protocol handler** (firmware) ✅ DONE
- Line-based text protocol over USB CDC
- PUT, DEL, LIST, GET, COUNT, PING commands
- Wired into USB task loop via RX callback

**Catalog manager** (firmware) ✅ DONE
- Catalog records written by desktop app over CDC
- Store catalog file on the FAT32 / eMMC volume
- Add, edit, delete operations with image + metadata

**Desktop sync app** (raylib, C) ✅ DONE (v1 surface) / 🚧 v2 per spec
- Communicates over USB CDC
- Three-tab UI: Devices, Library, Catalog
- Device scanning, connection, ping verification
- Apple-like clean design
- **Contract: `docs/DESKTOP_APP_SPEC.md`** — iTunes-class wired companion:
  transport v2 (sessions, checksums, resume), two-way sync engine, catalog
  v2 (genre/disc/rating/play counts), playlists, capacity planning, safe
  eject; phased M0 transport → M1 sync/library → M2 metadata/playlists →
  M3 community surface

**MP3 playback** — dr_mp3 decoder, I2S DMA output, smooth volume ✅ DONE
- [x] Integrate dr_mp3 single-file decoder (`audio_player.c`)
- [x] Wire I2S output via HAL (AIC3204 codec backend, ping-pong DMA)
- [x] Volume control (smooth, zipper-free integer Q8 dB ramp)
- [x] Play from catalog: seek, stop, next/previous (state machine +
      track list; see **Native music-player UI** below)

**Native music-player UI** ✅ DONE (v1)
- `track_list.c` — shared in-RAM track list (seqlock + truncation), built
  from the catalog by the library task, republished on library change
- `player_state.c` — BROWSE → LOADING → PLAYING → BACK state machine,
  audio behind a host-testable ops vtable
- `coverflow_ui.c` — coverflow browse + now-playing rendered natively on
  the 240×240 round LCD (drawn when a WASM sketch is absent)
- `cover_art.c` — cover-art placeholder loader (kdp_image_store +
  display_service stub, host-tested)

**Ring tower navigation** (UI/UX) 🚧 coverflow browse in; floors/mixtape
  mapping is Heaven M1 scope (see **Heaven — Mixtapes** below)
- Not a flat list or playlist — a vertical ring tower (like sunglass stands)
- Each floor = a ring slice viewed from the side, flat like a pancake
- Navigate: spin a ring to browse, go up/down between rings to switch collections
- Rendered on-device on the 240x240 round LCD

**Audio playback**
- MP3 decode → smooth volume → I2S out
- No EQ, no DSP (Phase 3). Just play.

---

## Phase 2 — Canvas engine + KDP ecosystem

**Custom vector canvas API** (C backend, firmware native)
- Shapes, text, layers, bitmaps
- Efficient, lightweight — careful pointer/data-structure work
- Progressive image loading: ultra-low-res → progressive enhancement
  over time (eliminates asset stuttering)
- All non-deterministic drawing algorithms (circles, rounding, etc.)
  are our own — identical results everywhere

**Bitmap font pipeline**
- ASCII + special characters only
- Drawn from the same font files at build time (firmware + desktop share
  the source, no duplication)
- Both sides keep a local baked copy, always in sync

**KDP protocol**
- Swift/C protocol carrying GPU-level draw instructions
- Retrieves front-end interactions over low-latency BLE
- Inspiration: RDP/VNC — but lighter because we control the full stack
- Two endpoints: KINView.swift (iOS mirror terminal) and raylib desktop app

**JPEG codec for KDP covers** ✅ DONE (v1, host-verified)
- `kdp_jpeg_decode.c` — baseline JPEG decoder (Huffman, DCT, chroma
  subsampling) for cover art and mirrored resources
- `kdp_jpeg_encode.c` — baseline JPEG encoder (roundtrip-tested against
  the decoder on the host; `test_jpeg_roundtrip`)
- No external JPEG library: our own deterministic implementation, so
  encode and decode agree everywhere (firmware = desktop = mobile)

**WASM hot-swap**
- Write UI in AssemblyScript (TypeScript-like)
- Push .wasm over USB CDC — no reflashing
- Fast front-end iteration loop

**heliaAOT NN deployment** ✅ DONE (path proven; real audio-NN models pending)
- Ambiq's AOT compiler turns `.tflite` into deterministic static C tuned for
  the M55 Helium — no interpreter, no arena guessing
- Wired to the same ns-cmsis-nn kernels already vendored (`nsx::cmsis_nn`);
  `make model-aot` regenerates `modules/audio_cmd_aot/` from
  `models/audio_cmd_int8.tflite`
- Golden-data test case (embedded stimulus + expected outputs) runs at boot
  and on the host test suite — every layer's arithmetic is reviewable source
- Next: real audio-NN models (e.g. KWS/sound classification) through the same
  pipeline into the audio service

**Tiles UI system**
- Interactive rounded tiles, separate from raw canvas drawing
- Designed for thumb-ring + pointer-click navigation on a 1.2" round display

---

## Heaven — Mixtapes (curation surface)

The mixtape system from `docs/HEAVEN.md`: fixed-order sequences of tracks
(full songs or trimmed sections) with a name, note, and side length. Cassette
tapes, not playlists. Contract: `docs/HEAVEN.md` (spec),
`docs/TRACK_TRANSITIONS.md` (gap/seamless/crossfade + trims),
`docs/BEAT_SYNC_ENGINE.md` (beat-matched crossfades).

**M1 — On-device mixtapes** 🚧 storage + engines in (host-tested); sequencer
  wired into `app_runtime.c`; ring-tower floor UI pending
- [x] `mixtape_format.c/h` — header (128 B, incl. `entry_offset` index) +
      entry (16 B) on-disk formats, dual-slot commit (Option B from spec)
- [x] `mixtape_store.c/h` + `mixtape_store_fatfs.c` — FatFs-backed store,
      bounded in-RAM buffer (max ~60 entries), crash-safe
- [x] `trim_engine.c/h` — frame-accurate trims (`drmp3_seek_to_pcm_frame`),
      seek clamped to `[start_ms, end_ms]`
- [x] `transition_engine.c/h` — gap (0-3000 ms, default 1500), seamless, and
      crossfade modes; per-mixtape mode + durations in header flags/reserved
- [x] `beat_sync.c/h` — BPM detection (autocorrelation on PCM energy
      envelope), beat grid, beat-matched crossfade alignment (analysis core)
- [x] `mixtape_sequencer.c/h` — side accumulation, entry advance on EOF/trim
      boundary, stop-at-end; wired to `audio_player` via ops vtable
- [x] CDC commands (MIXTAPE-LIST/GET/CREATE/DELETE/RENAME/NOTE,
      MIXTAPE-ENTRY-ADD/REMOVE/MOVE/TRIM, MIXTAPE-PLAY/STOP per §8.1;
      MIXTAPE-SET-COVER pending v2 chunked transport)
- [ ] Ring tower floors = mixtape sides; side-boundary UI ("End of Side A")

**M2 — Heaven desktop** (raylib editor: create/name/note/reorder/trim,
  deploy over CDC)
**M3 — Heaven mobile** (Swift editor, same surface as desktop)
**M4 — Recording** (mic capture → MP3 → append to mixtape; `is_recording`
  flag supported in the format from day one)

---

## Phase 3 — Pro audio + GPU

**USB UAC 1.0** — add to the composite, audio device for a DAW

**LE Audio** — the BTDM v1.4.0 controller exposes full ISO (CIS + BIG,
confirmed by RE). On the host side, miniBLE now carries **host-tested** LE
Audio primitives — the ISO HCI opcodes (0x204B/0x204D/0x204F/0x2050/0x2052/
0x2053), a PACS/ASCS GATT table, a simplified ASE state machine with Control
Point opcode dispatch, CIG lifecycle tracking, an ISO SDU ring, and an LC3
codec vtable — but **none of it is linked into the firmware image** (Cordio
remains the runtime host), and broadcast BIG receive is blocked by the
controller's non-host-HCI sync framing. Remaining work is firmware wiring:
full ASCS v1.0 §3.6 compliance, CIG lifecycle in the runtime, LC3 encode/decode
on the M55, HCI ISO routing into the DSP pipeline, and a real source peer for
end-to-end validation (see
[BLE_LE_AUDIO_UNICAST.md](BLE_LE_AUDIO_UNICAST.md)).

**Beat-synced crossfades** 🚧 analysis core in (`beat_sync.c`); needs the
  double-decode path to land before transitions can ride the beat grid
- BPM detection + beat grid on the decoded PCM energy envelope
- Crossfade start/end snapped to downbeats when track BPMs are compatible
  (within ±10 BPM); falls back to plain crossfade otherwise

**Audio DSP pipeline** — buffer handoff, FreeRTOS DSP task, pluggable chain
- Parametric EQ (biquad cascade)
- Volume / mixing with crossfade
- Dynamics (clipper, compressor, gate)
- Short convolution reverb

**FFT visualization** — real-time spectrum feeding the canvas API

**GPU-accelerated canvas** — NemaGFX backend for the vector API

---

## Desktop companion P2 backlog

Community-stretch features for KIN Sync (the desktop companion), defined here
so `docs/DESKTOP_APP_SPEC.md` §3 can point at a real home. These are
intentionally not P0/P1 commitments and land behind feature toggles.

- **Gapless** — play adjacent tracks with no audible silence between them
  (device decode buffering; desktop supplies track-boundary metadata)
- **Lyrics** — synced lyrics from embedded metadata, shown in the Now Playing
  pane
- **Audiobook bookmarks** — per-track bookmarks kept in the desktop library
  and synced to the device
- **EQ presets (desktop-side)** — desktop-managed equalizer presets pushed to
  the device audio DSP
- **Duplicate detection** — flag near-duplicate tracks at import (same
  title/artist or content hash)
- **Sleep timer** — schedule playback to stop after a set duration
- **Scrobble export** — export play history in a Last.fm-compatible format
- **Library backup** — archive the desktop library (tracks + SQLite DB +
  device snapshot) for restore
- **Crossfade** — blend the end of one track into the start of the next
  (device DSP mixing per Phase 3)

---

## Non-goals (this branch)

MicroZip ASR — lives on `origin/microzip-svdf-v1.1`. Not on main.
On-device ID3 scanning — deferred, metadata flows through the catalog.
Classic Bluetooth audio (A2DP/HFP) — the controller hardware supports BR/EDR
(SCO/eSCO, page scan, inquiry, SSP) but the M55 Cordio host stack is LE-only;
adding a BR/EDR host stack is not a firmware runtime target on the current
roadmap. miniBLE does carry host-tested classic host components
(L2CAP-classic, SDP client, AVDTP, AVRCP target, SBC, A2DP sink) purely for
exploration; they are not linked into the firmware image.
PAwR (BLE 5.4 periodic responses) — not supported by the installed controller.

---

## Hard constraints

- **2.67 ms** per audio tick (48 kHz / 128 frames)
- **1.07 MiB** app partition — `--gc-sections` drops unused code
- **~1.2 MiB SRAM** — audio DSP budget < 64 KiB
- **No malloc** — all state is static or stack-allocated at init
- **No touchscreen** — thumb-ring + click is the only input
