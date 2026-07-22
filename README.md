# AP510D Lite fast development template

A compact GCC/CMake/Ninja environment for the Ambiq Apollo510D Lite EVB
(`apollo510dL_evb`, SoC `apollo510L`). It uses AmbiqAI's NeuralSPOT-X board and
SDK integration instead of trying to adapt the Apollo510-only 5.1.0 release.

The interface is deliberately small, similar in spirit to `ch32v003fun`: edit
`src/main.c`, then use a handful of predictable `make` commands. NSX supplies
the vendor startup, HAL, SBL linker script, dependency lock, J-Link recipe, and
SWO viewer integration underneath.

## Prerequisites (macOS)

- Arm GNU Toolchain (`arm-none-eabi-gcc`)
- CMake 3.24 or newer and Ninja
- SEGGER J-Link 9.62 (`JLinkExe` and `JLinkSWOViewerCLExe`)
- Ambiq Apollo DFP 1.5.4 installed in the Arm pack cache (the Keil setup does
  this and supplies `Apollo330P_510L.FLM`)
- Python/pipx and NeuralSPOT-X 0.7.8

The complete verified version set lives in `config/tool-versions.json`.
`make setup` checks those versions, including J-Link 9.62 and Apollo DFP
1.5.4, before configuring the project. Set `JLINK_ROOT` only when the SEGGER
executables are not already on `PATH`.

Install the NSX CLI once:

```sh
pipx install neuralspotx==0.7.8
```

Check everything and configure the project:

```sh
make setup
```

The Apollo510D Lite board profile is currently in NSX's `preview` channel. Its
SDK/module revisions are pinned in `nsx.lock` after configuration, so normal
builds remain repeatable.

## Fast loop

```sh
make            # incremental compile + link through Ninja
make flash      # build if needed, then program with J-Link
make view       # attach the SWO/ITM console
make run        # flash + attach console in one command
```

Use `Ctrl-C` to leave the viewer. With more than one J-Link attached:

```sh
make probes
make PROBE=123456789 run
```

Other useful targets are shown by `make help`. `make size` reports the linked
image, DTCM, stack, and heap use against checked-in budgets; `make clean`
preserves the Ninja configuration, while
`make distclean` removes the board build directory.

## Quality gate

Run the same checks expected by CI before committing:

```sh
make ci
```

This checks pinned host tools, formatting, static analysis, host C/Python
tests, the firmware build, and memory budgets. `make test` runs only the fast
host tests. Changes to board-facing behavior should also be checked with a
probe and EVB attached:

```sh
make PROBE=123456789 hil-test
```

That target flashes, performs readback verification, and waits for a passing
SWO heartbeat. It is deliberately excluded from hosted CI.

## Debugging and editor support

The normal `make` path produces the optimized image. Root-level CMake presets
also provide explicit developer builds and export `compile_commands.json`:

```sh
make build-debug
make build-release
cmake --list-presets
```

The Debug preset appends `-Og`, preserves frame pointers, and disables fast
math after the SDK defaults. For source debugging, use two terminals:

```sh
make gdbserver
make gdb
```

The first starts J-Link's GDB server; the second attaches
`arm-none-eabi-gdb` with the current ELF image. Editors can point clangd or
other tooling at `build/apollo510dL_evb/compile_commands.json` for the normal
build or `build/gcc-debug/compile_commands.json` for the Debug preset.

Expected console output starts with:

```text
[INFO] AP510D Lite development template
[INFO] heliaCORE/ns-cmsis-nn 7.26.0
[INFO] CMSIS-NN smoke test: PASS
[INFO] uptime=0 s, CMSIS-NN=PASS
```

Because `make run` attaches SWO after programming and verification, it normally
joins the already-running stream at an `uptime` line; reaching that loop means
the CMSIS-NN smoke test passed.

Application code can use normal formatted output after enabling ITM:

```c
nsx_itm_printf_enable();
printf("sensor=%ld state=%s\r\n", (long)value, state);
```

`src/stdio_itm.c` retargets standard `printf()` to Ambiq's existing formatter
and whichever NSX debug transport is enabled, avoiding a duplicate libc printf
implementation.

## CMSIS-NN / heliaCORE

`AmbiqAI/ns-cmsis-nn` is pinned as the `nsx-cmsis-nn` module and linked as
`nsx::cmsis_nn`. The starter calls `arm_clamp_s8()` on-device and validates its
result, so the dependency is part of the actual firmware rather than an unused
checkout.

There is one pinned upstream metadata mismatch: the 7.26.0 module manifest
lists generic board support and several Apollo SoCs, but omits the new
`apollo510L` SoC identifier. The Makefile therefore sets NSX's documented
`NSX_SKIP_COMPAT_CHECK=1` escape hatch for its commands. This bypasses only the
registry metadata gate; the firmware is still compiled and linked with the
actual Apollo510L Cortex-M55/MVE flags. Remove the override once the upstream
manifest adds `apollo510L`.

To minimize build latency, `CMakeLists.txt` initially compiles only the
`activation` operator group. When the application grows, change
`NSX_CMSIS_NN_GROUPS` to a semicolon-separated list such as:

```cmake
set(NSX_CMSIS_NN_GROUPS "activation;convolution;nnsupport" CACHE STRING "...")
```

Use `ALL` for the complete kernel library, then run `make configure` once.

## Boot and debug assumptions

The selected vendor linker script is the SBL layout: the application is linked
at MRAM address `0x00410000`, leaving the bootloader area intact. The EVB must
have a compatible Ambiq secondary bootloader installed.

Public J-Link 9.62 does not contain the `AP510L`/`AP510DLA-CBR` device entry,
and the full `AP510NFA-CBR` flash loader is not interchangeable with Lite.
`tools/ap510l_flash.py` therefore connects as `Cortex-M55`, verifies the Ambiq
vendor, Apollo330P/510L family, Lite device type, and 2 MB MRAM SKU, then
executes Ambiq's
CMSIS-pack Lite flash algorithm from DTCM, powers the BootROM memory domain as
required by the current Lite HAL, erases only the application sectors, and
starts the image from its flash vectors. Before any erase it also validates the
vector table and `0x00410000..0x005fffff` application bounds. It reads every
programmed byte back before execution. The workflow never erases the
`0x00400000` bootloader region.

`make view` uses ITM/SWO at the Lite TPIU clock of 48 MHz, not a UART. The sample
enables it with `nsx_itm_printf_enable()`.

## Project layout

- `src/main.c` — application entry point and CMSIS-NN smoke test
- `src/cmsis_nn_*.c` — device smoke operation and host-testable result logic
- `src/stdio_itm.c` — standard `printf()` retarget to the NSX debug transport
- `CMakeLists.txt` — the small application build definition
- `CMakePresets.json` — discoverable GCC Debug and Release configurations
- `Makefile` — short developer commands
- `tools/ap510l_flash.py` — Lite-specific J-Link/FLM program and run tool
- `tests/` — host-side C and Python safety tests
- `config/` — checked-in tool versions and memory budgets
- `.github/workflows/ci.yml` — hosted quality gate
- `requirements-dev.txt` — isolated host-side flash-tool dependencies
- `nsx.yml` / `nsx.lock` — board, toolchain, and pinned module graph
- `boards/apollo510dL_evb/` — vendored Lite EVB board definition
- `cmake/nsx/` — vendored NSX build glue
- `modules/` — module sources synchronized by NSX

Do not edit registry-managed module directories directly. Put application code
under `src/`, or add a local/vendored NSX module when it becomes reusable.
