# leafos — session delta

You are in `~/Desktop/FIRMWARE/leafos`: the deterministic OS core for the KIN
device — tick, input, screens, layers, the polar OS, the text engine, and the
freestanding wasm artefact that consumers pin.

**Not here:** the rasteriser and the input/audio engines (`kin-engines`, a
pinned submodule), the platform driver and BLE (`AP510DL_TEMPLATE`), the store or
the browser emulator (`WEBSITE`). leafos pins the engines; the engines never
reference leafos.

**`AGENTS.md` is the enforceable rulebook** and wins on conflict — §2 in
particular, which files in `src/` and `include/leafos/` cite by number. The
portable orchestration argument is `KIN-AGENTS/docs/ORCHESTRATOR.md`; cited,
never restated here.

## Pointers (do not restate these)

- The shape of the OS — bands, sectors, the one wheel: `docs/RADIAL_OS.md`. Its
  §9 "Open" list is the live list of undecided things; read it before proposing
  a change to the polar model, and do not treat an open item as settled.
- The human-factors reasoning behind the shape: `docs/INTERACTION.md`.
- Core model, kernel, ABI: `docs/OS_MODEL.md`, `docs/KERNEL.md`, `docs/ABI.md`.
- The wire is the interface: `docs/ADR/0001-the-wire-is-the-interface.md`.
- Text and glyph runs: `docs/CATALOG.md` (code points, fold, size gates),
  `docs/GLYPH_RUN.md`.
- The pinned artefact and its manifest: `dist/leafos-core.pin.json`,
  `scripts/publish-pin.mjs`, `docs/LEAFOS_SDK.md`.

## The gate

`npm test` runs the host gates — it is `node --test tests/*.test.mjs` and reports
its own totals. Do not carry a count or a list of what it covers here: the file
list is the list. Two things it does NOT do: visual goldens are suspended while
the UX is rebuilt, and the module budget is reported by
`node scripts/build-leafos-wasm.mjs`, not by this suite. The C side is
`cmake -S . -B build && cmake --build build -j` then `ctest --test-dir build`.
`node scripts/build-leafos-wasm.mjs` rebuilds the artefact with a pinned
compiler.

Run the gate in the same turn as the edit that changed code.

## Harness quirks

- CMake refuses to configure without `third_party/kin-engines` checked out
  (`git submodule update --init --recursive`, and it says so). That is setup,
  not a regression — do not "fix" it by vendoring the engines in.
- The wasm module is freestanding with zero imports. The size ceiling is
  enforced by the consumer, not by a number written here;
  `scripts/build-leafos-wasm.mjs` prints the module's size and its own budget
  verdict.
- `runtime/` is contract-only: WAMR is vendor code and belongs in a port, never
  in `src/`.
- Commits and tags are yours: stage explicit paths, run the gate above first,
  and commit only what it covered. **Publishing is the owner's** — never `git
  push`, force-push or delete a remote ref.
