# Toolchain and reproducibility

## Version sources

[`config/tool-versions.json`](../config/tool-versions.json) pins or constrains
the host tools used by the project. `tools/check_versions.py` verifies those
expectations locally and in CI.

The dependency layers are intentionally separate:

| Layer | Source of truth | Update mechanism |
| --- | --- | --- |
| Host/compiler tools | `config/tool-versions.json` | Intentional manual update |
| Direct Python tools | `requirements-dev.in` | Edit, then `make update-python-lock` |
| Full Python resolution | `requirements-dev.txt` | Generated hashes; do not hand-edit |
| Vendored C/C++ sources | `vendor/` (committed) | Intentional reviewed update |
| C/C++ build graph | `CMakeLists.txt` | Normal reviewed source change |

## Build configurations

The default build is the `gcc-debug` preset, optimized for the fast firmware
loop. Root CMake presets additionally provide:

- `gcc-debug`: `-Og`, frame pointers, and predictable floating-point behavior.
- `gcc-release`: optimized production-style compilation.
- `make build-ble` is a compatibility alias for the ONE scheduled ELF; after
  the RTIC landing there is no second BLE image or separate Release tree.

List presets with `cmake --list-presets`; build them through
`make build-debug` and `make build-release`. Use `make build-ble` only where a
gate still names the old target — it produces no second image.

## Quality gate

`make ci` runs the checks expected for every change:

1. Host and developer-tool version validation.
2. C formatting and Python lint/format checks.
3. clang-tidy over firmware translation units.
4. Sanitized host C tests and Python unit tests.
5. Firmware compilation.
6. Linked memory-budget checks.
7. Static stack-frame checks.

Additional CI work verifies the one-image `build-ble` alias and image symbols,
produces coverage for the host-testable source, and uploads firmware outputs.
There is no second BLE ELF to size.

## Dependency updates

To change vendored C/C++ sources, update the committed `vendor/` tree in a
reviewed change — the sources are part of the repository, so no lockfile sync
is involved.

To change Python developer tooling:

```sh
$EDITOR requirements-dev.in
make update-python-lock
git diff -- requirements-dev.in requirements-dev.txt
make ci
```

Review lock changes like source changes: confirm versions, origins, hashes,
license implications, and generated build behavior.

## Dev container scope

The container is currently `linux/amd64`; its Dockerfile derives the Arm GNU
release/SHA from `config/tool-versions.json` and the Rust target from
`rust-toolchain.toml`, so those pins have one authority. The aarch64 pin is
kept but no CI runner exercises it and no arm64 devcontainer is built — an
explicit accepted gap recorded in `KIN-AGENTS/docs/DEV_ENV.md`. The container
supplies software build/test tooling but does not package proprietary SEGGER or
Ambiq DFP assets. Flash from a correctly configured host.

## Generated and local state

The following are intentionally excluded from Git:

- `build*/` — compiled objects, firmware, maps, test results, and reports
- `.venv/` — repository-local Python environment
- a local toolchains cache directory for downloaded compiler archives
- local editor, cache, log, coverage, and operating-system files

The vendored sources are committed, so a fresh checkout builds without any
dependency-download step beyond installing the pinned host tools.
