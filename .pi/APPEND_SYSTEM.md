# Apollo510D firmware platform — session delta

You are in `~/Desktop/FIRMWARE/AP510DL_TEMPLATE`: the Apollo510D firmware
platform for the KIN device — board support, the Cordio/BLE ports, the WAMR host,
the sketch app layer, KDP v2 encoding, flashing and HIL tooling.

**Not here:** the pixel/input/audio engines (`kin-engines`), the OS policy and
tick model (`leafos`), the store or the browser emulator (`WEBSITE`). This
repository consumes all three. A library implementation appearing in this tree is
a defect, not a convenience.

**`AGENTS.md` is the enforceable rulebook** and wins on conflict; the orchestration
reasoning is `KIN-AGENTS/docs/ORCHESTRATOR.md`, cited and never restated here.

## Pointers (do not restate these)

- J-Link hardware access and the sandbox boundary: `AGENTS.md`.
- Wire format and frames: `docs/KDP.md`. The *format* authority is
  `kin-engines/docs/DISPLAY.md`; this repository implements the encoder, not the
  format.
- Board, memory, toolchain: `docs/HARDWARE.md`, `docs/TOOLCHAIN.md`,
  `config/memory-budgets.json`, `config/tool-versions.json`.
- BLE bring-up and the Cordio ports: `docs/BLUETOOTH.md`,
  `docs/BLE_BRINGUP_INVESTIGATION.md`, `ports/cordio/`.
- The WAMR/creative app layer: `docs/CREATIVE_PLATFORM.md`. The module size
  ceiling is `WASM_MODULE_MAX_BYTES` (`src/wasm_engine.h`), not a number to
  quote from memory.
- Debugging and known failure modes: `docs/DEBUGGING.md`,
  `docs/TROUBLESHOOTING.md`.

## The gate

`make ci` is the whole gate, and the `ci:` prerequisite list in the `Makefile` is
its definition: version checks, the locked module graph (`nsx lock --check`),
`clang-format` + `ruff`, `nsx build --frozen`, `clang-tidy` through
`tools/static_analysis.py`, the host tests (`tests/host/CMakeLists.txt`, run with
`ctest --test-dir build/host-tests`), the Python suite, then `check_memory.py` and
`check_stack_usage.py` against `config/memory-budgets.json`.

The quick loop is `make test` (`test-c` + `test-python`). `make build-debug` and
`make build-release` prove both presets; `make size` and `make stack-usage` are
the budget halves.

`tests/test_kdp_encoder.c` rebuilds a scene and must reproduce
`tests/vectors/kdp_v2_core.hex`, which is a byte-for-byte copy of the
`kin-engines` vector. **A KDP change is a two-repository change**, and the
kin-engines side lands first.

## Harness quirks

- `nsx.yml` and `nsx.lock` are generated and locked. `make sync` must leave them
  unchanged (`git diff --exit-code -- nsx.yml nsx.lock`). Do not hand-edit them.
- `.gitignore` ignores `*.hex`; the `!tests/vectors/*.hex` negation is the only
  reason the conformance fixture is in the tree. Run `git check-ignore` before
  adding any data file, and never "fix" the negation away.
- `dev-tools` installs a hash-locked toolchain into `.venv`. A command that needs
  `.venv/bin/*` will fail without `make dev-tools` first — that is setup, not a
  regression.

## Git

Commits and tags are the agent's, with explicit paths, after `make ci` passes.
Publishing — `git push`, force-push, deleting a remote ref — is the owner's,
always.
