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
| NSX project request | `nsx.yml` | Intentional project configuration change |
| NSX resolved graph | `nsx.lock` | `make update-lock` |
| C/C++ build graph | `CMakeLists.txt` | Normal reviewed source change |

## Build configurations

The default NSX build is optimized for the fast firmware loop. Root CMake
presets additionally provide:

- `gcc-debug`: `-Og`, frame pointers, and predictable floating-point behavior.
- `gcc-release`: optimized production-style compilation.

List presets with `cmake --list-presets`; build them through
`make build-debug` and `make build-release`.

## Quality gate

`make ci` runs the checks expected for every change:

1. Host and developer-tool version validation.
2. Frozen NSX lock validation.
3. C formatting and Python lint/format checks.
4. clang-tidy over firmware translation units.
5. Sanitized host C tests and Python unit tests.
6. Firmware compilation.
7. Linked memory-budget checks.
8. Static stack-frame checks.

Additional CI work builds both presets, produces 100% line coverage for the
host-testable source, generates an SPDX 2.3 SBOM, and uploads firmware outputs.

## Dependency updates

To change an NSX dependency intentionally:

```sh
make update-lock
git diff -- nsx.yml nsx.lock
make ci
```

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
- `.nsx/` — NSX synchronization state
- `.venv/` — repository-local Python environment
- `.toolchains/` — downloaded compiler archives/installations
- generated module checkouts under `modules/`
- local editor, cache, log, coverage, and operating-system files

The committed lockfiles are sufficient to reconstruct generated dependencies.
