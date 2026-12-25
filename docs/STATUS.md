# Firmware & Model Status

Last updated: 2026-12-23 (pure-WAMR leafOS host and owned kin-lib codecs landed;
RTIC one-image, rename complete, BLE HIL solved). Rows marked **HISTORICAL**
record an earlier stage and are not claims about the current image. The runtime
authority is `docs/RTIC_ADR.md` (RTIC 2 is the foundation, not a pilot); the
vendor boundary is `docs/BLE_OWNERSHIP_PLAN.md`.

## Platform

| Property | Value |
|---|---|
| SoC | Apollo510L (Cortex-M55, Armv8.1-M) |
| Toolchain | arm-none-eabi-gcc 15.2.rel1 |
| Extensions | MVE/Helium2 (`__ARM_FEATURE_MVE=3`), DSP (`__ARM_FEATURE_DSP=1`), FPU |
| SIMD width | 128-bit (MVE), 4×f32 / 8×i16 / 16×i8 |
| FP16 | Hardware half-float via MVE |
| SRAM | 1210 KiB BSS budget (one scheduled RTIC image) |
| Flash | 416 KiB text, 6 KiB data (one scheduled image, incl. miniBLE, music-player UI and codec/I2S binding; heliaAOT and Heaven engines remain host-side) |
| App partition | 1 122 304 B (miniBLE/BLE flash reservation in the one image) |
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
| PENDING | Application DSP pipeline | No FIR/limiter/mixer stage yet | The live path decodes MP3 and writes bounded frames to the I2S DMA vtable; PDM capture is still a contract |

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
| AIC3204 codec output | HISTORICAL | the pre-integration driver `aic3204.c` owned a second 46.875 kHz FIFO and is not compiled; the live path uses `src/aic3204_i2c.c` through the board vtable |
| AUDA1777 codec (EVB) | HISTORICAL | `auda1777_backend_t` is the retained EVB soundkit backend, not the codec bound in the one image |
| Codec backend wiring | **DONE (one image)** | `src/audio_board_bindings.c` installs the I²C and I2S0 DMA vtables from `src/system_tasks.c`; the deleted src/app_runtime.c is no longer a boot path |
| MP3 decode + output | **DONE (one image)** | `src/audio_player.c`: `/audio.index` → `kin_asset_lookup` → owned `lib-mp3` (bounded 256 frames) → codec vtable → I2S0 DMA; one decode per native IRQ 92 hand-off |
| Tape-start effect | HISTORICAL | `tape_start.c` was the pre-port NCO ramp; not compiled into the one image |
| EQ preset system | HISTORICAL (host-tested) | `audio_dsp.c` presets and `aic3204_peq_build()` are host utilities; the live cold-start writes the P1 register sequence, not P11 |
| EQ live-path bridge | HISTORICAL (register-level) | the old `output_init()` bridge is host-proven by `audio_eq_wiring`; no audible claim and not the current board vtable |
| EQ coefficient math | **DONE (host-tested)** | `aic3204_dsp.c`, `aic3204_peq.c`, `aic3204_djm_eq.c` — pure math used by the bound path |
| **DSP chain** (FIR, limiter, mixer) | **PENDING** | FIR, dynamics and mixing are not yet in the signal chain |
| GPU-accelerated FFT visualization | **PENDING** | Display service exists, no audio viz |
| Build integration | **DONE (one image)** | `src/audio_board_bindings.c`, `src/audio_player.c` and the vendored `am_hal_i2s.c` are linked into `branchos`; there is no `AP510_ENABLE_AIC3204` option |

### Other subsystems

| Component | Status | Notes |
|---|---|---|
| BLE controller RE | DONE (2026-08-08) | `ap510l_cm4` Ghidra project on `cm4_btdm_v1p4p0_raw.bin`: 1748 functions, 1748 custom-named, 0 `FUN_*` remaining, 86 tags; ISO/CIS/BIG, vendor HCI, and SMP crypto fully documented (see below) |
| NemaGFX GPU | DONE | 2D GPU rendering |
| WASM (WAMR) | DONE | Pure-WAMR host: pinned leafOS core wasm (zero imports, 57 pages) + creative guest in one module pool; the 224 KiB device pool sizing for the core is OPEN |
| TinyUSB MSC / CDC | DONE (one image) | TinyUSB is linked unconditionally; `AP510_ENABLE_USB_MSC` only exposes the LUN, CDC is always present |
| RTIC hardware tasks | DONE | Chief orchestrator: four run-to-completion tasks (native IRQ 92, UI SysTick 30 Hz, library STimer compare0 4 Hz, USB IRQ 95); no C tasks, no scheduler heap; FreeRTOS retired and the rename to `rust/rtic/` is complete |
| BLE host / transport | DONE | miniBLE is the sole linked host; `ports/miniBLE/transport/` is first-party (no sparse snapshot or patch chain); Cordio/WSF removed |
| BLE HIL | **SOLVED (2026-12-16)** | Unchanged controller (`75fa468a…`), five-word A870 request; `stage=6 ready`, `radio=0`, `opmode=0`, `adv=1` as `KIN Media` |

### BLE HIL — SOLVED (2026-12-16)

The stage-3 bring-up failure recorded earlier here and in
`docs/CM4_DUAL_MODE_INTERFACE.md` is **resolved**. The controller was not
replaced: post-extract SHA-256 is still `75fa468a…`. The fix was host-side —
the five-word request `{0xA870, 3, shm_addr, shm_size, 704}` is now sent before
`ipc_service_open_instance()`, and the `AP510_NO_SHM_CONFIG_HANDSHAKE` shortcut
is gone. Boot now reports `stage=6 (ready) status=0 radio_status=0
opmode_status=0`, `advertising=1 hci_events=14 cmd_cmpl=14 hci_err=0`, and
advertises as `KIN Media`. Evidence:
[2026-12-15 radio status](BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md).

HISTORICAL (retracted 2026-12-16): the "no A870 receiver in this image" and
"P2 HIL blocked on inbound-ACL delivery" findings diagnosed the skipped or
four-word handshake, not a current controller limitation. The transport is
first-party and pinned by `config/ble-artifacts.json`.

Unrelated faults remain in the same boot log and are outside the BLE fix:
storage/catalog unmounted (`LFS_ERR_IO`), AIC3204/I2S not bound, display/GPU
init failed, and the creative runtime stopped.

### Music-player UI — HISTORICAL pre-port sources (deleted 2026-11-17; not current)

These were host-tested before leafOS took over navigation; none is compiled into
the one image. The current UI is leafOS's ring plus the WAMR glue.

| Component | Status | Notes |
|---|---|---|
| Track list | HISTORICAL (host-tested) | track_list.c — seqlock + truncation; single-writer (former library task) built from the catalog |
| Player state machine | HISTORICAL (host-tested) | player_state.c — BROWSE → LOADING → PLAYING → BACK behind a `player_audio_ops_t` vtable; the live CDC/player paths do not use it |
| Coverflow browse UI | HISTORICAL | coverflow_ui.c — native coverflow on the 240×240 LCD; replaced by leafOS navigation |
| Cover art loader | HISTORICAL (host-tested) | cover_art.c — placeholder on `kdp_image_store` + the display stub |

### Cover art codec (owned kin-lib `lib-jpeg` / `lib-id3` / `lib-png`)

| Component | Status | Notes |
|---|---|---|
| Decoder | DONE (host-verified) | `lib_jpeg_decode_rgb8/rgb565` (ABI 3, scratch API, libjpeg-turbo-exact) for cover art + mirrored resources |
| Encoder | DONE (host-verified) | `lib_jpeg_encode_rgb565`; the roundtrip test verifies encode→decode agreement |
| Metadata | DONE | ID3 through `lib-id3` strict parse (no local `id3.c`); no external JPEG library — firmware/desktop/mobile share one implementation |

### Heaven — Mixtapes (M1 storage + engines) [`src/mixtape_*.c`, `src/trim_engine.c`, `src/transition_engine.c`, `src/beat_sync.c`]

| Component | Status | Notes |
|---|---|---|
| On-disk format | DONE (host-tested) | `mixtape_format.c` — 128 B header (incl. `entry_offset` index, Option B) + 16 B entries; dual-slot commit |
| Store | DONE (host-tested) | `mixtape_store.c` + `mixtape_store_fatfs.c` — FatFs-backed, bounded in-RAM buffer (~60 entries), crash-safe |
| Trim engine | DONE (host-tested) | `trim_engine.c` — frame-accurate (reopen + decode-discard seek over owned `lib-mp3`), seek clamped to `[start_ms, end_ms]` |
| Transition engine | DONE (host-tested) | `transition_engine.c` — gap (default 1500 ms) / seamless / crossfade; mode + durations in header |
| Beat sync | DONE (host-tested, analysis core) | `beat_sync.c` — BPM autocorrelation, beat grid, beat-matched crossfade alignment; crossfade riding needs the Phase-3 double-decode path |
| Sequencer | HISTORICAL (host-tested) | `mixtape_sequencer.c` — side accumulation/advance, formerly wired into the deleted src/app_runtime.c; not in the one image |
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
table at `0x5ce50` (33 entries). This surface comes from the exported RE
database; the locally imported Ghidra program is a smaller fresh import, so
named-function addresses are tracked in `docs/CM4_NAMED_FUNCTIONS.md`. The
2026-12-15 "no A870 handler" reading was retracted by the 2026-12-16 HIL proof
(§ BLE HIL — SOLVED).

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
| Extended advertising / periodic adv / CSA#2 | YES | 0x2036–0x204D handlers (standard LE OCFs) |
| **ISO (CIS + BIG / broadcast)** | **YES** | `le_create_cis` 0x204D, `le_set_cig_params` 0x204B, `le_create_big` 0x2068 — **LE Audio is reachable** |
| CTE (AoA/AoD) | controller table | 0x207B–0x2081 handlers present in the LE table; miniBLE exposes no CTE API |
| **PAwR (BLE 5.4 periodic responses)** | **YES** | Feature bitmap `FF 79 FF FF BE 19 00 00`: byte 5 = `0x19` sets bits 40, **43 (advertiser)** and **44 (scanner)**. Host LE table at `0x5bca8` dispatches `0x2082 -> 0x22b60` (Set Periodic Advertising Subevent Data), `0x2083 -> 0x2474c` (Set Periodic Advertising Response Data), `0x2084 -> 0x247c8` (Set Periodic Sync Subevent), `0x2085 -> 0x25f8c` (Extended Create Connection v2), `0x2086 -> 0x22800` (Set Periodic Advertising Parameters v2). `0x2069`–`0x206C` are ISO/BIG system-table commands, not PAwR. |

### BR/EDR + LE combined

| Feature | Controller | Notes |
|---|---|---|
| Bluetooth Classic (BR/EDR) | **YES** | Full Link Control (38 cmds), Controller & Baseband (82 cmds); page scan, inquiry, SCO/eSCO, SSP, role switch all present |
| SCO / eSCO audio | **YES** | `Setup Synchronous Connection` (OCF 0x1D), `Accept/Reject Synchronous Connection Request` (OCF 0x1F/0x20), Enhanced SCO (OCF 0x30/0x33/0x34) |
| A2DP / HFP / AVRCP | **NOT IN CONTROLLER** | These are host-side profiles; the controller provides BR/EDR transport (ACL + SCO) but the shipping miniBLE host is LE-only. Classic audio would require a BR/EDR host stack |
| Vendor config HCI | YES | 0xFC76–0xFC88 (`vendor_update_nvds_cfg`, `vendor_set_tx_power_cfg`, ...) |
| `SET_RSS_OPMODE` | YES | IPC system-request (not HCI), `radio_system_request_handler` 0x57f6a (v1p4 layout; registered as opcode 0x206C in the ISO/system cmd table at 0x5cf04; was 0x57fc2 in v1p3) |

### Dispatch architecture

Three dispatch families handle HCI commands:

1. **Standard HCI (0x1100/0x1101)**: `msg_pump_1100` (0x1e624) → `hci_group_binary_search` (0x1fac4) → 8-group descriptor table at 0x5acf8. Groups 0–5 = BR/EDR OGFs 1–6, group 6 = vendor (OGF 0x3F), group 7 = LE (returns 0; LE uses path 2).
2. **LE HCI (0x1102)**: `table_bsearch_t48` → host-facing table at 0x5bca8 (89 × 8-byte entries).
3. **ISO/system (0x1103)**: `table_bsearch_t41` → table at 0x5ce50 (33 × 8-byte entries).

Consequence for KIN: the controller hardware supports both BR/EDR and LE. To use
classic audio (A2DP/HFP), a BR/EDR host stack would need to be added to the M55
application — the shipping miniBLE host only drives the LE side. For LE Audio, unicast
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
2. HISTORICAL (fixed 8651a04): the old output path populated `s_out[]` without pushing it; the current codec vtable has a `write()` entry and the player calls it.
3. HISTORICAL (fixed 3630845, then superseded by the RTIC cutover): the legacy scheduler `audio_task` in the deleted src/app_runtime.c used to call `audio_player_task()`. Today the native RTIC hardware task (IRQ 92) calls the decode accessor once per I2S hand-off; see `docs/RTIC_ADR.md`.
4. Unresolved and unrelated to BLE (same boot log): storage/catalog unmounted (`LFS_ERR_IO`), AIC3204/I2S not bound, display/GPU init failed, creative runtime stopped. See § BLE HIL — SOLVED above.

## Mirror robustness — 2026-08-12

- **Encoder 0-stop fixed (device-side count authority).** The KDP uplink
  carries no item count (frozen wire), so `kin_input` wrapped against its init
  default of 1 and selection was stuck at 0 for every position. The device now
  publishes its own list size (`kin_input_set_item_count()` — track list, or
  9 demo items) and the desktop keeps its free-running position inside the i16
  wire range. Host test `test_uplink_position_wraps_with_device_item_count`
  proves negative positions wrap to count-1.
- **CONN_DROP self-recovery.** `src/ble_mini_host.c` detects the connection-drop
  signature (opens/closes without MTU/CCC) and, after two in a row with the
  radio idle, re-arms the controller (`MB_ACT_RESET_REARM`: forced disconnect
  plus re-advertising, not a power cycle). Counters in the RTT heartbeat and
  `[BLE-DIAG]`:
  `conn / drop / streak / reset`.
- **Desktop auto-reconnect.** `kin_mirror.c` restarts the BLE bridge on
  `STATE socket-closed` with 1/2/4 s backoff; `kdp_ble_bridge.py` no longer
  swallows a dead link. Recorded in the 2026-08-12/13 BLE stability arc in this
  file (§6.1–6.2 of the historical recovery notes).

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
  the bundle identity (historical host-probe note; that note file is no longer
  in this tree).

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
