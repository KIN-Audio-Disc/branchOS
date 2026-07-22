## Summary

<!-- Explain what changed and why. -->

## Validation

- [ ] `make ci`
- [ ] `make build-debug`
- [ ] `make build-release`
- [ ] `make PROBE=<serial> hil-test` (required for board-facing changes)
- [ ] Not applicable items are explained below

## Hardware context

<!-- Board revision, probe serial if useful, DFP/J-Link versions, or "not hardware-tested". -->

## Safety and compatibility

- [ ] Bootloader region below `0x00410000` remains preserved
- [ ] Memory and stack budgets pass
- [ ] Dependency or tool changes include reviewed lock/version updates
- [ ] User-visible behavior is recorded in `CHANGELOG.md`
