# branchOS

[![Firmware CI](https://github.com/two1zero3/branchOS/actions/workflows/ci.yml/badge.svg)](https://github.com/two1zero3/branchOS/actions/workflows/ci.yml)
[![License: BSD-3-Clause](https://img.shields.io/badge/license-BSD--3--Clause-blue.svg)](LICENSE)
[![Target: Apollo510D Lite](https://img.shields.io/badge/target-Apollo510D%20Lite-6f42c1.svg)](docs/HARDWARE.md)
[![Toolchain: Arm GNU 15.2.1](https://img.shields.io/badge/toolchain-Arm%20GNU%2015.2.1-0091bd.svg)](config/tool-versions.json)

A reproducible creative sound-exploration and music-player starting point for
the **Ambiq Apollo510D Lite EVB**. One scheduled image runs four RTIC hardware
tasks on the Cortex-M55 — native mailbox hand-off (IRQ 92), leafOS UI tick
(SysTick, 30 Hz), library/USB housekeeping (STimer compare0, 4 Hz) and USB
completions (IRQ 95). It carries a full CMSIS-DSP library (FIR/biquad/FFT/MFCC,
MVE-accelerated) and CMSIS-NN, the shipping miniBLE peripheral (advertising,
encrypted GATT, bond journal) mirroring the display to clients over **KDP** (wire pinned from kin-engines at
`KDP_VERSION`, currently 8), a sandboxed WAMR engine with transactional hot reload,
the **NemaGFX** 240×240 panel renderer (the live path; Gyrfalcon is an opt-in
software-rasteriser rollback behind `AP510_RENDERER_GYRFALCON`, default OFF),
USB-C composite (MSC + CDC), littlefs audio playback through a bounded
decoder, a song metadata index, verified J-Link
flashing, tests, and memory checks.

**branchOS** is the core layer of the KIN stack: RTIC hardware tasks own the
machine, leafOS owns the pixels and the user experience. The legacy scheduler
is retired — it was unlinked at the RTIC cutover and its vendored source tree
has been removed. There is no fallback scheduler image.

**Panel color:** branchOS owns the panel sink, not color policy. NemaGFX is the
live RGB565 path (Gyrfalcon is opt-in); one gyrfalcon quantizer emits RGB565
from RGB888 with blue noise, and leafOS RGB222 bytes are not decoded here.
Authority: `site/docs/QUANTIZATION_AUTHORITY.md`.

The normal edit/build loop is intentionally simple:

```sh
$EDITOR sketches/starter/sketch.c
make WASI_SDK_PATH=/path/to/wasi-sdk sketch
make wasm-reload
```

> [!IMPORTANT]
> This repository targets the Apollo510D Lite board profile
> (`apollo510dL_evb`) and Apollo510L SoC definition. It is not a generic
> Apollo510 project. Bluetooth requires compatible signed CM4 controller
> firmware already installed on the chip; see [Bluetooth LE](docs/BLUETOOTH.md).
> BLE is part of the default build.

Start with [Creative music-player platform](docs/CREATIVE_PLATFORM.md) for the
working runtime, hot-reload workflow, and honest hardware integration status.

## Contents

- [Start here](#start-here) — verified setup and first build
- [What is included?](#what-is-included) — subsystem status table
- [Everyday commands](#everyday-commands) — build, test, flash, debug
- [What the starter firmware does](#what-the-starter-firmware-does) — boot path and console output
- [Repository map](#repository-map) — where the code lives
- [Documentation](#documentation) — task-focused guides
- [Important limitations](#important-limitations) — what is not proven
- [License and vendor components](#license-and-vendor-components)

## Start here

If this is your first embedded project, follow the
[step-by-step getting-started guide](docs/GETTING_STARTED.md). It explains the
tools, build output, flashing process, and expected console output.

Software-only setup and build (no board needed):

```sh
make setup && make
```

On Apple Silicon, `make bootstrap-macos` installs the software prerequisites
first; both paths are described in [Getting started](docs/GETTING_STARTED.md).

Hardware commands additionally require SEGGER J-Link 9.62 and Ambiq Apollo DFP
1.6.0:

```sh
make setup-hardware
make run
```

You can also use the checked-in dev container for software-only development.
J-Link USB access and the proprietary Ambiq DFP remain host-side concerns.

## What is included?

| Area | Included | Notes |
| --- | :---: | --- |
| Apollo510L startup and linker script | Yes | Uses the secondary-bootloader application layout |
| Ambiq HAL and board support package | Yes | Vendored Ambiq SDK 5.2.0; raw `am_hal_*` APIs |
| CMSIS-Core | Yes | Cortex-M55 / Armv8.1-M target support |
| CMSIS-NN / heliaCORE | Yes | Version 7.26.0; vendored under `vendor/ns-cmsis-nn/`, activation + FC/softmax/nnsupport groups by default |
| heliaAOT | Yes | `.tflite` -> deterministic static C at build time (`make model-aot`); `models/audio_cmd_int8.tflite` compiled to `modules/audio_cmd_aot/` (NSX module `nsx::audio_cmd_aot`), golden-data boot + host tests |
| CMSIS-DSP | Yes | v1.17.1; all 16 groups linked via `nsx::cmsis_dsp`, MVE-accelerated, boot smoke test |
| GCC, CMake, and Ninja workflow | Yes | Version-pinned and reproducible |
| J-Link flash, GDB, and RTT tools | Yes | Hardware-side proprietary tools must be installed separately |
| Host unit tests and coverage | Yes | Runs without the board |
| Formatting and static analysis | Yes | clang-format, clang-tidy, and Ruff |
| CI and quality gate | Yes | GitHub Actions workflow included |
| RTIC 2 hardware tasks | **Yes** | Four run-to-completion NVIC/exception tasks; no scheduler, no Rust-half allocator (see `docs/RTIC_PILOT_ADR.md`) |
| GPIO, I²C, SPI, UART, timers | HAL available | I²C/I2S vtables bound for the AIC3204 output; other higher-level wrappers are optional and not enabled |
| WAMR / renderer | **Yes** | Sandboxed UI sketch on the **live NemaGFX** panel path; Gyrfalcon software rasteriser is opt-in rollback (`AP510_RENDERER_GYRFALCON`, default OFF — [docs/GYRFALCON.md](docs/GYRFALCON.md) §8) |
| USB / MP3 / codec output | **DONE (one image)** | MP3 decode + bounded I2S0 output and codec vtable wiring are done (`docs/STATUS.md`); USB-C is MSC + CDC |
| PDM capture / AUDA1777 / DSP chain | CONTRACT / HISTORICAL / PENDING | No DMA capture; AUDA1777 is the retained EVB backend, not bound; FIR/limiter/mixer are not yet in the live chain (`docs/STATUS.md`) |
| PSRAM | Experimental | Driver choice is not validated for this EVB |
| Bluetooth LE (miniBLE host) | **Yes** | One scheduled image; advertising, GATT, SMP, bond journal, KDP uplink |
| miniBLE | Yes | Shipping host stack in that same image (historical migration notes: BLE_MIGRATION.md; final state: `docs/RTIC_PILOT_ADR.md`) |
| Zephyr | **No** | This is an AmbiqSuite/NeuralSPOT-X project, not a Zephyr application |

See [Architecture](docs/ARCHITECTURE.md) for the exact software layers and
[Toolchain](docs/TOOLCHAIN.md) for dependency ownership and versioning.

## Everyday commands

| Command | Purpose |
| --- | --- |
| `make setup` | Install local developer tools, sync locked modules, and configure |
| `make` | Incrementally compile and link the firmware |
| `make run` | Build, flash, verify, start, and attach the RTT console |
| `make sketch` | Compile `sketches/starter/sketch.c` with a WASM-capable Clang |
| `make wasm-reload` | Transactionally replace the running WASM sketch over J-Link |
| `make ui-preview` | Serve the live 240×240 framebuffer to a laptop/phone browser |
| `make flash` | Build and program without opening the console |
| `make ble-controller-check` | Validate the installed CM4 BLE controller through INFO1 |
| `make view` | Attach to the RTT log stream |
| `make arachnid` | ARACHNID debug framework: `make arachnid ARGS="regs"` (see [docs/ARACHNID.md](docs/ARACHNID.md)) |
| `make size` | Check image, DTCM, stack allocation, and heap budgets |
| `make stack-usage` | Check compiler-estimated static stack frames |
| `make test` | Run host-side C and Python tests |
| `make ci` | Run the complete local quality gate |
| `make build-debug` | Build an inspectable `-Og` Debug configuration |
| `make gdbserver` | Start the J-Link GDB server |
| `make gdb` | Attach Arm GDB to the current firmware |
| `make help` | Show all supported commands |

With more than one J-Link attached, always select the probe explicitly:

```sh
make probes
make PROBE=123456789 run
```

The same serial number is passed to flashing, RTT logging, and hardware tests.
The tools refuse to guess when multiple probes are connected.

## What the starter firmware does

[`src/main.c`](src/main.c) initializes the Ambiq runtime, routes debug output
to SEGGER RTT (channel 0, read directly by the J-Link — SWO/ITM is not
functional on this board), performs and validates a real CMSIS-NN
`arm_clamp_s8()` operation, initializes the shipping miniBLE host and the
eMMC/littlefs stores, then installs the RTIC hardware-task bridge for WAMR,
the NemaGFX UI service (Gyrfalcon is available behind
`AP510_RENDERER_GYRFALCON`), USB (MSC + CDC), audio playback and KDP:

```text
[INFO] Apollo510D Lite creative firmware platform
[INFO] heliaCORE/ns-cmsis-nn 7.26.0
[INFO] CMSIS-NN smoke test: PASS
[INFO] BLE up; KDP mirror advertising
[INFO] creative runtime starting
```

The current call path is deliberately thin:

```text
WASM sketch
    -> bounded player API
    -> native hardware-task services (IRQ 92 / SysTick / STimer / USB IRQ 95)
    -> NemaGFX (opt-in Gyrfalcon) / I2S codec vtable / metadata index
    -> Apollo510L HAL and DMA/IRQ layer
```

The full static HAL archive is available to the linker, but only referenced
objects enter the final image. Application code may call documented Ambiq
`am_hal_*` APIs directly. Direct register access is also technically possible
through the device headers, but should be reserved for cases where HAL behavior
is understood and deliberately bypassed.

## Repository map

```text
.
├── sketches/                    Hot-reloadable creative code
├── src/                         Native runtime and hardware-safe services
├── platform/wasm/               WASM API and Apollo510 WAMR port
├── third_party/                 ThinkSi, TinyUSB, and pinned WAMR source
├── tests/                       Host-side C and Python tests
├── tools/                       Flashing, debug, sync CLI, and quality utilities
│                                (ARACHNID debug framework — see docs/ARACHNID.md)
├── desktop/                     Raylib companion app (KIN Sync; Devices/Library/Catalog)
├── ports/miniBLE/               Shipping miniBLE host (HCI, GATT, SMP, LE audio)
├── vendor/                      Vendored Ambiq SDK and CMSIS-DSP/NN sources (legacy scheduler archive kept as reference only)
├── cmake/nsx/                   Vendored NSX build glue
├── config/                      Tool versions and memory budgets
├── ghidra/                      BLE controller reverse-engineering project
├── docs/                        Task-focused technical documentation
├── .devcontainer/               Reproducible software-only Linux environment
├── .github/                     CI and GitHub contribution templates
├── CMakeLists.txt               Firmware target and linked libraries
├── CMakePresets.json            Explicit Debug and Release configurations
└── Makefile                     Human-facing command interface
```

Build directories, the Python virtual environment, and downloaded toolchains
are ignored. Vendored sources under `vendor/` are committed; do not edit them
directly — change application code under `src/` or `ports/` instead.

## Documentation

- [Getting started](docs/GETTING_STARTED.md) — installation through first flash
- [Creative platform](docs/CREATIVE_PLATFORM.md) — runtime, sketch loop, and integration status
- [Architecture](docs/ARCHITECTURE.md) — layers, startup, memory, and dependencies
- [Status](docs/STATUS.md) — what is DONE, pending, and historical
- [Roadmap](docs/ROADMAP.md) — where the work goes next
- [Gates](docs/GATES.md) — what `make ci` proves and what it does not
- [RTIC pilot ADR](docs/RTIC_PILOT_ADR.md) — the authoritative one-image runtime decision
- [Toolchain](docs/TOOLCHAIN.md) — exact tools, lockfiles, updates, and CI
- [Hardware and flashing](docs/HARDWARE.md) — board assumptions and flash safety
- [Bluetooth LE](docs/BLUETOOTH.md) — stack, controller provisioning, GATT, and validation
- [Debugging](docs/DEBUGGING.md) — RTT, GDB, editor setup, and fault investigation
- [Troubleshooting](docs/TROUBLESHOOTING.md) — common setup, build, and probe failures
- [Support](SUPPORT.md) — what to include when asking for help
- [Contributing](CONTRIBUTING.md) — development and review requirements
- [Changelog](CHANGELOG.md) — user-visible changes
- [Security policy](SECURITY.md) — private vulnerability reporting

## Important limitations

- The board must already contain a compatible Ambiq secondary bootloader.
- The application links at `0x00410000`; `0x00400000..0x0040ffff` is preserved
  for the bootloader.
- The application partition ends at `0x00522000`; above it the MRAM is
  reserved for the BLE OTA descriptor (`0x00520000`), OTA staging, a dual-slot
  persistent bond journal, and the installed CM4 controller
  (`0x00594000..0x005fffff`).
- `make flash` is intentionally pinned to the Apollo DFP 1.6.0
  `Apollo330P_510L.FLM` algorithm and verifies its SHA-256 and layout.
- The signed Ambiq CM4 BLE controller binary is not redistributable through the
  public neuralSPOT repositories and must be obtained from Ambiq separately.

## License and vendor components

Original repository code is licensed under the [BSD 3-Clause License](LICENSE).
Generated or vendored dependencies retain their own licenses. SEGGER J-Link,
the Ambiq Apollo DFP, and some Ambiq SDK artifacts are distributed under their
respective vendor terms and are not supplied by this repository.

Apollo and Ambiq are trademarks of Ambiq Micro, Inc. This community template is
not an official Ambiq product and is not endorsed by Ambiq.
