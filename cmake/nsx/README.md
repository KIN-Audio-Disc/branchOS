# NSX Tooling CMake Boundary

These are the checked-in NSX build fragments for this template — not a
temporary split-repo workspace and not a nested git repository.

- **Location:** `cmake/nsx/` at the root of this repository (tracked alongside
  the firmware; there is no `src/neuralspotx/cmake` tree in this checkout).
- **Consumed by:** the root `CMakeLists.txt`, which includes
  `cmake/nsx/modules.cmake` and `cmake/nsx/nsx_app_bootstrap.cmake`; the
  toolchains under `cmake/nsx/toolchains/` (including
  `arm-none-eabi-gcc.cmake`, referenced by `Makefile:59`).
- **SDK provider:** selected by `cmake/nsx/nsx_sdk_providers.cmake`; board
  fragments live in `boards/<board>/` (for example
  `boards/apollo510dL_evb/`).
- **Packaging:** declared as the `nsx-tooling` module in
  `cmake/nsx/nsx-module.yaml`.

Key contents:

- `nsx_helpers.cmake`, `nsx_sdk_providers.cmake`, `modules.cmake`,
  `nsx_app_bootstrap.cmake`
- `segger/` templates and SoC defaults
- `toolchains/` and `packages/` config templates

See [Architecture](../../docs/ARCHITECTURE.md) for how these fragments fit into
the firmware layers and [Toolchain](../../docs/TOOLCHAIN.md) for dependency and
version ownership.
