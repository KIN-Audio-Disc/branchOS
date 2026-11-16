#!/bin/sh
# scripts/gate.sh — the leafos host gate (AGENTS.md §7).
#
# Five steps, no skip path. A step that cannot run is a failure, not a
# warning: a gate that can skip is not a gate.
#
# ── THE DESIGN MODE LINE, AND WHY THE GATE RUNS NODE ───────────────────────
# While the composition is being redesigned the DESIGN goldens (the pins that
# hold the shipped PIXELS) churn, and re-baselining them belongs in the commit
# that changes the design. LEAFOS_DESIGN_GOLDENS is the opt-in switch that
# excuses them — this repository's tests/leafos.test.mjs for the node pins,
# tests/test_frame_golden.c for the two coarse frame pins — and this gate ends
# with ONE line saying how many were excused:
#
#   DESIGN MODE: 6 design golden(s) SKIPPED — green does not mean verified
#
# THE NUMBER IS NOT A LIST. It is the sum of the two runners' OWN skipped
# counts: ctest's, read from the JUnit report it writes for its own summary
# (`<skipped/>` per test it recorded Skipped through SKIP_RETURN_CODE), and
# node's, read from the `skipped N` line node --test prints about itself. A
# hand-kept count is the thing that drifts; a count a test PRINTS to stdout is
# invisible, because ctest discards a passing row's output unless -V — that is
# why the previous attempt was reverted.
#
# That is why the node suite is a step here and not only `npm test` beside it:
# node's skipped count exists only after node has run. Cost, measured on this
# box: ~24 s (the history fixture regenerates, 12.6 s of it). `npm test` after
# the gate is then a second opinion, not the first.
#
# DEFAULT IS ENFORCED, AND THE GATE SAYS SO: with the switch unset the summed
# count must be 0, and a non-zero count is a FAILURE here rather than a note —
# an excused pin nobody asked to excuse. (A gate run needs cmake and node; the
# only other node skips in this tree, TEXT_SKIP, fire when the toolchain is
# missing, which fails the build step long before this line.)
#
# ── THE PIN-SURFACE ROW, AND WHY IT IS FIRST ──────────────────────────────
# tests/leafos-op-surface.test.mjs asserts that the op surface the PIN claims —
# gyrfalcon's version string, the op-table (wire) version, the op count and the
# pinned sha — is what third_party/kin-engines actually declares. The claim is
# recorded once, with the file:line it came from, in
# docs/kin-engines-op-surface.json; the row re-derives all four from the submodule
# and fails, by name, on any disagreement. Moving the pin without re-stating the
# record is therefore red, which is the whole point: `git submodule update` is
# manual, so a submodule one commit behind the pin — or ahead of it — configures,
# builds and passes every CTest row that does not name the op that changed.
#
# It is FIRST, and it costs ~70 ms because it lands before the configure. It
# used to be second behind a `generate.py --check` row that no longer exists (the
# screen table is C now, docs/SCREEN.md), and that row was FIRST only because it
# was the cheapest thing that could be wrong; nothing else was ordered around
# it. It is a step and not an add_test row because the CTest rows only exist
# under LEAFOS_HOST_TOOLS, and a pin nobody recorded is wrong on the arm and
# wasm32 presets too.
#
# It reads the SUBMODULE and nothing else. AGENTS.md §3: the pin is a commit,
# not a branch tip, so a kin-engines clone next door whose HEAD has advanced is a
# legitimate state and this row must stay green there — a check that fired on it
# would be wrong. (Injected: HEAD advanced to a temp commit declaring gyrfalcon
# 9.9.9, this row green; see the change that added it.)
#
# It needs node, which this gate did not need before. That is a requirement, not
# an option: node is already required by `npm test` (AGENTS.md §7) and every lane
# in .github/workflows/gates.yml installs it, and a missing node exits 127 under
# `set -eu` — a FAILED gate, not a passed one.
#
# ── WHY --clean-first IS ACCEPTED AND NOTHING ELSE IS ───────────────────────
# Dispatch contracts and the delivery workflow spell a leafos gate
# `scripts/gate.sh --clean-first`, because a leafos result is evidence only
# after a clean build (AGENTS.md §7, skills/kin-delivery). That word is not an
# option: the build step below already passes `--clean-first` to cmake on
# every run, so accepting it can neither skip a step nor change what is
# tested. Refusing it made the documented invocation exit 2 before configure,
# which reads as a failed change (reproduced: `scripts/gate.sh --clean-first`
# -> `gate: this gate has no options ...` exit 2, nothing built, nothing
# tested). Every other token is still refused with the same exit 2.
#
# ── WHY --clean-first IS NOT OPTIONAL ───────────────────────────────────────
# /usr/bin/make here is GNU Make 3.81 (2006) and the default generator is Unix
# Makefiles (build/CMakeCache.txt: CMAKE_GENERATOR=Unix Makefiles). Make 3.81
# compares file mtimes in WHOLE SECONDS, so a source edit and the build that
# follows it inside the SAME second leave the previous object in place while
# the build still prints "Built target". The gate then tests the previous
# object and passes. Reproduced on this tree: an early `return 4242` injected
# into src/math.c lk_clamp() in the same second as its object produced
# `Built target leafos_core` with no compile line, and `math-gate ... Passed
# 0.00 sec` — while `math gate: 6 failure(s)` is what that source actually
# reports once it is compiled.
#
# --clean-first deletes every object the build system owns before compiling
# anything, so an object that predates this run cannot be linked or tested,
# including one that was already wedged before the gate started. The cost is
# measured, not guessed: 2.6-2.8 s for the full 115-file rebuild here, against
# ~24 s for ctest.
#
# ── WHY NOT NINJA ──────────────────────────────────────────────────────────
# ninja 1.13.2 on this machine does compare at nanosecond resolution: given a
# source 200 ms newer than its object inside one whole second it recompiles,
# where make 3.81 reports the target up to date. That closes the same-second
# window, but it cannot see an object that was ALREADY wedged (its mtime is
# newer than the source, so ninja is content), and the generator is chosen at
# configure time — adopting it means a new build directory and a changed
# command, not one kept promise.
#
# ── WHY NOT A POST-BUILD FRESHNESS ASSERTION ───────────────────────────────
# The objects are spread over nested sub-builds (build/nautilus-build,
# build/weaver-build, ...) and this tree already contains orphan objects, so a
# per-object check needs CMake's generated depfiles to avoid false failures,
# and the coarse "every object newer than every source" form fails on any
# single-file edit. --clean-first prevents the condition instead of guessing
# at it.
#
# ── KNOWN_RED IS EMPTY ─────────────────────────────────────────────────────
# It was red by owner decision on six goldens (golden-frames-core,
# radial-shadow-off-golden, frame-golden-status, pack-no-mount-golden,
# pack-refusals, pack-remount) while a permanent 1 px rim outline at r 118 was
# removed from the aperture edge and the goldens still pinned the old pixels.
# Those six were re-baselined in the change that emptied this list — every one
# of them now pins the bare edge, and ctest is green with no exemptions.
#
# ── HOW THE GATE TREATS THE LIST ───────────────────────────────────────────
# The gate passes when, and only when, the failing set is the declared set in
# KNOWN_RED below (the same names and count as `session.knownRed` in the
# workspace queue). This is an ASSERTION about which tests may fail, not a
# skip: a declared test still runs and still prints its failure by name. The
# moment a test fails that is not declared the gate exits nonzero and names
# it; so does a ctest error, a missing failure list, or a build that does not
# compile. Nothing is filtered out of ctest's output and no expectation is
# changed.
#
# THE LIST IS EMPTY AND SHOULD STAY THAT WAY. When a change re-baselines a
# golden, delete its name here IN THE SAME CHANGE; do not add a name to make a
# run go green. A declared name that starts passing is reported and does not
# fail the gate — that is the owner's decision landing, not a regression.
#
# Usage: scripts/gate.sh [--clean-first]

set -eu

# There is no SKIP option, because an option is where a skip path starts.
# Refuse rather than ignore, so nobody can believe `--fast` or `--incremental`
# did something. `--clean-first` is the single accepted token and it only
# names the build below (see the header): it is not a way past a step.
if [ "$#" -gt 1 ] || { [ "$#" -eq 1 ] && [ "$1" != "--clean-first" ]; }; then
  printf 'gate: this gate has no options, and no way to skip a step (got: %s)\n' "$*" >&2
  exit 2
fi

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build="$root/build"
step_name='startup'

on_exit() {
  rc=$?
  if [ "$rc" -ne 0 ]; then
    printf '\ngate: FAILED — %s exited %s\n' "$step_name" "$rc" >&2
  fi
}
trap on_exit EXIT

step() {
  step_name=$1
  printf '\n== gate: %s\n' "$1" >&2
}

step "kin-engines pin surface (what the pin claims vs docs/kin-engines-op-surface.json)"
node --test "$root/tests/leafos-op-surface.test.mjs"

step 'configure'
cmake -S "$root" -B "$build"

step 'build (--clean-first: no object survives into the test run)'
cmake --build "$build" --clean-first -j

step 'ctest'

# The declared known-red set: EMPTY. Keep it in step with the workspace queue's
# session.knownRed for leafos/ctest (count 0). The six goldens that used to be
# listed here (golden-frames-core, radial-shadow-off-golden, frame-golden-status,
# pack-no-mount-golden, pack-refusals, pack-remount) were re-baselined for the
# bare aperture edge in the same change that emptied this list. Do not add a
# name here to make a run go green.
KNOWN_RED=''

# ctest's own machine-readable failure list, deleted first so that a stale file
# from a previous run can never be read as this run's result. The JUnit report
# is deleted for the same reason: it is where the design-golden count comes
# from, and a stale one would report last run's skips.
failed_log="$build/Testing/Temporary/LastTestsFailed.log"
junit="$build/design-goldens-junit.xml"
rm -f "$failed_log" "$junit"

set +e
ctest --test-dir "$build" --output-on-failure --output-junit "$junit"
ctest_rc=$?
set -e

# ── THE NODE SUITE: the second half of the design-golden count ────────────
# Its own summary is the authority ("skipped N"), and its exit code is the
# gate's: this step existed only as `npm test` before, which meant the gate
# could be green while node was red.
step 'node (node --test tests/*.test.mjs: its summary counts its own skips)'
node_log="$build/node-test.log"
set +e
( cd "$root" && node --test tests/*.test.mjs ) > "$node_log" 2>&1
node_rc=$?
set -e
cat "$node_log"

# ── THE DESIGN MODE LINE ─────────────────────────────────────────────────
# One line, two runners' counts, no list. See the header.
design_ctest_skipped=$(grep -c '<skipped' "$junit" 2>/dev/null) || design_ctest_skipped=0
design_node_skipped=$(grep -o 'skipped [0-9][0-9]*' "$node_log" | tail -1 | tr -dc '0-9')
if [ -z "$design_node_skipped" ]; then
  step_name='the design-golden count'
  printf '\ngate: FAILED — node --test printed no "skipped N" summary line in %s,\n' "$node_log" >&2
  printf 'so the design-golden count cannot be derived from it (a reporter change is not a skip)\n' >&2
  exit 1
fi
case $(printf '%s' "${LEAFOS_DESIGN_GOLDENS:-}" | tr '[:upper:]' '[:lower:]') in
  0 | false | no | off) design_on=0 ;;
  *) design_on=1 ;;

esac
design_skipped=$((design_ctest_skipped + design_node_skipped))
printf '\nDESIGN MODE: %d design golden(s) SKIPPED — green does not mean verified\n' \
  "$design_skipped" >&2

# DEFAULT IS OFF: golden frames are skipped unless LEAFOS_DESIGN_GOLDENS is set.
# An excused pin is a deliberate act: set the switch to verify, or fix the pin.
if [ "$design_on" -eq 0 ] && [ "$design_skipped" -ne 0 ]; then
  step_name='the design-golden switch'
  printf '\ngate: FAILED — %s design golden(s) were SKIPPED while %s is unset\n' \
    "$design_skipped" LEAFOS_DESIGN_GOLDENS >&2
  printf '(%s ctest row(s) from %s, %s node test(s) from %s).\n' \
    "$design_ctest_skipped" "$junit" "$design_node_skipped" "$node_log" >&2
  printf 'An excused pin is a deliberate act: set the switch, or fix the pin.\n' >&2
  exit 1
fi

if [ "$node_rc" -ne 0 ]; then
  step_name='node (node --test)'
  printf '\ngate: FAILED — node --test exited %s; its output is above and in %s\n' \
    "$node_rc" "$node_log" >&2
  exit 1
fi

# ── BOTH HALVES IN THE VERDICT ────────────────────────────────────────────
# The green line below states each half's OWN total, so a PASS is evidence that
# both ran: a verdict naming one half is how a gate goes green over a suite
# nobody ran (the four text-playing goldens in tests/leafos.test.mjs sat stale
# for weeks behind exactly that kind of line). ctest's come from the JUnit it
# already writes, the same file the skip count above reads; node's from its own
# summary in $node_log. A count that cannot be read prints `?`, not a guess.
ctest_total=$(grep -o 'tests="[0-9][0-9]*"' "$junit" 2>/dev/null | head -1 | tr -dc '0-9')
ctest_failed=$(grep -o 'failures="[0-9][0-9]*"' "$junit" 2>/dev/null | head -1 | tr -dc '0-9')
node_total=$(grep -o 'tests [0-9][0-9]*' "$node_log" | tail -1 | tr -dc '0-9')
node_passed=$(grep -o 'pass [0-9][0-9]*' "$node_log" | tail -1 | tr -dc '0-9')

if [ "$ctest_rc" -eq 0 ]; then
  printf '\ngate: PASS — ctest %s test(s), %s failed and node %s/%s passed — both halves ran; KNOWN_RED is empty and can be trimmed\n' \
    "${ctest_total:-?}" "${ctest_failed:-?}" "${node_passed:-?}" "${node_total:-?}" >&2
  exit 0
fi

if [ ! -f "$failed_log" ]; then
  step_name='ctest (no failure list)'
  printf '\ngate: FAILED — ctest exited %s and wrote no failure list (%s); an error is not a known red\n' \
    "$ctest_rc" "$failed_log" >&2
  exit 1
fi

unexpected=''
while IFS= read -r line; do
  case $line in ''|'#'*) continue ;; esac
  name=${line#*:}
  declared=0
  for k in $KNOWN_RED; do
    if [ "$k" = "$name" ]; then declared=1; break; fi
  done
  if [ "$declared" -eq 0 ]; then unexpected="$unexpected\n  - $name"; fi
done < "$failed_log"

if [ -n "$unexpected" ]; then
  step_name='the known-red assertion'
  printf '\ngate: FAILED — test(s) failed outside the declared known-red set:' >&2
  printf "$unexpected\n" >&2
  printf 'A seventh red name is a regression; see KNOWN_RED in %s\n' "$0" >&2
  exit 1
fi

for k in $KNOWN_RED; do
  grep -q ":$k\$" "$failed_log" ||
    printf 'gate: note — declared known-red %s passed; the owner decision landed, trim KNOWN_RED\n' "$k" >&2
done

printf '\ngate: PASS — ctest %s test(s) failed and every one is declared known-red; node %s/%s passed; no seventh\n' \
  "$(wc -l < "$failed_log" | tr -d ' ')" "${node_passed:-?}" "${node_total:-?}" >&2
exit 0
