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
- The BLE variant (`make build-ble`) is a separate Release tree that enables
  the reduced 1.07 MiB application partition (reserving MRAM for the CM4
  controller).

List presets with `cmake --list-presets`; build them through
`make build-debug`, `make build-release`, and `make build-ble`.

## Quality gate

`make ci` runs the checks expected for every change:

1. Host and developer-tool version validation.
2. C formatting and Python lint/format checks.
3. clang-tidy over firmware translation units.
4. Sanitized host C tests and Python unit tests.
5. Firmware compilation.
6. Linked memory-budget checks.
7. Static stack-frame checks.

Additional CI work builds both presets and the BLE variant, produces coverage
for the host-testable source, and uploads firmware outputs.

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

The container is `linux/amd64` because the pinned Arm GNU archive used there is
x86-64. It supplies software build/test tooling but does not package proprietary
SEGGER or Ambiq DFP assets. Flash from a correctly configured host.

## Generated and local state

The following are intentionally excluded from Git:

- `build*/` — compiled objects, firmware, maps, test results, and reports
- `.venv/` — repository-local Python environment
- `.toolchains/` — downloaded compiler archives/installations
- local editor, cache, log, coverage, and operating-system files

The vendored sources are committed, so a fresh checkout builds without any
dependency-download step beyond installing the pinned host tools.
