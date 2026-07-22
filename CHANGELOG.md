# Changelog

This project follows Semantic Versioning and records user-visible changes here.

## Unreleased

### Added

- Host C and Python unit tests plus a hardware-in-the-loop SWO smoke target.
- CI checks for formatting, static analysis, clean firmware builds, tests, and
  memory budgets.
- Root CMake Debug and Release presets with compile-command export.
- J-Link GDB server workflow and verified host-tool version manifest.
- BSD-3-Clause project license and contribution guidance.

### Changed

- Corrected the C-runtime stack configuration from 4096 words to 1024 words
  (4 KiB).
- Flashing now verifies target identity, vector-table validity, partition
  bounds, supported DFP selection, and full readback before execution.
- Core initialization errors now stop with a diagnostic instead of being
  ignored.
