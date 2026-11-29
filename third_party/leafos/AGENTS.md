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

`third_party/kin-engines` is a submodule pinned at a **commit** — the latest
one whose gyrfalcon gate is green, never a branch tip and never picked for its
tag — and CMake refuses to configure without it. **Never edit inside the
submodule**: change `kin-engines`, make its gate green, then move the pin here
and quote the pinned SHA, the gate command and its measured result in the
commit message. The dependency never runs the other way — the engines do not
reference leafos.

`dist/leafos-core.pin.json` is written by `scripts/publish-pin.mjs` and derived
from the artefact bytes and the runners. Hand-editing it fabricates a contract.

`docs/kin-engines-op-surface.json` is the record of what the pin **claims**
(gyrfalcon's version string, the op-table version, the op count, the pinned SHA,
each with the `file:line` it came from); `tests/leafos-op-surface.test.mjs`
re-derives all four from `third_party/kin-engines` and the gate runs it, so a pin
move that does not re-state the record is a red gate — and it reads the submodule
only, never a kin-engines clone elsewhere.

## 4. Git

Commits and tags are the agent's: stage explicit paths, run the gate first, and
commit only what the gate covered. Publishing is the owner's — never `git push`,
force-push or delete a remote ref. The git guard in `KIN-AGENTS/extensions/git/`
blocks that half mechanically.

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
node scripts/release.mjs --tag vX.Y.Z     # the RELEASE: rebuild, tree check, dist commit, local name,
                                          # pin, pin commit, move tag — then five proofs. It never pushes.
```

`node scripts/build-leafos-wasm.mjs` is not missing from that list: it is step 1
of the release (`node scripts/release.mjs --help` prints the six).

**The release is one command because its order IS the correctness argument, and
typing it by hand produced a pin that named a commit which did not hold the
bytes.** `scripts/publish-pin.mjs` derives `sourceCommit` from
`git rev-parse HEAD`, so it must run ON the dist commit — the commit that holds
`dist/leafos-core.wasm` — and run one command later it stamps a pin for a module
no commit contains, which the consumer dereferences and rejects. The tag made
before that derivation is only a LOCAL NAME: step 6 moves it to the pin commit,
while it is still unpublished, because consumers clone AT THE TAG and must read
a pin that hashes the wasm in that same tree. `sourceCommit` still names the
dist commit (the tag's parent), and `scripts/check-release-tag.mjs` proves the
published ref against that contract. So the command refuses a tree that is not
the commit it will name (anything dirty except the artefact it just rebuilt and
the pin it is about to write, listed by path), refuses a tag that already exists,
and refuses to commit a pin that does not dereference to the bytes it hashes.
`tests/leafos-release.test.mjs` drives every one of those refusals in a scratch
repository.

**The gate cannot be green until the pin commit exists**, which is why the
release does not run it: until step 6 commits the new pin, the pin on disk still
names the previous release, so `tests/leafos-pin.test.mjs` is red across the two
commits the release makes. Run `scripts/gate.sh --clean-first` and `npm test`
over what it committed — the five proofs it printed are the evidence for the
dist commits themselves.

**Publishing stays the owner's** (§4). The release prints the push command and
the website lane's copy commands and runs neither; the website is a separate
lane.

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
