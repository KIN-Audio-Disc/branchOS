# Changelog

The release contract's own history: one entry per change to what a leafos
release IS (its artefacts, its pins, its refusals). Feature history belongs in
the commit that made the change and in `docs/`; this file exists so the shape of
the release can be read in one place.

## E4a — one release contract, two artefacts

A release now carries **two artefacts under one tag** (owner decision, not a
second tag): the freestanding CORE (`dist/leafos-core.wasm`, zero imports) and
the v4 creative GUEST (`dist/leafos-creative.wasm`, the AssemblyScript creative
template). They are one API surface — the guest's 23 imports are the core's
doors — so publishing them from separate tags would let them drift into a pair
that cannot bind.

- **New: `scripts/build-creative-guest.mjs`.** Builds the guest with `asc`,
  using the repository's ONE compiler definition (`ASC` / `ASC_BASE_ARGS` in
  `tools/sketch-host.mjs`, now exported) plus `--initialMemory 2
  --maximumMemory 2`. The equal limits are a contract, not a size tune: WAMR may
  relocate a module's linear memory when it grows, and every crossing in this
  seam is a pointer into guest memory that a host retains. Two pages is
  MEASURED — the growable build grows from one to exactly two pages at init and
  never again across all six pages — and the produced module is read back and
  refused if its memory section is not `min == max == 2`. A dirty tree is
  refused when writing the release artefact (`dist/`); `--out` elsewhere is a
  scratch build and says so.
- **New: `scripts/gen-guest-pin.mjs`.** One side-effect-free derivation of the
  guest pin (`tag`, `wasmSha256`, `wasmBytes`, `module`, `abi`, `memory`,
  `imports`, `exports`), used by `scripts/publish-pin.mjs`, by the build's
  memory refusal and by the release test. The `abi` is `tools/sketch-api.json`'s
  — never a typed number — and the import list is the compiled module's, because
  `asc` tree-shakes the generated façade.
- **`scripts/publish-pin.mjs`** writes **three** pins in one call
  (`leafos-core`, `leafos-host` derived from it, `leafos-creative`), and restores
  all three or writes none. The tolerated dirty set is the release's five own
  files.
- **`scripts/release.mjs`** counts five files instead of three: step 1 rebuilds
  both artefacts, step 2 tolerates the same five paths, step 3 asserts the guest
  pin's tag and digest against the guest's bytes, step 6 proves BOTH pairs from
  the tag's tree, and `--dry-run` rehearses the guest's two-build determinism row
  before printing its argv.
- **`.github/workflows/release.yml`** builds the guest, proves two CI builds are
  byte-identical, commits both artefacts and all three pins as one commit, and
  publishes `leafos-creative.wasm` and `leafos-creative.pin.json` as release
  assets beside the core's. The bytes that ship are still CI's.
- **`tests/leafos-release.test.mjs`** drives the widened contract: a partial set
  (no guest artefact, no guest pin) is refused by name, each pin must describe
  its OWN artefact, and the shipped guest's fixed-memory section and
  door-table `abi` are read from the bytes.
