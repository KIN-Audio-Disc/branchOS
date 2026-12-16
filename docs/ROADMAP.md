# KIN firmware roadmap — Apollo510D Lite

Last updated: 2026-12-15
Platform: Cortex-M55 @ 96 MHz, MVE/Helium, 1.07 MiB app partition (BLE build)
Display: 240x240 round 1.2" LCD, thumb-ring + pointer-click input
Connectivity: USB-C (native peripheral), BLE (KDP mirroring)

---

## Current position — KIN firmware line (2026-12-16)

```text
  DONE    DONE       DONE              DONE         DONE          DONE            NEXT STOP         NEXT          GATED
    |       |          |                 |            |              |               |              |             |
  [MVP]--[Canvas/KDP]--[branchOS/RTIC]--[miniBLE]--[owned BLE]--[CM4 bind / HIL]--(( LE Audio ))--[DSP / beat]--[release]
   USB    KDP v2       one RTIC image    sole host    first-party    A870 solved     ISO + LC3     noctilio     pin cascade
   MP3    WASM SDK     FreeRTOS retired  Cordio/WSF   transport/      stage=6 ready   wiring        ping-pong    owner-only
                       rename complete  retired      no patches     radio=0/0       pending       shim landed  (no push)
                                                                   adv=1 as KIN Media

  LOCAL SPUR: [noctilio ping-pong]--[LeafOS setting]--[AS shim]   (feature-detected; pinned artefact unchanged)
```

BLE HIL is solved: the controller was *not* replaced. Same SHA `75fa468a…`;
the five-word A870 host request fixed the bind (no OTA needed), with
`radio=0`, `opmode=0`, `adv=1`, 14 HCI command-completes and no HCI errors.
Legend: `[stop]` = proven, `(( next stop ))` = the work to pick up, `[next]`
= queued, `[gated]` = owner-only. The *controller* is the remaining vendor
boundary; the host, transport and build above it are now first-party. See
[BLE ownership plan](BLE_OWNERSHIP_PLAN.md),
[CM4 named-function map](CM4_NAMED_FUNCTIONS.md) and
[radio-status report](BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md).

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

**Native music-player UI** — HISTORICAL (pre-leafOS, not the current image)
- track_list.c, player_state.c, coverflow_ui.c — deleted 2026-11-17: the
  seqlock list, the BROWSE → LOADING → PLAYING → BACK machine and the native
  coverflow were host-tested before leafOS took over navigation
- `cover_art.c` — placeholder loader retained, but the current UI is the
  leafOS ring behind the WASM guest

**WASM UI playground** (front-end dev loop) ✅ playground SDK designed + landed; UI concepts next
- The on-device UI is **WASM-driven**, not a bespoke native navigation model:
  write sketches in AssemblyScript, push `.wasm` over USB CDC with hot-swap,
  and iterate in seconds — no reflashing, no C round-trips
- Ring-tower navigation is **removed** (2026-08-10). The former native
  coverflow fallback was deleted too; the on-device UI is the leafOS/WASM
  guest (see `docs/CREATIVE_PLATFORM.md`)
- The playground SDK (the sketch API surface: canvas, input, KDP mirror hooks)
  is designed and landed: the host-import API in `platform/wasm/player_api.h`,
  the WAMR wiring, and hot reload all run on hardware (commit `4018881`).
  Remaining work is building new UI concepts on top of the SDK (see **WASM
  hot-swap** in Phase 2)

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

**KDP protocol** ✅ v1 running on HW; **KDP** ✅ DONE; **Gyrfalcon** code ready but not enabled as the default renderer in the current build (see below)
- v1: Swift/C protocol carrying GPU-level draw instructions, retrieves
  front-end interactions over low-latency BLE. Inspiration: RDP/VNC — but
  lighter because we control the full stack. Two endpoints: the raylib desktop
  app and the Swift iOS mirror terminal (the latter deleted in E6 — iOS is not
  being ported; KIN-CONNECT is the phone-facing path). Wire frozen, running on HW.
- **v2 (lockstep, desktop first, iOS last):** stateful-but-recoverable GPU
  instruction stream — sequence-numbered frames, checkpoint/resync, retained
  client state, gradient/triangle/transform/blend ops, bidirectional input
  uplink (encoder state-sync + button events), 2M PHY + max MTU. **Shipped**: wire
  pinned from `third_party/kin-engines/kdp/ops/ops.json` (`KDP_VERSION` is
  currently 8); encoder,
  transport, stream and uplink compiled into the image and wired
  (`src/kdp_uplink.c`, applied from `ports/miniBLE/miniBLE.c:225`);
  pin-derived vectors + parity gate green; live desktop mirror and device→client
  uplink running. The iOS mirror was deleted by owner decision, not ported.
  Contract: `docs/KDP.md`.
- **Gyrfalcon (replaces NemaGFX):** our own graphics stack — fixed-point
  software rasteriser (identical pixels on device/desktop/iOS), NemaP GPU as
  optional accelerator, immaculate font pipeline (VG/TTF block), WASM-facing
  SDK. Contract: `docs/GYRFALCON.md`. **Decision recorded 2026-08-12, not the
  current build:** `AP510_ENABLE_NEMAGFX` is ON (`CMakeLists.txt:19`) and
  `AP510_RENDERER_GYRFALCON` is never defined, so `src/display_service.c:9`
  takes the NemaGFX path. Hardware confirmation (P2.5) and NemaGFX removal
  (P4) are still open.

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

**M1 — On-device mixtapes** ✅ storage + engines in (host-tested); sequencer
  is HISTORICAL (host-tested, not in the one image); the UI surface lands in
  the WASM UI playground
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
- [x] `mixtape_sequencer.c/h` — HISTORICAL (host-tested, not linked into the
      one image): side accumulation, entry advance on EOF/trim boundary,
      stop-at-end behind an ops vtable
- [x] CDC commands (MIXTAPE-LIST/GET/CREATE/DELETE/RENAME/NOTE,
      MIXTAPE-ENTRY-ADD/REMOVE/MOVE/TRIM, MIXTAPE-PLAY/STOP per §8.1;
      MIXTAPE-SET-COVER pending KDP chunked transport)
- [ ] Mixtape sides surfaced through the WASM UI playground (side-boundary
      UI, "End of Side A") — the playback/sequencing core is done

**M2 — Heaven companion SDK** (iPhone + Desktop): the mixtape editor
  (create/name/note/reorder/trim) is part of the KIN companion SDK, not a
  standalone tool. The same SDK surface on both platforms also carries music
  sync (load/edit/delete tracks), firmware update, and the KDP mirror — one
  wire contract (USB CDC + BLE KDP), two clients.
- Desktop (raylib) and iPhone (KIN-CONNECT) share `docs/DESKTOP_APP_SPEC.md`
  as the contract; the deleted Swift client's notes went with `ios/` in E6.
**M3 — Recording** (mic capture → MP3 → append to mixtape; `is_recording`
  flag supported in the format from day one)

---

## Phase 3 — miniBLE runtime (BLE stack ownership)

**BLE host: miniBLE** ✅ migration complete (P3, 2026-08-16) — Cordio/WSF retired
- Direction (2026-08-10): own the BLE stack. miniBLE is the runtime host;
  Cordio is removed. Rationale: full control of the HCI/radio path, the LE
  Audio host layer, and GATT/SMP behavior — no vendor black box on the path
  that matters.
- Historical migration record: `docs/BLE_MIGRATION.md` (Cordio → miniBLE).
- miniBLE is now the **sole linked host** in the one image (`tests/test_miniBLE.c`
  covers its host side). The transport is first-party under
  `ports/miniBLE/transport/` — no sparse snapshot or patch chain.
- BLE HIL ✅ SOLVED (2026-12-16): unchanged controller (`75fa468a…`),
  five-word A870 request, `stage=6 ready`, `radio=0`, `opmode=0`, `adv=1` as
  `KIN Media` (14 HCI command-completes). See
  [radio status](BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md).

**LE Audio** — the BTDM v1.4.0 controller exposes full ISO (CIS + BIG,
confirmed by RE). miniBLE carries the host-tested LE Audio layer — ISO HCI
opcodes (0x204B/0x204D/0x204F/0x2050/0x2052/0x2053), PACS/ASCS GATT, a
simplified ASCS §3.6 ASE state machine with Control Point dispatch, CIG
lifecycle tracking, an ISO SDU ring, and an LC3 codec vtable. With miniBLE the
sole host and BLE HIL solved, **LE Audio is the next roadmap stop**: the
remaining work is firmware wiring — full ASCS v1.0 §3.6 compliance, LC3
encode/decode on the M55, HCI ISO routing, and a real source peer for
end-to-end validation (see
[BLE_LE_AUDIO_UNICAST.md](BLE_LE_AUDIO_UNICAST.md)).

**Beat-synced crossfades** 🚧 analysis core in (`beat_sync.c`); needs the
  double-decode path to land before transitions can ride the beat grid
- BPM detection + beat grid on the decoded PCM energy envelope
- Crossfade start/end snapped to downbeats when track BPMs are compatible
  (within ±10 BPM); falls back to plain crossfade otherwise

**Audio DSP pipeline** ⏸️ deferred until after LE Audio. When resumed: buffer
handoff, pluggable chain (parametric EQ, volume/mixing, dynamics, reverb) on
the RTIC hardware tasks — there is no legacy scheduler DSP task.

**USB UAC 1.0** ⏸️ parked with the DSP work — add to the composite as an
audio device for a DAW once the pipeline exists.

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

## Tooling & repo health (2026-08-16 — single-source discipline landed)

All audit findings F-01..F-17 (2026-08-16 audit) are closed. The
wire-format layer is single-sourced (the pin-derived src/kdp_protocol_table.inc, ble_ids.py, cdc_protocol.py +
per-target generators, regenerated and parity-pinned), the iOS kit is gone by
owner decision, the miniBLE host has the uplink path, ctest is the one test manifest, and the
gate is fast (preflight ~14 s).

HISTORICAL (2026-08-16): the P2 HIL exit was recorded as BLOCKED on
inbound-ACL delivery. That blocker is closed — the corrected five-word A870
host request brings the unchanged controller to `stage=6 ready` and
`KIN Media` advertising (2026-12-16). Cordio/WSF removal (P3) is DONE; the
sparse snapshot and patch chain are gone and the transport is first-party.
Future single-source/dispatch work should cite this section and
`docs/BLE_OWNERSHIP_PLAN.md`.

**Edge inference (CMSIS-NN).** `ns-cmsis-nn` is vendored under
`vendor/ns-cmsis-nn/` and linked with the default activation, fully-connected,
softmax and nnsupport groups; `src/cmsis_nn_result.[ch]` is the host-tested
verification helper. Next: real models through `make model-aot` and parity
against the tiny INT8 result path (docs/ARCHITECTURE.md system map).

**Classic BR/EDR exploration.** `ports/miniBLE/` carries host-tested classic
host components (A2DP/AVRCP/AVDTP/sink, L2CAP-classic, LC3, SBC) that are a
roadmap non-goal (no classic audio runtime target). Decision needed: keep as
exploration or move out of the shipping port — not a build burden today.

## Non-goals (this branch)

On-device ASR — the design is **KIN-ASR** (`KIN-ASR-v2.2-spec.md`, superseding
`KIN-ASR-v1.0-spec-final.md`), which itself supersedes the MicroZip effort.
The ASR *spec* is tracked on main; the implementation and training pipeline
live on `origin/microzip-svdf-v1.1` and are not part of this branch's build.
On-device ID3 scanning — deferred, metadata flows through the catalog.
Ring-tower navigation — **removed** (2026-08-10). The on-device UI is
WASM-driven through the UI playground SDK; the former native coverflow
fallback is deleted, not a live path.
Classic Bluetooth audio (A2DP/HFP) — the controller hardware supports BR/EDR
(SCO/eSCO, page scan, inquiry, SSP) and miniBLE carries host-tested classic
host components (L2CAP-classic, SDP client, AVDTP, AVRCP target, SBC, A2DP
sink) purely for exploration; a classic audio profile is not a firmware
runtime target on the current roadmap.
PAwR (BLE 5.4 periodic responses) — not supported by the installed controller.

---

## Hard constraints

- **2.67 ms** per audio tick (48 kHz / 128 frames)
- **1.07 MiB** app partition — `--gc-sections` drops unused code
- **~1.2 MiB SRAM** — audio DSP budget < 64 KiB
- **No malloc** — all state is static or stack-allocated at init
- **No touchscreen** — thumb-ring + click is the only input
