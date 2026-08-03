# Changelog

This project follows Semantic Versioning and records user-visible changes here.

## Unreleased

### Added

- heliaAOT ahead-of-time model compilation: `models/audio_cmd_int8.tflite`
  (tiny int8 audio-feature classifier fixture) compiles to deterministic
  static C in `modules/audio_cmd_aot/` via `make model-aot` — no
  interpreter, no runtime model payload, static arenas only. The generated
  module links the vendored ns-cmsis-nn kernels (`nsx::cmsis_nn`) and runs
  its compiler-embedded golden-data test case at boot and in the sanitized
  host suite (`test_audio_cmd_aot`, incl. a two-run determinism check).
- `lock-check` quality gate: verifies `requirements-dev.txt` still matches
  a fresh pip-compile resolve of `requirements-dev.in`.

### Changed

- CMSIS-NN default groups now include `fullyconnected`, `softmax`, and
  `nnsupport` (heliaAOT model kernels) alongside `activation`.
- `update-python-lock` refreshes unpinned transitive dependencies
  (`--upgrade`); refreshed the lock (colorlog, filelock, python-discovery,
  virtualenv).
- Ruff lint/format scope now covers `models/`.
- Pre-commit hooks exclude the generated `modules/audio_cmd_aot/` from
  whitespace fixups so it stays byte-identical to heliaAOT output.

### Fixed

- Pre-commit gate: `lock-check` hook referenced a missing Makefile target;
  implemented the target so the hook passes.
- detect-secrets false positive on the BLE 128-bit service UUID base
  (marked with an allowlist pragma).

### Added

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
