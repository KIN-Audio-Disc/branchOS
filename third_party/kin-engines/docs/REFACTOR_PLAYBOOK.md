# The refactor playbook — how to do this session again

A field manual distilled from the noctilio audit + refactor (11 commits, ~1,700
LOC removed, 6 features made real, 8 new gates). It exists so the next
"big jump in quality and power while reducing LOC" session does not have to
rediscover any of it.

Scope: single-library deep refactor driven by a **parallel adversarial audit**,
then a **gated phase ladder**, executed by background subagents with the
orchestrator verifying every claim.

The one-line thesis: **audit first, armor second, then delete, then restructure,
then wire. Never restructure unguarded code, and never accept a claim you can
measure instead.**

---

## 0. Phase ladder (the order is not arbitrary)

```
AUDIT    5 lenses in parallel, read-only, file:line citations required
  ↓
0 ARMOR  build the gates that will catch you. No behaviour change.
  ↓
1 SCRAPE delete provably-dead code + fix actively-wrong functions
  ↓
2 TESTS  consolidate the suite (fewer, stronger binaries)
  ↓
3 HEADERS  split public surface; then fix API semantics
  ↓
4 INTERNALS  split god-files; kill cross-file state protocols; dedup kernels
  ↓
5 WIRE+POWER  make inert features real; add algorithms that ride existing state
  ↓
6 OTHER LANGUAGES  delete the parallel implementations in UI layers
```

Why this order:

- **Armor before everything.** Every later phase claims "no behaviour change".
  Without a golden blob and a differential test, that claim is unverifiable and
  you will argue about it instead of measuring it.
- **Scrape before structure.** Deleting first means you restructure fewer lines.
  It is also the cheapest way to discover which "features" never existed.
- **Tests before headers.** Header work moves every declaration; you want the
  suite already consolidated so a red test points at a real break.
- **Headers before internals.** The public surface constrains what the internals
  are allowed to look like. Doing internals first means doing them twice.
- **Wiring last among C work.** You cannot wire a feature into a render path
  that is still being split. You also want the resampler, FFT and rings settled
  before you consume them.
- **UI languages last.** By then the C API is stable, so the push-down is a
  mechanical rewrite instead of a moving target.

---

## 1. The audit: five lenses, run in parallel, read-only

Five independent reviewers, each with a different failure mode in mind. This is
the highest-value hour of the whole session — it converted every later phase
from guesswork into a checklist with citations.

| Lens | Question it answers | What it uniquely caught here |
|---|---|---|
| **God-files** | Where are the responsibility seams? | hidden state coupling; a crossfade rule living only inside a render loop; a phantom double-buffer allocated and freed but never read |
| **Duplication** | What logic exists twice? | 815 LOC of SIMD describing one algorithm; call-site census proving `rfft`/`meta_read` had zero consumers |
| **API surface** | Does the public contract lie? | `pan` fields that were really balance; three gain unit systems; `ERR_PARAM` doing four jobs; a pointer leaking out of a copyable struct |
| **DSP / algorithms** | Is the math right, and what is cheap to add? | Kaiser window mathematically wrong; resampler implemented, tested, and wired to nothing; the rFFT contract contradicting its implementation |
| **Build / tests / tooling** | Which gates are fake? | `host-release` never compiled; MVE never executed; a bench that printed "DOES NOT MATCH" and exited 0 |

Rules that made the audit useful:

1. **Every claim carries `file:line` or a grep transcript.** A finding you cannot
   cite is a rumour.
2. **"Unused" requires a consumption census** across `src/`, `tests/`, `tools/`,
   and the app — not an impression. Two auditors independently found that the
   Swift app consumes *only* the spectro/tiles API, which is what made large
   deletions safe.
3. **Ask each auditor to report where the audit's own premise was wrong.** They
   all did, repeatedly, and those corrections were as valuable as the findings.
4. **Write the findings into the repo** (`docs/<LIB>_AUDIT.md`) before changing
   code. It becomes the dispatch contract, the commit messages, and the "why" a
   future maintainer needs.

---

## 2. Phase 0 — Armor: build the gates that will judge you

Every gate added here paid for itself within two phases. Add them before you
touch behaviour, and make each one *fail-able*.

| Gate | What it protects | How it must be built |
|---|---|---|
| **Golden blob** | pipeline bytes vs history | committed binary + strict compare + documented regen path; missing/short/wrong size all fail |
| **Differential invariant test** | two code paths that must agree | drive both paths on the same input at identical geometry, compare byte-for-byte |
| **Compile gate for unreachable code** | code that cannot run on the dev box | a CTest script that invokes the real cross-compiler on the real TU; skip cleanly if absent, FAIL if it stops compiling |
| **Backend presets** | SIMD paths nobody builds | one preset per backend, wired into the test preset list, not hand-typed flags |
| **Perf-model gate** | the cost claim in the ADR | assert the *timing-normalised ratio*, never absolute timing; exit non-zero |
| **Assertions alive in Release** | tests that silently assert nothing | `NDEBUG` compiles `assert` away — pass `-UNDEBUG` for test targets |

Two lessons worth their own lines:

- **A gate that cannot fail is decoration.** The bench printed its own failure
  message and returned 0. `host-release` had never built at all. MVE had never
  been executed or even compiled by anyone.
- **Prefer a runtime query to a mirrored constant in test code.** A self-test
  that compares the app's hardcoded geometry against the engine catches drift
  only by luck; one that calls `*_tiles_x/level_info` catches it always.

---

## 3. Phase 1 — Scrape: delete before you dare to restructure

Delete in this priority order:

1. **Declared-but-never-defined functions.** These are latent link traps, not
   dead weight — a consumer compiles and then fails to link. (`meta_read`)
2. **False contracts.** Functions whose doc contradicts their implementation and
   that nobody calls. Delete now; reintroduce correctly later. (`rfft_*`)
3. **Provably unread state.** Grep the field name across the whole repo; if the
   only hits are its declaration, allocation, free, and a comment, delete all of
   them together. (`mix_buf_b`/`write_to_a`, `noc_ring_has`)
4. **Self-marked dead code.** `__attribute__((unused))` in the source itself is
   the author telling you it is dead. Believe them.
5. **Dead config fields and enum members.** Zero readers is zero readers.
6. **Actively-wrong functions get fixed, not deleted** — but they need a test
   added *in the same commit*, because the reason they were wrong was that they
   were excluded from the test array.

**Consolidating micro-helpers is where silent behaviour changes hide.** Sharing
`clampf` is free. Sharing a `db_to_linear` that had a `-60 dB → silence` special
case silently pushed that *policy* into the limiter threshold. Rule: a math
helper contains math; policy lives at the call site with a name that says so
(`noc_db_to_linear_floor(db, floor_db)`).

---

## 4. Phase 2 — Tests: fewer, stronger, honest

Consolidate by *idea*, not by line count. The merges that pay:

- dispatch equivalents (same primitives, same backends) → one binary
- a file whose own header points at another file for all real coverage → merge
- trivial tests already implied by an end-to-end test → fold in, keep the asserts

Non-negotiable during consolidation:

- **Assertion count is a metric to report before/after per merge.** Ours went
  42 → 58 in one merge; that is the signal that the merge strengthened rather
  than averaged.
- **Frame counts must reach the vector path.** A 1-frame test never executes a
  4-float loop, so it passes against a completely broken vector backend. Any
  primitive test should use ≥ 68 frames plus a non-multiple-of-4 length.
- **Widening stimuli can break your stimuli.** Our int16 test ramps overflowed
  when moved from 13 to 68 frames. Expect to rescale.
- **Never delete an assertion to make a merge work.** If it was vacuous, say so
  in the report and strengthen the survivor.

---

## 5. Phase 3 — Headers, then semantics

**Split first, rename second, in separate commits.** A reviewer can verify a
pure-movement diff by reading it; a diff that moves *and* renames cannot be
verified at all.

Structural rules:

- Domain headers + a thin umbrella (`types` / `dsp` / `playback` / `codec` /
  `tiles`; umbrella ≈ 15 lines). Print the public symbol list before and after
  and account for every disappearance.
- **Move enums to where they are consumed**, not where they were first written.
  A `uint8_t` field with a comment naming its real type is a smell that also
  forces casts at every call site.
- **Privatise APIs that cannot affect output.** If the render path never reads
  the state, it is not public contract. Heap-free, tested-by-tests-only is not
  a reason to publish.
- **Delete prose that duplicates an ADR.** Ours had already drifted: the header
  said hop doubles per tier, the code halved it. One source of truth, or the
  copies lie.

Semantic rules (the ones that make an API stop lying):

- **Rename a field whose name caused a bug.** `pan` fields implemented as
  balance produced a −6 dB master attenuation; the comment warning about it was
  20 lines long and did not help. The name is the documentation.
- **One unit system per concept at the API boundary.** Three gain conventions
  (dB / linear / unitless) meant a get→set round trip halved the bus.
- **Split error codes by meaning.** `ERR_PARAM` covering bad-arg, not-init,
  absent, and wrong-state is not an error code, it is a shrug. Add `ERR_STATE`,
  reuse `ERR_NOT_FOUND` for absence, delete the member nothing ever returns.
- **A struct a caller can copy must contain no engine pointers.** Move the
  handle to a private parallel array; then `get_state` returns a value.

---

## 6. Phase 4 — Internals

- **Split god-files at behavioural seams, and move the behaviour with the code.**
  A rule that only exists inside a render loop (crossfade completion demoting a
  track) becomes an explicit function in the file that owns it.
- **State and its processing belong in one file.** Two files, a get/mutate/set
  round trip, and two sync protocols documented only in comments is a bug
  generator. Absorb the setters.
- **When one file owns the state, make init ordering explicit in a comment.**
  Implicit ordering guaranteed by struct layout is not guaranteed.
- **Two definitions of one opaque type across TUs** links fine and is a trap:
  they can silently diverge. One definition.
- **SIMD consolidation needs a shim vocabulary, not macros.** Name the
  dangerous facts (`noc_dup_lr_f32` for the interleaved `[L R L R]` layout) and
  let per-backend headers map ~14 primitives. Keep the scalar path a genuinely
  separate reference build, or the parity test is the code grading itself.
- **Preserve per-backend rounding differences deliberately.** Forcing one
  common form to "simplify" changes numerics; document why each path keeps what
  it had.

---

## 7. Phase 5 — Wire and power

**The single most damning finding class: a feature that returns success and does
nothing.** `track_set_rate(0.5)` returned OK and played at 1.0×. It had a UI
control, state, tests that the state round-tripped — and no effect.

Rules:

- **Test the effect, not the setter.** Assert that rate 2.0 consumes twice the
  input for the same output count. Assert the measured RMS is unchanged (audio
  is passing, not being silenced).
- **Print evidence in the test output** — consumed frames, RMS at 0.5/1.0/2.0 —
  so "wired" is visible in a transcript, not a claim.
- **Honest NOT_IMPLEMENTED beats silent success.** Independent pitch shift needs
  a different algorithm than tape speed; returning NOT_IMPLEMENTED is a feature.
- **Prefer power that rides existing state.** Waveform peaks, correlation and
  loudness metering each cost ~25–40 LOC because the bus/ring already touches
  every sample. Look for the fulcrum every stream already passes through.
- **Unify duplicated arithmetic to make an invariant structural.** Two copies of
  the same encode, differing only in operation *order*, drifted by ±1 LSB. One
  implementation in one order = the invariant is now a property of the code, not
  of the comments that asserted it.
- **Fix configurations nobody runs.** Release failing to build 99 tests because
  `NDEBUG` disables `assert` is a dead gate that looks green.

---

## 8. Phase 6 — Other languages

- **A second implementation in the UI layer is the most expensive form of
  duplication.** It cannot run on the device, it must be kept bit-consistent by
  hand, and its test file re-tests the C library through the mirror. We deleted
  372 LOC of hand-rolled FFT + pyramid + LRU cache whose own header comment said
  "delete when the real one lands".
- **Replacing mirrors with runtime queries** converts a latent drift bug into an
  assertion.
- **Be explicit about what a test trim loses.** ~60% of that self-test was
  app-logic coverage (decode, envelope, timeline), not C re-testing. Deleting it
  was right; burying the loss would not have been.

---

## 9. Orchestration discipline (what the conductor must do)

**Serialise writers per directory.** Parallel agents are safe only when their
file sets are provably disjoint (we ran `src/dsp` + `apps/` concurrently). One
writer per library, always.

**Every dispatch contract contains:**

- the audit finding IDs and the `file:line` evidence
- what is **forbidden** (no commits; do not touch `tests/`; do not touch `apps/`)
- the exact verification commands, with "paste real tails"
- "never claim a run passed unless you ran it"
- "report where the audit did not match the code"
- "if you must edit a test to keep it green, you moved behaviour instead of
  code — stop and report"
- permission to **defer honestly** (a verified half beats an unverified whole)

**Orchestrator verification, every single time.** Trust nothing:

- `git diff --stat` on the directories the agent claimed not to touch.
- Read the *actual* diff of the safety-critical part (we caught a helper
  consolidation that changed limiter semantics).
- Check the claim shape: one agent reported four new test files that were
  actually four new *functions* inside the consolidated files. Not a lie, but
  not what the summary said.
- **Re-verify that HEAD builds from a clean worktree.** We shipped one commit
  whose CMakeLists edit was unstaged — every commit must build standalone, or
  bisect is poison.

**Commit per phase, in the repo's voice:** what was wrong, what it is now, the
measured number, the gate that proves it, and what is knowingly left. A commit
message that would let a stranger bisect without reading the diff.

---

## 10. Metrics to report (so "big jump" is a measurement, not a feeling)

Gather before and after:

| Metric | Noctilio |
|---|---|
| C LOC (`src`+`include`) | 5,022 → 6,040 (**+**, because features were added) |
| largest source file | 541 → 449 lines |
| SIMD backend LOC | 819 → 504 |
| test executables | 25 → 23, assertions up where it mattered |
| public headers | 1,078 LOC / 82 symbols → 1,017 / 72 |
| other-language LOC | 5,390 → ~3,800 Swift |
| **features that actually work** | 6 previously-inert controls now real |

LOC is a poor primary metric. Report it, then report **duplicated
implementations removed**, **invariants now enforced by code instead of
comments**, **gates added**, and **features made real**. Those are the jumps.

---

## 11. Failure classes this session found (reusable checklist)

Search for these by name in any codebase:

1. Feature advertised, silently inert (returns OK, changes nothing).
2. Invariant asserted only in a comment, contradicted by the code.
3. Function declared, never defined (link trap for consumers).
4. Contract in the docs contradicts the implementation.
5. Mathematically wrong function, excluded from the test array (green by omission).
6. One opaque type defined twice across TUs.
7. Same arithmetic written twice in different order (±1 LSB drift).
8. Test that cannot reach the code under test (1-frame vs vector loop).
9. Gate that cannot fail (prints failure, exits 0).
10. Configuration that never builds or never runs (release, cross-compiled).
11. State owned in file A, processed in file B, synced by comment.
12. Policy baked into a math helper.
13. Name that caused a bug, documented by a long comment instead of a rename.
14. Copyable struct carrying an engine-owned pointer.
15. Second implementation in another language, kept in sync by hand.
16. Test prop that overflows when widened to reach the real code path.

---

## 12. Ready-to-adapt dispatch template

```
You are implementing "<PHASE N — NAME>" in <LIBRARY> at <ABS PATH>.

SCOPE BOUNDARY: you own <DIRS>. Do NOT touch <DIRS> (concurrent agent). Do NOT
git commit/push. If you need a change outside scope, describe it in your report.

READ FIRST, fully: AGENTS.md, docs/<LIB>_ARCHITECTURE.md, docs/<LIB>_AUDIT.md
(finding IDs are your spec), then <THE EXACT FILES>.

CURRENT STATE — do not redo: <what earlier phases already changed>.

MISSION: <one paragraph naming the exact defect with file:line>.

CONSTRAINTS: C11/CMake/CTest; no new deps; no heap on render paths;
<the invariant this phase must not break>.

DO EXACTLY THIS: <numbered, with file paths and the reason each step exists,
and notice of the trap that makes it non-trivial>.

TESTS REQUIRED: <the assertions that would FAIL without this change>.
If you cannot meet a criterion, report the measured shortfall — never weaken an
assertion to pass.

VERIFICATION — paste real tails:
  <exact preset/build/ctest commands, all backends>

REPORT (<N> words): what changed with the exact new semantics, the evidence
that it is real (measured numbers), where the audit did not match the code, and
what you deliberately left undone. Never claim a run passed unless you ran it.
```

---

## 13. End-of-session checklist

- [ ] Every commit builds standalone from a clean worktree
- [ ] Full suite green on every backend preset, including release
- [ ] Golden/differential gates still strict (no tolerance creep)
- [ ] Each new feature has a test that fails when the feature is reverted
- [ ] Commit message written in the repo's voice: rationale, measurement, and
      any known loss stated rather than suppressed
- [ ] Audit doc updated with what was done vs deferred, and why
- [ ] Known losses recorded in the commit and in `docs/`, not suppressed
- [ ] Open decisions handed over with the data needed to decide them
