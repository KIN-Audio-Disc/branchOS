# KIN firmware roadmap — Apollo510D Lite

Last updated: 2026-08-08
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

**MP3 playback** — dr_mp3 decoder, I2S DMA output, smooth volume
- [ ] Integrate dr_mp3 single-file decoder
- [ ] Wire I2S output via HAL
- [ ] Volume control (smooth, zipper-free)
- [ ] Play from catalog: seek, stop, next/previous

**Ring tower navigation** (UI/UX)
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

## Phase 3 — Pro audio + GPU

**USB UAC 1.0** — add to the composite, audio device for a DAW

**LE Audio** — the BTDM v1.4.0 controller exposes full ISO (CIS + BIG,
confirmed by RE), so LE Audio unicast/broadcast is reachable: LC3 codec on the
M55, ISO data path through miniBLE, sink into the DSP pipeline.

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
Classic Bluetooth audio (A2DP/HFP) — the installed controller is LE-only
(confirmed by RE); LE Audio is the audio path.

---

## Hard constraints

- **2.67 ms** per audio tick (48 kHz / 128 frames)
- **1.07 MiB** app partition — `--gc-sections` drops unused code
- **~1.2 MiB SRAM** — audio DSP budget < 64 KiB
- **No malloc** — all state is static or stack-allocated at init
- **No touchscreen** — thumb-ring + click is the only input
