# Gates: what `make ci` proves, and what it does not

`make ci` runs, in order:

| Step | Proves | Does **not** prove |
|---|---|---|
| `check-versions` / `check-dev-tools` | the toolchain meets its pinned floor | that the pins are the right ones |
| `lock-check` | `nsx.lock` matches the manifest | that the modules build on this board (see `docs/BOOT.md` §"unproven") |
| `lint` (clang-format, ruff, ruff-format) | style | anything about behaviour |
| `test` → `make test-c`/`test-python` (cmake + Ninja into `build/host-tests`, then `ctest --test-dir build/host-tests`) | 64 CTest rows pass: 63 C executables (pack mount, littlefs, power-cut sweep at two geometries, codec register words, ring accounting, FFI/host suites) plus the `power_report` Python row; `make ci` then runs `test-rust` | that any of this runs on hardware — every HAL is a host fake |
| `build` | the ARM image links | that it runs |
| **`symbols`** | the claims about the image are true of the ELF (`config/image-symbols.json`) | that the symbols are *correct*, only that they are there |
| `size` | memory budgets hold | that the budgets are the right ones |
| `stack-usage` | no call chain exceeds its budget | runtime stack depth, which depends on interrupts |
| `static-analysis` (within `test`) | no source is in *no* target, and clang-tidy finds nothing | that optional paths are correct — they are not compiled |

## Why `symbols` exists

Twice, this repository passed its gates while the image contained none of the code
a claim referred to:

- `src/catalog_mount.c` was compiled into the host test target and **no firmware
  target**, so `test_catalog_mount` passed while `nm` found zero catalog symbols.
  Adding it to the target was still not enough: nothing called it, so
  `--gc-sections` dropped it and the count stayed zero.
- The AIC3204 over I2S0 work landed as a register table plus a ring state machine
  that **only host fakes implement**; `am_hal_i2s` never reached the image, and
  `am_hal_iom/ios/mspi/i2c/i2s` all appear zero times in the map.

Neither was a test failure. `make test` never links the image, and no gate asked
what the linker kept. `tools/check_symbols.py` asks, in both directions:

- `required` — a subsystem is not integrated until `nm` says so. Adding an entry
  is a reviewable line, unlike "the tests pass".
- `known_absent` — documented gaps. If one appears, the check **fails** until the
  entry is removed, so a gap cannot close silently and a document cannot keep
  describing it as missing.

A missing ELF is a failure, never a skip: a gate that passes when nothing was built
is worse than no gate.

## Why `static-analysis` requires a manifest

It used to require every `src/*.c` to appear in `compile_commands.json`, which is
false for sources behind a genuinely gated source selector — for example
`usb_msc.c` is compiled only when `AP510_ENABLE_USB_MSC` exposes the LUN, and
`ui_source_legacy.c` only when `AP510_UI_SOURCE=legacy` is selected. That made `make ci`
permanently red for a legitimate configuration, which is how a gate gets ignored.
miniBLE is no longer such a switch: it is shipped in the one scheduled image,
with no second BLE ELF.

The rule is now the one that would have caught the catalog bug: every `src/*.c` is
either in this build's compilation database or declared in
`config/optional-sources.json` **with the switch that compiles it**. A file in
neither is in no target at all. Entries marked ALWAYS in that manifest are
compiled into the one image even though static analysis reads `src/*.c`.

## What no gate here covers

Nothing in this repository has run on hardware. Specifically unproven: real eMMC
timings and endurance, the MCLK/BCLK bit phase, whether `am_hal_i2s` DMA meets the
2.67 ms half-buffer deadline, panel timing, and touch (which has no driver at all).
`docs/BOOT.md` and `docs/STORAGE.md` state their own unproven parts; this file does
not restate them as covered.
