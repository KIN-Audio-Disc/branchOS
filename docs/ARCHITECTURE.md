# Architecture

## Design goals

This template favors a short edit/build/flash loop, reproducible inputs, visible
memory use, and explicit hardware assumptions. It is not an operating system or
an all-inclusive BSP distribution.

## Software layers

```text
Application (`src/`)
  ├─ NSX runtime API (`nsx_core_*`, delay, logging selection)
  ├─ CMSIS-NN / heliaCORE operator library
  ├─ optional NSX modules (GPIO, I²C, SPI, FreeRTOS, USB, audio, ...)
  └─ raw Ambiq API when needed (`am_hal_*`, `am_bsp_*`)
       ├─ Ambiq board support package
       ├─ Ambiq Apollo510L hardware abstraction layer
       ├─ CMSIS-Core and device definitions
       └─ Apollo510L peripheral registers
```

The current executable links `nsx::board_apollo510dL_evb`,
`nsx::runtime_core`, and `nsx::cmsis_nn`. Static archives are demand-linked:
having the HAL available does not copy every HAL driver into flash.

## Startup sequence

1. The reset vector enters the NSX-provided Apollo510L GCC startup code.
2. Startup establishes memory sections and invokes `SystemInit()`.
3. C/C++ runtime initialization completes.
4. `main()` calls `nsx_core_init()` to initialize the board/runtime substrate.
5. The application selects ITM output and performs its CMSIS-NN smoke test.
6. The main loop prints a one-second heartbeat.

Initialization failure enables ITM, emits an error, and enters
`nsx_core_fail_loop()` instead of continuing with partially initialized state.

## Application sources

| File | Responsibility |
| --- | --- |
| `src/main.c` | Runtime initialization, diagnostic output, and main loop |
| `src/cmsis_nn_smoke.c` | Small real CMSIS-NN operation used for device validation |
| `src/cmsis_nn_result.c` | Pure result comparison logic suitable for host testing |
| `src/stdio_itm.c` | Routes standard `printf()` through Ambiq's existing formatter |

The separation keeps deterministic logic host-testable without mocking the
microcontroller.

## Memory and boot model

The firmware uses Ambiq's secondary-bootloader linker layout:

```text
0x00400000  +------------------------------+
            | Secondary bootloader         | preserved by this project
0x00410000  +------------------------------+
            | Application image            |
            |                              |
0x00530000  +------------------------------+
            | BLE OTA staging / metadata   |
0x005B7800  +------------------------------+
            | dual-slot bond journal       |
0x005B8000  +------------------------------+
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

[`nsx.yml`](../nsx.yml) states the desired board, toolchain, channel, profile,
and direct modules. [`nsx.lock`](../nsx.lock) records exact resolved commits and
content hashes. Normal setup and builds are frozen against the lock.

The generated `modules/` directory is reproducible and intentionally ignored.
Never make application changes inside it. Add code to `src/`, update the locked
dependency, or create a deliberately owned local module.

## HAL versus NSX wrappers

The Ambiq HAL is the authoritative low-level interface. NSX wrappers provide a
smaller, stable API and consistent integration where enabled. A peripheral can
therefore be approached in three ways:

1. Use an enabled NSX wrapper for portability and conventional setup.
2. Call `am_hal_*` directly when the wrapper is absent or too restrictive.
3. Access device registers only for a documented hardware reason.

Do not let a wrapper/HAL and direct register code independently own the same
peripheral state, clock, interrupt, or power domain.

## Optional functionality

Apollo510L-compatible NSX modules in the vendored SDK include FreeRTOS, GPIO,
interrupt dispatch, I²C, SPI, UART, timers, power, performance measurement,
USB, and PDM audio. They are not part of the current lock or executable.

PSRAM exists but has no validated AP510DL driver choice. Cordio and `nsx-ble`
do not support Apollo510L because its IPC radio transport is not wired in the
current implementation.
