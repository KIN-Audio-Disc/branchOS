## Unreleased

### Added

- **Browser sketch host (`platform/web/`).** Runs a wasm sketch against the same
  `player` ABI the device implements under WAMR, so one sketch runs in a browser
  and on the device without a port. `raster.js` is a pure RGB565 240x240
  framebuffer whose `clear`/`fill_rect`/`circle` match the device's truncation
  and integer scanline rules (no anti-aliasing, and no auto-clear — the sketch
  owns its frame); `ring.js` is the Touch Ring electrode geometry, sized from
  the measured ratios (the display is 0.596 of the ring's outer diameter, the
  hole 0.627); `input.js` is the ring-input state machine; plus `host.js`,
  `serve.mjs` and `index.html`. Zero dependencies, no build step, and the server
  binds loopback only.
- **Ring input in the sketch ABI.** Optional exports a sketch may implement:
  `on_rotate(int32 steps)` (signed, 96 steps per turn, pre-unwrapped so a handler
  never sees the 0/360 seam), `on_tap()`, `on_hold()`. Delivered as exports
  rather than imports on purpose — a new import would break every sketch on the
  device until the firmware registered it. `on_swipe(dx, dy)` is reserved and
  deliberately not synthesised. `PLAYER_EXPORT` added to help declare them.
- `player_circle` declared in `platform/wasm/player_api.h`. The engine already
  registered it, but the header a sketch includes never exposed it.
- `sketches/blank/` — the blank sketch project: `setup` and `draw` that paint
  nothing.
- `web-preview` and `web-test` Make targets, plus a generic
  `sketches/%/sketch.wasm` rule, so the browser loop needs no J-Link and no ELF.

- Host C and Python unit tests plus a hardware-in-the-loop SWO smoke target.
- CI checks for formatting, static analysis, clean firmware builds, tests, and
  memory budgets.
- Root CMake Debug and Release presets with compile-command export.
- J-Link GDB server workflow and verified host-tool version manifest.
- BSD-3-Clause project license and contribution guidance.
- Apple Silicon bootstrap, software-only dev container, and checked-in editor
  tasks/debug configuration.
- Hash-locked developer tools, Ruff, clang-tidy, pre-commit hooks, sanitized
  CTest tests, coverage reporting, static stack-frame checks, and SPDX SBOMs.
- Tests for developer-tool discovery, memory parsing, stack records, versions,
  and SWO heartbeat recognition.
- Task-focused getting-started, architecture, toolchain, hardware, debugging,
  troubleshooting, support, and security documentation.
- GitHub issue forms, pull-request checklist, repository attributes, and a
  capability/limitations matrix for new users.
- Complete no-RTOS Bluetooth LE peripheral integration: Cordio host and SMP,
  cooperative WSF scheduler/timers, OpenAMP/RPMsg Apollo510L transport, custom
  GATT service, notifications, encrypted commands, LE Secure Connections, and
  persistent bonding with PUF-seeded identity keys and atomic dual-slot MRAM
  snapshots.
- Reproducible pinned BLE dependency synchronization and an explicit signed
  CM4 controller validation/provisioning tool with host-side tests and bond
  journal preservation across overlapping staging-sector erases.
- Sanitized host tests for the cooperative WSF scheduler/timers and a pinned,
  cross-platform BLE GATT hardware test covering discovery, pairing,
  notifications, and encrypted command read/write.

### Changed

- **`ghidra/` is no longer tracked.** The Ghidra project database is analysis
  state, not source, and it had been producing modified/deleted noise in every
  `git status` for months. Removed from the index with `--cached` (the files
  remain on disk) and added to `.gitignore`. History still holds the earlier
  versions.
- Removed 449 stale conflict-copy duplicates (`name 2.ext` and friends) that had
  accumulated across `third_party/`, `src/`, `ghidra/`, `docs/`, `tools/`,
  `cmake/` and `tests/`. Only files with a canonical sibling were removed, and
  only when byte-identical to it or provably older and a subset of it; anything
  newer than its sibling was kept and reported. Nothing tracked was touched.

- Corrected the C-runtime stack configuration from 4096 words to 1024 words
  (4 KiB).
- Flashing now verifies target identity, vector-table validity, partition
  bounds, supported DFP selection, and full readback before execution.
- Flashing now pins the Lite FLM by SHA-256 and validated layout, refuses
  ambiguous probe selection, cleans stale application sectors, verifies the
  complete application partition, and leaves failed partial images halted.
- Probe selection now carries through flashing, SWO viewing, and hardware
  smoke tests.
- Core initialization errors now stop with a diagnostic instead of being
  ignored.
- Software setup no longer requires hardware tooling. A separate hardware
  doctor validates Commander, SWO, the cross-debugger, GDB server, and DFP.
- NSX synchronization/configuration/builds are frozen by default; dependency
  updates require the explicit `make update-lock` workflow.
- CI pins third-party actions and the Arm archive checksum, rejects lock drift,
  builds Debug and Release presets, and publishes coverage and an SBOM.
- Reorganized the root README as a concise project front door with detailed
  workflows moved into focused guides.
- Application linking and flashing now stop at `0x00530000`, protecting BLE
  OTA staging, controller metadata, and the installed controller image.

### Fixed

- NeuralSPOT-X version validation now handles pipx-generated shebangs that pass
  interpreter flags, including the Ubuntu CI installation layout.
