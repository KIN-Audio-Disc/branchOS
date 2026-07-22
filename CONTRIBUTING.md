# Contributing

Thank you for improving the template. Keep changes focused, reproducible, and
safe for someone who may be flashing an unfamiliar board for the first time.

## Before starting

- Read the [architecture](docs/ARCHITECTURE.md) and
  [toolchain](docs/TOOLCHAIN.md) guides for the area you plan to change.
- Search existing issues and pull requests.
- Never commit generated modules, build outputs, proprietary DFP content,
  credentials, or device-specific secrets.
- Open an issue first when a proposal changes the boot layout, supported target,
  dependency model, or flash safety policy.

## Development setup

Run `make setup` once, optionally install the repository hooks with
`make hooks`, then run `make ci` before submitting a change. Hardware is not
required for setup or the hosted gate; use `make setup-hardware` on a machine
that flashes the EVB. The verified host-tool versions are recorded in
`config/tool-versions.json`; intentional updates must change that file and be
called out in the changelog.

Registry-managed content under `modules/` must not be edited directly. Change
application code under `src/`, board integration under `boards/`, or create a
local NSX module. Normal synchronization and builds are frozen. Use
`make update-lock` for an intentional NSX dependency update and commit the
resulting `nsx.lock` change.

Direct Python developer dependencies live in `requirements-dev.in`. Change an
explicit version there, run `make update-python-lock`, and commit both files.
Never hand-edit the generated hashes in `requirements-dev.txt`.

## Change requirements

- Keep application C code formatted with `make format`.
- Add host tests for logic that can run without the board.
- Keep sanitized host tests and `make coverage` passing.
- Add or update a hardware smoke assertion for peripheral behavior.
- Preserve the bootloader region below `0x00410000`.
- Do not weaken target, image, or readback checks in the flash utility without
  documenting the hardware reason.
- Update the pinned FLM SHA-256 and its layout tests together when intentionally
  changing Apollo DFP versions; validate the change on hardware with
  `make hil-test`.
- Keep multi-probe workflows explicit with `PROBE=<serial>` and preserve the
  fail-halted behavior after a destructive flash error.
- Keep MRAM, DTCM, stack allocation, and static frame sizes within
  `config/memory-budgets.json`.
- Update the root README and task-specific guide when commands, capabilities,
  limitations, or setup assumptions change.

## Commit and pull-request workflow

Create a focused branch, use imperative commit subjects, and avoid mixing
generated dependency updates with unrelated firmware behavior. Before opening a
pull request:

```sh
make ci
make build-debug
make build-release
```

For board-facing changes, also run:

```sh
make PROBE=<serial> hil-test
```

The pull-request template records software and hardware validation. Explain any
unchecked item rather than marking a test complete when it was not run.

## Review and releases

Pull requests should describe the board revision tested, tool versions,
`make ci` result, and `make hil-test` result when hardware behavior changed. CI
also builds both CMake presets, generates coverage, and publishes the firmware
plus an SPDX SBOM. User-visible changes belong in `CHANGELOG.md` under
**Unreleased**. Releases use semantic version tags.
