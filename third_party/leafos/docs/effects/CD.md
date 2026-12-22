# The CD face: where its contract lives, and what is still open

This doc owns the CD effect's *prose*: which file is the authority for which
fact, and the open work that used to be a to-do list inside the machine-readable
contract. The contract itself is `docs/effects/cd-effect.json`.

## Authority, one fact one place

- **The host contract** is `docs/effects/cd-effect.json`: parameters with their
  fixed-point formats and ranges, preset ids, LOD levels. `scripts/gen-host-pin.mjs`
  copies it verbatim into `dist/leafos-host.pin.json`, so a consumer reads the
  pin instead of retyping a bit layout. Because it is copied verbatim, every
  sentence in it is a claim the pin then carries: put measurements and contracts
  there, and history here.
- **The effect** is morpho's, not this repo's:
  `third_party/kin-engines/morpho/docs/CD_EFFECT.md`. the retired C CD adapter is the adapter
  only (core words to the library's context, preset-id asserts, one draw op on
  the wire).
- **The committed CD frame hash** is the `cd_disc` entry of the `goldens` map in
  `dist/leafos-core.pin.json`, written by `scripts/publish-pin.mjs` from the
  native colour runner's own output. That is the one golden authority; the
  contract does not repeat the hash by hand. The CD-specific proofs that sit
  beside it are parity (native vs wasm, byte-identical), determinism (two runs)
  and the negative control (a perturbed input changes both CD frames and no
  other scene).

## Open

### LOD3 frame-cache

Designed, not implemented. The predicate would skip wash, layers and quantize
when the CD is frozen and the tick row is static (the HOVER case), and it
interacts with two things that always redraw, so it needs skipped-frame stat pins
before it can be measured rather than asserted. Nothing in this repo's `src/` or
`include/` implements it today; `docs/effects/cd-effect.json` (`lod`, level 3)
carries its `OPEN` status, which is the machine-readable half.

### Fixed-function port

The op is the porting contract, but admission is by evidence: per
`docs/ADR/0001-the-wire-is-the-interface.md` consequence 5, a backend (a GPU,
fixed-function or otherwise) takes over an op only where a golden fixture proves
byte-identical output. So the port is blocked on a fixture, not on a decision.

## What is NOT open here

Two entries that used to sit in the JSON's `open` array were not CD work and
were stale:

- **"pin republish"** is a release step. The pin names a tag and the tree moves
  past it between releases; republication is `scripts/publish-pin.mjs` driven by
  the release spine (`scripts/release.mjs`, `.github/workflows/release.yml`),
  never a hand edit (AGENTS.md §3 and §7).
- **"kin-engines content sync done by hand in the worktree"** contradicted
  AGENTS.md §3, which says never edit inside the submodule. A kin-engines change
  is made in kin-engines, gated there, and then the pin here is moved, quoting
  the pinned SHA, the gate command and its measured result in the commit
  message.
