# Firmware & Model Status

Last updated: 2026-08-16

## Platform

| Property | Value |
|---|---|
| SoC | Apollo510L (Cortex-M55, Armv8.1-M) |
| Toolchain | arm-none-eabi-gcc 15.2.rel1 |
| Extensions | MVE/Helium2 (`__ARM_FEATURE_MVE=3`), DSP (`__ARM_FEATURE_DSP=1`), FPU |
| SIMD width | 128-bit (MVE), 4×f32 / 8×i16 / 16×i8 |
| FP16 | Hardware half-float via MVE |
| SRAM | 1210 KiB BSS budget (creative runtime build), 1210 KiB (bridge build) |
| Flash | 416 KiB text, 6 KiB data (current BLE build, incl. heliaAOT module + music-player UI + Heaven engines) |
| App partition | 1 122 304 B (with BLE flash reservation) |
| BLE controller | BTDM v1.4.0 (type-3) installed; raw image under RE in Ghidra |

## Firmware Map

### DSP library — CMSIS-DSP v1.17.1 [`modules/ns-cmsis-dsp/`] (linked via `nsx::cmsis_dsp`)

| Status | Component | Groups compiled | Notes |
|---|---|---|---|
| **DONE** | Library integrated | All 16 groups | `nsx::cmsis_dsp` linked; unused functions discarded by `--gc-sections` |
| **DONE** | Firmware smoke test | FIR impulse-response check at boot | `cmsis_dsp_smoke_test()` + host test `test_cmsis_dsp_smoke` |
| **DONE** | MVE acceleration | Compiler auto-vectorizes; MVE intrinsics available | `__ARM_FEATURE_MVE=3` via `-mcpu=cortex-m55` (GCC 15.2) |
| DONE | FIR filters | `arm_fir_f32/q31/q15/q7` | Helium-optimized paths auto-selected |
| DONE | Biquad filters | `arm_biquad_cascade_df1/df2T_f32`, q31, q15 | DF1 + DF2T transposed forms |
| DONE | FFT | `arm_cfft_f32/q31/q15`, `arm_rfft_fast_f32/f64/f16` | Radix-4, mixed-radix; MVE-optimized |
| DONE | MFCC | `arm_mfcc_f32/q31/q15/f16` | Mel-frequency cepstral coefficients |
| DONE | Basic math | add, sub, mult, scale, abs, negate, offset, clip, dot_prod | All f32/q31/q15/q7/u8 variants |
| DONE | Statistics | max, min, mean, RMS, std, variance | Audio metering |
| DONE | Window functions | Hamming, Hanning, Blackman, etc. | For FFT pre-processing |
| DONE | Support | copy, fill, convert, float-to-fixed, etc. | |
| PENDING | Application audio pipeline | No DSP processing in audio_service.c yet | Audio is passthrough PDM→I2S |

### Neural network — CMSIS-NN [`vendor/ns-cmsis-nn/`] (linked via `nsx_cmsis_nn`)

| Status | Component | Groups compiled | Notes |
|---|---|---|---|
| **DONE** | Library integrated | `activation;fullyconnected;softmax;nnsupport` (default; CMake cache `NSX_CMSIS_NN_GROUPS`) | `nsx_cmsis_nn` linked; unused functions discarded by `--gc-sections` |
| **DONE** | MVE acceleration | `ARM_MATH_AUTOVECTORIZE` enables Helium C paths | Inline DSP asm disabled to avoid register conflict with MVE |

### AOT inference — heliaAOT v0.18.0 [`models/` + `modules/audio_cmd_aot/`] (linked via `nsx::audio_cmd_aot`)

| Status | Component | Notes |
|---|---|---|
| **DONE** | Pipeline wired | `make model-aot` compiles `models/audio_cmd_int8.tflite` (tiny int8 audio-feature classifier, schema-built fixture) to deterministic static C in `modules/audio_cmd_aot/`; pinned compiler version, generated module checked in |
| **DONE** | Kernel reuse | Generated module links the vendored `nsx::cmsis_nn` (fully connected + softmax + nnsupport groups) — no interpreter, no runtime model payload, static arenas only (no malloc) |
| **DONE** | Golden-data boot check | `audio_cmd_aot_smoke_test()` runs the compiler-embedded stimulus/expected-output test case at boot after the CMSIS-NN smoke test |
| **DONE** | Host verification | `test_audio_cmd_aot` runs the same generated test case on the host (ASan/UBSan) plus a two-run determinism check |
| PENDING | Real audio-NN models | KWS/sound-classification models through the same pipeline into the audio service |

### KIN-ASR (on-device speech-to-text) — spec on main, pipeline on `microzip-svdf-v1.1`

The on-device ASR design is **KIN-ASR** (`KIN-ASR-v2.2-spec.md`, superseding
`KIN-ASR-v1.0-spec-final.md`), which itself supersedes the MicroZip effort
(`MicroZip-SVDF v1.1`, `MicroZip-SVDF ASR v1.0`, `MicroZip-MVE v2026.1`). The
spec is tracked on main; the implementation and training pipeline live at
`origin/microzip-svdf-v1.1`: frontend, executor, decoder, RTT bridge,
Phase 0 validated at 358.3 MMAC/s, training code, keyword spotting.
Trained weights and WER baseline are pending.

### Audio pipeline [`src/audio_service.c`]

| Component | Status | Notes |
|---|---|---|
| PDM capture (I2S) | CONTRACT | `audio_service_bind_pdm()` backend contract; no DMA capture wired yet |
| AIC3204 codec output | **DONE** | `aic3204.c` — I2S master, PRB_P11 (6 stereo biquads), ping-pong DMA, NCO varispeed |
| AUDA1777 codec (EVB) | **DONE** | `auda1777_backend_t` — EVB soundkit module, legacy path; both backends coexist |
| Codec backend wiring | **DONE** | `app_runtime.c` — `aic3204_config_t` populated, `codec_backend_*` vtable bound via `audio_service_bind_aic3204()` |
| MP3 decode + output | **DONE** | `dr_mp3` decoder in `audio_player.c`; integer Q8 dB volume ramp, F32→S16 output to codec backend |
| Tape-start effect | **DONE** | `tape_start.c` — linear NCO divider ramp from 5× to 1× over 800 ms, 16 steps, integer-only |
| EQ preset system | **DONE** | `audio_dsp.c` — flat/warm/bright presets + advanced 6-band mode; all converge on `aic3204_peq_build()` |
| EQ live-path bridge | **DONE (register-level)** | `audio_eq.c` — the chosen preset's frames are applied by `output_init()` between codec cold start and I2S start; host-proven by `audio_eq_wiring`, no audible claim |
| EQ coefficient math | **DONE** | `aic3204_dsp.c`, `aic3204_peq.c`, `aic3204_djm_eq.c` — ported from FIRMWARE_0, pure math, host-tested |
| **DSP chain** (FIR, limiter, mixer) | **PENDING** | EQ is live; FIR, dynamics, mixing not yet in the signal chain |
| GPU-accelerated FFT visualization | **PENDING** | Display service exists, no audio viz |
| Build integration | **DONE** | `CMakeLists.txt` — `option(AP510_ENABLE_AIC3204 ...)` guards all audio DSP sources; OFF by default |

### Other subsystems

| Component | Status | Notes |
|---|---|---|
| BLE controller RE | DONE (2026-08-08) | `ap510l_cm4` Ghidra project on `cm4_btdm_v1p4p0_raw.bin`: 1748 functions, 1748 custom-named, 0 `FUN_*` remaining, 86 tags; ISO/CIS/BIG, vendor HCI, and SMP crypto fully documented (see below) |
| NemaGFX GPU | DONE | 2D GPU rendering |
| WASM (WAMR) | DONE | Creative-code runtime |
| TinyUSB MSC | DONE | eMMC as USB drive |
| FreeRTOS | DONE | Scheduler, tasks for audio/display/BLE/WASM |

### Music-player UI [`src/track_list.c`, `src/player_state.c`, `src/coverflow_ui.c`, `src/cover_art.c`]

| Component | Status | Notes |
|---|---|---|
| Track list | DONE (host-tested) | `track_list.c` — seqlock + truncation; single-writer (library task) builds from catalog, display task re-syncs on generation bump |
| Player state machine | DONE (host-tested) | `player_state.c` — BROWSE → LOADING → PLAYING → BACK; audio behind `player_audio_ops_t` vtable (host-testable, firmware-bound to `audio_player`) |
| Coverflow browse UI | DONE | `coverflow_ui.c` — native coverflow browse + now-playing on the 240×240 round LCD; drawn when a WASM sketch is absent |
| Cover art loader | DONE (host-tested) | `cover_art.c` — placeholder loader on `kdp_image_store` + display_service stub |

### KDP JPEG codec [`src/kdp_jpeg_decode.c`, `src/kdp_jpeg_encode.c`]

| Component | Status | Notes |
|---|---|---|
| Decoder | DONE (host-verified) | Baseline JPEG: Huffman, DCT, chroma subsampling — for cover art + mirrored resources |
| Encoder | DONE (host-verified) | Baseline JPEG encoder; `test_jpeg_roundtrip` verifies encode→decode agreement |
| Determinism | DONE | No external JPEG library — firmware/desktop/mobile share one implementation |

### Heaven — Mixtapes (M1 storage + engines) [`src/mixtape_*.c`, `src/trim_engine.c`, `src/transition_engine.c`, `src/beat_sync.c`]

| Component | Status | Notes |
|---|---|---|
| On-disk format | DONE (host-tested) | `mixtape_format.c` — 128 B header (incl. `entry_offset` index, Option B) + 16 B entries; dual-slot commit |
| Store | DONE (host-tested) | `mixtape_store.c` + `mixtape_store_fatfs.c` — FatFs-backed, bounded in-RAM buffer (~60 entries), crash-safe |
| Trim engine | DONE (host-tested) | `trim_engine.c` — frame-accurate (`drmp3_seek_to_pcm_frame`), seek clamped to `[start_ms, end_ms]` |
| Transition engine | DONE (host-tested) | `transition_engine.c` — gap (default 1500 ms) / seamless / crossfade; mode + durations in header |
| Beat sync | DONE (host-tested, analysis core) | `beat_sync.c` — BPM autocorrelation, beat grid, beat-matched crossfade alignment; crossfade riding needs the Phase-3 double-decode path |
| Sequencer | DONE (host-tested) | `mixtape_sequencer.c` — side accumulation, EOF/trim-boundary advance, stop-at-end; wired into `app_runtime.c` via ops vtable |
| Mixtape sides in the WASM UI playground | PENDING | side-boundary UI via the sketch SDK |
| CDC commands | DONE (host-tested) | `MIXTAPE-LIST/GET/CREATE/DELETE/RENAME/NOTE`, `MIXTAPE-ENTRY-ADD/REMOVE/MOVE/TRIM`, `MIXTAPE-PLAY/STOP` per `docs/HEAVEN.md` §8.1; `MIXTAPE-SET-COVER` pending v2 chunked transport |

## BTDM v1.4.0 controller — RE feature surface

Reverse-engineering of the installed type-3 controller (`cm4_btdm_v1p4p0_raw.bin`,
Ghidra project `ap510l_cm4`) mapped the full HCI surface. The controller is
**dual-mode** (BR/EDR + LE). The "BTDM" firmware name stands for Bluetooth Dual
Mode. Standard HCI command groups (OGF 1–6) are dispatched via the
`hci_group_binary_search` binary-search function (`FUN_0001fac4`) over a
descriptor table at `0x5acf8` (8 groups × 8 bytes). LE commands use a separate
host-facing table at `0x5bca8` (89 entries), and ISO/system commands use the
table at `0x5ce50` (33 entries).

### BR/EDR command surface (groups 0–6 at `0x5acf8`)

| Group | OGF | Table address | Entries | Key commands |
|---|---|---|---|---|
| 0 | 1 (Link Control) | `0x5ba34` | 38 | Inquiry, Create Connection, Disconnect, Accept/Reject Connection, Link Key, PIN Code, Remote Name, **Setup Synchronous Connection (SCO)**, Enhanced SCO, Secure Simple Pairing (IO Capability, User Confirmation, Passkey), Set Clock Offset |
| 1 | 2 (Link Policy) | `0x5b9b0` | 11 | Hold/Sniff/Park Mode, QoS Setup, Role Discovery, Switch Role |
| 2 | 3 (Controller & Baseband) | `0x5b5d8` | 82 | Set Event Mask, Reset, Set Event Filter, Read/Write Scan Enable, Read/Write Page Scan Activity, Read/Write Class of Device, Read/Write Page Scan Type, Read Local Name, Write Local Name, Read/Write Authentication Enable, Read/Write Encrypt Mode, Host Buffer Size, Read Link Supervision Timeout, Read/Write AFH Channels, Read/Write LE Host Support, Read Synchronous Flow Control Enable |
| 3 | 4 (Informational) | `0x5b584` | 11 | Read Local Supported Commands, Read Local Supported Features, Read Local Extended Features, Read Buffer Size, Read BD_ADDR, Read Data Block Size, Read Local Supported Codecs |
| 4 | 5 (Status) | `0x5b4f4` | 8 | Read Failed Contact Counter, Read Link Quality, Read RSSI, Read AFH Channel Map, Read Clock |
| 5 | 6 (Testing) | `0x5b4b8` | 5 | Read Loopback Mode, Write Loopback Mode, Enable Device Under Test |
| 6 | 0x3F (Vendor) | `0x5ad38` | 29 | 0xFC0B, 0xFC13–0xFC17, 0xFC1A, 0xFC45, 0xFC50, 0xFC57, 0xFC70–0xFC77, 0xFC80–0xFC88, 0xFCE0 |

### LE command surface (host table at `0x5bca8`, 89 entries)

| Feature | Controller | Notes |
|---|---|---|
| LE 1M / 2M / Coded PHY | YES | `0xFF 79 FF FF BE 19 00 00` features bitmap |
| Extended advertising / periodic adv / CSA#2 | YES | 0x2036–0x2046 handlers |
| **ISO (CIS + BIG / broadcast)** | **YES** | `le_create_cis` 0x204D, `le_set_cig_params` 0x204B, `le_create_big` 0x2068 — **LE Audio is reachable** |
| PAST / CTE (AoA/AoD) | YES | 0x207B–0x207F |
| **PAwR (BLE 5.4 periodic responses)** | **NO** | feature bit 5.2 = 0; no 0x2069–0x206C handlers |

### BR/EDR + LE combined

| Feature | Controller | Notes |
|---|---|---|
| Bluetooth Classic (BR/EDR) | **YES** | Full Link Control (38 cmds), Controller & Baseband (82 cmds); page scan, inquiry, SCO/eSCO, SSP, role switch all present |
| SCO / eSCO audio | **YES** | `Setup Synchronous Connection` (OCF 0x1D), `Accept/Reject Synchronous Connection Request` (OCF 0x1F/0x20), Enhanced SCO (OCF 0x30/0x33/0x34) |
| A2DP / HFP / AVRCP | **NOT IN CONTROLLER** | These are host-side profiles; the controller provides the BR/EDR transport (ACL + SCO) but the Cordio host stack on the M55 is LE-only. Classic audio profiles would require a BR/EDR host stack (e.g., Bluedroid, NimBLE BR/EDR) |
| Vendor config HCI | YES | 0xFC76–0xFC88 (`vendor_update_nvds_cfg`, `vendor_set_tx_power_cfg`, ...) |
| `SET_RSS_OPMODE` | YES | IPC system-request (not HCI), `radio_system_request_handler` 0x57f6a (v1p4 layout; registered as opcode 0x206C in the ISO/system cmd table at 0x5cf04; was 0x57fc2 in v1p3) |

### Dispatch architecture

Three dispatch families handle HCI commands:

1. **Standard HCI (0x1100/0x1101)**: `msg_pump_1100` (0x1e624) → `hci_group_binary_search` (0x1fac4) → 8-group descriptor table at 0x5acf8. Groups 0–5 = BR/EDR OGFs 1–6, group 6 = vendor (OGF 0x3F), group 7 = LE (returns 0; LE uses path 2).
2. **LE HCI (0x1102)**: `table_bsearch_t48` → host-facing table at 0x5bca8 (89 × 8-byte entries).
3. **ISO/system (0x1103)**: `table_bsearch_t41` → table at 0x5ce50 (33 × 8-byte entries).

Consequence for KIN: the controller hardware supports both BR/EDR and LE. To use
classic audio (A2DP/HFP), a BR/EDR host stack would need to be added to the M55
application — Cordio currently only drives the LE side. For LE Audio, unicast
CIS is reachable at the miniBLE host layer (host-tested ASE state machine with
ASCS v1.0 opcodes/response codes, CIG lifecycle tracking, ISO SDU ring fed by
the HCI ISO 0x05 path, and the LC3 codec vtable — miniBLE is the ONLY host
now (the Cordio host was removed in P3, 2026-08-16; BLE_MIGRATION.md)); what
is still required is the firmware wiring of that host layer (CIG lifecycle in
the runtime, LC3 encode/decode on the M55, ISO routing into the audio pipeline
— Phase 4). Broadcast BIG
receive is blocked by the controller's non-host-HCI sync framing (0x5ce50
ISO/system-table dispatch, not host HCI opcodes). See
[BLE_LE_AUDIO_UNICAST.md](BLE_LE_AUDIO_UNICAST.md) for the engineering spec.

## Training Status

All ASR training work lives on `origin/microzip-svdf-v1.1`; the on-device
design is spec'd on main as **KIN-ASR** (`KIN-ASR-v2.2-spec.md`). This branch
is focused on the KIN music player and audio DSP pipeline.

## Known Issues

1. CMSIS-NN `ARM_MATH_AUTOVECTORIZE` is forced ON because MVE register pressure makes the hand-tuned DSP inline asm (`arm_nn_mat_mul_core_4x_s8.c`) unbuildable under MVE. GCC auto-vectorizes the C path with Helium instructions instead — functional, but the hand-tuned path may be more efficient.
2. ~~`audio_player_task()` output path writes to the codec backend vtable but the DMA buffer copy is incomplete — `s_out[]` is populated but not pushed to `aic3204_write()`.~~ **FIXED (8651a04):** Added `write()` vtable entry to `aic3204_backend_t`; `audio_player_task()` now calls `be->write()` to push decoded PCM to the codec FIFO.
3. ~~No task currently calls `audio_player_task()`. The native service task handles DMA events but does not drain the player. Needs scheduling in `app_runtime.c`.~~ **FIXED (3630845):** the `audio_task` in `src/app_runtime.c` now calls `audio_player_task()`, so the native audio task drains the player.

## Mirror robustness — 2026-08-12

- **Encoder 0-stop fixed (device-side count authority).** The KDP uplink
  carries no item count (frozen wire), so `kin_input` wrapped against its init
  default of 1 and selection was stuck at 0 for every position. The device now
  publishes its own list size (`kin_input_set_item_count()` — track list, or
  9 demo items) and the desktop keeps its free-running position inside the i16
  wire range. Host test `test_uplink_position_wraps_with_device_item_count`
  proves negative positions wrap to count-1.
- **CONN_DROP self-recovery.** `ble_peripheral.c` detects the connection-drop
  signature (opens/closes without MTU/CCC) and, after two in a row with the
  radio idle, re-arms the controller with `DmDevReset()` (HCI Reset, not a
  power cycle). Counters in the RTT heartbeat and `[BLE-DIAG]`:
  `conn / drop / streak / reset`.
- **Desktop auto-reconnect.** `kin_mirror.c` restarts the BLE bridge on
  `STATE socket-closed` with 1/2/4 s backoff; `kdp_ble_bridge.py` no longer
  swallows a dead link. See `docs/BLE_RADIO_RECOVERY.md` §6.1–6.2.

## P2 gate — 2026-08-16

- **P2 connect+discovery leg PASSED on hardware** (`make ble-hil-test` green;
  docs/BLE_MIGRATION.md §P2). The long-blocking failure turned out to be
  **device-side, not the Mac**: the CONN_STALE recovery watchdog tore down
  every usable link ~20 s after its one-shot MTU re-arm (WRITE/READ events
  were never emitted). Fix: `on_link_healthy` disarms the stale killer for
  healthy links (a4cb5a7) — verified live, link survives past the old kill
  point with MTU 247 + full discovery.
- **Logging infrastructure that made it findable:** the RTT ring's
  skip-mode full-ring silent blackout (a0f3dc0: TRIM + RdOff sync + silence
  watchdog) and the panic-dump crash forensics (crash → eMMC → `[PANIC]`
  replay, hardware-proven incl. the D-cache-across-reset bug 4a348f7).
- **Gate central** moved from bleak-in-TCC-bundle to the raw-pyobjc
  `ble_trace` path (255d83f); macOS-stack no-ATT windows are aggravated by
  the bundle identity — docs/MAC_BLE_HOST.md.

## BLE/KDP stability arc — 2026-08-12/13

- **Connection-stale watchdog (fbde13d).** The "~25 second" mirror death was
  our own watchdog wedging a half-open connection; the watchdog now recovers
  it (`bba270b`), and an advertising-verify watchdog re-arms advertising after
  healthy teardown (`1243b9e`).
- **Advertising re-arm (3f0e54a).** Advertising is re-armed when it stops, not
  only after a disconnect.
- **Deaf-controller detection (9ec776b).** A controller that goes deaf is
  detected by evidence, not by waiting for an event.
- **Notify period restored to 10 ms (f43cdee).** 4 ms wedges the controller —
  measured on hardware. Notify cadence is the hard throughput ceiling of the
  KDP stream, so this is what keeps the mirror responsive.
- **KDP stream blockage fix (6aa3e54).** A frame nobody is draining is a
  blockage, not an in-flight frame: undeliverable checkpoints are abandoned
  after `KDP_STREAM_DRAIN_STALL_FRAMES` (30) so live frames and history
  recording resume. Same arc: sequence-disagreement freezes (`c44594e`),
  wrap-aware stale gate at `frame_seq` 255 (`234bf4a`), checkpoint re-arm
  loop (`c502327`) and checkpoint priority (`bb15975`), and the single
  encoder resolution (`6f9efee`).
