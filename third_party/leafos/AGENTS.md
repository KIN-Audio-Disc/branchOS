# leafos — the enforceable rules

`leafos` is the deterministic OS core for the KIN device: tick, input, screens,
layers, the polar OS, the text engine, and the freestanding wasm artefact that
consumers pin.

**Section numbers are cited from source comments and from `docs/`.** Keep the
numbering stable, or update every citation in the same change — a rule that
points at the wrong section is worse than no rule.

## 1. Every library proves itself on the host before it touches hardware

The host runner and the wasm build are the proof surface. A change is not
"works on device" until the host gates pass, because the device is the least
observable target and the last one you get to debug.

## 2. The core is integer-only, deterministic and vendor-free

A `§2` citation from a source comment or a doc means all of the following:

- **Integer only.** No `float`, no `double`, no libm (`exp`, `log`, `sin`,
  `pow`), no heap allocation, no RNG. Trigonometry is `lk_bam_sincos` (Q16.16)
  and nothing else; every angle is BAM16.
- **Widen, never guess.** `long` is 32 bits on the ILP32 target, so a derived
  coordinate that fits a host does not fit the device. Widened coordinate paths
  use `int64_t`.
- **Deterministic by contract.** Two cores in one process must not share state:
  the wheel, the polar context and the scroll gear live in the core, never in a
  file-scope static. The same `(registry, input log, tick count)` produces a
  byte-identical frame, and the goldens are what says so.
- **Fixed tick.** The logical tick is fixed per build at 60 Hz
  (`docs/KERNEL.md`). A port never passes elapsed milliseconds into the core; a
  sketch that wants milliseconds derives them from the tick.
- **No vendor SDK code inside a library.** WAMR, NemaGFX, Cordio and friends
  live in a port or in the consuming firmware project, behind an interface —
  never linked into `src/`.

## 3. Single writer, and the pin is one-way

The five family submodules (`third_party/kin-graphics`, `kin-audio`, `kin-motion`,
`kin-wireless`, `kin-system`) are pinned at **commits** — the latest ones whose
family gates are green, never branch tips and never picked for their tags —
and CMake refuses to configure without them. `third_party/kin-engines` is a
compatibility directory of tracked symlinks into those checkouts, not a
gitlink and not a second pin. **Never edit inside a submodule**: change the
family repo, make its gate green, then move the pin here and quote the pinned
SHA, the gate command and its measured result in the commit message. The pin
authority is the `kin-graphics` gitlink: its gyrfalcon and kdp trees hold the
op table and generated views this core builds against. The dependency never
runs the other way — the engines do not reference leafos.

`dist/leafos-core.pin.json` is written by `scripts/publish-pin.mjs` and derived
from the artefact bytes and the runners. Hand-editing it fabricates a contract.

`docs/kin-engines-op-surface.json` is the record of what the pin **claims**
(gyrfalcon's version string, the op-table version, the op count, the pinned SHA,
each with the `file:line` it came from); `tests/leafos-op-surface.test.mjs`
re-derives all four from `third_party/kin-graphics` and the gate runs it, so a
pin move that does not re-state the record is a red gate — and it reads that
submodule only, never an engine checkout elsewhere or the compatibility
symlinks as a second source.

## 4. Git

Commits, tags and publishing follow `KIN-AGENTS/constraints.json` (generated view
in `.pi/APPEND_SYSTEM.md`); this section adds no second git rule. Section numbers
stay stable because source comments and docs cite them by number.

## 5. Evidence: cite it, or mark it OPEN

Stated once in `KIN-AGENTS/docs/ORCHESTRATOR.md` ("Verification, in order"). The
two markers this repo adds: `OPEN` for a claim nothing here reproduces,
`ESTIMATE` for a number nothing here measured.

## 6. A material fork belongs to the owner

See "Forks belong to the owner" in `KIN-AGENTS/docs/ORCHESTRATOR.md`.

## 7. The gate, and the release

```bash
npm test                                  # the host gates — `node --test tests/*.test.mjs`, which names its own totals
scripts/gate.sh                           # the C gate — configure, clean build, ctest, then the node suite (its own summary is where the design-golden skip count comes from; docs/SCREEN.md, 'The design-goldens switch'); its header says why never by hand
node scripts/release.mjs --tag vX.Y.Z --dry-run   # the REHEARSAL: rebuild the asc guest, tree check,
                                          # ALL THREE pins derived and checked against the pinned core
                                          # and the rebuilt guest; determinism rows; git argv PRINTED.
                                          # It commits, tags and pushes nothing, and says it did not run the gate.
```

**The C core rebuild lane is RETIRED.** `scripts/build-leafos-wasm.mjs` is a
historical interface: `CMakeLists.txt` refuses `LEAFOS_CORE_WASM=ON`, and no
npm script, workflow, rehearsal or gate invokes it. The AS World is the build
authority; `dist/leafos-core.wasm` is the pinned published artefact, never a
product of a release build. Only the creative guest is rebuilt (`node
scripts/build-creative-guest.mjs`, pinned asc — the one compiler definition is
`tools/sketch-host.mjs`).

**The RELEASE is `.github/workflows/release.yml`, and the rehearsal trains on
it.** Dispatch it with `gh workflow run release.yml -f tag=vX.Y.Z`. CI's asc
builds the guest bytes that actually ship, so the publisher cannot be a laptop
command: the workflow rebuilds the guest, runs the determinism rows, derives
all three pins from the rebuilt guest and the pinned core, commits both
artefacts and the pins as ONE commit, tags that commit, runs the gate after the
tag, publishes both assets with a signed provenance attestation **when GitHub
persists one for this repository** (public or org-owned); otherwise it records
why none was published and the immutable tag plus the asset digest are the
provenance. It then dispatches the consumers.
`node scripts/release.mjs --tag vX.Y.Z` (without `--dry-run`) runs that same
spine locally and stops before pushing; `--dry-run` is the mode that cannot burn
a tag, and it is the point of the file. There is ONE release implementation and
one rehearsal of it — two publishers with one definition each is how this lane
once took six dispatches to publish a release, five of them failing on the same
fault, where one copy of a definition had drifted.

**The release is one commit and one tag because its order IS the correctness
argument, and typing it by hand produced a pin that named a commit which did not
hold the bytes.** The pin states `(tag, wasmSha256, wasmBytes)`; the commit is
derived from the tag by `scripts/pin-identity.mjs` when a consumer needs it. It
used to also carry `sourceCommit: git rev-parse HEAD`, and that field is why a
release took two commits and then MOVED the tag: a manifest cannot name the
commit it is committed in, so the wasm went in first, the pin was derived ON it,
the pin was committed second, and the tag was re-pointed onto that second commit.
Moving a published ref is a force-push, which this workspace refuses — so the
field was redundant with the tag it already carried, and it is gone for new pins.
Legacy pins keep it and stay checkable. The host pin is derived from the core pin
and inherits its tag, so `scripts/publish-pin.mjs` writes BOTH in one call: a
second command run by hand left the host pin naming the previous release while
the core pin had already moved.

What that buys: the wasm and the manifests that describe it are ONE commit, the
tag is created once on that commit and never moved, and the release therefore
cannot produce a tag whose tree holds another release's pin. The command refuses
a tree that is not the commit it will tag (anything dirty except the five files
the release itself writes, listed by path), refuses a tag that already exists,
refuses a pin that still carries `sourceCommit`, and refuses a pin whose digest
is not the artefact's. `scripts/check-release-tag.mjs` proves a PUBLISHED tag
against the same contract, and `tests/leafos-release.test.mjs` drives every one
of those refusals in a scratch repository.

Distribution is not this repository's job any more: `.github/workflows/release.yml`
publishes the wasm as a release ASSET on the immutable tag. When the repository
is eligible, `actions/attest-build-provenance` signs the digest→run→commit
statement and consumers verify with
`gh attestation verify leafos-core.wasm --repo two1zero3/leafOS`; when it is not
(a user-owned private repository), the workflow RECORDS the reason no
attestation is published and verification falls back to
`scripts/check-release-tag.mjs` against the immutable tag and the release
asset's own digest. No attestation is assumed.
`tests/release/release-parity.test.mjs` asserts the workflow still contains the
spine the rehearsal mirrors — `scripts/publish-pin.mjs`, the commit of the
artefact and BOTH pin files, the annotated tag and its push,
`scripts/check-release-tag.mjs`, and `gh release create` — by parsing the `run:`
blocks, so it reads the COMMANDS and not the step headings.

**The gate cannot be green until the pin commit exists**, which is why neither
the workflow nor the rehearsal runs it before the tag: until the release commit
exists, the pin on disk names a tag that does not exist yet, so
`tests/leafos-pin.test.mjs` is red by construction — it dereferences the released
commit through the pin's own tag. The workflow therefore runs `./scripts/gate.sh`
AFTER the tag, over the commit that actually shipped; the rehearsal does not run
it at all, and prints that it did not, naming the rows that are tag-blocked
rather than reporting coverage it does not have. Afterwards, run
`scripts/gate.sh --clean-first` and `npm test` over what the release committed —
the proofs it printed are the evidence for the tagged commit itself.

**Publishing stays the owner's** (§4). The rehearsal prints the push command and
the website lane's copy commands and runs neither; the workflow pushes only when
the owner dispatches it. The website is a separate lane.

The wasm artefact must stay freestanding with **zero imports** — the artefact
lane (`tests/artifact/leafos-wasm.test.mjs`) asserts it — because it is dropped
into a WAMR host that supplies nothing. A new import is a design change, not a
build fix.

## 8. A comment earns its line, and the budget is measured

**Budget: 1.0 comment lines per code line for `.c`, 2.0 for `.h`.** A
`.c` body is mostly code, and one comment line per code line is already
generous; a declaration is ONE line and a numeric or lifetime contract cannot
be stated in fewer than the declaration it governs, so headers get twice the
ratio.

`tests/leafos-comment-budget.test.mjs` measures every file under `src/` and
`include/` — comment = a line whose first non-space is `/*`, `*` or `//`, code =
a non-blank non-comment line — **prints every file's ratio on every run**, and
fails on a file over its budget that is not named in
`tests/comment-budget-allowlist.json` with a reason (the same mechanism
`tests/style-allowlist.json` uses). The allowlist is the debt, stated: an entry
whose file has come back under budget is reported **STALE and does not fail**,
because paying the debt elsewhere is the success case and a gate that punishes
improvement gets switched off. A stale entry is deleted, not defended. A file
over budget with no entry is the only red.

What a comment may say is what a **reader at that line** needs: the invariant it
must not break, the hazard it must avoid, why this order and not another. The
history, the migration narration and `file:line` provenance belong in the doc
that owns the subject — `docs/SCREEN.md` for the screens, `docs/RADIAL_OS.md`
for the ring, `docs/API.md` for the verbs — and in the commit message. A path
and a line number are stale the moment either moves, so name the function or
the doc section instead.

Nothing in this section is a licence to trim another lane's files: a file comes
under budget in its own commit, and its allowlist entry goes in the same one.
