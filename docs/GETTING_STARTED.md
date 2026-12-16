# Getting started

This guide takes a clean machine from an empty checkout to a running Apollo510D
Lite firmware image. No prior CMake, J-Link, or embedded experience is assumed.

## 1. Understand the pieces

The tools have separate jobs:

- **Arm GNU Toolchain** compiles C into Cortex-M55 machine code.
- **CMake** describes which files and libraries form the firmware.
- **Ninja** performs the actual incremental build.
- **NeuralSPOT-X (NSX)** supplies the Apollo510L board, SDK, and module graph.
- **SEGGER J-Link** communicates with the physical board over SWD.
- **Ambiq DFP** supplies the Apollo510L-compatible flash algorithm.
- **SEGGER RTT** carries text logs from the target over the SWD link without
  consuming a UART (SWO/ITM is not functional on this board — see
  `docs/DEBUGGING.md`).
- **RTIC 2** is the fixed chief orchestrator in Rust: four hardware tasks, no
  selectable C/FreeRTOS scheduler. **miniBLE** is the sole BLE host; its
  transport is first-party.

Software-only work—formatting, host tests, static analysis, and compilation—does
not require the EVB, J-Link, or DFP.

## 2. Clone the repository

Because the repository is private, use a GitHub account that has access:

```sh
git clone git@github.com:two1zero3/branchOS.git
cd branchos
```

HTTPS cloning works as well if your Git credentials are configured.

## 3. Install the software environment

### Apple Silicon macOS

Install Homebrew, then run:

```sh
make bootstrap-macos
```

The bootstrap installs open-source prerequisites, the pinned Arm toolchain,
NeuralSPOT-X, hash-locked Python tools, and the locked NSX module graph.

### Dev container

Open the repository in VS Code or another compatible editor and choose
**Reopen in Container**. The container runs `make setup` after creation.
It is intended for builds and tests; hardware access remains host-side.

### Manual installation

Install:

- Python 3.10 or newer
- Git 2.30 or newer
- CMake 3.24 or newer
- Ninja 1.11 or newer
- Arm GNU Toolchain 15.2.Rel1

Then run:

```sh
make setup
```

Setup configures the Ninja build; all C/C++ dependencies are vendored under
`vendor/` and need no download step. It does not install the proprietary/signed
CM4 controller binary; see [Bluetooth LE](BLUETOOTH.md) for controller
validation and provisioning.

Use `make check-versions` to see any version mismatch. The source of truth is
[`config/tool-versions.json`](../config/tool-versions.json).

## 4. Build the firmware

```sh
make
```

The main outputs appear under `build/gcc-debug/`:

- `branchos` — ELF file containing code and debug information
- `branchos.bin` — raw bytes sent to flash
- `branchos.map` — link map showing why every object was included
- `compile_commands.json` — exact compiler invocations for clangd and analysis

Run `make size` to interpret the image against checked-in memory limits.

A software-only build proves compilation and host tests, not hardware
behaviour. BLE hardware-in-the-loop is a separate, owner-run check: with the
unchanged installed controller (`75fa468a…`), the corrected five-word A870
request reaches `stage=6 ready` and advertises as `KIN Media` — see
[Bluetooth LE](BLUETOOTH.md).

## 5. Install hardware-only tools

To program the board, install:

1. SEGGER J-Link 9.62.
2. Ambiq Apollo DFP 1.6.0, including `Apollo330P_510L.FLM`.
3. Arm GDB from the same Arm GNU Toolchain if interactive debugging is needed.

Validate everything with:

```sh
make setup-hardware
```

For nonstandard installations, set `JLINK_ROOT`, `JLINK_LIB`, or
`ARM_PACK_ROOT` as described in [Hardware and flashing](HARDWARE.md).

## 6. Connect and run

Connect the EVB's J-Link/SWD interface and list probes:

```sh
make probes
```

With one probe connected:

```sh
make run
```

With multiple probes:

```sh
make PROBE=123456789 run
```

`make run` builds, validates the target and image, programs and verifies the
entire application partition, starts the program, and attaches the RTT viewer
(`tools/rtt_log.py`). Press `Ctrl-C` to exit the viewer; the firmware continues
running.

## 7. Make the first change

Edit [`src/main.c`](../src/main.c), change one of the informational messages,
then run `make run` again. Ninja recompiles only affected files.

Before committing a real change, run:

```sh
make ci
```

Changes that affect hardware behavior should also run:

```sh
make PROBE=123456789 hil-test
```

## Next steps

- Read [Architecture](ARCHITECTURE.md) before adding a peripheral; RTIC 2 is
  the fixed scheduler foundation ([RTIC ADR](RTIC_ADR.md)) and FreeRTOS is
  retired.
- Read [Bluetooth LE](BLUETOOTH.md) for the solved BLE HIL and the first-party
  transport; the next roadmap stop is LE Audio ([Roadmap](ROADMAP.md)).
- Read [Debugging](DEBUGGING.md) for breakpoints and fault investigation.
- Use [Troubleshooting](TROUBLESHOOTING.md) when setup or probing fails.
