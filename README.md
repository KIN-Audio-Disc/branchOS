# Apollo510D Lite firmware template

[![Firmware CI](https://github.com/two1zero3/ap510dl-template/actions/workflows/ci.yml/badge.svg)](https://github.com/two1zero3/ap510dl-template/actions/workflows/ci.yml)
[![License: BSD-3-Clause](https://img.shields.io/badge/license-BSD--3--Clause-blue.svg)](LICENSE)
[![Target: Apollo510D Lite](https://img.shields.io/badge/target-Apollo510D%20Lite-6f42c1.svg)](docs/HARDWARE.md)
[![Toolchain: Arm GNU 15.2](https://img.shields.io/badge/toolchain-Arm%20GNU%2015.2-0091bd.svg)](config/tool-versions.json)

A reproducible creative-coding and music-player starting point for the
**Ambiq Apollo510D Lite EVB**. The default image runs FreeRTOS, a sandboxed WAMR
engine with transactional hot reload, NemaGFX at 240×240, a browser-based
no-screen preview, native IRQ/DMA mailboxes, a song metadata index, CMSIS-NN,
verified J-Link flashing, tests, and memory checks.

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
> BLE is preserved but excluded from the default build.

Start with [Creative music-player platform](docs/CREATIVE_PLATFORM.md) for the
working runtime, hot-reload workflow, and honest hardware integration status.

## Start here

If this is your first embedded project, follow the
[step-by-step getting-started guide](docs/GETTING_STARTED.md). It explains the
tools, build output, flashing process, and expected console output.

Experienced users on Apple Silicon can bootstrap the software environment with:

```sh
make bootstrap-macos
make
```

Hardware commands additionally require SEGGER J-Link 9.62 and Ambiq Apollo DFP
1.5.4:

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
| Ambiq HAL and board support package | Yes | Available through NSX and raw `am_hal_*` APIs |
| CMSIS-Core | Yes | Cortex-M55 / Armv8.1-M target support |
| CMSIS-NN / heliaCORE | Yes | Version 7.26.0; starter builds the activation group |
| GCC, CMake, and Ninja workflow | Yes | Version-pinned and reproducible |
| J-Link flash, GDB, and SWO tools | Yes | Hardware-side proprietary tools must be installed separately |
| Host unit tests and coverage | Yes | Runs without the board |
| Formatting and static analysis | Yes | clang-format, clang-tidy, and Ruff |
| CI and SPDX SBOM generation | Yes | GitHub Actions workflow included |
| FreeRTOS | **Yes** | Preemptive Cortex-M55 scheduler; application-owned heap/tasks |
| GPIO, I²C, SPI, UART, timers | HAL available | Higher-level NSX wrappers are optional and not enabled |
| WAMR / NemaGFX | **Yes** | Sandboxed UI sketch and Apollo510 GPU backend |
| USB / PDM / AUDA1777 / MP3 | Contracts/vendor source | Hardware backends remain to be implemented and validated |
| PSRAM | Experimental | Driver choice is not validated for this EVB |
| Cordio / Bluetooth LE | Preserved, off by default | Enable explicitly after restoring vendor radio dependencies |
| Zephyr | **No** | This is an AmbiqSuite/NeuralSPOT-X project, not a Zephyr application |

See [Architecture](docs/ARCHITECTURE.md) for the exact software layers and
[Toolchain](docs/TOOLCHAIN.md) for dependency ownership and versioning.

## Everyday commands

| Command | Purpose |
| --- | --- |
| `make setup` | Install local developer tools, sync locked modules, and configure |
| `make` | Incrementally compile and link the firmware |
| `make run` | Build, flash, verify, start, and attach the SWO console |
| `make sketch` | Compile `sketches/starter/sketch.c` with a WASM-capable Clang |
| `make wasm-reload` | Transactionally replace the running WASM sketch over J-Link |
| `make ui-preview` | Serve the live 240×240 framebuffer to a laptop/phone browser |
| `make flash` | Build and program without opening the console |
| `make ble-controller-check` | Validate the installed CM4 BLE controller through INFO1 |
| `make view` | Attach to the ITM/SWO log stream |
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

The same serial number is passed to flashing, SWO viewing, and hardware tests.
The tools refuse to guess when multiple probes are connected.

## What the starter firmware does

[`src/main.c`](src/main.c) initializes the NSX/Ambiq runtime, enables ITM
logging, performs and validates a real CMSIS-NN `arm_clamp_s8()` operation,
then starts FreeRTOS, WAMR, and the NemaGFX UI service:

```text
[INFO] Apollo510D Lite creative firmware platform
[INFO] heliaCORE/ns-cmsis-nn 7.26.0
[INFO] CMSIS-NN smoke test: PASS
[INFO] BLE excluded from this build (preserved behind AP510_ENABLE_BLE)
[INFO] graphics: NemaGFX, 240x240 @ 30 Hz
[INFO] WASM hot reload ready (two 128 KiB module slots)
[INFO] creative runtime starting
```

The current call path is deliberately thin:

```text
WASM sketch
    -> bounded player API
    -> native FreeRTOS services
    -> NemaGFX / audio backends / metadata index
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
├── tools/                       Flashing and repository-quality utilities
├── ports/cordio/                Bare-metal WSF scheduler, timer, and shims
├── patches/ble/                 Auditable Apollo510L no-RTOS transport changes
├── boards/apollo510dL_evb/      Vendored NSX board integration
├── cmake/nsx/                   Vendored NSX build glue
├── config/                      Tool versions and memory budgets
├── docs/                        Task-focused technical documentation
├── .devcontainer/               Reproducible software-only Linux environment
├── .github/                     CI and GitHub contribution templates
├── CMakeLists.txt               Firmware target and linked libraries
├── CMakePresets.json            Explicit Debug and Release configurations
├── Makefile                     Human-facing command interface
├── nsx.yml                      Requested NSX project configuration
└── nsx.lock                     Exact resolved module graph
```

Generated dependencies under `modules/`, build directories, the Python virtual
environment, downloaded toolchains, and local vendor documentation are ignored.
Do not edit registry-managed module directories directly; change application
code under `src/` or create a local NSX module for reusable functionality.

## Documentation

- [Getting started](docs/GETTING_STARTED.md) — installation through first flash
- [Creative platform](docs/CREATIVE_PLATFORM.md) — runtime, sketch loop, and integration status
- [Architecture](docs/ARCHITECTURE.md) — layers, startup, memory, and dependencies
- [Toolchain](docs/TOOLCHAIN.md) — exact tools, lockfiles, updates, and CI
- [Hardware and flashing](docs/HARDWARE.md) — board assumptions and flash safety
- [Bluetooth LE](docs/BLUETOOTH.md) — stack, controller provisioning, GATT, and validation
- [Debugging](docs/DEBUGGING.md) — SWO, GDB, editor setup, and fault investigation
- [Troubleshooting](docs/TROUBLESHOOTING.md) — common setup, build, and probe failures
- [Support](SUPPORT.md) — what to include when asking for help
- [Contributing](CONTRIBUTING.md) — development and review requirements
- [Changelog](CHANGELOG.md) — user-visible changes
- [Security policy](SECURITY.md) — private vulnerability reporting

## Important limitations

- The board must already contain a compatible Ambiq secondary bootloader.
- The application links at `0x00410000`; `0x00400000..0x0040ffff` is preserved
  for the bootloader.
- The application ends before `0x00530000`; the upper MRAM is reserved for BLE
  OTA staging, metadata, a dual-slot persistent bond journal, and controller
  firmware.
- `make flash` is intentionally pinned to the Apollo DFP 1.5.4
  `Apollo330P_510L.FLM` algorithm and verifies its SHA-256 and layout.
- The Apollo510D Lite NSX profile is on the `preview` channel even though the
  underlying Apollo510L HAL/BSP artifacts are staged.
- The signed Ambiq CM4 BLE controller binary is not redistributable through the
  public neuralSPOT repositories and must be obtained from Ambiq separately.

## License and vendor components

Original repository code is licensed under the [BSD 3-Clause License](LICENSE).
Generated or vendored dependencies retain their own licenses. SEGGER J-Link,
the Ambiq Apollo DFP, and some Ambiq SDK artifacts are distributed under their
respective vendor terms and are not supplied by this repository.

Apollo and Ambiq are trademarks of Ambiq Micro, Inc. This community template is
not an official Ambiq product and is not endorsed by Ambiq.
