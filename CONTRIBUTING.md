# Contributing

## Development setup

Run `make setup` once, then `make ci` before submitting a change. The verified
host-tool versions are recorded in `config/tool-versions.json`; intentional
updates must change that file and be called out in the changelog.

Registry-managed content under `modules/` must not be edited directly. Change
application code under `src/`, board integration under `boards/`, or create a
local NSX module. Update dependencies through NSX and commit the resulting
`nsx.lock` change.

## Change requirements

- Keep application C code formatted with `make format`.
- Add host tests for logic that can run without the board.
- Add or update a hardware smoke assertion for peripheral behavior.
- Preserve the bootloader region below `0x00410000`.
- Do not weaken target, image, or readback checks in the flash utility without
  documenting the hardware reason.
- Keep MRAM, DTCM, and stack use within `config/memory-budgets.json`.

## Review and releases

Use small commits with imperative subjects. Pull requests should describe the
board revision tested, tool versions, `make ci` result, and `make hil-test`
result when hardware behavior changed. User-visible changes belong in
`CHANGELOG.md` under **Unreleased**. Releases use semantic version tags.
