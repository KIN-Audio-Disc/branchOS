# CI — the host gate suite

Status: **stood up 2026-10-22**. The workflow is
`.github/workflows/gates.yml`; this file maps every job to the command a human
runs at a desk, records which steps are Linux-only, and lists what has and has
not been exercised.

Nothing here builds for hardware. Nothing here commits, tags, or publishes.
Every job is the same configure → build → ctest triple the library READMEs
already document — CI only makes it run without being asked.

> The topology doc (`docs/REPO_TOPOLOGY.md` §2.5) used to claim a
> no-back-reference grep gate existed. It does not — see *Gaps* below; that doc
> now says so explicitly. The op-table regeneration gate (job 4) does exist.

## 1. Job graph

| Job (workflow id) | What runs | Runner | When |
|---|---|---|---|
| `gyrfalcon` (`gyrfalcon · host-debug` / `· host-release`) | `cmake --preset X` → `cmake --build --preset X` → `ctest --preset X`. `host-debug` sets `GYRFALCON_SANITIZE=ON` (ASan + UBSan). | `ubuntu-latest` | push, PR, dispatch, nightly |
| `noctilio · host-debug` | `cmake --preset host-debug` → build → `ctest --preset host-tests` (scalar + ASan/UBSan + `noc_link_all` + `test_link_all_sources`) | `ubuntu-latest` | push, PR, dispatch, nightly |
| `noctilio · host-sse` | same with `--preset host-sse` / `--preset host-tests-sse` (SSE4.1 + ASan/UBSan) | `ubuntu-latest` | push, PR, dispatch, nightly |
| `noctilio · host-neon` | same with `--preset host-neon` / `--preset host-tests-neon` (NEON + ASan/UBSan) | `${{ vars.NEON_RUNNER \|\| 'ubuntu-24.04-arm' }}` | as above, **ARM64 only** — steps are gated on `runner.arch == 'ARM64'` and a non-ARM runner writes a **SKIPPED** note to the run summary |
| `noctilio · host-tools` | `--preset host-tools` → `ctest --preset host-tests-tools`, which includes `spectro_bench_gate` (`RUN_SERIAL`, **~110 s**, measured 118.8 s in the local run) | `ubuntu-latest` | **nightly `schedule:` + `workflow_dispatch` only** — kept out of the default lane |
| `nautilus · host-debug` / `· host-release` | `cmake --preset X` → build → `ctest --preset X` (presets added in `nautilus/CMakePresets.json`) | `ubuntu-latest` | push, PR, dispatch, nightly |
| `op-table` | `python3 gyrfalcon/tools/genops/genops.py --check` | `ubuntu-latest` | push, PR, dispatch, nightly |
| `source-set-audit` | gyrfalcon + nautilus: `grep -F` of every `src/*.c` against that library's `CMakeLists.txt`; noctilio: builds the real `noc_link_all` target and runs the `test_link_all_sources` CTest entry | `ubuntu-latest` | push, PR, dispatch, nightly |

Trigger block: `push` (all branches), `pull_request`, `workflow_dispatch`, and a
nightly `schedule` at `17 3 * * *`. Workflow-level
`concurrency: gates-${{ github.workflow }}-${{ github.ref }}` with
`cancel-in-progress: true` cancels superseded runs on the same ref. Permissions
are `contents: read`. Only `actions/checkout@v4` is used as an action; cmake and
ninja come from `apt-get` on the runner, nothing else is installed.

### Why the tools lane is separate

`spectro_bench_gate` is a wall-clock gate; the repo's own notes
(`noctilio/CMakeLists.txt`, `docs/NOCTILIO_AUDIT.md` "Known losses") say it has
already failed once inside a fully parallel suite and therefore owns its lane
(`RUN_SERIAL ON`). It costs ~110 s in Debug+ASan, which doubles the default
noctilio lane for one number that changes only when the pyramid code changes.
It runs nightly and on `workflow_dispatch`; run it manually with
`gh workflow run gates.yml` (or the *Run workflow* button).

### Why NEON is guarded, not deleted

`NOCTILIO_SIMD=neon` only has meaning on ARM. On x86 the configure rejects the
backend or selects something the tests do not exercise, and removing the preset
to keep CI green would delete the ARM build's proof. So the preset stays; the
`noctilio-neon` job runs on an ARM64 runner and every build/test step is gated
on `runner.arch == 'ARM64'`. Note the mechanism: `runner` and `matrix` are
**not** available in `jobs.<job_id>.if` (only `github`, `needs`, `vars`,
`inputs`) — the arch guard therefore lives on the steps, where the `runner`
context is available. When the runner is not ARM64 the job stays green but
writes an explicit **SKIPPED** section to `$GITHUB_STEP_SUMMARY` and the job
name says `(ARM64 only — SKIPPED elsewhere)`.

To point the leg at a self-hosted ARM64 machine, set the repository variable
`NEON_RUNNER` (e.g. `self-hosted`); the default is GitHub's `ubuntu-24.04-arm`.
If neither label can be scheduled, the job sits queued — that is a runner
provisioning problem, not a test failure, and the variable is the fix.

### What `ctest` counts per engine

The measured per-engine entry counts live in **`docs/TEST_SUITES.md` §1 — the one
authority**; this file deliberately does not repeat that table. What this file
adds is the lane, not the numbers: noctilio's suite is `host-tests` after its
configure preset, every other engine reuses `host-debug`; morpho's number
includes the gyrfalcon entries it vendors (`docs/TEST_SUITES.md` §4).

**A count is a property of the configuration, not of the commit.** Every
engine registers its suite behind an option named after itself
(`docs/TEST_SUITES.md`), so `-D<ENGINE>_BUILD_TESTS=OFF` removes the entries
from registration — the binaries are not built and `ctest` does not list them.
That has two consequences for this file:

* A row that says "N tests" is a statement about **one** configure. Name the
  preset and any `-D` flags with it, or the number is not reproducible. The
  rows in §3 are dated measurements of the *default* configuration; they are
  history, not a claim about any other configure.
* morpho's number is not morpho's alone: it vendors gyrfalcon, whose entries
  land in morpho's run. Turning off only `MORPHO_BUILD_TESTS` leaves
  gyrfalcon's executables in `ALL` and their entries under
  `build/<preset>/gyrfalcon/`, so a cross configure needs both flags.
  `docs/TEST_SUITES.md` §4 has the measured morpho/vendor table.

TWO engines do not answer the option alone, and neither says so at configure time:

- **noctilio** guards with `if(NOCTILIO_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)`,
  so a cross configure has an empty suite whether the option is on or off;
- **gyrfalcon** has its whole test/bench/preview block inside the `else()` of
  `if(GYRFALCON_WASM)`, so under the wasm32 configuration the option is not even
  consulted — `ON` means nothing there.

Both are pre-existing and left alone (changing them would change an existing cross
build's behaviour). The rule for a consumer is therefore: pass the flags AND read the
configure output, or check `ctest -N` in the tree you are about to trust.

## 2. Local equivalents

### The whole repository in one command

The root `CMakeLists.txt` and `CMakePresets.json` are a **gate runner, not a
superbuild**: they run the per-engine triple below inside each engine's own
source directory, so every engine keeps its own build tree, presets and
`compile_commands.json`. A superbuild (`add_subdirectory(<engine>)`) was
rejected because it moves `CMAKE_SOURCE_DIR` to the repository root and the
engines resolve paths against it — `noctilio/tests/CMakeLists.txt` alone does so
in 18 places.

```bash
cd kin-engines
cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-debug
```

(`ctest --preset host-tests` is the same test preset under its older name.)
The root's nested `ctest` carries `--no-tests=error`: an engine configured with
its suite OFF returns zero tests and now fails loudly instead of greening the
root gate.

`ctest` then reports one entry per engine, named after the engine, so a red run
says which engine broke. Historical measurement, 2026-11-02 on macOS arm64:
`7/7` engines then present passed (`gyrfalcon`, `noctilio`, `nautilus`, `pica`,
`weaver`, the since-retired kestrel, `morpho`), 28.7 s. The lane is
`host-debug` only — noctilio names its test presets `host-tests*` rather than
after their configure preset, so a second lane
needs a second mapping in the root `CMakeLists.txt` and is refused with a
configure error rather than silently running the wrong suite.

It does **not** replace the jobs below: `gates.yml` still runs one job per engine
per preset (gyrfalcon and nautilus also on `host-release`, noctilio on SSE and
NEON), which is why the per-engine commands stay written out here.

Every command below was run on an Apple Silicon macOS host against a
`rsync` copy of the working tree (no `build/` carried over), in workflow order.

```bash
# Job 1
cd gyrfalcon
cmake --preset host-debug   && cmake --build --preset host-debug   && ctest --preset host-debug
cmake --preset host-release && cmake --build --preset host-release && ctest --preset host-release

# Job 2 (x86 lane uses the same shape)
cd noctilio
cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-tests
cmake --preset host-sse   && cmake --build --preset host-sse   && ctest --preset host-tests-sse
cmake --preset host-neon  && cmake --build --preset host-neon  && ctest --preset host-tests-neon   # ARM64 host only

# Job 2c
cmake --preset host-tools && cmake --build --preset host-tools && ctest --preset host-tests-tools

# Job 3
cd nautilus
cmake --preset host-debug   && cmake --build --preset host-debug   && ctest --preset host-debug
cmake --preset host-release && cmake --build --preset host-release && ctest --preset host-release

# Job 4
python3 gyrfalcon/tools/genops/genops.py --check

# Job 5
#   gyrfalcon / nautilus: for f in $(find <lib>/src -name '*.c'); grep -qF "$f" <lib>/CMakeLists.txt
#   noctilio:
cd noctilio
cmake --preset host-debug
cmake --build --preset host-debug --target noc_link_all
ctest --preset host-tests -R '^test_link_all_sources$' --output-on-failure
```

### Linux-only steps (cannot be exercised on macOS)

* `sudo apt-get update && sudo apt-get install -y cmake ninja-build
  build-essential` — package availability and the apt cmake version (3.28 on
  Ubuntu 24.04, ≥ the 3.20/3.24 minimums in the presets) are untested here.
* Sanitizer runtime packaging: `-fsanitize=address,undefined` is provided by
  the distro/LLVM runtime on Linux; locally Apple clang's runtime was used.
  Both encode the same flags, but only the Linux link is untested.
* `-Wl,--no-undefined` (used by `noc_link_all` on non-Apple hosts) against
  glibc: the dylib link was verified with ld64. On Linux the unresolved math
  symbols (`sinf`, `powf`, …) resolve because glibc ≥ 2.34 folded libm into
  libc; `ubuntu-latest` (24.04, glibc 2.39) satisfies that. If the image ever
  moves to a pre-2.34 glibc, `noc_link_all` will need `m` in its
  `target_link_libraries` — that is a `noctilio/CMakeLists.txt` change, not a
  workflow change.
* `ubuntu-24.04-arm` runner label and its availability to this repository.
* The `apt-get`-installed `cmake`/`ninja` versions may differ from the local
  cmake 4.3.1 / ninja 1.13.2 used below.

## 3. What was verified locally (2026-10-22, macOS arm64)

These are dated job results, not a second per-engine suite-count table: §1 above
points to `docs/TEST_SUITES.md` §1 for those numbers.

| Job | Result |
|---|---|
| gyrfalcon `host-debug` | build 36/36 targets, `6/6` tests passed (`colour-goldens` 0.60 s, suite 1.74 s) — re-measured locally 2026-10-23 after the per-property gates landed |
| gyrfalcon `host-release` | build 36/36, `6/6` passed (0.13 s) — same re-measure |
| noctilio `host-debug` | build 87/87, `27/27` passed (13.6 s) — **superseded, see the note below**: re-measured `31/31` on 2026-10-23 after worklist P1.2 deleted the voice subsystem |
| noctilio `host-sse` | build 87/87, `27/27` passed (18.6 s, via Rosetta on this host) — re-measured `31/31` on 2026-10-23, same cause |
| noctilio `host-neon` | build 87/87, `27/27` passed (13.4 s) — **this proves the ARM64 path on macOS only; the Linux ARM64 runner was not exercised** |
| noctilio `host-tools` | build 89/89, `28/28` passed; suite 126.4 s, `spectro` label 118.8 s (confirms the ~110 s estimate) — re-measured `32/32` on 2026-10-23, same cause |
| nautilus `host-debug` | build 16/16, `5/5` passed |
| nautilus `host-release` | build 16/16, `5/5` passed (asserts live, see below) |
| op-table | **PASS** — `genops: KIN checkout not present, skipping consumer copy` / `genops: 5 artefact(s) match ops/ops.json`, exit 0 |
| source-set audit | **PASS** for all three libraries: gyrfalcon 17 files, nautilus 4 files, noctilio 22 files vs 18 in the build (1 included-only kernel + 4 alternative backends). Negative test: adding `nautilus/src/nt_orphan.c` made the step exit 1 with an `::error` naming the file — noctilio re-measured 2026-10-23 after P1.2: **21 files in `src/`, 17 in the build**, same 1 + 4 allowances |
| YAML | parses with Ruby Psych (`YAML.safe_load`, the only parser available here — PyYAML is not installed). `actionlint` is not installed, so schema-level checks (expression types, context availability) were done by hand against the GitHub contexts reference |

The nautilus and gyrfalcon rows were re-measured **locally on 2026-10-23**
after the gesture module and the per-property gyrfalcon gates landed: a
clean configure+build is `[16/16]` for nautilus and `[36/36]` for gyrfalcon,
with `5/5` and `6/6` passing in both presets. The rest of the table is the
original 2026-10-22 run on the GitHub runner; that runner has not been
re-exercised since, so treat these four rows as host evidence rather than
CI evidence.

The three noctilio rows that read `27/27` / `28/28` are the **2026-10-22 CI
run as recorded**, and are left as written rather than revised, so the history
stays honest. They no longer match the tree: worklist P1.2 deleted the voice
subsystem on 2026-10-23, taking `test_voice` and `test_voice_unwired` out of the
suite. Re-measured **locally**, not on CI, clean configure+build, 2026-10-23:
`host-debug` **31/31**, `host-sse` **31/31**, `host-tools` **32/32**. The
two-test delta is exactly the two deleted entries; nothing else changed its
result. (The `host-release` preset is not a CI job and is not in this table; it
measures 31/31 without `NOCTILIO_BUILD_TOOLS`, or 32/32 with it.)

One pre-existing flake was observed and is **not** caused by CI: running two
noctilio suites concurrently on the same host makes `test_process` abort,
because its fixtures are fixed paths under `/tmp`
(`/tmp/noctilio_proc_*.wav`, `tests/test_process.c:131` — two suites overwrite
each other's files). Every subsequent full-suite run (debug, SSE, NEON, and a
fresh configure) passed when suites were not overlapped, which is how the matrix
behaves (one preset per runner). Recorded here so a
future parallel-on-one-machine runner is not misdiagnosed as a DSP bug.

## 4. Gaps and honest TODOs

* **No-back-reference grep is still missing.** `docs/REPO_TOPOLOGY.md` §2.5
  now states plainly that no gate enforces that rule (it used to claim one did).
  This workflow does not implement it (out of the initial five gates). Adding
  it is one `grep -rIl leafos --exclude-dir=.git --exclude-dir=build .` step
  that fails on a hit, after the tree is cleaned of the historical mentions.
* **`op-table` blocks today** because it is green (2026-10-22, exit 0). The
  workflow carries a `TODO(ci)` saying how to downgrade it to
  `continue-on-error: true` if a legitimate staleness lands on an unrelated
  change — the job must not be deleted, the topology doc names it the
  cross-repo contract.
* **`nautilus` release lane was a false green until 2026-10-23.** Its test
  suite uses plain `assert`, and `host-release` compiles with `-DNDEBUG`, so
  every assertion in every nautilus test binary was absent from the release
  lane — `3/3 passed` was a statement about a program with no checks in it.
  `nautilus/tests/CMakeLists.txt` now adds `-UNDEBUG` (`/UNDEBUG` on MSVC),
  mirroring `noctilio/tests/CMakeLists.txt`, so assertions are live in both
  configurations. Verified with a negative control: an injected failing
  assertion takes `host-release` to `1 failed out of 5`. The counts above are
  post-fix (`5/5`: `test_cursor`, `test_ring`, `test_polar`, `test_gesture`,
  `test_gesture_no_alloc`).
* **`nautilus` has no sanitizer option** (`nautilus/CMakeLists.txt` defines no
  `*_SANITIZE` option). `host-debug` is therefore a plain Debug build; no
  sanitizer flag was invented in the workflow. Adding `NAUTILUS_SANITIZE` is a
  library change and a sensible follow-up.
* **Nothing in this repo has been run on GitHub Actions yet.** The workflow has
  never executed on a hosted runner; all evidence above is local simulation.

## 5. `nautilus/CMakePresets.json`

Shape mirrors `gyrfalcon/CMakePresets.json` (version 6, Ninja, `build/${presetName}`):

| Preset | Sets |
|---|---|
| `host-base` | hidden: `Ninja`, `binaryDir=${sourceDir}/build/${presetName}`, `CMAKE_EXPORT_COMPILE_COMMANDS=ON`, `NAUTILUS_BUILD_TESTS=ON` |
| `host-debug` | `CMAKE_BUILD_TYPE=Debug` — **no sanitizer**, nautilus exposes no sanitize option |
| `host-release` | `CMAKE_BUILD_TYPE=Release` |

Plus matching `buildPresets` and `testPresets` named `host-debug` / `host-release`
(`outputOnFailure: true`), so `cmake --preset`, `cmake --build --preset` and
`ctest --preset` take the same three words as the other two libraries.

## The macOS-invisible defect class

A green local run on macOS is **not** evidence that CI passes. Four defects kept
`gates.yml` red for days while every developer machine was green, and each one
was hidden by a platform difference rather than by a bug in the change itself:

| symptom | why macOS cannot see it |
|---|---|
| `clock_gettime` / `CLOCK_MONOTONIC` implicit declaration | glibc hides POSIX declarations under strict ANSI (`-std=c11` defines `__STRICT_ANSI__`) unless a feature-test macro asks; Darwin exposes them unconditionally. Fixed with a Linux-only `_POSIX_C_SOURCE` in `noctilio/src/spectro/spectro.c`. |
| `M_PI` undeclared | same mechanism for the MISC namespace. Fixed with a Linux-only `_DEFAULT_SOURCE` on the nautilus target in `nautilus/CMakeLists.txt` — deliberately **not** in `nt_ring.c`, and scope-limited so another platform's `<math.h>` is unaffected. |
| `-Werror=type-limits` on a comparison | gcc warns when a comparison against a type's range is always false; clang does not. `gyrfalcon`'s seams gate compared an `int16_t` against `±32767`. The vacuous check was replaced with a stronger one that asserts the table *reaches* the Q1.15 rails. |
| 65 KB "leak" | **LeakSanitizer is off by default on macOS**; the Linux CI runs it under ASan. `noctilio`'s `test_rfft` created two FFT plans and threw the pointers away. |

Two rules follow:

1. **A platform-hidden defect can hide a whole suite.** The `M_PI` fault stopped
   the nautilus *build*, so none of its gates had ever executed on Linux — what
   looked like "20/20 on the last ten commits" was a macOS-only claim.
2. **Sanitizers must abort, not warn.** Recovering from UB prints a line and
   leaves the exit status at 0, so a gate reports PASS while the process emitted
   `runtime error: division by zero`. Any preset that enables
   `-fsanitize=undefined` carries `-fno-sanitize-recover=all` for exactly this
   reason.
