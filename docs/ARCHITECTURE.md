# Architecture

## System map (canonical inventory)

The product is eight systems, each with one owner agent in `.pi/agents/` and
(since the 2026-08-16 audit) one definition of its constants:

| # | System | Role | Code home | Single source / pins | Owner agent |
|---|--------|------|-----------|----------------------|-------------|
| 1 | **Arachnid** | host debug + HIL verification kit | `tools/arachnid.py`, `ble_*`, `rtt_*`, `hil_test` | `tools/hil_markers.py` + `src/hil_markers.h` | verification-hil |
| 2 | **WASM** | GLUE between leafOS and the system services (WAMR fast interpreter). It was the UI front-end until 2026-11-17; the UI is leafOS's now | `src/wasm_engine.c`, and leafOS's own sketch verbs (the old `platform/wasm/player_api.h` is superseded) | descriptor ABI pinned by `tests/test_wasm_abi.c` | wasm-playground |
| 3 | **Gyrfalcon** | GFX rasterizer (KDP's render half) | `src/gyrfalcon_*.{c,h}` | golden PPM corpus in `tests/fixtures/kdp_v4/golden/` | kdp-device-media |
| 4 | **RTIC hardware tasks** | scheduler + the system services (audio, storage, catalog, radio, USB) | `rust/rtic/src/tasks.rs` (four run-to-completion tasks: native IRQ 92, UI SysTick 30 Hz, library STimer compare0 4 Hz, USB IRQ 95), `src/system_tasks.c`, `src/creative_runtime.c`, `src/usb_msc.c`; the pre-port legacy scheduler task topology and src/app_runtime.c are gone | `config/image-symbols.json` + the final state in `docs/RTIC_ADR.md` | app-runtime |

The scheduler replacement is COMPLETE: `docs/RTIC_ADR.md` is the decision
record and the authority for the final one-image state.
| 5 | **MiniBLE** | BLE HCI host (shipping in the one image) | `ports/miniBLE/` | `docs/RTIC_ADR.md` integration 1 final state; `docs/BLE_MIGRATION.md` is historical | ble-migration |
| 6 | **KDP** | BLE draw commands (wire format) | `src/kdp_*`, `tools/kdp_*`, `desktop/kin_mirror.c` | `src/kdp_protocol_table.inc`, generated from the pin by `tools/check_generated.py` | kdp-clients |
| 7 | **CMSIS-NN / HELIAcore** | edge inference + AOT compile | `src/cmsis_nn_result.[ch]`, `modules/audio_cmd_aot` | *kernels not vendored yet* (spec C4); helia-aot pinned tool | audio-service |
| 8 | **CMSIS-DSP** | audio DSP on M55/Helium | `src/audio_dsp.c`, `aic3204_dsp.c` | `modules/ns-cmsis-dsp` (vendored) | audio-service |

Seams still open: CMSIS-NN kernel vendoring (planned under the ASR spec's C4
constraint) and the keep-vs-move decision for the classic (BR/EDR) exploration
components under `ports/miniBLE/` (roadmap non-goal). Everything else was
single-sourced by the 2026-08-16 architecture audit.

## Design goals

This template favors a short edit/build/hot-reload loop, reproducible inputs,
visible memory use, and explicit hardware assumptions. Four RTIC hardware tasks
supply the kernel and the system services; **leafOS supplies the user OS**. The
leafOS decision was made 2026-11-17 (the site's `KIN-AGENTS/docs/ECOSYSTEM.md` F5 records
why, and what was measured); the completed scheduler replacement is recorded in
`docs/RTIC_ADR.md`.

## Software layers

Three tiers, and the rule that keeps them apart: **leafOS owns the pixels,
the RTIC hardware tasks own the machine, the WASM module only translates
between them.** One image includes miniBLE/CDC, the bond store, one
`kdp_lock_*` owner, the AIC3204/I2S vtables and littlefs playback.

```text
leafOS (`third_party/leafos`, pinned by third_party/PINS.json)   ← THE USER OS
  └─ C-free v0.41.0: dist/leafos-core.wasm (zero imports, 57 pages) is the
     freestanding state machine; src/creative_guest.c instantiates it in WAMR
     and bridges the creative guest's `leafos` imports to its exports.
  └─ input arrives DECODED: wheel and KIN control input become lk_wasm_event
     records; leafOS never reads a sensor
Incrementally-filled creative GUEST (WAMR fast interpreter)      ← THE UI
  └─ dist/leafos-creative.wasm (ABI 524374, 34 leafos + 6 albatross doors):
     the p5 pages draw through doors into the core wasm; the host appends the
     21-field state_host lane before the guest's present() and closes the
     frame bracket through the core's lk_wasm_replay_ops. No native C leafOS
     translation unit is compiled and no native leafOS arena exists.
Application runtime (`src/` + `rust/rtic/`)                ← THE SYSTEM OS
  ├─ four RTIC hardware tasks (no scheduler, no software tasks):
  │    native mailbox hand-off (IRQ 92), UI tick (SysTick, 30 Hz),
  │    library/housekeeping (STimer compare0, 4 Hz), USB completions (IRQ 95)
  ├─ NemaGFX 240x240 RGB565 renderer (the panel path; KDP mirrors the frame)
  ├─ audio and library service boundaries
  ├─ storage: eMMC via `nsx-emmc` → littlefs → pica catalog (docs/BOOT.md)
  │    and `/audio.index` → `kin_asset_lookup` → bounded lib-mp3 decode
  ├─ NSX runtime API (`nsx_core_*`, delay, logging selection)
  ├─ miniBLE BLE host (GATT, SMP, KDP mirror, bond store) in this same image
  ├─ one `kdp_lock_*` owner (PRIMASK in `src/kdp_lock.c`)
  ├─ USB composite (MSC + CDC) via TinyUSB, linked unconditionally
  ├─ AIC3204 I²C + I2S0 DMA vtables (`src/audio_board_bindings.c`)
  ├─ CMSIS-NN / heliaCORE operator library
  └─ heliaAOT model module (audio_cmd_aot: static C compiled from a .tflite,
       links the same ns-cmsis-nn kernels, no interpreter)
  └─ raw Ambiq API when needed (`am_hal_*`, `am_bsp_*`)
       ├─ Ambiq board support package (vendored)
       ├─ Ambiq Apollo510L hardware abstraction layer
       ├─ CMSIS-Core and device definitions
       └─ Apollo510L peripheral registers
```

The one executable links the shipping miniBLE host stack, WAMR, the Apollo510
NemaGFX port, TinyUSB and CMSIS-NN. There is no Cordio image and no second BLE
ELF; `docs/BLE_MIGRATION.md` is the historical record. Static archives are
demand-linked.

**Panel color boundary (live).** NemaGFX presents an RGB565 panel framebuffer;
Gyrfalcon remains the opt-in software rasteriser. Color policy is not owned in
branchOS: one gyrfalcon quantizer emits RGB565 from RGB888 with a blue-noise
mask, and branchOS is the panel sink. leafOS RGB222 bytes are not decoded into
RGB565 here — the panel producer re-packs from RGB888. Authority:
`site/docs/QUANTIZATION_AUTHORITY.md`.

## What leafOS being the user OS conserves, and what it retires

Measured 2026-11-17 against `src/` (23,104 lines). The mismatch this decision
answers is real, but it is confined to one layer: **13,424 lines of system
services that leafOS consumes are untouched, and 3,214 lines of UI that leafOS
subsumes are the only ones in question** — of which 988 (`app_runtime.c`) were
already dead code.

That question was answered by deletion on 2026-11-17, and the answer was not
the plan. Three of the five files were unlinked and are gone; two are linked
and stay. `src/*.c` is 21,311 lines; the parent commit (9cee326) measures
22,900, so the six deleted files plus the two callers that lost a dead include
are **1,589 lines net** — 1,605 of `.c` gone, 16 added where `aic3204.c` and
`cdc_protocol.c` had to stop including a header that no longer exists. (The
earlier "down 1,942 from 23,253" figure spanned the KINCAT retirement as well
and could not be reproduced from any single parent, so it is replaced by the
measured pair.) The image is byte-identical either way
(`build/gcc-debug/branchos.bin`, 242,456 B, SHA-256 `55d49811…`), which is
the proof that what was deleted was in no image. **Re-verified 2026-11-14** by a
clean cross build (`rm -rf build/gcc-debug && make build`, arm-none-eabi-gcc
15.2.1, 136 targets): the resulting `.bin` hashes to
`55d498116fc260265ad7f589fd4d418417f59b842a3d0539732b9881c6574a76`, the same
value the pre-retirement image had. The host gate cannot make this measurement
— it compiles none of these files — and CI cannot either while it lacks the
proprietary SDK, so this number is evidence from a machine that has one.

| fate | files | why |
|---|---|---|
| **Deleted 2026-11-17 — unlinked** | `coverflow_ui.c` (381) + `.h`, `player_state.c` (236) + `.h` | the pre-port navigation model and its track-list state machine. Neither was in any target and neither defined a `T` symbol in the legacy image or in the `AP510_UI_SOURCE=leafos` image; leafOS has its own navigation (the kestrel ring) |
| **Deleted 2026-11-17 — unlinked** | `app_runtime.c` (988) + `.h` | the pre-port runtime, compiled by nothing, 0 `T` symbols. `app_runtime.h` was included by `src/aic3204.c` (for `app_runtime_native_mailbox()`, repointed at `system_tasks_native_mailbox()`) and by `src/cdc_protocol.c` — deleting a header three files include is a change to those files, which is why this waited for a named contract instead of a `rm` |
| **Retained — NOT dead** | `default_sketch.c` (25) | it is the 119-byte fallback WASM module `src/ui_source_legacy.c:44` loads at boot, and it is 2 `T` symbols in the shipping image (`g_default_sketch_wasm` at `0x00449468`, `…_size` at `0x00449464`). leafOS drops the fallback face by replacing that boot step, not by deleting the bytes |
| **Retained — NOT dead** | `transition_engine.c` (312) | it is compiled into four host test targets (`test_transition_engine`, `test_mixtape_sequencer`, `test_cdc_mixtape`, `test_cdc_protocol` — `tests/host/CMakeLists.txt:566,584,597,617`) because `src/mixtape_sequencer.h:30` includes `src/transition_engine.h`. It is in no firmware target. Deleting it means retiring `mixtape_sequencer` in the same change |
| **Retired — leafOS owns text** | `kin_font.c` (197) | a baked font8x5 5x7 face; leafOS's MSDF sampler is the text authority. It survives only if a KDP client still needs that exact table |
| **Rewired, not deleted** | `display_service.c` (625) | it is the draw→KDP bridge and the panel seam. Its canvas verbs go; its KDP half stays, fed by leafOS (`lk_sketch_frame`, or a palette blit) |
| **Rewired, not deleted** | `wasm_engine.c` (719) | stays as the WAMR host; its sketch API becomes leafOS's verbs and `platform/wasm/player_api.h` is superseded |
| **Judged at the port** | `cover_art.c` (228) | the art loader may be exactly what leafOS's browse/playlist readers want under another name — decide by reading the callers, not the filename |
| **Gone with KINCAT (052aaa5)** | `track_list.c` (77) | the catalog→rows adapter addressed the KINCAT catalog format, which the dialect retirement deleted. It is not "judged at the port" any more: there is no row store for it to read |
| **Kept untouched** | audio, storage, catalog, mixtape, BLE, USB, KDP transport, panic, debug (13,424) | they are services. leafOS has no opinion about a codec |

HISTORICAL (2026-11-17, before the pilot): the pre-pilot scheduler task topology lived
inside the file being retired. `src/creative_runtime.c` used to create the
`native` (priority 6), `ui` (3) and `library` (1) tasks, so deleting it because
"leafOS draws the UI" would have taken the audio and library services with it.
That trap was disarmed by moving the service bodies and then by the RTIC
hardware-task cutover; no task is created in the current image.

## Startup sequence

1. The reset vector enters the Apollo510L GCC startup code.
2. Startup establishes memory sections and invokes `SystemInit()`.
3. C/C++ runtime initialization completes.
4. `main()` calls `nsx_core_init()` to initialize the board/runtime substrate.
5. The application selects ITM output and performs its CMSIS-NN smoke test.
6. The storage path comes up: the eMMC is bound through the NSX `nsx-emmc`
   module, the littlefs image on it is mounted, and the pica catalog at
   `/catalog.pica` is mounted if it is there. Every failure here is a named
   status and none of them stops the boot ([BOOT](BOOT.md) §4).
7. miniBLE initializes, then eMMC/littlefs mounts storage and `/audio.index`;
   NemaGFX, WAMR, the validation sketch and the codec/I2S vtables initialize.
8. The RTIC runtime starts four hardware tasks: native mailbox hand-off (IRQ
   92), UI tick (SysTick, 30 Hz), library/USB housekeeping (STimer compare0,
   4 Hz) and USB completions (SOFTWARE3, IRQ 95).

Initialization failure routes an error banner to the console, emits the failure,
and enters the fail loop (`nsx_core_fail_loop()` on the live path) instead of
continuing with partially initialized state.

**Two decisions the consolidation fixed, and where the code stands on each**
(details and evidence: [CONSOLIDATION-2026-11-09](CONSOLIDATION-2026-11-09.md)):

- **Console: SEGGER RTT, not ITM.** RTT is the console and it is live:
  `debug_init()` (`src/debug.c`) registers `debug_stdio_callback` with
  `am_util_stdio_printf_init`, and `src/main.c:229` calls it before the first
  `printf`. `printf()` -> `am_util_stdio_vprintf` -> `SEGGER_RTT_Write(0, ...)`.
  This replaced `nsx_itm_printf_enable()` (SWO/TPIU/ITM), which registered
  `am_hal_itm_print` for the same callback slot; no source in `src/` calls it
  any more and the symbol is not in the image. `src/stdio_itm.c` survives as the
  `printf()` override, not as a transport: this link wraps newlib's `_write_r`
  with an inert stub, so the override is what reaches the formatter at all. Its
  name and its header comment are stale; the shim moves into `debug.c` when the
  file is retired (see [CONSOLIDATION-2026-11-09](CONSOLIDATION-2026-11-09.md)).
- **Runtime: one scheduled image.** leafOS owns the pixels; the RTIC hardware
  tasks own the machine. `creative_runtime` is now the live C bridge for the
  RTIC tasks (not a second scheduler); `app_runtime` was deleted 2026-11-17.
  `src/main.c` starts exactly one runtime — `creative_runtime_start()` after
  `ble_mini_host_init()`, `storage_boot()` and `assets_boot()`.

## Application sources

| File | Responsibility |
| --- | --- |
| `src/main.c` | Runtime initialization, diagnostic output, miniBLE/storage boot, and main loop |
| `rust/rtic/src/tasks.rs` | The four RTIC hardware tasks (native IRQ 92, SysTick, STimer compare0, USB IRQ 95) |
| `src/system_tasks.c` | Service init, STimer accessor, decode accessor, RTIC bridge start |
| `src/audio_board_bindings.c` | The single AIC3204 I²C and I2S0 DMA vtable owner |
| `src/audio_cmd_aot_smoke.c` | heliaAOT audio_cmd golden-data boot check |
| `src/wasm_engine.c` | Fixed-arena WAMR integration and rollback-safe hot reload |
| `src/display_service.c` | NemaGFX/software rendering and mirror seam |
| `src/native_mailbox.c` | Bounded ISR-to-task event transport |
| `src/audio_service.c` | AUDA1777, PDM, MP3, and USB backend contracts |
| `src/audio_player.c` | Player state machine and sample delivery |
| `src/bond_store.c` | Persistent bond journal in MRAM |
| `src/cdc_protocol.c` | Line-based USB CDC protocol: transport and playback surface (PING/INFO/STORAGE/STATUS/PLAY/PAUSE/STOP/NEXT/PREV/SEEK/VOLUME) plus the MIXTAPE-* layer. The KINCAT catalog commands (PUT/DEL/LIST/GET/TRACKS/COUNT/SCAN) were retired with the dialect in 052aaa5 |
| `src/usb_msc.c` | eMMC as USB mass-storage drive |
| `src/library_manager.c` | Fixed-size song metadata index |
| `src/cmsis_nn_smoke.c` | Small real CMSIS-NN operation used for device validation |
| `src/cmsis_nn_result.c` | Pure result comparison logic suitable for host testing |
| `src/storage_lfs.c` | littlefs on a block-device vtable: write-once `/catalog.pica`, append-only `/user.log`, no heap |
| `src/storage_emmc.c` | Binds that vtable to the board's eMMC through `nsx-emmc`, derives the geometry, and runs the boot-time mount of the catalog |
| `src/catalog_mount.c` | Bounded, windowed reader for a pica v3 pack (the read side of the catalog; v2 packs are refused by name) |
| `src/stdio_itm.c` | `printf()` override into Ambiq's formatter -> the registered console callback (records no transport itself; stale name, kept) |
| `src/debug.c` | Consolidated debug output: `printf()` → SEGGER RTT channel 0 |
| `src/segger_rtt.c` | Minimal SEGGER RTT control-block + buffer implementation |
| `src/creative_runtime.c` | SysTick wrapper and the C/RTIC bridge (principal UI frame and library periods) |
| `src/ble_mini_host.c` | The one shipping BLE host: host wiring, GATT, SMP, KDP mirror and bond store |

The separation keeps deterministic logic host-testable without mocking the
microcontroller. The storage pair is the worked example: `src/storage_emmc.c`
reaches the medium through four function pointers, so the whole boot sequence —
medium, filesystem, catalog — runs unchanged on the host against a stub
(`tests/host/test_storage_emmc.c`) and on the board against `nsx-emmc`.

## Memory and boot model

The firmware uses Ambiq's secondary-bootloader linker layout:

```text
0x00400000  +------------------------------+
            | Secondary bootloader         | preserved by this project
0x00410000  +------------------------------+
            | Application image            |
            |                              |
0x00522000  +------------------------------+
            | BLE OTA staging / metadata   |
0x00590000  +------------------------------+
            | dual-slot bond journal       |
0x00594000  +------------------------------+
            | CM4 BLE controller image     |
0x00600000  +------------------------------+ end of 2 MiB MRAM
```

The flash utility accepts payloads only inside `0x00410000..0x0052ffff`. It
validates the vector table before erasing, cleans stale application sectors,
verifies the programmed payload and erased tail, and never erases the
bootloader or BLE-controller regions. The linker enforces the same boundary.
The two 1 KiB bond slots below the controller use CRC-checked, commit-last
snapshots so one complete generation survives an interrupted application-side
update.

Memory budgets live in [`config/memory-budgets.json`](../config/memory-budgets.json).
`make size` checks linked regions and `make stack-usage` checks compiler-emitted
per-function static frame estimates. Neither replaces runtime stack watermarking
for production workloads.

## Dependency model

C/C++ dependencies are vendored directly under `vendor/` and committed to the
repository: the Ambiq SDK 5.2.0 HAL/BSP, the BLE host stack (Cordio today;
miniBLE migration per BLE_MIGRATION.md), and CMSIS
sources. There is no lockfile or module-sync step — a fresh checkout builds
once the pinned host tools are installed. The CMake build graph selects the
exact sources and flags via `CMakeLists.txt`.

Never make application changes inside `vendor/`. Add code to `src/`, `ports/`,
or update the vendored tree in a deliberate reviewed change.

## HAL versus wrappers

The Ambiq HAL is the authoritative low-level interface. A peripheral can
therefore be approached in three ways:

1. Use a project wrapper (`ports/`, e.g. the miniBLE host stack).
2. Call `am_hal_*` directly when the wrapper is absent or too restrictive.
3. Access device registers only for a documented hardware reason.

Do not let a wrapper/HAL and direct register code independently own the same
peripheral state, clock, interrupt, or power domain.

## Optional functionality

The vendored Ambiq SDK covers GPIO, interrupt dispatch, I²C, SPI, UART,
timers, power, performance measurement, USB, and PDM audio. The one image
unconditionally links the TinyUSB device stack, miniBLE, NemaGFX, WAMR, the
AIC3204/I2S vtables and littlefs playback. `AP510_ENABLE_USB_MSC` only decides
whether the LUN is exposed and `AP510_UI_SOURCE` only selects which UI source
draws; neither produces a second ELF. PDM capture and USB Audio remain staged
work (see [ROADMAP](ROADMAP.md)).

PSRAM exists but has no validated branchOS driver choice. The shipping BLE host
is miniBLE (HCI over RPMsg to the installed CM4 controller), compiled into the
same image as the rest of the runtime; `docs/BLE_MIGRATION.md` is historical,
superseded by the final state in `docs/RTIC_ADR.md`.
