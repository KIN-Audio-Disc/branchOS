# Architecture

## System map (canonical inventory)

The product is eight systems, each with one owner agent in `.pi/agents/` and
(since the 2026-08-16 audit) one definition of its constants:

| # | System | Role | Code home | Single source / pins | Owner agent |
|---|--------|------|-----------|----------------------|-------------|
| 1 | **Arachnid** | host debug + HIL verification kit | `tools/arachnid.py`, `ble_*`, `rtt_*`, `hil_test` | `tools/hil_markers.py` + `src/hil_markers.h` | verification-hil |
| 2 | **WASM** | hot-reload UI front-end (WAMR) | `src/wasm_engine.c`, `platform/wasm/player_api.h` | descriptor ABI pinned by `tests/test_wasm_abi.c` | wasm-playground |
| 3 | **Gyrfalcon** | GFX rasterizer (KDP's render half) | `src/gyrfalcon_*.{c,h}` | golden PPM corpus in `tests/fixtures/kdp_v2/golden/` | kdp-device-media |
| 4 | **FreeRTOS** | scheduler + task mgmt | app tasks in `src/app_runtime.c` | `vendor/freertos` v10.5.1 | app-runtime |
| 5 | **MiniBLE** | BLE HCI host (the shipping one) | `ports/miniBLE/` | `docs/BLE_MIGRATION.md` parity table | ble-migration |
| 6 | **KDP** | BLE draw commands (wire format) | `src/kdp_*`, `tools/kdp_*`, `ios/KDPKit` | `tools/kdp_table.py` + generator (single-sourced) | kdp-clients |
| 7 | **CMSIS-NN / HELIAcore** | edge inference + AOT compile | `src/cmsis_nn_result.[ch]`, `modules/audio_cmd_aot` | *kernels not vendored yet* (spec C4); helia-aot pinned tool | audio-service |
| 8 | **CMSIS-DSP** | audio DSP on M55/Helium | `src/audio_dsp.c`, `aic3204_dsp.c` | `modules/ns-cmsis-dsp` (vendored) | audio-service |

Seams still open: CMSIS-NN kernel vendoring (planned under the ASR spec's C4
constraint) and the keep-vs-move decision for the classic (BR/EDR) exploration
components under `ports/miniBLE/` (roadmap non-goal). Everything else is
single-sourced per `docs/AUDIT_ARCH-2026-08-16.md`.

## Design goals

This template favors a short edit/build/hot-reload loop, reproducible inputs,
visible memory use, and explicit hardware assumptions. FreeRTOS supplies the
kernel; the project-specific creative runtime owns task topology, native/WASM
isolation, and service contracts.

## Software layers

```text
WASM sketch (`sketches/`)
  └─ bounded player drawing/control API
Application runtime (`src/`)
  ├─ FreeRTOS tasks and native IRQ/DMA mailbox
  ├─ WAMR fast interpreter and transactional module swap
  ├─ NemaGFX 240x240 RGB565 renderer
  ├─ audio and library service boundaries
  ├─ storage: eMMC via `nsx-emmc` → littlefs → pica catalog (docs/BOOT.md)
  ├─ NSX runtime API (`nsx_core_*`, delay, logging selection)
  ├─ miniBLE BLE host (GATT, SMP, KDP mirror) on a FreeRTOS task
  ├─ USB composite (MSC + CDC) via TinyUSB
  ├─ CMSIS-NN / heliaCORE operator library
  └─ heliaAOT model module (audio_cmd_aot: static C compiled from a .tflite,
       links the same ns-cmsis-nn kernels, no interpreter)
  └─ raw Ambiq API when needed (`am_hal_*`, `am_bsp_*`)
       ├─ Ambiq board support package (vendored)
       ├─ Ambiq Apollo510L hardware abstraction layer
       ├─ CMSIS-Core and device definitions
       └─ Apollo510L peripheral registers
```

The current executable additionally links the BLE host stack (`ap510_ble_stack`;
Cordio today, miniBLE is the target runtime host — see BLE_MIGRATION.md),
WAMR, the Apollo510 NemaGFX port, TinyUSB, and CMSIS-NN. Static archives are
demand-linked.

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
7. NemaGFX, WAMR, the built-in validation sketch, and native services initialize.
8. FreeRTOS starts native, UI, and library tasks.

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
- **Runtime: `leafos` is the core.** Both `creative_runtime` (live here) and
  `app_runtime` (the KIN-v2 line's) are superseded in principle and stay in the
  tree until a leafOS port boots on the device. `src/main.c` starts exactly one
  of them — `creative_runtime_start()` after `storage_boot()`/`assets_boot()` —
  and `app_runtime_start()` is not called and not in the firmware target.

## Application sources

| File | Responsibility |
| --- | --- |
| `src/main.c` | Runtime initialization, diagnostic output, and main loop |
| `src/audio_cmd_aot_smoke.c` | heliaAOT audio_cmd golden-data boot check |
| `src/app_runtime.c` | FreeRTOS task ownership and service startup |
| `src/wasm_engine.c` | Fixed-arena WAMR integration and rollback-safe hot reload |
| `src/display_service.c` | NemaGFX/software rendering and mirror seam |
| `src/native_mailbox.c` | Bounded ISR-to-task event transport |
| `src/audio_service.c` | AUDA1777, PDM, MP3, and USB backend contracts |
| `src/audio_player.c` | Player state machine and sample delivery |
| `src/ble_peripheral.c` | BLE host wiring, GATT, KDP mirror |
| `src/bond_store.c` | Persistent bond journal in MRAM |
| `src/cdc_protocol.c` | Line-based USB CDC protocol (PUT/DEL/LIST/...) |
| `src/usb_msc.c` | eMMC as USB mass-storage drive |
| `src/library_manager.c` | Fixed-size song metadata index |
| `src/cmsis_nn_smoke.c` | Small real CMSIS-NN operation used for device validation |
| `src/cmsis_nn_result.c` | Pure result comparison logic suitable for host testing |
| `src/storage_lfs.c` | littlefs on a block-device vtable: write-once `/catalog.pica`, append-only `/user.log`, no heap |
| `src/storage_emmc.c` | Binds that vtable to the board's eMMC through `nsx-emmc`, derives the geometry, and runs the boot-time mount of the catalog |
| `src/catalog_mount.c` | Bounded, windowed reader for a pica v2 pack (the read side of the catalog) |
| `src/stdio_itm.c` | `printf()` override into Ambiq's formatter -> the registered console callback (records no transport itself; stale name, kept) |
| `src/debug.c` | Consolidated debug output: `printf()` → SEGGER RTT channel 0 |
| `src/segger_rtt.c` | Minimal SEGGER RTT control-block + buffer implementation |
| `src/creative_runtime.c` | The live application runtime (superseded by leafOS in principle; kept until a port boots) |
| `src/app_runtime.c` | The KIN-v2 line's application runtime, consolidated in and NOT started (superseded; kept) |
| `src/ble_peripheral.c` | The Cordio BLE host wiring (SUPERSEDED by `src/ble_mini_host.c`; kept) |
| `src/ble_mini_host.c` | miniBLE host: the decided TRANSPORT slot (GATT, SMP, KDP mirror) |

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
timers, power, performance measurement, USB, and PDM audio. FreeRTOS is part
of the default build; USB (MSC + CDC), BLE, NemaGFX, and WAMR are all
enabled feature toggles. The audio/USB backend implementations remain staged
work in places (see [ROADMAP](ROADMAP.md)).

PSRAM exists but has no validated AP510DL driver choice. The BLE host stack
(Cordio today) is wired and active (HCI over RPMsg to the installed CM4
controller); the standalone `ports/miniBLE` host stack is the target runtime
host — host-tested, migration in progress (see BLE_MIGRATION.md), not yet part
of the firmware image.
