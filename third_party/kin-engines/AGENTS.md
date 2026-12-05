# AGENTS.md — working norms for kin-engines (humans + subagents)

> Enforceable rules, not advice. Scope: the engine libraries in this repository —
> one directory per engine at the root, promoted from the former KIN-v2 monorepo
> per `docs/REPO_TOPOLOGY.md`. The root gate's `KIN_GATE_ENGINES` list is the
> authority on which engines are gated; an engine absent from it is spec-only.
> Consumers (`leafos`, the platform
> template, the website emulator) pin this repo; it never back-references a
> consumer.
>
> The reasoning and the procedure are not here: evidence, verification order, the
> dispatch contract and escalation are `KIN-AGENTS/docs/ORCHESTRATOR.md`; the loop
> and which gate proves what are the `kin-delivery` skill. Neither is restated
> below.

## 1. Host first, hardware second

- A gated engine proves itself on the host (CMake + CTest + golden frames) before
  EVK/SiFli bringup.

## 2. Determinism where it matters

- `gyrfalcon` is integer-only, allocation-free and freestanding — no float, no
  heap, no RNG, no clock — so a frame is a pure function of its draw calls
  (`gyrfalcon/README.md`).
- `morpho`'s effect path is allocation-free: the driver owns a fixed state struct
  and the primitive a caller-supplied canvas, with no allocator in between
  (`morpho/docs/MORPHO_ARCHITECTURE.md`; `morpho/tests/test_cd_no_alloc.c` is the gate
  that executes the claim rather than grepping for it).
- `noctilio` is F32 internally, with S16 only at the I/O boundaries
  (`noctilio/docs/NOCTILIO_ARCHITECTURE.md`).
- `nautilus` holds no heap; its gesture path, `nt_wheel` and `nt_polar_i` are
  integer-only. Whether its float ring/polar surface stays is an open decision
  (`nautilus/README.md`) — this file does not settle it.
- The tick is fixed at 60 Hz, and a backend is admitted only when its frames are
  byte-identical to the software reference (`docs/DISPLAY.md` §5).
- No vendor SDK in here: the platform layer is the `ap510dl-template` repo's
  (`docs/REPO_TOPOLOGY.md` §1). ISA differences sit behind the shims in
  `noctilio/src/platform`, and the one vendored third-party tree is
  `noctilio/third_party/`.

## 3. Clean tree, and who owns what

- Commits, tags and publishing follow `KIN-AGENTS/constraints.json` (generated
  view in `.pi/APPEND_SYSTEM.md`); this repo adds no second git policy. Annotated
  tags remain the version boundary (§4).
- Never flash hardware or drive a debug probe; that needs the physical probe and
  the owner.
- Never commit `build/`, `.build/`, or other generated output (see `.gitignore`).
  Build products are regenerated, not stored.

## 4. Docs hygiene

- Per-engine READMEs are front doors; research and audit notes land under `docs/`.
- **The version boundary is an annotated tag, not a file.** This repo has no
  `CHANGELOG.md` and does not want one: a commit message carries the change, and
  `git tag -a` carries the per-version summary a consumer pinning that tag needs
  (`git show <tag>`, `git tag -n99`). A parallel changelog duplicates git history
  and then drifts from it; a tag cannot drift, because the tag *is* history.
  Scope: that is a rule about **this** repo. A consumer repo may require a
  changelog, and its own rulebook wins there.
- The tag form is `<engine>-v<version>`, annotated, one per engine and one per
  release; `git tag -l` is the authority on which exist, and `docs/VERSIONING.md`
  holds the bump rules. The bare `v*` tags are legacy — they run from 2026-10-20 and
  interleave with the per-engine ones rather than predating them. Do not add
  another, and do not read them as a second convention.
- **A decision that must not be re-litigated belongs in `docs/`**, next to the
  contract it constrains. `docs/DISPLAY.md` §8.3 keeps the rejected designs for
  exactly this reason.
